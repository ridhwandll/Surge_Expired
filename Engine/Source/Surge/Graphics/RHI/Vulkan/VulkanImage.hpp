// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Graphics/RHI/RHIDescs.hpp"
#include "Surge/Graphics/RHI/Vulkan/VulkanResourceEntries.hpp"
#include <volk.h>

namespace Surge
{
    class VulkanRHI;
    class VulkanImage
    {
    public:
        static ImageEntry Create(const VulkanRHI& rhi, const ImageDesc& desc);
        static void Destroy(const VulkanRHI& rhi, ImageEntry& entry);
        static void UploadData(VulkanRHI& rhi, ImageHandle h, const void* data, Uint size);
        static void UploadCompressedData(VulkanRHI& rhi, ImageHandle h, const MipUploadData* mips, Uint mipCount);

        // Record a pipeline barrier that transitions the image layout, Updates entry.Layout to newLayout after recording
        static void TransitionLayout(VkCommandBuffer cmd, ImageEntry& entry, VkImageLayout newLayout);

        // Fills one barrier to newLayout and ORs its stages in, updates entry.Layout. false (barrier untouched): already in that layout
        static bool MakeLayoutBarrier(ImageEntry& entry, VkImageLayout newLayout, VkImageMemoryBarrier& barrier, VkPipelineStageFlags& srcStages, VkPipelineStageFlags& dstStages);

        // Blits level 0 of every layer down the mip chain inside a frame (outside render passes), leaves the image SHADER_READ_ONLY
        static void RecordMipmapGeneration(VulkanRHI& rhi, VkCommandBuffer cmd, ImageEntry& entry);
    private:
        static void GenerateMipmaps(VulkanRHI& rhi, VkCommandBuffer cmd, ImageEntry& entry);
    };

}