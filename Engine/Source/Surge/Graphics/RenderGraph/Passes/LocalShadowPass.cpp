// Copyright (c) - SurgeTechnologies - All rights reserved
#include "LocalShadowPass.hpp"
#include "Surge/Core/Profiler.hpp"
#include "Surge/Graphics/Renderer/Renderer.hpp"

#include "SurgeMath/Frustum.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>

namespace Surge
{
    namespace
    {
        constexpr Uint INITIAL_INSTANCE_CAPACITY = 256;
        constexpr Uint INITIAL_SKINNED_INSTANCE_CAPACITY = 16;

        // (Rid) Texels kept free along every tile edge: the 5x5 tent reaches 2.5 texels from its center, plus one for bilinear. The shader clamps
        // into that border, and the point light faces are drawn a little wider than 90 degrees so the clamped region still covers their cube face
        constexpr float TILE_BORDER_TEXELS = 3.5f;
        const glm::vec3 CUBE_FACE_DIRECTIONS[6] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
        const glm::vec3 CUBE_FACE_UPS[6] = { { 0, 1, 0 }, { 0, 1, 0 }, { 0, 0, -1 }, { 0, 0, 1 }, { 0, 1, 0 }, { 0, 1, 0 } };

        // FNV-1a, the light and caster state of a slot: equal hashes = its tiles are still right
        constexpr uint64_t FNV_OFFSET = 14695981039346656037ull;
        constexpr uint64_t FNV_PRIME = 1099511628211ull;
        void HashBytes(uint64_t& hash, const void* data, size_t size)
        {
            const Byte* bytes = static_cast<const Byte*>(data);
            for(size_t i = 0; i < size; i++)
            {
                hash ^= bytes[i];
                hash *= FNV_PRIME;
            }
        }

        // Arvo's world space box against the frustum, like ShadowPass
        bool IntersectsBox(const Frustum& frustum, const glm::vec3& center, const glm::vec3& extents)
        {
            for(const glm::vec4& plane : frustum.Planes)
            {
                const float radius = glm::dot(extents, glm::abs(glm::vec3(plane)));
                if(glm::dot(glm::vec3(plane), center) + plane.w < -radius)
                    return false;
            }
            return true;
        }

        bool SphereTouchesBox(const glm::vec3& sphereCenter, float radius, const glm::vec3& center, const glm::vec3& extents)
        {
            const glm::vec3 delta = glm::max(glm::abs(sphereCenter - center) - extents, glm::vec3(0.0f));
            return glm::dot(delta, delta) <= radius * radius;
        }

        glm::mat4 ShadowProjection(float tanHalfFov, float nearPlane, float farPlane)
        {
            glm::mat4 projection = glm::perspective(2.0f * glm::atan(tanHalfFov), 1.0f, nearPlane, farPlane);
            projection[1][1] *= -1; // Vulkan NDC Y flip, like the cameras: same winding, so back face culling keeps the same faces
            return projection;
        }
    }

