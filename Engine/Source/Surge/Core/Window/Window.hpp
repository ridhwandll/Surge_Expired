// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Defines.hpp"
#include "Surge/Core/Events/Event.hpp"
#include <functional>
#include <glm/glm.hpp>

namespace Surge
{
    enum class WindowFlags : Uint
    {
        MINIMIZED = BIT(1),
        MAXIMIZED = BIT(2),
        DEFAULT = BIT(3),
        NO_TITLEBAR = BIT(4), // Only works when ImGui is enabled, otherwise it will be ignored
        DARK_TITLEBAR = BIT(5), // Windows: dark caption buttons, black caption + white title on Windows 11. No-op elsewhere
        FULLSCREEN = BIT(6)     // Start in borderless fullscreen (Window::SetFullscreen)
    };
    MAKE_BIT_ENUM(WindowFlags, Uint);

    enum class WindowState
    {
        NORMAL = 0,
        MINIMIZED
    };

    struct WindowDesc
    {
        WindowDesc(Uint width, Uint height, const String& title, WindowFlags flags = WindowFlags::DEFAULT, const glm::vec3& borderColor = glm::vec3(0.0f))
            : Width(width), Height(height), Title(title), Flags(flags), BorderColor(borderColor) {}
        WindowDesc() : Width(1280), Height(720), Title("Surge Window"), Flags(WindowFlags::DEFAULT) {}
        ~WindowDesc() = default;

        Uint Width;
        Uint Height;
        String Title;
        WindowFlags Flags;
        glm::vec3 BorderColor = glm::vec3 { 0.0 };
    };

    class Window
    {
    public:
        virtual ~Window() = default;

        virtual void Update() = 0;
        virtual void Minimize() = 0;
        virtual void Maximize() = 0;
        virtual void RestoreFromMaximize() = 0;
        virtual void RestoreFromMinimize() {} // Right away: a minimized window runs no frames. No-op where unsupported
        virtual void RegisterEventCallback(std::function<void(Event&)> eventCallback) = 0;

        virtual bool IsWindowMaximized() const = 0;
        virtual bool IsWindowMinimized() const = 0;

        // Get/Set the title Window(in pixels)
        virtual String GetTitle() const = 0;
        virtual void SetTitle(const String& name) = 0;

        // Get/Set the position of the Window(in pixels)
        virtual glm::vec2 GetPos() const = 0;
        virtual void SetPos(const glm::vec2& pos) const = 0;

        // Get/Set the size of the Window(in pixels)
        virtual glm::vec2 GetSize() const = 0;
        virtual void SetSize(const glm::vec2& size) const = 0;

        virtual WindowState GetWindowState() const = 0;
        virtual void ShowConsole(bool show) const = 0;
        virtual void* GetNativeWindowHandle() = 0;

        // Accept files dragged from the OS (FilesDroppedEvent), off by default. No-op where unsupported
        virtual void SetFileDropEnabled(bool) {}

        // WindowFlags::NO_TITLEBAR: height (pixels) of the band at the top that drags the window where ImGui doesn't use the mouse. No-op where unsupported
        virtual void SetCaptionHeight(float) {}

        // Borderless fullscreen on the window's monitor, applied at the frame end (IsFullscreen returns the request right away).
        // Android is always fullscreen
        virtual void SetFullscreen(bool) {}
        virtual bool IsFullscreen() const { return false; }

        const WindowDesc& GetData() const { return mWindowData; }

        // Core's "[Window] Initialized" log line
        String GetInitSummary() const
        {
            const glm::vec2 size = GetSize();
            return std::format("{}x{}{}", static_cast<int>(size.x), static_cast<int>(size.y), IsFullscreen() ? ", fullscreen" : "");
        }

    protected:
        WindowDesc mWindowData;
    };
} // namespace Surge