// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Surge/Platform/Windows/WindowsWindow.hpp"
#include "Surge/Platform/Windows/WindowsMessages.hpp"
#include "Surge/Core/Core.hpp"
#include "Surge/Core/Time/Clock.hpp"
#include <imgui.h>
#include <dwmapi.h>
#include <windowsx.h>
#include <shellapi.h>
#include <algorithm>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace Surge
{
    // Windows synthesizes mouse messages from touch/pen contacts (for apps that only understand the mouse), those carry this
    // signature in their extra info. The contact itself is reported as Touch*Event (WM_POINTER*), so these are flagged
    static bool IsMouseMessageFromTouch()
    {
        constexpr LPARAM SIGNATURE_MASK = 0xFFFFFF00;
        constexpr LPARAM MI_WP_SIGNATURE = 0xFF515700;
        return (GetMessageExtraInfo() & SIGNATURE_MASK) == MI_WP_SIGNATURE;
    }

    // WM_POINTER* for touch and pen contacts -> Touch*Event. Returns false for the mouse (it keeps using WM_*BUTTON*)
    static bool HandlePointerMessage(const std::function<void(Event&)>& callback, HWND hWnd, UINT msg, WPARAM wParam)
    {
        const UINT32 pointerId = GET_POINTERID_WPARAM(wParam);

        // Capture lost: pointer info may already be gone, cancel the contact (no-op if this id isn't a touch)
        if (msg == WM_POINTERCAPTURECHANGED)
        {
            POINT cursor = {};
            GetCursorPos(&cursor);
            ScreenToClient(hWnd, &cursor);
            if (callback)
            {
                TouchReleasedEvent event(static_cast<int64_t>(pointerId), static_cast<float>(cursor.x), static_cast<float>(cursor.y), true);
                callback(event);
            }
            return true;
        }

        POINTER_INPUT_TYPE type = PT_POINTER;
        if (!GetPointerType(pointerId, &type) || (type != PT_TOUCH && type != PT_PEN))
            return false;

        POINTER_INFO info = {};
        if (!GetPointerInfo(pointerId, &info))
            return false;

        POINT p = info.ptPixelLocation;
        ScreenToClient(hWnd, &p);
        const float x = static_cast<float>(p.x);
        const float y = static_cast<float>(p.y);
        const int64_t id = static_cast<int64_t>(pointerId);

        float pressure = 1.0f;
        if (type == PT_TOUCH)
        {
            POINTER_TOUCH_INFO touchInfo = {};
            if (GetPointerTouchInfo(pointerId, &touchInfo) && (touchInfo.touchMask & TOUCH_MASK_PRESSURE) && touchInfo.pressure > 0)
                pressure = static_cast<float>(touchInfo.pressure) / 1024.0f;
        }

        if (!callback)
            return true;

        switch (msg)
        {
            case WM_POINTERDOWN:
            {
                TouchPressedEvent event(id, x, y, pressure);
                callback(event);
                break;
            }
            case WM_POINTERUPDATE:
            {
                if (!IS_POINTER_INCONTACT_WPARAM(wParam)) // Pen hovering above the screen
                    break;
                TouchMovedEvent event(id, x, y, pressure);
                callback(event);
                break;
            }
            case WM_POINTERUP:
            {
                TouchReleasedEvent event(id, x, y, (info.pointerFlags & POINTER_FLAG_CANCELED) != 0);
                callback(event);
                break;
            }
        }
        return true;
    }

    // Shift/Ctrl/Alt as their left/right keys, the same way for presses and releases: InputState pairs them by code
    static Key TranslateKey(WPARAM virtualKey, LPARAM lParam)
    {
        const bool isExtended = (lParam & 0x01000000) != 0;
        switch (virtualKey)
        {
            case VK_SHIFT: return static_cast<Key>(MapVirtualKey(static_cast<UINT>((lParam & 0x00ff0000) >> 16), MAPVK_VSC_TO_VK_EX)); // From the scancode
            case VK_CONTROL: return static_cast<Key>(isExtended ? VK_RCONTROL : VK_LCONTROL);
            case VK_MENU: return static_cast<Key>(isExtended ? VK_RMENU : VK_LMENU);
            default: return static_cast<Key>(virtualKey);
        }
    }

    // The executable's first icon group. The Editor's .rc declares it as ID 1, rcedit (Windows export) adds it as ID 0 to a Player without one
    static BOOL CALLBACK LoadFirstIconGroup(HMODULE module, LPCSTR, LPSTR name, LONG_PTR param)
    {
        HICON* icons = reinterpret_cast<HICON*>(param);
        icons[0] = static_cast<HICON>(LoadImage(module, name, IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_SHARED));
        icons[1] = static_cast<HICON>(LoadImage(module, name, IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));
        return FALSE; // Stop at the first one
    }

    static std::wstring Utf8ToWide(const String& text)
    {
        const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
        std::wstring result(static_cast<size_t>(length), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), length);
        return result;
    }

    WindowsWindow::WindowsWindow(const WindowDesc& windowData)
    {
        mWindowData = windowData;
        HINSTANCE hInstance = GetModuleHandle(nullptr); 

        WNDCLASSEX wc = {};
        wc.cbSize = sizeof(WNDCLASSEX);

        const ClientOptions& options = Surge::Core::GetClient()->GetClientOptions();

        if(options.WindowDescription.Flags & WindowFlags::NO_TITLEBAR)
            wc.lpfnWndProc = WindowProcBorderless;
        else
            wc.lpfnWndProc = WindowProcWithoutImGui;

        wc.style = CS_CLASSDC;
        wc.hInstance = hInstance;
        wc.lpszClassName = "Surge Win32Window";
        wc.hbrBackground = static_cast<HBRUSH>(GetStockObject((mWindowData.Flags & WindowFlags::DARK_TITLEBAR) ? BLACK_BRUSH : DKGRAY_BRUSH));
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);

        HICON icons[2] = {};
        EnumResourceNames(hInstance, RT_GROUP_ICON, LoadFirstIconGroup, reinterpret_cast<LONG_PTR>(icons));
        SetLastError(0); // Stopping the enumeration early reports ERROR_RESOURCE_ENUM_USER_STOP
        wc.hIcon = icons[0];
        wc.hIconSm = icons[1] ? icons[1] : icons[0];
        wc.cbClsExtra = 0;

        RegisterClassEx(&wc);
        SURGE_GET_WIN32_LAST_ERROR;

        // Created hidden: title and caption colors are set before the first paint, no light caption flashing
        glm::ivec2 screenSize = Platform::GetScreenSize();
        mWin32Window = CreateWindow(wc.lpszClassName, "",
                                    WS_OVERLAPPEDWINDOW, (screenSize.x - mWindowData.Width) / 2, (screenSize.y - mWindowData.Height) / 2, mWindowData.Width,
                                    mWindowData.Height, nullptr, NULL, wc.hInstance, this);

        SURGE_GET_WIN32_LAST_ERROR
        SG_ASSERT(mWin32Window, "WindowsWindow creation failure!");
        ApplyTitle(GetWindowTitle());
        ApplyTitlebarStyle();

        // Fix missing drop shadow and Windows 11 Rounded corners
        MARGINS ShadowMargins;
        ShadowMargins = {1, 1, 1, 1};
        DwmExtendFrameIntoClientArea(mWin32Window, &ShadowMargins);
        SURGE_GET_WIN32_LAST_ERROR

        if(auto& bc = windowData.BorderColor; bc != glm::vec3(0.0f))
        {
            COLORREF borderColor = RGB(bc.r * 255, bc.g * 255, bc.b * 255);
            DwmSetWindowAttribute(mWin32Window, DWMWA_BORDER_COLOR, &borderColor, sizeof(borderColor));
            SURGE_GET_WIN32_LAST_ERROR
        }

        if(mWindowData.Flags & WindowFlags::FULLSCREEN)
        {
            // Still hidden: the first frame shows fullscreen. No ApplyFlags, maximizing would shrink it to the work area
            mWantsFullscreen = true;
            ApplyFullscreen(true);
            ShowWindow(mWin32Window, SW_SHOW);
        }
        else
        {
            ApplyFlags();
            if(!IsWindowVisible(mWin32Window)) // No show flag (Editor: NO_TITLEBAR only)
                ShowWindow(mWin32Window, SW_SHOW);
        }
    }

    WindowsWindow::~WindowsWindow()
    {
        DestroyWindow(mWin32Window);
    }

    void WindowsWindow::Update()
    {
        SURGE_PROFILE_FUNC("WindowsWindow::Update()");

#ifdef SURGE_DEBUG
        constexpr Uint updateTitleEveryNFrames = 60;
        static Uint frameCount = updateTitleEveryNFrames;
        frameCount++;
        if(frameCount >= updateTitleEveryNFrames)
        {
            ApplyTitle(GetWindowTitle());
            frameCount = 0;
        }
#endif

        // Nothing to draw while minimized
        if (IsIconic(mWin32Window))
            WaitMessage();

        MSG msg;
        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
    }

    void WindowsWindow::Minimize()
    {
        Core::AddFrameEndCallback([this]() {
            ShowWindow(mWin32Window, SW_MINIMIZE);
            mWindowState = WindowState::MINIMIZED;
        });
    }

    void WindowsWindow::Maximize()
    {
        Core::AddFrameEndCallback([this]() { ShowWindow(mWin32Window, SW_MAXIMIZE); });
    }

    void WindowsWindow::RestoreFromMaximize()
    {
        Core::AddFrameEndCallback([this]() { ShowWindow(mWin32Window, SW_SHOWNORMAL); });
    }

    void WindowsWindow::RestoreFromMinimize()
    {
        if(IsWindowMinimized())
            SendMessage(mWin32Window, WM_SYSCOMMAND, SC_RESTORE, 0); // Like a click on the taskbar button: the handler updates mWindowState
    }

    bool WindowsWindow::IsWindowMaximized() const
    {
        return IsMaximized(mWin32Window);
    }

    bool WindowsWindow::IsWindowMinimized() const
    {
        return IsIconic(mWin32Window);
    }

    void WindowsWindow::SetTitle(const String& name)
    {
        mWindowData.Title = name;
        ApplyTitle(GetWindowTitle());
    }

    glm::vec2 WindowsWindow::GetPos() const
    {
        POINT pos = {0, 0};
        ClientToScreen(mWin32Window, &pos);
        return {static_cast<float>(pos.x), static_cast<float>(pos.y)};
    }

    void WindowsWindow::SetPos(const glm::vec2& pos) const
    {
        Surge::Core::AddFrameEndCallback([&, pos] {
            SetWindowPos(mWin32Window, nullptr, static_cast<int>(pos.x), static_cast<int>(pos.y), 0, 0, SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOSIZE);
        });
    }

    glm::vec2 WindowsWindow::GetSize() const
    {
        RECT rect;
        glm::vec2 result;
        if (GetClientRect(mWin32Window, &rect))
        {
            result.x = static_cast<float>(rect.right - rect.left);
            result.y = static_cast<float>(rect.bottom - rect.top);
        }
        return result;
    }

    void WindowsWindow::SetSize(const glm::vec2& size) const
    {
        Surge::Core::AddFrameEndCallback([&, size] {
            RECT rect = {0, 0, (LONG)size.x, (LONG)size.y};
            SetWindowPos(mWin32Window, HWND_TOP, 0, 0, rect.right - rect.left, rect.bottom - rect.top, SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_NOMOVE | SWP_NOZORDER);
        });
    }

    void WindowsWindow::ShowConsole(bool show) const
    {
        if (show)
            ShowWindow(GetConsoleWindow(), SW_SHOW);
        else
            ShowWindow(GetConsoleWindow(), SW_HIDE);
    }

    void WindowsWindow::ApplyFlags()
    {
        const WindowFlags& flags = mWindowData.Flags;

        if (!((flags & WindowFlags::MAXIMIZED) && (flags & WindowFlags::MINIMIZED)))
        {
            if (flags & WindowFlags::MAXIMIZED)
                ShowWindow(mWin32Window, SW_SHOWMAXIMIZED);
            if (flags & WindowFlags::MINIMIZED)
                ShowWindow(mWin32Window, SW_SHOWMINIMIZED);
            if (flags & WindowFlags::DEFAULT)
                ShowWindow(mWin32Window, SW_SHOWDEFAULT);
        }
    }

    void WindowsWindow::SetFullscreen(bool fullscreen)
    {
        if(fullscreen == mWantsFullscreen)
            return;

        // The style/size change resizes the swapchain: at the frame end, like SetSize. The last request of a frame wins
        mWantsFullscreen = fullscreen;
        Core::AddFrameEndCallback([this]() { ApplyFullscreen(mWantsFullscreen); });
    }

    void WindowsWindow::ApplyFullscreen(bool fullscreen)
    {
        if(fullscreen == mFullscreen)
            return;

        // Borderless fullscreen (a popup covering the monitor): DWM flips it like exclusive fullscreen, Alt+Tab stays instant
        const LONG_PTR style = GetWindowLongPtr(mWin32Window, GWL_STYLE);
        if(fullscreen)
        {
            mWindowedPlacement.length = sizeof(WINDOWPLACEMENT);
            GetWindowPlacement(mWin32Window, &mWindowedPlacement);
            if(mWindowedPlacement.showCmd != SW_SHOWMAXIMIZED) // Hidden at startup or minimized: come back as a normal window
                mWindowedPlacement.showCmd = SW_SHOWNORMAL;

            SetWindowLongPtr(mWin32Window, GWL_STYLE, (style & ~WS_OVERLAPPEDWINDOW) | WS_POPUP);
            mFullscreen = true;
            FitToMonitor();
        }
        else
        {
            SetWindowLongPtr(mWin32Window, GWL_STYLE, (style & ~WS_POPUP) | WS_OVERLAPPEDWINDOW);
            mFullscreen = false;
            SetWindowPlacement(mWin32Window, &mWindowedPlacement);
            SetWindowPos(mWin32Window, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        }
    }

    void WindowsWindow::FitToMonitor() const
    {
        MONITORINFO monitor = {};
        monitor.cbSize = sizeof(MONITORINFO);
        if(!GetMonitorInfo(MonitorFromWindow(mWin32Window, MONITOR_DEFAULTTONEAREST), &monitor))
            return;

        const RECT& r = monitor.rcMonitor;
        SetWindowPos(mWin32Window, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }

    void WindowsWindow::ApplyTitlebarStyle() const
    {
        if(!(mWindowData.Flags & WindowFlags::DARK_TITLEBAR))
            return;

        // Dark caption buttons and title (Windows 10 1809-1909 only know the undocumented attribute 19)
        const BOOL darkMode = TRUE;
        if(FAILED(DwmSetWindowAttribute(mWin32Window, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkMode, sizeof(darkMode))))
            DwmSetWindowAttribute(mWin32Window, 19, &darkMode, sizeof(darkMode));

        // Windows 11: pure black caption, white title. Fails harmlessly on Windows 10, which keeps the dark grey caption
        const COLORREF captionColor = RGB(0, 0, 0);
        const COLORREF textColor = RGB(255, 255, 255);
        DwmSetWindowAttribute(mWin32Window, DWMWA_CAPTION_COLOR, &captionColor, sizeof(captionColor));
        DwmSetWindowAttribute(mWin32Window, DWMWA_TEXT_COLOR, &textColor, sizeof(textColor));
    }

    void WindowsWindow::ApplyTitle(const String& title) const
    {
        // The window class is ANSI: SetWindowTextA would show UTF-8 titles garbled and SetWindowTextW converts to the ANSI code page
        // on its way through our window proc. DefWindowProcW stores the UTF-16 text directly
        const std::wstring wideTitle = Utf8ToWide(title);
        DefWindowProcW(mWin32Window, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(wideTitle.c_str()));
    }

    String WindowsWindow::GetWindowTitle() const
    {
#ifdef SURGE_DEBUG
        return std::format("{} <DEBUG> {:.2f}ms", mWindowData.Title, Core::GetClock().GetMilliseconds());
#else
        return mWindowData.Title;
#endif
    }

    void WindowsWindow::SetFileDropEnabled(bool enabled)
    {
        DragAcceptFiles(mWin32Window, enabled ? TRUE : FALSE);
    }

    LRESULT WindowsWindow::WindowProcWithoutImGui(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
    {
        // Input of a floating ImGui viewport window (VulkanImGui): ImGui handled it there, only the engine's events are made here
        const bool forwarded = msg == SURGE_WM_FORWARDED_INPUT;
        if (forwarded)
        {
            const ForwardedInput* input = reinterpret_cast<const ForwardedInput*>(lParam);
            msg = input->Message;
            wParam = input->WParam;
            lParam = input->LParam;
        }
        else if (ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam))
            return true;

        auto triggerResizeCallback = [hWnd](UINT width, UINT height) {
            WindowsWindow* data = reinterpret_cast<WindowsWindow*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
            if(!data)
                return; // (Rid) Prevents crashes if message fires before WM_CREATE finishes

            data->mWindowData.Width = width;
            data->mWindowData.Height = height;

            WindowResizeEvent event(width, height);
            if(data->mEventCallback != nullptr)
                data->mEventCallback(event);
            };

        switch (msg)
        {
            case WM_ENTERSIZEMOVE:
            {
                WindowsWindow* data = reinterpret_cast<WindowsWindow*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
                data->mIsWindowResizing = true;
                break;
            }
            case WM_EXITSIZEMOVE:
            {
                WindowsWindow* data = reinterpret_cast<WindowsWindow*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
                data->mIsWindowResizing = false;

                RECT rect; // (Rid) WM_EXITSIZEMOVE doesn't contain sizes in lParam. Fetch actual client rect dimensions manually.
                GetClientRect(hWnd, &rect);
                UINT width = static_cast<UINT>(rect.right - rect.left);
                UINT height = static_cast<UINT>(rect.bottom - rect.top);
                triggerResizeCallback(width, height);

                break;
            }
            case WM_CREATE:
            {
                LPCREATESTRUCT const params = reinterpret_cast<LPCREATESTRUCT>(lParam);
                WindowsWindow* const wnd = reinterpret_cast<WindowsWindow* const>(params->lpCreateParams);
                SetWindowLongPtr(hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(wnd));

                HINSTANCE hInstance = GetModuleHandle(nullptr);
                wnd->mSplashBitmap = (HBITMAP)LoadImage(hInstance, MAKEINTRESOURCE(2), IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION );

                if(wnd->mSplashBitmap == nullptr)
                {
                    DWORD error = GetLastError();
                    // If this prints, the resource system failed to locate ID 2 inside the binary.
                    OutputDebugStringA(("Failed to load splash bitmap! Error Code: " + std::to_string(error) + "\n").c_str());
                }
                break;
            }
            case WM_CLOSE:
            {
                WindowsWindow* data = reinterpret_cast<WindowsWindow*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
                WindowClosedEvent event;
                data->mEventCallback(event);
                break;
            }
            case WM_SIZE:
            {
                WindowsWindow* data = reinterpret_cast<WindowsWindow*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
                if(data && data->mIsWindowResizing)
                {
                    InvalidateRect(hWnd, nullptr, FALSE);
                    UpdateWindow(hWnd);
                    break;
                }
                triggerResizeCallback(LOWORD(lParam), HIWORD(lParam));
                break;
            }
            case WM_DISPLAYCHANGE:
            {
                // Resolution changed or a monitor went away: cover the monitor again
                WindowsWindow* data = reinterpret_cast<WindowsWindow*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
                if(data && data->mFullscreen)
                    data->FitToMonitor();
                return DefWindowProc(hWnd, msg, wParam, lParam);
            }
            case WM_KEYUP:
            case WM_SYSKEYUP: // Keys released while Alt is held (Enter let go before Alt in Alt+Enter), Alt itself, F10
            {
                WindowsWindow* data = reinterpret_cast<WindowsWindow*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
                KeyReleasedEvent event(static_cast<KeyCode>(TranslateKey(wParam, lParam)));
                data->mEventCallback(event);
                break; // Not to DefWindowProc: a lone Alt/F10 release would enter menu mode, which eats the next key press
            }
            case WM_CHAR:
            {
                WindowsWindow* data = reinterpret_cast<WindowsWindow*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
                KeyTypedEvent event(static_cast<KeyCode>(wParam));
                data->mEventCallback(event);
                break;
            }
            case WM_SYSCHAR:
            {
                // Alt+letter shortcuts (Script Editor: Alt+G, Alt+M, Alt+Shift+O): DefWindowProc would look for a menu mnemonic and ding.
                // Alt+Space still opens the system menu
                if(wParam == VK_SPACE)
                    return DefWindowProc(hWnd, msg, wParam, lParam);
                break;
            }
            case WM_KEYDOWN:
            case WM_SYSKEYDOWN: // For Alt key
            {
                WindowsWindow* data = reinterpret_cast<WindowsWindow*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
                const uint16_t repeatCount = static_cast<uint16_t>(lParam & 0xffff);
                KeyPressedEvent event(TranslateKey(wParam, lParam), repeatCount);
                data->mEventCallback(event);
                // Alt+F4 closes the window. Not with NO_TITLEBAR: the Editor closes through its unsaved changes prompt
                if (msg == WM_SYSKEYDOWN && !forwarded && !(data->mWindowData.Flags & WindowFlags::NO_TITLEBAR))
                    return DefWindowProc(hWnd, msg, wParam, lParam);
                break;
            }
            case WM_POINTERDOWN:
            case WM_POINTERUPDATE:
            case WM_POINTERUP:
            case WM_POINTERCAPTURECHANGED:
            {
                // Touch/pen contacts become touches, DefWindowProc still synthesizes the mouse messages (ImGui/Editor need them)
                WindowsWindow* data = reinterpret_cast<WindowsWindow*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
                if (data)
                    HandlePointerMessage(data->mEventCallback, hWnd, msg, wParam);
                return DefWindowProc(hWnd, msg, wParam, lParam);
            }
            case WM_DROPFILES:
            {
                WindowsWindow* data = reinterpret_cast<WindowsWindow*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
                HDROP drop = reinterpret_cast<HDROP>(wParam);
                if(data && data->mEventCallback)
                {
                    const UINT count = DragQueryFileA(drop, 0xFFFFFFFF, nullptr, 0);
                    Vector<String> paths;
                    paths.reserve(count);
                    for(UINT i = 0; i < count; i++)
                    {
                        String path(DragQueryFileA(drop, i, nullptr, 0), '\0');
                        DragQueryFileA(drop, i, path.data(), static_cast<UINT>(path.size() + 1));
                        std::replace(path.begin(), path.end(), '\\', '/');
                        paths.push_back(std::move(path));
                    }

                    POINT point = {};
                    DragQueryPoint(drop, &point);
                    FilesDroppedEvent event(std::move(paths), static_cast<float>(point.x), static_cast<float>(point.y));
                    data->mEventCallback(event);
                }
                DragFinish(drop);
                return 0;
            }
            case WM_KILLFOCUS:
            {
                WindowsWindow* data = reinterpret_cast<WindowsWindow*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
                if (data && data->mEventCallback)
                {
                    WindowLostFocusEvent event;
                    data->mEventCallback(event);
                }
                return DefWindowProc(hWnd, msg, wParam, lParam);
            }
            case WM_MOUSEMOVE:
            {
                WindowsWindow* data = reinterpret_cast<WindowsWindow*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
                MouseMovedEvent event((float)GET_X_LPARAM(lParam), (float)GET_Y_LPARAM(lParam), IsMouseMessageFromTouch());
                data->mEventCallback(event);
                break;
            }
            case WM_MOUSEWHEEL:
            {
                WindowsWindow* data = reinterpret_cast<WindowsWindow*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
                MouseScrolledEvent event((float)GET_WHEEL_DELTA_WPARAM(wParam) / (float)WHEEL_DELTA);
                data->mEventCallback(event);
                break;
            }
            case WM_LBUTTONDOWN:
            {
                WindowsWindow* data = reinterpret_cast<WindowsWindow*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
                MouseButtonPressedEvent event((float)GET_X_LPARAM(lParam), (float)GET_Y_LPARAM(lParam), static_cast<MouseCode>(VK_LBUTTON), IsMouseMessageFromTouch());
                data->mEventCallback(event);
                break;
            }
            case WM_LBUTTONUP:
            {
                WindowsWindow* data = reinterpret_cast<WindowsWindow*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
                MouseButtonReleasedEvent event((float)GET_X_LPARAM(lParam), (float)GET_Y_LPARAM(lParam), static_cast<MouseCode>(VK_LBUTTON), IsMouseMessageFromTouch());
                data->mEventCallback(event);
                break;
            }
            case WM_MBUTTONDOWN:
            {
                WindowsWindow* data = reinterpret_cast<WindowsWindow*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
                MouseButtonPressedEvent event((float)GET_X_LPARAM(lParam), (float)GET_Y_LPARAM(lParam), static_cast<MouseCode>(VK_MBUTTON), IsMouseMessageFromTouch());
                data->mEventCallback(event);
                break;
            }
            case WM_MBUTTONUP:
            {
                WindowsWindow* data = reinterpret_cast<WindowsWindow*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
                MouseButtonReleasedEvent event((float)GET_X_LPARAM(lParam), (float)GET_Y_LPARAM(lParam), static_cast<MouseCode>(VK_MBUTTON), IsMouseMessageFromTouch());
                data->mEventCallback(event);
                break;
            }
            case WM_RBUTTONDOWN:
            {
                WindowsWindow* data = reinterpret_cast<WindowsWindow*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
                MouseButtonPressedEvent event((float)GET_X_LPARAM(lParam), (float)GET_Y_LPARAM(lParam), static_cast<MouseCode>(VK_RBUTTON), IsMouseMessageFromTouch());
                data->mEventCallback(event);
                break;
            }
            case WM_RBUTTONUP:
            {
                WindowsWindow* data = reinterpret_cast<WindowsWindow*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
                MouseButtonReleasedEvent event((float)GET_X_LPARAM(lParam), (float)GET_Y_LPARAM(lParam), static_cast<MouseCode>(VK_RBUTTON), IsMouseMessageFromTouch());
                data->mEventCallback(event);
                break;
            }
            case WM_SYSCOMMAND:
            {
                switch (wParam)
                {
                    case SC_MINIMIZE:
                    {
                        WindowsWindow* data = reinterpret_cast<WindowsWindow*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
                        data->mWindowState = WindowState::MINIMIZED;
                        break;
                    }
                    case SC_RESTORE:
                    {
                        WindowsWindow* data = reinterpret_cast<WindowsWindow*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
                        data->mWindowState = WindowState::NORMAL;
                        break;
                    }
                }
                return DefWindowProc(hWnd, msg, wParam, lParam);
                break;
            }
            case WM_QUIT:
            {
                WindowsWindow* data = reinterpret_cast<WindowsWindow*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
                WindowClosedEvent event;
                data->mEventCallback(event);
                break;
            }
            case WM_SETCURSOR:
            {
                if(LOWORD(lParam) == HTCLIENT)
                    break;
                return DefWindowProc(hWnd, msg, wParam, lParam);
            }
            case WM_PAINT:
            {
                WindowsWindow* data = reinterpret_cast<WindowsWindow*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
                if(data && data->mIsWindowResizing)
                {
                    PAINTSTRUCT ps;
                    HDC hdc = BeginPaint(hWnd, &ps);

                    RECT clientRect;
                    GetClientRect(hWnd, &clientRect);
                    int winWidth = clientRect.right - clientRect.left;
                    int winHeight = clientRect.bottom - clientRect.top;

                    HBRUSH brush = CreateSolidBrush(RGB(10, 10, 10));
                    FillRect(hdc, &clientRect, brush);
                    DeleteObject(brush);

                    if(data->mSplashBitmap)
                    {
                        HDC hMemDC = CreateCompatibleDC(hdc);
                        HGDIOBJ hOldObj = SelectObject(hMemDC, data->mSplashBitmap);

                        BITMAP bmp;
                        GetObject(data->mSplashBitmap, sizeof(BITMAP), &bmp);

                        int x = (winWidth - bmp.bmWidth) / 2;
                        int y = (winHeight - bmp.bmHeight) / 2;

                        BitBlt(hdc, x, y, bmp.bmWidth, bmp.bmHeight, hMemDC, 0, 0, SRCCOPY);

                        SelectObject(hMemDC, hOldObj);
                        DeleteDC(hMemDC);
                    }

                    EndPaint(hWnd, &ps);
                    return 0;
                }
                return DefWindowProc(hWnd, msg, wParam, lParam);
            }
            default:
                return DefWindowProc(hWnd, msg, wParam, lParam);
        }

        return 0;
    }

    LRESULT WindowsWindow::WindowProcBorderless(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
    {
        switch (msg)
        {
            case WM_SETCURSOR:
            {
                if(LOWORD(lParam) == HTCLIENT)
                    break;

                return DefWindowProc(hWnd, msg, wParam, lParam);
            }
            case WM_NCHITTEST: // Handle WM_NCHITTEST manually, this signals the default resize
            {
                POINT mousePos;
                RECT windowRect;

                GetCursorPos(&mousePos);
                GetWindowRect(hWnd, &windowRect);

                if(PtInRect(&windowRect, mousePos))
                {
                    bool imGuiEnabled = Surge::Core::GetClient()->GetClientOptions().EnableImGui;

                    const int borderX = GetSystemMetrics(SM_CXFRAME) + GetSystemMetrics(SM_CXPADDEDBORDER);
                    const int borderY = GetSystemMetrics(SM_CYFRAME) + GetSystemMetrics(SM_CXPADDEDBORDER);

                    if(mousePos.y < (windowRect.top + borderY))
                    {
                        if(mousePos.x < (windowRect.left + borderX))
                        {
                            if(imGuiEnabled) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNWSE);
                            return HTTOPLEFT;
                        }
                        else if(mousePos.x >= (windowRect.right - borderX))
                        {
                            if(imGuiEnabled) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNESW);
                            return HTTOPRIGHT;
                        }
                        else
                        {
                            if(imGuiEnabled) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
                            return HTTOP;
                        }
                    }
                    else if(mousePos.y >= (windowRect.bottom - borderY))
                    {
                        if(mousePos.x < (windowRect.left + borderX))
                        {
                            if(imGuiEnabled) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNESW);
                            return HTBOTTOMLEFT;
                        }
                        else if(mousePos.x >= (windowRect.right - borderX))
                        {
                            if(imGuiEnabled) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNWSE);
                            return HTBOTTOMRIGHT;
                        }
                        else
                        {
                            if(imGuiEnabled) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
                            return HTBOTTOM;
                        }
                    }
                    else if(mousePos.x < (windowRect.left + borderX))
                    {
                        if(imGuiEnabled) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
                        return HTLEFT;
                    }
                    else if(mousePos.x >= (windowRect.right - borderX))
                    {
                        if(imGuiEnabled) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
                        return HTRIGHT;
                    }
                    else
                    {
                        // Drag the menu bar to move the window
                        // Only check ImGui hover states if ImGui is actually enabled! An open popup keeps the clicks: a click outside closes it
                        bool isHoveringImGui = imGuiEnabled ? (ImGui::IsAnyItemHovered() || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) : false;

                        // Measured from the client areas top: a maximized windows rect overhangs the monitor
                        const WindowsWindow* window = reinterpret_cast<WindowsWindow*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
                        const float captionHeight = window ? window->mCaptionHeight : 0.0f;
                        POINT clientTop = { 0, 0 };
                        ClientToScreen(hWnd, &clientTop);
                        if(!isHoveringImGui && (mousePos.y < (clientTop.y + static_cast<LONG>(captionHeight))))
                            return HTCAPTION;
                    }
                    break;
                }
            }
            case WM_NCCALCSIZE:
            {
                // (Rid) When handeling custom titlebars(by handeling WM_NCCALCSIZE) the client area overflows beyond the monitor size when maximized(Fuckass Win32).
                // This Preserve the old client area when maximized and align it with the upper-left corner of the new client area
                if(wParam == TRUE && IsZoomed(hWnd)) // IsZoomed means IsMaximized (Fuckass Win32(2))
                {
                    NCCALCSIZE_PARAMS* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam);
                    const int frameX = GetSystemMetrics(SM_CXFRAME) + GetSystemMetrics(SM_CXPADDEDBORDER);
                    const int frameY = GetSystemMetrics(SM_CYFRAME) + GetSystemMetrics(SM_CXPADDEDBORDER);

                    //(Rid) Insets all four edges of the proposed client rectangle by the border thickness,
                    // pulling the edges back inside the monitor's visible workspace (preventing the overflow)
                    params->rgrc[0].left += frameX;
                    params->rgrc[0].top += frameY;
                    params->rgrc[0].right -= frameX;
                    params->rgrc[0].bottom -= frameY;
                }
                return 0;
                break;
            }
        }
        return WindowProcWithoutImGui(hWnd, msg, wParam, lParam);
    }

} // namespace Surge
