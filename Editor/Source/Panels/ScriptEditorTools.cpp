// Copyright (c) - SurgeTechnologies - All rights reserved
// ScriptEditorPanel, second half: Visual Assist style navigation, references, rename, quick actions, snippets, clipboard history,
// the TODO list, the symbol search and the help popup
#include "Panels/ScriptEditorPanel.hpp"
#include "Scripting/LuaCallRules.hpp"
#include "Scripting/ScriptLanguage.hpp"
#include "Asset/AssetDatabase.hpp"
#include "Editor.hpp"
#include "Settings/EditorSettings.hpp"
#include "StatusBar/EditorStatusBar.hpp"
#include "Utility/EditorUI.hpp"

#include "Surge/Asset/AssetManager.hpp"
#include "Surge/Core/Core.hpp"
#include "Surge/ECS/Scene.hpp"
#include "Surge/ECS/Components/Components.hpp"
#include "Surge/Graphics/UISystem/UILayout.hpp"
#include "Surge/Utility/Filesystem.hpp"
#include "SurgeReflect/Enum.hpp"

#include <TextEditor.h>
#include <imgui_internal.h>
#include <imgui_stdlib.h>
#include <algorithm>
#include <cctype>
#include <format>
#include <iterator>
#include <map>
#include <set>
#include <span>

namespace Surge
{
    namespace
    {
        namespace Colors = EditorUI::Colors;
        using EditorUI::ToU32;
        using LuaSymbols::Occurrence;
        using LuaSymbols::Symbol;
        using LuaSymbols::SymbolKind;

        constexpr const char* RENAME_NAME = "Rename###ScriptRename";
        constexpr const char* QUICK_ACTIONS_NAME = "##ScriptQuickActions";
        constexpr const char* HELP_NAME = "Script Editor: Shortcuts and Snippets###ScriptHelp";
        constexpr size_t MAX_HISTORY = 64;
        constexpr size_t MAX_CLIPBOARD = 16;
        constexpr double HIGHLIGHT_DELAY = 0.25; // Seconds after the last edit
        constexpr size_t PREVIEW_LENGTH = 90;    // Characters of a line shown in a result list
        constexpr int COMPLETION_ROWS = 10;       // Visible at once, the rest scrolls
        constexpr float COMPLETION_PADDING = 4.0f;
        constexpr double QUICK_INFO_DELAY = 0.45; // Seconds the mouse rests on a name
        constexpr double FIND_DELAY = 0.15;       // Seconds after the last keystroke before Find in Files searches
        constexpr size_t MAX_FIND_RESULTS = 2000;
        constexpr double WIDGET_NAMES_LIFETIME = 5.0; // Seconds the widget name cache is trusted (the UI Editor renames widgets without a registry change)
        constexpr double DIAGNOSTICS_DELAY = 0.5; // Seconds after the last edit before the project checks run again
        constexpr float QUICK_INFO_WIDTH = 520.0f;
        constexpr float COMPLETION_FONT_SIZE = 15.0f;
        constexpr float CompletionRowHeight() { return COMPLETION_FONT_SIZE + 8.0f; }

        String FileName(const String& path) { return Path(path).filename().string(); }

        int CodePointCount(std::string_view text)
        {
            return static_cast<int>(std::count_if(text.begin(), text.end(), [](char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; }));
        }

        constexpr bool IsNameGlyph(ImWchar c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c >= 0x80; }

        String ToLower(String text)
        {
            std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return text;
        }

        // "Player:Update", "Utils.Clamp", "OnUpdate"
        String FunctionLabel(const Symbol& symbol)
        {
            if(symbol.Qualifier.empty())
                return symbol.Name;
            return symbol.Qualifier + (symbol.Method ? ":" : ".") + symbol.Name;
        }

        bool IsIdentifier(const String& name)
        {
            if(name.empty() || LuaSymbols::IsKeyword(name))
                return false;
            const unsigned char first = static_cast<unsigned char>(name[0]);
            if(!(std::isalpha(first) || first == '_'))
                return false;
            return std::all_of(name.begin(), name.end(), [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; });
        }

        // One line of a source, trimmed and shortened for a result list
        String PreviewLine(std::string_view source, int line)
        {
            size_t start = 0;
            for(int i = 0; i < line && start != std::string_view::npos; i++)
            {
                start = source.find('\n', start);
                if(start != std::string_view::npos)
                    start++;
            }
            if(start == std::string_view::npos || start > source.size())
                return {};
            size_t end = source.find('\n', start);
            std::string_view text = source.substr(start, (end == std::string_view::npos ? source.size() : end) - start);
            while(!text.empty() && (text.front() == ' ' || text.front() == '\t'))
                text.remove_prefix(1);
            while(!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r'))
                text.remove_suffix(1);
            String result(text.substr(0, PREVIEW_LENGTH));
            if(text.size() > PREVIEW_LENGTH)
                result += "...";
            return result;
        }

        const EditorUI::Colors::Code::Palette& CodePalette() { return EditorUI::GetTheme() == EditorUI::Theme::LIGHT ? Colors::Code::Light : Colors::Code::Dark; }

        // -------------------- Help content (F2, the status line menu)
        struct HelpRow
        {
            const char* Keys;
            const char* Action;
        };

        struct HelpSection
        {
            const char* Title;
            std::span<const HelpRow> Rows;
        };

        constexpr HelpRow OPEN_ROWS[] = {
            { "Alt+Shift+O / Ctrl+P", "Open a script (Alt+Shift+O works anywhere in the Editor)" },
            { "Alt+Shift+S", "Find a symbol: the functions and globals of every script (anywhere in the Editor)" },
            { "Alt+M", "The functions in this file" },
            { "Alt+Shift+T", "TODO, FIXME, HACK, BUG, NOTE and #hashtags in the comments of every script" },
            { "Ctrl+F", "Find and replace in this file" },
            { "Ctrl+G / Alt+Enter", "Find the next match / a cursor at every match" },
            { "Ctrl+Shift+F", "Find in Files: every script of the project (open tabs with their unsaved text), match case / whole word, results as you type" },
        };
        constexpr HelpRow NAVIGATION_ROWS[] = {
            { "Alt+G / F12", "Go to the definition under the cursor: locals, functions, fields, required modules, the Surge API (read only SurgeAPI.lua)" },
            { "Alt+Left / Alt+Right", "Back / forward through the places you jumped from" },
            { "Alt+Up / Alt+Down", "Previous / next function" },
            { "Alt+Shift+F", "Find references: this file for a local, every script otherwise" },
            { "Ctrl+Tab (hold Ctrl)", "Switch tabs in the order you used them: Tab / Shift+Tab move, releasing Ctrl opens, Esc cancels" },
            { "Ctrl+Up / Ctrl+Down", "Top / bottom of the file" },
            { "Ctrl+Left / Ctrl+Right", "Word left / right (+Shift: select)" },
            { "Middle mouse", "Pan the text" },
        };
        constexpr HelpRow COMPLETION_ROWS_HELP[] = {
            { "Typing . or :", "Members of what's before it: Surge API types (entity.TransformC.), required modules, the file's tables, Properties, self" },
            { "Typing two letters", "Locals, parameters, the file's functions, Surge and Lua globals, keywords, snippets (CamelHumps: gtc finds GetTouchCount)" },
            { "Inside a string argument", "Project names: Scene.Load(\"  scenes, Particles.Play(\"  effects, require(\"  modules, FindEntity(\"  entities, FindWidget(\"  widgets, GetLayer(\"  layers" },
            { "Ctrl+Space", "Open the list by hand" },
            { "Up / Down, Page Up / Page Down", "Move in the list (or the mouse wheel)" },
            { "Tab / Enter (or a click)", "Accept: functions get (), a method picked after '.' becomes ':'" },
            { "Esc", "Close the list / the parameter info" },
            { "Typing ( or , / Ctrl+Shift+Space", "Parameter info: the signature, the argument you're on and its description" },
            { "F8 / Shift+F8", "Next / previous problem (amber squiggles, hover for the message): asset paths, require modules, script names, layers, misspelled callbacks, undefined globals, unknown members of Surge types, too many arguments" },
            { "Mouse over a name", "Quick info: signature, type and docs: SurgeAPI.lua for Surge, your --- comments for your functions, fields, modules and locals" },
            { "---@class / ---@field / ---@param / ---@return / ---@type", "Annotate your scripts (LuaLS syntax, like SurgeAPI.lua): your types get completion, parameter info, quick info and Alt+G in every script" },
        };
        constexpr HelpRow REFACTOR_ROWS[] = {
            { "Alt+Shift+R", "Rename: exact for locals and parameters, every script for functions, globals and fields (one undo step per script)" },
            { "Alt+Shift+Q", "Quick actions at the cursor, with Create function for a call to something undefined and the project check's fix" },
        };
        constexpr HelpRow EDIT_ROWS[] = {
            { "Prefix + Tab", "Expand a snippet (list below): Tab walks its fields, Esc stops" },
            { "Ctrl+Shift+V", "Paste from the clipboard history (the last 16 copies)" },
            { "Ctrl+/", "Toggle line comments" },
            { "Alt+Shift+Up / Alt+Shift+Down", "Move the lines up / down" },
            { "Ctrl+Enter / Ctrl+Shift+Enter", "Insert a line below / above" },
            { "Tab / Shift+Tab (selection), Ctrl+] / Ctrl+[", "Indent / outdent" },
            { "Ctrl+Shift+K", "Delete the lines" },
            { "Ctrl+Backspace / Ctrl+Delete", "Delete the word left / right" },
            { "Ctrl+X / Ctrl+C (nothing selected)", "Cut / copy the line" },
            { "Ctrl+Z / Ctrl+Y, Ctrl+Shift+Z", "Undo / redo" },
            { "Insert", "Overwrite mode" },
        };
        constexpr HelpRow SELECTION_ROWS[] = {
            { "Alt+] / Alt+[  (Alt+Shift+Right / Left)", "Grow / shrink the selection: word, bracket contents, brackets" },
            { "Ctrl+D / Ctrl+Alt+D", "A cursor at the next occurrence / the next whole word" },
            { "Ctrl+Shift+D", "A cursor at every occurrence" },
            { "Ctrl+Click", "Add a cursor" },
            { "Double / triple click", "Select the word / the line (on a bracket: its block)" },
            { "Ctrl+A", "Select all" },
            { "Esc", "Back to one cursor" },
        };
        constexpr HelpRow FILE_ROWS[] = {
            { "Ctrl+S / Ctrl+Shift+S", "Save the script (re-cooked, Play picks it up next time) / save all" },
            { "Ctrl+W", "Close the tab (unsaved: SAVE / DON'T SAVE / CANCEL)" },
            { "Right click a tab", "Save, close others, copy the path, show in the Content Browser" },
        };
        constexpr HelpRow VIEW_ROWS[] = {
            { "Ctrl+Wheel, Ctrl+= / Ctrl+-", "Zoom" },
            { "Ctrl+0", "Default zoom" },
            { "F2, or the status line menu (...)", "This list (the menu also opens a script and Find in Files)" },
            { "... (status line)", "Line numbers, indent guides, reference highlight, word wrap, minimap, whitespace, spacing, tab size and more" },
        };
        constexpr HelpRow DROP_ROWS[] = {
            { "Drop an asset", "Its path in quotes (inside a string: without), a script: require(\"...\")" },
            { "Drop a Hierarchy entity", "Scene.FindEntity(\"Name\"), or entity when it runs this script" },
            { "Drop an Inspector component header", "entity.RigidbodyC, or Scene.FindEntity(\"Name\").RigidbodyC" },
        };
        constexpr HelpSection HELP_SECTIONS[] = {
            { "OPEN AND SEARCH", OPEN_ROWS },
            { "NAVIGATION", NAVIGATION_ROWS },
            { "AUTOCOMPLETE", COMPLETION_ROWS_HELP },
            { "REFACTORING", REFACTOR_ROWS },
            { "EDITING", EDIT_ROWS },
            { "SELECTION AND CURSORS", SELECTION_ROWS },
            { "FILES AND TABS", FILE_ROWS },
            { "VIEW", VIEW_ROWS },
            { "DRAG AND DROP", DROP_ROWS },
        };

        bool Matches(const String& needle, const char* a, const char* b)
        {
            return needle.empty() || ToLower(a).find(needle) != String::npos || ToLower(b).find(needle) != String::npos;
        }
    } // namespace

    //////////////////////////////////////////////////////////////////////////
    // Navigation
    //////////////////////////////////////////////////////////////////////////

    bool ScriptEditorPanel::WordAtCursor(const Document& document, String& outName, String& outQualifier, int& outBegin, int& outEnd) const
    {
        const TextEditor& editor = *document.Editor;
        const TextEditor::DocPos cursor = editor.GetMainCursorPosition();
        const std::vector<ImWchar> glyphs = editor.GetLineCodePoints(cursor.line);

        size_t at = std::min(cursor.index, glyphs.size());
        if(at == glyphs.size() || !IsNameGlyph(glyphs[at]))
        {
            if(at == 0 || !IsNameGlyph(glyphs[at - 1]))
                return false;
            at--;
        }
        size_t begin = at;
        size_t end = at;
        while(begin > 0 && IsNameGlyph(glyphs[begin - 1]))
            begin--;
        while(end < glyphs.size() && IsNameGlyph(glyphs[end]))
            end++;
        if(glyphs[begin] >= '0' && glyphs[begin] <= '9')
            return false; // A number

        auto toString = [&glyphs](size_t from, size_t to) {
            String text;
            for(size_t i = from; i < to; i++)
                text.push_back(glyphs[i] < 0x80 ? static_cast<char>(glyphs[i]) : '?');
            return text;
        };
        outName = toString(begin, end);
        outBegin = static_cast<int>(begin);
        outEnd = static_cast<int>(end);

        // The name before a '.' or ':' (not '..')
        outQualifier.clear();
        size_t q = begin;
        while(q > 0 && glyphs[q - 1] == ' ')
            q--;
        if(q > 0 && (glyphs[q - 1] == '.' || glyphs[q - 1] == ':') && !(q > 1 && glyphs[q - 2] == '.'))
        {
            size_t qualifierEnd = q - 1;
            while(qualifierEnd > 0 && glyphs[qualifierEnd - 1] == ' ')
                qualifierEnd--;
            size_t qualifierBegin = qualifierEnd;
            while(qualifierBegin > 0 && IsNameGlyph(glyphs[qualifierBegin - 1]))
                qualifierBegin--;
            outQualifier = toString(qualifierBegin, qualifierEnd);
            if(outQualifier.empty())
                outQualifier = "?"; // f().x, t[1].x: a member, receiver unknown
        }
        return true;
    }

