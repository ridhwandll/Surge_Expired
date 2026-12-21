// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Surge/Core/Profiler.hpp"
#include "Surge/Graphics/Renderer/Renderer.hpp"
#include "Surge/Graphics/RenderGraph/Passes/GeometryPass.hpp"
#include "Surge/Graphics/RenderGraph/MeshLod.hpp"
#include "SurgeMath/Frustum.hpp"
#include <bit>
#include <imgui.h>

namespace Surge
{
    static constexpr Uint INITIAL_INSTANCE_CAPACITY = 1024; // 64 KB per frame in flight, grows on demand
    static constexpr Uint INITIAL_SKINNED_INSTANCE_CAPACITY = 64;
    static constexpr Uint INITIAL_CLUSTER_INDEX_CAPACITY = 16384; // 16 bit light indices: 32 KB per frame in flight, grows on demand
    static_assert(sizeof(LightUBOData::Lights) / sizeof(Light) == GeometryPass::MAX_LIGHTS, "LightUBOData::Lights must hold GeometryPass::MAX_LIGHTS lights");

    // Set 2 bindings 11-14 of the Full PBR lighting set: the GI volume's UBO, irradiance + distance atlases, probe data (Renderer3DFragmentPBR.glsli)
    static void FillGIWrites(const GraphResources& resources, Uint frameIndex, DescriptorWrite* writes)
    {
        writes[0] = {};
        writes[0].Binding = 11;
        writes[0].Type = DescriptorType::UNIFORM_BUFFER;
        writes[0].Buffer = resources.GIVolumeUBOs[frameIndex];
        const std::array<ImageHandle, 3> images = { resources.GIIrradiance, resources.GIDistance, resources.GIProbeData };
        for(Uint i = 0; i < 3; i++)
        {
            writes[i + 1] = {};
            writes[i + 1].Binding = 12 + i;
            writes[i + 1].Type = DescriptorType::TEXTURE;
            writes[i + 1].Sampler = resources.GISampler;
            writes[i + 1].Texture = images[i];
        }
    }

    static float GetDistanceSquared(const FrameBlackboard& blackBoard, const AABB& bounds, const glm::mat4& transform)
    {
        const glm::vec3 toCenter = glm::vec3(transform * glm::vec4((bounds.Min + bounds.Max) * 0.5f, 1.0f)) - blackBoard.Camera.Position;
        return glm::dot(toCenter, toCenter);
    }

    void GeometryPass::Setup(GraphicsRHI* rhi, FrameBlackboard& blackBoard)
    {
        SURGE_PROFILE_FUNC("GeometryPass::Setup");
        mRHI = rhi;

        // The main targets and their framebuffer are the graph's (declared in the constructor)
        const glm::vec2 windowSize = mContext.WindowSize;
        mSceneSize = blackBoard.GetSceneSize(static_cast<Uint>(windowSize.x), static_cast<Uint>(windowSize.y));

        // Create Shadow UBOs + the comparison sampler, every shading model's lighting set (set 2) points at them
        BufferDesc shadowUBODesc = {};
        shadowUBODesc.Usage = BufferUsage::UNIFORM;
        shadowUBODesc.HostVisible = true;
        shadowUBODesc.DebugName = "Renderer3D_Shadows";
        shadowUBODesc.Size = sizeof(ShadowUBO);
        for(Uint i = 0; i < RHISettings::FRAMES_IN_FLIGHT; i++)
            blackBoard.Resources.ShadowUBOs[i] = mRHI->CreateBuffer(shadowUBODesc);

        SamplerDesc shadowSamplerDesc = {};
        shadowSamplerDesc.WrapU = WrapMode::CLAMP;
        shadowSamplerDesc.WrapV = WrapMode::CLAMP;
        shadowSamplerDesc.CompareEnable = true;
        shadowSamplerDesc.CompareOp_ = CompareOp::LESS_OR_EQUAL;
        shadowSamplerDesc.DebugName = "ShadowComparisonSampler";
        mShadowSampler = mRHI->CreateSampler(shadowSamplerDesc);

        if constexpr(FULL_PBR_AVAILABLE)
        {
            // (Rid) Clustered Forward+ buffers, fixed size except the index list: 64 KB of lights + 27 KB of grid + 32 KB of indices per slot
            BufferDesc clusterDesc = {};
            clusterDesc.Usage = BufferUsage::STORAGE;
            clusterDesc.HostVisible = true;
            BufferDesc clusterUBODesc = {};
            clusterUBODesc.Usage = BufferUsage::UNIFORM;
            clusterUBODesc.HostVisible = true;
            clusterUBODesc.Size = sizeof(ClusterUBO);
            clusterUBODesc.DebugName = "Renderer3D_ClusterParams";
            for(Uint i = 0; i < RHISettings::FRAMES_IN_FLIGHT; i++)
            {
                clusterDesc.Size = sizeof(Light) * MAX_CLUSTERED_LIGHTS;
                clusterDesc.DebugName = std::format("Renderer3D_ClusterLights Frame: {}", i);
                mClusterLightBuffers[i] = mRHI->CreateBuffer(clusterDesc);
                clusterDesc.Size = sizeof(glm::uvec2) * LightClusters::CLUSTER_COUNT;
                clusterDesc.DebugName = std::format("Renderer3D_ClusterGrid Frame: {}", i);
                mClusterGridBuffers[i] = mRHI->CreateBuffer(clusterDesc);
                mClusterUBOs[i] = mRHI->CreateBuffer(clusterUBODesc);
                EnsureClusterIndexCapacity(i, INITIAL_CLUSTER_INDEX_CAPACITY);
                mClusterGridEmpty[i] = false; // Fresh memory: the first frame writes the grid
            }
            mClusteredLights.reserve(MAX_CLUSTERED_LIGHTS);
        }

        CreateShadingPipelines(ShadingModel::MOBILE, blackBoard);
        if constexpr(FULL_PBR_AVAILABLE) // Desktop always has both: the Editor switches profiles live
            CreateShadingPipelines(ShadingModel::FULL_PBR, blackBoard);
        const ShadingPipelines& mobile = mShading[static_cast<Uint>(ShadingModel::MOBILE)];

        // Create Lights UBO
        BufferDesc gpuLightDesc = {};
        gpuLightDesc.Usage = BufferUsage::UNIFORM;
        gpuLightDesc.HostVisible = true;
        gpuLightDesc.DebugName = "Renderer3D_Lights";
        gpuLightDesc.Size = sizeof(LightUBOData);
        for(Uint i = 0; i < RHISettings::FRAMES_IN_FLIGHT; i++)
            mLightUBOs[i] = mRHI->CreateBuffer(gpuLightDesc);

        // Per-instance transforms
        for(Uint i = 0; i < RHISettings::FRAMES_IN_FLIGHT; i++)
        {
            EnsureInstanceCapacity(i, INITIAL_INSTANCE_CAPACITY);
            EnsureSkinnedInstanceCapacity(i, INITIAL_SKINNED_INSTANCE_CAPACITY);
        }

        // Create DescriptorSetSlot::ZERO, for static and skinned meshes
        for(Uint camera = 0; camera < CAMERA_COUNT; camera++)
        {
            const BufferHandle* frameUBOs = camera == 0 ? blackBoard.Resources.FrameUBOs : blackBoard.Resources.FirstPersonFrameUBOs;
            mFrameDescriptorSets[camera] = mRHI->CreateDescriptorSet(mobile.Variants[0], DescriptorSetSlot::ZERO, DescriptorUpdateFrequency::DYNAMIC, "3D_FrameData [Set0]");
            mSkinnedFrameDescriptorSets[camera] = mRHI->CreateDescriptorSet(mobile.Variants[VARIANT_SKINNED], DescriptorSetSlot::ZERO, DescriptorUpdateFrequency::DYNAMIC, "3D_SkinnedFrameData [Set0]");
            for(Uint i = 0; i < RHISettings::FRAMES_IN_FLIGHT; i++)
            {
                std::array<DescriptorWrite, 4> writes = {};
                writes[0].Binding = 0;
                writes[0].Type = DescriptorType::UNIFORM_BUFFER;
                writes[0].Buffer = frameUBOs[i];
                writes[0].BufferRange = sizeof(FrameUBO);
                writes[1].Binding = 1;
                writes[1].Type = DescriptorType::UNIFORM_BUFFER;
                writes[1].Buffer = mLightUBOs[i];
                writes[1].BufferRange = sizeof(LightUBOData);
                writes[2].Binding = 2;
                writes[2].Type = DescriptorType::STORAGE_BUFFER;
                writes[2].Buffer = mInstanceBuffers[i];
                writes[2].BufferRange = sizeof(glm::mat4) * mInstanceCapacity[i];
                mRHI->UpdateDescriptorSet(mFrameDescriptorSets[camera], writes.data(), 3, i);

                // Skinned: their own instances + the skin matrices
                writes[2].Buffer = mSkinnedInstanceBuffers[i];
                writes[2].BufferRange = sizeof(SkinnedInstance) * mSkinnedInstanceCapacity[i];
                writes[3].Binding = 3;
                writes[3].Type = DescriptorType::STORAGE_BUFFER;
                writes[3].Buffer = blackBoard.Resources.SkinBuffers[i];
                writes[3].BufferRange = sizeof(SkinMatrix) * blackBoard.Resources.SkinBufferCapacity[i];
                mRHI->UpdateDescriptorSet(mSkinnedFrameDescriptorSets[camera], writes.data(), static_cast<Uint>(writes.size()), i);
            }
        }
        for(Uint i = 0; i < RHISettings::FRAMES_IN_FLIGHT; i++)
            mSkinBufferVersion[i] = blackBoard.Resources.SkinBufferVersion[i];

        mVisibleTransforms.reserve(INITIAL_INSTANCE_CAPACITY);
        mDrawItems.reserve(INITIAL_INSTANCE_CAPACITY);
        mDraws.reserve(256);
        mVisibleSkinned.reserve(INITIAL_SKINNED_INSTANCE_CAPACITY);
        mSkinnedDrawItems.reserve(INITIAL_SKINNED_INSTANCE_CAPACITY);

        blackBoard.Resources.MaterialPipeline = mobile.Variants[0]; // TODO: Remove. Materials create their set 1 from it, it binds with every model's pipelines
    }

