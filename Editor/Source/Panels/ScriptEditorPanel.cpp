// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Panels/ScriptEditorPanel.hpp"
#include "Panels/ContentBrowserPanel.hpp"
#include "Scripting/ScriptLanguage.hpp"
#include "Asset/AssetDatabase.hpp"
#include "StatusBar/EditorStatusBar.hpp"
#include "Utility/EditorUI.hpp"
#include "Editor.hpp"

#include "Surge/Core/Core.hpp"
#include "Surge/ECS/Scene.hpp"
#include "Surge/ECS/Components/Components.hpp"
#include "Surge/ECS/Components/ScriptComponent.hpp"

#include <TextEditor.h>
#include <imgui_internal.h>
#include <imgui_stdlib.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>

namespace Surge
{
    namespace
    {
        namespace Colors = EditorUI::Colors;
        using EditorUI::ToU32;
        using EditorUI::WithAlpha;
        using LuaSymbols::Symbol;
        using LuaSymbols::SymbolKind;

        constexpr const char* WINDOW_NAME = "Script Editor"; // PanelCodeToString, imgui.ini docking keys on it
        constexpr const char* CLOSE_PROMPT_NAME = "Unsaved Script###ScriptClosePrompt";
        constexpr const char* QUICK_OPEN_NAME = "##ScriptQuickOpen";
        constexpr const char* METHOD_LIST_NAME = "##ScriptMethodList";
        constexpr const char* UTF8_BOM = "\xEF\xBB\xBF";
        constexpr int SYNTAX_CHECK_DELAY_MS = 300; // After the last keystroke
        constexpr double DISK_POLL_INTERVAL = 1.0;  // Seconds
        constexpr float MIN_FONT_SIZE = 8.0f;
        constexpr float MAX_FONT_SIZE = 40.0f;
        constexpr float DEFAULT_FONT_SIZE = 16.0f;
        constexpr double SETTINGS_SAVE_DELAY = 1.0; // Seconds after the last change
        constexpr float BASE_LINE_SPACING = 1.15f;  // Room between lines at 1x, the Line Spacing option scales it (the editor caps the result at 2)
        constexpr const char* CALLBACK_HINT_TEXT = "Called by SurgeEngine";
        constexpr ImVec2 TAB_EXTRA_PADDING = { 4.0f, 3.0f }; // Over the style's frame padding: file tabs a little taller and wider

        // What ScriptEngine looks up by name (ScriptEngine.cpp, GetCallback), and when it runs
        struct EngineCallback
        {
            const char* Name;
            const char* When;
        };
        constexpr EngineCallback ENGINE_CALLBACKS[] = {
            { "OnCreate", "Once, the frame the script starts (every script of the scene is instantiated first, GetScript works here)" },
            { "OnEnable", "After OnCreate, and whenever the script is enabled again" },
            { "OnDisable", "When the script is disabled, and before OnDestroy" },
            { "OnFixedUpdate", "Before every physics step (the project's fixed rate, 60 Hz by default): forces go here" },
            { "OnUpdate", "Every frame, after the physics steps and contact events" },
            { "OnLateUpdate", "Every frame, after every OnUpdate and the UI canvases: cameras, follow logic" },
            { "OnDestroy", "The entity is destroyed, the scene unloads or Play stops" },
            { "OnCollisionEnter", "A physics contact with another body begins, after the fixed steps (hit: Point, Normal toward this entity, Speed)" },
            { "OnCollisionExit", "A physics contact ends ('other' may be destroyed already: check other:IsValid())" },
            { "OnTriggerEnter", "A contact with a sensor (IsSensor) begins" },
            { "OnTriggerExit", "A sensor contact ends ('other' may be destroyed already: check other:IsValid())" },
            { "OnControllerHit", "A Character Controller touched something while moving: runs on the character and on what it touched" },
            { "OnJointBreak", "One of this entity's joints broke (BreakForce/BreakTorque or Joint:Break()), after the fixed steps" },
            { "OnAnimationEvent", "The playing clip passed an event (Animator > Events), on this entity's Animator or a child's: before the next OnUpdate" },
        };
        // NO_NAV: every window here takes ImGuiWindowFlags_NoNavInputs. The keys are handled by hand (the text editor, the search lists'
        // arrows/Enter, Alt+G/M), ImGui's keyboard navigation would move its own focus (blue rectangles) away from the filter box on
        // Up/Down and toggle its menu layer on a lone Alt. Focus requests (SetKeyboardFocusHere) still work with the flag

        Editor* GetEditor() { return static_cast<Editor*>(Core::GetClient()); }

        String FileName(const String& path) { return Path(path).filename().string(); }

        String ToLower(String text)
        {
            std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return text;
        }

        int CodePointCount(const String& text)
        {
            return static_cast<int>(std::count_if(text.begin(), text.end(), [](char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; }));
        }

        // Lua string literal (entity names may hold quotes or backslashes)
        String Quote(const String& text)
        {
            String result = "\"";
            for(char c : text)
            {
                if(c == '"' || c == '\\')
                    result.push_back('\\');
                result.push_back(c);
            }
            result.push_back('"');
            return result;
        }

        // Entity a script refers to: itself (the 'entity' every callback gets) when it runs this script, otherwise found by name
        String EntityExpression(Entity entity, AssetID scriptID)
        {
            if(const ScriptComponent* scripts = entity.TryGetComponent<ScriptComponent>())
            {
                for(const ScriptEntry& entry : scripts->Scripts)
                {
                    if(entry.ScriptAsset && entry.ScriptAsset->GetID() == scriptID)
                        return "entity";
                }
            }
            const NameComponent* name = entity.TryGetComponent<NameComponent>();
            return std::format("Scene.FindEntity({})", Quote(name ? name->Name : String("Entity")));
        }

    } // namespace

    bool ScriptEditorPanel::Document::IsDirty() const
    {
        return Editor->GetUndoIndex() != SavedUndoIndex;
    }

    ScriptEditorPanel::ScriptEditorPanel() = default;
    ScriptEditorPanel::~ScriptEditorPanel() = default;

    void ScriptEditorPanel::Shutdown()
    {
        mDocuments.clear();
        if(mNavWindowingSaved)
        {
            ImGuiContext& context = *ImGui::GetCurrentContext();
            context.ConfigNavWindowingKeyNext = mNavWindowingNext;
            context.ConfigNavWindowingKeyPrev = mNavWindowingPrev;
        }
    }

    ScriptEditorSettings& ScriptEditorPanel::Settings() const
    {
        return GetEditor()->GetSettings().ScriptEditor;
    }

    void ScriptEditorPanel::StoreTabs() const
    {
        ScriptEditorSettings& settings = Settings();
        settings.OpenScripts.clear();
        for(const Scope<Document>& document : mDocuments)
        {
            if(!document->External)
                settings.OpenScripts.push_back(document->ID);
        }
        const Document* active = GetActiveDocument();
        settings.ActiveScript = active && !active->External ? mActiveID : AssetID(UUID::INVALID);
        MarkSettingsChanged();
    }

    void ScriptEditorPanel::MarkSettingsChanged() const
    {
        mSaveSettingsAt = ImGui::GetTime() + SETTINGS_SAVE_DELAY;
    }

    ScriptEditorPanel::Document* ScriptEditorPanel::FindDocument(AssetID id) const
    {
        for(const Scope<Document>& document : mDocuments)
        {
            if(document->ID == id)
                return document.get();
        }
        return nullptr;
    }

    //////////////////////////////////////////////////////////////////////////
    // Documents
    //////////////////////////////////////////////////////////////////////////

    Scope<ScriptEditorPanel::Document> ScriptEditorPanel::CreateDocument(AssetID id, const String& displayPath, const Path& absolutePath) const
    {
        Scope<Document> document = CreateScope<Document>();
        document->ID = id;
        document->RelativePath = displayPath;
        document->AbsolutePath = absolutePath;
        document->Editor = CreateScope<TextEditor>();

        TextEditor& editor = *document->Editor;
        editor.SetLanguage(ScriptLanguage::GetLua());
        editor.SetPalette(ScriptLanguage::GetPalette(EditorUI::GetTheme()));
        editor.SetShowScrollbarMiniMapEnabled(true); // The rest follows the project's ScriptEditorSettings (DrawDocument)
        editor.SetFindReplaceFont(EditorUI::RegularFont(), ImGui::GetStyle().FontSizeBase); // SURGE patch: the Editor's UI font, not the code font

        // Visual Assist keys: Alt+Up/Down go to the previous/next function (HandleShortcuts), moving lines goes to Alt+Shift+Up/Down,
        // Alt+] / Alt+[ grow/shrink the selection like Alt+Shift+Right/Left
        TextEditor::KeyMappings keys = editor.GetKeyMappings();
        keys.deleteMapping(ImGuiMod_Alt | ImGuiKey_UpArrow);
        keys.deleteMapping(ImGuiMod_Alt | ImGuiKey_DownArrow);
        keys.insertMapping(ImGuiMod_Alt | ImGuiMod_Shift | ImGuiKey_UpArrow, false, TextEditor::Function::moveUpLines);
        keys.insertMapping(ImGuiMod_Alt | ImGuiMod_Shift | ImGuiKey_DownArrow, false, TextEditor::Function::moveDownLines);
        keys.insertMapping(ImGuiMod_Alt | ImGuiKey_RightBracket, false, TextEditor::Function::growSelections);
        keys.insertMapping(ImGuiMod_Alt | ImGuiKey_LeftBracket, false, TextEditor::Function::shrinkSelections);
        keys.deleteMapping(ImGuiMod_Ctrl | ImGuiKey_Space); // The library's autocomplete trigger: Ctrl+Space opens ours (HandleCompletionKeys)
        keys.deleteMapping(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_F); // Ctrl+Shift+F is Find in Files (Visual Studio), a cursor at every match is Alt+Enter (VS Code)
        keys.insertMapping(ImGuiMod_Alt | ImGuiKey_Enter, false, TextEditor::Function::findAll);
        editor.SetKeyMappings(keys);

        Document* raw = document.get(); // Documents are never moved, the callback can keep it
        editor.SetChangeCallback([raw]() { raw->SyntaxCheckPending = true; }, SYNTAX_CHECK_DELAY_MS);
        editor.SetTransactionCallback([raw](const TextEditor::Changes&) { raw->TextVersion++; }); // Every change, undo and redo included
        return document;
    }