    void ScriptEditorPanel::GoToDefinition(Document& document)
    {
        String name, qualifier;
        int begin = 0, end = 0;
        if(!WordAtCursor(document, name, qualifier, begin, end) || LuaSymbols::IsKeyword(name))
            return;

        TextEditor& editor = *document.Editor;
        const Vector<Symbol> symbols = LuaSymbols::Parse(editor.GetText());
        const int line = static_cast<int>(editor.GetMainCursorPosition().line);
        const Symbol* found = nullptr;
        if(qualifier.empty())
            found = LuaSymbols::FindVisible(symbols, name, line);
        else
        {
            // self.X inside function Player:Update looks at Player's members, then at self.X assignments
            String owner = qualifier;
            if(qualifier == "self")
            {
                const Symbol* method = LuaSymbols::FindEnclosingFunction(symbols, line);
                if(method && !method->Qualifier.empty())
                    owner = method->Qualifier;
            }
            found = LuaSymbols::FindMember(symbols, owner, name);
            if(!found && qualifier == "self")
                found = LuaSymbols::FindMember(symbols, "self", name);

            // local State = require("Scripts.Game.State"): State.X lives in that script
            if(!found)
            {
                const Symbol* local = LuaSymbols::FindVisible(symbols, qualifier, line);
                if(local && !local->Module.empty())
                {
                    const AssetID module = FindScriptByModule(local->Module);
                    if(module.IsValid())
                    {
                        PushHistory();
                        GoToInScript(module, name);
                        return;
                    }
                }
            }
        }

        if(found)
        {
            PushHistory();
            NavigateTo(document, found->Line, found->Column, CodePointCount(found->Name));
            return;
        }

        // A typed receiver (---@type, ---@param, a Surge value): the member of its class, Surge's or the project's
        String apiQualifier = (qualifier == "self" || qualifier == "?") ? String() : qualifier;
        if(!qualifier.empty())
        {
            const LuaCompletion::Context context = LuaCompletion::Analyze(editor.GetLineCodePoints(static_cast<size_t>(line)), end);
            if(context.Kind == LuaCompletion::Mode::MEMBER && !context.Receiver.empty())
            {
                const LuaCompletion::TypeRef type = LuaCompletion::Resolve(MakeEnvironment(document, line), context.Receiver, context.ReceiverCalls);
                if(type.Kind == LuaCompletion::TypeRef::Category::API && LuaApi::FindMember(type.Name, name))
                    apiQualifier = type.Name;
            }
        }

        // The Surge API, opened read only at its definition; a project ---@class or member, in its script
        if(const LuaApi::Definition* api = LuaApi::FindDefinition(apiQualifier, name))
        {
            PushHistory();
            if(api->Script != 0)
            {
                const AssetID script(api->Script);
                const int targetLine = api->Line;
                OpenScript(script, targetLine + 1);
                if(Document* target = FindDocument(script))
                {
                    const size_t column = target->Editor->GetLineText(static_cast<size_t>(targetLine)).find(name);
                    NavigateTo(*target, targetLine, column == String::npos ? 0 : static_cast<int>(column), column == String::npos ? 0 : CodePointCount(name));
                }
                return;
            }
            if(Document* apiDocument = OpenApiDocument())
            {
                const size_t column = apiDocument->Editor->GetLineText(static_cast<size_t>(api->Line)).find(name);
                NavigateTo(*apiDocument, api->Line, column == String::npos ? 0 : static_cast<int>(column), column == String::npos ? 0 : CodePointCount(name));
            }
            return;
        }
        EditorStatusBar::Get().Notify(Severity::Warn, std::format("No definition found for '{}'", qualifier.empty() ? name : qualifier + "." + name), 3.0f);
    }

    bool ScriptEditorPanel::GoToInScript(AssetID id, const String& name)
    {
        OpenScript(id);
        Document* document = FindDocument(id);
        if(!document)
            return false;

        // The module's table member (function M.Name, M.Name = ...) or a global it exports
        const Vector<Symbol> symbols = LuaSymbols::Parse(document->Editor->GetText());
        for(const Symbol& symbol : symbols)
        {
            if(!symbol.Local && symbol.Name == name && symbol.Kind != SymbolKind::PARAMETER)
            {
                NavigateTo(*document, symbol.Line, symbol.Column, CodePointCount(symbol.Name));
                return true;
            }
        }
        EditorStatusBar::Get().Notify(Severity::Warn, std::format("'{}' is not defined in {}", name, FileName(document->RelativePath)), 3.0f);
        return true; // The module is open, which is the closest thing
    }

    void ScriptEditorPanel::OpenMethodList(Document& document)
    {
        const Vector<Symbol> symbols = LuaSymbols::Parse(document.Editor->GetText());
        const Symbol* enclosing = LuaSymbols::FindEnclosingFunction(symbols, static_cast<int>(document.Editor->GetMainCursorPosition().line));

        mMethods.clear();
        mMethodItems.clear();
        mMethodSelection = 0;
        for(const Symbol& symbol : symbols)
        {
            if(symbol.Kind != SymbolKind::FUNCTION)
                continue;
            if(&symbol == enclosing)
                mMethodSelection = static_cast<int>(mMethods.size()); // Starts on the function the cursor is in
            mMethodItems.emplace_back(FunctionLabel(symbol), std::format("{}   line {}", symbol.Signature, symbol.Line + 1));
            mMethods.push_back(symbol);
        }
        mMethodFilter.clear();
        mMethodsDocument = document.ID;
        mOpenMethods = true;
    }

    void ScriptEditorPanel::GoToAdjacentFunction(Document& document, bool next)
    {
        // Inside a function, previous goes to its own header first, like Visual Assist
        const Vector<Symbol> symbols = LuaSymbols::Parse(document.Editor->GetText());
        const int line = static_cast<int>(document.Editor->GetMainCursorPosition().line);
        const Symbol* target = nullptr;
        for(const Symbol& symbol : symbols)
        {
            if(symbol.Kind != SymbolKind::FUNCTION)
                continue;
            if(next && symbol.Line > line && (!target || symbol.Line < target->Line))
                target = &symbol;
            else if(!next && symbol.Line < line && (!target || symbol.Line > target->Line))
                target = &symbol;
        }
        if(target)
            NavigateTo(document, target->Line, target->Column, CodePointCount(target->Name));
    }

    ScriptEditorPanel::Location ScriptEditorPanel::CurrentLocation() const
    {
        const Document* document = GetActiveDocument();
        if(!document)
            return {};
        const TextEditor::DocPos cursor = document->Editor->GetMainCursorPosition();
        return { document->ID, static_cast<int>(cursor.line), static_cast<int>(cursor.index), 0 };
    }

    void ScriptEditorPanel::PushHistory()
    {
        const Location location = CurrentLocation();
        if(!location.Document.IsValid())
            return;
        const bool same = !mBackStack.empty() && mBackStack.back().Document == location.Document && mBackStack.back().Line == location.Line;
        if(!same)
            mBackStack.push_back(location);
        if(mBackStack.size() > MAX_HISTORY)
            mBackStack.erase(mBackStack.begin());
        mForwardStack.clear();
    }

    bool ScriptEditorPanel::GoToLocation(const Location& location)
    {
        Document* document = FindDocument(location.Document);
        if(!document)
        {
            if(location.Document == AssetID(UUID(API_DOCUMENT_ID)))
                document = OpenApiDocument();
            else
            {
                OpenScript(location.Document);
                document = FindDocument(location.Document);
            }
        }
        else
            ActivateDocument(location.Document, true);

        if(!document)
            return false;
        NavigateTo(*document, location.Line, location.Column, location.Length);
        return true;
    }

    void ScriptEditorPanel::GoBack()
    {
        while(!mBackStack.empty())
        {
            const Location target = mBackStack.back();
            mBackStack.pop_back();
            const Location current = CurrentLocation();
            if(GoToLocation(target)) // A script deleted since is skipped
            {
                if(current.Document.IsValid())
                    mForwardStack.push_back(current);
                return;
            }
        }
    }

    void ScriptEditorPanel::GoForward()
    {
        while(!mForwardStack.empty())
        {
            const Location target = mForwardStack.back();
            mForwardStack.pop_back();
            const Location current = CurrentLocation();
            if(GoToLocation(target))
            {
                if(current.Document.IsValid())
                    mBackStack.push_back(current);
                return;
            }
        }
    }

    //////////////////////////////////////////////////////////////////////////
    // References, rename, quick actions
    //////////////////////////////////////////////////////////////////////////

    void ScriptEditorPanel::RefreshIndex()
    {
        mIndex.Refresh([this](AssetID id, String& outText) {
            const Document* document = FindDocument(id);
            if(!document || document->External)
                return false;
            outText = document->Editor->GetText();
            return true;
        });
    }

    Vector<Occurrence> ScriptEditorPanel::ScopedOccurrences(const String& source, const Vector<Symbol>& symbols, const String& name, bool member, int line, bool& outLocal)
    {
        outLocal = false;
        Vector<Occurrence> result;
        const Vector<Occurrence> all = LuaSymbols::FindOccurrences(source, name);
        if(member) // Fields and methods: every .name / :name (the receiver's type is unknown)
        {
            std::copy_if(all.begin(), all.end(), std::back_inserter(result), [](const Occurrence& occurrence) { return occurrence.Member; });
            return result;
        }

        const Symbol* local = line >= 0 ? LuaSymbols::FindVisible(symbols, name, line) : nullptr;
        if(local && local->Local)
        {
            // Only where this same local is the one visible: an inner local of the same name is another variable
            outLocal = true;
            for(const Occurrence& occurrence : all)
            {
                if(!occurrence.Member && occurrence.Line >= local->Line && occurrence.Line <= local->ScopeEnd && LuaSymbols::FindVisible(symbols, name, occurrence.Line) == local)
                    result.push_back(occurrence);
            }
            return result;
        }

        for(const Occurrence& occurrence : all) // A global: wherever no local of that name shadows it
        {
            const Symbol* visible = occurrence.Member ? nullptr : LuaSymbols::FindVisible(symbols, name, occurrence.Line);
            if(!occurrence.Member && !(visible && visible->Local))
                result.push_back(occurrence);
        }
        return result;
    }

    bool ScriptEditorPanel::CollectReferences(Document& document, String& outName, Vector<Location>& outLocations, bool& outLocal)
    {
        String qualifier;
        int begin = 0, end = 0;
        if(!WordAtCursor(document, outName, qualifier, begin, end) || LuaSymbols::IsKeyword(outName))
        {
            EditorStatusBar::Get().Notify(Severity::Warn, "Put the cursor on a name first", 3.0f);
            return false;
        }

        const bool member = !qualifier.empty();
        const String text = document.Editor->GetText();
        const Vector<Symbol> symbols = LuaSymbols::Parse(text);
        const int line = static_cast<int>(document.Editor->GetMainCursorPosition().line);
        const int length = CodePointCount(outName);
        outLocations.clear();

        const Vector<Occurrence> here = ScopedOccurrences(text, symbols, outName, member, line, outLocal);
        if(outLocal || document.External)
        {
            for(const Occurrence& occurrence : here)
                outLocations.push_back({ document.ID, occurrence.Line, occurrence.Column, length });
            return true;
        }

        RefreshIndex();
        for(const ScriptIndex::Script& script : mIndex.GetScripts())
        {
            bool local = false;
            for(const Occurrence& occurrence : ScopedOccurrences(script.Source, script.Symbols, outName, member, -1, local))
                outLocations.push_back({ script.ID, occurrence.Line, occurrence.Column, length });
        }
        return true;
    }

    void ScriptEditorPanel::FindReferences(Document& document)
    {
        String name;
        Vector<Location> locations;
        bool local = false;
        if(!CollectReferences(document, name, locations, local))
            return;
        if(locations.empty())
        {
            EditorStatusBar::Get().Notify(Severity::Warn, std::format("No uses of '{}' found", name), 3.0f);
            return;
        }

        const String text = document.Editor->GetText();
        mReferencePopup.Items.clear();
        for(const Location& location : locations)
        {
            const ScriptIndex::Script* script = location.Document == document.ID ? nullptr : mIndex.Find(location.Document);
            const String& source = script ? script->Source : text;
            const String& path = script ? script->RelativePath : document.RelativePath;
            mReferencePopup.Items.emplace_back(PreviewLine(source, location.Line), std::format("{}:{}", FileName(path), location.Line + 1));
        }
        mReferencePopup.Targets = std::move(locations);
        mReferencePopup.ID = "##ScriptReferences";
        mReferencePopup.Title = std::format("{} OF '{}' ({})", local ? "USES OF THE LOCAL" : "REFERENCES", name, mReferencePopup.Targets.size());
        mReferencePopup.Hint = "Filter references...";
        mReferencePopup.Filter.clear();
        mReferencePopup.Selection = 0;
        mReferencePopup.OpenRequest = true;
    }

    void ScriptEditorPanel::OpenRename(Document& document)
    {
        String name;
        Vector<Location> locations;
        bool local = false;
        if(!CollectReferences(document, name, locations, local))
            return;
        if(locations.empty())
        {
            EditorStatusBar::Get().Notify(Severity::Warn, std::format("No uses of '{}' found", name), 3.0f);
            return;
        }

        // The Surge API's names belong to the engine, renaming them in scripts would only break the calls
        if(!local)
        {
            bool defined = false;
            for(const ScriptIndex::Script& script : mIndex.GetScripts())
                defined = defined || std::any_of(script.Symbols.begin(), script.Symbols.end(), [&name](const Symbol& symbol) { return symbol.Name == name && !symbol.Local && symbol.Kind != SymbolKind::PARAMETER; });
            if(!defined && LuaApi::FindDefinition({}, name))
            {
                EditorStatusBar::Get().Notify(Severity::Warn, std::format("'{}' belongs to the Surge API, it can't be renamed here", name), 4.0f);
                return;
            }
        }

        const String text = document.Editor->GetText();
        std::set<uint64_t> scripts;
        mRenameItems.clear();
        for(const Location& location : locations)
        {
            scripts.insert(location.Document.Get());
            const ScriptIndex::Script* script = location.Document == document.ID ? nullptr : mIndex.Find(location.Document);
            mRenameItems.emplace_back(PreviewLine(script ? script->Source : text, location.Line), std::format("{}:{}", FileName(script ? script->RelativePath : document.RelativePath), location.Line + 1));
        }
        mRenameScope = local ? std::format("Local, {} use{} in {}", locations.size(), locations.size() == 1 ? "" : "s", FileName(document.RelativePath))
                             : std::format("{} use{} in {} script{}", locations.size(), locations.size() == 1 ? "" : "s", scripts.size(), scripts.size() == 1 ? "" : "s");
        mRenameFrom = name;
        mRenameTo = name;
        mRenameTargets = std::move(locations);
        mOpenRename = true;
    }

    void ScriptEditorPanel::ApplyRename()
    {
        if(!IsIdentifier(mRenameTo) || mRenameTo == mRenameFrom)
            return;

        // Per script, bottom to top: the earlier positions stay valid while the later ones change. One undo step per script
        const size_t oldLength = static_cast<size_t>(CodePointCount(mRenameFrom));
        std::map<uint64_t, Vector<Location>> perScript;
        for(const Location& target : mRenameTargets)
            perScript[target.Document.Get()].push_back(target);

        size_t renamed = 0;
        for(auto& [key, targets] : perScript)
        {
            const AssetID id = UUID(key);
            Document* document = FindDocument(id);
            if(!document)
            {
                OpenScript(id, 0, false); // Opened to apply it: the change is unsaved, like every other edit
                document = FindDocument(id);
            }
            if(!document || document->External)
                continue;

            std::sort(targets.begin(), targets.end(), [](const Location& a, const Location& b) { return a.Line != b.Line ? a.Line > b.Line : a.Column > b.Column; });
            TextEditor::Changes changes;
            for(const Location& target : targets)
            {
                const TextEditor::DocPos start(static_cast<size_t>(target.Line), static_cast<size_t>(target.Column));
                changes.deleteText(start, TextEditor::DocPos(start.line, start.index + oldLength));
                changes.insertText(start, mRenameTo);
            }
            document->Editor->ApplyChanges(changes);
            renamed += targets.size();
        }
        EditorStatusBar::Get().Notify(Severity::Info, std::format("Renamed '{}' to '{}' ({} uses, not saved yet)", mRenameFrom, mRenameTo, renamed), 4.0f);
        mRenameTargets.clear();
    }