    GeometryPass::Variant GeometryPass::GetVariant(const Material& material, bool skinned) const
    {
        Variant variant = mFrameVariant | (static_cast<Uint>(material.GetSurface()) << VARIANT_SURFACE_SHIFT);
        if(skinned)
            variant |= VARIANT_SKINNED;
        if(material.IsDoubleSided())
            variant |= VARIANT_DOUBLE_SIDED;
        return variant;
    }

    void GeometryPass::RequirePipeline(ShadingModel model, Variant variant, FramebufferHandle target)
    {
        SG_ASSERT(variant < VARIANT_COUNT, "[GeometryPass] Unknown pipeline variant {}", variant);
        PipelineHandle& pipeline = mShading[static_cast<Uint>(model)].Variants[variant];
        if(!pipeline.IsNull())
            return;

        const bool pbr = model == ShadingModel::FULL_PBR;
        const bool skinned = (variant & VARIANT_SKINNED) != 0;
        const bool doubleSided = (variant & VARIANT_DOUBLE_SIDED) != 0;
        const SurfaceType surface = GetSurface(variant);

        // Every variant of a model declares the same sets, so the frame's, the materials' and the lighting sets bind with all of them
        // (static and skinned only differ in set 0)
        PipelineDesc desc = {};
        desc.Shader_ = mContext.Shaders->Get(pbr ? (skinned ? "Renderer3DSkinnedPBR.glsl" : "Renderer3DPBR.glsl") : (skinned ? "Renderer3DSkinned.glsl" : "Renderer3D.glsl"));
        desc.Constants = { { 0, static_cast<Uint>(surface) }, { 1, doubleSided ? 1u : 0u }, { 2, (variant & VARIANT_FOG) != 0 ? 1u : 0u } }; // Renderer3DCommon.glsli
        desc.Raster.Topo = Topology::TRIANGLE_LIST;
        desc.Raster.Polygon = PolygonMode::FILL;
        desc.Raster.Cull = doubleSided ? CullMode::NONE : CullMode::BACK;
        desc.Stencil.Enable = false;
        desc.Depth.TestEnable = true;
        desc.Depth.WriteEnable = surface != SurfaceType::TRANSLUCENT;
        desc.Depth.Op = CompareOp::LESS_OR_EQUAL;
        desc.Blend.Enable = surface == SurfaceType::TRANSLUCENT;
        desc.Blend.SrcColor = BlendFactor::ONE; // Premultiplied: reflections don't fade with the opacity
        desc.Blend.DstColor = BlendFactor::ONE_MINUS_SRC_ALPHA;
        desc.Blend.ColorOp = BlendOp::ADD;
        desc.Blend.SrcAlpha = BlendFactor::ONE;
        desc.Blend.DstAlpha = BlendFactor::ONE_MINUS_SRC_ALPHA;
        desc.Blend.AlphaOp = BlendOp::ADD;
        desc.TargetFramebuffer = target;
        desc.TargetSwapchain = false;
        desc.DebugName = std::format("{} [variant {}]", desc.Shader_.GetName(), variant);
        pipeline = mRHI->CreatePipeline(desc);
    }