    void LocalShadowPass::Setup(GraphicsRHI* rhi, FrameBlackboard& blackBoard)
    {
        mRHI = rhi;

        // A 1x1 placeholder keeps GeometryPass's descriptor valid until a light needs the real atlas (EnsureAtlas)
        ImageDesc atlasDesc = {};
        atlasDesc.Width = 1;
        atlasDesc.Height = 1;
        atlasDesc.Format = ImageFormat::D16_UNORM;
        atlasDesc.Usage = ImageUsage::DEPTH_ATTACHMENT | ImageUsage::SAMPLED;
        atlasDesc.GenerateImGuiID = true;
        atlasDesc.DebugName = "LocalShadowAtlas";
        blackBoard.LocalShadowAtlas = mRHI->CreateImage(atlasDesc);

        FramebufferDesc fbDesc = {};
        fbDesc.ColorAttachmentCount = 0;
        fbDesc.DepthAttachment.Handle = blackBoard.LocalShadowAtlas;
        fbDesc.DepthAttachment.Load = LoadOp::LOAD; // Cached tiles survive, the redrawn ones are cleared with CmdClearDepthRegion
        fbDesc.DepthAttachment.Store = StoreOp::STORE;
        fbDesc.HasDepth = true;
        fbDesc.Width = 1;
        fbDesc.Height = 1;
        fbDesc.DebugName = "LocalShadowPass Framebuffer";
        mFramebuffer = mRHI->CreateFramebuffer(fbDesc);

        // Same shaders as the cascades (one view projection push constant, pancaking), own render pass
        PipelineDesc desc = {};
        desc.Shader_ = mContext.Shaders->Get("Shadow.glsl");
        desc.Raster.Topo = Topology::TRIANGLE_LIST;
        desc.Raster.Polygon = PolygonMode::FILL;
        desc.Raster.Cull = CullMode::BACK;
        desc.Raster.DepthBiasEnable = true;
        desc.Stencil.Enable = false;
        desc.Depth.TestEnable = true;
        desc.Depth.WriteEnable = true;
        desc.Depth.Op = CompareOp::LESS_OR_EQUAL;
        desc.Blend.Enable = false;
        desc.TargetSwapchain = false;
        desc.TargetFramebuffer = mFramebuffer;
        desc.DebugName = "LocalShadowPass";
        mPipeline = mRHI->CreatePipeline(desc);
        desc.Shader_ = mContext.Shaders->Get("ShadowSkinned.glsl");
        desc.DebugName = "LocalShadowPassSkinned";
        mSkinnedPipeline = mRHI->CreatePipeline(desc);

        mInstanceSet = mRHI->CreateDescriptorSet(mPipeline, DescriptorSetSlot::ZERO, DescriptorUpdateFrequency::DYNAMIC, "LocalShadowInstances [Set0]");
        mSkinnedInstanceSet = mRHI->CreateDescriptorSet(mSkinnedPipeline, DescriptorSetSlot::ZERO, DescriptorUpdateFrequency::DYNAMIC, "LocalShadowSkinnedInstances [Set0]");
        for(Uint i = 0; i < RHISettings::FRAMES_IN_FLIGHT; i++)
        {
            EnsureInstanceCapacity(i, INITIAL_INSTANCE_CAPACITY, INITIAL_SKINNED_INSTANCE_CAPACITY);

            BufferDesc uboDesc = {};
            uboDesc.Usage = BufferUsage::UNIFORM;
            uboDesc.HostVisible = true;
            uboDesc.Size = sizeof(LocalShadowUBO);
            uboDesc.DebugName = std::format("LocalShadowUBO Frame: {}", i);
            blackBoard.LocalShadowUBOs[i] = mRHI->CreateBuffer(uboDesc);
            mRHI->UploadBuffer(blackBoard.LocalShadowUBOs[i], &mUBOData, sizeof(LocalShadowUBO), 0);

            std::array<DescriptorWrite, 2> skinnedWrites = {};
            skinnedWrites[0].Binding = 0;
            skinnedWrites[0].Type = DescriptorType::STORAGE_BUFFER;
            skinnedWrites[0].Buffer = mSkinnedInstanceBuffers[i];
            skinnedWrites[1].Binding = 1;
            skinnedWrites[1].Type = DescriptorType::STORAGE_BUFFER;
            skinnedWrites[1].Buffer = blackBoard.SkinBuffers[i];
            skinnedWrites[1].BufferRange = sizeof(SkinMatrix) * blackBoard.SkinBufferCapacity[i];
            mRHI->UpdateDescriptorSet(mSkinnedInstanceSet, skinnedWrites.data(), static_cast<Uint>(skinnedWrites.size()), i);
            mSkinBufferVersion[i] = blackBoard.SkinBufferVersion[i];

            DescriptorWrite staticWrite = {};
            staticWrite.Binding = 0;
            staticWrite.Type = DescriptorType::STORAGE_BUFFER;
            staticWrite.Buffer = mInstanceBuffers[i];
            mRHI->UpdateDescriptorSet(mInstanceSet, &staticWrite, 1, i);
        }

        mCandidates.reserve(16);
        mCasters.reserve(INITIAL_INSTANCE_CAPACITY);
        mInstanceData.reserve(INITIAL_INSTANCE_CAPACITY);
        mImageWrites.push_back(blackBoard.LocalShadowAtlas);
    }

