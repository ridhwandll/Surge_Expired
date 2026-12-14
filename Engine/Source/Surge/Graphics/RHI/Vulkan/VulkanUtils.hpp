// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Graphics/RHI/RHIDescs.hpp"
#include <volk.h>

namespace Surge::VulkanUtils
{
    VkImageLayout ImageUsageToVkLayout(ImageUsage usage);
    VkFormat ToVkVertexFormat(VertexFormat f);
    VkCullModeFlags ToVkCullMode(CullMode c);
    VkFrontFace ToVkFrontFace(FrontFace f);
    VkPrimitiveTopology ToVkTopology(Topology t);
    VkPolygonMode ToVkPolygonMode(PolygonMode p);
    VkCompareOp ToVkCompareOp(CompareOp op);
    VkStencilOp ToVkStencilOp(StencilOp stencilOp);
    VkBlendFactor ToVkBlendFactor(BlendFactor f);
    VkBlendOp ToVkBlendOp(BlendOp op);
    VkAttachmentLoadOp ToVkLoadOp(LoadOp op);
    VkAttachmentStoreOp ToVkStoreOp(StoreOp op);

    VkFormat ImageFormatToVkFormat(ImageFormat format);
    bool IsDepthFormat(ImageFormat format);
    bool IsCompressedFormat(ImageFormat format); // Block compressed (BC/ASTC/ETC2), mips must be pre-baked
    VkImageUsageFlags ToVkImageUsage(ImageUsage usage, bool transient);

    VkImageAspectFlags GetVkImageAspectFlags(ImageFormat format);
    const char* TextureUsageToString(ImageUsage usage);
    const char* BufferUsageToString(BufferUsage usage);

    Uint ShaderDataTypeSize(ShaderDataType type);
    String ShaderTypeToString(const ShaderType& type);
    ShaderType ShaderTypeFromString(const String& type);
    VkFormat ShaderDataTypeToVulkanFormat(ShaderDataType type);
    VkShaderStageFlags ShaderTypeToVulkanShaderStage(ShaderType type);

    VkFilter ToVkFilter(FilterMode m);
    VkSamplerAddressMode ToVkWrap(WrapMode m);

    VkDescriptorType ToVkDescriptorType(DescriptorType type);

    // vkWaitForFences without an endless block: waits in 2 s slices and logs every slice the GPU is still busy ("what" names the work),
    // so a GPU that never finishes (driver bug, hung shader) shows in the log instead of a silent "Not responding". Logs a failure (device lost) too
    VkResult WaitForFence(VkDevice device, VkFence fence, const char* what);

    // vkAcquireNextImageKHR the same way: a presentation engine that never hands out an image is logged
    VkResult AcquireNextImage(VkDevice device, VkSwapchainKHR swapchain, VkSemaphore semaphore, Uint& outImageIndex);
}