    void ScriptEditorPanel::OpenScript(AssetID id, int line, bool focus)
    {
        Document* document = FindDocument(id);
        if(!document)
        {
            const AssetMetadata& metadata = Core::GetAssetManager()->GetMetadata(id);
            if(!metadata.IsValid() || metadata.Type != AssetType::SCRIPT)
            {
                Log<Severity::Warn>("[ScriptEditor] AssetID {} is not a registered script", id.Get());
                return;
            }

            Scope<Document> created = CreateDocument(id, metadata.RelativePath, AssetDatabase::Get().GetAbsolutePath(metadata.RelativePath));
            if(!LoadDocument(*created, false))
            {
                EditorStatusBar::Get().Notify(Severity::Error, std::format("Could not read {}", metadata.RelativePath));
                return;
            }
            document = created.get();
            mDocuments.push_back(std::move(created));
        }

        if(line > 0)
            document->Editor->SetCursor(TextEditor::DocPos(static_cast<size_t>(line - 1), 0));
        ActivateDocument(id, focus);
    }

    void ScriptEditorPanel::ActivateDocument(AssetID id, bool focus)
    {
        Document* document = FindDocument(id);
        if(!document)
            return;

        if(focus)
        {
            document->Editor->SetFocus();
            mFocusWindow = true;
        }
        mSelectRequest = id;
        mActiveID = id;
        TouchMru(id);
        GetEditor()->GetPanelManager().GetAllPanels()[PanelCode::ScriptEditor].Show = true;
        StoreTabs();
    }

    void ScriptEditorPanel::TouchMru(AssetID id)
    {
        std::erase(mMru, id);
        mMru.insert(mMru.begin(), id);
    }

    bool ScriptEditorPanel::LoadDocument(Document& document, bool keepCursor)
    {
        Vector<uint8_t> bytes;
        if(!Filesystem::ReadBinaryFile(document.AbsolutePath, bytes))
            return false;

        String text(bytes.begin(), bytes.end());
        document.BOM = text.starts_with(UTF8_BOM);
        if(document.BOM)
            text.erase(0, 3);
        document.CRLF = text.find("\r\n") != String::npos;
        std::erase(text, '\r');

        const TextEditor::DocPos cursor = document.Editor->GetMainCursorPosition();
        document.Editor->SetText(text); // No undo step, no change callback
        if(keepCursor)
            document.Editor->SetCursor(cursor);

        document.SavedUndoIndex = document.Editor->GetUndoIndex();
        document.DiskModTime = AssetDatabase::GetFileModTime(document.AbsolutePath);
        document.ChangedOnDisk = false;
        document.Missing = false;
        document.SyntaxCheckPending = !document.External;
        document.HighlightKey.clear(); // SetText dropped the squiggles
        document.TextVersion++;        // SetText calls no callback
        return true;
    }

    String ScriptEditorPanel::GetSourceText(const Document& document) const
    {
        String text = document.Editor->GetText();
        if(document.CRLF)
        {
            String converted;
            converted.reserve(text.size() + text.size() / 32);
            for(char c : text)
            {
                if(c == '\n')
                    converted.push_back('\r');
                converted.push_back(c);
            }
            text = std::move(converted);
        }
        if(document.BOM)
            text.insert(0, UTF8_BOM);
        return text;
    }

    bool ScriptEditorPanel::SaveDocument(Document& document)
    {
        if(document.External)
            return false;
        if(document.Missing)
        {
            EditorStatusBar::Get().Notify(Severity::Error, std::format("{} is no longer in the project, it can't be saved", document.RelativePath));
            return false;
        }

        if(!AssetDatabase::Get().SaveScriptSource(document.ID, GetSourceText(document)))
        {
            EditorStatusBar::Get().Notify(Severity::Error, std::format("Failed to save {}, see the Console", document.RelativePath));
            return false;
        }

        document.SavedUndoIndex = document.Editor->GetUndoIndex();
        document.DiskModTime = AssetDatabase::GetFileModTime(document.AbsolutePath);
        document.ChangedOnDisk = false;

        const String message = GetEditor()->IsPlaying() ? std::format("Saved {}, it runs the next time Play starts", FileName(document.RelativePath))
                                                        : std::format("Saved {}", FileName(document.RelativePath));
        EditorStatusBar::Get().Notify(document.ErrorLine ? Severity::Warn : Severity::Info, document.ErrorLine ? message + " (it has a syntax error)" : message, 3.0f);
        return true;
    }

    void ScriptEditorPanel::SaveAll()
    {
        for(const Scope<Document>& document : mDocuments)
        {
            if(document->IsDirty())
                SaveDocument(*document);
        }
    }

    size_t ScriptEditorPanel::GetUnsavedCount() const
    {
        return static_cast<size_t>(std::count_if(mDocuments.begin(), mDocuments.end(), [](const Scope<Document>& document) { return document->IsDirty(); }));
    }

    void ScriptEditorPanel::CollectUnsaved(Vector<UnsavedDocument>& out)
    {
        for(const Scope<Document>& document : mDocuments)
        {
            if(document->External || !document->IsDirty())
                continue;

            // By ID: the tab may be closed before the question is answered
            const AssetID id = document->ID;
            out.push_back({ .Kind = "Script",
                            .RelativePath = document->RelativePath,
                            .Revision = document->TextVersion,
                            .Save = [this, id]() {
                                Document* script = FindDocument(id);
                                return script && SaveDocument(*script);
                            },
                            .GetSourceText = [this, id]() {
                                const Document* script = FindDocument(id);
                                return script ? GetSourceText(*script) : String();
                            } });
        }
    }

    void ScriptEditorPanel::RequestClose(AssetID id)
    {
        Document* document = FindDocument(id);
        if(!document)
            return;

        if(!document->IsDirty())
        {
            CloseDocument(id);
            return;
        }
        if(std::find(mCloseQueue.begin(), mCloseQueue.end(), id) == mCloseQueue.end())
            mCloseQueue.push_back(id);
        mOpenClosePrompt = true;
    }

    void ScriptEditorPanel::CloseDocument(AssetID id)
    {
        std::erase_if(mDocuments, [id](const Scope<Document>& document) { return document->ID == id; });
        std::erase(mMru, id);
        if(mSnippet.Document == id)
            mSnippet = {};
        if(mCompletion.Document == id)
            CloseCompletion();
        if(mParameterInfo.Document == id)
            mParameterInfo.Visible = false;
        if(mQuickInfo.Document == id)
            mQuickInfo = {};
        if(mActiveID == id)
        {
            mActiveID = mMru.empty() ? AssetID(UUID::INVALID) : mMru.front(); // The tab used before it, like Visual Studio
            mSelectRequest = mActiveID;
        }
        StoreTabs();
    }

    void ScriptEditorPanel::CloseAll()
    {
        mDocuments.clear();
        mMru.clear();
        mCloseQueue.clear();
        mActiveID = UUID::INVALID;
        mSelectRequest = UUID::INVALID;
        mSwitcherOpen = false;
        mBackStack.clear();
        mForwardStack.clear();
        mSnippet = {};
        mIndex.Clear();
        CloseCompletion();
        mParameterInfo.Visible = false;
        mQuickInfo = {};
        mModuleCache.clear();
    }

    void ScriptEditorPanel::OnProjectSettingsLoaded()
    {
        CloseAll();
        const ScriptEditorSettings settings = Settings(); // OpenScript rewrites them
        for(const UUID& id : settings.OpenScripts)
        {
            const AssetMetadata& metadata = Core::GetAssetManager()->GetMetadata(id);
            if(metadata.IsValid() && metadata.Type == AssetType::SCRIPT)
                OpenScript(id, 0, false); // Restored tabs don't steal the focus
        }
        if(FindDocument(settings.ActiveScript))
            ActivateDocument(settings.ActiveScript, false);

        GetEditor()->GetPanelManager().GetAllPanels()[PanelCode::ScriptEditor].Show = !mDocuments.empty();
        StoreTabs();
    }

    void ScriptEditorPanel::CheckSyntax(Document& document)
    {
        document.SyntaxCheckPending = false;
        document.ErrorLine = 0;
        document.Error.clear();
        if(document.External)
            return;

        // Compile only, nothing runs. Same chunk name as the ScriptCooker: messages read like the runtime's
        const String source = document.Editor->GetText();
        int errorLine = 0;
        if(!ScriptChecker::CheckSyntax(source, "@" + document.RelativePath, errorLine, document.Error))
            document.ErrorLine = errorLine;

        TextEditor& editor = *document.Editor;
        editor.ClearSquiggles(SYNTAX_SQUIGGLE); // The reference highlight stays
        editor.ClearMarkers();
        if(!document.ErrorLine)
            return;

        const size_t line = std::min(static_cast<size_t>(document.ErrorLine - 1), editor.GetLineCount() - 1);
        const std::vector<ImWchar> glyphs = editor.GetLineCodePoints(line);
        size_t first = 0;
        while(first < glyphs.size() && (glyphs[first] == ' ' || glyphs[first] == '\t'))
            first++;
        const size_t last = std::max(glyphs.size(), first + 1);
        editor.AddSquiggle(TextEditor::DocPos(line, first), TextEditor::DocPos(line, last), SYNTAX_SQUIGGLE, ToU32(Colors::Error), document.Error);
        editor.AddMarker(line, ToU32(WithAlpha(Colors::Error, 0.35f)), ToU32(WithAlpha(Colors::Error, 0.08f)), "", "");
    }

