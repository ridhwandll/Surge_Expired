// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Surge/Graphics/RHI/Vulkan/VulkanSwapchain.hpp"
#include "Surge/Graphics/RHI/Vulkan/VulkanRHI.hpp"
#include "Surge/Graphics/RHI/Vulkan/VulkanFramePacing.hpp"
#include "Surge/Graphics/RHI/Vulkan/VulkanUtils.hpp"
#include "Surge/Core/Profiler.hpp"
#include <algorithm>

namespace Surge
{
    void VulkanSwapchain::Initialize(const VulkanRHI& rhi, Uint width, Uint height)
    {
        Create(rhi, width, height);
    }

    void VulkanSwapchain::Resize(const VulkanRHI& rhi, Uint width, Uint height)
    {
        Destroy(rhi);
        Create(rhi, width, height);
    }

    void VulkanSwapchain::Shutdown(const VulkanRHI& rhi)
    {
        Destroy(rhi);
    }

    VkResult VulkanSwapchain::AcquireNextImage(const VulkanRHI& rhi, VkSemaphore acquireSemaphore, Uint& outImageIndex)
    {
        SURGE_PROFILE_FUNC("VulkanSwapchain::AcquireNextImage()");
        return VulkanUtils::AcquireNextImage(rhi.GetDevice(), mSwapchain, acquireSemaphore, outImageIndex);
    }

    VkResult VulkanSwapchain::Present(const VulkanRHI& rhi, VkSemaphore releaseSemaphore, Uint imageIndex)
    {
        VkQueue queue = rhi.GetQueue();
        VkPresentInfoKHR present {};
        present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        present.pNext = nullptr;
        present.waitSemaphoreCount = 1;
        present.pWaitSemaphores = &releaseSemaphore;
        present.swapchainCount = 1;
        present.pSwapchains = &mSwapchain;
        present.pImageIndices = &imageIndex;

        return VulkanFramePacing::QueuePresent(queue, present);
    }

    void VulkanSwapchain::Create(const VulkanRHI& rhi, Uint width, Uint height)
    {
        // Proudly stolen from Sascha Willems Vulkan Examples

        VkDevice device = rhi.GetDevice();
        VkPhysicalDevice gpu = rhi.GetGPU();
        VkSurfaceKHR surface = rhi.GetSurface();

        VkSurfaceCapabilitiesKHR surfaceProperties;
        VK_CALL(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu, surface, &surfaceProperties));

        VkSurfaceFormatKHR format = SelectSurfaceFormat(gpu, surface);

        VkExtent2D swapchainSize{};
        if (surfaceProperties.currentExtent.width == 0xFFFFFFFF)
        {
            swapchainSize.width = width;
            swapchainSize.height = height;
            Log<Severity::Debug>("VulkanSwapchain: Using custom swapchain size Width:{} Height:{}", swapchainSize.width, swapchainSize.height);
        }
        else
            swapchainSize = surfaceProperties.currentExtent;

        const VkPresentModeKHR swapchainPresentMode = SelectPresentMode(gpu, surface);
        if(swapchainPresentMode != mPresentMode) // The first swapchain, or the driver offers other modes now: not on every resize
            LogConfiguration(gpu, surface, format, swapchainPresentMode);
        mPresentMode = swapchainPresentMode;

        // Determine the number of VkImage's to use in the swapchain.
        // Ideally, we desire to own 1 image at a time, the rest of the images can
        // either be rendered to and/or being queued up for display.
        uint32_t desiredSwapchainImages = surfaceProperties.minImageCount + 1;
        if ((surfaceProperties.maxImageCount > 0) && (desiredSwapchainImages > surfaceProperties.maxImageCount))
        {
            // Application must settle for fewer images than desired.
            desiredSwapchainImages = surfaceProperties.maxImageCount;
        }

        // Pre-rotation: currentExtent is in the window's orientation, the images are in the display's native one (portrait on phones)
        const VkSurfaceTransformFlagBitsKHR preTransform = SelectPreTransform(surfaceProperties);
        if(preTransform == VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR || preTransform == VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR)
            std::swap(swapchainSize.width, swapchainSize.height);

        VkSwapchainKHR oldSwapchain = mSwapchain;

        // Find a supported composite type
        VkCompositeAlphaFlagBitsKHR composite = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        if (surfaceProperties.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR)
            composite = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        else if (surfaceProperties.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR)
            composite = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
        else if (surfaceProperties.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR)
            composite = VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR;
        else if (surfaceProperties.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR)
            composite = VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR;
        
