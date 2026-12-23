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
#include "Backup/ProjectBackups.hpp"
#include "Selection/EditorSelection.hpp"
#include "Selection/SceneVisibility.hpp"

#include "Asset/AssetDatabase.hpp"
#include <functional>
#include <span>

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
    struct PickRay;

    // Play From Here: where an entity of the edited scene starts in Play's copy (its local Position/Rotation), the edited scene keeps its own
    struct PlayStartPose
    {
        UUID ID;
        glm::vec3 Position;
        glm::vec3 Rotation; // Degrees
    };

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
        void OnRuntimeStart(std::span<const PlayStartPose> startPoses = {});
        void OnRuntimeEnd();
        // Play with the primary camera starting at the active Scene view's camera (position + rotation), the edited scene keeps its own
        void PlayFromHere();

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
        void CloseProject();     // Back to the Project Browser (asks to save unsaved work first)
        void Exit();             // Closes the Editor (asks to save unsaved work first). Every way out ends here: the X, FILE > Exit, Alt+F4, the taskbar

        // Unsaved work: the scene (or Prefab Mode's prefab), scripts, the open material, particle effect and UI layout
        Vector<UnsavedDocument> CollectUnsaved();
        // "Save first?": SAVE runs onContinue once everything is saved, DON'T SAVE right away, CANCEL never. Without documents onContinue runs now
        static void AskToSave(Vector<UnsavedDocument> documents, const char* action, std::function<void()> onContinue);

        // Scene files
        void NewScene();
        void OpenScene(AssetID sceneID, std::function<void()> onOpened = nullptr); // Asks first when there are unsaved changes. onOpened: once it shows (also when it already did)
        void ShowSceneEntity(AssetID sceneID, UUID entityID); // Opens the scene like OpenScene, selects the entity and the active Scene view looks at it
        void RestoreSceneVersion(AssetID sceneID, const ProjectBackups::Version& version); // Asks first, the current one (unsaved changes included) is kept as a version
        void SaveSceneAs(const String& relativePath); // Relative to the Assets folder, the editor switches to the new file
        void SetStartScene(AssetID sceneID);          // Writes the project file
        void OpenSaveSceneAsPopup() { mOpenSaveSceneAsPopup = true; }

        // Prefab Mode: the Hierarchy and the Scene views edit one prefab on its own (Ctrl+S saves it and updates its instances), the scene
        // comes back when it closes. Opening it asks to save the scene first
        void OpenPrefab(AssetID prefabID);
        void ClosePrefab(); // Asks first when the prefab has unsaved changes
        bool SavePrefab();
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
        void FocusSelection(); // The active Scene view looks at the middle of the selection
        void CopySceneViewTransform(Entity entity); // Moves the entity (a camera) to where the active Scene view looks from: position and rotation, the scale stays
        // Placing, one undo step each. The selection's roots go straight down until their geometry stands on the surface below (the y = 0 ground without one)
        void DropSelectionToGround();
        // The active entity's tree rests on the surface the ray hits (its rotation kept), the other roots keep their offset to it
        void MoveSelectionTo(const PickRay& ray);
        void RequestResetLayout() { mResetLayoutRequested = true; }
        ImageHandle GetToolIcon(ToolIcon icon) const { return mToolIcons[static_cast<size_t>(icon)]; }
        ImageHandle LoadEditorIcon(const String& path); // Mipmapped, sampled with GetIconSampler(): for images drawn smaller than their source, caller destroys it
        SamplerHandle GetIconSampler() const { return mIconSampler; }

        Ref<Scene> GetCurrentScene() { return mEditScene; } // The edited scene (or Prefab Mode's working copy), also while playing
        PanelManager& GetPanelManager() { return mPanelManager; }
        ViewportManager& GetViewports() { return mViewports; }
        SceneGizmos& GetGizmos() { return mGizmos; }

        // Scene editing: every operation below is recorded into the undo history while in edit mode. Those taking a list act on its roots
        // (an entity whose parent is listed goes along with it) and make one undo step
        Scene* GetContextScene() { return mScenes->GetActiveScene(); } // The scene the panels show: the runtime scene while playing, the edited one otherwise
        EditorSelection& GetSelection() { return mSelection; }
        Entity GetSelectedEntity() { return mSelection.GetActive(); } // The active entity: what the Inspector and the gizmo show
        void SelectEntity(Entity entity); // Only this one (null clears), revealed in the Hierarchy
        void SelectAll();
        void RevealSelection();           // The Hierarchy opens the active entity's parents and scrolls to it
        void GetSelectionRoots(Vector<Entity>& outRoots) const { mSelection.GetRoots(outRoots); }
        void OnEntityCreated(Entity entity); // Called after the entity got its components, records "Create" and selects it
        void DeleteEntities(std::span<const Entity> entities);
        void DuplicateEntities(std::span<const Entity> entities); // Children included, each copy right after its original, the copies get selected
        void CopyEntities(std::span<const Entity> entities);
        void PasteEntities(); // As siblings right after the active entity (root level without one), selected
        bool HasEntityInClipboard() const { return !mClipboard.empty(); }
        // Reparents: appended to the new parent with keepOrder, otherwise right after 'insertAfter' (first child when null), one after the other
        void MoveEntities(std::span<const Entity> entities, Entity newParent, Entity insertAfter, bool keepOrder);
        bool SaveScene(); // Prefab Mode: the prefab. false when nothing could be saved

        // Scene view visibility of the edited scene: Hierarchy eye and lock, H, Alt+H, Shift+H
        SceneVisibility& GetVisibility() { return mVisibility; }
        void ToggleHiddenSelection(); // Hides the selected entities, shows them when all of them are hidden
        void ToggleIsolate();         // Shows only the selection's trees, or everything again

        // Undo/Redo, applied at the end of the frame (entities are created/destroyed, nothing may be iterating the registry)
        EditorHistory& GetHistory() { return mHistory; }
        void RequestUndo();
        void RequestRedo();
        void RequestHistoryJump(size_t position); //Only used in history panel

        const EditorTitleBar& GetTitlebar() { return mTitleBar; }
        const ScriptChecker& GetScriptChecker() const { return mScriptChecker; } // Every script's syntax + project checks: any problem blocks Play
        ScriptChecker& GetScriptChecker() { return mScriptChecker; }             // CheckNow (the export's project check)
    private:
        void CollectUnsavedScene(Vector<UnsavedDocument>& out);
        void AskToSaveScene(const char* action, std::function<void()> onContinue); // AskToSave with only the scene (or the prefab), the rest stays open
        void UpdateRecovery();       // Recovery copies of the unsaved work, see RecoveryStore
        void UpdateGameResolution(); // Runtime cameras follow the Game view's size
        void OnImGuiRender();
        void HandleShortcuts();
        void RenderEditorSettings();
        void RenderShortcutsWindow();
        void RenderSaveSceneAsPopup();
        void SelectEntitiesByUUID(std::span<const UUID> ids);
        void QueueHistoryStep(std::function<bool(EditorHistory&, Vector<UUID>&)> step); // Runs at the frame end, then restores the selection
        void PushCommands(Vector<Scope<EditorCommand>>&& commands, String compoundName); // One undo step, compoundName names several
        void UpdateVisibility(); // Follows the edited scene, re-tags its hidden entities, saves the eye and lock state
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
        bool mExitRequested = false; // The window was asked to close with unsaved work, Exit() asks in the next frame
        bool mExitConfirmed = false;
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
        EditorSelection mSelection;
        Vector<UUID> mSelectionAcrossPlay; // Taken at Play/Stop, selected again in the scene shown next (Play may start at the frame end)
        SceneVisibility mVisibility;
        Vector<EntityTreeSnapshot> mClipboard;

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
        RecoveryStore mRecovery;
        double mNextRecoveryUpdate = 0.0;
    };

} // namespace Surge