// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Graphics/RenderGraph/RenderPass.hpp"

namespace Surge
{
    /*
    * SwapchainPass:
    * Draws into the swapchain render pass: ImGui (Editor). The Player's PostProcess + UI draw into it too (their OUTPUT is the swapchain),
    * so the graph merges them into one render pass
    * Reads : OUTPUT when it is an image (Editor: FinalImage, shown by ImGui), nothing in the Player (the slot is null)
    */

    class GraphicsRHI;
    class SwapchainPass : public RenderPass
    {
    public:
        SwapchainPass()
        {
            mName = "SwapchainPass";
            mGroup = PassGroup::SWAPCHAIN;
            mReads = ImageBit(GraphImage::OUTPUT);
            mDrawsIntoSwapchain = true;
        }
        virtual ~SwapchainPass() = default;

        void Setup(GraphicsRHI* rhi, FrameBlackboard& blackBoard) override;
        void Execute(const FrameContext& ctx, const FrameBlackboard& blackBoard) override;
        void Resize([[maybe_unused]] Uint width, [[maybe_unused]] Uint height, [[maybe_unused]] FrameBlackboard& blackBoard) override {};
        void RenderStatsViaImGui([[maybe_unused]] FrameBlackboard& blackBoard) override {};
        void Shutdown(FrameBlackboard& blackBoard) override;
    private:
        GraphicsRHI* mRHI = nullptr;
    };
}