    void LocalShadowPass::EnsureInstanceCapacity(Uint frameIndex, Uint staticCount, Uint skinnedCount)
    {
        const auto grow = [this, frameIndex](BufferHandle& buffer, Uint& capacity, Uint needed, Uint initial, uint64_t stride, DescriptorSetHandle set, const char* name)
        {
            if(needed <= capacity && !buffer.IsNull())
                return;

            Uint newCapacity = std::max(capacity, initial);
            while(newCapacity < needed)
                newCapacity *= 2;

            if(!buffer.IsNull())
                mRHI->DestroyBuffer(buffer); // Deferred, the previous use of this frame slot has already retired

            BufferDesc desc = {};
            desc.Usage = BufferUsage::STORAGE;
            desc.HostVisible = true;
            desc.Size = stride * newCapacity;
            desc.DebugName = std::format("{} Frame: {}", name, frameIndex);
            buffer = mRHI->CreateBuffer(desc);

            const bool resized = capacity != 0;
            capacity = newCapacity;
            if(resized)
            {
                DescriptorWrite write = {};
                write.Binding = 0;
                write.Type = DescriptorType::STORAGE_BUFFER;
                write.Buffer = buffer;
                mRHI->UpdateDescriptorSet(set, &write, 1, frameIndex);
            }
        };

        grow(mInstanceBuffers[frameIndex], mInstanceCapacity[frameIndex], staticCount, INITIAL_INSTANCE_CAPACITY, sizeof(glm::mat4), mInstanceSet, "LocalShadowInstances");
        grow(mSkinnedInstanceBuffers[frameIndex], mSkinnedInstanceCapacity[frameIndex], skinnedCount, INITIAL_SKINNED_INSTANCE_CAPACITY, sizeof(SkinnedInstance), mSkinnedInstanceSet, "LocalShadowSkinnedInstances");
    }

    void LocalShadowPass::UpdateSkinDescriptors(const FrameContext& ctx, const FrameBlackboard& blackBoard)
    {
        if(mSkinBufferVersion[ctx.FrameIndex] == blackBoard.SkinBufferVersion[ctx.FrameIndex])
            return;

        DescriptorWrite write = {};
        write.Binding = 1;
        write.Type = DescriptorType::STORAGE_BUFFER;
        write.Buffer = blackBoard.SkinBuffers[ctx.FrameIndex];
        write.BufferRange = sizeof(SkinMatrix) * blackBoard.SkinBufferCapacity[ctx.FrameIndex];
        mRHI->UpdateDescriptorSet(mSkinnedInstanceSet, &write, 1, ctx.FrameIndex);
        mSkinBufferVersion[ctx.FrameIndex] = blackBoard.SkinBufferVersion[ctx.FrameIndex];
    }

    void LocalShadowPass::EnsureAtlas(FrameBlackboard& blackBoard, Uint resolution)
    {
        // Halved until the device takes it (Vulkan guarantees 4096), a multiple of the tile grid so every tile has the same size
        resolution = glm::clamp(resolution, LocalShadowSettings::MIN_ATLAS_RESOLUTION, LocalShadowSettings::MAX_ATLAS_RESOLUTION);
        while(resolution > mRHI->GetMaxImageDimension2D() && resolution > LocalShadowSettings::MIN_ATLAS_RESOLUTION)
            resolution /= 2;
        if(resolution == mResolution)
            return;

        mResolution = resolution;
        mTileSize = resolution / LOCAL_SHADOW_TILES_PER_ROW;
        mRHI->ResizeImage(blackBoard.LocalShadowAtlas, resolution, resolution); // Same handle, the old image goes through the deletion queue
        mRHI->ResizeFramebuffer(mFramebuffer, resolution, resolution, false);
        blackBoard.LocalShadowAtlasVersion++; // GeometryPass rewrites its binding (new image view)
        for(Slot& slot : mSlots)
            slot.Valid = false; // The new image holds nothing
    }