    void GeometryPass::CreateShadingPipelines(ShadingModel model, const FrameBlackboard& blackBoard)
    {
        const bool pbr = model == ShadingModel::FULL_PBR;
        SG_ASSERT(!pbr || FULL_PBR_AVAILABLE, "[GeometryPass] Full PBR shaders are only loaded on desktop");
        SG_ASSERT(!pbr || !blackBoard.Resources.DFGLut.IsNull(), "[GeometryPass] Full PBR samples the DFG LUT: the Renderer creates it before the passes set up");
        ShadingPipelines& shading = mShading[static_cast<Uint>(model)];
        SG_ASSERT(shading.Variants[0].IsNull(), "[GeometryPass] Shading model pipelines created twice");

        RequirePipeline(model, 0, blackBoard.Resources.MainFramebuffer);
        RequirePipeline(model, VARIANT_SKINNED, blackBoard.Resources.MainFramebuffer);

        // Set 2: the atlas binding is rewritten when ShadowPass recreates the atlas, the environment maps' when the Renderer's
        // EnvironmentMap swaps or recreates them. The DFG LUT never changes
        shading.LightingSet = mRHI->CreateDescriptorSet(shading.Variants[0], DescriptorSetSlot::TWO, DescriptorUpdateFrequency::DYNAMIC, pbr ? "Lighting PBR [Set2]" : "Lighting [Set2]");
        SG_ASSERT(!pbr || (!blackBoard.Resources.Get(GraphImage::LOCAL_SHADOW_ATLAS).IsNull() && !blackBoard.Resources.LocalShadowUBOs[0].IsNull()), "[GeometryPass] Full PBR samples local shadows: LocalShadowPass sets up before this pass");
        for(Uint i = 0; i < RHISettings::FRAMES_IN_FLIGHT; i++)
        {
            std::array<DescriptorWrite, 15> writes = {};
            writes[0].Binding = 0;
            writes[0].Type = DescriptorType::TEXTURE;
            writes[0].Sampler = mShadowSampler;
            writes[0].Texture = blackBoard.Resources.Get(GraphImage::SHADOW_ATLAS);
            writes[1].Binding = 1;
            writes[1].Type = DescriptorType::UNIFORM_BUFFER;
            writes[1].Buffer = blackBoard.Resources.ShadowUBOs[i];
            writes[1].BufferRange = sizeof(ShadowUBO);
            writes[2].Binding = 2;
            writes[2].Type = DescriptorType::TEXTURE;
            writes[2].Sampler = blackBoard.Resources.EnvironmentSampler;
            writes[2].Texture = blackBoard.Resources.EnvironmentMap;
            writes[3].Binding = 3;
            writes[3].Type = DescriptorType::TEXTURE;
            writes[3].Sampler = blackBoard.Resources.EnvironmentSampler;
            writes[3].Texture = blackBoard.Resources.IrradianceMap;

            writes[4].Binding = 4;
            writes[4].Type = DescriptorType::TEXTURE;
            writes[4].Sampler = blackBoard.Resources.LinearClampSampler;
            writes[4].Texture = blackBoard.Resources.DFGLut;
            // (Rid) Full PBR: the spot/point shadow atlas (same comparison sampler as the cascades) + where each light's tiles are
            writes[5].Binding = 5;
            writes[5].Type = DescriptorType::TEXTURE;
            writes[5].Sampler = mShadowSampler;
            writes[5].Texture = blackBoard.Resources.Get(GraphImage::LOCAL_SHADOW_ATLAS);
            writes[6].Binding = 6;
            writes[6].Type = DescriptorType::UNIFORM_BUFFER;
            writes[6].Buffer = blackBoard.Resources.LocalShadowUBOs[i];
            writes[6].BufferRange = sizeof(LocalShadowUBO);
            // (Rid) Full PBR: Clustered Forward+, the point/spot lights + each cluster's (first, count) + the light indices + the lookup params
            writes[7].Binding = 7;
            writes[7].Type = DescriptorType::STORAGE_BUFFER;
            writes[7].Buffer = mClusterLightBuffers[i];
            writes[7].BufferRange = sizeof(Light) * MAX_CLUSTERED_LIGHTS;
            writes[8].Binding = 8;
            writes[8].Type = DescriptorType::STORAGE_BUFFER;
            writes[8].Buffer = mClusterGridBuffers[i];
            writes[8].BufferRange = sizeof(glm::uvec2) * LightClusters::CLUSTER_COUNT;
            writes[9].Binding = 9;
            writes[9].Type = DescriptorType::STORAGE_BUFFER;
            writes[9].Buffer = mClusterIndexBuffers[i];
            writes[9].BufferRange = sizeof(uint16_t) * mClusterIndexCapacity[i];
            writes[10].Binding = 10;
            writes[10].Type = DescriptorType::UNIFORM_BUFFER;
            writes[10].Buffer = mClusterUBOs[i];
            writes[10].BufferRange = sizeof(ClusterUBO);
            // (Rid) Full PBR: the real-time GI probes (GlobalIllumination), placeholders + an inactive volume when there are none
            FillGIWrites(blackBoard.Resources, i, &writes[11]);
            mRHI->UpdateDescriptorSet(shading.LightingSet, writes.data(), pbr ? 15u : 4u, i);
            shading.ShadowAtlasVersion[i] = blackBoard.Resources.ShadowAtlasVersion;
            shading.EnvironmentVersion[i] = blackBoard.Resources.EnvironmentVersion;
            shading.LocalShadowAtlasVersion[i] = blackBoard.Resources.LocalShadowAtlasVersion;
            shading.GIVersion[i] = blackBoard.Resources.GIVersion;
        }
    }

    void GeometryPass::DestroyShadingPipelines(ShadingPipelines& shading)
    {
        if(shading.Variants[0].IsNull())
            return; // Full PBR on Android: never created

        for(const PipelineHandle pipeline : shading.Variants)
        {
            if(!pipeline.IsNull())
                mRHI->DestroyPipeline(pipeline);
        }
        mRHI->DestroyDescriptorSet(shading.LightingSet);
        shading = {};
    }

    void GeometryPass::EnsureInstanceCapacity(Uint frameIndex, Uint instanceCount)
    {
        if(instanceCount <= mInstanceCapacity[frameIndex] && !mInstanceBuffers[frameIndex].IsNull())
            return;

        Uint capacity = std::max(mInstanceCapacity[frameIndex], INITIAL_INSTANCE_CAPACITY);
        while(capacity < instanceCount)
            capacity *= 2;

        if(!mInstanceBuffers[frameIndex].IsNull())
            mRHI->DestroyBuffer(mInstanceBuffers[frameIndex]); // Deferred, the previous use of this frame slot has already retired

        BufferDesc desc = {};
        desc.Usage = BufferUsage::STORAGE;
        desc.HostVisible = true;
        desc.Size = sizeof(glm::mat4) * capacity;
        desc.DebugName = std::format("Renderer3D_Instances Frame: {}", frameIndex);
        mInstanceBuffers[frameIndex] = mRHI->CreateBuffer(desc);

        const bool resized = mInstanceCapacity[frameIndex] != 0;
        mInstanceCapacity[frameIndex] = capacity;

        // Setup writes the full set itself, afterwards only this frame's binding needs refreshing (done before the set is bound this frame)
        if(resized)
        {
            DescriptorWrite write = {};
            write.Binding = 2;
            write.Type = DescriptorType::STORAGE_BUFFER;
            write.Buffer = mInstanceBuffers[frameIndex];
            write.BufferRange = sizeof(glm::mat4) * capacity;
            for(const DescriptorSetHandle set : mFrameDescriptorSets)
                mRHI->UpdateDescriptorSet(set, &write, 1, frameIndex);
        }
    }

    void GeometryPass::EnsureSkinnedInstanceCapacity(Uint frameIndex, Uint instanceCount)
    {
        if(instanceCount <= mSkinnedInstanceCapacity[frameIndex] && !mSkinnedInstanceBuffers[frameIndex].IsNull())
            return;

        Uint capacity = std::max(mSkinnedInstanceCapacity[frameIndex], INITIAL_SKINNED_INSTANCE_CAPACITY);
        while(capacity < instanceCount)
            capacity *= 2;

        if(!mSkinnedInstanceBuffers[frameIndex].IsNull())
            mRHI->DestroyBuffer(mSkinnedInstanceBuffers[frameIndex]); // Deferred, the previous use of this frame slot has already retired

        BufferDesc desc = {};
        desc.Usage = BufferUsage::STORAGE;
        desc.HostVisible = true;
        desc.Size = sizeof(SkinnedInstance) * capacity;
        desc.DebugName = std::format("Renderer3D_SkinnedInstances Frame: {}", frameIndex);
        mSkinnedInstanceBuffers[frameIndex] = mRHI->CreateBuffer(desc);

        const bool resized = mSkinnedInstanceCapacity[frameIndex] != 0;
        mSkinnedInstanceCapacity[frameIndex] = capacity;
        if(resized)
        {
            DescriptorWrite write = {};
            write.Binding = 2;
            write.Type = DescriptorType::STORAGE_BUFFER;
            write.Buffer = mSkinnedInstanceBuffers[frameIndex];
            write.BufferRange = sizeof(SkinnedInstance) * capacity;
            for(const DescriptorSetHandle set : mSkinnedFrameDescriptorSets)
                mRHI->UpdateDescriptorSet(set, &write, 1, frameIndex);
        }
    }

    void GeometryPass::EnsureClusterIndexCapacity(Uint frameIndex, Uint indexCount)
    {
        if(indexCount <= mClusterIndexCapacity[frameIndex] && !mClusterIndexBuffers[frameIndex].IsNull())
            return;

        Uint capacity = std::max(mClusterIndexCapacity[frameIndex], INITIAL_CLUSTER_INDEX_CAPACITY);
        while(capacity < indexCount)
            capacity *= 2;

        if(!mClusterIndexBuffers[frameIndex].IsNull())
            mRHI->DestroyBuffer(mClusterIndexBuffers[frameIndex]); // Deferred, the previous use of this frame slot has already retired

        BufferDesc desc = {};
        desc.Usage = BufferUsage::STORAGE;
        desc.HostVisible = true;
        desc.Size = sizeof(uint16_t) * capacity;
        desc.DebugName = std::format("Renderer3D_ClusterIndices Frame: {}", frameIndex);
        mClusterIndexBuffers[frameIndex] = mRHI->CreateBuffer(desc);

        const bool resized = mClusterIndexCapacity[frameIndex] != 0;
        mClusterIndexCapacity[frameIndex] = capacity;

        // Setup's CreateShadingPipelines writes the whole set, afterwards only this frame's binding is refreshed (before it binds)
        if(resized)
        {
            DescriptorWrite write = {};
            write.Binding = 9;
            write.Type = DescriptorType::STORAGE_BUFFER;
            write.Buffer = mClusterIndexBuffers[frameIndex];
            write.BufferRange = sizeof(uint16_t) * capacity;
            mRHI->UpdateDescriptorSet(mShading[static_cast<Uint>(ShadingModel::FULL_PBR)].LightingSet, &write, 1, frameIndex);
        }
    }

