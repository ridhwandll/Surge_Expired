// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Graphics/RenderGraph/RenderPass.hpp"
#include "Surge/Graphics/RenderGraph/Passes/ShadowCasters.hpp"

namespace Surge
{
    /*
    * LocalShadowPass (desktop only, never added to an Android graph):
    * Reads : Nothing
    * Writes: LOCAL_SHADOW_ATLAS (only redrawn tiles: no work, no render pass), Resources.LocalShadowUBOs, LightSubmitCmd::GPULight.ShadowIndex
    *
    * (Rid) Shadows of point and spot lights with CastShadows, Full PBR only. Prepare picks the lights that matter (the largest on screen
    * first, LocalShadowSettings::MaxShadowedLights), gives each one a slot of the atlas (a slot = 6 tiles: one per cube face, spot lights
    * use the first) and keeps it while the light stays picked. A slot is cached: it is only drawn again when its light changed or a caster
    * in its range moved (a hash of both), at most UpdatesPerFrame lights a frame. A static lamp costs one draw the frame it appears.
    * Every tile drawn in a frame shares one LOAD render pass: the redrawn tiles are cleared one by one, the others keep their depth.
    * The atlas starts as a 1x1 placeholder and gets its real size the first frame a light needs it, a scene without shadowed lights pays nothing
    */
    class GraphicsRHI;
    class LocalShadowPass : public RenderPass
    {
    public:
        LocalShadowPass()
        {
            mName = "LocalShadowPass";
            mGroup = PassGroup::SHADOW;
            mWrites = ImageBit(GraphImage::LOCAL_SHADOW_ATLAS);
            mManagesOwnExecution = true;
        }
        virtual ~LocalShadowPass() = default;

        void Setup(GraphicsRHI* rhi, FrameBlackboard& blackBoard) override;
        void Prepare(const FrameContext& ctx, FrameBlackboard& blackBoard) override;
        bool HasWork(const FrameBlackboard& /*blackBoard*/) const override { return !mTileDraws.empty(); } // Cached tiles are sampled as they are
        void Execute(const FrameContext& ctx, const FrameBlackboard& blackBoard) override;
        void Resize(Uint width, Uint height, FrameBlackboard& blackBoard) override;
        void RenderStatsViaImGui(FrameBlackboard& blackBoard) override;
        void Shutdown(FrameBlackboard& blackBoard) override;

    private:
        struct Slot
        {
            Uint LightID = 0;
            bool Owned = false;         // Belongs to LightID (kept after the light stops being picked, until another light needs it)
            bool Used = false;          // Its light is picked this frame
            bool Valid = false;         // Its tiles hold a finished shadow of LightHash/CasterHash
            uint64_t LightHash = 0;
            uint64_t CasterHash = 0;
            LocalShadowData Data = {};  // What the tiles were drawn with: the shader must sample with the same matrices
        };

        struct Candidate
        {
            Uint LightIndex; // Into FrameBlackboard::LightList
            float Score;     // Screen size estimate: radius / distance
            Uint SlotIndex;  // Set by AssignSlots
        };

        struct TileDraw
        {
            Uint Tile;
            glm::mat4 ViewProjection;
            Uint FirstDraw; // Into mDraws
            Uint DrawCount;
        };

        void EnsureAtlas(FrameBlackboard& blackBoard, Uint resolution);
        void PickLights(const FrameBlackboard& blackBoard);
        void AssignSlots(const FrameBlackboard& blackBoard);
        uint64_t HashCastersInRange(const glm::vec3& position, float radius) const;
        void BuildSlotData(const LightSubmitCmd& light, Uint slotIndex, LocalShadowData& data) const;
        void QueueTileDraws(Uint slotIndex);
        void EnsureInstanceCapacity(Uint frameIndex, Uint staticCount, Uint skinnedCount);
        void UpdateSkinDescriptors(const FrameContext& ctx, const FrameBlackboard& blackBoard);

    private:
        GraphicsRHI* mRHI = nullptr;
        FramebufferHandle mFramebuffer;
        ShadowPipelines mPipelines;
        Uint mResolution = 0;  // Atlas size, 0 = still the placeholder
        Uint mTileSize = 0;

        std::array<Slot, MAX_LOCAL_SHADOWS> mSlots = {};
        Vector<Candidate> mCandidates;
        Vector<ShadowCaster> mCasters;
        Vector<TileDraw> mTileDraws;   // This frame's redrawn tiles
        Vector<ShadowDraw> mDraws;
        Vector<glm::mat4> mInstanceData;
        Vector<ShadowSkinnedInstance> mSkinnedInstanceData;
        Uint mShadowedThisFrame = 0;
        Uint mRedrawnThisFrame = 0;

        BufferHandle mInstanceBuffers[RHISettings::FRAMES_IN_FLIGHT];
        BufferHandle mSkinnedInstanceBuffers[RHISettings::FRAMES_IN_FLIGHT];
        Uint mInstanceCapacity[RHISettings::FRAMES_IN_FLIGHT] = {};
        Uint mSkinnedInstanceCapacity[RHISettings::FRAMES_IN_FLIGHT] = {};
        Uint mSkinBufferVersion[RHISettings::FRAMES_IN_FLIGHT] = {};
        DescriptorSetHandle mInstanceSet;
        DescriptorSetHandle mSkinnedInstanceSet;
        LocalShadowUBO mUBOData = {};
    };
}
