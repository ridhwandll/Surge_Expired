// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Surge/Core/SceneManager.hpp"
#include "Surge/Core/Core.hpp"
#include "Surge/Core/Profiler.hpp"
#include "Surge/Core/Time/Clock.hpp"
#include "Surge/ECS/Scene.hpp"
#include "Surge/Asset/AssetManager.hpp"
#include "Surge/Asset/Format/CookedFile.hpp"
#include "Surge/Asset/Format/Scene/SceneFormat.hpp"
#include "Surge/Audio/AudioEngine.hpp"
#include "Surge/Graphics/Renderer/Renderer.hpp"
#include "Surge/Graphics/UISystem/UIManager.hpp"
#include "Surge/Network/Network.hpp"
#include "Surge/Physics/Physics.hpp"
#include "Surge/ScriptEngine/ScriptEngine.hpp"

namespace Surge
{
    void SceneManager::Initialize(const SceneContext& context, Network* network)
    {
        SG_ASSERT(context.Clock_ && context.Renderer_ && context.Physics_ && context.AudioEngine_ && context.ScriptEngine_ && context.AssetManager_, "[SceneManager] Needs every subsystem of the SceneContext");
        SG_ASSERT(network, "[SceneManager] Needs the Network: EndSession resets it");

        mContext = context;
        mNetwork = network;
        mSceneFile = CreateScope<CookedFile>();
        mRuntime = Scene::Create("Runtime", mContext, false);
    }

    void SceneManager::Shutdown()
    {
        // Before the client goes (Core): the scripts' OnDisable/OnDestroy still see it, Storage paths use the project's name
        if(mRuntimeScene)
            mRuntimeScene->OnRuntimeEnd();

        mSessionRunning = false;
        mPaused = false;
        mPendingScene = AssetID(AssetID::INVALID);

        // The scenes hold Lua references and GPU resources: released while the ScriptEngine and the Renderer still exist
        mRuntime.Reset();
        mRuntimeNeedsReset = false;
        mPendingPlay.Reset();
        mPendingPrepare = nullptr;
        mEditScene.Reset();
        mRetiredEditScenes.clear();
        mRuntimeScene = nullptr;
        RefreshScenePointers();
        mSceneFile.reset();
    }

    void SceneManager::RefreshScenePointers()
    {
        mActiveScene = mRuntimeScene ? mRuntimeScene : mEditScene.Raw();
    }

    //////////////////////////////////////////////////////////////////////////
    // Scenes
    //////////////////////////////////////////////////////////////////////////

    void SceneManager::SetEditScene(Ref<Scene> scene)
    {
        if(scene.Raw() == mEditScene.Raw())
            return;

        if(mEditScene)
            mRetiredEditScenes.emplace_back(std::move(mEditScene));

        mEditScene = std::move(scene);

        if(mEditScene)
            mEditScene->OnResize(mViewportSize.x, mViewportSize.y);

        RefreshScenePointers();
    }

    void SceneManager::SetViewportSize(float width, float height)
    {
        mViewportSize = { width, height };
        if(mEditScene)
            mEditScene->OnResize(width, height);
        if(mRuntimeScene)
            mRuntimeScene->OnResize(width, height);
    }

    //////////////////////////////////////////////////////////////////////////
    // Session
    //////////////////////////////////////////////////////////////////////////

    void SceneManager::StartSession()
    {
        SG_ASSERT(!mSessionRunning, "[SceneManager] StartSession() while a session runs: EndSession() first");

        // What a previous session (Ex: Editor's tooling) left behind
        mContext.ScriptEngine_->ResetSession();
        mContext.AudioEngine_->ResetSession();
        mContext.Clock_->SetTimeScale(1.0f);
        mPaused = false;
        mSessionRunning = true;
    }

