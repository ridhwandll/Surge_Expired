// Copyright (c) - SurgeTechnologies - All rights reserved
// Windows entry point
#ifdef SURGE_PLATFORM_WINDOWS

#include "Surge/Core/Core.hpp"
#include "Surge/Core/Client.hpp"
#include "Surge/Core/Logger/LogFile.hpp"
#include "Player.hpp"

#define USE_WINMAIN 1

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

// String resources the Windows export writes into the exe (WindowsExporter::TITLE_STRING_ID/FULLSCREEN_STRING_ID, rcedit).
// Empty in a development build that wasn't exported
static Surge::String LoadExportString(UINT id)
{
    const wchar_t* text = nullptr;
    const int length = LoadStringW(GetModuleHandleW(nullptr), id, reinterpret_cast<LPWSTR>(&text), 0); // 0: a pointer into the resource, no copy
    if(length <= 0)
        return {};

    const int size = WideCharToMultiByte(CP_UTF8, 0, text, length, nullptr, 0, nullptr, nullptr);
    Surge::String result(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, length, result.data(), size, nullptr, nullptr);
    return result;
}

// <Player.exe folder>/Engine/Log, wide API: the install path may hold non-ASCII characters
static Surge::Path GetLogDirectory()
{
    wchar_t exePath[MAX_PATH];
    const DWORD length = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    if(length == 0 || length == MAX_PATH)
        return Surge::Path("Engine") / "Log";

    return Surge::Path(exePath).parent_path() / "Engine" / "Log";
}

#if USE_WINMAIN
int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int)
#else
int main()
#endif

{
    // Real pixels: fullscreen renders at the monitor's resolution instead of being upscaled (blurry) on 125%/150% displays
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const float dpiScale = static_cast<float>(GetDpiForSystem()) / USER_DEFAULT_SCREEN_DPI; // Keeps the window's apparent size

    const Surge::String title = LoadExportString(1);
    Surge::LogFile::Open(GetLogDirectory(), title + ".txt");

    Surge::WindowFlags flags = Surge::WindowFlags::DEFAULT | Surge::WindowFlags::DARK_TITLEBAR;

    if(LoadExportString(2) == "1")
        flags |= Surge::WindowFlags::FULLSCREEN;

    Surge::ClientOptions clientOptions;
    clientOptions.EnableImGui = false;
    clientOptions.RenderFinalImageToSwapchian = true;
    clientOptions.WindowDescription = { static_cast<Surge::Uint>(INITIAL_WIDTH * dpiScale), static_cast<Surge::Uint>(INITIAL_HEIGHT * dpiScale),
                                        title.empty() ? "Player" : title, flags };

    Surge::Player* app = Surge::MakeClient<Surge::Player>();
    app->SetOptions(clientOptions);

    Surge::Core::Initialize(app);
    Surge::Core::Run();
    Surge::Core::Shutdown();
    Surge::LogFile::Close();
}

#endif // SURGE_PLATFORM_WINDOWS
