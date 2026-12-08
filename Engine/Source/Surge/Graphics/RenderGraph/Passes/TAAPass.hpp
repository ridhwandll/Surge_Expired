// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Graphics/RenderGraph/RenderPass.hpp"

namespace Surge
{
    /*
    * TAAPass (desktop only, never added to an Android graph):
    * Reads : BlackBoard.MainPassColorImage, BlackBoard.MainPassDepthImage
    * Writes: BlackBoard.MainPassColorImage (resolved), BlackBoard.VelocityImage, its two history images
    *
    * (Rid) Temporal anti-aliasing in three steps, all inside the TEMPORAL group (self managed, like Bloom):
    *   1. Velocity: the meshes that moved this frame (FrameBlackboard::MotionList, skinned ones always) are drawn again into an RG16F
    *      target against the main pass depth (equal test, no writes). Everything else is static and reprojects with the camera alone,
    *      so a scene where nothing moves costs a clear and no draws
    *   2. Resolve: TAA.glsl blends the jittered main color into last frame's history (ping-pong RGBA16F)
    *   3. Copy: the new history goes back into MainPassColorImage, sharpened (TAASharpen.glsl), so AO, Bloom and PostProcess read it without knowing TAA exists
    * Its images are only created the first frame TAA runs (Full PBR + AntiAliasingMode::TAA), a desktop with TAA off pays nothing
    */
    class GraphicsRHI;
    class TAAPass : public RenderPass
    {
    public:
        TAAPass() { mName = "TAAPass"; mGroup = PassGroup::TEMPORAL; }
        virtual ~TAAPass() = default;

        void Setup(GraphicsRHI* rhi, FrameBlackboard& blackBoard) override;
        void Prepare(const FrameContext& ctx, FrameBlackboard& blackBoard) override;
        void Execute(const FrameContext& ctx, const FrameBlackboard& blackBoard) override;
        bool HasWork(const FrameBlackboard& blackBoard) const override { return blackBoard.TemporalAA; }
        void Resize(Uint width, Uint height, FrameBlackboard& blackBoard) override;
        void RenderStatsViaImGui(FrameBlackboard& blackBoard) override;
        void Shutdown(FrameBlackboard& blackBoard) override;

    private:
        struct MotionInstance // Mirrored in Velocity.glsl
        {
            glm::mat4 Transform;
            glm::mat4 PreviousTransform;
        };
        static_assert(sizeof(MotionInstance) == 128, "MotionInstance is mirrored by Velocity.glsl (std430)");

        struct SkinnedMotionInstance // Mirrored in VelocitySkinned.glsl
        {
            glm::mat4 Transform;
            glm::mat4 PreviousTransform;
            Uint SkinOffset;
            Uint _pad[3];
        };
        static_assert(sizeof(SkinnedMotionInstance) == 144, "SkinnedMotionInstance is mirrored by VelocitySkinned.glsl (std430)");

        struct MotionDraw
        {
            const Mesh* Mesh_;
            Uint Instance;
        };

        void CreateResources(FrameBlackboard& blackBoard);
        void EnsureInstanceCapacity(Uint frameIndex, Uint staticCount, Uint skinnedCount);
        void UpdateDescriptors(const FrameContext& ctx, const FrameBlackboard& blackBoard);
        void DrawVelocity(const FrameContext& ctx, const FrameBlackboard& blackBoard);

    private:
        GraphicsRHI* mRHI = nullptr;
        bool mCreated = false;
        glm::uvec2 mSize = { 1, 1 };

        // Velocity (step 1)
        FramebufferHandle mVelocityFramebuffer; // VelocityImage (cleared to 1e4 = "no object motion") + main depth (LOAD)
        PipelineHandle mVelocityPipeline;
        PipelineHandle mVelocitySkinnedPipeline;
        DescriptorSetHandle mVelocitySet;
        DescriptorSetHandle mVelocitySkinnedSet;
        BufferHandle mInstanceBuffers[RHISettings::FRAMES_IN_FLIGHT];
        BufferHandle mSkinnedInstanceBuffers[RHISettings::FRAMES_IN_FLIGHT];
        Uint mInstanceCapacity[RHISettings::FRAMES_IN_FLIGHT] = {};
        Uint mSkinnedInstanceCapacity[RHISettings::FRAMES_IN_FLIGHT] = {};
        Uint mSkinBufferVersion[RHISettings::FRAMES_IN_FLIGHT] = {};
        Uint mPrevSkinBufferVersion[RHISettings::FRAMES_IN_FLIGHT] = {};
        bool mInstanceSetDirty[RHISettings::FRAMES_IN_FLIGHT] = {};
        Vector<MotionInstance> mInstanceData;
        Vector<SkinnedMotionInstance> mSkinnedInstanceData;
        Vector<MotionDraw> mDraws;
        Vector<MotionDraw> mSkinnedDraws;

        // Resolve (step 2) + copy (step 3)
        std::array<ImageHandle, 2> mHistory;
        std::array<FramebufferHandle, 2> mHistoryFramebuffers;
        FramebufferHandle mCopyFramebuffer; // MainPassColorImage, DONT_CARE: every texel is overwritten
        PipelineHandle mResolvePipeline;
        PipelineHandle mCopyPipeline;
        std::array<DescriptorSetHandle, 2> mResolveSets; // [i] writes history i, reads 1 - i
        std::array<DescriptorSetHandle, 2> mCopySets;    // [i] reads history i
        Uint mHistoryIndex = 0; // Written this frame
        bool mDescriptorsDirty[RHISettings::FRAMES_IN_FLIGHT] = {};
        Uint mMovingObjects = 0;
    };
}