    void LocalShadowPass::GatherCasters(const FrameBlackboard& blackBoard)
    {
        // World transform + AABB of every shadow casting submesh, shared by every light and face (same as ShadowPass::GatherCasters)
        mCasters.clear();
        for(const MeshSubmitCmd& cmd : blackBoard.MeshList)
        {
            if(!cmd.DropShadow)
                continue;

            const bool skinned = cmd.SkinOffset != INVALID_SKIN_OFFSET;
            const Vector<Submesh>& submeshes = cmd.Mesh_->GetSubmeshes();
            for(Uint i = 0; i < static_cast<Uint>(submeshes.size()); i++)
            {
                const Submesh& submesh = submeshes[i];
                const glm::mat4 transform = skinned ? cmd.Transform : cmd.Transform * submesh.Transform;
                const AABB& bounds = skinned ? cmd.SkinBounds : submesh.BoundingBox;
                const glm::vec3 localCenter = (bounds.Min + bounds.Max) * 0.5f;
                const glm::vec3 localExtents = (bounds.Max - bounds.Min) * 0.5f;
                const glm::mat3 basis = glm::mat3(transform);
                const glm::vec3 center = glm::vec3(transform * glm::vec4(localCenter, 1.0f));
                const glm::vec3 extents = glm::abs(basis[0]) * localExtents.x + glm::abs(basis[1]) * localExtents.y + glm::abs(basis[2]) * localExtents.z;
                mCasters.push_back({ transform, center, extents, cmd.Mesh_, i, cmd.SkinOffset });
            }
        }
    }

    void LocalShadowPass::PickLights(const FrameBlackboard& blackBoard)
    {
        // (Rid) The lights worth a shadow: CastShadows, touching the view, the largest on screen first (radius over distance)
        mCandidates.clear();
        const Frustum frustum(blackBoard.ViewProjection);
        for(Uint i = 0; i < static_cast<Uint>(blackBoard.LightList.size()); i++)
        {
            const LightSubmitCmd& cmd = blackBoard.LightList[i];
            if(!cmd.CastShadows || cmd.GPULight.PositionType.w == static_cast<float>(LightType::DIRECTIONAL) || cmd.GPULight.Radius <= 0.0f)
                continue;

            const glm::vec4 sphere = GetLightBoundingSphere(cmd.GPULight);
            if(!frustum.IntersectsSphere(glm::vec3(sphere), sphere.w))
                continue;

            const float distance = glm::length(glm::vec3(sphere) - blackBoard.CameraPosition);
            mCandidates.push_back({ i, sphere.w / std::max(distance - sphere.w, 0.5f), 0 }); // Inside the sphere: the highest scores
        }

        std::sort(mCandidates.begin(), mCandidates.end(), [](const Candidate& a, const Candidate& b) { return a.Score > b.Score; });
        const Uint maxLights = std::min(blackBoard.LocalShadows.MaxShadowedLights, MAX_LOCAL_SHADOWS);
        if(mCandidates.size() > maxLights)
            mCandidates.resize(maxLights);
    }

