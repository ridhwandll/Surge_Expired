// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Surge/Graphics/RHI/Vulkan/VulkanImGui.hpp"
#include "Surge/Graphics/RHI/Vulkan/VulkanRHI.hpp"
#include "Surge/Graphics/RHI/Vulkan/VulkanDebugger.hpp"
#include "Surge/Core/Profiler.hpp"

#include <ImGuizmo.h>

#if defined(SURGE_PLATFORM_ANDROID)
#include "Surge/Platform/Android/AndroidApp.hpp"
#include <Backends/imgui_impl_android.h>
#include <game-activity/native_app_glue/android_native_app_glue.h>
#include <android/asset_manager.h>
#elif defined(SURGE_PLATFORM_WINDOWS)
#include "Surge/Platform/Windows/WindowsMessages.hpp"
#include <Backends/imgui_impl_win32.h>
#include <windowsx.h>
#endif

#include <Backends/imgui_impl_vulkan.h>

namespace Surge
{
#ifdef SURGE_PLATFORM_ANDROID
    ImFont* LoadImGuiFont(const char* filename, int fontSize)
    {
        AAssetManager* assetManager = Android::GAndroidApp->activity->assetManager;
        AAsset* asset = AAssetManager_open(assetManager, filename, AASSET_MODE_BUFFER);
        if (asset)
        {
            off_t size = AAsset_getLength(asset);
            void* data = malloc(size);
            AAsset_read(asset, data, size);
            AAsset_close(asset);

            auto& io = ImGui::GetIO();
            ImFont* font = io.Fonts->AddFontFromMemoryTTF(data, (int)size, fontSize);
            SG_ASSERT(font, "Font file not found!");
            return font;
        }
        return nullptr;
    }
#endif

#ifdef SURGE_PLATFORM_WINDOWS
    namespace
    {
        constexpr const wchar_t* IMGUI_PROC_PROPERTY = L"SurgeImGuiWindowProc";
        HWND sSurgeWindow = nullptr;
        void (*sImGuiCreateWindow)(ImGuiViewport*) = nullptr;

        void ForwardToSurgeWindow(UINT msg, WPARAM wParam, LPARAM lParam)
        {
            ForwardedInput input;
            input.Message = msg;
            input.WParam = wParam;
            input.LParam = lParam;
            SendMessageW(sSurgeWindow, SURGE_WM_FORWARDED_INPUT, 0, reinterpret_cast<LPARAM>(&input));
        }

        // Floating viewport windows: ImGui's own window procedure handles them, then the input goes to the Surge window for the engine
        // (the Scene view camera, the Game view's UI, F5 & co in a floating window)
        LRESULT CALLBACK ViewportWindowProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
        {
            const WNDPROC imguiProc = reinterpret_cast<WNDPROC>(GetPropW(hWnd, IMGUI_PROC_PROPERTY));
            if(msg == WM_SYSCHAR && wParam != VK_SPACE)
                return 0; // Alt+letter shortcuts (Script Editor) would look for a menu mnemonic and ding, like in the Surge window
            if(msg == WM_NCDESTROY)
                RemovePropW(hWnd, IMGUI_PROC_PROPERTY);

            const LRESULT result = imguiProc ? CallWindowProcW(imguiProc, hWnd, msg, wParam, lParam) : DefWindowProcW(hWnd, msg, wParam, lParam);
            switch(msg)
            {
                case WM_MOUSEMOVE:
                case WM_LBUTTONDOWN:
                case WM_LBUTTONUP:
                case WM_MBUTTONDOWN:
                case WM_MBUTTONUP:
                case WM_RBUTTONDOWN:
                case WM_RBUTTONUP:
                {
                    // This window's client space -> the Surge window's
                    POINT point = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
                    ClientToScreen(hWnd, &point);
                    ScreenToClient(sSurgeWindow, &point);
                    ForwardToSurgeWindow(msg, wParam, MAKELPARAM(static_cast<WORD>(static_cast<SHORT>(point.x)), static_cast<WORD>(static_cast<SHORT>(point.y))));
                    break;
                }
                case WM_MOUSEWHEEL:
                case WM_KEYDOWN:
                case WM_KEYUP:
                case WM_SYSKEYDOWN:
                case WM_CHAR:
                    ForwardToSurgeWindow(msg, wParam, lParam);
                    break;
                default:
                    break;
            }
            return result;
        }
    } // namespace
#endif