    void SceneManager::EndSession()
    {
        if(!mSessionRunning)
            return;

        SetPaused(false); // Physics is global: it must not stay paused for edit mode or the next session
        mPendingScene = AssetID(AssetID::INVALID);
        mPendingPlay.Reset();
        mPendingPrepare = nullptr;
        if(mRuntimeScene)
        {
            mRuntimeScene->OnRuntimeEnd();
            mRuntimeScene = nullptr;
            RefreshScenePointers();
        }
        // The Stop button runs from ImGui inside the runtime scene's Update(): emptied at the frame end then
        if(mUpdating == mRuntime.Raw())
            mRuntimeNeedsReset = true;
        else
            mRuntime->Reset(); // Scene::Reset: emptied, the object stays
        mSessionRunning = false;

        // The ended scene removed its canvases, this also drops roots set with SetUIRoot() so no UI leaks into edit mode
        mContext.Renderer_->GetUIManager().ClearCanvases();
        mContext.Renderer_->GetUIManager().GetScreenEffects().Reset(); // A fade to black left by the session never covers edit mode
        mNetwork->Reset();                      // Connections, discovery, pending HTTP callbacks (they hold Lua functions)
        mContext.ScriptEngine_->ResetSession(); // Modules and globals, they may still reference the ended scene's entities
        mContext.AudioEngine_->ResetSession();  // Music and one-shots stop, the mixer goes back to the project's settings
        mContext.Clock_->SetTimeScale(1.0f);
        // Gravity set by scripts goes back, a Max Bodies change applies now (no body left)
        if(const Client* client = Core::GetClient())
            mContext.Physics_->ApplySettings(client->GetProject().Physics);
    }

    void SceneManager::PlayCopyOf(Scene& source, std::function<void(Scene&)> prepare)
    {
        SURGE_PROFILE_FUNC("SceneManager::PlayCopyOf");
        SG_ASSERT(mSessionRunning && !mRuntimeScene, "[SceneManager] PlayCopyOf() needs a session without a runtime scene: StartSession() first");
        SG_ASSERT(&source != mRuntime.Raw(), "[SceneManager] PlayCopyOf() of the runtime scene into itself");

        if(mRuntimeNeedsReset)
        {
            // The previous session's scene is still inside its Update (Stop then Play in one frame): copied once it has been emptied
            mPendingPlay = Ref<Scene>(&source);
            mPendingPrepare = std::move(prepare);
            return;
        }

        source.CopyTo(mRuntime.Raw());
        if(prepare)
            prepare(*mRuntime);
        StartRuntime();
    }

    bool SceneManager::LoadScene(AssetID sceneID)
    {
        if(!mSessionRunning || !sceneID.IsValid())
        {
            Log<Severity::Warn>("[SceneManager] LoadScene({}) ignored: {}", sceneID.Get(), mSessionRunning ? "invalid scene ID" : "no game session is running");
            return false;
        }

        mPendingScene = sceneID;
        return true;
    }

    void SceneManager::SetPaused(bool paused)
    {
        if(paused == mPaused || (paused && !mSessionRunning))
            return;

        mPaused = paused;
        if(mRuntimeScene)
            mRuntimeScene->SetPaused(paused);
        mContext.Physics_->SetPaused(paused);
    }

    void SceneManager::StepFrame()
    {
        if(!mRuntimeScene)
            return;

        SetPaused(true);
        mRuntimeScene->Step(1);            // After SetPaused, which clears the step count
        mContext.Physics_->RequestStep();  // One fixed tick, simulated at the start of the next frame before the scene reads the bodies back
    }

    //////////////////////////////////////////////////////////////////////////
    // Frame
    //////////////////////////////////////////////////////////////////////////

    void SceneManager::Update(const SceneUpdateDesc& desc)
    {
        SURGE_PROFILE_FUNC("SceneManager::Update");
        SG_ASSERT(!mUpdating, "[SceneManager] Update() called inside Update()");

        Scene* scene = mActiveScene;
        if(!scene)
        {
            // Nothing to show (the Editor's Project Browser, a start scene that failed to load): the Renderer still runs its frame (ImGui, game UI)
            Renderer& renderer = *mContext.Renderer_;
            renderer.BeginFrame(glm::mat4(1.0f), glm::mat4(1.0f), glm::vec2(0.1f, 1000.0f));
            renderer.EndFrame();
            return;
        }

        // A scene can end or be replaced from inside (ImGui runs in the Renderer's EndFrame, Lua in the simulation): the manager keeps it alive, mUpdating keeps it from being emptied until the frame end
        static const std::function<void(Scene&)> sNoEditorDraw;
        mUpdating = scene;
        if(desc.Camera)
            scene->Update(*desc.Camera, desc.EditorDraw ? *desc.EditorDraw : sNoEditorDraw);
        else
            scene->Update();
        mUpdating = nullptr;
    }