    void ScriptEditorPanel::OpenQuickActions(Document& document)
    {
        TextEditor& editor = *document.Editor;
        const TextEditor::DocPos cursor = editor.GetMainCursorPosition();

        // Project check fixes covering the cursor (the end of the flagged text counts: the cursor sits there after typing it)
        mQuickActionsFixes.clear();
        for(const LuaDiagnostics::Diagnostic& diagnostic : document.Diagnostics)
        {
            const int column = static_cast<int>(cursor.index);
            if(!diagnostic.FixTitle.empty() && diagnostic.Line == static_cast<int>(cursor.line) && column >= diagnostic.Column && column <= diagnostic.EndColumn)
                mQuickActionsFixes.push_back(diagnostic);
        }

        String name, qualifier;
        int begin = 0, end = 0;
        const bool onName = WordAtCursor(document, name, qualifier, begin, end) && !LuaSymbols::IsKeyword(name);
        if(!onName && mQuickActionsFixes.empty())
        {
            EditorStatusBar::Get().Notify(Severity::Warn, "Put the cursor on a name first", 3.0f);
            return;
        }
        if(!onName)
            name.clear();

        // "Create function" for a call to a name nothing defines: name( with no local, global or Surge API global of that name
        const std::vector<ImWchar> glyphs = editor.GetLineCodePoints(cursor.line);
        size_t next = static_cast<size_t>(end);
        while(next < glyphs.size() && glyphs[next] == ' ')
            next++;
        const bool call = next < glyphs.size() && glyphs[next] == '(';
        bool canCreate = false;
        if(onName && call && qualifier.empty() && !document.External)
        {
            const Vector<Symbol> symbols = LuaSymbols::Parse(editor.GetText());
            const LuaApi::Definition* api = LuaApi::FindDefinition({}, name);
            canCreate = !LuaSymbols::FindVisible(symbols, name, static_cast<int>(cursor.line)) && !(api && api->Qualifier.empty());
        }

        const ImVec2 position = editor.DocPos2ScreenPos(cursor);
        mQuickActionsPosition = ImVec2(position.x, position.y + editor.GetLineHeight());
        mQuickActionsDocument = document.ID;
        mQuickActionsName = name;
        mQuickActionsCanCreate = canCreate;
        mQuickActionsSelection = 0;
        mOpenQuickActions = true;
    }

    void ScriptEditorPanel::CreateFunction(Document& document, const String& name)
    {
        // Above the outermost function the cursor is in (and above its ---@ annotations), so the call sees it as an upvalue
        TextEditor& editor = *document.Editor;
        const Vector<Symbol> symbols = LuaSymbols::Parse(editor.GetText());
        const int cursorLine = static_cast<int>(editor.GetMainCursorPosition().line);
        const Symbol* outer = nullptr;
        for(const Symbol& symbol : symbols)
        {
            if(symbol.Kind == SymbolKind::FUNCTION && symbol.Line <= cursorLine && cursorLine <= symbol.BodyEnd && (!outer || symbol.Line < outer->Line))
                outer = &symbol;
        }

        size_t line = static_cast<size_t>(outer ? outer->Line : cursorLine);
        auto trimmedStartsWith = [&editor](size_t index, std::string_view prefix) {
            const String text = editor.GetLineText(index);
            const size_t first = text.find_first_not_of(" \t");
            return first != String::npos && std::string_view(text).substr(first).starts_with(prefix);
        };
        while(line > 0 && trimmedStartsWith(line - 1, "---"))
            line--;

        String indent;
        for(ImWchar c : editor.GetLineCodePoints(line))
        {
            if(c != ' ' && c != '\t')
                break;
            indent.push_back(static_cast<char>(c));
        }
        const ScriptEditorSettings& settings = Settings();
        const String unit = settings.InsertSpaces ? String(static_cast<size_t>(settings.TabSize), ' ') : String("\t");
        editor.InsertSectionText(TextEditor::DocPos(line, 0), std::format("{0}local function {1}()\n{0}{2}\n{0}end\n\n", indent, name, unit));

        PushHistory();
        NavigateTo(document, static_cast<int>(line) + 1, CodePointCount(indent + unit), 0);
    }

    void ScriptEditorPanel::UpdateReferenceHighlight(Document& document)
    {
        TextEditor& editor = *document.Editor;
        const double now = ImGui::GetTime();
        auto clear = [&editor, &document]() {
            if(!document.HighlightKey.empty())
                editor.ClearSquiggles(REFERENCE_SQUIGGLE);
            document.HighlightKey.clear();
        };

        // While typing the squiggles drift with the text: drop them, compute again once the edits pause
        if(document.TextVersion != document.HighlightVersion)
        {
            document.HighlightVersion = document.TextVersion;
            document.LastEditTime = now;
            clear();
            return;
        }
        if(!Settings().HighlightReferences)
        {
            clear();
            return;
        }
        if(now - document.LastEditTime < HIGHLIGHT_DELAY)
            return;

        String name, qualifier;
        int begin = 0, end = 0;
        const int line = static_cast<int>(editor.GetMainCursorPosition().line);
        String key;
        if(WordAtCursor(document, name, qualifier, begin, end) && !LuaSymbols::IsKeyword(name))
            key = std::format("{}{}@{}", qualifier.empty() ? "" : ".", name, line);
        if(key == document.HighlightKey)
            return;

        clear();
        document.HighlightKey = key;
        if(key.empty())
            return;

        const String text = editor.GetText();
        bool local = false;
        const Vector<Occurrence> occurrences = ScopedOccurrences(text, LuaSymbols::Parse(text), name, !qualifier.empty(), line, local);
        if(occurrences.size() < 2)
            return; // Only itself: nothing to point at

        const ImU32 color = ToU32(CodePalette().ReferenceHighlight);
        const size_t length = static_cast<size_t>(CodePointCount(name));
        for(const Occurrence& occurrence : occurrences)
        {
            const TextEditor::DocPos start(static_cast<size_t>(occurrence.Line), static_cast<size_t>(occurrence.Column));
            editor.AddSquiggle(start, TextEditor::DocPos(start.line, start.index + length), REFERENCE_SQUIGGLE, color, std::string_view(), TextEditor::SquiggleStyle::background);
        }
    }

    //////////////////////////////////////////////////////////////////////////
    // Snippets, clipboard, TODOs, symbols
    //////////////////////////////////////////////////////////////////////////

    bool ScriptEditorPanel::HandleSnippetTab(Document& document)
    {
        if(mSnippet.Document == document.ID && AdvanceSnippet(document))
            return true;
        return ExpandSnippet(document);
    }

    bool ScriptEditorPanel::ExpandSnippet(Document& document)
    {
        TextEditor& editor = *document.Editor;
        if(editor.GetNumberOfCursors() != 1 || editor.AnyCursorHasSelection())
            return false;

        // The prefix right before the cursor: letters, digits, '_' and '-' (prop-float), not a member (x.fn) and not in a comment or string
        const TextEditor::DocPos cursor = editor.GetMainCursorPosition();
        const std::vector<ImWchar> glyphs = editor.GetLineCodePoints(cursor.line);
        const size_t at = std::min(cursor.index, glyphs.size());
        if(at < glyphs.size() && IsNameGlyph(glyphs[at]))
            return false;
        size_t start = at;
        while(start > 0 && ((IsNameGlyph(glyphs[start - 1]) && glyphs[start - 1] < 0x80) || glyphs[start - 1] == '-'))
            start--;
        if(start == at || (start > 0 && (glyphs[start - 1] == '.' || glyphs[start - 1] == ':')))
            return false;

        String prefix;
        for(size_t i = start; i < at; i++)
            prefix.push_back(static_cast<char>(glyphs[i]));
        const LuaSnippets::Snippet* snippet = LuaSnippets::Find(prefix);
        const TextEditor::DocPos prefixStart(cursor.line, start);
        if(!snippet || editor.IsComment(prefixStart) || editor.IsString(prefixStart))
            return false;

        String indent;
        for(ImWchar c : glyphs)
        {
            if(c != ' ' && c != '\t')
                break;
            indent.push_back(static_cast<char>(c));
        }
        const ScriptEditorSettings& settings = Settings();
        const String unit = settings.InsertSpaces ? String(static_cast<size_t>(settings.TabSize), ' ') : String("\t");
        const LuaSnippets::Expansion expansion = LuaSnippets::Expand(*snippet, indent, unit, Path(document.RelativePath).stem().string());
        editor.ReplaceSectionText(prefixStart, TextEditor::DocPos(cursor.line, at), expansion.Text); // One undo step

        SnippetSession session;
        session.Document = document.ID;
        for(LuaSnippets::Stop stop : expansion.Stops)
        {
            if(stop.Line == 0)
                stop.Column += static_cast<int>(start);
            stop.Line += static_cast<int>(cursor.line);
            session.Stops.push_back(stop);
        }

        int first = -1;
        for(const LuaSnippets::Stop& stop : session.Stops)
        {
            if(!stop.Mirror && stop.Number > 0 && (first < 0 || stop.Number < first))
                first = stop.Number;
        }
        if(first < 0) // No fields: straight to the end
        {
            for(const LuaSnippets::Stop& stop : session.Stops)
            {
                if(stop.Number == 0)
                    SelectSnippetStop(document, stop);
            }
            mSnippet = {};
            return true;
        }

        session.Current = first;
        mSnippet = std::move(session);
        for(const LuaSnippets::Stop& stop : mSnippet.Stops)
        {
            if(!stop.Mirror && stop.Number == first)
            {
                SelectSnippetStop(document, stop);
                break;
            }
        }
        return true;
    }

    bool ScriptEditorPanel::AdvanceSnippet(Document& document)
    {
        TextEditor& editor = *document.Editor;
        auto primary = [this](int number) -> LuaSnippets::Stop* {
            for(LuaSnippets::Stop& stop : mSnippet.Stops)
            {
                if(!stop.Mirror && stop.Number == number && stop.Length >= 0)
                    return &stop;
            }
            return nullptr;
        };
        // A field's text changed length: the fields after it on that line move, one containing it grows, one inside it is gone
        auto adjust = [this](const LuaSnippets::Stop& changed, int oldLength, int newLength) {
            const int delta = newLength - oldLength;
            if(delta == 0)
                return;
            for(LuaSnippets::Stop& other : mSnippet.Stops)
            {
                if(&other == &changed || other.Line != changed.Line || other.Length < 0)
                    continue;
                if(other.Column >= changed.Column + oldLength)
                    other.Column += delta;
                else if(other.Column <= changed.Column && other.Column + other.Length >= changed.Column + oldLength)
                    other.Length += delta;
                else if(other.Column > changed.Column)
                    other.Length = -1;
            }
        };

        // The cursor must still be in the field being edited (end of what was typed), anything else ends the session
        LuaSnippets::Stop* current = primary(mSnippet.Current);
        const TextEditor::DocPos cursor = editor.GetMainCursorPosition();
        if(!current || static_cast<int>(cursor.line) != current->Line || static_cast<int>(cursor.index) < current->Column)
        {
            mSnippet = {};
            return false;
        }

        const int newLength = static_cast<int>(cursor.index) - current->Column;
        adjust(*current, current->Length, newLength);
        current->Length = newLength;
        const TextEditor::DocPos fieldStart(static_cast<size_t>(current->Line), static_cast<size_t>(current->Column));
        const String value = editor.GetSectionText(fieldStart, TextEditor::DocPos(fieldStart.line, fieldStart.index + static_cast<size_t>(newLength)));
        const int valueLength = CodePointCount(value);

        // Mirrors take the field's text (surge-module's return, prop-enum's default)
        for(LuaSnippets::Stop& mirror : mSnippet.Stops)
        {
            if(!mirror.Mirror || mirror.Number != mSnippet.Current || mirror.Length < 0)
                continue;
            const TextEditor::DocPos mirrorStart(static_cast<size_t>(mirror.Line), static_cast<size_t>(mirror.Column));
            editor.ReplaceSectionText(mirrorStart, TextEditor::DocPos(mirrorStart.line, mirrorStart.index + static_cast<size_t>(mirror.Length)), value);
            const int oldLength = mirror.Length;
            adjust(mirror, oldLength, valueLength);
            mirror.Length = valueLength;
        }

        int next = -1;
        for(const LuaSnippets::Stop& stop : mSnippet.Stops)
        {
            if(!stop.Mirror && stop.Number > mSnippet.Current && stop.Length >= 0 && (next < 0 || stop.Number < next))
                next = stop.Number;
        }
        if(next < 0) // The last field: to $0 and done
        {
            if(const LuaSnippets::Stop* end = primary(0))
                SelectSnippetStop(document, *end);
            mSnippet = {};
            return true;
        }
        mSnippet.Current = next;
        SelectSnippetStop(document, *primary(next));
        return true;
    }

    void ScriptEditorPanel::SelectSnippetStop(Document& document, const LuaSnippets::Stop& stop)
    {
        TextEditor& editor = *document.Editor;
        const TextEditor::DocPos start(static_cast<size_t>(stop.Line), static_cast<size_t>(stop.Column));
        editor.SetCursor(start); // Scrolls to it
        if(stop.Length > 0)
            editor.SelectRegion(start, TextEditor::DocPos(start.line, start.index + static_cast<size_t>(stop.Length))); // Typing replaces the default
    }

    void ScriptEditorPanel::RecordClipboard()
    {
        const char* text = ImGui::GetClipboardText();
        if(!text || !*text)
            return;
        const String value(text);
        std::erase(mClipboardHistory, value);
        mClipboardHistory.insert(mClipboardHistory.begin(), value);
        if(mClipboardHistory.size() > MAX_CLIPBOARD)
            mClipboardHistory.resize(MAX_CLIPBOARD);
    }

    void ScriptEditorPanel::OpenClipboardHistory(Document& document)
    {
        if(mClipboardHistory.empty())
        {
            EditorStatusBar::Get().Notify(Severity::Info, "Nothing copied in the Script Editor yet", 3.0f);
            return;
        }

        mClipboardPopup.Items.clear();
        for(const String& entry : mClipboardHistory)
        {
            const size_t lines = static_cast<size_t>(std::count(entry.begin(), entry.end(), '\n')) + 1;
            String label = PreviewLine(entry, 0);
            if(label.empty())
                label = "(blank line)";
            mClipboardPopup.Items.emplace_back(label, lines > 1 ? std::format("{} lines", lines) : std::format("{} chars", entry.size()));
        }
        mClipboardPopup.Targets.clear();
        mClipboardPopup.ID = "##ScriptClipboard";
        mClipboardPopup.Title = "CLIPBOARD HISTORY";
        mClipboardPopup.Hint = "Filter...";
        mClipboardPopup.Filter.clear();
        mClipboardPopup.Selection = 0;
        mClipboardPopup.OpenRequest = true;
        mClipboardDocument = document.ID;
    }