    [[maybe_unused]] static void ImGuiCheckVkResult([[maybe_unused]] VkResult err)
    {
#ifdef SURGE_DEBUG
        VK_CALL(err);
#endif
    }

    void VulkanImGuiContext::Init(const VulkanRHI& rhi)
    {
        const Uint& swapchainImageCount = rhi.GetSwapchain().GetImageCount();
        VkRenderPass swapchainRenderPass = rhi.GetRenderPass();
        VkInstance instance = rhi.GetInstance();
        VkDevice device = rhi.GetDevice();
        VkPhysicalDevice gpu = rhi.GetGPU();

        void* window = rhi.GetNativeWindowHandle();

        SG_ASSERT(!mInitialized, "ImGuiLayer::Init called twice");
        SG_ASSERT(swapchainRenderPass != VK_NULL_HANDLE, "ImGuiLayer: swapchainRenderPass is null, must be created before ImGui init");

        VkDescriptorPoolSize poolSizes[] = {
         {VK_DESCRIPTOR_TYPE_SAMPLER, 100},
         {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 100},
         {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 100},
         {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 100},
         {VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, 100},
         {VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, 100},
         {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 100},
         {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 100},
         {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 100},
         {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, 100},
         {VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 100} };

        VkDescriptorPoolCreateInfo poolInfo = {};
        poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        poolInfo.pNext = nullptr;
        poolInfo.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
        poolInfo.maxSets = 100 * IM_ARRAYSIZE(poolSizes);
        poolInfo.poolSizeCount = (Uint)IM_ARRAYSIZE(poolSizes);
        poolInfo.pPoolSizes = poolSizes;
        VK_CALL(vkCreateDescriptorPool(device, &poolInfo, nullptr, &mDescriptorPool));

        //rhi.WaitIdle();

        // ImGui context
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();

        ImGuiIO& io = ImGui::GetIO();
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        auto& style = ImGui::GetStyle(); //Do not remove

        // Style
        ImGui::StyleColorsDark();

        // Platform backend
#if defined(SURGE_PLATFORM_ANDROID)
        SG_ASSERT(window, "ImGuiLayer: ANativeWindow* is null");
        io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen);
        io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
        io.ConfigFlags |= ImGuiConfigFlags_IsTouchScreen;
        ImGui_ImplAndroid_Init(static_cast<ANativeWindow*>(window));

        // Mobile larger touch targets
        io.FontGlobalScale = 2.0f;
        ImGui::GetStyle().ScaleAllSizes(2.0f);
        style.TouchExtraPadding = ImVec2(4.0f, 4.0f);

#elif defined(SURGE_PLATFORM_WINDOWS)
        SG_ASSERT(window, "ImGuiLayer: HWND is null");
        io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
        io.ConfigFlags |= ImGuiConfigFlags_ViewportsEnable; // Windows dragged out of the Surge window become OS windows (other monitors)
        io.ConfigViewportsNoTaskBarIcon = true;             // Tool windows, like Unity's floating panels