    void GeometryPass::UpdateSkinDescriptors(const FrameContext& ctx, const FrameBlackboard& blackBoard)
    {
        // Renderer::UploadSkinMatrices grew this frame's buffer (before any pass prepared)
        if(mSkinBufferVersion[ctx.FrameIndex] == blackBoard.Resources.SkinBufferVersion[ctx.FrameIndex])
            return;

        DescriptorWrite write = {};
        write.Binding = 3;
        write.Type = DescriptorType::STORAGE_BUFFER;
        write.Buffer = blackBoard.Resources.SkinBuffers[ctx.FrameIndex];
        write.BufferRange = sizeof(SkinMatrix) * blackBoard.Resources.SkinBufferCapacity[ctx.FrameIndex];
        for(const DescriptorSetHandle set : mSkinnedFrameDescriptorSets)
            mRHI->UpdateDescriptorSet(set, &write, 1, ctx.FrameIndex);
        mSkinBufferVersion[ctx.FrameIndex] = blackBoard.Resources.SkinBufferVersion[ctx.FrameIndex];
    }

    void GeometryPass::UpdateShadowDescriptors(const FrameContext& ctx, const FrameBlackboard& blackBoard, ShadingPipelines& shading)
    {
        // ShadowPass::Prepare (runs before this pass) recreated the atlas: new image view. Only this frame's copy is rewritten,
        // the other frame in flight may still be reading its own until its slot comes around. A model that was inactive catches
        // up the frame it becomes active (its versions are older)
        if(shading.ShadowAtlasVersion[ctx.FrameIndex] == blackBoard.Resources.ShadowAtlasVersion)
            return;

        DescriptorWrite write = {};
        write.Binding = 0;
        write.Type = DescriptorType::TEXTURE;
        write.Sampler = mShadowSampler;
        write.Texture = blackBoard.Resources.Get(GraphImage::SHADOW_ATLAS);
        mRHI->UpdateDescriptorSet(shading.LightingSet, &write, 1, ctx.FrameIndex);
        shading.ShadowAtlasVersion[ctx.FrameIndex] = blackBoard.Resources.ShadowAtlasVersion;
    }

    void GeometryPass::UpdateGIDescriptors(const FrameContext& ctx, const FrameBlackboard& blackBoard, ShadingPipelines& shading)
    {
        // The probes' images were created, recreated (a new grid) or released (no volume)
        if(mShadingModel != ShadingModel::FULL_PBR || shading.GIVersion[ctx.FrameIndex] == blackBoard.Resources.GIVersion)
            return;

        std::array<DescriptorWrite, 4> writes = {};
        FillGIWrites(blackBoard.Resources, ctx.FrameIndex, writes.data());
        mRHI->UpdateDescriptorSet(shading.LightingSet, writes.data(), static_cast<Uint>(writes.size()), ctx.FrameIndex);
        shading.GIVersion[ctx.FrameIndex] = blackBoard.Resources.GIVersion;
    }

    void GeometryPass::UpdateEnvironmentDescriptors(const FrameContext& ctx, const FrameBlackboard& blackBoard, ShadingPipelines& shading)
    {
        // The Renderer's EnvironmentMap swapped its double buffered maps (a rebuild finished) or recreated them (resolution change)
        if(shading.EnvironmentVersion[ctx.FrameIndex] == blackBoard.Resources.EnvironmentVersion)
            return;

        std::array<DescriptorWrite, 2> writes = {};
        writes[0].Binding = 2;
        writes[0].Type = DescriptorType::TEXTURE;
        writes[0].Sampler = blackBoard.Resources.EnvironmentSampler;
        writes[0].Texture = blackBoard.Resources.EnvironmentMap;
        writes[1].Binding = 3;
        writes[1].Type = DescriptorType::TEXTURE;
        writes[1].Sampler = blackBoard.Resources.EnvironmentSampler;
        writes[1].Texture = blackBoard.Resources.IrradianceMap;
        mRHI->UpdateDescriptorSet(shading.LightingSet, writes.data(), static_cast<Uint>(writes.size()), ctx.FrameIndex);
        shading.EnvironmentVersion[ctx.FrameIndex] = blackBoard.Resources.EnvironmentVersion;
    }

    void GeometryPass::UpdateLocalShadowDescriptors(const FrameContext& ctx, const FrameBlackboard& blackBoard, ShadingPipelines& shading)
    {
        // LocalShadowPass::Prepare gave the atlas its real size (or a new one): new image view, Full PBR only binds it
        if(mShadingModel != ShadingModel::FULL_PBR || shading.LocalShadowAtlasVersion[ctx.FrameIndex] == blackBoard.Resources.LocalShadowAtlasVersion)
            return;

        DescriptorWrite write = {};
        write.Binding = 5;
        write.Type = DescriptorType::TEXTURE;
        write.Sampler = mShadowSampler;
        write.Texture = blackBoard.Resources.Get(GraphImage::LOCAL_SHADOW_ATLAS);
        mRHI->UpdateDescriptorSet(shading.LightingSet, &write, 1, ctx.FrameIndex);
        shading.LocalShadowAtlasVersion[ctx.FrameIndex] = blackBoard.Resources.LocalShadowAtlasVersion;
    }

    void GeometryPass::UploadLights(const FrameContext& ctx, const FrameBlackboard& blackBoard)
    {
        // Pick the lights that matter: every directional light first, then point/spot lights that touch the view frustum, nearest first.
        // Mobile: the shader loops over all uploaded lights per pixel, so this cap is the per-pixel lighting budget. Full PBR: the
        // directional lights stay in the UBO, the point/spot lights are binned into clusters (UploadClusters), a pixel loops only its own
        const bool clustered = mShadingModel == ShadingModel::FULL_PBR;
        const Uint budget = std::min(blackBoard.Settings.Lighting.MaxLights, clustered ? MAX_CLUSTERED_LIGHTS : MAX_LIGHTS);
        const Frustum frustum(blackBoard.Camera.ViewProjection);

        Uint count = 0;
        mPointLightOrder.clear();
        mClusteredLights.clear();
        for(Uint i = 0; i < static_cast<Uint>(blackBoard.Submissions.LightList.size()); i++)
        {
            const Light& light = blackBoard.Submissions.LightList[i].GPULight;
            if(light.PositionType.w == static_cast<float>(LightType::DIRECTIONAL))
            {
                if(count < std::min(budget, MAX_LIGHTS))
                    mLightData.Lights[count++] = light;
                continue;
            }

            // Spot lights cull with the sphere around their cone, which is tighter than the one of their range
            const glm::vec4 sphere = GetLightBoundingSphere(light);
            if(!frustum.IntersectsSphere(glm::vec3(sphere), sphere.w))
                continue;

            const float distance = glm::length(glm::vec3(sphere) - blackBoard.Camera.Position) - sphere.w;
            mPointLightOrder.push_back({ distance, i });
        }

        if(count < budget && !mPointLightOrder.empty())
        {
            const Uint remaining = std::min(budget - count, static_cast<Uint>(mPointLightOrder.size()));
            std::partial_sort(mPointLightOrder.begin(), mPointLightOrder.begin() + remaining, mPointLightOrder.end(),
                              [](const Pair<float, Uint>& a, const Pair<float, Uint>& b) { return a.Data1 < b.Data1; });

            for(Uint i = 0; i < remaining; i++)
            {
                const Light& light = blackBoard.Submissions.LightList[mPointLightOrder[i].Data2].GPULight;
                if(clustered)
                    mClusteredLights.push_back(light);
                else
                    mLightData.Lights[count++] = light;
            }
        }
        SG_ASSERT(count <= MAX_LIGHTS && mClusteredLights.size() <= MAX_CLUSTERED_LIGHTS, "[GeometryPass] Light budget overflow");

        const Environnment& env = blackBoard.Submissions.Env;
        if(env.HasEnvironment)
        {
            mLightData.SkyAmbient = env.SkyAmbient;
            mLightData.HorizonAmbient = env.HorizonAmbient;
            mLightData.GroundAmbient = env.GroundAmbient;
        }
        else
        {
            mLightData.SkyAmbient = glm::vec3(0.0f);
            mLightData.HorizonAmbient = glm::vec3(0.0f);
            mLightData.GroundAmbient = glm::vec3(0.0f);
        }

        // Without a map (reflections off) the shader falls back to the ambient colors for both diffuse and reflections. The irradiance
        // map only replaces the colors when it holds the sky: a map of the colors' own gradient lights like the colors, for one more sample
        const bool hasMap = blackBoard.Resources.HasEnvironmentMap;
        mLightData.EnvironmentIntensity = hasMap ? glm::max(blackBoard.Settings.Reflections.Intensity, 0.0f) : 0.0f;
        mLightData.EnvironmentMaxLod = hasMap ? blackBoard.Resources.EnvironmentMaxLod : -1.0f;
        mLightData.DiffuseFromEnvironment = hasMap && env.HasEnvironment && env.ShowSky && env.AmbientFromSky ? glm::max(env.SkyLightIntensity, 0.0f) : -1.0f;

        // Only the header + the lights in use, not the whole MAX_LIGHTS entry array
        const Uint uploadSize = static_cast<Uint>(offsetof(LightUBOData, Lights) + sizeof(Light) * count);
        mRHI->UploadBuffer(mLightUBOs[ctx.FrameIndex], &mLightData, uploadSize, 0);
        mUploadedLightCount = count;

        if(clustered)
            UploadClusters(ctx, blackBoard);
    }