    void ScriptEditorPanel::OpenTodoList()
    {
        RefreshIndex();
        mTodoPopup.Items.clear();
        mTodoPopup.Targets.clear();
        for(const ScriptIndex::Script& script : mIndex.GetScripts())
        {
            for(const LuaSymbols::Tag& tag : LuaSymbols::FindTags(script.Source))
            {
                mTodoPopup.Items.emplace_back(tag.Text.empty() ? tag.Kind : tag.Kind + "  " + tag.Text, std::format("{}:{}", FileName(script.RelativePath), tag.Line + 1));
                mTodoPopup.Targets.push_back({ script.ID, tag.Line, tag.Column, CodePointCount(tag.Kind) });
            }
        }
        mTodoPopup.ID = "##ScriptTodos";
        mTodoPopup.Title = std::format("TODO, FIXME, HACK, BUG, NOTE AND #TAGS ({})", mTodoPopup.Items.size());
        mTodoPopup.Hint = "Filter tags...";
        mTodoPopup.Filter.clear();
        mTodoPopup.Selection = 0;
        mTodoPopup.OpenRequest = true;
    }

    void ScriptEditorPanel::OpenSymbolSearch()
    {
        RefreshIndex();
        mSymbolPopup.Items.clear();
        mSymbolPopup.Targets.clear();
        for(const ScriptIndex::Script& script : mIndex.GetScripts())
        {
            for(const Symbol& symbol : script.Symbols)
            {
                // Functions (local ones too), globals and named table members: what Visual Assist calls symbols
                const bool function = symbol.Kind == SymbolKind::FUNCTION;
                const bool global = symbol.Kind == SymbolKind::GLOBAL;
                const bool field = symbol.Kind == SymbolKind::FIELD && !symbol.Qualifier.empty() && symbol.Qualifier != "self";
                if(!function && !global && !field)
                    continue;
                const String label = function ? FunctionLabel(symbol) + symbol.Signature : (field ? symbol.Qualifier + "." + symbol.Name : symbol.Name);
                mSymbolPopup.Items.emplace_back(label, std::format("{}:{}", script.RelativePath, symbol.Line + 1));
                mSymbolPopup.Targets.push_back({ script.ID, symbol.Line, symbol.Column, CodePointCount(symbol.Name) });
            }
        }
        mSymbolPopup.ID = "##ScriptSymbols";
        mSymbolPopup.Title = std::format("SYMBOLS IN EVERY SCRIPT ({})", mSymbolPopup.Items.size());
        mSymbolPopup.Hint = "Search functions, globals and fields...";
        mSymbolPopup.Filter.clear();
        mSymbolPopup.Selection = 0;
        mSymbolPopup.OpenRequest = true;
    }

    //////////////////////////////////////////////////////////////////////////
    // Popups
    //////////////////////////////////////////////////////////////////////////

    int ScriptEditorPanel::DrawSearchPopup(SearchPopup& popup)
    {
        if(popup.OpenRequest)
        {
            ImGui::OpenPopup(popup.ID);
            popup.OpenRequest = false;
        }

        ImGui::SetNextWindowPos(mWindowCenter, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(680.0f, 0.0f));
        EditorUI::StyledPopupVars::Push();
        if(!ImGui::BeginPopup(popup.ID, ImGuiWindowFlags_NoNavInputs)) // NO_NAV, see ScriptEditorPanel.cpp
        {
            EditorUI::StyledPopupVars::Pop();
            return -1;
        }

        EditorUI::MenuHeader(popup.Title.c_str());
        const int picked = DrawSearchList(popup.Hint, popup.Filter, popup.Selection, popup.Items);
        if(picked >= 0 || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
            ImGui::CloseCurrentPopup();
        EditorUI::EndStyledPopup();
        return picked;
    }

    void ScriptEditorPanel::DrawToolPopups()
    {
        for(SearchPopup* popup : { &mSymbolPopup, &mReferencePopup, &mTodoPopup })
        {
            const int picked = DrawSearchPopup(*popup);
            if(picked >= 0 && picked < static_cast<int>(popup->Targets.size()))
            {
                const Location target = popup->Targets[static_cast<size_t>(picked)];
                PushHistory();
                GoToLocation(target);
            }
        }

        const int clip = DrawSearchPopup(mClipboardPopup);
        if(clip >= 0 && clip < static_cast<int>(mClipboardHistory.size()))
        {
            const String text = mClipboardHistory[static_cast<size_t>(clip)];
            ImGui::SetClipboardText(text.c_str()); // Like Visual Assist: the pick becomes the clipboard
            mClipboardHistory.erase(mClipboardHistory.begin() + clip);
            mClipboardHistory.insert(mClipboardHistory.begin(), text);
            if(Document* document = FindDocument(mClipboardDocument); document && !document->External)
            {
                TextEditor& editor = *document->Editor;
                if(editor.AnyCursorHasSelection())
                    editor.ReplaceSectionText(editor.GetMainCursorSelection(), text);
                else
                    editor.InsertSectionText(editor.GetMainCursorPosition(), text);
                editor.SetFocus();
                mFocusWindow = true;
            }
        }

        DrawFindInFiles();
        DrawRename();
        DrawQuickActions();
        DrawHelp();
    }

    //////////////////////////////////////////////////////////////////////////
    // Find in Files
    //////////////////////////////////////////////////////////////////////////

    void ScriptEditorPanel::OpenFindInFiles()
    {
        // The selection (one line) becomes the query, like Visual Studio
        if(Document* document = GetActiveDocument(); document && document->Editor->AnyCursorHasSelection())
        {
            const String selected = document->Editor->GetCursorText(0);
            if(!selected.empty() && selected.find('\n') == String::npos)
                mFind.Query = selected;
        }
        RefreshIndex(); // Changed files and the tabs' unsaved text
        mFind.SearchedQuery.clear(); // Searched again with the fresh index
        mFind.EditedAt = 0.0;
        mFind.Selection = 0;
        mFind.OpenRequest = true;
    }

    void ScriptEditorPanel::RunFindInFiles()
    {
        mFind.SearchedQuery = mFind.Query;
        mFind.SearchedCase = mFind.MatchCase;
        mFind.SearchedWord = mFind.WholeWord;
        mFind.Results.clear();
        mFind.Items.clear();
        mFind.Scripts = 0;
        mFind.Truncated = false;
        mFind.Selection = 0;
        if(mFind.Query.empty())
            return;

        auto lower = [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); };
        String needle = mFind.Query;
        if(!mFind.MatchCase)
            std::transform(needle.begin(), needle.end(), needle.begin(), lower);
        const int needleLength = CodePointCount(mFind.Query);
        auto isWordChar = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || (static_cast<unsigned char>(c) & 0x80); };

        for(const ScriptIndex::Script& script : mIndex.GetScripts())
        {
            String haystack = script.Source;
            if(!mFind.MatchCase)
                std::transform(haystack.begin(), haystack.end(), haystack.begin(), lower);

            bool any = false;
            size_t lineStart = 0;
            int line = 0;
            size_t lineCounted = 0; // haystack offset whose line number is 'line'
            for(size_t found = haystack.find(needle); found != String::npos; found = haystack.find(needle, found + std::max<size_t>(needle.size(), 1)))
            {
                if(mFind.WholeWord && ((found > 0 && isWordChar(haystack[found - 1])) || (found + needle.size() < haystack.size() && isWordChar(haystack[found + needle.size()]))))
                    continue;
                // Line and column (code points) of the match, counting from where the last one was
                for(size_t k = lineCounted; k < found; k++)
                {
                    if(script.Source[k] == '\n')
                    {
                        line++;
                        lineStart = k + 1;
                    }
                }
                lineCounted = found;
                const std::string_view before(script.Source.data() + lineStart, found - lineStart);
                const int column = CodePointCount(before);

                size_t lineEnd = script.Source.find('\n', lineStart);
                if(lineEnd == String::npos)
                    lineEnd = script.Source.size();
                std::string_view text(script.Source.data() + lineStart, lineEnd - lineStart);
                while(!text.empty() && (text.front() == ' ' || text.front() == '\t'))
                    text.remove_prefix(1);
                String preview(text.substr(0, PREVIEW_LENGTH));
                if(text.size() > PREVIEW_LENGTH)
                    preview += "...";

                mFind.Results.push_back({ script.ID, line, column, needleLength });
                mFind.Items.emplace_back(std::move(preview), std::format("{}:{}", FileName(script.RelativePath), line + 1));
                any = true;
                if(mFind.Results.size() >= MAX_FIND_RESULTS)
                {
                    mFind.Truncated = true;
                    break;
                }
            }
            mFind.Scripts += any ? 1 : 0;
            if(mFind.Truncated)
                break;
        }
    }

    void ScriptEditorPanel::DrawFindInFiles()
    {
        constexpr const char* FIND_NAME = "##FindInFiles";
        if(mFind.OpenRequest)
        {
            ImGui::OpenPopup(FIND_NAME);
            mFind.OpenRequest = false;
        }

        ImGui::SetNextWindowPos(mWindowCenter, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(760.0f, 0.0f));
        EditorUI::StyledPopupVars::Push();
        if(!ImGui::BeginPopup(FIND_NAME, ImGuiWindowFlags_NoNavInputs)) // NO_NAV, see ScriptEditorPanel.cpp
        {
            EditorUI::StyledPopupVars::Pop();
            return;
        }

        EditorUI::MenuHeader("FIND IN FILES");
        const bool appearing = ImGui::IsWindowAppearing();
        ImGui::SetNavCursorVisible(false);
        if(appearing)
            ImGui::SetKeyboardFocusHere();
        const float optionsWidth = 230.0f;
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - optionsWidth);
        if(ImGui::InputTextWithHint("##FindQuery", "Search every script...", &mFind.Query, ImGuiInputTextFlags_AutoSelectAll))
            mFind.EditedAt = ImGui::GetTime();
        ImGui::SameLine();
        if(ImGui::Checkbox("Match case", &mFind.MatchCase))
            mFind.EditedAt = 0.0;
        ImGui::SameLine();
        if(ImGui::Checkbox("Whole word", &mFind.WholeWord))
            mFind.EditedAt = 0.0;

        const bool stale = mFind.Query != mFind.SearchedQuery || mFind.MatchCase != mFind.SearchedCase || mFind.WholeWord != mFind.SearchedWord;
        if(stale && ImGui::GetTime() - mFind.EditedAt >= FIND_DELAY)
            RunFindInFiles();

        const int count = static_cast<int>(mFind.Results.size());
        if(mFind.Query.empty())
            ImGui::TextColored(Colors::TextMuted, "Type to search %zu scripts", mIndex.GetScripts().size());
        else if(count == 0)
            ImGui::TextColored(Colors::TextMuted, "%s", stale ? "Searching..." : "No match");
        else
            ImGui::TextColored(Colors::TextMuted, "%d result%s in %zu script%s%s", count, count == 1 ? "" : "s", mFind.Scripts, mFind.Scripts == 1 ? "" : "s",
                               mFind.Truncated ? " (first results only, refine the search)" : "");

        const bool down = ImGui::IsKeyPressed(ImGuiKey_DownArrow);
        const bool up = ImGui::IsKeyPressed(ImGuiKey_UpArrow);
        if(down)
            mFind.Selection = std::min(mFind.Selection + 1, count - 1);
        if(up)
            mFind.Selection = std::max(mFind.Selection - 1, 0);
        if(ImGui::IsKeyPressed(ImGuiKey_PageDown))
            mFind.Selection = std::min(mFind.Selection + 12, count - 1);
        if(ImGui::IsKeyPressed(ImGuiKey_PageUp))
            mFind.Selection = std::max(mFind.Selection - 12, 0);
        mFind.Selection = std::clamp(mFind.Selection, 0, std::max(count - 1, 0));

