// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Graphics/RHI/RHISettings.hpp"
#include "Surge/Graphics/RenderGraph/RenderPass.hpp"

namespace Surge
{
    /*
    * SkyPass:
    * Reads : Resources.SkyViewLut, Resources.CloudNoise (SkyLut, the Renderer keeps them sampled)
    * Draws into: MAIN_COLOR + MAIN_DEPTH, in the main render pass
    */

    class GraphicsRHI;
    class SkyPass : public RenderPass
    {
    public:
        SkyPass()
        {
            mName = "SkyPass";
            mGroup = PassGroup::MAIN_SCENE;
            mAttachments = ImageBit(GraphImage::MAIN_COLOR) | ImageBit(GraphImage::MAIN_DEPTH); // Depth tested at the far plane, after the geometry
        }
        virtual ~SkyPass() = default;
    
        void Setup(GraphicsRHI* rhi, FrameBlackboard& blackBoard) override;
        void Prepare(const FrameContext& ctx, FrameBlackboard& blackBoard) override;
        void Execute(const FrameContext& ctx, const FrameBlackboard& blackBoard) override;
        void Resize(Uint width, Uint height, FrameBlackboard& blackBoard) override;
        void RenderStatsViaImGui(FrameBlackboard& blackBoard) override;
        void Shutdown(FrameBlackboard& blackBoard) override;

    private:
        GraphicsRHI* mRHI;
        DescriptorSetHandle mSkySet;
        BufferHandle mSkyUBOs[RHISettings::FRAMES_IN_FLIGHT];
        PipelineHandle mSkyPipeline;
    };
}
