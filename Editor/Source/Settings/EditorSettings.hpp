// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Defines.hpp"
#include "Surge/Core/String.hpp"
#include "Surge/Core/UUID.hpp"
#include "Surge/Core/Vector.hpp"
#include "Surge/Utility/Filesystem.hpp"
#include <glm/glm.hpp>
#include <unordered_map>

namespace Surge
{
    struct ContentBrowserSettings
    {
        float ThumbnailSize = 96.0f;
        bool ListView = false;
        int SortField = 0; // ContentBrowserPanel::SortField
        bool SortDescending = false;
        float FolderTreeWidth = 220.0f;
        float DrawerHeight = 0.4f; // Content Drawer (Ctrl+Space), fraction of the editor area
        bool ShowUnimported = true;
        bool SearchAllFolders = true;
        Uint HiddenTypes = 0;     // Bit per AssetType hidden by the filter
        String LastDirectory;     // Relative to the Assets folder
        Vector<String> Favorites; // Folders relative to the Assets folder
    };

    // Script Editor tabs and view options
    struct ScriptEditorSettings
    {
        Vector<UUID> OpenScripts;           // Tab order
        UUID ActiveScript = UUID::INVALID;
        float FontSize = 16.0f;             // Ctrl+Wheel, Ctrl+= / Ctrl+-
        float LineSpacing = 1.0f;           // 1..2, times the font's line height
        int TabSize = 4;                    // 2, 4 or 8
        bool InsertSpaces = true;           // Tab inserts spaces
        bool AutoIndent = true;
        bool AutoClosePairs = true;         // ( [ { " ' close themselves, selections get surrounded
        bool MatchBrackets = true;
        bool LineNumbers = true;
        bool HighlightCurrentLine = true;
        bool IndentGuides = true;           // Visual Studio's vertical scope lines
        bool HighlightReferences = true;    // Every use of the name under the cursor
        bool EngineCallbackHints = true;    // "Called by SurgeEngine" over OnUpdate & co
        bool AutoCompletion = true;         // The list opens while typing (Ctrl+Space always opens it)
        bool InsertParentheses = true;      // Accepting a function inserts () (the cursor inside when it takes parameters)
        bool ParameterInfo = true;          // The signature after typing ( or ,
        bool QuickInfo = true;              // SurgeAPI.lua's documentation of the name under the mouse
        bool WordWrap = false;
        bool MiniMap = false;
        bool ShowWhitespace = false;
    };

    // An open Scene/Game view, restored with the project
    struct ViewportSettings
    {
        int Type = 0;   // ViewportType
        Uint Index = 1; // Window title: "Scene", "Scene (2)", ...

        // Scene view camera (only applied when HasCameraView)
        bool HasCameraView = false;
        glm::vec3 CameraFocalPoint = glm::vec3(0.0f);
        float CameraDistance = 10.0f;
        float CameraPitch = 0.0f;
        float CameraYaw = 0.0f;
        float CameraSpeed = 0.003f;

        // Game view
        int AspectMode = 0; // GameViewport aspect presets
    };

    // Hierarchy eye and lock of one scene or prefab (SceneVisibility), never written into the scene itself
    struct SceneVisibilitySettings
    {
        Vector<UUID> Hidden;
        Vector<UUID> Locked;
    };

    // Per project editor state, restored when the project is opened again (<ProjectDir>/EditorSettings.json)
    struct EditorSettings
    {
        static constexpr const char* FILE_NAME = "EditorSettings.json";

        bool LightTheme = false; // "Theme": Dark/Light (VIEW > Theme), applied when the project opens

        // Viewports, empty: one Scene and one Game view
        bool ShowAxes = true;
        Vector<ViewportSettings> Viewports;

        // Transform gizmo
        int GizmoOperation = -1; // ImGuizmo::OPERATION, -1 = none
        bool GizmoWorldSpace = false;
        bool SnapEnabled = false; // Holding Ctrl inverts it
        float SnapTranslate = 0.5f;
        float SnapRotate = 45.0f;
        float SnapScale = 0.5f;

        ContentBrowserSettings ContentBrowser;
        ScriptEditorSettings ScriptEditor;
        std::unordered_map<UUID, SceneVisibilitySettings> SceneVisibility; // By the scene's (or prefab's) asset ID, only scenes with something hidden or locked

        // Open panels by window name (PanelCodeToString, so reordering PanelCode keeps old files valid). Without the list
        // (a project opened for the first time) the Editor's defaults apply
        Vector<String> OpenPanels;
        bool HasOpenPanels = false;

        // Session
        UUID LastScene = UUID::INVALID;
        float FrameCap = 144.0f;

        static constexpr int MAX_RECOVERY_MINUTES = 30;
        int RecoveryMinutes = 2; // Unsaved work is copied to the Backups folder this often, 0 = never (RecoveryStore)

        String ToString() const;
        void FromString(const String& text); // Unknown/missing/mistyped keys keep their defaults
    };

    // Reads/writes EditorSettings next to the project file, the file is only touched when something changed
    class EditorSettingsStore
    {
    public:
        void Load(const Path& projectDir, EditorSettings& outSettings);
        void Save(const EditorSettings& settings);
        void Reset() { mProjectDir.clear(); mLastSaved.clear(); }

    private:
        Path mProjectDir;
        String mLastSaved;
    };

} // namespace Surge