    void SceneManager::ApplyPendingChanges()
    {
        SURGE_PROFILE_FUNC("SceneManager::ApplyPendingChanges");
        SG_ASSERT(!mUpdating, "[SceneManager] ApplyPendingChanges() while a scene updates");

        if(mRuntimeNeedsReset)
        {
            mRuntime->Reset(); // Scene::Reset: emptied, the object stays
            mRuntimeNeedsReset = false;
        }
        if(mPendingPlay)
        {
            Ref<Scene> source = std::move(mPendingPlay);
            std::function<void(Scene&)> prepare = std::move(mPendingPrepare);
            mPendingPrepare = nullptr; // A moved from std::function is left in an unspecified state
            if(mSessionRunning && !mRuntimeScene)
                PlayCopyOf(*source, std::move(prepare));
        }

        // A load requested during this one (an OnDestroy calling Scene.Load) waits for the next frame end
        if(mPendingScene.IsValid())
        {
            const AssetID sceneID = mPendingScene;
            mPendingScene = AssetID(AssetID::INVALID);
            LoadInto(sceneID);
        }
        mRetiredEditScenes.clear();
    }

    //////////////////////////////////////////////////////////////////////////
    // Loading
    //////////////////////////////////////////////////////////////////////////

    void SceneManager::LoadInto(AssetID sceneID)
    {
        SURGE_PROFILE_FUNC("SceneManager::LoadInto");
        AssetManager& assets = *mContext.AssetManager_;

        // The source is checked before anything is destroyed: a missing, stale or foreign file leaves the current scene running.
        // A scene the AssetManager has in memory is copied: in the Editor that's an open scene, unsaved edits included (like Play)
        Ref<Scene> loaded = assets.GetLoaded<Scene>(sceneID);
        Rapt0R::Reader payload(nullptr, 0); // The cooked file's, read below
        if(!loaded)
        {
            Uint runtimeSize = 0;
            if(!assets.ReadCooked(sceneID, AssetType::SCENE, *mSceneFile))
            {
                Log<Severity::Error>("[SceneManager] Scene {} could not be loaded, staying in the current one", sceneID.Get());
                return;
            }
            payload = mSceneFile->GetPayload();
            if(!SceneBinary::ReadRuntimeSize(payload, runtimeSize))
            {
                Log<Severity::Error>("[SceneManager] {} was cooked with another component layout or is corrupted, staying in the current one", assets.GetMetadata(sceneID).RelativePath);
                return;
            }
        }

        // The current scene's entities go, the DontDestroyOnLoad trees stay and keep running. Roots set with SetUIRoot() outside a canvas
        // script belong to the scene: they go too (a carried script shows its UI through a UICanvasComponent, or sets its root again)
        Scene& scene = *mRuntime;
        const bool running = mRuntimeScene != nullptr;
        if(running)
        {
            scene.DestroyNonPersistent();
            mContext.Renderer_->GetUIManager().RemoveCanvas(UI::Manager::GLOBAL_CANVAS_OWNER);
            scene.BeginAppend();
        }

        bool complete = true;
        if(loaded)
            loaded->AppendTo(&scene);
        else
            complete = SceneBinary::Read(payload, &scene, SceneBinary::ReadMode::APPEND);

        const String relativePath = assets.GetMetadata(sceneID).RelativePath; // A copy: UnloadUnreferenced below may edit the registry
        if(running)
            scene.EndAppend();
        if(!complete)
            Log<Severity::Error>("[SceneManager] {} is truncated or corrupted: none of its entities were loaded", relativePath);
        scene.SetName(Path(relativePath).stem().string());

        if(!running)
        {
            if(complete)
                StartRuntime(); // The session's first scene (Player start)
            return;
        }

        scene.OnResize(mViewportSize.x, mViewportSize.y); // Before OnCreate (next UpdateScripts): new cameras have the view's aspect when scripts first read them

        // The old scene's Lua garbage first (dead userdata hold asset Refs), then whatever only it used: the new entities hold their assets
        // already, shared ones were never unloaded. Cached one-shot sounds let go of their clips too
        mContext.AudioEngine_->ReleaseIdleSounds();
        mContext.ScriptEngine_->CollectGarbage();
        mContext.AssetManager_->UnloadUnreferenced();
        if(complete)
            Log<Severity::Info>("[SceneManager] Switched to {}", relativePath);
    }

    void SceneManager::StartRuntime()
    {
        mRuntimeScene = mRuntime.Raw();
        RefreshScenePointers();

        mRuntimeScene->OnResize(mViewportSize.x, mViewportSize.y); // Before OnCreate: cameras have the view's aspect when scripts first read them
        mRuntimeScene->OnRuntimeStart();
        if(mPaused)
            mRuntimeScene->SetPaused(true);
    }

} // namespace Surge