        ImGui::GetPlatformIO().Platform_CreateVkSurface = // Stolen from ImGui Vulkan example's main.cpp(we respect their naming convention):
            [](ImGuiViewport* viewport, ImU64 vk_instance, const void* vk_allocator, ImU64* out_vk_surface) {
            PFN_vkCreateWin32SurfaceKHR vkCreateWin32SurfaceKHR;
            // Getting the vkCreateWin32SurfaceKHR function pointer and assert if it doesnt exist
            vkCreateWin32SurfaceKHR = (PFN_vkCreateWin32SurfaceKHR)vkGetInstanceProcAddr((VkInstance)vk_instance, "vkCreateWin32SurfaceKHR");
            SG_ASSERT(vkCreateWin32SurfaceKHR, "[Win32] Vulkan instance missing VK_KHR_win32_surface extension");

            VkWin32SurfaceCreateInfoKHR createInfo = {};
            createInfo.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
            createInfo.hwnd = (HWND)viewport->PlatformHandleRaw;
            createInfo.hinstance = ::GetModuleHandle(nullptr);
            return (int)vkCreateWin32SurfaceKHR((VkInstance)vk_instance, &createInfo, (VkAllocationCallbacks*)vk_allocator, (VkSurfaceKHR*)out_vk_surface);
            };

        ImGui_ImplWin32_Init(static_cast<HWND>(window));

        // Every floating viewport window gets ViewportWindowProc in front of ImGui's own
        sSurgeWindow = static_cast<HWND>(window);
        ImGuiPlatformIO& platformIO = ImGui::GetPlatformIO();
        sImGuiCreateWindow = platformIO.Platform_CreateWindow;
        if(sImGuiCreateWindow)
        {
            platformIO.Platform_CreateWindow = [](ImGuiViewport* viewport) {
                sImGuiCreateWindow(viewport);
                HWND hwnd = static_cast<HWND>(viewport->PlatformHandleRaw);
                if(!hwnd)
                    return;
                SetPropW(hwnd, IMGUI_PROC_PROPERTY, reinterpret_cast<HANDLE>(GetWindowLongPtrW(hwnd, GWLP_WNDPROC)));
                SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&ViewportWindowProc));
            };
        }
#endif

        // Vulkan backend
        ImGui_ImplVulkan_InitInfo vkInfo = {};
        vkInfo.ApiVersion = VK_API_VERSION_1_1;
        vkInfo.Instance = instance;
        vkInfo.PhysicalDevice = gpu;
        vkInfo.Device = device;
        vkInfo.QueueFamily = rhi.GetQueueIndex();
        vkInfo.Queue = rhi.GetQueue();
        vkInfo.DescriptorPool = mDescriptorPool;
        vkInfo.MinImageCount = 2;
        vkInfo.ImageCount = swapchainImageCount;
        vkInfo.UseDynamicRendering = false;
        vkInfo.PipelineInfoMain = {};
        vkInfo.PipelineInfoMain.RenderPass = swapchainRenderPass;
        vkInfo.PipelineInfoMain.Subpass = 0;
        vkInfo.PipelineInfoMain.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
#ifdef SURGE_DEBUG
        vkInfo.CheckVkResultFn = ImGuiCheckVkResult;
#endif
        ImGui_ImplVulkan_Init(&vkInfo);

        // Load Fonts
        style.FontSizeBase = 16.0f;
        
        // ----------------------- ImGui Font Management ----------------------- 
        // Normal font -> index = 0
        // Bold font   -> index = 1
        // Italic font -> index = 2
        // Use ImGui::PushFont(ImGui::GetIO().Fonts->Fonts[index]) to use!
        // ----------------------- ImGui Font Management ----------------------- 

        constexpr const char* regularfontPath = "Engine/Assets/Fonts/Roboto_SemiCondensed-Regular.ttf";
        constexpr const char* boldfontPath    = "Engine/Assets/Fonts/Roboto_SemiCondensed-Bold.ttf";
        constexpr const char* italicfontPath  = "Engine/Assets/Fonts/Roboto_SemiCondensed-Italic.ttf";

        // (Rid) Copied from gemini - not checked
        static const ImWchar mathRanges[] = {
            0x0020, 0x00FF, // Basic Latin + Latin Supplement (° ± × ÷)
            0x0370, 0x03FF, // Greek and Coptic (α β γ π Δ Σ Ω)
            0x2030, 0x207F, // Primes & Superscripts (′ ″ ⁿ)
            0x2190, 0x21FF, // Arrows (← → ⇒ ⇔)
            0x2200, 0x22FF, // Mathematical Operators (∀ ∂ ∃ ∅ ∆ ∇ ∈ ∑ √ ∞ ∫ ≈ ≠ ≤ ≥ ⊂ ⊕ ⊥)
            0,              // Null terminator required by ImGui
        };

