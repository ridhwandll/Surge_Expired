// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Defines.hpp"
#include "Surge/Core/Vector.hpp"
#include <volk.h>
#include <string_view>

namespace Surge
{
    inline constexpr const char* VKResultToStringyy(VkResult result)
    {
        switch (result)
        {
        case VK_SUCCESS: return "VK_SUCCESS";
        case VK_NOT_READY: return "VK_NOT_READY";
        case VK_TIMEOUT: return "VK_TIMEOUT";
        case VK_EVENT_SET: return "VK_EVENT_SET";
        case VK_EVENT_RESET: return "VK_EVENT_RESET";
        case VK_INCOMPLETE: return "VK_INCOMPLETE";
        case VK_ERROR_OUT_OF_HOST_MEMORY: return "VK_ERROR_OUT_OF_HOST_MEMORY";
        case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
        case VK_ERROR_INITIALIZATION_FAILED: return "VK_ERROR_INITIALIZATION_FAILED";
        case VK_ERROR_DEVICE_LOST: return "VK_ERROR_DEVICE_LOST";
        case VK_ERROR_MEMORY_MAP_FAILED: return "VK_ERROR_MEMORY_MAP_FAILED";
        case VK_ERROR_LAYER_NOT_PRESENT: return "VK_ERROR_LAYER_NOT_PRESENT";
        case VK_ERROR_EXTENSION_NOT_PRESENT: return "VK_ERROR_EXTENSION_NOT_PRESENT";
        case VK_ERROR_FEATURE_NOT_PRESENT: return "VK_ERROR_FEATURE_NOT_PRESENT";
        case VK_ERROR_INCOMPATIBLE_DRIVER: return "VK_ERROR_INCOMPATIBLE_DRIVER";
        case VK_ERROR_TOO_MANY_OBJECTS: return "VK_ERROR_TOO_MANY_OBJECTS";
        case VK_ERROR_FORMAT_NOT_SUPPORTED: return "VK_ERROR_FORMAT_NOT_SUPPORTED";
        case VK_ERROR_FRAGMENTED_POOL: return "VK_ERROR_FRAGMENTED_POOL";
        case VK_ERROR_UNKNOWN: return "VK_ERROR_UNKNOWN";
        case VK_ERROR_OUT_OF_POOL_MEMORY: return "VK_ERROR_OUT_OF_POOL_MEMORY";
        case VK_ERROR_INVALID_EXTERNAL_HANDLE: return "VK_ERROR_INVALID_EXTERNAL_HANDLE";
        case VK_ERROR_FRAGMENTATION: return "VK_ERROR_FRAGMENTATION";
        case VK_ERROR_INVALID_OPAQUE_CAPTURE_ADDRESS: return "VK_ERROR_INVALID_OPAQUE_CAPTURE_ADDRESS";
        case VK_ERROR_SURFACE_LOST_KHR: return "VK_ERROR_SURFACE_LOST_KHR";
        case VK_ERROR_NATIVE_WINDOW_IN_USE_KHR: return "VK_ERROR_NATIVE_WINDOW_IN_USE_KHR";
        case VK_SUBOPTIMAL_KHR: return "VK_SUBOPTIMAL_KHR";
        case VK_ERROR_OUT_OF_DATE_KHR: return "VK_ERROR_OUT_OF_DATE_KHR";
        case VK_ERROR_INCOMPATIBLE_DISPLAY_KHR: return "VK_ERROR_INCOMPATIBLE_DISPLAY_KHR";
        case VK_ERROR_VALIDATION_FAILED_EXT: return "VK_ERROR_VALIDATION_FAILED_EXT";
        case VK_ERROR_INVALID_SHADER_NV: return "VK_ERROR_INVALID_SHADER_NV";
        case VK_ERROR_INVALID_DRM_FORMAT_MODIFIER_PLANE_LAYOUT_EXT: return "VK_ERROR_INVALID_DRM_FORMAT_MODIFIER_PLANE_LAYOUT_EXT";
        case VK_ERROR_NOT_PERMITTED_EXT: return "VK_ERROR_NOT_PERMITTED_EXT";
        case VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT: return "VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT";
        case VK_THREAD_IDLE_KHR: return "VK_THREAD_IDLE_KHR";
        case VK_THREAD_DONE_KHR: return "VK_THREAD_DONE_KHR";
        case VK_OPERATION_DEFERRED_KHR: return "VK_OPERATION_DEFERRED_KHR";
        case VK_OPERATION_NOT_DEFERRED_KHR: return "VK_OPERATION_NOT_DEFERRED_KHR";
        case VK_PIPELINE_COMPILE_REQUIRED_EXT: return "VK_PIPELINE_COMPILE_REQUIRED_EXT";
        default:
            return "Your mom";
        }
        return nullptr;
    }

    class VulkanRHI;
    class VulkanDebugger
    {
    public:
        VulkanDebugger() = default;
        ~VulkanDebugger() = default;

        bool IsEnabled() const { return mIsEnabled; }
        void Create(VkInstanceCreateInfo& vkInstanceCreateInfo);
        void AddValidationLayers(Vector<const char*>& outInstanceLayers);
        void AddValidationExtensions(Vector<const char*>& outInstanceExtensions)
        {
            outInstanceExtensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
        }
        void SetDebugName(const VulkanRHI& rhi, VkObjectType objType, uint64_t objectHandle, const String& name) const;
        // Command buffer labels, no-ops without VK_EXT_debug_utils
        void BeginLabel(VkCommandBuffer cmd, std::string_view name) const;
        void EndLabel(VkCommandBuffer cmd) const;
        void StartDiagnostics(VkInstance& instance);
        void EndDiagnostics(VkInstance& instance);

    private:
        bool mIsEnabled = false;
        VkDebugUtilsMessengerEXT mDebugMessenger;
        VkDebugUtilsMessengerCreateInfoEXT mDebugCreateInfo{};
    };

}


#ifdef SURGE_DEBUG
// Evaluated once: 'res' is usually the call itself, which the message would otherwise run a second time
#define VK_CALL(res)                                                                                    \
    do                                                                                                  \
    {                                                                                                   \
        const VkResult vkCallResult = (res);                                                            \
        if (vkCallResult != VK_SUCCESS)                                                                 \
            SG_ASSERT_INTERNAL("[Vulkan] Returned value: {0}", Surge::VKResultToStringyy(vkCallResult)); \
    } while (0)
#define SET_VK_DEBUG_NAME(rhi, objType, objHandle, name) (rhi).SetDebugName(objType, objHandle, name)
#define SET_VMA_DEBUG_NAME(rhi, alloc, name) vmaSetAllocationName(rhi.GetAllocator(), alloc, name)
#else
#define VK_CALL(res) res
#define SET_VK_DEBUG_NAME(rhi, objType, objHandle, name)
#define SET_VMA_DEBUG_NAME(rhi, alloc, name)
#endif