    void GeometryPass::UploadClusters(const FrameContext& ctx, const FrameBlackboard& blackBoard)
    {
        SG_ASSERT(FULL_PBR_AVAILABLE && !mClusterUBOs[ctx.FrameIndex].IsNull(), "[GeometryPass] Clusters are Full PBR only");
        LightClusters::ViewDesc view = {};
        view.View = blackBoard.Camera.View;
        view.Projection = blackBoard.Camera.Projection;
        view.TargetSize = mSceneSize;
        view.Near = blackBoard.Camera.NearFar.x;
        view.Far = blackBoard.Camera.NearFar.y;
        view.ClusterDistance = glm::clamp(blackBoard.Settings.Lighting.ClusterDistance, LightingSettings::MIN_CLUSTER_DISTANCE, LightingSettings::MAX_CLUSTER_DISTANCE);
        view.HeatMap = blackBoard.Settings.Lighting.ShowClusters;
        mClusters.Build(view, mClusteredLights);

        // Only the bytes in use. A frame without point/spot lights leaves the slot's grid at zero after one upload
        const Uint frame = ctx.FrameIndex;
        if(!mClusteredLights.empty())
            mRHI->UploadBuffer(mClusterLightBuffers[frame], mClusteredLights.data(), static_cast<Uint>(sizeof(Light) * mClusteredLights.size()), 0);

        const bool empty = mClusters.GetIndexCount() == 0;
        if(!empty || !mClusterGridEmpty[frame])
        {
            mRHI->UploadBuffer(mClusterGridBuffers[frame], mClusters.GetGrid().data(), static_cast<Uint>(sizeof(glm::uvec2) * mClusters.GetGrid().size()), 0);
            mClusterGridEmpty[frame] = empty;
        }

        const Vector<uint16_t>& indices = mClusters.GetIndices();
        if(!indices.empty())
        {
            EnsureClusterIndexCapacity(frame, static_cast<Uint>(indices.size()));
            mRHI->UploadBuffer(mClusterIndexBuffers[frame], indices.data(), static_cast<Uint>(sizeof(uint16_t) * indices.size()), 0);
        }
        mRHI->UploadBuffer(mClusterUBOs[frame], &mClusters.GetParams(), sizeof(ClusterUBO), 0);
    }

    bool GeometryPass::PrepareOcclusion(const FrameBlackboard& blackBoard, const Frustum& frustum)
    {
        mOccludersDrawn = 0;
        const OcclusionSettings& settings = blackBoard.Settings.Occlusion;
        if(!settings.Enable || settings.MaxOccluders == 0 || blackBoard.Camera.ScreenWidth <= 0.0f || blackBoard.Camera.ScreenHeight <= 0.0f)
            return false;
        SURGE_PROFILE_FUNC("GeometryPass::PrepareOcclusion");

        // (Rid) The occluders that cover the most screen: (radius / distance)^2 of their proxy's bounds, frustum culled first.
        // Everything in the camera's way (distance < radius) scores highest, unless its box holds the eye
        mOccluderOrder.clear();
        for(Uint i = 0; i < static_cast<Uint>(blackBoard.Submissions.MeshList.size()); i++)
        {
            const MeshSubmitCmd& cmd = blackBoard.Submissions.MeshList[i];
            if(cmd.SkinOffset != INVALID_SKIN_OFFSET || cmd.MaterialSlot != NO_MATERIAL_SLOT || cmd.IsCloth() || cmd.IsFirstPerson() || !cmd.Mesh_->CanOcclude())
                continue;

            const AABB& bounds = cmd.Mesh_->GetOccluderBounds();
            if(!frustum.IntersectsAABB(bounds, cmd.Transform))
                continue;

            const glm::vec3 center = glm::vec3(cmd.Transform * glm::vec4((bounds.Min + bounds.Max) * 0.5f, 1.0f));
            const glm::vec3 scale = { glm::length(glm::vec3(cmd.Transform[0])), glm::length(glm::vec3(cmd.Transform[1])), glm::length(glm::vec3(cmd.Transform[2])) };
            const float radius = glm::length((bounds.Max - bounds.Min) * scale) * 0.5f;
            const glm::vec3 toCenter = center - blackBoard.Camera.Position;
            const float distanceSquare = glm::dot(toCenter, toCenter);
            if(distanceSquare <= radius * radius)
            {
                // (Rid) An occluder around the eye (the camera inside or on a building's box) is seen from inside: the renderer culls those
                // back faces and shows what lies past them, but the buffer took the box as solid and culled the whole view. Skipped, with
                // 10 cm of margin so standing on a face counts as inside. Only tested inside the bounding sphere: one inverse, rarely
                const glm::vec3 local = glm::vec3(glm::inverse(cmd.Transform) * glm::vec4(blackBoard.Camera.Position, 1.0f));
                const glm::vec3 margin = 0.1f / glm::max(scale, glm::vec3(1e-6f));
                if(glm::all(glm::greaterThanEqual(local, bounds.Min - margin)) && glm::all(glm::lessThanEqual(local, bounds.Max + margin)))
                    continue;
            }
            const float score = distanceSquare <= radius * radius ? FLT_MAX : (radius * radius) / distanceSquare;
            mOccluderOrder.push_back({ score, i });
        }
        if(mOccluderOrder.empty())
            return false;

        const Uint occluderCount = std::min(settings.MaxOccluders, static_cast<Uint>(mOccluderOrder.size()));
        std::partial_sort(mOccluderOrder.begin(), mOccluderOrder.begin() + occluderCount, mOccluderOrder.end(),
                          [](const Pair<float, Uint>& a, const Pair<float, Uint>& b) { return a.Data1 > b.Data1; });

        // The buffer keeps the screen's aspect ratio, so its pixels stay square
        const Uint width = std::clamp(settings.BufferWidth, OcclusionSettings::MIN_BUFFER_WIDTH, OcclusionSettings::MAX_BUFFER_WIDTH);
        const Uint height = std::max(static_cast<Uint>(static_cast<float>(width) * blackBoard.Camera.ScreenHeight / blackBoard.Camera.ScreenWidth + 0.5f), 4u);
        mOcclusion.Begin(blackBoard.Camera.ViewProjection, width, height);
        for(Uint i = 0; i < occluderCount; i++)
        {
            const MeshSubmitCmd& cmd = blackBoard.Submissions.MeshList[mOccluderOrder[i].Data2];
            mOcclusion.RasterizeOccluder(cmd.Transform, cmd.Mesh_->GetOccluderPositions(), cmd.Mesh_->GetOccluderIndices());
        }
        mOccludersDrawn = occluderCount;
        return true;
    }