    void ScriptEditorPanel::PollDisk(Document& document)
    {
        // Renamed/moved in the Content Browser: the registry has the new path. Unregistered or deleted: keep the text, saving is off
        if(!document.External)
        {
            const AssetMetadata& metadata = Core::GetAssetManager()->GetMetadata(document.ID);
            if(!metadata.IsValid())
            {
                document.Missing = true;
                return;
            }
            if(metadata.RelativePath != document.RelativePath)
            {
                document.RelativePath = metadata.RelativePath;
                document.AbsolutePath = AssetDatabase::Get().GetAbsolutePath(metadata.RelativePath);
                document.SyntaxCheckPending = true;
                StoreTabs();
            }
        }

        const uint64_t modTime = AssetDatabase::GetFileModTime(document.AbsolutePath);
        document.Missing = modTime == 0;
        if(document.Missing || modTime == document.DiskModTime)
            return;

        if(document.IsDirty())
            document.ChangedOnDisk = true; // The banner asks, the time is only taken over by Reload/Keep
        else
            LoadDocument(document, true);
    }

    String ScriptEditorPanel::BuildDropText(const Document& document, const ImGuiPayload& payload, bool insideString) const
    {
        Scene* scene = GetEditor()->GetContextScene();
        if(payload.IsDataType(CONTENT_BROWSER_PAYLOAD))
        {
            const AssetMetadata& metadata = Core::GetAssetManager()->GetMetadata(*static_cast<const AssetID*>(payload.Data));
            if(!metadata.IsValid())
                return {};
            if(insideString)
                return metadata.RelativePath;
            if(metadata.Type == AssetType::SCRIPT) // require() takes the path without .lua
                return std::format("require({})", Quote((Path(metadata.RelativePath).parent_path() / Path(metadata.RelativePath).stem()).generic_string()));
            return Quote(metadata.RelativePath);
        }

        if(payload.IsDataType(IMGUI_ENTITY_PAYLOAD) && scene)
        {
            Entity entity(*static_cast<const entt::entity*>(payload.Data), scene);
            if(!entity)
                return {};
            if(insideString)
                return entity.TryGetComponent<NameComponent>() ? entity.GetComponent<NameComponent>().Name : String();
            return EntityExpression(entity, document.ID);
        }

        if(payload.IsDataType(IMGUI_COMPONENT_PAYLOAD) && scene)
        {
            const EditorUI::ComponentPayload& component = *static_cast<const EditorUI::ComponentPayload*>(payload.Data);
            Entity entity(static_cast<entt::entity>(component.Entity), scene);
            if(!entity)
                return {};
            return std::format("{}.{}", EntityExpression(entity, document.ID), component.LuaAccessor);
        }
        return {};
    }

    void ScriptEditorPanel::SetFontSize(float size)
    {
        const float clamped = std::clamp(std::round(size), MIN_FONT_SIZE, MAX_FONT_SIZE);
        if(clamped == Settings().FontSize)
            return;
        Settings().FontSize = clamped;
        MarkSettingsChanged();
    }

    //////////////////////////////////////////////////////////////////////////
    // Navigation
    //////////////////////////////////////////////////////////////////////////

    void ScriptEditorPanel::NavigateTo(Document& document, int line, int column, int length)
    {
        TextEditor& editor = *document.Editor;
        const TextEditor::DocPos start(static_cast<size_t>(std::max(line, 0)), static_cast<size_t>(std::max(column, 0)));
        editor.SetCursor(start);
        if(length > 0)
            editor.SelectRegion(start, TextEditor::DocPos(start.line, start.index + static_cast<size_t>(length)));
        editor.ScrollToLine(start.line, TextEditor::Scroll::alignMiddle); // Centered, like Visual Assist
        editor.SetFocus();
        mFocusWindow = true;
    }

    AssetID ScriptEditorPanel::FindScriptByModule(const String& module) const
    {
        String path = module;
        if(path.ends_with(".lua"))
            path.resize(path.size() - 4);
        std::replace(path.begin(), path.end(), '.', '/');

        AssetManager* assetManager = Core::GetAssetManager();
        const AssetID exact = assetManager->GetIDFromPath(path + ".lua");
        if(exact.IsValid() && assetManager->GetMetadata(exact).Type == AssetType::SCRIPT)
            return exact;

        // A unique file name is found anywhere, like require() does
        const String stem = Path(path).filename().string();
        AssetID match = UUID::INVALID;
        int count = 0;
        for(const auto& [id, metadata] : assetManager->GetRegistryMap())
        {
            if(metadata.Type == AssetType::SCRIPT && Path(metadata.RelativePath).stem().string() == stem)
            {
                match = id;
                count++;
            }
        }
        return count == 1 ? match : AssetID(UUID::INVALID);
    }

    ScriptEditorPanel::Document* ScriptEditorPanel::OpenApiDocument()
    {
        const AssetID id = UUID(API_DOCUMENT_ID);
        Document* document = FindDocument(id);
        if(!document)
        {
            Scope<Document> created = CreateDocument(id, FileName(ScriptLanguage::SURGE_API_PATH), Path(ScriptLanguage::SURGE_API_PATH));
            created->External = true;
            created->Editor->SetReadOnlyEnabled(true);
            if(!LoadDocument(*created, false))
            {
                EditorStatusBar::Get().Notify(Severity::Error, std::format("Could not read {}", ScriptLanguage::SURGE_API_PATH));
                return nullptr;
            }
            document = created.get();
            mDocuments.push_back(std::move(created));
        }
        ActivateDocument(id, true);
        return document;
    }

    //////////////////////////////////////////////////////////////////////////
    // Panel
    //////////////////////////////////////////////////////////////////////////

