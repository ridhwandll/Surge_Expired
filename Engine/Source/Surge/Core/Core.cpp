// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Surge/Core/Core.hpp"
#include "Surge/Core/Time/Clock.hpp"
#include "Surge/Core/Window/Window.hpp"
#include "Surge/Utility/Filesystem.hpp"
#include "Surge/Utility/Platform.hpp"
#include "Surge/Core/Profiler.hpp"
#include "Surge/Core/FrameCapper.hpp"
#include "Surge/Core/Diagnostics/Diagnostics.hpp"
#include "Surge/Core/Input/InputState.hpp"
#include "Surge/Core/SceneManager.hpp"

#include "Surge/Graphics/Renderer/Renderer.hpp"
#include "Surge/Asset/AssetManager.hpp"
#include "Surge/Physics/Physics.hpp"
#include "Surge/ScriptEngine/ScriptEngine.hpp"
#include "Surge/ScriptEngine/Builtin/PerformanceOverlay.hpp"
#include "Surge/Audio/AudioEngine.hpp"
#include "Surge/Network/Network.hpp"
#include "Surge/ECS/SceneContext.hpp"
#include "SurgeReflect/SurgeReflectRegistry.hpp"
#include <chrono>
#include <concepts>

#ifdef SURGE_PLATFORM_WINDOWS
#include "Surge/Platform/Windows/WindowsWindow.hpp"
#elif defined(SURGE_PLATFORM_ANDROID)
#include "Surge/Platform/Android/AndroidWindow.hpp"
#endif

#define ENV_VAR_KEY "SURGE_DIR"

namespace Surge::Core
{
    // Holds one subsystem: Shutdown() (when it has one) runs right before the delete. The pointer stays readable through both, what the subsystem frees while
    // shutting down can still reach it (assets released by the AssetManager use their AssetManager).
    // Every subsystem's lifecycle is logged here, the same two lines for all of them (a subsystem logs no lines of its own for it):
    //   [Name] Initialized in X ms (GetInitSummary(), when the subsystem has one)
    //   [Name] Shut down in X ms
    template <typename T>
    class Subsystem
    {
        using SteadyClock = std::chrono::steady_clock;
        static constexpr bool HAS_INITIALIZE = requires { &T::Initialize; };
        static constexpr bool HAS_SHUTDOWN = requires(T& subsystem) { subsystem.Shutdown(); };
        static constexpr bool HAS_SUMMARY = requires(const T& subsystem) { { subsystem.GetInitSummary() } -> std::convertible_to<String>; };

    public:
        explicit Subsystem(const char* name)
            : mName(name) {}

        ~Subsystem() { Destroy(); }

        SURGE_DISABLE_COPY_AND_MOVE(Subsystem);

        // A subsystem without an Initialize() (the Window) is ready once constructed: its line is logged here
        template <typename U = T, typename... Args>
        T* Create(Args&&... args)
        {
            SG_ASSERT(!mInstance, "Subsystem created twice!");
            const SteadyClock::time_point start = SteadyClock::now();
            mInstance = new U(std::forward<Args>(args)...);
            mCreateMilliseconds = MillisecondsSince(start);
            if constexpr (!HAS_INITIALIZE)
                LogInitialized(mCreateMilliseconds);
            return mInstance;
        }

        template <typename... Args>
        void Initialize(Args&&... args)
        {
            SG_ASSERT(mInstance, "Subsystem initialized before it was created!");
            const SteadyClock::time_point start = SteadyClock::now();
            mInstance->Initialize(std::forward<Args>(args)...);
            LogInitialized(mCreateMilliseconds + MillisecondsSince(start));
        }

        // Ahead of the delete when the order needs it (the SceneManager goes before the client), otherwise from the destructor. Once
        void Shutdown() requires HAS_SHUTDOWN
        {
            if (!mInstance || mShutDown)
                return;

            const SteadyClock::time_point start = SteadyClock::now();
            mInstance->Shutdown();
            mShutDown = true;
            Log<Severity::Info>("[{}] Shut down in {:.1f} ms", mName, MillisecondsSince(start));
        }

