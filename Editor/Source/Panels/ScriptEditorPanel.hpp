// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Panels/IPanel.hpp"
#include "Backup/UnsavedDocument.hpp"
#include "Scripting/LuaCompletion.hpp"
#include "Scripting/LuaDiagnostics.hpp"
#include "Scripting/LuaSnippets.hpp"
#include "Scripting/LuaSymbols.hpp"
#include "Scripting/ScriptIndex.hpp"
#include "Surge/Asset/Asset.hpp"
#include "Surge/Core/Scope.hpp"
#include "Surge/Core/String.hpp"
#include "Surge/Core/Vector.hpp"
#include "Surge/Utility/Filesystem.hpp"
#include <imgui.h>
#include <cstdint>
#include <unordered_map>
#include <utility>

struct ImGuiWindow; // imgui_internal.h, only the .cpp files include it
class TextEditor;   // Editor/Vendor/ImGuiColorTextEdit, only the .cpp files include it

namespace Surge
{
    struct ScriptEditorSettings;

    /*
    * Script Editor: the project's Lua scripts in tabs, colored like Visual Assist colors C++ (Scripting/ScriptLanguage). F2 (or the status line menu) lists every key and snippet
    *   - Double click a script in the Content Browser, drop one on the empty panel, Alt+Shift+O (anywhere in the Editor) / Ctrl+P / the status line menu.
    *     Tabs come back with the project, the active one has the accent overline
    *   - Ctrl+S saves the active script (source + re-cook, Play picks it up next time it starts), Ctrl+Shift+S every script, Ctrl+W closes the tab.
    *     Closing an unsaved tab asks SAVE / DON'T SAVE / CANCEL
    *   - Visual Assist keys: Alt+G / F12 definition (locals, functions, fields, required modules, the Surge API in a read only SurgeAPI.lua tab),
    *     Alt+Left/Right back/forward through those jumps, Alt+Up/Down previous/next function, Alt+M functions in the file, Alt+Shift+S symbols of
    *     every script (anywhere), Alt+Shift+F references, Alt+Shift+R rename (scope exact for locals, project wide otherwise), Alt+Shift+Q quick
    *     actions, Alt+Shift+T TODO/FIXME/#hashtags, Ctrl+Shift+V clipboard history, Alt+] / Alt+[ grow/shrink the selection, Ctrl+Tab MRU tab switcher
    *   - Snippets (Scripting/LuaSnippets): prefix + Tab, Tab walks the fields, Esc stops. The name under the cursor is highlighted where it is used
    *   - Autocomplete (Scripting/LuaCompletion, LuaApi, LuaCallRules): opens on '.', ':', two letters or a project string argument, Ctrl+Space by hand;
    *     arrows/Page keys move, Tab/Enter accept, Esc closes. Parameter info after '(' / ',' (Ctrl+Shift+Space)
    *   - Syntax errors are checked while typing (luaL_loadbuffer: compiled, never run): squiggle + line number marker + the status line (click: go to it)
    *   - Project checks (Scripting/LuaDiagnostics, always on) after typing pauses: asset paths, require modules, script names, layers, misspelled
    *     callbacks. Amber squiggles (hover: the message), the status line counts them, F8 / Shift+F8 walk them, Alt+Shift+Q applies a fix.
    *     Saved scripts are checked project wide by the Editor's ScriptChecker: problems go to the Console and block Play
    *   - Drops into the text: an asset inserts its path ("Textures/Hero.png", inside a string without quotes, a script require("...")), a Hierarchy entity
    *     Scene.FindEntity("Name") and an Inspector component header entity.RigidbodyC (Scene.FindEntity("Name").RigidbodyC when that entity doesn't run this script)
    *   - Every open script is its own window, docked into the panel's DockSpace by default: drag a tab to split the view (two scripts side by
    *     side), into the Editor's layout or out onto another monitor (ImGui viewports). imgui.ini remembers where each one docks
    *   - Edits made outside the Editor reload the tab when it has no unsaved changes, otherwise a banner asks. Renames follow the registry
    *   - Ctrl+Wheel / Ctrl+= / Ctrl+- / Ctrl+0 zoom; view and editing options in the status line menu. Tabs and options are per project
    *     (EditorSettings::ScriptEditor), written to EditorSettings.json a second after they change
    * ScriptEditorPanel.cpp: documents, tabs, the text view. ScriptEditorTools.cpp: navigation, references, rename, snippets and the popups
    */
    class ScriptEditorPanel : public IPanel
    {
    public:
        ScriptEditorPanel(); // Both out of line: TextEditor is only complete in the .cpp files
        virtual ~ScriptEditorPanel() override;