    void GeometryPass::BuildDrawList(const FrameContext& ctx, const FrameBlackboard& blackBoard)
    {
        SURGE_PROFILE_FUNC("GeometryPass::BuildDrawList");

        const Frustum frustum(blackBoard.Camera.ViewProjection);
        mVisibleTransforms.clear();
        mDrawItems.clear();
        mDraws.clear();
        mSubmittedSubmeshes = 0;
        mOccludedSubmeshes = 0;
        mLodCounts = {};
        mTinySubmeshes = 0;
        mOcclusionActive = PrepareOcclusion(blackBoard, frustum);
        const MeshLodPicker lodPicker(blackBoard);

        for(const MeshSubmitCmd& cmd : blackBoard.Submissions.MeshList)
        {
            if(cmd.SkinOffset != INVALID_SKIN_OFFSET)
                continue; // BuildSkinnedDrawList

            const Mesh& mesh = *cmd.Mesh_;
            const Vector<Submesh>& submeshes = mesh.GetSubmeshes();
            const bool firstPerson = cmd.IsFirstPerson() && blackBoard.Camera.FirstPerson.Enabled; // Always on screen, whatever the world's camera sees
            Uint nextClothVertex = cmd.ClothVertex;

            for(Uint i = 0; i < static_cast<Uint>(submeshes.size()); i++)
            {
                const Submesh& submesh = submeshes[i];
                if(!cmd.Draws(submesh.MaterialIndex))
                    continue;
                mSubmittedSubmeshes++;

                Uint clothVertex = INVALID_CLOTH_VERTEX;
                if(cmd.IsCloth())
                {
                    clothVertex = nextClothVertex;
                    nextClothVertex += submesh.VertexCount;
                }

                const Material* material = mesh.GetMaterialPtrAtIndex(submesh.MaterialIndex);
                const Variant variant = GetVariant(*material, false);
                mNeededVariants |= 1u << variant;

                // Cloth vertices are in world space already
                const glm::mat4 transform = cmd.IsCloth() ? cmd.Transform : cmd.Transform * submesh.Transform;
                const AABB& bounds = cmd.IsCloth() ? cmd.SkinBounds : submesh.BoundingBox;
                if(!firstPerson && !frustum.IntersectsAABB(bounds, transform))
                    continue;
                if(!firstPerson && lodPicker.IsTooSmall(bounds, transform))
                {
                    mTinySubmeshes++;
                    continue;
                }
                if(!firstPerson && mOcclusionActive && !mOcclusion.IsVisible(bounds, transform))
                {
                    mOccludedSubmeshes++;
                    continue;
                }

                // Cloth draws its own vertices with full detail triangles, first person meshes are always close
                const Uint lod = firstPerson || cmd.IsCloth() ? 0 : lodPicker.Pick(submesh, bounds, transform);
                mLodCounts[lod]++;
                mDrawItems.push_back({ material, &mesh, i, static_cast<Uint>(mVisibleTransforms.size()), variant,
                                       GetSurface(variant) == SurfaceType::TRANSLUCENT ? GetDistanceSquared(blackBoard, bounds, transform) : 0.0f, clothVertex, firstPerson, lod });
                mVisibleTransforms.push_back(transform);
            }
        }
        mVisibleSubmeshes = static_cast<Uint>(mDrawItems.size());

        if(mDrawItems.empty())
            return;

        SortItems(mDrawItems);

        const Uint instanceCount = static_cast<Uint>(mDrawItems.size());
        EnsureInstanceCapacity(ctx.FrameIndex, instanceCount);

        // Transforms in sorted order, so every run of identical draws is one contiguous instance range
        mSortedTransforms.resize(instanceCount);
        for(Uint i = 0; i < instanceCount; i++)
            mSortedTransforms[i] = mVisibleTransforms[mDrawItems[i].TransformIndex];
        mRHI->UploadBuffer(mInstanceBuffers[ctx.FrameIndex], mSortedTransforms.data(), static_cast<Uint>(sizeof(glm::mat4) * instanceCount), 0);

        MergeRuns(mDrawItems, mDraws);
    }

    void GeometryPass::BuildSkinnedDrawList(const FrameContext& ctx, const FrameBlackboard& blackBoard)
    {
        SURGE_PROFILE_FUNC("GeometryPass::BuildSkinnedDrawList");

        const Frustum frustum(blackBoard.Camera.ViewProjection);
        mVisibleSkinned.clear();
        mSkinnedDrawItems.clear();
        mSkinnedDraws.clear();
        mSubmittedSkinned = 0;
        mVisibleSkinnedMeshes = 0;
        mOccludedSkinned = 0;
        const MeshLodPicker lodPicker(blackBoard);

        for(const MeshSubmitCmd& cmd : blackBoard.Submissions.MeshList)
        {
            if(cmd.SkinOffset == INVALID_SKIN_OFFSET)
                continue;

            const Mesh& mesh = *cmd.Mesh_;
            for(const Submesh& submesh : mesh.GetSubmeshes())
            {
                if(cmd.Draws(submesh.MaterialIndex))
                    mNeededVariants |= 1u << GetVariant(*mesh.GetMaterialPtrAtIndex(submesh.MaterialIndex), true);
            }

            // One box for the whole pose: the submesh bounds are rest pose, the skin moves the vertices anywhere
            mSubmittedSkinned++;
            const bool firstPerson = cmd.IsFirstPerson() && blackBoard.Camera.FirstPerson.Enabled;
            if(!firstPerson && !frustum.IntersectsAABB(cmd.SkinBounds, cmd.Transform))
                continue;
            if(!firstPerson && lodPicker.IsTooSmall(cmd.SkinBounds, cmd.Transform))
            {
                mTinySubmeshes += static_cast<Uint>(mesh.GetSubmeshes().size());
                continue;
            }
            if(!firstPerson && mOcclusionActive && !mOcclusion.IsVisible(cmd.SkinBounds, cmd.Transform))
            {
                mOccludedSkinned++;
                continue;
            }

            mVisibleSkinnedMeshes++;
            const float distanceSquared = GetDistanceSquared(blackBoard, cmd.SkinBounds, cmd.Transform);
            const Uint submeshCount = static_cast<Uint>(mesh.GetSubmeshes().size());
            for(Uint i = 0; i < submeshCount; i++)
            {
                const Submesh& submesh = mesh.GetSubmeshes()[i];
                if(!cmd.Draws(submesh.MaterialIndex))
                    continue;
                const Material* material = mesh.GetMaterialPtrAtIndex(submesh.MaterialIndex);
                const Uint lod = firstPerson ? 0 : lodPicker.Pick(submesh, cmd.SkinBounds, cmd.Transform);
                mLodCounts[lod]++;
                mSkinnedDrawItems.push_back({ material, &mesh, i, static_cast<Uint>(mVisibleSkinned.size()), GetVariant(*material, true), distanceSquared, INVALID_CLOTH_VERTEX, firstPerson, lod });
                mVisibleSkinned.push_back({ cmd.Transform, cmd.SkinOffset, {} });
            }
        }

        if(mSkinnedDrawItems.empty())
            return;

        SortItems(mSkinnedDrawItems);

        const Uint instanceCount = static_cast<Uint>(mSkinnedDrawItems.size());
        EnsureSkinnedInstanceCapacity(ctx.FrameIndex, instanceCount);

        mSortedSkinned.resize(instanceCount);
        for(Uint i = 0; i < instanceCount; i++)
            mSortedSkinned[i] = mVisibleSkinned[mSkinnedDrawItems[i].TransformIndex];
        mRHI->UploadBuffer(mSkinnedInstanceBuffers[ctx.FrameIndex], mSortedSkinned.data(), static_cast<Uint>(sizeof(SkinnedInstance) * instanceCount), 0);

        MergeRuns(mSkinnedDrawItems, mSkinnedDraws);
    }

