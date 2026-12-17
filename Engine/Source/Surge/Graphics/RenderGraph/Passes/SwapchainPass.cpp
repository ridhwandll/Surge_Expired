// Copyright (c) - SurgeTechnologies - All rights reserved
#include "SwapchainPass.hpp"
#include "Surge/Graphics/Renderer/Renderer.hpp"

namespace Surge
{
    void SwapchainPass::Setup(GraphicsRHI* rhi, FrameBlackboard&)
    {
        mRHI = rhi;
    }

    void SwapchainPass::Execute([[maybe_unused]] const FrameContext& ctx, [[maybe_unused]] const FrameBlackboard& blackBoard)
    {
        // Intentionally empty: the graph begins/ends the swapchain render pass around it, ImGui draws into it
    }

    void SwapchainPass::Shutdown(FrameBlackboard&)
    {
    }
}