        virtual void Init([[maybe_unused]] void* panelInitArgs) override {}
        virtual void OnEvent([[maybe_unused]] Event& e) override {}
        virtual void Render(bool* show) override;
        virtual void Shutdown() override;

        void OpenScript(AssetID id, int line = 0, bool focus = true); // Shows the panel and the tab, line > 0 (1 based) moves the cursor there
        void OpenQuickOpen();                                         // Script search (Alt+Shift+O, Ctrl+P)
        void OpenSymbolSearch();                                      // Functions and globals of every script (Alt+Shift+S)
        void OnProjectSettingsLoaded();                               // Reopens the project's tabs
        void CloseAll();                                              // Without asking, the project is closing
        size_t GetUnsavedCount() const;
        void CollectUnsaved(Vector<UnsavedDocument>& out);
        bool OwnsShortcuts() const { return mOwnsShortcuts; } // Ctrl+S/Z/... belong to the text this frame, not to the scene

        static PanelCode GetStaticCode() { return PanelCode::ScriptEditor; }

    private:
        // "Called by SurgeEngine" over a callback the engine looks up by name (OnUpdate & co)
        struct CallbackHint
        {
            int Line = 0;      // The function's line
            int Column = 0;    // Of its 'function' keyword
            int HintLine = -1; // The blank line above it (over its ---@ annotations), -1: after the code on Line
            const char* Name = "";
            const char* When = "";
        };

        struct Document
        {
            AssetID ID = UUID::INVALID;
            String RelativePath; // Also the chunk name ('@' + path), as in the cooker
            Path AbsolutePath;
            Scope<TextEditor> Editor;
            size_t SavedUndoIndex = 0;
            uint64_t DiskModTime = 0;
            bool External = false; // SurgeAPI.lua: read only, not an asset, never saved with the tabs
            bool CRLF = false;     // Line endings and BOM of the file, written back as they were
            bool BOM = false;
            bool ChangedOnDisk = false; // Edited outside while this tab has unsaved changes
            bool Missing = false;       // Deleted or unregistered: the buffer stays, saving is off
            bool SyntaxCheckPending = true;
            bool TextFocused = false;   // Last frame: the text itself (not its find box) had the keyboard
            int ErrorLine = 0; // 1 based, 0: compiles
            String Error;

            // Reference highlight: recomputed when the name under the cursor changes, after typing pauses
            String HighlightKey;
            size_t HighlightVersion = 0;
            double LastEditTime = 0.0;

            // Engine callback hints: rebuilt when the text changes
            Vector<CallbackHint> CallbackHints;
            size_t CallbackVersion = static_cast<size_t>(-1);

            // Bumped by every change (typing, undo, redo, reload): what the caches compare. The undo index alone repeats after undo + typing
            size_t TextVersion = 0;

            // Completion: the file's definitions for TextVersion, and last frame's cursor (typing detection)
            Vector<LuaSymbols::Symbol> Symbols;
            size_t SymbolsVersion = static_cast<size_t>(-1);
            size_t LastVersion = 0;
            int LastLine = -1;
            int LastColumn = -1;
            int LastLineLength = -1;

            // Project checks: after typing pauses (TextVersion) and when the project changes (the registry/layers hash they were made with)
            Vector<LuaDiagnostics::Diagnostic> Diagnostics;
            size_t DiagnosticsVersion = static_cast<size_t>(-1);
            uint64_t DiagnosticsProject = 0;

            bool IsDirty() const;
        };

        // A place in a script (or SurgeAPI.lua), for the history and the search results
        struct Location
        {
            AssetID Document = UUID::INVALID;
            int Line = 0;
            int Column = 0;
            int Length = 0; // Code points selected when going there
        };

        using SearchItems = Vector<std::pair<String, String>>; // Label, muted detail

        // TextEditor squiggle kinds (ClearSquiggles(kind) leaves the others)
        static constexpr size_t SYNTAX_SQUIGGLE = 0;
        static constexpr size_t REFERENCE_SQUIGGLE = 1; // Background style: the name under the cursor where it is used
        static constexpr size_t DIAGNOSTIC_SQUIGGLE = 2; // Project checks
        static constexpr uint64_t API_DOCUMENT_ID = 0x5355524745415049ull; // "SURGEAPI": the read only SurgeAPI.lua tab, never an asset

        // A filtered list popup (symbols, references, TODOs, clipboard history), Targets parallel to Items when it navigates
        struct SearchPopup
        {
            const char* ID = "";
            String Title;
            const char* Hint = "";
            String Filter;
            int Selection = 0;
            bool OpenRequest = false;
            SearchItems Items;
            Vector<Location> Targets;
        };