    void GeometryPass::SortItems(Vector<DrawItem>& items)
    {
        std::sort(items.begin(), items.end(), [](const DrawItem& a, const DrawItem& b)
        {
            // First person meshes before the world: they cover a good part of it, which then isn't shaded
            if(a.FirstPerson != b.FirstPerson)
                return a.FirstPerson;
            // Pipeline first, then material (descriptor set binds), mesh (vertex/index buffer binds) and submesh (instancing runs)
            if(a.Variant_ != b.Variant_)
                return a.Variant_ < b.Variant_;
            if(a.Material_ != b.Material_)
                return a.Material_ < b.Material_;
            if(a.Mesh_ != b.Mesh_)
                return a.Mesh_ < b.Mesh_;
            if(a.SubmeshIndex != b.SubmeshIndex)
                return a.SubmeshIndex < b.SubmeshIndex;
            if(a.Lod != b.Lod)
                return a.Lod < b.Lod;
            return a.ClothVertex < b.ClothVertex; // Keeps the plain instances of the submesh together
        });
    }

    void GeometryPass::MergeRuns(const Vector<DrawItem>& sortedItems, Vector<InstancedDraw>& draws)
    {
        for(Uint i = 0; i < static_cast<Uint>(sortedItems.size()); i++)
        {
            const DrawItem& item = sortedItems[i];
            const InstancedDraw draw = { item.Material_, item.Mesh_, item.SubmeshIndex, i, 1, item.Variant_, item.DistanceSquared, item.ClothVertex, item.FirstPerson, item.Lod };
            if(GetSurface(item.Variant_) == SurfaceType::TRANSLUCENT)
            {
                mTranslucentDraws.push_back(draw); // Its place in the blend order is its own
                continue;
            }

            if(!draws.empty())
            {
                InstancedDraw& last = draws.back();
                if(last.Material_ == item.Material_ && last.Mesh_ == item.Mesh_ && last.SubmeshIndex == item.SubmeshIndex && last.Lod == item.Lod &&
                   last.ClothVertex == item.ClothVertex && last.FirstPerson == item.FirstPerson)
                {
                    last.InstanceCount++; // Same material, so the same variant
                    continue;
                }
            }
            draws.push_back(draw);
        }
    }

    void GeometryPass::Prepare(const FrameContext& ctx, FrameBlackboard& blackBoard)
    {
        SURGE_PROFILE_FUNC("GeometryPass::Prepare");

        // Constant MOBILE where !FULL_PBR_AVAILABLE: Android only ever touches the mobile slot
        mShadingModel = ResolveShadingModel(blackBoard.Settings.Lighting.Shading);
        ShadingPipelines& shading = GetActiveShading();
        SG_ASSERT(!shading.Variants[0].IsNull(), "[GeometryPass] The active shading model has no pipelines");
        UpdateShadowDescriptors(ctx, blackBoard, shading);
        UpdateEnvironmentDescriptors(ctx, blackBoard, shading);
        UpdateLocalShadowDescriptors(ctx, blackBoard, shading);
        UpdateGIDescriptors(ctx, blackBoard, shading);
        UpdateSkinDescriptors(ctx, blackBoard);
        UploadLights(ctx, blackBoard);

        mFrameVariant = blackBoard.Submissions.Env.HasFog() ? VARIANT_FOG : 0;
        mNeededVariants = 0;
        mTranslucentDraws.clear();
        mClothBuffer = blackBoard.Resources.ClothBuffer;
        BuildDrawList(ctx, blackBoard);
        BuildSkinnedDrawList(ctx, blackBoard);
        std::sort(mTranslucentDraws.begin(), mTranslucentDraws.end(), [](const InstancedDraw& a, const InstancedDraw& b)
        {
            if(a.FirstPerson != b.FirstPerson)
                return b.FirstPerson; // In front of every other one
            return a.DistanceSquared > b.DistanceSquared;
        });
        for(uint32_t needed = mNeededVariants; needed != 0; needed &= needed - 1)
            RequirePipeline(mShadingModel, static_cast<Variant>(std::countr_zero(needed)), blackBoard.Resources.MainFramebuffer);
        blackBoard.HasSceneGeometry = !mDraws.empty() || !mSkinnedDraws.empty() || !mTranslucentDraws.empty();
        // Sorted to the front. Translucent ones write no depth
        blackBoard.HasFirstPersonDepth = (!mDraws.empty() && mDraws.front().FirstPerson) || (!mSkinnedDraws.empty() && mSkinnedDraws.front().FirstPerson);
    }

    void GeometryPass::Execute(const FrameContext& ctx, const FrameBlackboard&)
    {
        SURGE_PROFILE_FUNC("GeometryPass::Execute");
        DrawRuns(ctx, mDraws, "Static Meshes");
        DrawRuns(ctx, mSkinnedDraws, "Skinned Meshes");
    }

    void GeometryPass::DrawTranslucent(const FrameContext& ctx)
    {
        SURGE_PROFILE_FUNC("GeometryPass::DrawTranslucent");
        DrawRuns(ctx, mTranslucentDraws, "Translucent Meshes");
    }

    void GeometryPass::DrawRuns(const FrameContext& ctx, const Vector<InstancedDraw>& draws, const char* label)
    {
        if(draws.empty())
            return;

        mRHI->CmdBeginDebugLabel(ctx, label);
        const ShadingPipelines& shading = GetActiveShading();
        PushConstantData pushConstants = {};
        pushConstants.LightCount = mUploadedLightCount;

        PipelineHandle pipeline;
        Variant boundVariant = VARIANT_COUNT; // None
        const Material* boundMaterial = nullptr;
        const Mesh* boundMesh = nullptr;
        bool boundCloth = false;
        bool boundFirstPerson = false;
        for(const InstancedDraw& draw : draws)
        {
            if(draw.FirstPerson != boundFirstPerson)
            {
                SetDepthRange(ctx, draw.FirstPerson);
                boundFirstPerson = draw.FirstPerson;
                boundVariant = VARIANT_COUNT; // The other camera's set 0
            }

            if(draw.Variant_ != boundVariant)
            {
                // Static and skinned pipelines differ in set 0, which disturbs the sets above it: all of them are bound again
                pipeline = shading.Variants[draw.Variant_];
                mRHI->CmdBindPipeline(ctx, pipeline);
                mRHI->CmdBindDescriptorSet(ctx, pipeline, ((draw.Variant_ & VARIANT_SKINNED) != 0 ? mSkinnedFrameDescriptorSets : mFrameDescriptorSets)[draw.FirstPerson ? 1 : 0], DescriptorSetSlot::ZERO);
                mRHI->CmdBindDescriptorSet(ctx, pipeline, shading.LightingSet, DescriptorSetSlot::TWO);
                mRHI->CmdPushConstants(ctx, pipeline, ShaderType::VERTEX | ShaderType::FRAGMENT, 0, sizeof(PushConstantData), &pushConstants);
                boundVariant = draw.Variant_;
                boundMaterial = nullptr;
            }

            if(draw.Material_ != boundMaterial)
            {
                draw.Material_->Bind(ctx, pipeline); // Uploads its uniforms/descriptors first if dirty
                boundMaterial = draw.Material_;
            }

            const bool cloth = draw.ClothVertex != INVALID_CLOTH_VERTEX;
            if(draw.Mesh_ != boundMesh || cloth != boundCloth)
            {
                mRHI->CmdBindVertexBuffer(ctx, cloth ? mClothBuffer : draw.Mesh_->GetVertexBuffer());
                mRHI->CmdBindIndexBuffer(ctx, draw.Mesh_->GetIndexBuffer());
                boundMesh = draw.Mesh_;
                boundCloth = cloth;
            }

            const Submesh& submesh = draw.Mesh_->GetSubmeshes()[draw.SubmeshIndex];
            mRHI->CmdDrawIndexed(ctx, submesh.GetLodIndexCount(draw.Lod), draw.InstanceCount, submesh.GetLodBaseIndex(draw.Lod), cloth ? draw.ClothVertex : submesh.BaseVertex, draw.FirstInstance);
        }

        if(boundFirstPerson)
            SetDepthRange(ctx, false); // The sky, the sprites and the particles draw next in this render pass
        mRHI->CmdEndDebugLabel(ctx);
    }