    void LocalShadowPass::AssignSlots(const FrameBlackboard& blackBoard)
    {
        // A light keeps its slot while it stays picked, and the slot keeps its tiles after the light leaves: when it comes back (camera turned
        // around) the cached shadow is still there. Slots are only taken over when a new light needs one, unowned ones first
        constexpr Uint NO_SLOT = UINT32_MAX;
        for(Slot& slot : mSlots)
            slot.Used = false;

        for(Candidate& candidate : mCandidates)
        {
            candidate.SlotIndex = NO_SLOT;
            const Uint id = blackBoard.LightList[candidate.LightIndex].ID;
            for(Uint s = 0; s < MAX_LOCAL_SHADOWS; s++)
            {
                if(mSlots[s].Owned && mSlots[s].LightID == id && !mSlots[s].Used)
                {
                    mSlots[s].Used = true;
                    candidate.SlotIndex = s;
                    break;
                }
            }
        }

        for(Candidate& candidate : mCandidates)
        {
            if(candidate.SlotIndex != NO_SLOT)
                continue;

            int free = -1;
            for(Uint s = 0; s < MAX_LOCAL_SHADOWS && free < 0; s++)
            {
                if(!mSlots[s].Used && !mSlots[s].Owned)
                    free = static_cast<int>(s);
            }
            for(Uint s = 0; s < MAX_LOCAL_SHADOWS && free < 0; s++)
            {
                if(!mSlots[s].Used)
                    free = static_cast<int>(s);
            }
            SG_ASSERT(free >= 0, "[LocalShadowPass] More picked lights than slots");

            Slot& slot = mSlots[free];
            slot = Slot {};
            slot.LightID = blackBoard.LightList[candidate.LightIndex].ID;
            slot.Owned = true;
            slot.Used = true;
            candidate.SlotIndex = static_cast<Uint>(free);
        }
    }

    uint64_t LocalShadowPass::HashCastersInRange(const glm::vec3& position, float radius) const
    {
        uint64_t hash = FNV_OFFSET;
        for(const Caster& caster : mCasters)
        {
            if(!SphereTouchesBox(position, radius, caster.Center, caster.Extents))
                continue;

            // An animated caster moves in place: its pose isn't in the hash, so a skinned mesh in range redraws the light every frame
            HashBytes(hash, &caster.Mesh_, sizeof(caster.Mesh_));
            HashBytes(hash, &caster.SubmeshIndex, sizeof(caster.SubmeshIndex));
            HashBytes(hash, &caster.Transform, sizeof(caster.Transform));
            if(caster.SkinOffset != INVALID_SKIN_OFFSET)
                return 0; // Never equal to a stored hash (FNV of anything is never exactly 0 in practice), always dirty
        }
        return hash;
    }

