// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Settings/EditorSettings.hpp"
#include "Export/ExportSettingsIO.hpp"
#include "Surge/Core/Logger/Logger.hpp"
#include <json/json.hpp>
#include <algorithm>
#include <array>
#include <charconv>

namespace Surge
{
    namespace
    {
        constexpr int VIEWPORT_TYPE_SCENE = 0; // ViewportType::SCENE
        constexpr int VIEWPORT_TYPE_GAME = 1;  // ViewportType::GAME

        void ReadCamera(const nlohmann::json& j, ViewportSettings& viewport)
        {
            using ExportSettingsIO::Read;
            Read(j, "HasCameraView", viewport.HasCameraView);
            std::array<float, 3> focalPoint = { viewport.CameraFocalPoint.x, viewport.CameraFocalPoint.y, viewport.CameraFocalPoint.z };
            Read(j, "CameraFocalPoint", focalPoint);
            viewport.CameraFocalPoint = { focalPoint[0], focalPoint[1], focalPoint[2] };
            Read(j, "CameraDistance", viewport.CameraDistance);
            Read(j, "CameraPitch", viewport.CameraPitch);
            Read(j, "CameraYaw", viewport.CameraYaw);
            Read(j, "CameraSpeed", viewport.CameraSpeed);
        }
    } // namespace

    String EditorSettings::ToString() const
    {
        nlohmann::json j;
        j["Theme"] = LightTheme ? "Light" : "Dark";
        j["ShowAxes"] = ShowAxes;

        nlohmann::json& viewports = j["Viewports"] = nlohmann::json::array();
        for(const ViewportSettings& viewport : Viewports)
        {
            nlohmann::json& v = viewports.emplace_back();
            v["Type"] = viewport.Type == VIEWPORT_TYPE_GAME ? "Game" : "Scene";
            v["Index"] = viewport.Index;
            if(viewport.Type == VIEWPORT_TYPE_GAME)
                v["AspectMode"] = viewport.AspectMode;
            else
            {
                v["HasCameraView"] = viewport.HasCameraView;
                v["CameraFocalPoint"] = { viewport.CameraFocalPoint.x, viewport.CameraFocalPoint.y, viewport.CameraFocalPoint.z };
                v["CameraDistance"] = viewport.CameraDistance;
                v["CameraPitch"] = viewport.CameraPitch;
                v["CameraYaw"] = viewport.CameraYaw;
                v["CameraSpeed"] = viewport.CameraSpeed;
            }
        }

        j["GizmoOperation"] = GizmoOperation;
        j["GizmoWorldSpace"] = GizmoWorldSpace;
        j["SnapEnabled"] = SnapEnabled;
        j["SnapTranslate"] = SnapTranslate;
        j["SnapRotate"] = SnapRotate;
        j["SnapScale"] = SnapScale;

        nlohmann::json& browser = j["ContentBrowser"];
        browser["ThumbnailSize"] = ContentBrowser.ThumbnailSize;
        browser["ListView"] = ContentBrowser.ListView;
        browser["SortField"] = ContentBrowser.SortField;
        browser["SortDescending"] = ContentBrowser.SortDescending;
        browser["FolderTreeWidth"] = ContentBrowser.FolderTreeWidth;
        browser["DrawerHeight"] = ContentBrowser.DrawerHeight;
        browser["ShowUnimported"] = ContentBrowser.ShowUnimported;
        browser["SearchAllFolders"] = ContentBrowser.SearchAllFolders;
        browser["HiddenTypes"] = ContentBrowser.HiddenTypes;
        browser["LastDirectory"] = ContentBrowser.LastDirectory;
        browser["Favorites"] = ContentBrowser.Favorites;

        nlohmann::json& scripts = j["ScriptEditor"];
        nlohmann::json& openScripts = scripts["OpenScripts"] = nlohmann::json::array();
        for(const UUID& id : ScriptEditor.OpenScripts)
            openScripts.push_back(id.Get());
        scripts["ActiveScript"] = ScriptEditor.ActiveScript.Get();
        scripts["FontSize"] = ScriptEditor.FontSize;
        scripts["LineSpacing"] = ScriptEditor.LineSpacing;
        scripts["TabSize"] = ScriptEditor.TabSize;
        scripts["InsertSpaces"] = ScriptEditor.InsertSpaces;
        scripts["AutoIndent"] = ScriptEditor.AutoIndent;
        scripts["AutoClosePairs"] = ScriptEditor.AutoClosePairs;
        scripts["MatchBrackets"] = ScriptEditor.MatchBrackets;
        scripts["LineNumbers"] = ScriptEditor.LineNumbers;
        scripts["HighlightCurrentLine"] = ScriptEditor.HighlightCurrentLine;
        scripts["IndentGuides"] = ScriptEditor.IndentGuides;
        scripts["HighlightReferences"] = ScriptEditor.HighlightReferences;
        scripts["EngineCallbackHints"] = ScriptEditor.EngineCallbackHints;
        scripts["AutoCompletion"] = ScriptEditor.AutoCompletion;
        scripts["InsertParentheses"] = ScriptEditor.InsertParentheses;
        scripts["ParameterInfo"] = ScriptEditor.ParameterInfo;
        scripts["QuickInfo"] = ScriptEditor.QuickInfo;
        scripts["WordWrap"] = ScriptEditor.WordWrap;
        scripts["MiniMap"] = ScriptEditor.MiniMap;
        scripts["ShowWhitespace"] = ScriptEditor.ShowWhitespace;

        if(HasOpenPanels)
            j["OpenPanels"] = OpenPanels;

        if(!SceneVisibility.empty())
        {
            nlohmann::json& visibility = j["SceneVisibility"] = nlohmann::json::object();
            for(const auto& [sceneID, state] : SceneVisibility)
            {
                nlohmann::json& entry = visibility[std::to_string(sceneID.Get())];
                nlohmann::json& hidden = entry["Hidden"] = nlohmann::json::array();
                for(UUID id : state.Hidden)
                    hidden.push_back(id.Get());
                nlohmann::json& locked = entry["Locked"] = nlohmann::json::array();
                for(UUID id : state.Locked)
                    locked.push_back(id.Get());
            }
        }

        j["LastScene"] = LastScene.Get();
        j["FrameCap"] = FrameCap;
        j["RecoveryMinutes"] = RecoveryMinutes;
        return j.dump(4);
    }

