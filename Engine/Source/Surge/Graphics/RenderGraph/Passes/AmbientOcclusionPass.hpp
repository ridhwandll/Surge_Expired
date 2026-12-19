// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Graphics/RenderGraph/RenderPass.hpp"

namespace Surge
{
    /*
    * AmbientOcclusionPass (GTAO):
    * Reads : MAIN_DEPTH (only while enabled: the depth is lazily allocated otherwise)
    * Writes: AO, AO_LINEAR_DEPTH (self managed, PostProcess samples them)
    *
    * Internally runs up to 4 fullscreen passes at AO resolution (manages its own renderpasses, like ShadowPass):
    * LinearDepth -> GTAO -> Blur(Horizontal) -> Blur(Vertical)
    * Controlled by BlackBoard.AOSettings (quality presets, resolution scale, on/off)
    */

    class GraphicsRHI;
    class AmbientOcclusionPass : public RenderPass
    {
    public:
        AmbientOcclusionPass()
        {
            mName = "AmbientOcclusionPass";
            mGroup = PassGroup::AMBIENT_OCCLUSION;
            mReads = ImageBit(GraphImage::MAIN_DEPTH);
            mWrites = ImageBit(GraphImage::AO) | ImageBit(GraphImage::AO_LINEAR_DEPTH);
            mManagesOwnExecution = true;
        }
        virtual ~AmbientOcclusionPass() = default;

        void Setup(GraphicsRHI* rhi, FrameBlackboard& blackBoard) override;
        void Prepare(const FrameContext& ctx, FrameBlackboard& blackBoard) override;
        void Execute(const FrameContext& ctx, const FrameBlackboard& blackBoard) override;
        bool HasWork(const FrameBlackboard& blackBoard) const override { return blackBoard.RunsAO(); }
        GraphImageMask GetReads(const FrameBlackboard& blackBoard) const override { return blackBoard.Settings.AO.Enable ? mReads : 0; }
        void Resize(Uint width, Uint height, FrameBlackboard& blackBoard) override;
        void RenderStatsViaImGui(FrameBlackboard& blackBoard) override;
        void Shutdown(FrameBlackboard& blackBoard) override;

    private:
        glm::uvec2 ComputeAOSize(float resolutionScale) const;
        void RecreateTargets(float resolutionScale, GraphResources& resources);
        void UpdateDescriptorSets(Uint frameIndex);
        void FullscreenPass(const FrameContext& ctx, const char* label, FramebufferHandle framebuffer, PipelineHandle pipeline, DescriptorSetHandle set, const void* pushConstants, Uint pushConstantsSize);

    private:
        GraphicsRHI* mRHI = nullptr;

        // Owned by GeometryPass/AmbientOcclusionPass, handles stay stable across resizes
        ImageHandle mSceneDepth;
        ImageHandle mLinearDepth;
        ImageHandle mAO;
        ImageHandle mAOBlur; // Ping-pong target for the separable blur
        SamplerHandle mPointClampSampler;

        FramebufferHandle mLinearDepthFramebuffer;
        FramebufferHandle mAOFramebuffer;
        FramebufferHandle mBlurHFramebuffer; // mAO     -> mAOBlur
        FramebufferHandle mBlurVFramebuffer; // mAOBlur -> mAO

        PipelineHandle mLinearDepthPipeline;
        PipelineHandle mGTAOPipeline;
        PipelineHandle mBlurPipeline; // Shared by both blur directions (compatible renderpasses)

        DescriptorSetHandle mLinearDepthSet;
        DescriptorSetHandle mGTAOSet;
        DescriptorSetHandle mBlurHSet;
        DescriptorSetHandle mBlurVSet;

        glm::uvec2 mFullSize = { 1, 1 };
        glm::uvec2 mAOSize = { 1, 1 };
        Uint mGraphVersion = 0; // GraphResources::Version the descriptors were written for (the scene depth's view)
        bool mDescriptorsDirty[RHISettings::FRAMES_IN_FLIGHT] = {};
    };
}
