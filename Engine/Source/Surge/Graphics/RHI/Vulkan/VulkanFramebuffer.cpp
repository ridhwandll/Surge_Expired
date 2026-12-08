// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Surge/Graphics/RHI/Vulkan/VulkanFramebuffer.hpp"
#include "Surge/Graphics/RHI/Vulkan/VulkanRHI.hpp"
#include "Surge/Graphics/RHI/Vulkan/VulkanUtils.hpp"

namespace Surge
{	
    // The image's own view when it has a single subresource, otherwise a view of attachment.Layer/Mip owned by the framebuffer
    static VkImageView GetAttachmentView(const VulkanRHI& rhi, const ImageEntry& image, const FramebufferAttachment& attachment, FramebufferEntry& entry)
    {
        if(image.Desc.MipLevel == 1 && image.Desc.Layers == 1)
            return image.View;

        SG_ASSERT(attachment.Layer < image.Desc.Layers && attachment.Mip < image.Desc.MipLevel, "FramebufferDesc: attachment Layer/Mip out of range");
        VkImageViewCreateInfo viewInfo = {};
        viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        viewInfo.image = image.Image;
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.format = VulkanUtils::ImageFormatToVkFormat(image.Desc.Format);
        viewInfo.subresourceRange.aspectMask = VulkanUtils::GetVkImageAspectFlags(image.Desc.Format); // Depth + stencil for an attachment
        viewInfo.subresourceRange.baseMipLevel = attachment.Mip;
        viewInfo.subresourceRange.levelCount = 1;
        viewInfo.subresourceRange.baseArrayLayer = attachment.Layer;
        viewInfo.subresourceRange.layerCount = 1;

        VkImageView view = VK_NULL_HANDLE;
        VK_CALL(vkCreateImageView(rhi.GetDevice(), &viewInfo, nullptr, &view));
        entry.OwnedViews[entry.OwnedViewCount++] = view;
        return view;
    }

    FramebufferEntry VulkanFramebuffer::Create(const VulkanRHI& rhi, const FramebufferDesc& desc, VulkanRenderpassFactory& rpFactory, HandlePool<ImageHandle, ImageEntry>& imagePool)
    {
        SG_ASSERT(desc.Width > 0, "FramebufferDesc: Width is 0");
        SG_ASSERT(desc.Height > 0, "FramebufferDesc: Height is 0");
        SG_ASSERT(desc.ColorAttachmentCount > 0 || desc.DepthAttachment.Handle.IsNull() == false, "FramebufferDesc: must have at least one attachment");

        FramebufferEntry entry = {};
        entry.Desc = desc;

        // Build RenderPassKey to look up/create VkRenderPass
        RenderPassKey key = {};
        std::array<VkImageView, 9> views = {};

        Uint viewCount = 0;
        for (Uint i = 0; i < desc.ColorAttachmentCount; i++)
        {
            ImageEntry* tex = imagePool.Get(desc.ColorAttachments[i].Handle);
            SG_ASSERT(tex, "FramebufferDesc: invalid ColorAttachment handle!");

            key.ColorFormats[i] = VulkanUtils::ImageFormatToVkFormat(tex->Desc.Format);
            key.ColorLoad[i] = desc.ColorAttachments[i].Load;
            key.ColorStore[i] = desc.ColorAttachments[i].Store;
            views[viewCount++] = GetAttachmentView(rhi, *tex, desc.ColorAttachments[i], entry);

            // Does this do auto transition? YES
            // tex->Layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            const std::array<float, 4>& clear = desc.ColorAttachments[i].ClearColor;
            entry.ClearValues[i].color = { { clear[0], clear[1], clear[2], clear[3] } };
            entry.ClearCount++;
        }
        key.ColorCount = desc.ColorAttachmentCount;

        if (!desc.DepthAttachment.Handle.IsNull())
        {
            const ImageEntry* depth = imagePool.Get(desc.DepthAttachment.Handle);
            SG_ASSERT(depth, "FramebufferDesc: invalid DepthAttachment handle");

            key.DepthFormat = VulkanUtils::ImageFormatToVkFormat(depth->Desc.Format);
            key.DepthLoad = desc.DepthAttachment.Load;
            key.DepthStore = desc.DepthAttachment.Store;
            key.StencilLoad = desc.DepthAttachment.StencilLoad;
            key.StencilStore = desc.DepthAttachment.StencilStore;
            views[viewCount++] = GetAttachmentView(rhi, *depth, desc.DepthAttachment, entry);

            entry.ClearValues[entry.ClearCount].depthStencil = { 1.0f, 0 };
            entry.ClearCount++;
        }

        // Get or create compatible VkRenderPass from cache
        entry.RenderPass = rpFactory.GetOrCreate(rhi, key);
        SG_ASSERT(entry.RenderPass != VK_NULL_HANDLE, "VulkanFramebuffer: failed to get render pass from cache");

        // Create VkFramebuffer
        VkFramebufferCreateInfo fbInfo = {};
        fbInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        fbInfo.renderPass = entry.RenderPass;
        fbInfo.attachmentCount = viewCount;
        fbInfo.pAttachments = views.data();
        fbInfo.width = desc.Width;
        fbInfo.height = desc.Height;
        fbInfo.layers = 1;
        VK_CALL(vkCreateFramebuffer(rhi.GetDevice(), &fbInfo, nullptr, &entry.Framebuffer));
        SET_VK_DEBUG_NAME(rhi, VK_OBJECT_TYPE_FRAMEBUFFER, (uint64_t)entry.Framebuffer, desc.DebugName);

        return entry;
    }

    void VulkanFramebuffer::Destroy(const VulkanRHI& rhi, FramebufferEntry& entry)
    {
        // Only destroy the VkFramebuffer RenderPass is owned by cache
        if (entry.Framebuffer != VK_NULL_HANDLE)
        {
            vkDestroyFramebuffer(rhi.GetDevice(), entry.Framebuffer, nullptr);
            entry.Framebuffer = VK_NULL_HANDLE;
        }

        for(Uint i = 0; i < entry.OwnedViewCount; i++)
            vkDestroyImageView(rhi.GetDevice(), entry.OwnedViews[i], nullptr);
        entry.OwnedViewCount = 0;

        // entry.RenderPass intentionally NOT destroyed here
        entry.RenderPass = VK_NULL_HANDLE;
        // entry.Desc = {}; //Don't clear desc since caller may want to reuse it for resizing
    }
}
