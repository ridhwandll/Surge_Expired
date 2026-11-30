// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

namespace Surge
{
    // Input that arrived in a floating ImGui viewport window (Editor, ImGui multi-viewports), sent to the Surge window so the engine sees it too:
    // Scene/Game views and key shortcuts work in a floating window. ImGui already handled it there, the Surge window skips ImGui for it.
    // Mouse coordinates are converted to the Surge window's client space (may be outside it)
    constexpr UINT SURGE_WM_FORWARDED_INPUT = WM_APP + 0x53;

    struct ForwardedInput
    {
        UINT Message = 0;
        WPARAM WParam = 0;
        LPARAM LParam = 0;
    };

} // namespace Surge