    void GeometryPass::SetDepthRange(const FrameContext& ctx, bool firstPerson)
    {
        mRHI->CmdSetViewport(ctx, 0, 0, mSceneSize.x, mSceneSize.y, 0.0f, firstPerson ? FrameBlackboard::FIRST_PERSON_DEPTH : 1.0f);
    }

    void GeometryPass::Resize(Uint width, Uint height, FrameBlackboard& blackBoard)
    {
        mSceneSize = blackBoard.GetSceneSize(width, height); // The graph resized the main targets, the clusters' tiles follow
    }

    void GeometryPass::RenderStatsViaImGui(FrameBlackboard& blackBoard)
    {
        ImGui::SeparatorText("Geometry");
        ImGui::Text("Shading: %s", mShadingModel == ShadingModel::FULL_PBR ? "Full PBR" : "Mobile");
        ImGui::Text("Submeshes: %u visible / %u submitted", mVisibleSubmeshes, mSubmittedSubmeshes);
        ImGui::Text("LODs: %u full detail, %u / %u / %u simpler (levels 1 / 2 / 3)", mLodCounts[0], mLodCounts[1], mLodCounts[2], mLodCounts[3]);
        if(blackBoard.Settings.Lod.Enable && blackBoard.Settings.Lod.MinPixelSize > 0.0f)
            ImGui::Text("Too small to draw: %u (under %.1f px)", mTinySubmeshes, blackBoard.Settings.Lod.MinPixelSize);
        ImGui::Text("Draw calls: %u (instanced)", static_cast<Uint>(mDraws.size() + mSkinnedDraws.size()));
        if(!mTranslucentDraws.empty())
            ImGui::Text("Translucent draws: %u (sorted)", static_cast<Uint>(mTranslucentDraws.size()));
        if(mSubmittedSkinned > 0)
        {
            const Uint skinMatrices = static_cast<Uint>(blackBoard.Submissions.SkinMatrices.size());
            ImGui::Text("Skinned: %u visible / %u submitted, %u draws", mVisibleSkinnedMeshes, mSubmittedSkinned, static_cast<Uint>(mSkinnedDraws.size()));
            ImGui::Text("Skin matrices: %u (%.1f KB)", skinMatrices, static_cast<float>(skinMatrices * sizeof(SkinMatrix)) / 1024.0f);
        }
        const AnimationStats& animation = blackBoard.Stats.Animation;
        if(animation.Animators > 0)
            ImGui::Text("Animators: %u, %u culled, %u over budget", animation.Animators, animation.Culled, animation.OverBudget);
        if(mShadingModel == ShadingModel::FULL_PBR)
        {
            ImGui::Text("Lights: %u directional + %u clustered / %u submitted", mUploadedLightCount, static_cast<Uint>(mClusteredLights.size()),
                        static_cast<Uint>(blackBoard.Submissions.LightList.size()));
            ImGui::Text("Clusters: %u / %u lit, max %u lights in one, %u indices", mClusters.GetUsedClusters(), LightClusters::CLUSTER_COUNT,
                        mClusters.GetMaxLightsInCluster(), mClusters.GetIndexCount());
            ImGui::Text("Cluster binning: %.3f ms (CPU)", mClusters.GetBuildMilliseconds());
        }
        else
            ImGui::Text("Lights: %u uploaded / %u submitted", mUploadedLightCount, static_cast<Uint>(blackBoard.Submissions.LightList.size()));
        if(blackBoard.Resources.HasEnvironmentMap)
            ImGui::Text("Environment map: %u px, %u mips%s", blackBoard.Settings.Reflections.Resolution, static_cast<Uint>(blackBoard.Resources.EnvironmentMaxLod) + 1u, mLightData.DiffuseFromEnvironment >= 0.0f ? ", sky diffuse" : "");
        else
            ImGui::Text("Environment map: off (ambient colors)");
        if(mOcclusionActive)
        {
            ImGui::Text("Occlusion: %u occluders, %u triangles, %u submeshes + %u skinned culled", mOccludersDrawn, mOcclusion.GetRasterizedTriangles(),
                        mOccludedSubmeshes, mOccludedSkinned);
            if(blackBoard.Settings.Occlusion.ShowBuffer)
            {
                // (Rid) Debug view: the buffer at a quarter of its size as cells (bright = near occluder, black = nothing), drawn
                // with ImDrawList rectangles so no texture upload is needed for a debug toggle
                constexpr Uint STEP = 4;
                constexpr float CELL = 3.0f;
                const Uint columns = mOcclusion.GetWidth() / STEP, rows = mOcclusion.GetHeight() / STEP;
                const ImVec2 origin = ImGui::GetCursorScreenPos();
                ImDrawList* drawList = ImGui::GetWindowDrawList();
                for(Uint y = 0; y < rows; y++)
                {
                    for(Uint x = 0; x < columns; x++)
                    {
                        const float brightness = mOcclusion.GetDebugShade(x * STEP, y * STEP);
                        if(brightness < 0.0f)
                            continue;
                        const int shade = static_cast<int>(brightness * 255.0f);
                        // Row 0 is the bottom of the screen (NDC -1): flipped so the view reads upright
                        const ImVec2 min = { origin.x + static_cast<float>(x) * CELL, origin.y + static_cast<float>(rows - 1 - y) * CELL };
                        drawList->AddRectFilled(min, ImVec2(min.x + CELL, min.y + CELL), IM_COL32(shade, shade, shade, 255));
                    }
                }
                drawList->AddRect(origin, ImVec2(origin.x + static_cast<float>(columns) * CELL, origin.y + static_cast<float>(rows) * CELL), IM_COL32(110, 110, 110, 255));
                ImGui::Dummy(ImVec2(static_cast<float>(columns) * CELL, static_cast<float>(rows) * CELL));
            }
        }
        ImGui::Text("Depth: %s", blackBoard.Resources.IsSampleable(GraphImage::MAIN_DEPTH) ? "sampled" : "lazily allocated (nothing samples it)");
    }

    void GeometryPass::Shutdown(FrameBlackboard& blackBoard)
    {
        SURGE_PROFILE_FUNC("GeometryPass::Shutdown");
        mRHI->DestroySampler(mShadowSampler);
        for(ShadingPipelines& shading : mShading)
            DestroyShadingPipelines(shading);

        for(Uint i = 0; i < RHISettings::FRAMES_IN_FLIGHT; i++)
        {
            mRHI->DestroyBuffer(mLightUBOs[i]);
            mRHI->DestroyBuffer(mInstanceBuffers[i]);
            mRHI->DestroyBuffer(mSkinnedInstanceBuffers[i]);
            mRHI->DestroyBuffer(blackBoard.Resources.ShadowUBOs[i]);
            for(BufferHandle buffer : { mClusterLightBuffers[i], mClusterGridBuffers[i], mClusterIndexBuffers[i], mClusterUBOs[i] })
            {
                if(!buffer.IsNull())
                    mRHI->DestroyBuffer(buffer);
            }
        }

        for(Uint camera = 0; camera < CAMERA_COUNT; camera++)
        {
            mRHI->DestroyDescriptorSet(mFrameDescriptorSets[camera]);
            mRHI->DestroyDescriptorSet(mSkinnedFrameDescriptorSets[camera]);
        }
    }
}
