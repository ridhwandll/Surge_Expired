// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Client.hpp"
#include "Surge/Core/SceneManager.hpp"
#include "Surge/Graphics/Camera/EditorCamera.hpp"
#include "Surge/Graphics/RHI/RHIHandle.hpp"
#include "Panels/PanelManager.hpp"
#include "Panels/EditorTitleBar.hpp"
#include "ProjectBrowser.hpp"
#include "History/EditorHistory.hpp"
#include "History/SceneCommands.hpp"
#include "Gizmos/SceneGizmos.hpp"
#include "Settings/EditorSettings.hpp"
#include "Viewport/ViewportManager.hpp"
#include "Scripting/ScriptChecker.hpp"

#include "Asset/AssetDatabase.hpp"
#include <functional>

namespace Surge
{

    // Viewport toolbar icons
    enum class ToolIcon
    {
        SELECT,
        MOVE,
        ROTATE,
        SCALE,
        UNIVERSAL,
        COUNT
    };

    class Renderer;
    class Editor : public Surge::Client
    {
    public:
        Editor() = default;
        virtual ~Editor() = default;

        virtual void OnInitialize() override;
        virtual void OnUpdate() override;
        virtual void OnEvent(Event& e) override;
        virtual void OnShutdown() override;

        bool IsPlaying() const { return mScenes->IsSessionRunning(); } // A Play session: the SceneManager runs a copy of the edited scene
        void ShowTitlebar(bool show); // Hidden (with the status bar) while a viewport is fullscreen
        bool IsTitlebarShown() const { return mShowTitlebar; }
        void OnRuntimeStart();
        void OnRuntimeEnd();

        // Play mode pause: the runtime scene keeps rendering, physics/scripts/audio stop. StepFrame() pauses first if needed
        bool IsPaused() const { return mScenes->IsPaused(); }
        void SetPaused(bool paused);
        void StepFrame();

        void LoadScene(Ref<Scene>&& scene);
        void SetCurrentProject(const Project& project, const Path& projectFile); // Also loads the project's editor settings
        const Project& GetCurrentProject() const { return mCurrentProject; }
        const Path& GetProjectFilePath() const { return mProjectFilePath; }
        PhysicsSettings& GetPhysicsSettings() { return mCurrentProject.Physics; } // Project Settings panel, applied with Physics::ApplySettings
        AudioSettings& GetAudioSettings() { return mCurrentProject.Audio; }       // Audio Mixer / Project Settings, applied with AudioEngine::ApplySettings
        Project& GetCurrentProjectForEdit() { return mCurrentProject; }           // Project Settings panel, SaveProject() after a change
        void SaveProject(); // Writes the .surgeproj
        void LoadStartupScene(); // The scene that was open last time, the project's start scene otherwise
        void CloseProject();     // Back to the Project Browser (asks first when there are unsaved changes)

        // Scene files
        void NewScene();
        void OpenScene(AssetID sceneID); // Asks first when there are unsaved changes
        void SaveSceneAs(const String& relativePath); // Relative to the Assets folder, the editor switches to the new file
        void SetStartScene(AssetID sceneID);          // Writes the project file
        void OpenSaveSceneAsPopup() { mOpenSaveSceneAsPopup = true; }

        // Prefab Mode: the Hierarchy and the Scene views edit one prefab on its own (Ctrl+S saves it and updates its instances), the scene
        // comes back when it closes. Opening it asks to save the scene first
        void OpenPrefab(AssetID prefabID);
        void ClosePrefab(); // Asks first when the prefab has unsaved changes
        void SavePrefab();
        bool IsEditingPrefab() const { return mPrefabStage.Prefab.IsValid(); }
        AssetID GetEditedPrefab() const { return mPrefabStage.Prefab; }
        bool IsPrefabPreviewEntity(UUID id) const; // The light/environment Prefab Mode shows the prefab with: hidden, never saved
        size_t GetPrefabPreviewEntityCount() const { return mPrefabStage.PreviewEntities.size(); }
        Entity GetRootLevelParent();               // Where entities headed for the root level go: the prefab's root in Prefab Mode (it stays the only root), none otherwise
        void OpenShortcutsWindow() { mShowShortcutsWindow = true; }

        EditorSettings& GetSettings() { return mSettings; }
        void SaveSettings(); // EditorSettings.json (only written when something changed), captures the camera views first
        bool IsLightTheme() const { return mSettings.LightTheme; }
        void SetLightTheme(bool light); // Into the project's EditorSettings.json right away, applied at frame end (pushed ImGui colors would restore the old theme when popped)
        void FocusEntity(Entity entity);
        void RequestResetLayout() { mResetLayoutRequested = true; }
        ImageHandle GetToolIcon(ToolIcon icon) const { return mToolIcons[static_cast<size_t>(icon)]; }
        ImageHandle LoadEditorIcon(const String& path); // Mipmapped, sampled with GetIconSampler(): for images drawn smaller than their source, caller destroys it
        SamplerHandle GetIconSampler() const { return mIconSampler; }

