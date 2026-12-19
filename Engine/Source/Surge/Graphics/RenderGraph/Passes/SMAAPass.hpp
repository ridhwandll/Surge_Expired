// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Graphics/RenderGraph/RenderPass.hpp"

namespace Surge
{
    /*
    * SMAAPass (desktop only, never added to an Android graph):
    * Reads : MAIN_COLOR
    * Writes: ANTI_ALIASED_COLOR (self managed), PostProcess samples it instead of MAIN_COLOR on the frames this pass runs
    *
    * (Rid) SMAA 1x (Jimenez et al. 2012), three fullscreen passes over the finished scene color. Nothing is kept between frames: no jitter,
    * no motion vectors, no history, so nothing can ghost or smear
    *   1. Edges  : SMAAEdges.glsl, luma edges of the exposed + tonemapped scene (RG8)
    *   2. Weights: SMAAWeights.glsl, follows every edge to its ends and looks the covered area up (RGBA8)
    *   3. Blend  : SMAABlend.glsl, mixes the pixels along the edges, copies the rest
    * Its images are only created the first frame it runs, a desktop with anti-aliasing off pays nothing
    */
    class GraphicsRHI;
    class SMAAPass : public RenderPass
    {
    public:
        SMAAPass()
        {
            mName = "SMAAPass";
            mGroup = PassGroup::ANTI_ALIASING;
            mReads = ImageBit(GraphImage::MAIN_COLOR);
            mWrites = ImageBit(GraphImage::ANTI_ALIASED_COLOR);
            mManagesOwnExecution = true;
        }
        virtual ~SMAAPass() = default;

        void Setup(GraphicsRHI* rhi, FrameBlackboard& blackBoard) override;
        void Prepare(const FrameContext& ctx, FrameBlackboard& blackBoard) override;
        void Execute(const FrameContext& ctx, const FrameBlackboard& blackBoard) override;
        bool HasWork(const FrameBlackboard& blackBoard) const override { return blackBoard.HasAntiAliasedColor; }
        GraphImageMask GetReads(const FrameBlackboard& blackBoard) const override { return blackBoard.Settings.AntiAliasing.Mode == AntiAliasingMode::SMAA ? mReads : 0; }
        void Resize(Uint width, Uint height, FrameBlackboard& blackBoard) override;
        void RenderStatsViaImGui(FrameBlackboard& blackBoard) override;
        void Shutdown(FrameBlackboard& blackBoard) override;

    private:
        // One of the three fullscreen passes with the image it draws
        struct Step
        {
            ImageHandle Target;
            FramebufferHandle Framebuffer;
            PipelineHandle Pipeline;
            DescriptorSetHandle Set;
        };

        struct PushConstants // Mirrored in SMAACommon.glsli
        {
            glm::vec4 Metrics; // xy: 1 / size, zw: size
            float EdgeThreshold;
            float Exposure;
        };
        static_assert(sizeof(PushConstants) == 24, "PushConstants is mirrored by SMAACommon.glsli");

        void CreateResources(FrameBlackboard& blackBoard);
        void CreateStep(Step& step, const char* shader, ImageFormat format, LoadOp load, const char* debugName);
        void UpdateDescriptors(const FrameContext& ctx, const GraphResources& resources);
        void RecordStep(const FrameContext& ctx, const char* label, const Step& step, const PushConstants& constants);

    private:
        GraphicsRHI* mRHI = nullptr;
        bool mCreated = false;
        glm::uvec2 mSize = { 1, 1 }; // The scene's

        Step mEdges;
        Step mWeights;
        Step mBlend; // Its target is GraphImage::ANTI_ALIASED_COLOR

        // Precomputed tables of the weights pass (Engine/Vendor/smaa)
        ImageHandle mAreaTexture;
        ImageHandle mSearchTexture;

        Uint mWrittenVersion[RHISettings::FRAMES_IN_FLIGHT] = {}; // GraphResources::Version each frame slot's sets were written for
    };
}