    void ScriptEditorPanel::Render(bool* show)
    {
        mOwnsShortcuts = false;

        // Theme switches restyle every open document
        const int theme = static_cast<int>(EditorUI::GetTheme());
        if(theme != mPaletteTheme)
        {
            mPaletteTheme = theme;
            const TextEditor::Palette palette = ScriptLanguage::GetPalette(EditorUI::GetTheme());
            for(const Scope<Document>& document : mDocuments)
                document->Editor->SetPalette(palette);
        }

        // Writes nothing when the file already has these settings (EditorSettingsStore compares)
        if(mSaveSettingsAt >= 0.0 && ImGui::GetTime() >= mSaveSettingsAt)
        {
            mSaveSettingsAt = -1.0;
            GetEditor()->SaveSettings();
        }

        // Hidden tabs too: a hidden panel still owns the buffers
        if(ImGui::GetTime() >= mNextDiskPoll)
        {
            mNextDiskPoll = ImGui::GetTime() + DISK_POLL_INTERVAL;
            for(const Scope<Document>& document : mDocuments)
                PollDisk(*document);
        }

        bool hovered = false;
        bool focused = false;
        mWindowCenter = ImGui::GetMainViewport()->GetCenter();
        if(*show)
        {
            // A focus request brings the host to front too (documents docked in it show with it); the document window takes the focus afterwards
            if(mFocusWindow)
            {
                ImGui::SetNextWindowFocus();
                if(mDocuments.empty())
                    mFocusWindow = false;
            }

            // The host: the empty state, or the DockSpace the document windows dock into
            ImGui::SetNextWindowSize(ImVec2(900.0f, 640.0f), ImGuiCond_FirstUseEver);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, mDocuments.empty() ? ImVec2(4.0f, 4.0f) : ImVec2(0.0f, 0.0f));
            const bool open = ImGui::Begin(WINDOW_NAME, show, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoNavInputs); // See NO_NAV
            ImGui::PopStyleVar();
            if(open)
            {
                focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
                hovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows);
                mWindowCenter = ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowWidth() * 0.5f, ImGui::GetWindowPos().y + ImGui::GetWindowHeight() * 0.5f);
                if(mDocuments.empty())
                    DrawEmptyState();
                else
                    DrawDocumentHost();
            }
            else if(mDocumentDockID != 0)
                ImGui::DockSpace(mDocumentDockID, ImVec2(0.0f, 0.0f), ImGuiDockNodeFlags_KeepAliveOnly); // Hidden behind another tab: its documents stay docked
            ImGui::End();

            if(!mDocuments.empty())
            {
                bool documentFocused = false;
                bool documentHovered = false;
                DrawDocumentWindows(documentFocused, documentHovered);
                focused = focused || documentFocused;
                hovered = hovered || documentHovered;
            }
            mOwnsShortcuts = focused && !mDocuments.empty();
            if(focused && !mSwitcherOpen)
                HandleShortcuts();
        }

        HandleZoom(hovered && !mDocuments.empty());
        UpdateTabSwitcher(focused);
        UpdateNavWindowingKeys();
        DrawQuickOpen();
        DrawMethodList();
        DrawToolPopups();
        DrawClosePrompt();
    }

    void ScriptEditorPanel::DrawEmptyState()
    {
        ImGui::Dummy(ImVec2(0.0f, 10.0f));
        {
            EditorUI::ScopedBoldFont bold(20.0f);
            EditorUI::TextCentered("No script open");
        }
        ImGui::Dummy(ImVec2(0.0f, 6.0f));
        ImGui::PushStyleColor(ImGuiCol_Text, Colors::TextMuted);
        ImGui::TextWrapped("Double click a script in the Content Browser, drop one here or press Alt+Shift+O.");
        ImGui::PopStyleColor();
        ImGui::Dummy(ImVec2(0.0f, 6.0f));

        {
            EditorUI::ScopedBoldFont bold;
            if(ImGui::Button("OPEN SCRIPT", ImVec2(-FLT_MIN, 40.0f)))
                OpenQuickOpen();
            if(ImGui::Button("SHORTCUTS AND SNIPPETS (F2)", ImVec2(-FLT_MIN, 32.0f)))
                mOpenHelp = true;
        }

        // The whole panel takes script drops
        ImGuiWindow* window = ImGui::GetCurrentWindow();
        if(ImGui::BeginDragDropTargetCustom(window->InnerRect, window->ID))
        {
            if(const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(CONTENT_BROWSER_PAYLOAD, ImGuiDragDropFlags_AcceptBeforeDelivery))
            {
                const AssetID id = *static_cast<const AssetID*>(payload->Data);
                if(payload->IsDelivery() && Core::GetAssetManager()->GetMetadata(id).Type == AssetType::SCRIPT)
                    OpenScript(id);
            }
            ImGui::EndDragDropTarget();
        }
    }

    void ScriptEditorPanel::DrawDocumentHost()
    {
        // The dock nodes in here draw their tab bars inside DockSpace(): these colors and the taller tabs apply to them. The selected tab merges
        // into the text (code background) under an accent overline, the strip behind the tabs is darker than the code
        const EditorUI::Colors::Code::Palette& code = EditorUI::GetTheme() == EditorUI::Theme::LIGHT ? Colors::Code::Light : Colors::Code::Dark;
        ImGui::PushStyleColor(ImGuiCol_TabSelected, code.Background);
        ImGui::PushStyleColor(ImGuiCol_TabDimmedSelected, code.Background);
        ImGui::PushStyleColor(ImGuiCol_TabSelectedOverline, Colors::Accent);
        ImGui::PushStyleColor(ImGuiCol_TabDimmedSelectedOverline, Colors::AccentMuted);
        ImGui::PushStyleColor(ImGuiCol_TitleBg, code.TabStrip);
        ImGui::PushStyleColor(ImGuiCol_TitleBgActive, code.TabStrip);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ImGui::GetStyle().FramePadding.x + TAB_EXTRA_PADDING.x, ImGui::GetStyle().FramePadding.y + TAB_EXTRA_PADDING.y));
        mDocumentDockID = ImGui::GetID("##ScriptDocuments");
        ImGui::DockSpace(mDocumentDockID, ImVec2(0.0f, 0.0f), ImGuiDockNodeFlags_None);
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(6);
    }

    void ScriptEditorPanel::DrawDocumentWindows(bool& outFocused, bool& outHovered)
    {
        Vector<AssetID> closed;
        bool selectHandled = false;
        for(const Scope<Document>& scope : mDocuments)
        {
            Document& document = *scope;
            const String label = std::format("{}{}{}###ScriptDocument{}", FileName(document.RelativePath), document.External ? " (READ ONLY)" : "",
                                             document.Missing ? " (MISSING)" : "", document.ID.Get());

            // Brought to front: focused (it takes the keys) or, when only selected (tabs restored with the project), its tab picked without focus
            const bool requested = mSelectRequest == document.ID;
            const bool focusThis = mFocusWindow && (requested || (!mSelectRequest.IsValid() && document.ID == mActiveID));
            if(focusThis)
                ImGui::SetNextWindowFocus();
            ImGui::SetNextWindowDockID(mDocumentDockID, ImGuiCond_FirstUseEver); // A script never opened before docks into the panel
            ImGui::SetNextWindowSize(ImVec2(820.0f, 600.0f), ImGuiCond_FirstUseEver);

            ImGuiWindowFlags flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoNavInputs | ImGuiWindowFlags_NoCollapse; // See NO_NAV
            if(document.IsDirty())
                flags |= ImGuiWindowFlags_UnsavedDocument;
            bool open = true;
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(4.0f, 4.0f));
            const bool visible = ImGui::Begin(label.c_str(), &open, flags);
            ImGui::PopStyleVar();

            if(requested)
            {
                selectHandled = true;
                ImGuiWindow* window = ImGui::GetCurrentWindow();
                if(!focusThis && window->DockNode && window->DockNode->TabBar)
                    window->DockNode->TabBar->NextSelectedTabId = window->TabId;
            }

            // After Begin the last item is the window's tab (docked) or title bar: its context menu
            EditorUI::ItemTooltip(document.External ? "The Surge Lua API (SurgeAPI.lua); READ ONLY" : document.RelativePath.c_str());
            if(EditorUI::BeginStyledPopupContextItem("##TabMenu"))
            {
                DrawTabMenu(document, closed); // Closed after the loop, closing erases from mDocuments
                EditorUI::EndStyledPopup();
            }

            if(visible)
            {
                if(ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))
                {
                    outFocused = true;
                    mWindowCenter = ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowWidth() * 0.5f, ImGui::GetWindowPos().y + ImGui::GetWindowHeight() * 0.5f);
                    if(mActiveID != document.ID) // The document last focused is the active one (Ctrl+S, Alt+G, ...)
                    {
                        mActiveID = document.ID;
                        TouchMru(document.ID);
                        StoreTabs();
                    }
                }
                if(ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows))
                    outHovered = true;
                DrawDocument(document);
            }
            ImGui::End();
            if(!open)
                closed.push_back(document.ID);
        }

        mFocusWindow = false;
        if(selectHandled)
            mSelectRequest = UUID::INVALID;
        for(AssetID id : closed)
            RequestClose(id);
    }

    void ScriptEditorPanel::DrawTabMenu(Document& document, Vector<AssetID>& outClosed)
    {
        const AssetID id = document.ID;
        if(EditorUI::StyledMenuItem("Save", "Ctrl+S", nullptr, document.IsDirty() && !document.Missing && !document.External))
            SaveDocument(document);
        if(EditorUI::StyledMenuItem("Close", "Ctrl+W"))
            outClosed.push_back(id);
        if(EditorUI::StyledMenuItem("Close Others", nullptr, nullptr, mDocuments.size() > 1))
        {
            for(const Scope<Document>& other : mDocuments)
            {
                if(other->ID != id)
                    outClosed.push_back(other->ID);
            }
        }
        if(EditorUI::StyledMenuItem("Close All"))
        {
            for(const Scope<Document>& other : mDocuments)
                outClosed.push_back(other->ID);
        }
        ImGui::Separator();
        if(EditorUI::StyledMenuItem("Copy Path"))
            ImGui::SetClipboardText(document.RelativePath.c_str());
        if(EditorUI::StyledMenuItem("Show in Content Browser", nullptr, nullptr, !document.Missing && !document.External))
            GetEditor()->GetPanelManager().GetPanel<ContentBrowserPanel>()->SetSelectedAsset(id);
    }

    void ScriptEditorPanel::DrawDocument(Document& document)
    {
        if(document.ChangedOnDisk || document.Missing)
            DrawDiskBanner(document);
        if(document.SyntaxCheckPending)
            CheckSyntax(document);

        const ScriptEditorSettings& settings = Settings();
        TextEditor& editor = *document.Editor;
        // Plain config writes: the editor re-lays out by itself when the tab size or word wrap changes
        editor.SetTabSize(static_cast<size_t>(settings.TabSize));
        editor.SetInsertSpacesOnTabs(settings.InsertSpaces);
        editor.SetAutoIndentEnabled(settings.AutoIndent);
        editor.SetCompletePairedGlyphs(settings.AutoClosePairs);
        editor.SetShowMatchingBrackets(settings.MatchBrackets);
        editor.SetShowLineNumbersEnabled(settings.LineNumbers);
        editor.SetShowCurrentLineHighlightEnabled(settings.HighlightCurrentLine);
        editor.SetLineSpacing(BASE_LINE_SPACING * settings.LineSpacing);
        editor.SetWordWrapEnabled(settings.WordWrap);
        editor.SetShowMiniMapEnabled(settings.MiniMap);
        editor.SetShowWhitespacesEnabled(settings.ShowWhitespace);

        // Before the editor reads the keys: the completion popup's keys first, then Tab expands a snippet prefix / walks its fields
        // (whoever takes a key locks it for this frame, the editor doesn't see it)
        if(document.TextFocused && !document.External)
            HandleCompletionKeys(document);
        const ImGuiIO& io = ImGui::GetIO();
        if(document.TextFocused && !document.External && !io.KeyCtrl && !io.KeyAlt && !io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_Tab, false) && HandleSnippetTab(document))
            ImGui::SetKeyOwner(ImGuiKey_Tab, ImHashStr("ScriptEditorSnippet"), ImGuiInputFlags_LockThisFrame);
        if(mSnippet.Document == document.ID && ImGui::IsKeyPressed(ImGuiKey_Escape, false))
            mSnippet = {};
        UpdateReferenceHighlight(document);
        UpdateDiagnostics(document);

        ImGui::PushID(document.Editor.get());
        const float statusHeight = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.y;
        ImGui::PushFont(EditorUI::CodeFont(), settings.FontSize);
        ImGuiWindow* panelWindow = ImGui::GetCurrentWindow();
        const int childCount = panelWindow->DC.ChildWindows.Size; // The editor's child window is the next one appended
        editor.Render("##Text", ImVec2(0.0f, -statusHeight), ImGuiChildFlags_None, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_NoNavInputs);
        ImGuiWindow* textWindow = panelWindow->DC.ChildWindows.Size > childCount ? panelWindow->DC.ChildWindows[childCount] : nullptr;
        if(settings.IndentGuides)
            DrawIndentGuides(document, textWindow);
        ImGui::PopFont();
        if(settings.EngineCallbackHints)
            DrawCallbackHints(document, textWindow);

        // The text itself has the keyboard (not its find box): snippets and the clipboard history listen to it
        document.TextFocused = textWindow && ImGui::GetCurrentContext()->NavWindow == textWindow;
        if(document.TextFocused && io.KeyCtrl && (ImGui::IsKeyPressed(ImGuiKey_C, false) || ImGui::IsKeyPressed(ImGuiKey_X, false) || ImGui::IsKeyPressed(ImGuiKey_Insert, false)))
            RecordClipboard(); // The editor copied while it rendered

        // Autocomplete and parameter info follow what was typed this frame
        const ImWchar typed = DetectTyping(document);
        UpdateCompletion(document, typed);
        UpdateParameterInfo(document, typed);
        UpdateQuickInfo(document, textWindow);
        DrawQuickInfo(document);
        DrawCompletion(document);
        DrawParameterInfo(document);

        // Drops from the Content Browser, the Hierarchy and the Inspector's component headers land where the caret shows
        if(!document.External && ImGui::BeginDragDropTarget())
        {
            constexpr ImGuiDragDropFlags flags = ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect;
            const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(CONTENT_BROWSER_PAYLOAD, flags);
            if(!payload)
                payload = ImGui::AcceptDragDropPayload(IMGUI_ENTITY_PAYLOAD, flags);
            if(!payload)
                payload = ImGui::AcceptDragDropPayload(IMGUI_COMPONENT_PAYLOAD, flags);

            if(payload)
            {
                const TextEditor::DocPos position = editor.GetDocPosAtMousePos(ImGui::GetMousePos());
                const ImVec2 caret = editor.DocPos2ScreenPos(position);
                ImDrawList* drawList = ImGui::GetForegroundDrawList();
                drawList->PushClipRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), true);
                drawList->AddLine(caret, ImVec2(caret.x, caret.y + editor.GetLineHeight()), ToU32(Colors::Accent), 2.0f);
                drawList->PopClipRect();

                if(payload->IsDelivery())
                {
                    const String text = BuildDropText(document, *payload, editor.IsString(position));
                    if(!text.empty())
                    {
                        editor.InsertSectionText(position, text); // One undo step, the cursor ends after it
                        editor.SetFocus();
                        mFocusWindow = true;
                    }
                }
            }
            ImGui::EndDragDropTarget();
        }

        DrawStatusLine(document);
        ImGui::PopID();
    }

    void ScriptEditorPanel::DrawIndentGuides(Document& document, ImGuiWindow* textWindow)
    {
        TextEditor& editor = *document.Editor;
        const size_t lineCount = editor.GetLineCount();
        if(!textWindow || lineCount == 0)
            return;

        const int tab = std::max(static_cast<int>(editor.GetTabSize()), 1);
        const float glyphWidth = editor.GetGlyphWidth();
        const float lineHeight = editor.GetLineHeight();

        // Indentation in columns (tabs expanded), -1 for a blank line
        auto indentOf = [&editor, tab](size_t line) {
            const std::vector<ImWchar> glyphs = editor.GetLineCodePoints(line);
            int columns = 0;
            for(ImWchar c : glyphs)
            {
                if(c == ' ')
                    columns++;
                else if(c == '\t')
                    columns += tab - (columns % tab);
                else
                    return columns;
            }
            return -1;
        };
        // Blank lines continue the guides around them: the smaller indentation of the nearest code above and below
        auto effectiveIndent = [&indentOf, lineCount](size_t line) {
            const int own = indentOf(line);
            if(own >= 0)
                return own;
            constexpr size_t SEARCH = 256;
            int above = 0;
            for(size_t i = line; i > 0 && line - i < SEARCH; i--)
            {
                if(const int indent = indentOf(i - 1); indent >= 0)
                {
                    above = indent;
                    break;
                }
            }
            int below = 0;
            for(size_t i = line + 1; i < lineCount && i - line < SEARCH; i++)
            {
                if(const int indent = indentOf(i); indent >= 0)
                {
                    below = indent;
                    break;
                }
            }
            return std::min(above, below);
        };

        // Active scope: the block the cursor is in (on a line that opens a deeper block: that block), Visual Studio draws it brighter
        const size_t cursorLine = std::min(editor.GetMainCursorPosition().line, lineCount - 1);
        const int cursorIndent = effectiveIndent(cursorLine);
        int nextIndent = -1;
        for(size_t i = cursorLine + 1; i < lineCount && nextIndent < 0 && i - cursorLine < 256; i++)
            nextIndent = indentOf(i);

        int activeColumn = -1;
        size_t activeFirst = cursorLine;
        if(indentOf(cursorLine) >= 0 && nextIndent > cursorIndent)
        {
            activeColumn = cursorIndent;
            activeFirst = cursorLine + 1;
        }
        else if(cursorIndent > 0)
            activeColumn = ((cursorIndent + tab - 1) / tab - 1) * tab;

        size_t activeLast = activeFirst;
        if(activeColumn >= 0)
        {
            while(activeFirst > 0 && effectiveIndent(activeFirst - 1) > activeColumn)
                activeFirst--;
            while(activeLast + 1 < lineCount && effectiveIndent(activeLast + 1) > activeColumn)
                activeLast++;
        }

        const size_t firstLine = editor.VisPos2DocPos(TextEditor::VisPos(editor.GetFirstVisibleRow(), 0)).line;
        const size_t lastLine = std::min(editor.VisPos2DocPos(TextEditor::VisPos(editor.GetLastVisibleRow(), 0)).line, lineCount - 1);
        const EditorUI::Colors::Code::Palette& code = EditorUI::GetTheme() == EditorUI::Theme::LIGHT ? Colors::Code::Light : Colors::Code::Dark;
        const ImU32 color = ToU32(code.IndentGuide);
        const ImU32 activeColor = ToU32(code.IndentGuideActive);

        // Clipped to the text area: scrolled sideways, column 0 sits under the line numbers
        ImDrawList* drawList = textWindow->DrawList;
        const float textLeft = editor.DocPos2ScreenPos(TextEditor::DocPos(firstLine, 0)).x + textWindow->Scroll.x;
        drawList->PushClipRect(ImVec2(textLeft, textWindow->InnerClipRect.Min.y), textWindow->InnerClipRect.Max, true);
        for(size_t line = firstLine; line <= lastLine; line++)
        {
            if(!editor.IsLineVisible(line))
                continue;
            const int indent = effectiveIndent(line);
            if(indent <= 0)
                continue;

            const ImVec2 top = editor.DocPos2ScreenPos(TextEditor::DocPos(line, 0));
            float bottom = line + 1 < lineCount ? editor.DocPos2ScreenPos(TextEditor::DocPos(line + 1, 0)).y : top.y + lineHeight; // Wrapped lines span several rows
            if(bottom <= top.y)
                bottom = top.y + lineHeight;

            for(int column = 0; column < indent; column += tab)
            {
                const float x = std::floor(top.x + static_cast<float>(column) * glyphWidth) + 0.5f;
                const bool active = column == activeColumn && line >= activeFirst && line <= activeLast;
                drawList->AddLine(ImVec2(x, top.y), ImVec2(x, bottom), active ? activeColor : color, 1.0f);
            }
        }
        drawList->PopClipRect();
    }

    void ScriptEditorPanel::DrawCallbackHints(Document& document, ImGuiWindow* textWindow)
    {
        TextEditor& editor = *document.Editor;
        const size_t lineCount = editor.GetLineCount();
        if(!textWindow || document.External || lineCount == 0)
            return;

        // Rebuilt when the text changes: global functions named like an engine callback
        if(document.TextVersion != document.CallbackVersion)
        {
            document.CallbackVersion = document.TextVersion;
            document.CallbackHints.clear();
            auto lineStartsWith = [&editor](int line, std::string_view prefix) {
                const String text = editor.GetLineText(static_cast<size_t>(line));
                const size_t first = text.find_first_not_of(" \t");
                return first != String::npos && std::string_view(text).substr(first).starts_with(prefix);
            };
            auto lineIsBlank = [&editor](int line) { return editor.GetLineText(static_cast<size_t>(line)).find_first_not_of(" \t") == String::npos; };

            for(const Symbol& symbol : LuaSymbols::Parse(editor.GetText()))
            {
                if(symbol.Kind != SymbolKind::FUNCTION || symbol.Local || !symbol.Qualifier.empty())
                    continue;
                const auto callback = std::find_if(std::begin(ENGINE_CALLBACKS), std::end(ENGINE_CALLBACKS), [&symbol](const EngineCallback& entry) { return symbol.Name == entry.Name; });
                if(callback == std::end(ENGINE_CALLBACKS))
                    continue;

                CallbackHint hint;
                hint.Line = symbol.Line;
                hint.Name = callback->Name;
                hint.When = callback->When;
                for(ImWchar c : editor.GetLineCodePoints(static_cast<size_t>(symbol.Line)))
                {
                    if(c != ' ' && c != '\t')
                        break;
                    hint.Column++;
                }

                // Rider puts it on a line of its own above the method: the blank line over the ---@ annotations when there is one
                int above = symbol.Line - 1;
                while(above >= 0 && lineStartsWith(above, "---"))
                    above--;
                hint.HintLine = above >= 0 && lineIsBlank(above) ? above : -1;
                document.CallbackHints.push_back(hint);
            }
        }
        if(document.CallbackHints.empty())
            return;

        const size_t firstLine = editor.VisPos2DocPos(TextEditor::VisPos(editor.GetFirstVisibleRow(), 0)).line;
        const size_t lastLine = std::min(editor.VisPos2DocPos(TextEditor::VisPos(editor.GetLastVisibleRow(), 0)).line, lineCount - 1);
        const float lineHeight = editor.GetLineHeight();
        ImFont* font = EditorUI::RegularFont();
        const float fontSize = std::floor(std::max(Settings().FontSize * 0.78f, 11.0f)); // Follows the code zoom
        const EditorUI::Colors::Code::Palette& code = EditorUI::GetTheme() == EditorUI::Theme::LIGHT ? Colors::Code::Light : Colors::Code::Dark;
        const ImU32 textColor = ToU32(code.CallbackHint);

        ImDrawList* drawList = textWindow->DrawList;
        const float textLeft = editor.DocPos2ScreenPos(TextEditor::DocPos(firstLine, 0)).x + textWindow->Scroll.x;
        drawList->PushClipRect(ImVec2(textLeft, textWindow->InnerClipRect.Min.y), textWindow->InnerClipRect.Max, true);

        const bool windowHovered = ImGui::GetCurrentContext()->HoveredWindow == textWindow;
        const ImVec2 mouse = ImGui::GetMousePos();
        const CallbackHint* hovered = nullptr;
        for(const CallbackHint& hint : document.CallbackHints)
        {
            const int drawLine = hint.HintLine >= 0 ? hint.HintLine : hint.Line;
            if(drawLine < static_cast<int>(firstLine) || drawLine > static_cast<int>(lastLine) || !editor.IsLineVisible(static_cast<size_t>(drawLine)))
                continue;

            ImVec2 position;
            float y = 0.0f;
            if(hint.HintLine >= 0) // At the function's indentation, low in the blank line: close to what it labels
            {
                position.x = editor.DocPos2ScreenPos(TextEditor::DocPos(static_cast<size_t>(hint.Line), static_cast<size_t>(hint.Column))).x;
                position.y = editor.DocPos2ScreenPos(TextEditor::DocPos(static_cast<size_t>(hint.HintLine), 0)).y;
                y = position.y + (lineHeight - fontSize) * 0.8f;
            }
            else // No room above: after the code, like an inlay
            {
                const size_t end = editor.GetLineCodePoints(static_cast<size_t>(hint.Line)).size();
                position = editor.DocPos2ScreenPos(TextEditor::DocPos(static_cast<size_t>(hint.Line), end));
                position.x += editor.GetGlyphWidth() * 3.0f;
                y = position.y + (lineHeight - fontSize) * 0.5f;
            }
            const float x = std::floor(position.x);
            y = std::floor(y);

            const ImVec2 textSize = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, CALLBACK_HINT_TEXT);
            drawList->AddText(font, fontSize, ImVec2(x, y), textColor, CALLBACK_HINT_TEXT);

            if(windowHovered && mouse.x >= x && mouse.x <= x + textSize.x && mouse.y >= y && mouse.y <= y + fontSize)
                hovered = &hint;
        }
        drawList->PopClipRect();

        // When the engine calls it (code font popped: the tooltip uses the UI font)
        if(hovered)
        {
            ImGui::BeginTooltip();
            {
                EditorUI::ScopedBoldFont bold;
                ImGui::TextUnformatted(hovered->Name);
            }
            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
            ImGui::TextColored(Colors::TextMuted, "%s", hovered->When);
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
    }

    void ScriptEditorPanel::DrawDiskBanner(Document& document)
    {
        ImGui::PushStyleColor(ImGuiCol_ChildBg, WithAlpha(document.Missing ? Colors::Error : Colors::Warning, 0.15f));
        if(ImGui::BeginChild("##DiskBanner", ImVec2(0.0f, ImGui::GetFrameHeightWithSpacing() + 6.0f), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar))
        {
            ImGui::SetCursorPos(ImVec2(8.0f, 3.0f));
            ImGui::AlignTextToFramePadding();
            if(document.Missing)
                ImGui::TextColored(Colors::ErrorSoft, "%s is no longer in the project. Copy what you need, the tab can't be saved.", document.RelativePath.c_str());
            else
            {
                ImGui::TextColored(Colors::Warning, "This script changed outside the Editor and has unsaved changes here.");
                ImGui::SameLine();
                EditorUI::ScopedBoldFont bold;
                if(ImGui::SmallButton("RELOAD"))
                    LoadDocument(document, true);
                EditorUI::ItemTooltip("Take the file from disk, unsaved changes here are lost");
                ImGui::SameLine();
                if(ImGui::SmallButton("KEEP MINE"))
                {
                    document.ChangedOnDisk = false;
                    document.DiskModTime = AssetDatabase::GetFileModTime(document.AbsolutePath);
                }
                EditorUI::ItemTooltip("Keep editing, saving overwrites the file");
            }
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();
    }

    void ScriptEditorPanel::DrawStatusLine(Document& document)
    {
        TextEditor& editor = *document.Editor;
        const float lineY = ImGui::GetCursorPosY();
        const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x; // Window local, like SameLine's offset

        const TextEditor::DocPos cursor = editor.GetMainCursorPosition();
        const String info = std::format("Ln {}, Col {}    {}    Lua", cursor.line + 1, cursor.index + 1, document.CRLF ? "CRLF" : "LF");
        const float buttonSize = ImGui::GetFrameHeight();
        const float infoWidth = ImGui::CalcTextSize(info.c_str()).x;

        // Left: the syntax check, click to go to the error
        ImGui::AlignTextToFramePadding();
        if(document.ErrorLine)
        {
            const String text = std::format("Line {}: {}", document.ErrorLine, document.Error);
            const float width = std::max(ImGui::GetContentRegionAvail().x - infoWidth - buttonSize - 24.0f, 60.0f);
            ImGui::PushStyleColor(ImGuiCol_Text, Colors::Error);
            if(ImGui::Selectable(text.c_str(), false, ImGuiSelectableFlags_None, ImVec2(width, 0.0f)))
                NavigateTo(document, document.ErrorLine - 1, 0, 0);
            ImGui::PopStyleColor();
            EditorUI::ItemTooltip(text.c_str());
        }
        else if(const LuaDiagnostics::Diagnostic* next = NextDiagnostic(document, true))
        {
            // Project checks: the next one after the cursor, click (or F8) goes there
            const size_t count = document.Diagnostics.size();
            const String text = count == 1 ? std::format("Line {}: {}", next->Line + 1, next->Message)
                                           : std::format("{} problems    Line {}: {}", count, next->Line + 1, next->Message);
            const float width = std::max(ImGui::GetContentRegionAvail().x - infoWidth - buttonSize - 24.0f, 60.0f);
            ImGui::PushStyleColor(ImGuiCol_Text, next->Level == LuaDiagnostics::Severity::WARNING ? Colors::Warning : Colors::TextMuted);
            if(ImGui::Selectable(text.c_str(), false, ImGuiSelectableFlags_None, ImVec2(width, 0.0f)))
                GoToDiagnostic(document, true);
            ImGui::PopStyleColor();
            const String tooltip = text + "\n\nF8 / Shift+F8: next / previous problem" + (next->FixTitle.empty() ? String() : "\nAlt+Shift+Q: " + next->FixTitle);
            EditorUI::ItemTooltip(tooltip.c_str());
        }
        else
            ImGui::TextColored(Colors::TextMuted, "%s", document.External ? "Read only: the Surge Lua API" : "No problems");

        // Right: position, line endings, options
        ImGui::SameLine(right - infoWidth - buttonSize - 12.0f);
        ImGui::SetCursorPosY(lineY);
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(Colors::TextMuted, "%s", info.c_str());
        ImGui::SameLine(right - buttonSize);
        ImGui::SetCursorPosY(lineY);
        const bool menuOpen = ImGui::IsPopupOpen("##ScriptOptions");
        if(EditorUI::MoreButton("##ScriptOptionsButton", buttonSize, menuOpen))
            ImGui::OpenPopup("##ScriptOptions");
        EditorUI::ItemTooltip("View options");
        EditorUI::StyledPopupVars::Push();
        if(ImGui::BeginPopup("##ScriptOptions"))
        {
            DrawOptionsMenu();
            EditorUI::EndStyledPopup();
        }
        else
            EditorUI::StyledPopupVars::Pop();
    }

    void ScriptEditorPanel::DrawOptionsMenu()
    {
        ScriptEditorSettings& settings = Settings();
        bool changed = false;
        if(EditorUI::StyledMenuItem("Open Script...", "Alt+Shift+O"))
            OpenQuickOpen();
        if(EditorUI::StyledMenuItem("Find in Files...", "Ctrl+Shift+F"))
            OpenFindInFiles();
        if(EditorUI::StyledMenuItem("Shortcuts and Snippets", "F2"))
            mOpenHelp = true;
        EditorUI::MenuHeader("VIEW");
        changed |= EditorUI::StyledMenuItem("Line Numbers", nullptr, &settings.LineNumbers);
        changed |= EditorUI::StyledMenuItem("Highlight Current Line", nullptr, &settings.HighlightCurrentLine);
        changed |= EditorUI::StyledMenuItem("Indent Guides", nullptr, &settings.IndentGuides);
        changed |= EditorUI::StyledMenuItem("Highlight References", nullptr, &settings.HighlightReferences);
        changed |= EditorUI::StyledMenuItem("Engine Callback Hints", nullptr, &settings.EngineCallbackHints);
        changed |= EditorUI::StyledMenuItem("Word Wrap", nullptr, &settings.WordWrap);
        changed |= EditorUI::StyledMenuItem("Minimap", nullptr, &settings.MiniMap);
        changed |= EditorUI::StyledMenuItem("Show Whitespace", nullptr, &settings.ShowWhitespace);
        if(ImGui::BeginMenu("Line Spacing"))
        {
            for(float spacing : { 1.0f, 1.1f, 1.2f, 1.35f, 1.5f })
            {
                const String label = std::format("{:.2g}x", spacing);
                bool selected = std::abs(settings.LineSpacing - spacing) < 0.001f; // Checkmark only, the value is set below
                if(EditorUI::StyledMenuItem(label.c_str(), nullptr, &selected) && std::abs(settings.LineSpacing - spacing) >= 0.001f)
                {
                    settings.LineSpacing = spacing;
                    changed = true;
                }
            }
            ImGui::EndMenu();
        }

        EditorUI::MenuHeader("EDITING");
        if(ImGui::BeginMenu("Tab Size"))
        {
            for(int size : { 2, 4, 8 })
            {
                bool selected = settings.TabSize == size;
                if(EditorUI::StyledMenuItem(std::to_string(size).c_str(), nullptr, &selected) && settings.TabSize != size)
                {
                    settings.TabSize = size;
                    changed = true;
                }
            }
            ImGui::EndMenu();
        }
        changed |= EditorUI::StyledMenuItem("Insert Spaces on Tab", nullptr, &settings.InsertSpaces);
        changed |= EditorUI::StyledMenuItem("Auto Indent", nullptr, &settings.AutoIndent);
        changed |= EditorUI::StyledMenuItem("Auto Close Brackets and Quotes", nullptr, &settings.AutoClosePairs);
        changed |= EditorUI::StyledMenuItem("Bracket Matching", nullptr, &settings.MatchBrackets);
        changed |= EditorUI::StyledMenuItem("Autocomplete While Typing", "Ctrl+Space", &settings.AutoCompletion);
        changed |= EditorUI::StyledMenuItem("Insert () After Functions", nullptr, &settings.InsertParentheses);
        changed |= EditorUI::StyledMenuItem("Parameter Info", "Ctrl+Shift+Space", &settings.ParameterInfo);
        changed |= EditorUI::StyledMenuItem("Quick Info on Hover", nullptr, &settings.QuickInfo);
        if(changed)
            MarkSettingsChanged();

        EditorUI::MenuHeader("FONT SIZE");
        if(EditorUI::StyledMenuItem("Larger", "Ctrl+="))
            SetFontSize(settings.FontSize + 1.0f);
        if(EditorUI::StyledMenuItem("Smaller", "Ctrl+-"))
            SetFontSize(settings.FontSize - 1.0f);
        if(EditorUI::StyledMenuItem("Reset", "Ctrl+0"))
            SetFontSize(DEFAULT_FONT_SIZE);

        EditorUI::MenuHeader("FILE");
        if(EditorUI::StyledMenuItem("Save All", "Ctrl+Shift+S", nullptr, GetUnsavedCount() > 0))
            SaveAll();
    }

    //////////////////////////////////////////////////////////////////////////
    // Input
    //////////////////////////////////////////////////////////////////////////

    void ScriptEditorPanel::HandleShortcuts()
    {
        const ImGuiIO& io = ImGui::GetIO();
        Document* active = GetActiveDocument();

        // Visual Assist keys (F2 / the status line menu lists them all). Alt+Shift+O / Alt+Shift+S are global: Editor::HandleShortcuts.
        // F2 renames in the Hierarchy and the Content Browser: those only listen while they are focused, this only while the Script Editor is
        if(!io.KeyAlt && !io.KeyCtrl && !io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_F2, false))
            mOpenHelp = true;
        if(active && io.KeyAlt && !io.KeyCtrl && !io.KeyShift)
        {
            if(ImGui::IsKeyPressed(ImGuiKey_G, false))
                GoToDefinition(*active);
            if(ImGui::IsKeyPressed(ImGuiKey_M, false))
                OpenMethodList(*active);
            if(ImGui::IsKeyPressed(ImGuiKey_LeftArrow))
                GoBack();
            if(ImGui::IsKeyPressed(ImGuiKey_RightArrow))
                GoForward();
            if(ImGui::IsKeyPressed(ImGuiKey_UpArrow))
                GoToAdjacentFunction(*active, false);
            if(ImGui::IsKeyPressed(ImGuiKey_DownArrow))
                GoToAdjacentFunction(*active, true);
        }
        if(active && io.KeyAlt && io.KeyShift && !io.KeyCtrl)
        {
            if(ImGui::IsKeyPressed(ImGuiKey_F, false))
                FindReferences(*active);
            if(ImGui::IsKeyPressed(ImGuiKey_R, false) && !active->External)
                OpenRename(*active);
            if(ImGui::IsKeyPressed(ImGuiKey_Q, false))
                OpenQuickActions(*active);
            if(ImGui::IsKeyPressed(ImGuiKey_T, false))
                OpenTodoList();
        }
        if(active && !io.KeyAlt && !io.KeyCtrl && !io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_F12, false))
            GoToDefinition(*active);
        if(active && !io.KeyAlt && !io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_F8, false))
            GoToDiagnostic(*active, !io.KeyShift);
        if(active && !active->External && io.KeyCtrl && io.KeyShift && !io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_V, false))
            OpenClipboardHistory(*active);

        if(!io.KeyCtrl || io.KeyAlt)
            return;

        if(ImGui::IsKeyPressed(ImGuiKey_P, false))
            OpenQuickOpen();
        if(io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_F, false))
            OpenFindInFiles();
        if(!active)
            return;

        if(ImGui::IsKeyPressed(ImGuiKey_S, false))
        {
            if(io.KeyShift)
                SaveAll();
            else
                SaveDocument(*active);
        }
        if(ImGui::IsKeyPressed(ImGuiKey_W, false))
            RequestClose(active->ID);
        if(ImGui::IsKeyPressed(ImGuiKey_Equal) || ImGui::IsKeyPressed(ImGuiKey_KeypadAdd))
            SetFontSize(Settings().FontSize + 1.0f);
        if(ImGui::IsKeyPressed(ImGuiKey_Minus) || ImGui::IsKeyPressed(ImGuiKey_KeypadSubtract))
            SetFontSize(Settings().FontSize - 1.0f);
        if(ImGui::IsKeyPressed(ImGuiKey_0, false) || ImGui::IsKeyPressed(ImGuiKey_Keypad0, false))
            SetFontSize(DEFAULT_FONT_SIZE);
    }

    void ScriptEditorPanel::HandleZoom(bool hovered)
    {
        // Owning the wheel keeps ImGui from scrolling the text while Ctrl is held (it checks the owner when the next frame starts)
        const ImGuiIO& io = ImGui::GetIO();
        const bool zooming = hovered && io.KeyCtrl;
        if(zooming != mWheelOwned)
        {
            ImGui::SetKeyOwner(ImGuiKey_MouseWheelY, zooming ? ImHashStr("ScriptEditorZoom") : ImGuiKeyOwner_NoOwner);
            mWheelOwned = zooming;
        }
        if(zooming && io.MouseWheel != 0.0f)
            SetFontSize(Settings().FontSize + (io.MouseWheel > 0.0f ? 1.0f : -1.0f));
    }

    void ScriptEditorPanel::UpdateNavWindowingKeys()
    {
        // ImGui reads these when the next frame starts, from last frame's focus: the first Ctrl+Tab in a focused Script Editor is already ours
        ImGuiContext& context = *ImGui::GetCurrentContext();
        if(!mNavWindowingSaved)
        {
            mNavWindowingNext = context.ConfigNavWindowingKeyNext;
            mNavWindowingPrev = context.ConfigNavWindowingKeyPrev;
            mNavWindowingSaved = true;
        }
        const bool ownsCtrlTab = mOwnsShortcuts || mSwitcherOpen;
        context.ConfigNavWindowingKeyNext = ownsCtrlTab ? 0 : mNavWindowingNext;
        context.ConfigNavWindowingKeyPrev = ownsCtrlTab ? 0 : mNavWindowingPrev;
    }

    void ScriptEditorPanel::UpdateTabSwitcher(bool focused)
    {
        const ImGuiIO& io = ImGui::GetIO();
        const int count = static_cast<int>(mMru.size());
        if(!mSwitcherOpen)
        {
            // Ctrl+Tab starts on the previous tab (Ctrl+Shift+Tab on the oldest), releasing Ctrl switches
            if(focused && io.KeyCtrl && !io.KeyAlt && count > 1 && ImGui::IsKeyPressed(ImGuiKey_Tab, false))
            {
                mSwitcherOpen = true;
                mSwitcherIndex = io.KeyShift ? count - 1 : 1;
                DrawTabSwitcher();
            }
            return;
        }

        if(count < 2 || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        {
            mSwitcherOpen = false;
            return;
        }
        if(ImGui::IsKeyPressed(ImGuiKey_Tab)) // No arrows: Ctrl+Up/Down are the text's top/bottom
            mSwitcherIndex += io.KeyShift ? -1 : 1;
        mSwitcherIndex = ((mSwitcherIndex % count) + count) % count;

        if(!io.KeyCtrl)
        {
            mSwitcherOpen = false;
            ActivateDocument(mMru[static_cast<size_t>(mSwitcherIndex)], true);
            return;
        }
        DrawTabSwitcher();
    }

    void ScriptEditorPanel::DrawTabSwitcher()
    {
        // Drawn on the foreground list: it takes no focus, the keys keep going to the Script Editor while Ctrl is held
        ImDrawList* drawList = ImGui::GetForegroundDrawList();
        ImFont* regular = EditorUI::RegularFont();
        ImFont* bold = EditorUI::BoldFont();
        const float fontSize = ImGui::GetFontSize();
        const float rowHeight = fontSize + 12.0f;
        const float padding = 10.0f;
        const float headerHeight = fontSize + 14.0f;

        float nameWidth = 0.0f;
        float pathWidth = 0.0f;
        for(AssetID id : mMru)
        {
            if(const Document* document = FindDocument(id))
            {
                nameWidth = std::max(nameWidth, bold->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, (FileName(document->RelativePath) + " *").c_str()).x);
                pathWidth = std::max(pathWidth, regular->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, document->RelativePath.c_str()).x);
            }
        }
        const float width = std::clamp(nameWidth + pathWidth + padding * 4.0f, 320.0f, 900.0f);
        const float height = headerHeight + rowHeight * static_cast<float>(mMru.size()) + padding;
        const ImVec2 min(std::floor(mWindowCenter.x - width * 0.5f), std::floor(mWindowCenter.y - height * 0.5f));
        const ImVec2 max(min.x + width, min.y + height);

        drawList->AddRectFilled(ImVec2(min.x + 3.0f, min.y + 5.0f), ImVec2(max.x + 3.0f, max.y + 5.0f), ToU32(WithAlpha(Colors::Black, 0.35f)), 8.0f); // Shadow
        drawList->AddRectFilled(min, max, ToU32(Colors::PopupBackground), 6.0f);
        drawList->AddRect(min, max, ToU32(Colors::PopupBorder), 6.0f);
        drawList->AddText(bold, std::floor(fontSize * 0.85f), ImVec2(min.x + padding, min.y + 8.0f), ToU32(Colors::Hint), "OPEN SCRIPTS");

        float y = min.y + headerHeight;
        for(int i = 0; i < static_cast<int>(mMru.size()); i++)
        {
            const Document* document = FindDocument(mMru[static_cast<size_t>(i)]);
            if(!document)
                continue;

            const bool selected = i == mSwitcherIndex;
            const ImVec2 rowMin(min.x + 4.0f, y);
            const ImVec2 rowMax(max.x - 4.0f, y + rowHeight);
            if(selected)
            {
                drawList->AddRectFilled(rowMin, rowMax, ToU32(Colors::Selection), 4.0f);
                drawList->AddRectFilled(rowMin, ImVec2(rowMin.x + 3.0f, rowMax.y), ToU32(Colors::Accent), 2.0f);
            }
            const float textY = std::floor(y + (rowHeight - fontSize) * 0.5f);
            const String name = FileName(document->RelativePath) + (document->IsDirty() ? " *" : "");
            drawList->AddText(bold, fontSize, ImVec2(rowMin.x + padding, textY), ToU32(selected ? Colors::Ink : Colors::Text), name.c_str());
            drawList->AddText(regular, fontSize, ImVec2(std::floor(rowMin.x + padding * 2.0f + nameWidth), textY), ToU32(Colors::TextMuted), document->RelativePath.c_str());
            y += rowHeight;
        }
    }

    //////////////////////////////////////////////////////////////////////////
    // Popups
    //////////////////////////////////////////////////////////////////////////

    int ScriptEditorPanel::DrawSearchList(const char* hint, String& filter, int& selection, const SearchItems& items)
    {
        const bool appearing = ImGui::IsWindowAppearing();
        ImGui::SetNavCursorVisible(false); // The selection is drawn by the list, never ImGui's nav rectangle
        if(appearing)
            ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(-FLT_MIN);
        if(ImGui::InputTextWithHint("##Filter", hint, &filter))
            selection = 0;

        const String needle = ToLower(filter);
        Vector<int> matches;
        for(size_t i = 0; i < items.size(); i++)
        {
            if(needle.empty() || ToLower(items[i].first).find(needle) != String::npos || ToLower(items[i].second).find(needle) != String::npos)
                matches.push_back(static_cast<int>(i));
        }

        const int count = static_cast<int>(matches.size());
        const bool down = ImGui::IsKeyPressed(ImGuiKey_DownArrow);
        const bool up = ImGui::IsKeyPressed(ImGuiKey_UpArrow);
        if(down)
            selection = std::min(selection + 1, count - 1);
        if(up)
            selection = std::max(selection - 1, 0);
        selection = std::clamp(selection, 0, std::max(count - 1, 0));

        int picked = -1;
        if(count > 0 && (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)))
            picked = matches[static_cast<size_t>(selection)];

        if(count == 0)
        {
            ImGui::TextColored(Colors::TextMuted, "%s", items.empty() ? "Nothing to list" : "No match");
            return picked;
        }

        const float listHeight = std::min(static_cast<float>(count), 14.0f) * ImGui::GetTextLineHeightWithSpacing() + 6.0f;
        if(ImGui::BeginChild("##Results", ImVec2(0.0f, listHeight), ImGuiChildFlags_None, ImGuiWindowFlags_NoNavInputs))
        {
            for(int i = 0; i < count; i++)
            {
                const auto& [label, detail] = items[static_cast<size_t>(matches[static_cast<size_t>(i)])];
                const bool selected = i == selection;
                ImGui::PushID(i);
                if(ImGui::Selectable(label.c_str(), selected))
                    picked = matches[static_cast<size_t>(i)];
                if(selected && (appearing || down || up))
                    ImGui::SetScrollHereY();
                ImGui::SameLine();
                ImGui::TextColored(Colors::TextMuted, "%s", detail.c_str());
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
        return picked;
    }

    void ScriptEditorPanel::OpenQuickOpen()
    {
        Vector<std::pair<AssetID, String>> scripts;
        for(const auto& [id, metadata] : Core::GetAssetManager()->GetRegistryMap())
        {
            if(metadata.Type == AssetType::SCRIPT && metadata.IsValid())
                scripts.emplace_back(id, metadata.RelativePath);
        }
        std::sort(scripts.begin(), scripts.end(), [](const auto& a, const auto& b) { return a.second < b.second; });

        mQuickIDs.clear();
        mQuickItems.clear();
        for(const auto& [id, path] : scripts)
        {
            mQuickIDs.push_back(id);
            mQuickItems.emplace_back(FileName(path), path);
        }
        mQuickFilter.clear();
        mQuickSelection = 0;
        mOpenQuickOpen = true;
    }

    void ScriptEditorPanel::DrawQuickOpen()
    {
        if(mOpenQuickOpen)
        {
            ImGui::OpenPopup(QUICK_OPEN_NAME);
            mOpenQuickOpen = false;
        }

        ImGui::SetNextWindowPos(mWindowCenter, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f)); // Centered on the Script Editor (the main viewport while it's hidden)
        ImGui::SetNextWindowSize(ImVec2(560.0f, 0.0f));
        EditorUI::StyledPopupVars::Push();
        if(!ImGui::BeginPopup(QUICK_OPEN_NAME, ImGuiWindowFlags_NoNavInputs))
        {
            EditorUI::StyledPopupVars::Pop();
            return;
        }

        EditorUI::MenuHeader("OPEN SCRIPT");
        const int picked = DrawSearchList("Search scripts...", mQuickFilter, mQuickSelection, mQuickItems);
        if(picked >= 0 || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
            ImGui::CloseCurrentPopup();
        if(picked >= 0)
            OpenScript(mQuickIDs[static_cast<size_t>(picked)]);
        EditorUI::EndStyledPopup();
    }

    void ScriptEditorPanel::DrawMethodList()
    {
        if(mOpenMethods)
        {
            ImGui::OpenPopup(METHOD_LIST_NAME);
            mOpenMethods = false;
        }

        ImGui::SetNextWindowPos(mWindowCenter, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(560.0f, 0.0f));
        EditorUI::StyledPopupVars::Push();
        if(!ImGui::BeginPopup(METHOD_LIST_NAME, ImGuiWindowFlags_NoNavInputs))
        {
            EditorUI::StyledPopupVars::Pop();
            return;
        }

        Document* document = FindDocument(mMethodsDocument);
        const String title = document ? std::format("FUNCTIONS IN {}", FileName(document->RelativePath)) : String("FUNCTIONS");
        EditorUI::MenuHeader(title.c_str());
        const int picked = DrawSearchList("Search functions...", mMethodFilter, mMethodSelection, mMethodItems);
        if(picked >= 0 || ImGui::IsKeyPressed(ImGuiKey_Escape, false) || !document)
            ImGui::CloseCurrentPopup();
        if(picked >= 0 && document)
        {
            const Symbol& symbol = mMethods[static_cast<size_t>(picked)];
            PushHistory();
            NavigateTo(*document, symbol.Line, symbol.Column, CodePointCount(symbol.Name));
        }
        EditorUI::EndStyledPopup();
    }

    void ScriptEditorPanel::DrawClosePrompt()
    {
        // Queued tabs closed in between (Close All, then the X) are skipped
        while(!mCloseQueue.empty() && !FindDocument(mCloseQueue.front()))
            mCloseQueue.erase(mCloseQueue.begin());
        if(mCloseQueue.empty())
            return;

        if(mOpenClosePrompt)
        {
            ImGui::OpenPopup(CLOSE_PROMPT_NAME);
            mOpenClosePrompt = false;
        }

        Document& document = *FindDocument(mCloseQueue.front());
        ImGui::SetNextWindowPos(mWindowCenter, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        // Same look as the search popups (EditorUI::StyledPopupVars): background, border, rounding. All read by Begin
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f, 16.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 6.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 1.0f);
        ImGui::PushStyleColor(ImGuiCol_PopupBg, Colors::PopupBackground);
        ImGui::PushStyleColor(ImGuiCol_Border, Colors::Tone20);
        const bool open = ImGui::BeginPopupModal(CLOSE_PROMPT_NAME, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings);
        ImGui::PopStyleColor(2);
        ImGui::PopStyleVar(3);
        if(!open)
        {
            mOpenClosePrompt = true; // Closed by something else: ask again next frame
            return;
        }

        ImGui::Text("Save the changes to %s?", FileName(document.RelativePath).c_str());
        ImGui::TextColored(Colors::TextMuted, "Unsaved changes are lost if you don't save them.");
        ImGui::Dummy(ImVec2(0.0f, 12.0f));

        const ImVec2 buttonSize(120.0f, 30.0f);
        const AssetID id = document.ID; // 'document' is gone once a button closes it
        bool resolved = false;
        {
            EditorUI::ScopedBoldFont bold; // Popped before EndPopup: ImGui checks the font stack there
            {
                EditorUI::ScopedButtonColor accent(Colors::Accent, Colors::OnAccent);
                ImGui::BeginDisabled(document.Missing);
                if(ImGui::Button("SAVE", buttonSize) && SaveDocument(document))
                {
                    CloseDocument(id);
                    resolved = true;
                }
                ImGui::EndDisabled();
            }
            ImGui::SameLine();
            if(!resolved && ImGui::Button("DON'T SAVE", buttonSize))
            {
                CloseDocument(id);
                resolved = true;
            }
            ImGui::SameLine();
            if(!resolved && (ImGui::Button("CANCEL", buttonSize) || ImGui::IsKeyPressed(ImGuiKey_Escape)))
            {
                mCloseQueue.clear(); // Cancels the whole close (Close All, Close Others)
                ImGui::CloseCurrentPopup();
            }
        }

        if(resolved)
        {
            mCloseQueue.erase(mCloseQueue.begin());
            ImGui::CloseCurrentPopup();
            mOpenClosePrompt = !mCloseQueue.empty();
        }
        ImGui::EndPopup();
    }

} // namespace Surge
