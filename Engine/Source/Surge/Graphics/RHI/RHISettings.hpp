#pragma once
#include "Surge/Core/Defines.hpp"

// Settings file for RHI, no instantiation of struct, just modify here as-is

namespace Surge
{	
    struct RHISettings
    {
        inline static bool RENDER_TO_SWAPCHAIN = false;    // For Runtime/Player we do RENDER_TO_SWAPCHAIN = true, else RENDER_TO_SWAPCHAIN = false for Editor
        inline static constexpr Uint FRAMES_IN_FLIGHT = 2; // (RID) We default to 2 because we are a mobile engine 8)
        inline static constexpr bool GPU_TIMING = true;    // false compiles GPU timestamp queries out entirely (no query pool, every scope call is a no-op)
//#ifdef SURGE_DEBUG
//        inline static constexpr bool DEBUG_LABELS = true;  // Named groups in RenderDoc & co (CmdBeginDebugLabel), needs VK_EXT_debug_utils: debug builds only
//#else
//        inline static constexpr bool DEBUG_LABELS = false;
//#endif
        inline static constexpr bool DEBUG_LABELS = true;
    };
}