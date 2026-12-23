// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Graphics/RenderGraph/RenderPass.hpp"

namespace Surge
{
   /*
    * PostProcessPass:
    * Reads : MAIN_COLOR (ANTI_ALIASED_COLOR instead when SMAAPass ran), AO, AO_LINEAR_DEPTH, BLOOM, MAIN_DEPTH (only with AO enabled: the depth is lazily allocated otherwise)
    * Draws into: OUTPUT, declared here (FinalImage offscreen; the swapchain in the Player, together with the UI in one render pass)
    *
    * Two pipelines with the same layout: PostProcess.glsl (ACES, the Mobile shading model) and PostProcessPBR.glsl (exposure + the
    * tonemapper choice, Full PBR, desktop only), picked per frame from FrameBlackboard::Lighting.Shading. Both grade the colors
    * (ColorGradingSettings) and fade the AO where fog covers it
    */

    struct ColorGradingUBO // Mirrored by Include/ColorGrading.glsli (std140)
    {
        glm::vec4 LinearX = { 1.0f, 0.0f, 0.0f, 0.0f }; // Columns of the matrix, w: 1 = grading is on
        glm::vec4 LinearY = { 0.0f, 1.0f, 0.0f, 1.0f }; // w: contrast
        glm::vec4 LinearZ = { 0.0f, 0.0f, 1.0f, 0.0f };
        glm::vec4 Lift = { 0.0f, 0.0f, 0.0f, 0.0f };
        glm::vec4 InverseGamma = { 1.0f, 1.0f, 1.0f, 1.0f };
        glm::vec4 Gain = { 1.0f, 1.0f, 1.0f, 1.0f };
    };
    static_assert(sizeof(ColorGradingUBO) == 96, "ColorGradingUBO must match the std140 block in ColorGrading.glsli");

    class GraphicsRHI;
    class PostProcessPass : public RenderPass
    {
    public:
        PostProcessPass()
        {
            mName = "PostProcessPass";
            mGroup = PassGroup::POST_PROCESS;
            mReads = ImageBit(GraphImage::MAIN_COLOR) | ImageBit(GraphImage::ANTI_ALIASED_COLOR) | ImageBit(GraphImage::MAIN_DEPTH) | ImageBit(GraphImage::AO) | ImageBit(GraphImage::AO_LINEAR_DEPTH) | ImageBit(GraphImage::BLOOM);
            mAttachments = ImageBit(GraphImage::OUTPUT);
            DeclareTarget({ .Slot = GraphImage::OUTPUT, .Format = ImageFormat::RGBA8_UNORM, .Size = GraphTargetSize::OUTPUT, .DebugName = "FinalImage" });
        }
        virtual ~PostProcessPass() = default;

        void Setup(GraphicsRHI* rhi, FrameBlackboard& blackBoard) override;
        void Prepare(const FrameContext& ctx, FrameBlackboard& blackBoard) override;
        void Execute(const FrameContext& ctx, const FrameBlackboard& blackBoard) override;
        GraphImageMask GetReads(const FrameBlackboard& blackBoard) const override; // The depth only for the AO upsample
        void Resize(Uint width, Uint height, FrameBlackboard& blackBoard) override;
        void RenderStatsViaImGui(FrameBlackboard& blackBoard) override;
        void Shutdown(FrameBlackboard& blackBoard) override;

    private:
        void WriteImages(const FrameContext& ctx, const FrameBlackboard& blackBoard);
        void UploadGrading(const FrameContext& ctx, const ColorGradingSettings& settings);

    private:
        GraphicsRHI* mRHI;
        DescriptorSetHandle mPostProcessDescriptorSet;
        PipelineHandle mPipeline;    // PostProcess.glsl
        PipelineHandle mPBRPipeline; // PostProcessPBR.glsl, null where !FULL_PBR_AVAILABLE

        // What each frame slot's set was written with: rewritten only when an input image changed (GraphResources::Version) or the depth
        // or color binding flips (AO, SMAA on/off), never every frame
        Uint mWrittenVersion[RHISettings::FRAMES_IN_FLIGHT];
        bool mWrittenDepth[RHISettings::FRAMES_IN_FLIGHT] = {};
        bool mWrittenAntiAliased[RHISettings::FRAMES_IN_FLIGHT] = {};
        Uint mGrainSeed = 0; // Counts frames: the film grain is a new pattern every frame

        // Color grading: uploaded to a frame slot when the settings moved since it was written
        BufferHandle mGradingUBOs[RHISettings::FRAMES_IN_FLIGHT];
        ColorGradingSettings mUploadedGrading[RHISettings::FRAMES_IN_FLIGHT];
    };
}