        Ref<Scene> GetCurrentScene() { return mEditScene; } // The edited scene (or Prefab Mode's working copy), also while playing
        PanelManager& GetPanelManager() { return mPanelManager; }
        ViewportManager& GetViewports() { return mViewports; }
        SceneGizmos& GetGizmos() { return mGizmos; }

        // Scene editing: every operation below is recorded into the undo history while in edit mode
        Scene* GetContextScene() { return mScenes->GetActiveScene(); } // The scene the panels show: the runtime scene while playing, the edited one otherwise
        Entity GetSelectedEntity();
        void SelectEntity(Entity entity);
        void OnEntityCreated(Entity entity);   // Called after the entity got its components, records "Create" and selects it
        void DeleteEntity(Entity entity);
        Entity DuplicateEntity(Entity entity); // Children included, placed right after the original
        void CopyEntity(Entity entity);
        void PasteEntity();                    // As a sibling right after the selection (root level without one)
        bool HasEntityInClipboard() const { return mClipboard.IsValid(); }
        void ReparentEntity(Entity entity, Entity newParent);
        void MoveEntity(Entity entity, Entity newParent, Entity insertAfter); // Also sets the sibling order: right after 'insertAfter' (first child when null)
        void SaveScene();

        // Undo/Redo, applied at the end of the frame (entities are created/destroyed, nothing may be iterating the registry)
        EditorHistory& GetHistory() { return mHistory; }
        void RequestUndo();
        void RequestRedo();
        void RequestHistoryJump(size_t position); //Only used in history panel

        void ConfirmDiscardChanges(const char* action, std::function<void()> onConfirm); // Runs onConfirm right away when nothing is unsaved
        const EditorTitleBar& GetTitlebar() { return mTitleBar; }
        const ScriptChecker& GetScriptChecker() const { return mScriptChecker; } // Every script's syntax + project checks: any problem blocks Play
    private:
        void UpdateGameResolution(); // Runtime cameras follow the Game view's size
        void OnImGuiRender();
        void HandleShortcuts();
        void RenderEditorSettings();
        void RenderShortcutsWindow();
        void RenderSaveSceneAsPopup();
        void SelectEntityByUUID(UUID id);
        void QueueHistoryStep(std::function<bool(EditorHistory&, UUID&)> step); // Runs at the frame end, then restores the selection
        void RefreshCameraViewports();
        void ApplyDefaultPanelVisibility(); // Every panel open except the ones listed inside, the Script Editor untouched (it follows its tabs)
        void RestorePanels();               // From mSettings.OpenPanels, the defaults without a saved list
        Uint GetPanelShowMask();            // Bit per PanelCode of the open panels
        void EnterPrefabMode(AssetID prefabID);
        void LeavePrefabMode();
        void SyncSceneContext(); // The Hierarchy and the viewports follow the SceneManager's active scene (Play, Stop, Scene.Load, a scene opened)
        void ApplyRecookedAssets(); // Loaded assets a cook rewrote (AssetDatabase::TakeRecooked): the scenes' meshes move to the new version
    private:
        bool mShowTitlebar = true;
        Uint mPanelShowMask = 0; // Open panels at the last save: a panel opened or closed saves the settings
        bool mShowShortcutsWindow = false;
        bool mResetLayoutRequested = false;
        bool mOpenSaveSceneAsPopup = false;
        String mSaveSceneAsPath;
        EditorTitleBar mTitleBar;
        SamplerHandle mIconSampler; // Linear + mipmapped, icons are drawn well below their source size
        ImageHandle mToolIcons[static_cast<size_t>(ToolIcon::COUNT)];

        SceneManager* mScenes = nullptr; // Shows mEditScene, or the runtime scene of a Play session
        Ref<Scene> mEditScene;           // The scene being edited: an asset, or Prefab Mode's working copy

        EditorCamera mFrameCamera; // Only drives Renderer::BeginFrame, the viewports draw the scene with their own cameras
        Renderer* mRenderer;
        AssetManager* mAssetManager;
        ViewportManager mViewports;
        glm::vec2 mGameResolution = { 0.0f, 0.0f };
        ProjectBrowser mProjectBrowser;
        PanelManager mPanelManager;

        EditorHistory mHistory;
        EntityTreeSnapshot mClipboard;

        SceneGizmos mGizmos;
        ScriptChecker mScriptChecker;
        std::function<void(Scene&)> mSceneRenderHook; // View cameras + editor-only debug geometry, runs inside the scene's rendering

        struct PrefabStage
        {
            AssetID Prefab = AssetID(AssetID::INVALID); // Valid while Prefab Mode is open
            Ref<Scene> ReturnScene;                     // The scene behind it (saved before entering)
            UUID Root = UUID(UUID::INVALID);            // The prefab's root entity in the working scene
            Vector<UUID> PreviewEntities;
        };
        PrefabStage mPrefabStage;

        Vector<AssetID> mScenesToUnload;   // Scenes whose unsaved edits were discarded, dropped from the asset cache next OnUpdate()
        Vector<AssetID> mRecookedAssets;   // Reused by ApplyRecookedAssets

        Path mProjectFilePath;
        EditorSettings mSettings;
        EditorSettingsStore mSettingsStore;
    };

} // namespace Surge