        T* Get() const { return mInstance; }
        T* operator->() const { return mInstance; }

    private:
        void Destroy()
        {
            if (!mInstance)
                return;

            if constexpr (HAS_SHUTDOWN)
            {
                Shutdown();
                delete mInstance;
            }
            else
            {
                // Its destructor is its shutdown (the Window)
                const SteadyClock::time_point start = SteadyClock::now();
                delete mInstance;
                Log<Severity::Info>("[{}] Shut down in {:.1f} ms", mName, MillisecondsSince(start));
            }
            mInstance = nullptr;
        }

        void LogInitialized(float milliseconds) const
        {
            String summary;
            if constexpr (HAS_SUMMARY)
                summary = mInstance->GetInitSummary();

            if (summary.empty())
                Log<Severity::Info>("[{}] Initialized in {:.1f} ms", mName, milliseconds);
            else
                Log<Severity::Info>("[{}] Initialized in {:.1f} ms ({})", mName, milliseconds, summary);
        }

        static float MillisecondsSince(SteadyClock::time_point start)
        {
            return std::chrono::duration<float, std::milli>(SteadyClock::now() - start).count();
        }

    private:
        const char* mName;
        T* mInstance = nullptr;
        float mCreateMilliseconds = 0.0f;
        bool mShutDown = false;
    };

    // Owns every engine subsystem. The members are declared in dependency order: Initialize() creates them top to bottom,
    // the destructor shuts them down and deletes them bottom to top, so the order lives in this declaration and nowhere else
    class Engine
    {
    public:
        Engine(Client* client) : mClient(client) {}
        ~Engine();
        SURGE_DISABLE_COPY_AND_MOVE(Engine);

        void Initialize();

        Client* GetClient() const { return mClient; }
        Window* GetWindow() const { return mWindow.Get(); }
        Renderer* GetRenderer() const { return mRenderer.Get(); }
        Physics* GetPhysics() const { return mPhysics.Get(); }
        AudioEngine* GetAudioEngine() const { return mAudioEngine.Get(); }
        Network* GetNetwork() const { return mNetwork.Get(); }
        Diagnostics* GetDiagnostics() const { return mDiagnostics.Get(); }
        ScriptEngine* GetScriptEngine() const { return mScriptEngine.Get(); }
        AssetManager* GetAssetManager() const { return mAssetManager.Get(); }
        SceneManager* GetSceneManager() const { return mSceneManager.Get(); }
        const SceneContext& GetSceneContext() const { return mSceneContext; }

    private:
        Client* mClient; // Provided by the user, shut down and deleted before every subsystem

        Subsystem<Window> mWindow{ "Window" };
        Subsystem<Renderer> mRenderer{ "Renderer" };
        Subsystem<Physics> mPhysics{ "Physics" };
        Subsystem<AudioEngine> mAudioEngine{ "AudioEngine" };
        Subsystem<Network> mNetwork{ "Network" };                // The Lua bindings install its event handler and hold HTTP callbacks: ScriptEngine goes first
        Subsystem<Diagnostics> mDiagnostics{ "Diagnostics" };    // Reads the RHI
        Subsystem<ScriptEngine> mScriptEngine{ "ScriptEngine" }; // Closes the Lua state: everything holding Lua references must be gone by then
        Subsystem<AssetManager> mAssetManager{ "AssetManager" }; // The scenes and scripts it frees hold Lua references and GPU resources
        Subsystem<SceneManager> mSceneManager{ "SceneManager" }; // Shut down first (Core does it even before the client): its scenes hold assets, Lua references, bodies and sounds

        SceneContext mSceneContext; // Pointers into the subsystems above, handed to every Scene
    };

    struct CoreData
    {
        Engine* SurgeEngine = nullptr; // Raw on purpose: stays readable while the engine is deleted (a unique_ptr is null by then)

