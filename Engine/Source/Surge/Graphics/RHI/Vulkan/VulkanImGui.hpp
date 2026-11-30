// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include <volk.h>
#include <imgui.h>


namespace Surge
{
    class VulkanRHI;
    class VulkanImGuiContext
    {
    public:
        void Init(const VulkanRHI& rhi);
        void Shutdown(const VulkanRHI& rhi);

        // Call once per frame before any ImGui:: widget calls
        void BeginFrame();

        ImTextureID AddImage(VkImageView view);
        void DestroyImage(ImTextureID id);

        // Call once per frame after all ImGui:: widget calls
        // Must be called while swapchain render pass is active
        void EndFrame(VkCommandBuffer cmd);

        // Floating viewport windows (Windows): after the frame's submission, so they show the render views as this frame rendered them
        void RenderPlatformWindows();

        bool IsInitialized() const { return mInitialized; }
    private:
        void SetDarkThemeColors();
    private:
        VkDescriptorPool mDescriptorPool = VK_NULL_HANDLE;
        bool mInitialized = false;
        bool mRendered = false; // ImGui::Render() ran this frame: the platform windows have draw data
    };

}