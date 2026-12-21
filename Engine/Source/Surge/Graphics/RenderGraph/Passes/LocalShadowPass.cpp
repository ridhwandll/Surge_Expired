// Copyright (c) - SurgeTechnologies - All rights reserved
#include "LocalShadowPass.hpp"
#include "Surge/Core/Profiler.hpp"
#include "Surge/Graphics/HighLevel/Material.hpp"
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
        blackBoard.Resources.Set(GraphImage::LOCAL_SHADOW_ATLAS, mRHI->CreateImage(atlasDesc));

        FramebufferDesc fbDesc = {};
        fbDesc.ColorAttachmentCount = 0;
        fbDesc.DepthAttachment.Handle = blackBoard.Resources.Get(GraphImage::LOCAL_SHADOW_ATLAS);
        fbDesc.DepthAttachment.Load = LoadOp::LOAD; // Cached tiles survive, the redrawn ones are cleared with CmdClearDepthRegion
        fbDesc.DepthAttachment.Store = StoreOp::STORE;
        fbDesc.HasDepth = true;
        fbDesc.Width = 1;
        fbDesc.Height = 1;
        fbDesc.DebugName = "LocalShadowPass Framebuffer";
        mFramebuffer = mRHI->CreateFramebuffer(fbDesc);

        mPipelines.Setup(mRHI, *mContext.Shaders, mFramebuffer, "LocalShadowPass");

        mInstanceSet = mRHI->CreateDescriptorSet(mPipelines.Get(0), DescriptorSetSlot::ZERO, DescriptorUpdateFrequency::DYNAMIC, "LocalShadowInstances [Set0]");
        mSkinnedInstanceSet = mRHI->CreateDescriptorSet(mPipelines.Get(SHADOW_SKINNED), DescriptorSetSlot::ZERO, DescriptorUpdateFrequency::DYNAMIC, "LocalShadowSkinnedInstances [Set0]");
        for(Uint i = 0; i < RHISettings::FRAMES_IN_FLIGHT; i++)
        {
            EnsureInstanceCapacity(i, INITIAL_INSTANCE_CAPACITY, INITIAL_SKINNED_INSTANCE_CAPACITY);

            BufferDesc uboDesc = {};
            uboDesc.Usage = BufferUsage::UNIFORM;
            uboDesc.HostVisible = true;
            uboDesc.Size = sizeof(LocalShadowUBO);
            uboDesc.DebugName = std::format("LocalShadowUBO Frame: {}", i);
            blackBoard.Resources.LocalShadowUBOs[i] = mRHI->CreateBuffer(uboDesc);
            mRHI->UploadBuffer(blackBoard.Resources.LocalShadowUBOs[i], &mUBOData, sizeof(LocalShadowUBO), 0);

            std::array<DescriptorWrite, 2> skinnedWrites = {};
            skinnedWrites[0].Binding = 0;
            skinnedWrites[0].Type = DescriptorType::STORAGE_BUFFER;
            skinnedWrites[0].Buffer = mSkinnedInstanceBuffers[i];
            skinnedWrites[1].Binding = 1;
            skinnedWrites[1].Type = DescriptorType::STORAGE_BUFFER;
            skinnedWrites[1].Buffer = blackBoard.Resources.SkinBuffers[i];
            skinnedWrites[1].BufferRange = sizeof(SkinMatrix) * blackBoard.Resources.SkinBufferCapacity[i];
            mRHI->UpdateDescriptorSet(mSkinnedInstanceSet, skinnedWrites.data(), static_cast<Uint>(skinnedWrites.size()), i);
            mSkinBufferVersion[i] = blackBoard.Resources.SkinBufferVersion[i];

            DescriptorWrite staticWrite = {};
            staticWrite.Binding = 0;
            staticWrite.Type = DescriptorType::STORAGE_BUFFER;
            staticWrite.Buffer = mInstanceBuffers[i];
            mRHI->UpdateDescriptorSet(mInstanceSet, &staticWrite, 1, i);
        }

        mCandidates.reserve(16);
        mCasters.reserve(INITIAL_INSTANCE_CAPACITY);
        mInstanceData.reserve(INITIAL_INSTANCE_CAPACITY);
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
        grow(mSkinnedInstanceBuffers[frameIndex], mSkinnedInstanceCapacity[frameIndex], skinnedCount, INITIAL_SKINNED_INSTANCE_CAPACITY, sizeof(ShadowSkinnedInstance), mSkinnedInstanceSet, "LocalShadowSkinnedInstances");
    }

    void LocalShadowPass::UpdateSkinDescriptors(const FrameContext& ctx, const FrameBlackboard& blackBoard)
    {
        if(mSkinBufferVersion[ctx.FrameIndex] == blackBoard.Resources.SkinBufferVersion[ctx.FrameIndex])
            return;

        DescriptorWrite write = {};
        write.Binding = 1;
        write.Type = DescriptorType::STORAGE_BUFFER;
        write.Buffer = blackBoard.Resources.SkinBuffers[ctx.FrameIndex];
        write.BufferRange = sizeof(SkinMatrix) * blackBoard.Resources.SkinBufferCapacity[ctx.FrameIndex];
        mRHI->UpdateDescriptorSet(mSkinnedInstanceSet, &write, 1, ctx.FrameIndex);
        mSkinBufferVersion[ctx.FrameIndex] = blackBoard.Resources.SkinBufferVersion[ctx.FrameIndex];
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
        mRHI->ResizeImage(blackBoard.Resources.Get(GraphImage::LOCAL_SHADOW_ATLAS), resolution, resolution); // Same handle, the old image goes through the deletion queue
        mRHI->ResizeFramebuffer(mFramebuffer, resolution, resolution, false);
        blackBoard.Resources.LocalShadowAtlasVersion++; // GeometryPass rewrites its binding (new image view)
        for(Slot& slot : mSlots)
            slot.Valid = false; // The new image holds nothing
    }

    void LocalShadowPass::PickLights(const FrameBlackboard& blackBoard)
    {
        // (Rid) The lights worth a shadow: CastShadows, touching the view, the largest on screen first (radius over distance)
        mCandidates.clear();
        const Frustum frustum(blackBoard.Camera.ViewProjection);
        for(Uint i = 0; i < static_cast<Uint>(blackBoard.Submissions.LightList.size()); i++)
        {
            const LightSubmitCmd& cmd = blackBoard.Submissions.LightList[i];
            if(!cmd.CastShadows || cmd.GPULight.PositionType.w == static_cast<float>(LightType::DIRECTIONAL) || cmd.GPULight.Radius <= 0.0f)
                continue;

            const glm::vec4 sphere = GetLightBoundingSphere(cmd.GPULight);
            if(!frustum.IntersectsSphere(glm::vec3(sphere), sphere.w))
                continue;

            const float distance = glm::length(glm::vec3(sphere) - blackBoard.Camera.Position);
            mCandidates.push_back({ i, sphere.w / std::max(distance - sphere.w, 0.5f), 0 }); // Inside the sphere: the highest scores
        }

        std::sort(mCandidates.begin(), mCandidates.end(), [](const Candidate& a, const Candidate& b) { return a.Score > b.Score; });
        const Uint maxLights = std::min(blackBoard.Settings.LocalShadows.MaxShadowedLights, MAX_LOCAL_SHADOWS);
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
            const Uint id = blackBoard.Submissions.LightList[candidate.LightIndex].ID;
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
            slot.LightID = blackBoard.Submissions.LightList[candidate.LightIndex].ID;
            slot.Owned = true;
            slot.Used = true;
            candidate.SlotIndex = static_cast<Uint>(free);
        }
    }

    uint64_t LocalShadowPass::HashCastersInRange(const glm::vec3& position, float radius) const
    {
        uint64_t hash = FNV_OFFSET;
        for(const ShadowCaster& caster : mCasters)
        {
            if(!SphereTouchesBox(position, radius, caster.Center, caster.Extents))
                continue;

            // An animated caster moves in place: its pose isn't in the hash, so a skinned mesh in range redraws the light every frame
            HashBytes(hash, &caster.Mesh_, sizeof(caster.Mesh_));
            HashBytes(hash, &caster.SubmeshIndex, sizeof(caster.SubmeshIndex));
            HashBytes(hash, &caster.Lod, sizeof(caster.Lod)); // A level switch as the camera moves redraws the light once
            HashBytes(hash, &caster.Transform, sizeof(caster.Transform));
            HashBytes(hash, &caster.Variant, sizeof(caster.Variant));
            HashBytes(hash, &caster.ClothVersion, sizeof(caster.ClothVersion)); // Stays the same while a cloth rests
            if(caster.Cutout) // Its holes: a script fading Opacity or AlphaCutoff reshapes the shadow
                HashBytes(hash, caster.Cutout->GetCPUData().As<Byte>(), caster.Cutout->GetCPUData().GetSize());
            if(caster.IsSkinned())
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
            for(const ShadowCaster& caster : mCasters)
            {
                if(!IntersectsBox(frustum, caster.Center, caster.Extents))
                    continue;

                const bool skinned = caster.IsSkinned();
                const Uint instance = static_cast<Uint>(skinned ? mSkinnedInstanceData.size() : mInstanceData.size());
                if(skinned)
                    mSkinnedInstanceData.push_back({ caster.Transform, caster.SkinOffset, {} });
                else
                    mInstanceData.push_back(caster.Transform);
                mDraws.push_back({ caster.Mesh_, caster.Cutout, caster.SubmeshIndex, instance, 1, caster.Variant, caster.ClothVertex, caster.Lod });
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

        const LocalShadowSettings& settings = blackBoard.Settings.LocalShadows;
        if(ResolveShadingModel(blackBoard.Settings.Lighting.Shading) != ShadingModel::FULL_PBR || settings.MaxShadowedLights == 0)
            return; // Every light keeps ShadowIndex -1

        PickLights(blackBoard);
        if(mCandidates.empty())
            return;

        EnsureAtlas(blackBoard, settings.AtlasResolution);
        GatherShadowCasters(blackBoard, mPipelines, mCasters);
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

                const LightSubmitCmd& light = blackBoard.Submissions.LightList[candidate.LightIndex];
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

            blackBoard.Submissions.LightList[candidate.LightIndex].GPULight.ShadowIndex = static_cast<int>(slotIndex);
            mUBOData.Shadows[slotIndex] = mSlots[slotIndex].Data;
            mShadowedThisFrame++;
        }
        const int filterSize = settings.FilterSize == 1 || settings.FilterSize == 5 ? settings.FilterSize : 3;
        mUBOData.Atlas = glm::vec4(1.0f / static_cast<float>(LOCAL_SHADOW_TILES_PER_ROW), 1.0f / static_cast<float>(mResolution),
                                   TILE_BORDER_TEXELS / static_cast<float>(mTileSize), static_cast<float>(filterSize));
        mRHI->UploadBuffer(blackBoard.Resources.LocalShadowUBOs[ctx.FrameIndex], &mUBOData, sizeof(LocalShadowUBO), 0);

        if(mTileDraws.empty())
            return;

        UpdateSkinDescriptors(ctx, blackBoard);
        EnsureInstanceCapacity(ctx.FrameIndex, static_cast<Uint>(mInstanceData.size()), static_cast<Uint>(mSkinnedInstanceData.size()));
        if(!mInstanceData.empty())
            mRHI->UploadBuffer(mInstanceBuffers[ctx.FrameIndex], mInstanceData.data(), static_cast<Uint>(sizeof(glm::mat4) * mInstanceData.size()), 0);
        if(!mSkinnedInstanceData.empty())
            mRHI->UploadBuffer(mSkinnedInstanceBuffers[ctx.FrameIndex], mSkinnedInstanceData.data(), static_cast<Uint>(sizeof(ShadowSkinnedInstance) * mSkinnedInstanceData.size()), 0);
    }

    void LocalShadowPass::Execute(const FrameContext& ctx, const FrameBlackboard& blackBoard)
    {
        SURGE_PROFILE_FUNC("LocalShadowPass::Execute");
        SG_ASSERT(!mTileDraws.empty(), "[LocalShadowPass] Executed without redrawn tiles (HasWork)");

        const LocalShadowSettings& settings = blackBoard.Settings.LocalShadows;
        mRHI->CmdTransitionImageLayout(ctx, blackBoard.Resources.Get(GraphImage::LOCAL_SHADOW_ATLAS), ImageUsage::DEPTH_ATTACHMENT); // LOAD expects the attachment layout
        mRHI->CmdBeginRenderPass(ctx, mFramebuffer);

        ShadowDrawRecorder recorder(mRHI, ctx, mPipelines, mInstanceSet, mSkinnedInstanceSet, blackBoard.Resources.ClothBuffer, { .Constant = settings.DepthBiasConstant, .Slope = settings.DepthBiasSlope });
        for(const TileDraw& tile : mTileDraws)
        {
            const Uint x = (tile.Tile % LOCAL_SHADOW_TILES_PER_ROW) * mTileSize;
            const Uint y = (tile.Tile / LOCAL_SHADOW_TILES_PER_ROW) * mTileSize;
            mRHI->CmdSetViewport(ctx, x, y, mTileSize, mTileSize);
            mRHI->CmdClearDepthRegion(ctx, x, y, mTileSize, mTileSize);
            recorder.Draw(tile.ViewProjection, std::span(mDraws).subspan(tile.FirstDraw, tile.DrawCount));
        }
        mRHI->CmdEndRenderPass(ctx, mFramebuffer); // GeometryPass samples the atlas: the graph transitions it
    }

    void LocalShadowPass::Resize(Uint /*width*/, Uint /*height*/, FrameBlackboard& /*blackBoard*/) {}

    void LocalShadowPass::RenderStatsViaImGui(FrameBlackboard& blackBoard)
    {
        if(mResolution == 0 || blackBoard.Settings.LocalShadows.MaxShadowedLights == 0)
            return;

        ImGui::SeparatorText("Local Shadows");
        ImGui::Text("Atlas: %ux%u D16 (%.1f MB), tiles of %u", mResolution, mResolution, static_cast<double>(mResolution) * mResolution * 2.0 / (1024.0 * 1024.0), mTileSize);
        ImGui::Text("Shadowed lights: %u, redrawn this frame: %u", mShadowedThisFrame, mRedrawnThisFrame);
        ImGui::Text("Tiles drawn: %u, caster draws: %u", static_cast<Uint>(mTileDraws.size()), static_cast<Uint>(mDraws.size()));
    }

    void LocalShadowPass::Shutdown(FrameBlackboard& blackBoard)
    {
        mRHI->DestroyFramebuffer(mFramebuffer);
        mRHI->DestroyImage(blackBoard.Resources.Get(GraphImage::LOCAL_SHADOW_ATLAS));
        mPipelines.Shutdown();
        mRHI->DestroyDescriptorSet(mInstanceSet);
        mRHI->DestroyDescriptorSet(mSkinnedInstanceSet);
        for(Uint i = 0; i < RHISettings::FRAMES_IN_FLIGHT; i++)
        {
            mRHI->DestroyBuffer(mInstanceBuffers[i]);
            mRHI->DestroyBuffer(mSkinnedInstanceBuffers[i]);
            mRHI->DestroyBuffer(blackBoard.Resources.LocalShadowUBOs[i]);
        }
    }
}