        // Snippet fields in the document (absolute positions), Tab walks them in number order and ends on 0
        struct SnippetSession
        {
            AssetID Document = UUID::INVALID;
            Vector<LuaSnippets::Stop> Stops;
            int Current = -1; // Number of the field being edited
        };

        // Documents (ScriptEditorPanel.cpp)
        Document* FindDocument(AssetID id) const;
        Document* GetActiveDocument() const { return FindDocument(mActiveID); }
        Scope<Document> CreateDocument(AssetID id, const String& displayPath, const Path& absolutePath) const;
        bool LoadDocument(Document& document, bool keepCursor);
        String GetSourceText(const Document& document) const; // The file's bytes: its line endings and BOM kept
        bool SaveDocument(Document& document);
        void SaveAll();
        void RequestClose(AssetID id); // Asks first when it has unsaved changes
        void CloseDocument(AssetID id);
        void ActivateDocument(AssetID id, bool focus);
        void TouchMru(AssetID id); // Most recently used first: the Ctrl+Tab order
        void CheckSyntax(Document& document);
        void PollDisk(Document& document); // Renames, deletions and edits made outside the Editor
        String BuildDropText(const Document& document, const ImGuiPayload& payload, bool insideString) const;
        void SetFontSize(float size);
        void StoreTabs() const; // Into the project's EditorSettings, written to EditorSettings.json shortly after
        void MarkSettingsChanged() const; // EditorSettings.json is written once the changes settle (a zoom is many steps)
        ScriptEditorSettings& Settings() const;
        Document* OpenApiDocument(); // SurgeAPI.lua, read only
        void NavigateTo(Document& document, int line, int column, int length); // 0 based, selects length code points
        AssetID FindScriptByModule(const String& module) const; // require() paths: "Scripts.Game.State", "Scripts/Game/State", "State"

        // UI (ScriptEditorPanel.cpp)
        void DrawEmptyState();
        void DrawDocumentHost(); // The DockSpace the documents dock into by default, tab strip styled like the code
        void DrawDocumentWindows(bool& outFocused, bool& outHovered); // One window per document: split, dock anywhere, float (viewports)
        void DrawTabMenu(Document& document, Vector<AssetID>& outClosed);
        void DrawDocument(Document& document);
        void DrawDiskBanner(Document& document);
        void DrawStatusLine(Document& document);
        void DrawIndentGuides(Document& document, ImGuiWindow* textWindow); // Into the editor's child window, after it rendered
        void DrawCallbackHints(Document& document, ImGuiWindow* textWindow); // Same, after the code font is popped (the hover tooltip uses the UI font)
        void DrawOptionsMenu();
        void DrawQuickOpen();
        void DrawMethodList();
        void DrawClosePrompt();
        void UpdateTabSwitcher(bool focused);
        void DrawTabSwitcher();
        // Filter box + list inside an open popup: arrows move, Enter/click picks. Returns the picked item's index in items, -1 otherwise
        int DrawSearchList(const char* hint, String& filter, int& selection, const SearchItems& items);
        void HandleShortcuts();
        void HandleZoom(bool hovered);
        void UpdateNavWindowingKeys(); // ImGui's own Ctrl+Tab window switcher is off while the Script Editor uses Ctrl+Tab

        // Navigation (ScriptEditorTools.cpp)
        bool WordAtCursor(const Document& document, String& outName, String& outQualifier, int& outBegin, int& outEnd) const; // Qualifier: the name before '.'/':'
        void GoToDefinition(Document& document);
        bool GoToInScript(AssetID id, const String& name); // A module's member: its function or field definition
        void OpenMethodList(Document& document);
        void GoToAdjacentFunction(Document& document, bool next);
        Location CurrentLocation() const;
        void PushHistory();                        // Before a jump: Alt+Left comes back here
        bool GoToLocation(const Location& location); // Opens the script when needed
        void GoBack();
        void GoForward();

        // References, rename, quick actions (ScriptEditorTools.cpp)
        void RefreshIndex();
        // Uses of name in one source: a local only inside its scope, a global/field everywhere it isn't shadowed by a local
        static Vector<LuaSymbols::Occurrence> ScopedOccurrences(const String& source, const Vector<LuaSymbols::Symbol>& symbols, const String& name, bool member, int line, bool& outLocal);
        // Every use of the name under the cursor: this file for a local, every script otherwise. False (and a status message) when there is nothing to look for
        bool CollectReferences(Document& document, String& outName, Vector<Location>& outLocations, bool& outLocal);
        void FindReferences(Document& document);
        void OpenRename(Document& document);
        void ApplyRename();
        void OpenQuickActions(Document& document);
        void CreateFunction(Document& document, const String& name);
        void UpdateReferenceHighlight(Document& document);