        Clock SurgeClock;
#ifdef SURGE_PLATFORM_ANDROID
        float FrameCap = 60.0f; // Mobile default: 60 fps, paced by the RHI (Swappy) when available
#else
        float FrameCap = 144.0f; // 0.0f = uncapped
#endif
        FrameCapper SurgeFrameCapper;
        bool FramePacing = true;
        bool Running = false;
        bool Suspended = false;
        Vector<std::function<void()>> FrameEndCallbacks;
    };
    static CoreData sCoreData;

    void OnEvent(Event& e)
    {
        InputState::OnEvent(e); // (Rid) Order matters here, input state first, so the client/UI already see this event reflected in Input::
        PerformanceOverlay::OnEvent(e); // Ctrl+F3, before the client so every app gets it

        Engine& engine = *sCoreData.SurgeEngine;
        engine.GetClient()->OnEvent(e);
        engine.GetRenderer()->OnEvent(e);

        EventDispatcher dispatcher(e);
        dispatcher.Dispatch<Surge::WindowSurfaceDestroyedEvent>([&engine](Surge::WindowSurfaceDestroyedEvent&) { engine.GetRenderer()->OnSurfaceDestroyed(); });
        dispatcher.Dispatch<Surge::WindowSurfaceCreatedEvent>([&engine](Surge::WindowSurfaceCreatedEvent&) { engine.GetRenderer()->OnSurfaceCreated(engine.GetWindow()); });
        dispatcher.Dispatch<Surge::WindowClosedEvent>([](Surge::WindowClosedEvent& closeEvent) {
            if (!closeEvent.Handled) // The client may keep the app open (the Editor asks to save first)
                sCoreData.Running = false;
        });
        dispatcher.Dispatch<Surge::WindowResizeEvent>([&engine](Surge::WindowResizeEvent& e) { engine.GetRenderer()->OnWindowResize(e.GetWidth(), e.GetHeight()); });
    }

    void Engine::Initialize()
    {
        const ClientOptions& clientOptions = mClient->GetClientOptions();

#ifdef SURGE_PLATFORM_ANDROID
        mWindow.Create<AndroidWindow>(clientOptions.WindowDescription);
#else
        mWindow.Create<WindowsWindow>(clientOptions.WindowDescription);
#endif
        mWindow->RegisterEventCallback(OnEvent);

        mRenderer.Create();
        mRenderer.Initialize(mWindow.Get(), clientOptions);
        SetFrameCap(sCoreData.FrameCap);

        mPhysics.Create();
        mPhysics.Initialize();

        mAudioEngine.Create();
        mAudioEngine.Initialize();

        mNetwork.Create();
        mNetwork.Initialize();

        mDiagnostics.Create();
        mDiagnostics.Initialize();

        mScriptEngine.Create();
        mScriptEngine.Initialize();

        mAssetManager.Create();
        mSceneContext = { .Window_ = mWindow.Get(), .Clock_ = &sCoreData.SurgeClock, .Renderer_ = mRenderer.Get(), .Physics_ = mPhysics.Get(),
                          .AudioEngine_ = mAudioEngine.Get(), .ScriptEngine_ = mScriptEngine.Get(), .AssetManager_ = mAssetManager.Get() };
        mAssetManager.Initialize("Engine/Assets", AssetContext{ .AssetManager_ = mAssetManager.Get(), .Renderer_ = mRenderer.Get(), .Scenes = mSceneContext });

        mSceneManager.Create();
        mSceneManager.Initialize(mSceneContext, mNetwork.Get());
    }

    Engine::~Engine()
    {
        // The window outlives the client/renderer and destroying it still sends messages (WM_KILLFOCUS, WM_SIZE...),
        // which would reach Core::OnEvent with the client and renderer already deleted
        mWindow->RegisterEventCallback([](Event&) {});

        // TODO: Remove this
        mRenderer->GetRHI()->WaitIdle();

        // The game session ends while the client still exists: OnDisable/OnDestroy of the running scripts may read it (Storage uses the project's name)
        mSceneManager.Shutdown();

        mClient->OnShutdown();
        delete mClient;
        mClient = nullptr;

        // The subsystems follow, in reverse declaration order
    }