        VkSwapchainCreateInfoKHR info{};
        info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
        info.surface = surface;
        info.minImageCount = desiredSwapchainImages;
        info.imageFormat = format.format;
        info.imageColorSpace = format.colorSpace;
        info.imageExtent = swapchainSize;
        info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        info.imageArrayLayers = 1;
        info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
        info.preTransform = preTransform;
        info.compositeAlpha = composite;
        info.presentMode = swapchainPresentMode;
        info.clipped = true;
        info.oldSwapchain = oldSwapchain;

        VK_CALL(vkCreateSwapchainKHR(device, &info, nullptr, &mSwapchain));
        mPreTransform = preTransform;
        Log<Severity::Debug>("VulkanSwapchain created with Width:{} Height:{} Rotation:{}", swapchainSize.width, swapchainSize.height, GetRotation() * 90);

        if (oldSwapchain != VK_NULL_HANDLE)
        {
            for (SwapchainFrame frame : mFrames)
            {
                vkDestroyImageView(device, frame.View, nullptr);
            }

            mFrames.clear();
            VulkanFramePacing::OnSwapchainDestroyed(device, oldSwapchain);
            vkDestroySwapchainKHR(device, oldSwapchain, nullptr);
        }

        mFramePacingActive = VulkanFramePacing::OnSwapchainCreated(gpu, device, mSwapchain, rhi.GetNativeWindowHandle());

        mDimensions = { swapchainSize.width, swapchainSize.height, format.format };

        /// Retrieve swapchain images
        uint32_t imageCount;
        VK_CALL(vkGetSwapchainImagesKHR(device, mSwapchain, &imageCount, nullptr));
        std::vector<VkImage> swapchainImages(imageCount); 
        VK_CALL(vkGetSwapchainImagesKHR(device, mSwapchain, &imageCount, swapchainImages.data()));

