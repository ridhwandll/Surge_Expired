// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once

#if defined(SURGE_PLATFORM_WINDOWS) || defined(SURGE_PLATFORM_ANDROID)
#include "Surge/Graphics/RHI/Vulkan/VulkanRHI.hpp"
namespace Surge
{
    using BackendRHI = VulkanRHI;
}
#elif defined(SURGE_PLATFORM_APPLE)
#include "Surge/Graphics/RHI/Metal/MetalRHI.hpp"
#error BackendRHI.hpp: This file doesn't exist yet, but will be implemented in the future when we add support for Apple platforms
namespace Surge
{
    using BackendRHI = MetalRHI;
}
#else
#error Unknown RHI Platform!
#endif