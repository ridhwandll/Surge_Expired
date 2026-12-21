// Copyright (c) - SurgeTechnologies - All rights reserved
#include "ShadowCasters.hpp"
#include "Surge/Core/Profiler.hpp"
#include "Surge/Graphics/HighLevel/Material.hpp"
#include "Surge/Graphics/RHI/RHI.hpp"
#include "Surge/Graphics/Shader/ShaderManager.hpp"
#include "Surge/Graphics/RenderGraph/MeshLod.hpp"
#include "SurgeMath/Frustum.hpp"

namespace Surge
{
    void ShadowPipelines::Setup(GraphicsRHI* rhi, const ShaderManager& shaders, FramebufferHandle atlas, const String& debugName)
    {
        mRHI = rhi;
        mShaders = &shaders;
        mAtlas = atlas;
        mDebugName = debugName;

        // What nearly every scene needs, the instance sets are created from them too
        Require(0);
        Require(SHADOW_SKINNED);
    }

    void ShadowPipelines::Shutdown()
    {
        for(PipelineHandle& pipeline : mPipelines)
        {
            if(!pipeline.IsNull())
                mRHI->DestroyPipeline(pipeline);
            pipeline = {};
        }
    }

    PipelineHandle ShadowPipelines::Get(ShadowVariant variant) const
    {
        SG_ASSERT(variant < SHADOW_VARIANT_COUNT && !mPipelines[variant].IsNull(), "[ShadowPipelines] Variant {} is drawn before it was required", variant);
        return mPipelines[variant];
    }

    void ShadowPipelines::Require(ShadowVariant variant)
    {
        SG_ASSERT(variant < SHADOW_VARIANT_COUNT, "[ShadowPipelines] Unknown variant {}", variant);
        if(!mPipelines[variant].IsNull())
            return;

        const bool skinned = (variant & SHADOW_SKINNED) != 0;
        const bool cutout = (variant & SHADOW_CUTOUT) != 0;

        PipelineDesc desc = {};
        desc.Shader_ = mShaders->Get(cutout ? (skinned ? "ShadowCutoutSkinned.glsl" : "ShadowCutout.glsl") : (skinned ? "ShadowSkinned.glsl" : "Shadow.glsl"));
        desc.Raster.Topo = Topology::TRIANGLE_LIST;
        desc.Raster.Polygon = PolygonMode::FILL;
        // Receivers carry the normal offset, so contact points don't float and single sided casters still cast
        desc.Raster.Cull = (variant & (SHADOW_TWO_SIDED | SHADOW_CUTOUT)) != 0 ? CullMode::NONE : CullMode::BACK;
        desc.Raster.DepthBiasEnable = true;
        desc.Stencil.Enable = false;
        desc.Depth.TestEnable = true;
        desc.Depth.WriteEnable = true;
        desc.Depth.Op = CompareOp::LESS_OR_EQUAL;
        desc.Blend.Enable = false;
        desc.TargetSwapchain = false;
        desc.TargetFramebuffer = mAtlas;
        desc.DebugName = std::format("{} [variant {}]", mDebugName, variant);
        mPipelines[variant] = mRHI->CreatePipeline(desc);
    }

    static ShadowVariant GetShadowVariant(const Material& material, bool skinned)
    {
        const ShadowVariant variant = skinned ? SHADOW_SKINNED : 0;
        if(material.GetSurface() == SurfaceType::CUTOUT)
            return variant | SHADOW_CUTOUT;
        return material.IsDoubleSided() ? (variant | SHADOW_TWO_SIDED) : variant;
    }