        for (size_t i = 0; i < imageCount; i++)
        {
            // Create an image view which we can render into
            VkImageViewCreateInfo view_info{};
            view_info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            view_info.pNext = nullptr;
            view_info.image = swapchainImages[i];
            view_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
            view_info.format = mDimensions.Format;
            view_info.subresourceRange = { .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .baseMipLevel = 0, .levelCount = 1, .baseArrayLayer = 0, .layerCount = 1 };

            VkImageView imageView;
            VK_CALL(vkCreateImageView(device, &view_info, nullptr, &imageView));
            
            VkSemaphore releaseSemaphore;
            VkSemaphoreCreateInfo semInfo = {};
            semInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
            VK_CALL(vkCreateSemaphore(device, &semInfo, nullptr, &releaseSemaphore));

            mFrames.push_back({ swapchainImages[i], imageView, releaseSemaphore });
        }

    }

    void VulkanSwapchain::Destroy(const VulkanRHI& rhi)
    {
        VkDevice device = rhi.GetDevice();
        for (auto& frame : mFrames)
        {
            if (frame.View != VK_NULL_HANDLE)
                vkDestroyImageView(device, frame.View, nullptr);

            if (frame.ReleaseSemaphore != VK_NULL_HANDLE)
                vkDestroySemaphore(device, frame.ReleaseSemaphore, nullptr);
        }
        mFrames.clear();

        if (mSwapchain != VK_NULL_HANDLE)
        {
            VulkanFramePacing::OnSwapchainDestroyed(device, mSwapchain);
            vkDestroySwapchainKHR(device, mSwapchain, nullptr);
            mSwapchain = VK_NULL_HANDLE;
        }
    }

    Uint VulkanSwapchain::GetRotation() const
    {
        switch(mPreTransform)
        {
            case VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR:  return 1;
            case VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR: return 2;
            case VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR: return 3;
            default:                                      return 0;
        }
    }

    bool VulkanSwapchain::IsTransformOutdated(const VulkanRHI& rhi) const
    {
        VkSurfaceCapabilitiesKHR surfaceProperties;
        if(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(rhi.GetGPU(), rhi.GetSurface(), &surfaceProperties) != VK_SUCCESS)
            return false;
        return SelectPreTransform(surfaceProperties) != mPreTransform;
    }

    VkSurfaceTransformFlagBitsKHR VulkanSwapchain::SelectPreTransform(const VkSurfaceCapabilitiesKHR& surfaceProperties)
    {
        // (Rid) Android: a landscape game on a portrait display that presents IDENTITY images makes the compositor rotate every frame,
        // most phones can't do that in the display hardware and fall back to GPU composition (competing with our frame for the GPU).
        // Taking the display's rotation means the swapchain passes draw rotated (GetRotation()) and the image is scanned out as is
        switch(surfaceProperties.currentTransform)
        {
            case VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR:
            case VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR:
            case VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR:
                return surfaceProperties.currentTransform;
            default:
                break;
        }

        if(surfaceProperties.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)
            return VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
        return surfaceProperties.currentTransform;
    }

    VkSurfaceFormatKHR VulkanSwapchain::SelectSurfaceFormat(VkPhysicalDevice gpu, VkSurfaceKHR surface)
    {
        Uint count = 0;
        vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &count, nullptr);
        Vector<VkSurfaceFormatKHR> formats(count);
        vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &count, formats.data());

        for (auto& f : formats)
        {
            if((f.format == VK_FORMAT_B8G8R8A8_UNORM) && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
            {
                return f;
            }
        }
        return formats[0]; // Fallback
    }

    static const char* PresentModeName(VkPresentModeKHR mode)
    {
        switch(mode)
        {
            case VK_PRESENT_MODE_IMMEDIATE_KHR:    return "IMMEDIATE";
            case VK_PRESENT_MODE_MAILBOX_KHR:      return "MAILBOX";
            case VK_PRESENT_MODE_FIFO_KHR:         return "FIFO";
            case VK_PRESENT_MODE_FIFO_RELAXED_KHR: return "FIFO_RELAXED";
            default:                               return "OTHER";
        }
    }

    VkPresentModeKHR VulkanSwapchain::SelectPresentMode(VkPhysicalDevice gpu, VkSurfaceKHR surface)
    {
        Uint count = 0;
        vkGetPhysicalDeviceSurfacePresentModesKHR(gpu, surface, &count, nullptr);
        Vector<VkPresentModeKHR> modes(count);
        vkGetPhysicalDeviceSurfacePresentModesKHR(gpu, surface, &count, modes.data());

        // On mobile -> FIFO is preferred (vsync, battery friendly)
        // MAILBOX gives lower latency(ImGui feels smooth) but burns more power
        VkPresentModeKHR selected = VK_PRESENT_MODE_FIFO_KHR; // FIFO must be supported by all implementations
#ifdef SURGE_PLATFORM_WINDOWS
        const auto offers = [&modes](VkPresentModeKHR mode) { return std::find(modes.begin(), modes.end(), mode) != modes.end(); };
        if(offers(VK_PRESENT_MODE_MAILBOX_KHR))
            selected = VK_PRESENT_MODE_MAILBOX_KHR; // No vsync wait, no tearing
        else if(offers(VK_PRESENT_MODE_FIFO_RELAXED_KHR))
            selected = VK_PRESENT_MODE_FIFO_RELAXED_KHR; // No MAILBOX (AMD): vsync, but a late frame shows at once (may tear) instead of waiting a whole extra refresh
#endif
        return selected;
    }

    void VulkanSwapchain::LogConfiguration(VkPhysicalDevice gpu, VkSurfaceKHR surface, const VkSurfaceFormatKHR& format, VkPresentModeKHR presentMode)
    {
        Uint count = 0;
        vkGetPhysicalDeviceSurfacePresentModesKHR(gpu, surface, &count, nullptr);
        Vector<VkPresentModeKHR> modes(count);
        vkGetPhysicalDeviceSurfacePresentModesKHR(gpu, surface, &count, modes.data());

        String available;
        for(const VkPresentModeKHR mode : modes)
        {
            if(!available.empty())
                available += ", ";
            available += PresentModeName(mode);
        }

        const String formatName = format.format == VK_FORMAT_B8G8R8A8_UNORM ? String("B8G8R8A8_UNORM") : std::format("VkFormat {}", static_cast<int>(format.format));
        const String colorSpace = format.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR ? String("SRGB_NONLINEAR") : std::format("color space {}", static_cast<int>(format.colorSpace));

        // FIFO = vsync: a frame that misses a refresh waits for the next one (60 Hz: 16.7, 33.3, 50 ms...). FIFO_RELAXED shows a late one at once
        const char* sync = presentMode == VK_PRESENT_MODE_FIFO_KHR ? "vsync" : (presentMode == VK_PRESENT_MODE_FIFO_RELAXED_KHR ? "vsync, late frames tear" : "no vsync");
        Log<Severity::Info>("[VulkanSwapchain] {} {}, present mode {} ({}), available: {}", formatName, colorSpace, PresentModeName(presentMode), sync, available);
    }

}