    void LocalShadowPass::BuildSlotData(const LightSubmitCmd& light, Uint slotIndex, LocalShadowData& data) const
    {
        const Light& gpu = light.GPULight;
        const glm::vec3 position = glm::vec3(gpu.PositionType);
        const bool point = gpu.PositionType.w == static_cast<float>(LightType::POINT);
        const float farPlane = std::max(gpu.Radius, 0.1f);
        const float nearPlane = glm::clamp(farPlane * 0.002f, 0.02f, 0.5f);
        const float tileSize = static_cast<float>(mTileSize);
        const float borderScale = tileSize / (tileSize - 2.0f * TILE_BORDER_TEXELS); // Widens the frustum so the clamped border stays covered

        float tanHalfFov;
        if(point)
        {
            tanHalfFov = borderScale; // 90 degrees + the border
            const glm::mat4 projection = ShadowProjection(tanHalfFov, nearPlane, farPlane);
            for(Uint face = 0; face < LOCAL_SHADOW_TILES_PER_LIGHT; face++)
                data.Faces[face] = projection * glm::lookAt(position, position + CUBE_FACE_DIRECTIONS[face], CUBE_FACE_UPS[face]);
        }
        else
        {
            // Spot: the outer cone from the shader's cone terms (scale = 1 / (cosInner - cosOuter), offset = -cosOuter * scale)
            const glm::vec3 direction = glm::normalize(glm::vec3(gpu.DirectionScale));
            const float cosOuter = glm::clamp(-gpu.ConeOffset / std::max(gpu.DirectionScale.w, 1e-4f), 0.05f, 1.0f);
            tanHalfFov = std::min(glm::tan(glm::acos(cosOuter)), 12.0f) * borderScale;
            const glm::vec3 up = glm::abs(direction.y) > 0.99f ? glm::vec3(1.0f, 0.0f, 0.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
            data.Faces[0] = ShadowProjection(tanHalfFov, nearPlane, farPlane) * glm::lookAt(position, position + direction, up);
            for(Uint face = 1; face < LOCAL_SHADOW_TILES_PER_LIGHT; face++)
                data.Faces[face] = data.Faces[0];
        }

        // One shadow texel spans 2 * tan(half fov) / tileSize world units per unit of distance: the shader scales the offset by its distance
        data.PositionTile = glm::vec4(position, static_cast<float>(slotIndex * LOCAL_SHADOW_TILES_PER_LIGHT));
        data.Params = glm::vec4(point ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f);
        data.Params.y = light.ShadowBias * (2.0f * tanHalfFov / tileSize);
    }

    void LocalShadowPass::QueueTileDraws(Uint slotIndex)
    {
        const LocalShadowData& data = mSlots[slotIndex].Data;
        const bool point = data.Params.x > 0.5f;
        const Uint faces = point ? LOCAL_SHADOW_TILES_PER_LIGHT : 1;
        for(Uint face = 0; face < faces; face++)
        {
            TileDraw tile = { slotIndex * LOCAL_SHADOW_TILES_PER_LIGHT + face, data.Faces[face], static_cast<Uint>(mDraws.size()), 0 };
            const Frustum frustum(data.Faces[face]);
            for(const Caster& caster : mCasters)
            {
                if(!IntersectsBox(frustum, caster.Center, caster.Extents))
                    continue;

                if(caster.SkinOffset != INVALID_SKIN_OFFSET)
                {
                    mDraws.push_back({ caster.Mesh_, caster.SubmeshIndex, static_cast<Uint>(mSkinnedInstanceData.size()), true });
                    mSkinnedInstanceData.push_back({ caster.Transform, caster.SkinOffset, {} });
                }
                else
                {
                    mDraws.push_back({ caster.Mesh_, caster.SubmeshIndex, static_cast<Uint>(mInstanceData.size()), false });
                    mInstanceData.push_back(caster.Transform);
                }
            }
            tile.DrawCount = static_cast<Uint>(mDraws.size()) - tile.FirstDraw;
            mTileDraws.push_back(tile);
        }
    }

    void LocalShadowPass::Prepare(const FrameContext& ctx, FrameBlackboard& blackBoard)
    {
        SURGE_PROFILE_FUNC("LocalShadowPass::Prepare");
        mTileDraws.clear();
        mDraws.clear();
        mInstanceData.clear();
        mSkinnedInstanceData.clear();
        mShadowedThisFrame = 0;
        mRedrawnThisFrame = 0;

        const LocalShadowSettings& settings = blackBoard.LocalShadows;
        if(ResolveShadingModel(blackBoard.Lighting.Shading) != ShadingModel::FULL_PBR || settings.MaxShadowedLights == 0)
            return; // Every light keeps ShadowIndex -1

        PickLights(blackBoard);
        if(mCandidates.empty())
            return;

        EnsureAtlas(blackBoard, settings.AtlasResolution);
        GatherCasters(blackBoard);
        AssignSlots(blackBoard);

        // Settings that change every tile (bias, filter) are in the light hash, so editing them redraws everything over a few frames
        Uint updatesLeft = std::max(settings.UpdatesPerFrame, 1u);
        for(int pass = 0; pass < 2; pass++) // Lights without any shadow yet first, then stale ones
        {
            for(const Candidate& candidate : mCandidates)
            {
                Slot& slot = mSlots[candidate.SlotIndex];
                if((pass == 0) == slot.Valid || updatesLeft == 0)
                    continue;

                const LightSubmitCmd& light = blackBoard.LightList[candidate.LightIndex];
                uint64_t lightHash = FNV_OFFSET;
                HashBytes(lightHash, &light.GPULight.PositionType, sizeof(glm::vec4));
                HashBytes(lightHash, &light.GPULight.DirectionScale, sizeof(glm::vec4));
                HashBytes(lightHash, &light.GPULight.ConeOffset, sizeof(float));
                HashBytes(lightHash, &light.GPULight.Radius, sizeof(float));
                HashBytes(lightHash, &light.ShadowBias, sizeof(float));
                HashBytes(lightHash, &settings, sizeof(LocalShadowSettings));
                HashBytes(lightHash, &mResolution, sizeof(mResolution));
                const uint64_t casterHash = HashCastersInRange(glm::vec3(light.GPULight.PositionType), light.GPULight.Radius);
                if(slot.Valid && slot.LightHash == lightHash && slot.CasterHash == casterHash && casterHash != 0)
                    continue;

                BuildSlotData(light, candidate.SlotIndex, slot.Data);
                slot.Data.Params.y *= settings.NormalBias;
                slot.LightHash = lightHash;
                slot.CasterHash = casterHash;
                slot.Valid = true;
                QueueTileDraws(candidate.SlotIndex);
                mRedrawnThisFrame++;
                updatesLeft--;
            }
        }

        // Every picked light with a finished slot samples it, with the matrices its tiles were drawn with
        for(const Candidate& candidate : mCandidates)
        {
            const Uint slotIndex = candidate.SlotIndex;
            if(!mSlots[slotIndex].Valid)
                continue; // Still waiting for its first draw: unshadowed this frame

            blackBoard.LightList[candidate.LightIndex].GPULight.ShadowIndex = static_cast<int>(slotIndex);
            mUBOData.Shadows[slotIndex] = mSlots[slotIndex].Data;
            mShadowedThisFrame++;
        }
        const int filterSize = settings.FilterSize == 1 || settings.FilterSize == 5 ? settings.FilterSize : 3;
        mUBOData.Atlas = glm::vec4(1.0f / static_cast<float>(LOCAL_SHADOW_TILES_PER_ROW), 1.0f / static_cast<float>(mResolution),
                                   TILE_BORDER_TEXELS / static_cast<float>(mTileSize), static_cast<float>(filterSize));
        mRHI->UploadBuffer(blackBoard.LocalShadowUBOs[ctx.FrameIndex], &mUBOData, sizeof(LocalShadowUBO), 0);

        if(mTileDraws.empty())
            return;

        UpdateSkinDescriptors(ctx, blackBoard);
        EnsureInstanceCapacity(ctx.FrameIndex, static_cast<Uint>(mInstanceData.size()), static_cast<Uint>(mSkinnedInstanceData.size()));
        if(!mInstanceData.empty())
            mRHI->UploadBuffer(mInstanceBuffers[ctx.FrameIndex], mInstanceData.data(), static_cast<Uint>(sizeof(glm::mat4) * mInstanceData.size()), 0);
        if(!mSkinnedInstanceData.empty())
            mRHI->UploadBuffer(mSkinnedInstanceBuffers[ctx.FrameIndex], mSkinnedInstanceData.data(), static_cast<Uint>(sizeof(SkinnedInstance) * mSkinnedInstanceData.size()), 0);
    }

    void LocalShadowPass::Execute(const FrameContext& ctx, const FrameBlackboard& blackBoard)
    {
        SURGE_PROFILE_FUNC("LocalShadowPass::Execute");
        if(mTileDraws.empty())
        {
            // Nothing redrawn: the cached tiles (or the placeholder) are sampled as they are
            mRHI->CmdTransitionImageLayout(ctx, blackBoard.LocalShadowAtlas, ImageUsage::SAMPLED);
            return;
        }

        const LocalShadowSettings& settings = blackBoard.LocalShadows;
        mRHI->CmdTransitionImageLayout(ctx, blackBoard.LocalShadowAtlas, ImageUsage::DEPTH_ATTACHMENT); // LOAD expects the attachment layout
        mRHI->CmdBeginRenderPass(ctx, mFramebuffer);

        int boundPipeline = -1; // 0 = static, 1 = skinned
        const Mesh* boundMesh = nullptr;
        for(const TileDraw& tile : mTileDraws)
        {
            const Uint x = (tile.Tile % LOCAL_SHADOW_TILES_PER_ROW) * mTileSize;
            const Uint y = (tile.Tile / LOCAL_SHADOW_TILES_PER_ROW) * mTileSize;
            mRHI->CmdSetViewport(ctx, x, y, mTileSize, mTileSize);
            mRHI->CmdClearDepthRegion(ctx, x, y, mTileSize, mTileSize);

            int pushedFor = -1; // The view projection is pushed again whenever the pipeline switches inside a tile
            for(Uint d = tile.FirstDraw; d < tile.FirstDraw + tile.DrawCount; d++)
            {
                const CasterDraw& draw = mDraws[d];
                const int kind = draw.Skinned ? 1 : 0;
                const PipelineHandle pipeline = draw.Skinned ? mSkinnedPipeline : mPipeline;
                if(boundPipeline != kind)
                {
                    mRHI->CmdBindPipeline(ctx, pipeline);
                    mRHI->CmdBindDescriptorSet(ctx, pipeline, draw.Skinned ? mSkinnedInstanceSet : mInstanceSet, DescriptorSetSlot::ZERO);
                    mRHI->CmdSetDepthBias(ctx, settings.DepthBiasConstant, 0.0f, settings.DepthBiasSlope);
                    boundPipeline = kind;
                    pushedFor = -1;
                }
                if(pushedFor != kind)
                {
                    mRHI->CmdPushConstants(ctx, pipeline, ShaderType::VERTEX | ShaderType::FRAGMENT, 0, sizeof(glm::mat4), &tile.ViewProjection);
                    pushedFor = kind;
                }
                if(draw.Mesh_ != boundMesh)
                {
                    mRHI->CmdBindVertexBuffer(ctx, draw.Mesh_->GetVertexBuffer());
                    mRHI->CmdBindIndexBuffer(ctx, draw.Mesh_->GetIndexBuffer());
                    boundMesh = draw.Mesh_;
                }

                const Submesh& submesh = draw.Mesh_->GetSubmeshes()[draw.SubmeshIndex];
                mRHI->CmdDrawIndexed(ctx, submesh.IndexCount, 1, submesh.BaseIndex, submesh.BaseVertex, draw.Instance);
            }
        }

        mRHI->CmdEndRenderPass(ctx, mFramebuffer);
        mRHI->CmdTransitionImageLayout(ctx, blackBoard.LocalShadowAtlas, ImageUsage::SAMPLED);
    }

    void LocalShadowPass::Resize(Uint /*width*/, Uint /*height*/, FrameBlackboard& /*blackBoard*/) {}

    void LocalShadowPass::RenderStatsViaImGui(FrameBlackboard& blackBoard)
    {
        if(mResolution == 0 || blackBoard.LocalShadows.MaxShadowedLights == 0)
            return;

        ImGui::SeparatorText("Local Shadows");
        ImGui::Text("Atlas: %ux%u D16 (%.1f MB), tiles of %u", mResolution, mResolution, static_cast<double>(mResolution) * mResolution * 2.0 / (1024.0 * 1024.0), mTileSize);
        ImGui::Text("Shadowed lights: %u, redrawn this frame: %u", mShadowedThisFrame, mRedrawnThisFrame);
        ImGui::Text("Tiles drawn: %u, caster draws: %u", static_cast<Uint>(mTileDraws.size()), static_cast<Uint>(mDraws.size()));
    }

    void LocalShadowPass::Shutdown(FrameBlackboard& blackBoard)
    {
        mRHI->DestroyFramebuffer(mFramebuffer);
        mRHI->DestroyImage(blackBoard.LocalShadowAtlas);
        mRHI->DestroyPipeline(mPipeline);
        mRHI->DestroyPipeline(mSkinnedPipeline);
        mRHI->DestroyDescriptorSet(mInstanceSet);
        mRHI->DestroyDescriptorSet(mSkinnedInstanceSet);
        for(Uint i = 0; i < RHISettings::FRAMES_IN_FLIGHT; i++)
        {
            mRHI->DestroyBuffer(mInstanceBuffers[i]);
            mRHI->DestroyBuffer(mSkinnedInstanceBuffers[i]);
            mRHI->DestroyBuffer(blackBoard.LocalShadowUBOs[i]);
        }
    }
}