    void GatherShadowCasters(const FrameBlackboard& blackBoard, ShadowPipelines& pipelines, Vector<ShadowCaster>& casters)
    {
        SURGE_PROFILE_FUNC("GatherShadowCasters");
        casters.clear();
        const MeshLodPicker lodPicker(blackBoard);
        for(const MeshSubmitCmd& cmd : blackBoard.Submissions.MeshList)
        {
            if(!cmd.DropShadow)
                continue;

            const bool skinned = cmd.SkinOffset != INVALID_SKIN_OFFSET;
            const bool cloth = cmd.IsCloth();
            Uint nextClothVertex = cmd.ClothVertex;
            const Vector<Submesh>& submeshes = cmd.Mesh_->GetSubmeshes();
            for(Uint i = 0; i < static_cast<Uint>(submeshes.size()); i++)
            {
                const Submesh& submesh = submeshes[i];
                if(!cmd.Draws(submesh.MaterialIndex))
                    continue;
                const Uint clothVertex = nextClothVertex;
                if(cloth)
                    nextClothVertex += submesh.VertexCount;

                const Material& material = *cmd.Mesh_->GetMaterialPtrAtIndex(submesh.MaterialIndex);
                if(material.GetSurface() == SurfaceType::TRANSLUCENT)
                    continue;

                const ShadowVariant variant = GetShadowVariant(material, skinned);
                pipelines.Require(variant);

                // Skinned: the skin already brings the vertices to model space, one box (the pose's) for every submesh. Cloth: world space, one box
                const glm::mat4 transform = skinned || cloth ? cmd.Transform : cmd.Transform * submesh.Transform;
                const AABB& bounds = skinned || cloth ? cmd.SkinBounds : submesh.BoundingBox;
                if(!cmd.IsFirstPerson() && lodPicker.IsTooSmall(bounds, transform))
                    continue; // Hidden from the camera too (GeometryPass): its shadow would be as small

                // Arvo's method, like Frustum::IntersectsAABB
                const glm::vec3 localCenter = (bounds.Min + bounds.Max) * 0.5f;
                const glm::vec3 localExtents = (bounds.Max - bounds.Min) * 0.5f;
                const glm::mat3 basis = glm::mat3(transform);
                const glm::vec3 center = glm::vec3(transform * glm::vec4(localCenter, 1.0f));
                const glm::vec3 extents = glm::abs(basis[0]) * localExtents.x + glm::abs(basis[1]) * localExtents.y + glm::abs(basis[2]) * localExtents.z;

                const Uint lod = cloth || cmd.IsFirstPerson() ? 0 : lodPicker.Pick(submesh, bounds, transform);
                casters.push_back({ transform, center, extents, cmd.Mesh_, (variant & SHADOW_CUTOUT) != 0 ? &material : nullptr, i, cmd.SkinOffset, variant, clothVertex, cmd.ClothVersion, lod });
            }
        }
    }

    bool IntersectsBox(const Frustum& frustum, const glm::vec3& center, const glm::vec3& extents)
    {
        for(const glm::vec4& plane : frustum.Planes)
        {
            const glm::vec3 normal = glm::vec3(plane);
            if(glm::dot(normal, center) + plane.w < -glm::dot(extents, glm::abs(normal)))
                return false;
        }
        return true;
    }

    void ShadowDrawRecorder::Draw(const glm::mat4& viewProjection, std::span<const ShadowDraw> draws)
    {
        bool pushed = false; // The matrix is pushed again with every pipeline, their layouts differ
        PipelineHandle pipeline;
        for(const ShadowDraw& draw : draws)
        {
            if(!pushed || draw.Variant != mBoundVariant)
            {
                pipeline = mPipelines.Get(draw.Variant);
                if(draw.Variant != mBoundVariant)
                {
                    mRHI->CmdBindPipeline(mCtx, pipeline);
                    mRHI->CmdBindDescriptorSet(mCtx, pipeline, (draw.Variant & SHADOW_SKINNED) != 0 ? mSkinnedInstances : mInstances, DescriptorSetSlot::ZERO);
                    mRHI->CmdSetDepthBias(mCtx, mBias.Constant, mBias.Clamp, mBias.Slope);
                    mBoundVariant = draw.Variant;
                    mBoundCutout = nullptr; // Another set 0 layout disturbs set 1
                }
                mRHI->CmdPushConstants(mCtx, pipeline, ShaderType::VERTEX | ShaderType::FRAGMENT, 0, sizeof(glm::mat4), &viewProjection);
                pushed = true;
            }

            if(draw.Cutout && draw.Cutout != mBoundCutout)
            {
                draw.Cutout->Bind(mCtx, pipeline);
                mBoundCutout = draw.Cutout;
            }

            const bool cloth = draw.ClothVertex != INVALID_CLOTH_VERTEX;
            if(draw.Mesh_ != mBoundMesh || cloth != mBoundCloth)
            {
                mRHI->CmdBindVertexBuffer(mCtx, cloth ? mClothBuffer : draw.Mesh_->GetVertexBuffer());
                mRHI->CmdBindIndexBuffer(mCtx, draw.Mesh_->GetIndexBuffer());
                mBoundMesh = draw.Mesh_;
                mBoundCloth = cloth;
            }

            const Submesh& submesh = draw.Mesh_->GetSubmeshes()[draw.SubmeshIndex];
            mRHI->CmdDrawIndexed(mCtx, submesh.GetLodIndexCount(draw.Lod), draw.InstanceCount, submesh.GetLodBaseIndex(draw.Lod), cloth ? draw.ClothVertex : submesh.BaseVertex, draw.FirstInstance);
        }
    }

} // namespace Surge