        int picked = -1;
        if(count > 0 && (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)))
            picked = mFind.Selection;
        if(count > 0)
        {
            const float listHeight = std::min(static_cast<float>(count), 16.0f) * ImGui::GetTextLineHeightWithSpacing() + 6.0f;
            if(ImGui::BeginChild("##FindResults", ImVec2(0.0f, listHeight), ImGuiChildFlags_None, ImGuiWindowFlags_NoNavInputs))
            {
                ImGuiListClipper clipper; // Thousands of results: only the visible rows are drawn
                clipper.Begin(count);
                if(down || up || appearing)
                    clipper.IncludeItemByIndex(mFind.Selection);
                while(clipper.Step())
                {
                    for(int i = clipper.DisplayStart; i < clipper.DisplayEnd; i++)
                    {
                        const auto& [text, location] = mFind.Items[static_cast<size_t>(i)];
                        const bool selected = i == mFind.Selection;
                        ImGui::PushID(i);
                        ImGui::PushStyleColor(ImGuiCol_Text, Colors::TextMuted);
                        if(ImGui::Selectable(location.c_str(), selected, ImGuiSelectableFlags_None, ImVec2(150.0f, 0.0f)))
                            picked = i;
                        ImGui::PopStyleColor();
                        if(selected && (down || up || appearing))
                            ImGui::SetScrollHereY();
                        ImGui::SameLine();
                        ImGui::TextUnformatted(text.c_str());
                        ImGui::PopID();
                    }
                }
            }
            ImGui::EndChild();
        }

        if(picked >= 0 && picked < count)
        {
            const Location target = mFind.Results[static_cast<size_t>(picked)];
            ImGui::CloseCurrentPopup();
            PushHistory();
            GoToLocation(target);
        }
        else if(ImGui::IsKeyPressed(ImGuiKey_Escape, false))
            ImGui::CloseCurrentPopup();
        EditorUI::EndStyledPopup();
    }

    void ScriptEditorPanel::DrawRename()
    {
        if(mOpenRename)
        {
            ImGui::OpenPopup(RENAME_NAME);
            mOpenRename = false;
        }

        ImGui::SetNextWindowPos(mWindowCenter, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(560.0f, 0.0f));
        // Same look as the search popups and Help (EditorUI::StyledPopupVars): background, border, rounding. All read by Begin
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f, 16.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 6.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 1.0f);
        ImGui::PushStyleColor(ImGuiCol_PopupBg, Colors::PopupBackground);
        ImGui::PushStyleColor(ImGuiCol_Border, Colors::Tone20);
        const bool open = ImGui::BeginPopupModal(RENAME_NAME, nullptr, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNavInputs);
        ImGui::PopStyleColor(2);
        ImGui::PopStyleVar(3);
        if(!open)
            return;

        {
            EditorUI::ScopedBoldFont bold;
            ImGui::Text("Rename '%s'", mRenameFrom.c_str());
        }
        ImGui::TextColored(Colors::TextMuted, "%s", mRenameScope.c_str());
        ImGui::Dummy(ImVec2(0.0f, 4.0f));

        if(ImGui::IsWindowAppearing())
            ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputText("##NewName", &mRenameTo, ImGuiInputTextFlags_AutoSelectAll);
        const bool valid = IsIdentifier(mRenameTo);
        const bool changed = mRenameTo != mRenameFrom;
        if(!valid)
            ImGui::TextColored(Colors::Error, "%s", LuaSymbols::IsKeyword(mRenameTo) ? "A Lua keyword can't be a name" : "Not a valid Lua name (letters, digits, _; not starting with a digit)");

        // Every use that changes
        const float listHeight = std::min(static_cast<float>(mRenameItems.size()), 8.0f) * ImGui::GetTextLineHeightWithSpacing() + 6.0f;
        ImGui::PushStyleColor(ImGuiCol_Border, Colors::Tone20); // Read by BeginChild: the preview's frame matches the dialog's
        const bool previewOpen = ImGui::BeginChild("##RenamePreview", ImVec2(0.0f, listHeight), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoNavInputs);
        ImGui::PopStyleColor();
        if(previewOpen)
        {
            for(const auto& [line, where] : mRenameItems)
            {
                ImGui::TextColored(Colors::TextMuted, "%s", where.c_str());
                ImGui::SameLine(160.0f);
                ImGui::TextUnformatted(line.c_str());
            }
        }
        ImGui::EndChild();
        ImGui::Dummy(ImVec2(0.0f, 8.0f));

        bool apply = false;
        bool cancel = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
        {
            EditorUI::ScopedBoldFont bold;
            const ImVec2 buttonSize(120.0f, 30.0f);
            {
                EditorUI::ScopedButtonColor accent(Colors::Accent, Colors::OnAccent);
                ImGui::BeginDisabled(!valid || !changed);
                apply = ImGui::Button("RENAME", buttonSize) || (valid && changed && (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)));
                ImGui::EndDisabled();
            }
            ImGui::SameLine();
            cancel |= ImGui::Button("CANCEL", buttonSize);
        }

        if(apply)
            ApplyRename();
        if(apply || cancel)
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    void ScriptEditorPanel::DrawQuickActions()
    {
        if(mOpenQuickActions)
        {
            ImGui::OpenPopup(QUICK_ACTIONS_NAME);
            mOpenQuickActions = false;
        }

        ImGui::SetNextWindowPos(mQuickActionsPosition, ImGuiCond_Appearing);
        EditorUI::StyledPopupVars::Push();
        if(!ImGui::BeginPopup(QUICK_ACTIONS_NAME, ImGuiWindowFlags_NoNavInputs))
        {
            EditorUI::StyledPopupVars::Pop();
            return;
        }

        Document* document = FindDocument(mQuickActionsDocument);
        if(!document || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        {
            ImGui::CloseCurrentPopup();
            EditorUI::EndStyledPopup();
            return;
        }

        // Every row in drawing order. The popup takes no ImGui keyboard navigation (NO_NAV): Up/Down/Enter are handled here,
        // like the search lists, and the mouse selects the row it moves over
        enum class Action
        {
            FIX,
            DEFINITION,
            REFERENCES,
            RENAME,
            CREATE
        };
        struct Row
        {
            Action Kind;
            int Fix = -1;
            bool Enabled = true;
        };
        Vector<Row> rows;
        for(int i = 0; i < static_cast<int>(mQuickActionsFixes.size()); i++)
            rows.push_back({ Action::FIX, i, !document->External });
        if(!mQuickActionsName.empty())
        {
            rows.push_back({ Action::DEFINITION });
            rows.push_back({ Action::REFERENCES });
            rows.push_back({ Action::RENAME, -1, !document->External });
        }
        if(mQuickActionsCanCreate)
            rows.push_back({ Action::CREATE });

        const int count = static_cast<int>(rows.size());
        auto step = [&rows, count](int from, int direction) {
            for(int n = 1; n <= count; n++) // The next enabled row, wrapping around
            {
                const int candidate = ((from + direction * n) % count + count) % count;
                if(rows[static_cast<size_t>(candidate)].Enabled)
                    return candidate;
            }
            return from;
        };
        if(count > 0)
        {
            mQuickActionsSelection = std::clamp(mQuickActionsSelection, 0, count - 1);
            if(!rows[static_cast<size_t>(mQuickActionsSelection)].Enabled)
                mQuickActionsSelection = step(mQuickActionsSelection, 1);
            if(ImGui::IsKeyPressed(ImGuiKey_DownArrow))
                mQuickActionsSelection = step(mQuickActionsSelection, 1);
            if(ImGui::IsKeyPressed(ImGuiKey_UpArrow))
                mQuickActionsSelection = step(mQuickActionsSelection, -1);
        }
        int run = -1;
        if(count > 0 && (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) &&
           rows[static_cast<size_t>(mQuickActionsSelection)].Enabled)
            run = mQuickActionsSelection;

        // The highlight goes behind its row: drawn on channel 0 once the row's rect is known, the rows on channel 1
        ImDrawList* drawList = ImGui::GetWindowDrawList();
        drawList->ChannelsSplit(2);
        drawList->ChannelsSetCurrent(1);
        const bool mouseMoved = ImGui::GetIO().MouseDelta.x != 0.0f || ImGui::GetIO().MouseDelta.y != 0.0f;
        for(int i = 0; i < count; i++)
        {
            const Row& row = rows[static_cast<size_t>(i)];
            if(row.Kind == Action::FIX && row.Fix == 0)
                EditorUI::MenuHeader("FIX");
            if(row.Kind == Action::DEFINITION)
            {
                const String title = std::format("'{}'", mQuickActionsName);
                EditorUI::MenuHeader(title.c_str());
            }
            if(row.Kind == Action::CREATE)
                ImGui::Separator();

            ImGui::PushID(i);
            bool clicked = false;
            switch(row.Kind)
            {
                case Action::FIX:
                    clicked = EditorUI::StyledMenuItem(mQuickActionsFixes[static_cast<size_t>(row.Fix)].FixTitle.c_str(), nullptr, nullptr, row.Enabled);
                    EditorUI::ItemTooltip(mQuickActionsFixes[static_cast<size_t>(row.Fix)].Message.c_str());
                    break;
                case Action::DEFINITION:
                    clicked = EditorUI::StyledMenuItem("Go to Definition", "Alt+G");
                    break;
                case Action::REFERENCES:
                    clicked = EditorUI::StyledMenuItem("Find References", "Alt+Shift+F");
                    break;
                case Action::RENAME:
                    clicked = EditorUI::StyledMenuItem("Rename...", "Alt+Shift+R", nullptr, row.Enabled);
                    break;
                case Action::CREATE:
                {
                    const String create = std::format("Create function '{}'", mQuickActionsName);
                    clicked = EditorUI::StyledMenuItem(create.c_str());
                    break;
                }
            }
            if(clicked)
                run = i;
            if(mouseMoved && row.Enabled && ImGui::IsItemHovered())
                mQuickActionsSelection = i;
            if(i == mQuickActionsSelection)
            {
                drawList->ChannelsSetCurrent(0);
                drawList->AddRectFilled(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), ImGui::GetColorU32(ImGuiCol_HeaderHovered), ImGui::GetStyle().FrameRounding);
                drawList->ChannelsSetCurrent(1);
            }
            ImGui::PopID();
        }
        drawList->ChannelsMerge();

        // After the list is drawn: applying a fix clears the list, the others open popups or move the cursor
        if(run >= 0)
        {
            const Row row = rows[static_cast<size_t>(run)];
            ImGui::CloseCurrentPopup();
            switch(row.Kind)
            {
                case Action::FIX:
                    ApplyFix(*document, mQuickActionsFixes[static_cast<size_t>(row.Fix)]);
                    mQuickActionsFixes.clear();
                    break;
                case Action::DEFINITION:
                    GoToDefinition(*document);
                    break;
                case Action::REFERENCES:
                    FindReferences(*document);
                    break;
                case Action::RENAME:
                    OpenRename(*document);
                    break;
                case Action::CREATE:
                    CreateFunction(*document, mQuickActionsName);
                    break;
            }
        }
        EditorUI::EndStyledPopup();
    }

    void ScriptEditorPanel::DrawHelp()
    {
        if(mOpenHelp)
        {
            ImGui::OpenPopup(HELP_NAME);
            mOpenHelp = false;
            mHelpFilter.clear();
        }

        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(mWindowCenter, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(820.0f, std::min(720.0f, viewport->WorkSize.y * 0.85f)), ImGuiCond_Appearing);
        // Same look as the search popups (EditorUI::StyledPopupVars): background, border, rounding. All read by Begin
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f, 12.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 6.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 1.0f);
        ImGui::PushStyleColor(ImGuiCol_PopupBg, Colors::PopupBackground);
        ImGui::PushStyleColor(ImGuiCol_Border, Colors::Tone20);
        bool keepOpen = true;
        const bool open = ImGui::BeginPopupModal(HELP_NAME, &keepOpen, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNavInputs);
        ImGui::PopStyleColor(2);
        ImGui::PopStyleVar(3);
        if(!open)
            return;
        ImGui::PushStyleColor(ImGuiCol_TableRowBgAlt, EditorUI::WithAlpha(Colors::Ink, 0.025f)); // Read while the tables draw, popped before EndPopup

        if(ImGui::IsWindowAppearing())
            ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputTextWithHint("##HelpFilter", "Filter shortcuts and snippets...", &mHelpFilter);
        const String needle = ToLower(mHelpFilter);

        constexpr float KEY_COLUMN = 290.0f;
        auto beginRows = [](const char* id) {
            if(!ImGui::BeginTable(id, 2, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg))
                return false;
            ImGui::TableSetupColumn("Keys", ImGuiTableColumnFlags_WidthFixed, KEY_COLUMN);
            ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthStretch);
            return true;
        };

        if(ImGui::BeginChild("##HelpBody", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None, ImGuiWindowFlags_NoNavInputs))
        {
            bool any = false;
            for(const HelpSection& section : HELP_SECTIONS)
            {
                const bool hasRows = std::any_of(section.Rows.begin(), section.Rows.end(), [&needle](const HelpRow& row) { return Matches(needle, row.Keys, row.Action); });
                if(!hasRows)
                    continue;
                any = true;
                EditorUI::SeparatorTitle(section.Title, 6.0f);
                if(beginRows(section.Title))
                {
                    for(const HelpRow& row : section.Rows)
                    {
                        if(!Matches(needle, row.Keys, row.Action))
                            continue;
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn();
                        {
                            EditorUI::ScopedBoldFont bold;
                            ImGui::TextColored(Colors::Ink, "%s", row.Keys);
                        }
                        ImGui::TableNextColumn();
                        ImGui::TextWrapped("%s", row.Action);
                    }
                    ImGui::EndTable();
                }
            }

            // Snippets: the prefix, then Tab. Hovering shows the body
            const std::span<const LuaSnippets::Snippet> snippets = LuaSnippets::GetAll();
            const bool hasSnippets = std::any_of(snippets.begin(), snippets.end(), [&needle](const LuaSnippets::Snippet& snippet) { return Matches(needle, snippet.Prefix, snippet.Description); });
            if(hasSnippets)
            {
                any = true;
                EditorUI::SeparatorTitle("SNIPPETS (type the prefix, then Tab)", 6.0f);
                if(beginRows("##Snippets"))
                {
                    for(const LuaSnippets::Snippet& snippet : snippets)
                    {
                        if(!Matches(needle, snippet.Prefix, snippet.Description))
                            continue;
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn();
                        {
                            EditorUI::ScopedBoldFont bold;
                            ImGui::TextColored(Colors::Ink, "%s", snippet.Prefix);
                        }
                        ImGui::TableNextColumn();
                        ImGui::TextWrapped("%s", snippet.Description);
                        if(EditorUI::BeginStyledTooltip())
                        {
                            const LuaSnippets::Expansion preview = LuaSnippets::Expand(snippet, "", "    ", "Script");
                            ImGui::PushFont(EditorUI::CodeFont(), 0.0f);
                            ImGui::TextUnformatted(preview.Text.c_str());
                            ImGui::PopFont();
                            EditorUI::EndStyledTooltip();
                        }
                    }
                    ImGui::EndTable();
                }
            }
            if(!any)
                ImGui::TextColored(Colors::TextMuted, "Nothing matches '%s'", mHelpFilter.c_str());
        }
        ImGui::EndChild();

        ImGui::PopStyleColor();
        if(!keepOpen || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }


    //////////////////////////////////////////////////////////////////////////
    // Autocomplete and parameter info
    //////////////////////////////////////////////////////////////////////////

    const Vector<Symbol>& ScriptEditorPanel::DocumentSymbols(Document& document)
    {
        if(document.SymbolsVersion != document.TextVersion)
        {
            document.Symbols = LuaSymbols::Parse(document.Editor->GetText());
            document.SymbolsVersion = document.TextVersion;
        }
        return document.Symbols;
    }

    const Vector<Symbol>* ScriptEditorPanel::ModuleSymbols(const String& module)
    {
        const AssetID id = FindScriptByModule(module);
        if(!id.IsValid())
            return nullptr;
        if(Document* open = FindDocument(id)) // Its unsaved text
            return &DocumentSymbols(*open);

        const Path path = AssetDatabase::Get().GetAbsolutePath(Core::GetAssetManager()->GetMetadata(id).RelativePath);
        const uint64_t modTime = AssetDatabase::GetFileModTime(path);
        CachedModule& cached = mModuleCache[id.Get()];
        if(cached.ModTime != modTime || modTime == 0)
        {
            String source;
            if(!Filesystem::ReadTextFile(path, source))
                return nullptr;
            cached.Symbols = LuaSymbols::Parse(source);
            cached.ModTime = modTime;
        }
        return &cached.Symbols;
    }

    LuaCompletion::Environment ScriptEditorPanel::MakeEnvironment(Document& document, int line)
    {
        LuaCompletion::Environment environment;
        environment.Symbols = &DocumentSymbols(document);
        environment.Line = line;
        environment.ModuleSymbols = [this](const String& module) { return ModuleSymbols(module); };
        return environment;
    }

    ImWchar ScriptEditorPanel::DetectTyping(Document& document)
    {
        // One code point appeared right before the cursor on the same line: typed (not pasted, not an arrow key, not a deletion)
        TextEditor& editor = *document.Editor;
        const TextEditor::DocPos cursor = editor.GetMainCursorPosition();
        const std::vector<ImWchar> glyphs = editor.GetLineCodePoints(cursor.line);
        const int line = static_cast<int>(cursor.line);
        const int column = static_cast<int>(cursor.index);
        const int length = static_cast<int>(glyphs.size());
        const bool typed = document.TextVersion != document.LastVersion && line == document.LastLine && column == document.LastColumn + 1 &&
                           length == document.LastLineLength + 1 && column > 0 && editor.GetNumberOfCursors() == 1;
        const ImWchar character = typed ? glyphs[static_cast<size_t>(column - 1)] : 0;
        document.LastVersion = document.TextVersion;
        document.LastLine = line;
        document.LastColumn = column;
        document.LastLineLength = length;
        return character;
    }

    void ScriptEditorPanel::HandleCompletionKeys(Document& document)
    {
        const ImGuiIO& io = ImGui::GetIO();
        const ImGuiID owner = ImHashStr("ScriptCompletion");
        auto take = [owner](ImGuiKey key) { ImGui::SetKeyOwner(key, owner, ImGuiInputFlags_LockThisFrame); }; // The editor doesn't see it this frame

        if(io.KeyCtrl && !io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_Space, false))
        {
            take(ImGuiKey_Space);
            if(io.KeyShift)
                mParameterInfo.RequestOpen = true;
            else
                mCompletion.RequestOpen = true;
        }

        const bool open = mCompletion.Open && mCompletion.Document == document.ID && !mCompletion.Items.empty();
        if(!open)
        {
            if(mCompletion.WheelOwned)
            {
                ImGui::SetKeyOwner(ImGuiKey_MouseWheelY, ImGuiKeyOwner_NoOwner);
                mCompletion.WheelOwned = false;
            }
            if(mParameterInfo.Visible && mParameterInfo.Document == document.ID && ImGui::IsKeyPressed(ImGuiKey_Escape, false))
            {
                take(ImGuiKey_Escape);
                mParameterInfo.Visible = false;
            }
            return;
        }

        const int count = static_cast<int>(mCompletion.Items.size());
        const int visible = std::min(count, COMPLETION_ROWS);

        // The list is drawn over the text: clicks and the wheel on it are the list's, not the editor's
        const ImVec2 mouse = ImGui::GetMousePos();
        const bool hovered = mouse.x >= mCompletion.Min.x && mouse.x < mCompletion.Max.x && mouse.y >= mCompletion.Min.y && mouse.y < mCompletion.Max.y;
        if(hovered != mCompletion.WheelOwned)
        {
            ImGui::SetKeyOwner(ImGuiKey_MouseWheelY, hovered ? owner : ImGuiKeyOwner_NoOwner); // Read when the next frame starts: no scrolling under the list
            mCompletion.WheelOwned = hovered;
        }
        if(hovered)
        {
            take(ImGuiKey_MouseLeft);
            if(io.MouseWheel != 0.0f)
                mCompletion.Scroll = std::clamp(mCompletion.Scroll - static_cast<int>(io.MouseWheel * 3.0f), 0, std::max(count - visible, 0));
            if(io.MouseClicked[0])
            {
                const int row = mCompletion.Scroll + static_cast<int>((mouse.y - mCompletion.Min.y - COMPLETION_PADDING) / CompletionRowHeight());
                if(row >= 0 && row < count)
                    AcceptCompletion(document, row);
                return;
            }
        }

        int selected = mCompletion.Selected;
        if(ImGui::IsKeyPressed(ImGuiKey_DownArrow))
        {
            take(ImGuiKey_DownArrow);
            selected = (selected + 1) % count;
        }
        if(ImGui::IsKeyPressed(ImGuiKey_UpArrow))
        {
            take(ImGuiKey_UpArrow);
            selected = (selected + count - 1) % count;
        }
        if(ImGui::IsKeyPressed(ImGuiKey_PageDown))
        {
            take(ImGuiKey_PageDown);
            selected = std::min(selected + visible, count - 1);
        }
        if(ImGui::IsKeyPressed(ImGuiKey_PageUp))
        {
            take(ImGuiKey_PageUp);
            selected = std::max(selected - visible, 0);
        }
        if(selected != mCompletion.Selected)
        {
            mCompletion.Selected = selected;
            if(selected < mCompletion.Scroll)
                mCompletion.Scroll = selected;
            else if(selected >= mCompletion.Scroll + visible)
                mCompletion.Scroll = selected - visible + 1;
        }

        if(!io.KeyCtrl && !io.KeyAlt)
        {
            for(ImGuiKey key : { ImGuiKey_Tab, ImGuiKey_Enter, ImGuiKey_KeypadEnter })
            {
                if(ImGui::IsKeyPressed(key, false))
                {
                    take(key);
                    AcceptCompletion(document, mCompletion.Selected);
                    return;
                }
            }
        }
        if(ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        {
            take(ImGuiKey_Escape);
            CloseCompletion();
        }
    }

    void ScriptEditorPanel::UpdateCompletion(Document& document, ImWchar typed)
    {
        TextEditor& editor = *document.Editor;
        const bool ours = mCompletion.Open && mCompletion.Document == document.ID;
        if(!document.TextFocused || document.External)
        {
            if(ours)
                CloseCompletion();
            mCompletion.RequestOpen = false;
            return;
        }

        const TextEditor::DocPos cursor = editor.GetMainCursorPosition();
        const std::vector<ImWchar> glyphs = editor.GetLineCodePoints(cursor.line);
        const LuaCompletion::Context context = LuaCompletion::Analyze(glyphs, static_cast<int>(cursor.index));
        const int line = static_cast<int>(cursor.line);

        // Still the same word/string on the same line, else it closes (and may open again right away below)
        if(ours && (context.Kind == LuaCompletion::Mode::NONE || line != mCompletion.Line || context.Kind != mCompletion.Context.Kind ||
                    context.ReplaceStart != mCompletion.Context.ReplaceStart || editor.AnyCursorHasSelection()))
            CloseCompletion();

        bool start = false;
        if(!mCompletion.Open || mCompletion.Document != document.ID)
        {
            const bool isName = (typed >= 'a' && typed <= 'z') || (typed >= 'A' && typed <= 'Z') || typed == '_' || (typed >= '0' && typed <= '9');
            if(mCompletion.RequestOpen)
                start = context.Kind != LuaCompletion::Mode::NONE;
            else if(typed && Settings().AutoCompletion)
            {
                switch(context.Kind)
                {
                    case LuaCompletion::Mode::MEMBER:
                        start = typed == '.' || typed == ':' || isName;
                        break;
                    case LuaCompletion::Mode::NAME:
                    {
                        // Not while naming something new: local x, function f, for i
                        int p = context.ReplaceStart;
                        while(p > 0 && glyphs[static_cast<size_t>(p - 1)] == ' ')
                            p--;
                        int wordStart = p;
                        while(wordStart > 0 && glyphs[static_cast<size_t>(wordStart - 1)] < 0x80 && std::isalpha(static_cast<int>(glyphs[static_cast<size_t>(wordStart - 1)])))
                            wordStart--;
                        String previous;
                        for(int i = wordStart; i < p; i++)
                            previous.push_back(static_cast<char>(glyphs[static_cast<size_t>(i)]));
                        const bool declaring = previous == "local" || previous == "function" || previous == "for";
                        start = isName && context.Prefix.size() >= 2 && !declaring;
                        break;
                    }
                    case LuaCompletion::Mode::STRING:
                    {
                        LuaCallRules::Match match;
                        start = LuaCallRules::Find(context.Callee, context.Argument, match);
                        break;
                    }
                    case LuaCompletion::Mode::NONE:
                        break;
                }
            }
        }
        mCompletion.RequestOpen = false;

        if(start)
        {
            CloseCompletion();
            mCompletion.Open = true;
            mCompletion.Document = document.ID;
            mCompletion.Line = line;
        }
        if(!mCompletion.Open || mCompletion.Document != document.ID)
            return;

        // Filter again when the word changed
        if(start || context.Prefix != mCompletion.Context.Prefix || context.ReplaceEnd != mCompletion.Context.ReplaceEnd)
        {
            const bool prefixChanged = start || context.Prefix != mCompletion.Context.Prefix;
            mCompletion.Context = context;
            GatherCompletion(document);
            if(mCompletion.Items.empty())
            {
                CloseCompletion();
                return;
            }
            if(prefixChanged)
            {
                mCompletion.Selected = 0;
                mCompletion.Scroll = 0;
            }
            mCompletion.Selected = std::min(mCompletion.Selected, static_cast<int>(mCompletion.Items.size()) - 1);
        }
    }

    void ScriptEditorPanel::GatherCompletion(Document& document)
    {
        const LuaCompletion::Context& context = mCompletion.Context;
        Vector<LuaCompletion::Item> items;
        switch(context.Kind)
        {
            case LuaCompletion::Mode::STRING:
                GatherStringValues(context, items);
                break;
            case LuaCompletion::Mode::NAME:
                items = LuaCompletion::CompleteNames(MakeEnvironment(document, mCompletion.Line));
                break;
            case LuaCompletion::Mode::MEMBER:
            {
                const LuaCompletion::Environment environment = MakeEnvironment(document, mCompletion.Line);
                const LuaCompletion::TypeRef type = context.Receiver.empty() ? LuaCompletion::TypeRef() : LuaCompletion::Resolve(environment, context.Receiver, context.ReceiverCalls);
                items = LuaCompletion::CompleteMembers(environment, type, context.MethodCall, document.Editor->GetText());
                break;
            }
            case LuaCompletion::Mode::NONE:
                break;
        }
        LuaCompletion::Rank(items, context.Prefix, mCompletionUsage);
        mCompletion.Items = std::move(items);
    }

    void ScriptEditorPanel::GatherStringValues(const LuaCompletion::Context& context, Vector<LuaCompletion::Item>& outItems)
    {
        LuaCallRules::Match match;
        if(!LuaCallRules::Find(context.Callee, context.Argument, match))
            return;

        AssetManager* assetManager = Core::GetAssetManager();
        auto add = [&outItems](const String& value, const String& detail) {
            if(std::none_of(outItems.begin(), outItems.end(), [&value](const LuaCompletion::Item& item) { return item.Label == value; }))
                outItems.push_back({ value, LuaCompletion::ItemKind::VALUE, detail, {}, {}, false, false, 0 });
        };
        auto addAssets = [&](AssetType type) {
            for(const auto& [id, metadata] : assetManager->GetRegistryMap())
            {
                if(metadata.IsValid() && (type == AssetType::NONE || metadata.Type == type))
                    add(metadata.RelativePath, String(SurgeReflect::EnumToString(metadata.Type)));
            }
        };

        switch(match.Kind)
        {
            case LuaCallRules::Role::ASSET:
                addAssets(match.Type);
                break;
            case LuaCallRules::Role::ASSET_OF_KIND:
                addAssets(LuaCallRules::AssetTypeFromName(context.FirstArgument));
                break;
            case LuaCallRules::Role::ASSET_KIND:
                for(const char* kind : LuaCallRules::AssetKindNames())
                    add(kind, "asset kind");
                break;
            case LuaCallRules::Role::ARRAY_ELEMENT:
                for(const char* element : LuaCallRules::ArrayElements())
                    add(element, "element type");
                break;
            case LuaCallRules::Role::OVERLAY_MODE:
                for(const char* mode : LuaCallRules::OverlayModes())
                    add(mode, "overlay mode");
                break;
            case LuaCallRules::Role::MODULE: // "Scripts/Game/State.lua" -> "Scripts.Game.State"
            case LuaCallRules::Role::SCRIPT_NAME:
                for(const auto& [id, metadata] : assetManager->GetRegistryMap())
                {
                    if(!metadata.IsValid() || metadata.Type != AssetType::SCRIPT)
                        continue;
                    if(match.Kind == LuaCallRules::Role::SCRIPT_NAME)
                    {
                        add(Path(metadata.RelativePath).stem().string(), metadata.RelativePath);
                        continue;
                    }
                    String module = (Path(metadata.RelativePath).parent_path() / Path(metadata.RelativePath).stem()).generic_string();
                    std::replace(module.begin(), module.end(), '/', '.');
                    add(module, metadata.RelativePath);
                }
                break;
            case LuaCallRules::Role::ENTITY_NAME:
                if(Scene* scene = static_cast<Editor*>(Core::GetClient())->GetContextScene())
                {
                    for(auto [handle, name] : scene->GetRegistry().view<NameComponent>().each())
                    {
                        if(!name.Name.empty())
                            add(name.Name, "entity");
                    }
                }
                break;
            case LuaCallRules::Role::WIDGET_NAME: // Every named widget of the project's UI layouts, cached (a big project has many layouts)
            {
                const double now = ImGui::GetTime();
                if(mWidgetNamesVersion != assetManager->GetRegistryVersion() || now - mWidgetNamesTime > WIDGET_NAMES_LIFETIME)
                {
                    mWidgetNamesVersion = assetManager->GetRegistryVersion();
                    mWidgetNamesTime = now;
                    mWidgetNames.clear();
                    for(const auto& [id, metadata] : assetManager->GetRegistryMap())
                    {
                        if(!metadata.IsValid() || metadata.Type != AssetType::UI_LAYOUT)
                            continue;
                        const Ref<UILayout> layout = assetManager->Load<UILayout>(id);
                        if(!layout)
                            continue;
                        const String file = FileName(metadata.RelativePath);
                        Vector<const UI::WidgetDesc*> pending = { &layout->Root };
                        while(!pending.empty())
                        {
                            const UI::WidgetDesc* desc = pending.back();
                            pending.pop_back();
                            if(!desc->Name.empty())
                                mWidgetNames.emplace_back(desc->Name, file);
                            for(const UI::WidgetDesc& child : desc->Children)
                                pending.push_back(&child);
                        }
                    }
                }
                for(const auto& [name, file] : mWidgetNames)
                    add(name, file);
                break;
            }
            case LuaCallRules::Role::LAYER:
                for(const String& layer : static_cast<Editor*>(Core::GetClient())->GetPhysicsSettings().LayerNames)
                {
                    if(!layer.empty())
                        add(layer, "physics layer");
                }
                break;
            case LuaCallRules::Role::BUS:
                for(const AudioBusSettings& bus : static_cast<Editor*>(Core::GetClient())->GetAudioSettings().Buses)
                    add(bus.Name, "audio bus");
                break;
            case LuaCallRules::Role::SNAPSHOT:
                add(AudioSettings::DEFAULT_SNAPSHOT, "audio snapshot (the mixer's bus settings)");
                for(const AudioSnapshot& snapshot : static_cast<Editor*>(Core::GetClient())->GetAudioSettings().Snapshots)
                    add(snapshot.Name, "audio snapshot");
                break;
        }
    }

    void ScriptEditorPanel::AcceptCompletion(Document& document, int index)
    {
        if(index < 0 || index >= static_cast<int>(mCompletion.Items.size()))
            return;
        const LuaCompletion::Item item = mCompletion.Items[static_cast<size_t>(index)];
        const LuaCompletion::Context context = mCompletion.Context;
        const size_t line = static_cast<size_t>(mCompletion.Line);
        mCompletionUsage[item.Label]++;
        CloseCompletion();

        TextEditor& editor = *document.Editor;
        if(item.Kind == LuaCompletion::ItemKind::SNIPPET) // The prefix, then the same expansion as prefix + Tab
        {
            editor.ReplaceSectionText(TextEditor::DocPos(line, static_cast<size_t>(context.ReplaceStart)), TextEditor::DocPos(line, static_cast<size_t>(context.ReplaceEnd)), item.Label);
            ExpandSnippet(document);
            return;
        }

        int start = context.ReplaceStart;
        String text = item.Label;
        if(context.Kind == LuaCompletion::Mode::MEMBER && !context.MethodCall && item.Kind == LuaCompletion::ItemKind::METHOD && start > 0)
        {
            start--; // entity.Destroy -> entity:Destroy: Lua passes the receiver with ':'
            text = ":" + text;
        }

        bool parentheses = false;
        if(context.Kind != LuaCompletion::Mode::STRING && item.Callable && Settings().InsertParentheses)
        {
            const std::vector<ImWchar> glyphs = editor.GetLineCodePoints(line);
            parentheses = !(context.ReplaceEnd < static_cast<int>(glyphs.size()) && glyphs[static_cast<size_t>(context.ReplaceEnd)] == '(');
        }
        if(parentheses)
            text += "()";

        editor.ReplaceSectionText(TextEditor::DocPos(line, static_cast<size_t>(start)), TextEditor::DocPos(line, static_cast<size_t>(context.ReplaceEnd)), text); // One undo step
        if(parentheses && item.HasParams) // Inside the brackets, its parameters shown
        {
            editor.SetCursor(TextEditor::DocPos(line, static_cast<size_t>(start + CodePointCount(text) - 1)));
            mParameterInfo.RequestOpen = true;
        }
        document.LastVersion = document.TextVersion; // Not a typed character: the popup doesn't open again on what was just inserted
    }

    void ScriptEditorPanel::CloseCompletion()
    {
        if(mCompletion.WheelOwned)
            ImGui::SetKeyOwner(ImGuiKey_MouseWheelY, ImGuiKeyOwner_NoOwner);
        mCompletion.Open = false;
        mCompletion.WheelOwned = false;
        mCompletion.Items.clear();
        mCompletion.Min = mCompletion.Max = ImVec2(0.0f, 0.0f);
    }

    void ScriptEditorPanel::UpdateParameterInfo(Document& document, ImWchar typed)
    {
        if(!document.TextFocused || document.External)
        {
            if(mParameterInfo.Document == document.ID)
                mParameterInfo.Visible = false;
            mParameterInfo.RequestOpen = false;
            return;
        }

        TextEditor& editor = *document.Editor;
        const TextEditor::DocPos cursor = editor.GetMainCursorPosition();
        const int line = static_cast<int>(cursor.line);
        bool show = mParameterInfo.Visible && mParameterInfo.Document == document.ID && mParameterInfo.Line == line;
        if(!show)
            show = mParameterInfo.RequestOpen || (Settings().ParameterInfo && (typed == '(' || typed == ','));
        mParameterInfo.RequestOpen = false;
        if(!show)
        {
            mParameterInfo.Visible = false;
            return;
        }

        const LuaCompletion::CallInfo call = LuaCompletion::AnalyzeCall(editor.GetLineCodePoints(cursor.line), static_cast<int>(cursor.index));
        LuaCompletion::Signature signature;
        if(!call.Valid || !LuaCompletion::FindSignature(MakeEnvironment(document, line), call, signature))
        {
            mParameterInfo.Visible = false; // Out of the call, or nothing known about it
            return;
        }
        mParameterInfo.Visible = true;
        mParameterInfo.Document = document.ID;
        mParameterInfo.Line = line;
        mParameterInfo.OpenColumn = call.OpenColumn;
        mParameterInfo.Argument = call.Argument;
        mParameterInfo.Signature = std::move(signature);
    }

    void ScriptEditorPanel::DrawCompletion(Document& document)
    {
        if(!mCompletion.Open || mCompletion.Document != document.ID || mCompletion.Items.empty())
            return;

        TextEditor& editor = *document.Editor;
        const ImVec2 anchor = editor.DocPos2ScreenPos(TextEditor::DocPos(static_cast<size_t>(mCompletion.Line), static_cast<size_t>(mCompletion.Context.ReplaceStart)));
        const float lineHeight = editor.GetLineHeight();
        ImFont* font = EditorUI::RegularFont();
        ImFont* bold = EditorUI::BoldFont();
        const float fontSize = COMPLETION_FONT_SIZE;
        const float rowHeight = CompletionRowHeight();
        const float box = fontSize + 1.0f;
        const int count = static_cast<int>(mCompletion.Items.size());
        const int visible = std::min(count, COMPLETION_ROWS);
        mCompletion.Scroll = std::clamp(mCompletion.Scroll, 0, std::max(count - visible, 0));

        // Width from the rows on screen: kind box, label, detail, owner
        float labelWidth = 0.0f, detailWidth = 0.0f, ownerWidth = 0.0f;
        for(int i = mCompletion.Scroll; i < mCompletion.Scroll + visible; i++)
        {
            const LuaCompletion::Item& item = mCompletion.Items[static_cast<size_t>(i)];
            labelWidth = std::max(labelWidth, bold->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, item.Label.c_str()).x);
            detailWidth = std::max(detailWidth, std::min(font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, item.Detail.c_str()).x, 320.0f));
            ownerWidth = std::max(ownerWidth, font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, item.Owner.c_str()).x);
        }
        const float labelX = COMPLETION_PADDING + box + 8.0f;
        const float width = std::clamp(labelX + labelWidth + 16.0f + detailWidth + 16.0f + ownerWidth + COMPLETION_PADDING * 2.0f + 6.0f, 260.0f, 760.0f);
        const float height = rowHeight * static_cast<float>(visible) + COMPLETION_PADDING * 2.0f;

        // Under the line, the labels aligned with the typed text; above it when there's no room (in the panel's viewport: it may float in its own window)
        const ImGuiViewport* viewport = ImGui::GetWindowViewport();
        ImVec2 min(std::floor(anchor.x - labelX), std::floor(anchor.y + lineHeight + 2.0f));
        if(min.y + height > viewport->WorkPos.y + viewport->WorkSize.y)
            min.y = std::floor(anchor.y - height - 2.0f);
        min.x = std::clamp(min.x, viewport->WorkPos.x, viewport->WorkPos.x + viewport->WorkSize.x - width);
        const ImVec2 max(min.x + width, min.y + height);
        mCompletion.Min = min;
        mCompletion.Max = max;

        ImDrawList* drawList = ImGui::GetForegroundDrawList();
        const EditorUI::Colors::Code::Palette& code = CodePalette();
        drawList->AddRectFilled(ImVec2(min.x + 2.0f, min.y + 4.0f), ImVec2(max.x + 2.0f, max.y + 4.0f), ToU32(EditorUI::WithAlpha(Colors::Black, 0.3f)), 7.0f);
        drawList->AddRectFilled(min, max, ToU32(Colors::PopupBackground), 6.0f);
        drawList->AddRect(min, max, ToU32(Colors::Tone20), 6.0f);

        auto kindStyle = [&code](LuaCompletion::ItemKind kind, const char*& outLetter) -> ImVec4 {
            switch(kind)
            {
                case LuaCompletion::ItemKind::KEYWORD: outLetter = "k"; return code.Keyword;
                case LuaCompletion::ItemKind::LOCAL: outLetter = "l"; return code.Variable;
                case LuaCompletion::ItemKind::PARAMETER: outLetter = "p"; return code.Variable;
                case LuaCompletion::ItemKind::FUNCTION: outLetter = "f"; return code.Method;
                case LuaCompletion::ItemKind::METHOD: outLetter = "m"; return code.Method;
                case LuaCompletion::ItemKind::FIELD: outLetter = "v"; return code.Variable;
                case LuaCompletion::ItemKind::TYPE: outLetter = "C"; return code.Type;
                case LuaCompletion::ItemKind::ENUM_MEMBER: outLetter = "e"; return code.EnumMember;
                case LuaCompletion::ItemKind::NAMESPACE: outLetter = "N"; return code.Namespace;
                case LuaCompletion::ItemKind::SNIPPET: outLetter = "s"; return Colors::Accent;
                case LuaCompletion::ItemKind::VALUE: outLetter = "\""; return code.String;
                case LuaCompletion::ItemKind::WORD: outLetter = "w"; return code.Text;
            }
            outLetter = "?";
            return code.Text;
        };

        const ImVec2 mouse = ImGui::GetMousePos();
        for(int i = 0; i < visible; i++)
        {
            const int index = mCompletion.Scroll + i;
            const LuaCompletion::Item& item = mCompletion.Items[static_cast<size_t>(index)];
            const ImVec2 rowMin(min.x + COMPLETION_PADDING, min.y + COMPLETION_PADDING + rowHeight * static_cast<float>(i));
            const ImVec2 rowMax(max.x - COMPLETION_PADDING, rowMin.y + rowHeight);
            const bool selected = index == mCompletion.Selected;
            if(selected)
                drawList->AddRectFilled(rowMin, rowMax, ToU32(Colors::Selection), 4.0f);
            else if(mouse.x >= rowMin.x && mouse.x < rowMax.x && mouse.y >= rowMin.y && mouse.y < rowMax.y)
                drawList->AddRectFilled(rowMin, rowMax, ToU32(EditorUI::WithAlpha(Colors::Ink, 0.05f)), 4.0f);

            const char* letter = "";
            const ImVec4 kindColor = kindStyle(item.Kind, letter);
            const float textY = std::floor(rowMin.y + (rowHeight - fontSize) * 0.5f);
            const ImVec2 boxMin(rowMin.x + 3.0f, std::floor(rowMin.y + (rowHeight - box) * 0.5f));
            const float letterSize = std::floor(fontSize * 0.8f);
            const ImVec2 letterExtent = bold->CalcTextSizeA(letterSize, FLT_MAX, 0.0f, letter);
            drawList->AddText(bold, letterSize, ImVec2(std::floor(boxMin.x + (box - letterExtent.x) * 0.5f), std::floor(boxMin.y + (box - letterExtent.y) * 0.5f)), ToU32(kindColor), letter);

            const float x = min.x + labelX;
            drawList->AddText(bold, fontSize, ImVec2(x, textY), ToU32(selected ? Colors::Ink : Colors::Text), item.Label.c_str());
            const float detailX = x + labelWidth + 16.0f;
            const float ownerX = max.x - COMPLETION_PADDING - 6.0f - font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, item.Owner.c_str()).x;
            drawList->PushClipRect(ImVec2(detailX, rowMin.y), ImVec2(std::max(detailX, ownerX - 10.0f), rowMax.y), true);
            drawList->AddText(font, fontSize, ImVec2(detailX, textY), ToU32(Colors::TextMuted), item.Detail.c_str());
            drawList->PopClipRect();
            drawList->AddText(font, fontSize, ImVec2(ownerX, textY), ToU32(Colors::Hint), item.Owner.c_str());
        }

        if(count > visible) // Where the rows on screen are in the whole list
        {
            const float trackHeight = height - COMPLETION_PADDING * 2.0f;
            const float thumbHeight = std::max(trackHeight * static_cast<float>(visible) / static_cast<float>(count), 12.0f);
            const float thumbY = min.y + COMPLETION_PADDING + (trackHeight - thumbHeight) * static_cast<float>(mCompletion.Scroll) / static_cast<float>(count - visible);
            drawList->AddRectFilled(ImVec2(max.x - 5.0f, thumbY), ImVec2(max.x - 2.0f, thumbY + thumbHeight), ToU32(Colors::Tone38), 2.0f);
        }

        // Documentation of the selected item beside the list (left of it when there's no room on the right)
        const LuaCompletion::Item& current = mCompletion.Items[static_cast<size_t>(mCompletion.Selected)];
        if(current.Doc.empty() && current.Detail.size() < 30)
            return;
        constexpr float DOC_WIDTH = 380.0f;
        const float wrap = DOC_WIDTH - COMPLETION_PADDING * 4.0f;
        const String title = current.Owner.empty() || current.Kind == LuaCompletion::ItemKind::SNIPPET || current.Kind == LuaCompletion::ItemKind::VALUE
                                 ? current.Label + current.Detail
                                 : current.Owner + (current.Kind == LuaCompletion::ItemKind::METHOD ? ":" : ".") + current.Label + current.Detail;
        const ImVec2 titleSize = bold->CalcTextSizeA(fontSize, FLT_MAX, wrap, title.c_str());
        const ImVec2 docSize = current.Doc.empty() ? ImVec2(0.0f, 0.0f) : font->CalcTextSizeA(fontSize, FLT_MAX, wrap, current.Doc.c_str());
        const float docHeight = COMPLETION_PADDING * 4.0f + titleSize.y + (current.Doc.empty() ? 0.0f : 8.0f + docSize.y);
        ImVec2 docMin(max.x + 6.0f, min.y);
        if(docMin.x + DOC_WIDTH > viewport->WorkPos.x + viewport->WorkSize.x)
            docMin.x = min.x - 6.0f - DOC_WIDTH;
        const ImVec2 docMax(docMin.x + DOC_WIDTH, docMin.y + docHeight);
        drawList->AddRectFilled(docMin, docMax, ToU32(Colors::PopupBackground), 6.0f);
        drawList->AddRect(docMin, docMax, ToU32(Colors::Tone20), 6.0f);
        const ImVec2 textPos(docMin.x + COMPLETION_PADDING * 2.0f, docMin.y + COMPLETION_PADDING * 2.0f);
        drawList->AddText(bold, fontSize, textPos, ToU32(Colors::Ink), title.c_str(), nullptr, wrap);
        if(!current.Doc.empty())
            drawList->AddText(font, fontSize, ImVec2(textPos.x, textPos.y + titleSize.y + 8.0f), ToU32(Colors::TextMuted), current.Doc.c_str(), nullptr, wrap);
    }

    void ScriptEditorPanel::DrawParameterInfo(Document& document)
    {
        if(!mParameterInfo.Visible || mParameterInfo.Document != document.ID)
            return;

        // name(a: Type, [b: Type], c)  RETURNS Return: the argument the cursor is in, in the accent color
        const LuaCompletion::Signature& signature = mParameterInfo.Signature;
        const int count = static_cast<int>(signature.Params.size());
        int current = mParameterInfo.Argument;
        if(count > 0 && current >= count && signature.Params.back().starts_with("..."))
            current = count - 1;

        struct Segment
        {
            String Text;
            bool Current = false;
        };
        Vector<Segment> segments;
        segments.push_back({ signature.Name + "(" });
        for(int i = 0; i < count; i++)
        {
            segments.push_back({ signature.Params[static_cast<size_t>(i)], i == current });
            if(i + 1 < count)
                segments.push_back({ ", " });
        }
        segments.push_back({ ")" + (signature.Returns.empty() ? String() : "  RETURNS " + signature.Returns) });

        ImFont* font = EditorUI::RegularFont();
        ImFont* bold = EditorUI::BoldFont();
        const float fontSize = COMPLETION_FONT_SIZE;
        float lineWidth = 0.0f;
        for(const Segment& segment : segments)
            lineWidth += (segment.Current ? bold : font)->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, segment.Text.c_str()).x;

        const String paramDoc = current >= 0 && current < count ? signature.ParamDocs[static_cast<size_t>(current)] : String();
        const String functionDoc = signature.Doc.substr(0, signature.Doc.find('\n'));
        constexpr float WRAP = 560.0f;
        const float width = std::min(std::max(lineWidth, 220.0f), WRAP) + COMPLETION_PADDING * 4.0f;
        const float textWrap = width - COMPLETION_PADDING * 4.0f;
        const ImVec2 paramDocSize = paramDoc.empty() ? ImVec2(0.0f, 0.0f) : font->CalcTextSizeA(fontSize, FLT_MAX, textWrap, paramDoc.c_str());
        const ImVec2 functionDocSize = functionDoc.empty() ? ImVec2(0.0f, 0.0f) : font->CalcTextSizeA(fontSize, FLT_MAX, textWrap, functionDoc.c_str());
        const float height = COMPLETION_PADDING * 4.0f + fontSize + (paramDoc.empty() ? 0.0f : 6.0f + paramDocSize.y) + (functionDoc.empty() ? 0.0f : 6.0f + functionDocSize.y);

        // Above the line (the completion list goes under it), below when the line is at the top
        TextEditor& editor = *document.Editor;
        const ImVec2 anchor = editor.DocPos2ScreenPos(TextEditor::DocPos(static_cast<size_t>(mParameterInfo.Line), static_cast<size_t>(mParameterInfo.OpenColumn)));
        const ImGuiViewport* viewport = ImGui::GetWindowViewport();
        ImVec2 min(std::floor(anchor.x), std::floor(anchor.y - height - 4.0f));
        if(min.y < viewport->WorkPos.y)
            min.y = std::floor(anchor.y + editor.GetLineHeight() + 4.0f);
        min.x = std::clamp(min.x, viewport->WorkPos.x, viewport->WorkPos.x + viewport->WorkSize.x - width);
        const ImVec2 max(min.x + width, min.y + height);

        ImDrawList* drawList = ImGui::GetForegroundDrawList();
        drawList->AddRectFilled(min, max, ToU32(Colors::PopupBackground), 6.0f);
        drawList->AddRect(min, max, ToU32(Colors::Tone20), 6.0f);
        float x = min.x + COMPLETION_PADDING * 2.0f;
        const float y = min.y + COMPLETION_PADDING * 2.0f;
        drawList->PushClipRect(min, max, true);
        for(const Segment& segment : segments)
        {
            ImFont* segmentFont = segment.Current ? bold : font;
            drawList->AddText(segmentFont, fontSize, ImVec2(x, y), ToU32(segment.Current ? Colors::Accent : Colors::Text), segment.Text.c_str());
            x += segmentFont->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, segment.Text.c_str()).x;
        }
        drawList->PopClipRect();
        float textY = y + fontSize + 6.0f;
        if(!paramDoc.empty())
        {
            drawList->AddText(font, fontSize, ImVec2(min.x + COMPLETION_PADDING * 2.0f, textY), ToU32(Colors::Text), paramDoc.c_str(), nullptr, textWrap);
            textY += paramDocSize.y + 6.0f;
        }
        if(!functionDoc.empty())
            drawList->AddText(font, fontSize, ImVec2(min.x + COMPLETION_PADDING * 2.0f, textY), ToU32(Colors::TextMuted), functionDoc.c_str(), nullptr, textWrap);
    }

    //////////////////////////////////////////////////////////////////////////
    // Project checks
    //////////////////////////////////////////////////////////////////////////

    void ScriptEditorPanel::UpdateDiagnostics(Document& document)
    {
        // The unsaved text, live (the Editor's ScriptChecker checks the saved files for the Console and Play). Always on
        TextEditor& editor = *document.Editor;
        if(document.External)
            return;

        const ScriptChecker& checker = static_cast<Editor*>(Core::GetClient())->GetScriptChecker(); // Owns the project snapshot (registry + layers), polled once a second
        const double now = ImGui::GetTime();
        const bool textChanged = document.DiagnosticsVersion != document.TextVersion;
        if(!textChanged && document.DiagnosticsProject == checker.GetProjectHash())
            return;
        if(textChanged && now - document.LastEditTime < DIAGNOSTICS_DELAY) // LastEditTime: UpdateReferenceHighlight, earlier this frame
            return;

        document.DiagnosticsVersion = document.TextVersion;
        document.DiagnosticsProject = checker.GetProjectHash();
        LuaDiagnostics::CodeContext code; // Same code checks as the saved files get: the tab's own symbols, the runtime's globals, open/saved modules
        code.Symbols = &DocumentSymbols(document);
        code.RuntimeGlobals = &checker.GetRuntimeGlobals();
        code.ModuleSymbols = [this](const String& module) { return ModuleSymbols(module); };
        document.Diagnostics = LuaDiagnostics::Check(editor.GetText(), checker.GetProject(), code);

        // The editor shows a squiggle's tooltip on hover
        editor.ClearSquiggles(DIAGNOSTIC_SQUIGGLE);
        for(const LuaDiagnostics::Diagnostic& diagnostic : document.Diagnostics)
        {
            const String tooltip = diagnostic.FixTitle.empty() ? diagnostic.Message : diagnostic.Message + "\nAlt+Shift+Q: " + diagnostic.FixTitle;
            const ImVec4 color = diagnostic.Level == LuaDiagnostics::Severity::WARNING ? Colors::Warning : Colors::TextMuted;
            editor.AddSquiggle(TextEditor::DocPos(static_cast<size_t>(diagnostic.Line), static_cast<size_t>(diagnostic.Column)),
                               TextEditor::DocPos(static_cast<size_t>(diagnostic.Line), static_cast<size_t>(diagnostic.EndColumn)), DIAGNOSTIC_SQUIGGLE, ToU32(color), tooltip);
        }
    }

    const LuaDiagnostics::Diagnostic* ScriptEditorPanel::FindDiagnostic(const Document& document, int line, int column) const
    {
        for(const LuaDiagnostics::Diagnostic& diagnostic : document.Diagnostics)
        {
            if(diagnostic.Line == line && column >= diagnostic.Column && column < diagnostic.EndColumn)
                return &diagnostic;
        }
        return nullptr;
    }

    const LuaDiagnostics::Diagnostic* ScriptEditorPanel::NextDiagnostic(const Document& document, bool forward) const
    {
        if(document.Diagnostics.empty())
            return nullptr;
        // In source order (the checks walk the tokens): the first one past the cursor, or the last one before it, wrapping around
        const TextEditor::DocPos cursor = document.Editor->GetMainCursorPosition();
        const auto before = [&cursor](const LuaDiagnostics::Diagnostic& diagnostic) {
            return static_cast<size_t>(diagnostic.Line) < cursor.line || (static_cast<size_t>(diagnostic.Line) == cursor.line && static_cast<size_t>(diagnostic.Column) < cursor.index);
        };
        const auto after = [&cursor](const LuaDiagnostics::Diagnostic& diagnostic) {
            return static_cast<size_t>(diagnostic.Line) > cursor.line || (static_cast<size_t>(diagnostic.Line) == cursor.line && static_cast<size_t>(diagnostic.Column) > cursor.index);
        };
        if(forward)
        {
            const auto found = std::find_if(document.Diagnostics.begin(), document.Diagnostics.end(), after);
            return found != document.Diagnostics.end() ? &*found : &document.Diagnostics.front();
        }
        const auto found = std::find_if(document.Diagnostics.rbegin(), document.Diagnostics.rend(), before);
        return found != document.Diagnostics.rend() ? &*found : &document.Diagnostics.back();
    }

    void ScriptEditorPanel::GoToDiagnostic(Document& document, bool forward)
    {
        const LuaDiagnostics::Diagnostic* diagnostic = NextDiagnostic(document, forward);
        if(!diagnostic)
        {
            EditorStatusBar::Get().Notify(Severity::Info, "No problems in this script", 2.0f);
            return;
        }
        const String message = diagnostic->Message;
        NavigateTo(document, diagnostic->Line, diagnostic->Column, 0);
        EditorStatusBar::Get().Notify(Severity::Warn, message, 4.0f);
    }

    void ScriptEditorPanel::ApplyFix(Document& document, const LuaDiagnostics::Diagnostic& diagnostic)
    {
        if(document.External || diagnostic.FixTitle.empty())
            return;
        TextEditor& editor = *document.Editor;
        const size_t line = static_cast<size_t>(diagnostic.Line);
        editor.ReplaceSectionText(TextEditor::DocPos(line, static_cast<size_t>(diagnostic.Column)), TextEditor::DocPos(line, static_cast<size_t>(diagnostic.EndColumn)), diagnostic.FixText);
        editor.SetFocus();
        mFocusWindow = true;
    }

    //////////////////////////////////////////////////////////////////////////
    // Quick info
    //////////////////////////////////////////////////////////////////////////

    void ScriptEditorPanel::UpdateQuickInfo(Document& document, ImGuiWindow* textWindow)
    {
        QuickInfoState& state = mQuickInfo;
        auto clear = [&state] {
            state.Line = -1;
            state.Resolved = false;
            state.Valid = false;
        };

        // Only while the mouse rests on the text: no button, drag, completion list or popup
        const ImVec2 mouse = ImGui::GetMousePos();
        if(!Settings().QuickInfo || !textWindow || ImGui::GetCurrentContext()->HoveredWindow != textWindow || ImGui::IsAnyMouseDown() || ImGui::GetDragDropPayload() ||
           mCompletion.Open || mSwitcherOpen || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
        {
            clear();
            return;
        }

        // The glyph under the mouse: the editor's own position rounds to the nearest caret slot, so test the glyphs on both sides of it
        TextEditor& editor = *document.Editor;
        const TextEditor::DocPos position = editor.GetDocPosAtMousePos(mouse);
        const std::vector<ImWchar> glyphs = editor.GetLineCodePoints(position.line);
        const float lineHeight = editor.GetLineHeight();
        int column = -1;
        for(size_t candidate = position.index > 0 ? position.index - 1 : 0; candidate <= position.index && candidate < glyphs.size(); candidate++)
        {
            const ImVec2 left = editor.DocPos2ScreenPos(TextEditor::DocPos(position.line, candidate));
            float right = editor.DocPos2ScreenPos(TextEditor::DocPos(position.line, candidate + 1)).x;
            if(right <= left.x) // Word wrap moved the next glyph to the next row
                right = left.x + editor.GetGlyphWidth();
            if(mouse.x >= left.x && mouse.x < right && mouse.y >= left.y && mouse.y < left.y + lineHeight)
            {
                column = static_cast<int>(candidate);
                break;
            }
        }
        if(column < 0 || !IsNameGlyph(glyphs[static_cast<size_t>(column)]) || FindDiagnostic(document, static_cast<int>(position.line), column))
        {
            clear(); // A flagged range: the squiggle shows its message
            return;
        }
        int start = column;
        while(start > 0 && IsNameGlyph(glyphs[static_cast<size_t>(start - 1)]))
            start--;

        // A new name (or the text changed under it) starts the delay again
        const int line = static_cast<int>(position.line);
        const double now = ImGui::GetTime();
        if(state.Document != document.ID || state.Line != line || state.Start != start || state.TextVersion != document.TextVersion)
        {
            state.Document = document.ID;
            state.Line = line;
            state.Start = start;
            state.TextVersion = document.TextVersion;
            state.Since = now;
            state.Resolved = false;
            state.Valid = false;
        }
        if(!state.Resolved && now - state.Since >= QUICK_INFO_DELAY)
        {
            state.Resolved = true; // Once per name: resolving walks the file's symbols
            state.Valid = LuaCompletion::Describe(MakeEnvironment(document, line), glyphs, column, state.Info);
        }
    }

    void ScriptEditorPanel::DrawQuickInfo(Document& document)
    {
        if(!mQuickInfo.Valid || mQuickInfo.Document != document.ID)
            return;

        // KIND, the signature / type in bold, the documentation, then each documented parameter
        const LuaCompletion::QuickInfo& info = mQuickInfo.Info;
        ImFont* font = EditorUI::RegularFont();
        ImFont* bold = EditorUI::BoldFont();
        const float fontSize = COMPLETION_FONT_SIZE;
        const float kindSize = std::floor(fontSize * 0.8f);
        const float padding = COMPLETION_PADDING * 2.0f;
        const float wrap = QUICK_INFO_WIDTH - padding * 2.0f;
        constexpr float GAP = 6.0f;
        constexpr float PARAM_GAP = 10.0f;

        String kind = info.Kind;
        std::transform(kind.begin(), kind.end(), kind.begin(), [](char c) { return static_cast<char>(std::toupper(static_cast<unsigned char>(c))); });
        const ImVec2 kindExtent = bold->CalcTextSizeA(kindSize, FLT_MAX, 0.0f, kind.c_str());
        const ImVec2 titleExtent = bold->CalcTextSizeA(fontSize, FLT_MAX, wrap, info.Title.c_str());
        const ImVec2 docExtent = info.Doc.empty() ? ImVec2(0.0f, 0.0f) : font->CalcTextSizeA(fontSize, FLT_MAX, wrap, info.Doc.c_str());

        float nameColumn = 0.0f; // Parameter names in one column, their docs aligned after it
        for(const String& name : info.ParamNames)
            nameColumn = std::max(nameColumn, bold->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, name.c_str()).x);
        nameColumn = std::min(nameColumn, wrap * 0.4f);
        const float paramWrap = std::max(wrap - nameColumn - PARAM_GAP, 40.0f);
        float contentWidth = std::max({ kindExtent.x, titleExtent.x, docExtent.x });
        float paramsHeight = 0.0f;
        Vector<ImVec2> paramExtents;
        paramExtents.reserve(info.ParamDocs.size());
        for(const String& doc : info.ParamDocs)
        {
            const ImVec2 extent = font->CalcTextSizeA(fontSize, FLT_MAX, paramWrap, doc.c_str());
            paramExtents.push_back(extent);
            contentWidth = std::max(contentWidth, nameColumn + PARAM_GAP + extent.x);
            paramsHeight += std::max(extent.y, fontSize) + 2.0f;
        }

        const float width = std::clamp(contentWidth, 200.0f, wrap) + padding * 2.0f;
        const float height = padding * 2.0f + kindExtent.y + 2.0f + titleExtent.y + (info.Doc.empty() ? 0.0f : GAP + docExtent.y) + (paramsHeight > 0.0f ? GAP + paramsHeight : 0.0f);

        // Under the hovered name, above it when there's no room
        TextEditor& editor = *document.Editor;
        const ImVec2 anchor = editor.DocPos2ScreenPos(TextEditor::DocPos(static_cast<size_t>(mQuickInfo.Line), static_cast<size_t>(info.Start)));
        const ImGuiViewport* viewport = ImGui::GetWindowViewport();
        ImVec2 min(std::floor(anchor.x), std::floor(anchor.y + editor.GetLineHeight() + 4.0f));
        if(min.y + height > viewport->WorkPos.y + viewport->WorkSize.y)
            min.y = std::floor(anchor.y - height - 4.0f);
        min.x = std::clamp(min.x, viewport->WorkPos.x, std::max(viewport->WorkPos.x, viewport->WorkPos.x + viewport->WorkSize.x - width));
        const ImVec2 max(min.x + width, min.y + height);

        ImDrawList* drawList = ImGui::GetForegroundDrawList();
        drawList->AddRectFilled(ImVec2(min.x + 2.0f, min.y + 4.0f), ImVec2(max.x + 2.0f, max.y + 4.0f), ToU32(EditorUI::WithAlpha(Colors::Black, 0.3f)), 7.0f);
        drawList->AddRectFilled(min, max, ToU32(Colors::PopupBackground), 6.0f);
        drawList->AddRect(min, max, ToU32(Colors::Tone20), 6.0f);

        const float x = min.x + padding;
        float y = min.y + padding;
        drawList->AddText(bold, kindSize, ImVec2(x, y), ToU32(Colors::Hint), kind.c_str());
        y += kindExtent.y + 2.0f;
        drawList->AddText(bold, fontSize, ImVec2(x, y), ToU32(Colors::Ink), info.Title.c_str(), nullptr, wrap);
        y += titleExtent.y;
        if(!info.Doc.empty())
        {
            y += GAP;
            drawList->AddText(font, fontSize, ImVec2(x, y), ToU32(Colors::Text), info.Doc.c_str(), nullptr, wrap);
            y += docExtent.y;
        }
        if(paramsHeight > 0.0f)
        {
            y += GAP;
            const ImU32 nameColor = ToU32(CodePalette().Variable);
            for(size_t i = 0; i < info.ParamDocs.size(); i++)
            {
                drawList->PushClipRect(ImVec2(x, y), ImVec2(x + nameColumn, y + fontSize), true);
                drawList->AddText(bold, fontSize, ImVec2(x, y), nameColor, info.ParamNames[i].c_str());
                drawList->PopClipRect();
                drawList->AddText(font, fontSize, ImVec2(x + nameColumn + PARAM_GAP, y), ToU32(Colors::TextMuted), info.ParamDocs[i].c_str(), nullptr, paramWrap);
                y += std::max(paramExtents[i].y, fontSize) + 2.0f;
            }
        }
    }

} // namespace Surge
