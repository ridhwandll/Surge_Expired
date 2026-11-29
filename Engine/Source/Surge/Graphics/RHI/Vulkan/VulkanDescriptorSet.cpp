// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Surge/Graphics/RHI/Vulkan/VulkanDescriptorSet.hpp"
#include "Surge/Graphics/RHI/Vulkan/VulkanRHI.hpp"
#include "Surge/Graphics/RHI/Vulkan/VulkanUtils.hpp"

// Set to 1 for debugging the descriptor set creation and destruction
#define LOG_DESCRIPTOR_SET_CREATION_DESTRUCTION_COUNT 0

namespace Surge
{
#if LOG_DESCRIPTOR_SET_CREATION_DESTRUCTION_COUNT
    static Uint sActiveDescriptorSets = 0;
#endif

    DescriptorSetEntry VulkanDescriptorSet::Create(const VulkanRHI& rhi, const PipelineEntry* pipeline, Uint setNumber, DescriptorUpdateFrequency frequency, const char* debugName /*= nullptr*/)
    {
        VkDevice device = rhi.GetDevice();
        const Vector<VkDescriptorPool>& pools = rhi.GetNonResetableDescriptorPools();

        DescriptorSetEntry entry = {};
        entry.Frequency = frequency;
        entry.Count = (frequency == DescriptorUpdateFrequency::DYNAMIC) ? RHISettings::FRAMES_IN_FLIGHT : 1;

        VkDescriptorSetLayout layout = pipeline->DescSetLayouts[setNumber];
        SG_ASSERT(layout, "VulkanDescriptorSet::Create: invalid VkDescriptorSetLayout");

        for(Uint i = 0; i < entry.Count; i++)
        {
            VkDescriptorSetAllocateInfo allocInfo = {};
            allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
            allocInfo.descriptorPool = pools[i];
            allocInfo.descriptorSetCount = 1;
            allocInfo.pSetLayouts = &layout;
            VkResult res = vkAllocateDescriptorSets(device, &allocInfo, &entry.Sets[i]);

            if(res == VK_ERROR_OUT_OF_POOL_MEMORY)
                Log<Severity::Fatal>("vkAllocateDescriptorSets returned VK_ERROR_OUT_OF_POOL_MEMORY");

#if SURGE_DEBUG
            VK_CALL(res);
#endif

            String name = String(debugName) + (entry.Count > 1 ? " [Frame " + std::to_string(i) + "]" : "");
            SET_VK_DEBUG_NAME(rhi, VK_OBJECT_TYPE_DESCRIPTOR_SET, (uint64_t)entry.Sets[i], name);
        }

#if LOG_DESCRIPTOR_SET_CREATION_DESTRUCTION_COUNT
        sActiveDescriptorSets++;
        Log<Severity::Info>("VulkanDescriptorSet::Create: Active descriptor sets: {0}", sActiveDescriptorSets);
#endif
        return entry;
    }

    void VulkanDescriptorSet::Bind(VkCommandBuffer cmd, VkPipelineBindPoint bindPoint, VkPipelineLayout pipelineLayout, VkDescriptorSet setHandle, DescriptorSetSlot slot)
    {
        vkCmdBindDescriptorSets(cmd, bindPoint, pipelineLayout, (Uint)slot, 1, &setHandle, 0, nullptr);
    }

    void VulkanDescriptorSet::Update(const VulkanRHI& rhi, DescriptorSetEntry& entry, const DescriptorWrite* writes, Uint writeCount, Uint frameIndex)
    {
        // Dynamic: write into current frame's copy
        // Static: write into the single copy
        VkDescriptorSet targetSet = (entry.Frequency == DescriptorUpdateFrequency::DYNAMIC) ? entry.Sets[frameIndex] : entry.Sets[0];

        Vector<VkDescriptorImageInfo> imageInfos;
        Vector<VkDescriptorBufferInfo> bufferInfos;
        Vector<VkWriteDescriptorSet> vkWrites;
        imageInfos.reserve(writeCount);
        bufferInfos.reserve(writeCount);
        vkWrites.reserve(writeCount);

        for(Uint i = 0; i < writeCount; i++)
        {
            const DescriptorWrite& w = writes[i];

            VkWriteDescriptorSet vkWrite = {};
            vkWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            vkWrite.dstSet = targetSet;
            vkWrite.dstBinding = w.Binding;
            vkWrite.dstArrayElement = w.ArrayIndex;
            vkWrite.descriptorCount = 1;
            vkWrite.descriptorType = VulkanUtils::ToVkDescriptorType(w.Type);

            switch(w.Type)
            {
                case DescriptorType::TEXTURE:
                case DescriptorType::STORAGE_TEXTURE:
                {
                    const ImageEntry* tex = rhi.mTexturePool.Get(w.Texture);
                    SG_ASSERT(tex, "UpdateDescriptorSet: invalid TextureHandle at slot");

                    // Storage images have no sampler
                    const SamplerEntry* smp = rhi.mSamplerPool.Get(w.Sampler);
                    SG_ASSERT(smp || w.Type == DescriptorType::STORAGE_TEXTURE, "UpdateDescriptorSet: invalid SamplerHandle at slot");

                    VkDescriptorImageInfo img = {};
                    img.sampler = smp ? smp->Sampler : VK_NULL_HANDLE;
                    img.imageView = tex->View;
                    img.imageLayout = (w.Type == DescriptorType::STORAGE_TEXTURE) ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                    imageInfos.push_back(img);
                    vkWrite.pImageInfo = &imageInfos.back();
                    break;
                }
                case DescriptorType::UNIFORM_BUFFER:
                case DescriptorType::STORAGE_BUFFER:
                {
                    const BufferEntry* buf = rhi.mBufferPool.Get(w.Buffer);
                    SG_ASSERT(buf, "UpdateDescriptorSet: invalid BufferHandle at slot");

                    VkDescriptorBufferInfo bufInfo = {};
                    bufInfo.buffer = buf->Buffer;
                    bufInfo.offset = w.BufferOffset;
                    bufInfo.range = (w.BufferRange == 0) ? buf->Desc.Size : w.BufferRange;
                    bufferInfos.push_back(bufInfo);
                    vkWrite.pBufferInfo = &bufferInfos.back();
                    break;
                }
                default:
                    SG_ASSERT(false, "UpdateDescriptorSet: unhandled DescriptorType");
                    break;
            }
            vkWrites.push_back(vkWrite);
        }

        vkUpdateDescriptorSets(rhi.GetDevice(), (Uint)vkWrites.size(), vkWrites.data(), 0, nullptr);
    }

    void VulkanDescriptorSet::Destroy(const VulkanRHI& rhi, DescriptorSetEntry& entry)
    {
        VkDevice device = rhi.GetDevice();
        const Vector<VkDescriptorPool>& pools = rhi.GetNonResetableDescriptorPools();

        for(Uint index = 0; index < entry.Count; index++)
        {
            VkDescriptorPool pool = pools[index];
            vkFreeDescriptorSets(device, pool, 1, &entry.Sets[index]);
            entry.Sets[index] = VK_NULL_HANDLE;
        }
#if LOG_DESCRIPTOR_SET_CREATION_DESTRUCTION_COUNT
        sActiveDescriptorSets--;
        Log<Severity::Trace>("VulkanDescriptorSet::Destroy: Active descriptor sets remaining: {0}", sActiveDescriptorSets);
#endif
    }

}