#ifdef SURGE_PLATFORM_WINDOWS
        io.Fonts->AddFontFromFileTTF(regularfontPath, style.FontSizeBase, nullptr, mathRanges);
        io.Fonts->AddFontFromFileTTF(boldfontPath, style.FontSizeBase, nullptr, mathRanges);
        io.Fonts->AddFontFromFileTTF(italicfontPath, style.FontSizeBase, nullptr, mathRanges);
#elif defined(SURGE_PLATFORM_ANDROID)
        LoadImGuiFont(regularfontPath, style.FontSizeBase);
        LoadImGuiFont(boldfontPath, style.FontSizeBase);
        LoadImGuiFont(italicfontPath, style.FontSizeBase);
#else
        io.Fonts->AddFontDefault();
#endif

        SetDarkThemeColors();
        mInitialized = true;
        Log<Severity::Debug>("[VulkanImGui] Initialized ({} swapchain images)", swapchainImageCount);
    }

    void VulkanImGuiContext::Shutdown(const VulkanRHI& rhi)
    {
        if (!mInitialized)
            return;

        VkDevice device = rhi.GetDevice();

        rhi.WaitIdle();

        ImGui_ImplVulkan_Shutdown();

#if defined(SURGE_PLATFORM_ANDROID)
        ImGui_ImplAndroid_Shutdown();
#elif defined(SURGE_PLATFORM_WINDOWS)
        ImGui_ImplWin32_Shutdown();
#endif

        ImGui::DestroyContext();

        if (mDescriptorPool != VK_NULL_HANDLE)
        {
            vkDestroyDescriptorPool(device, mDescriptorPool, nullptr);
            mDescriptorPool = VK_NULL_HANDLE;
        }

        mInitialized = false;
        Log<Severity::Debug>("[VulkanImGui] Shut down");
    }

    void VulkanImGuiContext::BeginFrame()
    {
        SURGE_PROFILE_FUNC("VulkanImGuiContext::BeginFrame()");
        SG_ASSERT(mInitialized, "ImGuiLayer: BeginFrame called before Init");
        ImGui_ImplVulkan_NewFrame();

#if defined(SURGE_PLATFORM_ANDROID)
        ImGui_ImplAndroid_NewFrame();
#elif defined(SURGE_PLATFORM_WINDOWS)
        ImGui_ImplWin32_NewFrame();
#endif
        ImGui::NewFrame();
        ImGuizmo::BeginFrame();
    }

    ImTextureID VulkanImGuiContext::AddImage(VkImageView view)
    {
        VkDescriptorSet id = ImGui_ImplVulkan_AddTexture(view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        return (ImTextureID)id;
    }

    void VulkanImGuiContext::DestroyImage(ImTextureID id)
    {
        ImGui_ImplVulkan_RemoveTexture((VkDescriptorSet)id);
    }

    void VulkanImGuiContext::EndFrame(VkCommandBuffer cmd)
    {
        SG_ASSERT(mInitialized, "ImGuiLayer: EndFrame called before Init");
        SG_ASSERT(cmd != VK_NULL_HANDLE, "ImGuiLayer: EndFrame requires an active VkCommandBuffer must be called inside an active render pass");

        ImGui::Render();

        ImDrawData* drawData = ImGui::GetDrawData();
        ImGui_ImplVulkan_RenderDrawData(drawData, cmd);
        mRendered = true;
    }

    void VulkanImGuiContext::RenderPlatformWindows()
    {
        // Each floating window submits and presents its own swapchain (MAILBOX/IMMEDIATE: no extra vsync wait). After the main submission
        // in queue order: the render views they show are already rendered and back in SHADER_READ_ONLY
        if(!mRendered)
            return;
        mRendered = false;
        if(ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable)
        {
            SURGE_PROFILE_FUNC("VulkanImGuiContext::RenderPlatformWindows()");
            ImGui::UpdatePlatformWindows();
            ImGui::RenderPlatformWindowsDefault();
        }
    }

    void VulkanImGuiContext::SetDarkThemeColors()
    {
        auto colorFromBytes = [](const uint8_t r, const uint8_t g, const uint8_t b) { return ImVec4(static_cast<float>(r) / 255.0f, static_cast<float>(g) / 255.0f, static_cast<float>(b) / 255.0f, 1.0f); };
        auto colorFromBytesS = [&colorFromBytes](const uint8_t s) { return colorFromBytes(s, s, s); };
        ImVec4 themeColor = colorFromBytesS(25);

        auto& style = ImGui::GetStyle();

        ImVec4* colors = style.Colors;

        style.TabRounding = 1.5f;
        style.FrameRounding = 2.0f;
        //style.FrameBorderSize = 1.0f;
        style.PopupRounding = 3.5f;
        style.ScrollbarSize = 10.0f;
        style.ScrollbarPadding = 0.0f;
        style.ScrollbarRounding = 3.5f;
        style.GrabRounding = 3.5f;
        style.WindowTitleAlign = ImVec2(0.5f, 0.5f);
        style.DisplaySafeAreaPadding = ImVec2(0, 0);
        style.ColorButtonPosition = ImGuiDir_Left;
        style.ColorMarkerSize = 2.0f;

        // Headers
        colors[ImGuiCol_Header] = colorFromBytesS(51);
        colors[ImGuiCol_HeaderHovered] = { 0.3f, 0.3f, 0.3f, 0.3f };
        colors[ImGuiCol_HeaderActive] = colorFromBytesS(22);
        colors[ImGuiCol_CheckMark] = colorFromBytes(190, 190, 190);

        // Buttons
        colors[ImGuiCol_Button] = colorFromBytesS(40);
        colors[ImGuiCol_ButtonHovered] = colorFromBytesS(120);
        colors[ImGuiCol_ButtonActive] = colorFromBytesS(10);
        colors[ImGuiCol_SeparatorHovered] = { 0.8f, 0.4f, 0.1f, 1.0f };
        colors[ImGuiCol_SeparatorActive] = { 1.0f, 0.5f, 0.1f, 1.0f };

        // Frame
        colors[ImGuiCol_FrameBg] = colorFromBytesS(10);
        colors[ImGuiCol_FrameBgHovered] = colorFromBytesS(35);
        colors[ImGuiCol_FrameBgActive] = colorFromBytesS(80);

        // Tabs
        colors[ImGuiCol_Tab] = colorFromBytesS(56);
        colors[ImGuiCol_TabHovered] = colorFromBytesS(70);
        colors[ImGuiCol_TabActive] = colorFromBytesS(90);
        colors[ImGuiCol_TabUnfocused] = colorFromBytesS(40);
        colors[ImGuiCol_TabDimmedSelected] = colorFromBytesS(88);

        // Others
        colors[ImGuiCol_WindowBg] = themeColor;
        colors[ImGuiCol_PopupBg] = colorFromBytesS(45);
        colors[ImGuiCol_DockingPreview] = colorFromBytesS(10);
        colors[ImGuiCol_TitleBg] = { 0.12, 0.12, 0.12, 1.0 };
        colors[ImGuiCol_TitleBgActive] = { 0.14, 0.14, 0.14, 1.0 };

        colors[ImGuiCol_ScrollbarBg] = colorFromBytesS(10);
        colors[ImGuiCol_ScrollbarGrabActive] = colorFromBytes(220, 220, 220);
        colors[ImGuiCol_SliderGrab] = colorFromBytes(190, 190, 190);
        colors[ImGuiCol_SliderGrabActive] = colorFromBytes(220, 220, 220);

        //colors[ImGuiCol_Border] = colorFromBytes(255 - 120, 191 - 120, 0);
    }
}