    static float MillisecondsSince(std::chrono::steady_clock::time_point start)
    {
        return std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start).count();
    }

    void Initialize(Client* application)
    {
        SG_ASSERT(application, "Invalid Application!");
        const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();

        sCoreData.SurgeClock.Start();
        Platform::Initialize();

        // Reflection Engine
        SurgeReflect::Registry::Initialize();

        String path = Platform::GetEnvVariable(ENV_VAR_KEY);
        if (!Filesystem::Exists(path))
            Platform::SetEnvVariable(ENV_VAR_KEY, std::filesystem::current_path().string());

        // Assigned before Initialize: a subsystem reaches the ones created before it through Core:: while initializing
        sCoreData.SurgeEngine = new Engine(application);
        sCoreData.SurgeEngine->Initialize();
        Log<Severity::Info>("[Core] Initialized in {:.1f} ms", MillisecondsSince(start)); // The engine, before the client's own OnInitialize

        sCoreData.Running = true;
        application->OnInitialize();
    }

    static void SetSuspended(bool suspended)
    {
        if (sCoreData.Suspended == suspended)
            return;

        sCoreData.Suspended = suspended;
        if (suspended)
        {
            Log<Severity::Info>("[Core] Engine Suspended");
            sCoreData.SurgeEngine->GetAudioEngine()->Suspend();
        }
        else
        {
            Log<Severity::Info>("[Core] Engine Resumed");
            sCoreData.SurgeEngine->GetAudioEngine()->Resume();
            sCoreData.SurgeClock.ResetDelta(); // The pause must not show up as one giant frame in physics/scripts
        }
    }

    void Run()
    {
        FrameCapper& frameCapper = sCoreData.SurgeFrameCapper;
        Engine& engine = *sCoreData.SurgeEngine;
        while (sCoreData.Running)
        {
            SURGE_PROFILE_FRAME("Core::Frame");

            frameCapper.BeginFrame();

            sCoreData.SurgeClock.Update();
            InputState::BeginFrame(sCoreData.SurgeClock.GetSeconds()); // Per frame edges/touch phases, before the window pumps new events
            engine.GetWindow()->Update();

            if (engine.GetWindow()->GetWindowState() == WindowState::MINIMIZED)
            {
                SetSuspended(true);
                continue;
            }
            SetSuspended(false);

            Diagnostics* diagnostics = engine.GetDiagnostics();
            const bool measuring = diagnostics->IsMeasuring();
            const auto timeNetwork = [&](auto&& call) {
                const std::chrono::steady_clock::time_point start = measuring ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point();
                call();
                if(measuring)
                    diagnostics->AddNetworkTime(std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start).count());
            };

            timeNetwork([&]() { engine.GetNetwork()->Poll(); }); // Before physics: OnFixedUpdate/OnUpdate see this frame's messages
            engine.GetPhysics()->Update(sCoreData.SurgeClock.GetSeconds(), sCoreData.SurgeClock.GetTimeScale()); // Real time + scale: the catch-up cap is real time
            engine.GetClient()->OnUpdate();
            engine.GetAudioEngine()->Update(sCoreData.SurgeClock.GetSeconds()); // Real time: fades, ducking, snapshots, voices (after the scene pushed its sources)
            PerformanceOverlay::Update(); // After the frame was rendered: its widget changes show next frame, the GPU numbers are 2 frames old anyway

            if (!sCoreData.FrameEndCallbacks.empty())
            {
                // By index, moved out before the call: a callback may queue another (e.g. Scene.Load from an OnDestroy during a
                // scene switch), which grows the vector; the new one runs in this same pass
                for (size_t i = 0; i < sCoreData.FrameEndCallbacks.size(); i++)
                {
                    std::function<void()> function = std::move(sCoreData.FrameEndCallbacks[i]);
                    function();
                }

                sCoreData.FrameEndCallbacks.clear();
            }
            engine.GetSceneManager()->ApplyPendingChanges(); // Scene.Load, ended and replaced scenes: after the callbacks, nothing updates a scene now

            timeNetwork([&]() { engine.GetNetwork()->Flush(); }); // Every send of the frame (frame-end callbacks included) leaves in one datagram per peer
            diagnostics->EndFrame(frameCapper.GetElapsedMilliseconds()); // The whole frame, before the cap sleeps
            frameCapper.EndFrameAndCap();
        }
    }

    void Shutdown()
    {
        const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();

        delete sCoreData.SurgeEngine; // The client, then every subsystem in reverse dependency order (see Engine)
        sCoreData.SurgeEngine = nullptr;

        SurgeReflect::Registry::Shutdown();

        Platform::Shutdown();
        Log<Severity::Info>("[Core] Shut down in {:.1f} ms", MillisecondsSince(start));
    }

    void AddFrameEndCallback(const std::function<void()>& func)
    {
        sCoreData.FrameEndCallbacks.push_back(func);
    }

    // Null before Initialize and after Shutdown
    Window* GetWindow() { return sCoreData.SurgeEngine ? sCoreData.SurgeEngine->GetWindow() : nullptr; }
    Physics* GetPhysics() { return sCoreData.SurgeEngine ? sCoreData.SurgeEngine->GetPhysics() : nullptr; }
    Renderer* GetRenderer() { return sCoreData.SurgeEngine ? sCoreData.SurgeEngine->GetRenderer() : nullptr; }
    AssetManager* GetAssetManager() { return sCoreData.SurgeEngine ? sCoreData.SurgeEngine->GetAssetManager() : nullptr; }
    SceneManager* GetSceneManager() { return sCoreData.SurgeEngine ? sCoreData.SurgeEngine->GetSceneManager() : nullptr; }
    ScriptEngine* GetScriptEngine() { return sCoreData.SurgeEngine ? sCoreData.SurgeEngine->GetScriptEngine() : nullptr; }
    AudioEngine* GetAudioEngine() { return sCoreData.SurgeEngine ? sCoreData.SurgeEngine->GetAudioEngine() : nullptr; }
    Network* GetNetwork() { return sCoreData.SurgeEngine ? sCoreData.SurgeEngine->GetNetwork() : nullptr; }
    Diagnostics* GetDiagnostics() { return sCoreData.SurgeEngine ? sCoreData.SurgeEngine->GetDiagnostics() : nullptr; }
    Client* GetClient() { return sCoreData.SurgeEngine ? sCoreData.SurgeEngine->GetClient() : nullptr; }
    Clock& GetClock() { return sCoreData.SurgeClock; }

    const SceneContext& GetSceneContext()
    {
        SG_ASSERT(sCoreData.SurgeEngine, "Core::GetSceneContext called before Core::Initialize!");
        return sCoreData.SurgeEngine->GetSceneContext();
    }

    void SetTimeScale(float scale)
    {
        sCoreData.SurgeClock.SetTimeScale(scale);
    }

    float GetTimeScale()
    {
        return sCoreData.SurgeClock.GetTimeScale();
    }

    void SetFrameCap(float fps)
    {
        sCoreData.FrameCap = fps;

        // When the RHI paces presentation itself (Swappy on Android) a CPU sleep on top would only add jitter
        Renderer* renderer = GetRenderer();
        const bool rhiPaces = renderer && renderer->GetRHI()->SetTargetFrameRate(fps);
        sCoreData.SurgeFrameCapper.SetTargetFPS(rhiPaces || !sCoreData.FramePacing ? 0.0f : fps);
    }

    float GetFrameCap()
    {
        return sCoreData.FrameCap;
    }

    void SetFramePacing(bool enabled)
    {
        sCoreData.FramePacing = enabled;
        if (Renderer* renderer = GetRenderer())
            renderer->GetRHI()->SetFramePacingEnabled(enabled);
        SetFrameCap(sCoreData.FrameCap);
    }

    bool IsFramePacingEnabled()
    {
        return sCoreData.FramePacing;
    }

    String GetEngineBuildConfiguration()
    {
#if defined(SURGE_DEBUG)
        return "DEBUG";
#elif defined(SURGE_RELEASE)
        return "RELEASE";
#endif
    }

} // namespace Surge::Core
