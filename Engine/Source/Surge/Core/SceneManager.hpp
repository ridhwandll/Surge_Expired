// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Defines.hpp"
#include "Surge/Core/Memory.hpp"
#include "Surge/Core/Scope.hpp"
#include "Surge/Core/Vector.hpp"
#include "Surge/Asset/Asset.hpp"
#include "Surge/ECS/SceneContext.hpp"
#include <glm/vec2.hpp>
#include <functional>

namespace Surge
{
    class Scene;
    class EditorCamera;
    class Network;
    struct CookedFile;

    struct SceneUpdateDesc
    {
        EditorCamera* Camera = nullptr;                          // Editor: drives Renderer::BeginFrame (its views draw with their own cameras). Null: the scene's primary camera
        const std::function<void(Scene&)>* EditorDraw = nullptr; // Editor: view cameras + editor-only debug geometry, runs inside the scene's rendering
    };

    // Owns the scene the app shows and the game session around it, the same way for every app: the Player runs one session for its whole
    // life, the Editor one per Play and shows its edited scene in between (Core::GetSceneManager()).
    // One runtime scene lives as long as the manager: a Scene.Load destroys every entity of the current scene except the DontDestroyOnLoad trees,
    // then reads the new scene's entities straight from its cooked file into the same scene (no cached scene asset to build first and copy from).
    // The Scene object never changes, so an Entity a Lua module kept turns invalid when its entity goes instead of pointing at freed memory
    class SceneManager
    {
    public:
        SceneManager() = default;
        ~SceneManager() = default;
        SURGE_DISABLE_COPY_AND_MOVE(SceneManager);

        void Initialize(const SceneContext& context, Network* network);
        void Shutdown();

        // ---- Scenes ---------------------------------------------------------------------------------------------------------------------
        Scene* GetActiveScene() const { return mActiveScene; }   // The runtime scene during a session, the edited scene otherwise: what Lua, Diagnostics and the Editor's panels see
        Scene* GetRuntimeScene() const { return mRuntimeScene; } // Null outside a session, or when the session's start scene failed to load

        // Editor: the scene shown outside a session (the edited scene, a Prefab Mode working copy), sized to the viewport. The replaced one lives
        // until the frame end: this usually runs from ImGui, i.e. inside its Update()
        void SetEditScene(Ref<Scene> scene);

        // ---- Session --------------------------------------------------------------------------------------------------------------------
        // A fresh game session: Lua modules and globals, the project's audio mixer, time scale 1
        void StartSession();
        // Ends the runtime scene now (OnDisable/OnDestroy, bodies, sounds; emptied once it no longer updates, DontDestroyOnLoad trees included),
        // then resets what the session changed: pause, UI canvases, network, the Lua session, audio, time scale, the project's physics settings
        void EndSession();
        bool IsSessionRunning() const { return mSessionRunning; }

        // Starts a copy of 'source' as the runtime scene (Editor Play: the edited scene with its unsaved edits). Now, or at the frame end when
        // the runtime scene of the session that just ended is still inside its Update (Stop + Play in one frame). 'prepare' runs on the copy
        // before it starts: bodies, characters and scripts begin from what it leaves (Editor: Play From Here moves the primary camera)
        void PlayCopyOf(Scene& source, std::function<void(Scene&)> prepare = nullptr);
        // Loads the scene at the frame end (Lua Scene.Load): the current scene's entities go except the DontDestroyOnLoad trees. A file that
        // can't be read leaves the current scene running. Several calls in one frame: the last one wins. False outside a session
        bool LoadScene(AssetID sceneID);

        // Pause: the runtime scene keeps rendering, its simulation stops (physics too, it is global). Kept across LoadScene, cleared by EndSession
        void SetPaused(bool paused);
        bool IsPaused() const { return mPaused; }
        void StepFrame();

        // What runtime cameras are sized to (the window, the Editor's Game view): the edited and the runtime scene now, and later loads
        void SetViewportSize(float width, float height);

        // ---- Frame ----------------------------------------------------------------------------------------------------------------------
        void Update(const SceneUpdateDesc& desc = {}); // The active scene, or an empty Renderer frame without one (Project Browser, a start scene that failed)
        void ApplyPendingChanges(); //Core::Run calls it after the frame-end callbacks

    private:
        void LoadInto(AssetID sceneID);
        void StartRuntime();
        void RefreshScenePointers();

    private:
        SceneContext mContext;
        Network* mNetwork = nullptr;

        Ref<Scene> mRuntime;             // Created once, emptied by EndSession (Scene::Reset)
        bool mRuntimeNeedsReset = false; // Ended while it was updating: emptied at the frame end
        Ref<Scene> mPendingPlay;         // PlayCopyOf() source waiting for that reset
        std::function<void(Scene&)> mPendingPrepare;
        Ref<Scene> mEditScene;
        Vector<Ref<Scene>> mRetiredEditScenes; // Replaced this frame, released at the frame end

        // Cached for the getters (Ex: every Lua Scene.*/Physics.* call reads one)
        Scene* mActiveScene = nullptr;
        Scene* mRuntimeScene = nullptr; // mRuntime while it runs
        Scene* mUpdating = nullptr;     // The scene inside Update() right now: never reset under it

        Scope<CookedFile> mSceneFile; // The cooked scene's bytes: one buffer reused by every load
        AssetID mPendingScene = AssetID(AssetID::INVALID);
        glm::vec2 mViewportSize = { 0.0f, 0.0f };
        bool mSessionRunning = false;
        bool mPaused = false;
    };

} // namespace Surge