        // Project checks (ScriptEditorTools.cpp)
        void UpdateDiagnostics(Document& document);
        const LuaDiagnostics::Diagnostic* FindDiagnostic(const Document& document, int line, int column) const; // The one covering a position
        const LuaDiagnostics::Diagnostic* NextDiagnostic(const Document& document, bool forward) const;         // From the cursor, wraps around
        void GoToDiagnostic(Document& document, bool forward);                                                  // F8 / Shift+F8, selects it
        void ApplyFix(Document& document, const LuaDiagnostics::Diagnostic& diagnostic);

        // Autocomplete and parameter info (ScriptEditorTools.cpp)
        struct CompletionState
        {
            bool Open = false;
            bool RequestOpen = false; // Ctrl+Space this frame
            AssetID Document = UUID::INVALID;
            int Line = -1;
            LuaCompletion::Context Context;
            Vector<LuaCompletion::Item> Items;
            int Selected = 0;
            int Scroll = 0;         // First visible row
            ImVec2 Min = { 0.0f, 0.0f }; // The list on screen last frame (mouse)
            ImVec2 Max = { 0.0f, 0.0f };
            bool WheelOwned = false;
        };

        struct ParameterInfoState
        {
            bool Visible = false;
            bool RequestOpen = false; // Ctrl+Shift+Space, an accepted function
            AssetID Document = UUID::INVALID;
            int Line = -1;
            int OpenColumn = 0;
            int Argument = 0;
            LuaCompletion::Signature Signature;
        };

        struct CachedModule
        {
            uint64_t ModTime = 0;
            Vector<LuaSymbols::Symbol> Symbols;
        };

        const Vector<LuaSymbols::Symbol>& DocumentSymbols(Document& document); // Parsed again only when TextVersion changed
        const Vector<LuaSymbols::Symbol>* ModuleSymbols(const String& module);  // A required script (its tab's text when open)
        LuaCompletion::Environment MakeEnvironment(Document& document, int line);
        void HandleCompletionKeys(Document& document); // Before the editor: the open popup's keys and clicks, Ctrl+Space, Ctrl+Shift+Space
        void UpdateCompletion(Document& document, ImWchar typed); // After the editor: opens on typing, filters, closes
        void GatherCompletion(Document& document);
        void GatherStringValues(const LuaCompletion::Context& context, Vector<LuaCompletion::Item>& outItems);
        void AcceptCompletion(Document& document, int index);
        void CloseCompletion();
        void UpdateParameterInfo(Document& document, ImWchar typed);
        void DrawCompletion(Document& document);
        void DrawParameterInfo(Document& document);
        ImWchar DetectTyping(Document& document);

        // Quick info: SurgeAPI.lua's documentation of the name the mouse rests on (ScriptEditorTools.cpp)
        struct QuickInfoState
        {
            AssetID Document = UUID::INVALID;
            int Line = -1; // The name under the mouse, -1: none
            int Start = 0;
            size_t TextVersion = 0;
            double Since = 0.0;    // ImGui time the mouse came onto it
            bool Resolved = false; // Described once the delay passed
            bool Valid = false;    // Something to show
            LuaCompletion::QuickInfo Info;
        };
        void UpdateQuickInfo(Document& document, ImGuiWindow* textWindow); // After the editor rendered
        void DrawQuickInfo(Document& document); // The character typed this frame (one code point inserted before the cursor), 0 otherwise

        // Snippets, clipboard, TODOs (ScriptEditorTools.cpp)
        bool HandleSnippetTab(Document& document); // Before the editor sees Tab: expands a prefix or moves to the next field. True consumes the key
        bool ExpandSnippet(Document& document);
        bool AdvanceSnippet(Document& document);
        void SelectSnippetStop(Document& document, const LuaSnippets::Stop& stop);
        void RecordClipboard();
        void OpenClipboardHistory(Document& document);
        void OpenTodoList();

        // Find in Files (Ctrl+Shift+F, ScriptEditorTools.cpp): every script's text (open tabs: their unsaved text), results as you type
        struct FindInFilesState
        {
            bool OpenRequest = false;
            String Query;
            bool MatchCase = false;
            bool WholeWord = false;
            String SearchedQuery; // What Results were found for
            bool SearchedCase = false;
            bool SearchedWord = false;
            double EditedAt = 0.0; // The search runs when typing pauses
            int Selection = 0;
            Vector<Location> Results;
            SearchItems Items; // The line, "Player.lua:12"
            size_t Scripts = 0; // With a result
            bool Truncated = false;
        };
        void OpenFindInFiles();
        void RunFindInFiles();
        void DrawFindInFiles();