    void EditorSettings::FromString(const String& text)
    {
        const nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
        if(j.is_discarded() || !j.is_object())
            return;

        using ExportSettingsIO::Read;
        String theme = LightTheme ? "Light" : "Dark";
        Read(j, "Theme", theme);
        LightTheme = theme == "Light";
        Read(j, "ShowAxes", ShowAxes);

        Viewports.clear();
        if(const auto it = j.find("Viewports"); it != j.end() && it->is_array())
        {
            for(const nlohmann::json& v : *it)
            {
                if(!v.is_object())
                    continue;

                ViewportSettings viewport;
                String type;
                Read(v, "Type", type);
                viewport.Type = type == "Game" ? VIEWPORT_TYPE_GAME : VIEWPORT_TYPE_SCENE;
                Read(v, "Index", viewport.Index);
                Read(v, "AspectMode", viewport.AspectMode);
                ReadCamera(v, viewport);

                viewport.Index = glm::clamp(viewport.Index, 1u, 64u);
                viewport.AspectMode = glm::clamp(viewport.AspectMode, 0, 4);
                const bool duplicate = std::any_of(Viewports.begin(), Viewports.end(), [&](const ViewportSettings& other) { return other.Type == viewport.Type && other.Index == viewport.Index; });
                if(!duplicate)
                    Viewports.push_back(viewport);
            }
        }
        else if(j.contains("HasCameraView") || j.contains("AspectMode"))
        {
            // Files from the single viewport era: its camera becomes the Scene view's, its aspect the Game view's
            ViewportSettings sceneView;
            sceneView.Type = VIEWPORT_TYPE_SCENE;
            ReadCamera(j, sceneView);

            ViewportSettings gameView;
            gameView.Type = VIEWPORT_TYPE_GAME;
            Read(j, "AspectMode", gameView.AspectMode);
            gameView.AspectMode = glm::clamp(gameView.AspectMode, 0, 4);

            Viewports = { sceneView, gameView };
        }

        Read(j, "GizmoOperation", GizmoOperation);
        Read(j, "GizmoWorldSpace", GizmoWorldSpace);
        Read(j, "SnapEnabled", SnapEnabled);
        Read(j, "SnapTranslate", SnapTranslate);
        Read(j, "SnapRotate", SnapRotate);
        Read(j, "SnapScale", SnapScale);

        if(const auto it = j.find("ContentBrowser"); it != j.end())
        {
            const nlohmann::json& browser = *it;
            Read(browser, "ThumbnailSize", ContentBrowser.ThumbnailSize);
            Read(browser, "ListView", ContentBrowser.ListView);
            Read(browser, "SortField", ContentBrowser.SortField);
            Read(browser, "SortDescending", ContentBrowser.SortDescending);
            Read(browser, "FolderTreeWidth", ContentBrowser.FolderTreeWidth);
            Read(browser, "DrawerHeight", ContentBrowser.DrawerHeight);
            Read(browser, "ShowUnimported", ContentBrowser.ShowUnimported);
            Read(browser, "SearchAllFolders", ContentBrowser.SearchAllFolders);
            Read(browser, "HiddenTypes", ContentBrowser.HiddenTypes);
            Read(browser, "LastDirectory", ContentBrowser.LastDirectory);
            Read(browser, "Favorites", ContentBrowser.Favorites);
        }

        if(const auto it = j.find("ScriptEditor"); it != j.end())
        {
            const nlohmann::json& scripts = *it;
            Vector<uint64_t> openScripts;
            Read(scripts, "OpenScripts", openScripts);
            ScriptEditor.OpenScripts.clear();
            for(uint64_t id : openScripts)
                ScriptEditor.OpenScripts.push_back(UUID(id));
            uint64_t activeScript = ScriptEditor.ActiveScript.Get();
            Read(scripts, "ActiveScript", activeScript);
            ScriptEditor.ActiveScript = UUID(activeScript);
            Read(scripts, "FontSize", ScriptEditor.FontSize);
            Read(scripts, "LineSpacing", ScriptEditor.LineSpacing);
            Read(scripts, "TabSize", ScriptEditor.TabSize);
            Read(scripts, "InsertSpaces", ScriptEditor.InsertSpaces);
            Read(scripts, "AutoIndent", ScriptEditor.AutoIndent);
            Read(scripts, "AutoClosePairs", ScriptEditor.AutoClosePairs);
            Read(scripts, "MatchBrackets", ScriptEditor.MatchBrackets);
            Read(scripts, "LineNumbers", ScriptEditor.LineNumbers);
            Read(scripts, "HighlightCurrentLine", ScriptEditor.HighlightCurrentLine);
            Read(scripts, "IndentGuides", ScriptEditor.IndentGuides);
            Read(scripts, "HighlightReferences", ScriptEditor.HighlightReferences);
            Read(scripts, "EngineCallbackHints", ScriptEditor.EngineCallbackHints);
            Read(scripts, "AutoCompletion", ScriptEditor.AutoCompletion);
            Read(scripts, "InsertParentheses", ScriptEditor.InsertParentheses);
            Read(scripts, "ParameterInfo", ScriptEditor.ParameterInfo);
            Read(scripts, "QuickInfo", ScriptEditor.QuickInfo);
            Read(scripts, "WordWrap", ScriptEditor.WordWrap);
            Read(scripts, "MiniMap", ScriptEditor.MiniMap);
            Read(scripts, "ShowWhitespace", ScriptEditor.ShowWhitespace);
        }

        if(const auto it = j.find("OpenPanels"); it != j.end() && it->is_array())
        {
            OpenPanels.clear();
            for(const nlohmann::json& name : *it)
                if(name.is_string())
                    OpenPanels.push_back(name.get<String>());
            HasOpenPanels = true;
        }

        SceneVisibility.clear();
        if(const auto it = j.find("SceneVisibility"); it != j.end() && it->is_object())
        {
            for(const auto& [key, entry] : it->items())
            {
                uint64_t sceneID = 0;
                if(std::from_chars(key.data(), key.data() + key.size(), sceneID).ec != std::errc() || !entry.is_object())
                    continue;

                Vector<uint64_t> hidden, locked;
                Read(entry, "Hidden", hidden);
                Read(entry, "Locked", locked);
                if(hidden.empty() && locked.empty())
                    continue;

                SceneVisibilitySettings& state = SceneVisibility[UUID(sceneID)];
                for(uint64_t id : hidden)
                    state.Hidden.push_back(UUID(id));
                for(uint64_t id : locked)
                    state.Locked.push_back(UUID(id));
            }
        }

        uint64_t lastScene = LastScene.Get();
        Read(j, "LastScene", lastScene);
        LastScene = UUID(lastScene);
        Read(j, "FrameCap", FrameCap);
        Read(j, "RecoveryMinutes", RecoveryMinutes);

        // Hand edited files must not break the editor
        SnapTranslate = glm::max(SnapTranslate, 0.001f);
        SnapRotate = glm::max(SnapRotate, 0.01f);
        SnapScale = glm::max(SnapScale, 0.001f);
        FrameCap = glm::clamp(FrameCap, 0.0f, 1000.0f);
        RecoveryMinutes = glm::clamp(RecoveryMinutes, 0, MAX_RECOVERY_MINUTES);
        ContentBrowser.ThumbnailSize = glm::clamp(ContentBrowser.ThumbnailSize, 48.0f, 256.0f);
        ContentBrowser.SortField = glm::clamp(ContentBrowser.SortField, 0, 3);
        ContentBrowser.FolderTreeWidth = glm::clamp(ContentBrowser.FolderTreeWidth, 120.0f, 800.0f);
        ContentBrowser.DrawerHeight = glm::clamp(ContentBrowser.DrawerHeight, 0.2f, 0.9f);
        ScriptEditor.FontSize = glm::clamp(ScriptEditor.FontSize, 8.0f, 40.0f);
        ScriptEditor.LineSpacing = glm::clamp(ScriptEditor.LineSpacing, 1.0f, 2.0f);
        ScriptEditor.TabSize = glm::clamp(ScriptEditor.TabSize, 1, 8);
    }

    void EditorSettingsStore::Load(const Path& projectDir, EditorSettings& outSettings)
    {
        outSettings = {};
        mProjectDir = projectDir;
        mLastSaved.clear();

        String text;
        if(Filesystem::Exists(projectDir / EditorSettings::FILE_NAME) && Filesystem::ReadTextFile(projectDir / EditorSettings::FILE_NAME, text))
        {
            outSettings.FromString(text);
            mLastSaved = std::move(text); // The file as it is: older formats get rewritten once, by the first save
        }
    }

    void EditorSettingsStore::Save(const EditorSettings& settings)
    {
        if(mProjectDir.empty())
            return;

        String text = settings.ToString();
        if(text == mLastSaved)
            return; // Don't touch the file (or its VCS status) when nothing changed

        if(Filesystem::WriteTextFile(mProjectDir / EditorSettings::FILE_NAME, text))
            mLastSaved = std::move(text);
        else
            Log<Severity::Warn>("[Editor] Could not write {}", (mProjectDir / EditorSettings::FILE_NAME).string());
    }

} // namespace Surge