        // Popups (ScriptEditorTools.cpp)
        void DrawToolPopups();
        int DrawSearchPopup(SearchPopup& popup); // Returns the picked item's index, -1 otherwise
        void DrawRename();
        void DrawQuickActions();
        void DrawHelp();

    private:
        Vector<Scope<Document>> mDocuments;
        Vector<AssetID> mMru;
        AssetID mActiveID = UUID::INVALID;      // Tab drawn last frame
        AssetID mSelectRequest = UUID::INVALID; // Tab brought to front next frame
        bool mOwnsShortcuts = false;
        bool mFocusWindow = false;
        ImGuiID mDocumentDockID = 0; // The host's DockSpace, new document windows dock into it
        bool mWheelOwned = false; // Ctrl+Wheel zooms instead of scrolling
        int mPaletteTheme = -1;   // EditorUI::Theme the documents' palette was made for
        double mNextDiskPoll = 0.0;
        mutable double mSaveSettingsAt = -1.0; // ImGui time EditorSettings.json is written at, < 0: nothing changed
        ImVec2 mWindowCenter = { 0.0f, 0.0f }; // The panel's center (screen space, the main viewport's while hidden): popups and the tab switcher show there

        // Tabs closed with unsaved changes, asked one at a time
        Vector<AssetID> mCloseQueue;
        bool mOpenClosePrompt = false;

        // Script search (Alt+Shift+O, Ctrl+P)
        bool mOpenQuickOpen = false;
        String mQuickFilter;
        int mQuickSelection = 0;
        Vector<AssetID> mQuickIDs; // Every registered script, parallel to mQuickItems
        SearchItems mQuickItems;

        // Functions in the file (Alt+M)
        bool mOpenMethods = false;
        String mMethodFilter;
        int mMethodSelection = 0;
        AssetID mMethodsDocument = UUID::INVALID;
        Vector<LuaSymbols::Symbol> mMethods;
        SearchItems mMethodItems;

        // Ctrl+Tab switcher, open while Ctrl is held
        bool mSwitcherOpen = false;
        int mSwitcherIndex = 0; // Into mMru

        // Navigation history (Alt+Left / Alt+Right)
        Vector<Location> mBackStack;
        Vector<Location> mForwardStack;

        // Project wide tools
        ScriptIndex mIndex;
        SearchPopup mSymbolPopup;
        SearchPopup mReferencePopup;
        SearchPopup mTodoPopup;
        SearchPopup mClipboardPopup;
        Vector<String> mClipboardHistory; // Newest first
        AssetID mClipboardDocument = UUID::INVALID;

        // Rename (Alt+Shift+R)
        bool mOpenRename = false;
        String mRenameFrom;
        String mRenameTo;
        String mRenameScope; // "local in Player.lua", "3 scripts"
        Vector<Location> mRenameTargets;
        SearchItems mRenameItems; // Preview: the line of each use, its script:line

        // Quick actions (Alt+Shift+Q)
        bool mOpenQuickActions = false;
        AssetID mQuickActionsDocument = UUID::INVALID;
        String mQuickActionsName;
        bool mQuickActionsCanCreate = false; // An undefined call: "Create function"
        Vector<LuaDiagnostics::Diagnostic> mQuickActionsFixes; // Project check fixes at the cursor
        ImVec2 mQuickActionsPosition = { 0.0f, 0.0f };
        int mQuickActionsSelection = 0; // Row Up/Down moved to, Enter runs it (the popup has no ImGui keyboard navigation, see NO_NAV)

        // Help (F2, the status line menu)
        bool mOpenHelp = false;
        String mHelpFilter;

        SnippetSession mSnippet;
        FindInFilesState mFind;

        // Autocomplete
        CompletionState mCompletion;
        ParameterInfoState mParameterInfo;
        QuickInfoState mQuickInfo;
        std::unordered_map<String, int> mCompletionUsage; // Accepted labels: picked more often, ranked higher (this session)
        std::unordered_map<uint64_t, CachedModule> mModuleCache;
        SearchItems mWidgetNames; // Completion of FindWidget("..."): name, layout file
        uint64_t mWidgetNamesVersion = UINT64_MAX;
        double mWidgetNamesTime = 0.0;

        // ImGui's window switcher keys, restored when the Script Editor lets go of Ctrl+Tab
        int mNavWindowingNext = 0;
        int mNavWindowingPrev = 0;
        bool mNavWindowingSaved = false;
    };
} // namespace Surge
