// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Panels/ConsolePanel.hpp"
#include "Panels/ScriptEditorPanel.hpp"
#include "Console/EditorConsole.hpp"
#include "Utility/EditorUI.hpp"
#include "Editor.hpp"
#include "Surge/Asset/AssetManager.hpp"
#include "Surge/Core/Core.hpp"

#include <imgui.h>
#include <imgui_internal.h>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>

namespace Surge
{
    static const char* SeverityTag(Severity severity)
    {
        switch(severity)
        {
            case Severity::Trace: return "TRACE";
            case Severity::Info:  return "INFO";
            case Severity::Debug: return "DEBUG";
            case Severity::Warn:  return "WARN";
            case Severity::Error: return "ERROR";
            case Severity::Fatal: return "FATAL";
        }
        return "";
    }

    void ConsolePanel::Init(void*)
    {
        mCode = GetStaticCode();
    }

    void ConsolePanel::Render(bool* show)
    {
        if(mFocusWindow)
            *show = true;
        if(!*show)
            return;

        const char* windowName = PanelCodeToString(mCode);

        if(mFocusWindow)
        {
            ImGui::SetNextWindowFocus();
            mFocusWindow = false;
        }

        if(ImGui::Begin(windowName, show))
        {
            EditorConsole& console = EditorConsole::Get();
            {
                std::lock_guard<std::mutex> lock(console.GetMutex()); // Nothing in here may call Log()

                if(mFilterDirty || console.GetRevision() != mFilteredRevision)
                    RebuildFilter();

                DrawToolbar();
                DrawMessages();
                DrawDetails();
            }

            if(mClearRequested)
            {
                console.Clear();
                mClearRequested = false;
                mSelectedID = 0;
                mFilterDirty = true;
            }
            if(mOpenScript.IsValid())
            {
                static_cast<Editor*>(Core::GetClient())->GetPanelManager().GetPanel<ScriptEditorPanel>()->OpenScript(mOpenScript, mOpenScriptLine);
                mOpenScript = UUID::INVALID;
            }
        }
        ImGui::End();
    }

    void ConsolePanel::Focus()
    {
        ImGui::SetWindowFocus("Console");
        mFocusWindow = true;
    }

    void ConsolePanel::FocusWithSearch(const char* search)
    {
        std::snprintf(mSearch, sizeof(mSearch), "%s", search);
        mFilterDirty = true;
        mScrollToBottom = true;
        Focus();
    }

    void ConsolePanel::DrawToolbar()
    {
        EditorConsole& console = EditorConsole::Get();

        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8.0f, 4.0f));
        {
            EditorUI::ScopedBoldFont font;
            if(ImGui::Button("CLEAR"))
                mClearRequested = true; // Applied once the lock is released
        }
        ImGui::SameLine();
        ImGui::Checkbox("Clear on Play", &mClearOnPlay);
        ImGui::SameLine();
        if(ImGui::Checkbox("Auto-scroll", &mAutoScroll) && mAutoScroll)
            mScrollToBottom = true;

        char logsLabel[48], warningsLabel[48], errorsLabel[48];
        std::snprintf(logsLabel, sizeof(logsLabel), "%u LOGS###ConsoleLogs", console.GetCount(Severity::Trace) + console.GetCount(Severity::Info) + console.GetCount(Severity::Debug));
        std::snprintf(warningsLabel, sizeof(warningsLabel), "%u WARNINGS###ConsoleWarnings", console.GetWarningCount());
        std::snprintf(errorsLabel, sizeof(errorsLabel), "%u ERRORS###ConsoleErrors", console.GetErrorCount());

        // Search fills whatever the right aligned toggles leave
        const ImGuiStyle& style = ImGui::GetStyle();
        auto buttonWidth = [&style](const char* label) { return ImGui::CalcTextSize(label, nullptr, true).x + style.FramePadding.x * 2.0f; };
        const float togglesWidth = buttonWidth(logsLabel) + buttonWidth(warningsLabel) + buttonWidth(errorsLabel) + style.ItemSpacing.x * 3.0f;

        ImGui::SameLine();
        ImGui::SetNextItemWidth(std::max(100.0f, ImGui::GetContentRegionAvail().x - togglesWidth));
        if(ImGui::InputTextWithHint("##ConsoleSearch", "Search...", mSearch, sizeof(mSearch)))
            mFilterDirty = true;

        ImGui::SameLine();
        {
            EditorUI::ScopedBoldFont font;
            if(EditorUI::ColoredToggle(logsLabel, mShowLogs, EditorUI::SeverityColor(Severity::Trace)))
                mFilterDirty = true;
            ImGui::SameLine();
            if(EditorUI::ColoredToggle(warningsLabel, mShowWarnings, EditorUI::SeverityColor(Severity::Warn)))
                mFilterDirty = true;
            ImGui::SameLine();
            if(EditorUI::ColoredToggle(errorsLabel, mShowErrors, EditorUI::SeverityColor(Severity::Error)))
                mFilterDirty = true;
        }
        ImGui::PopStyleVar();

        if(mFilterDirty)
            RebuildFilter();
    }

    void ConsolePanel::DrawMessages()
    {
        const std::deque<ConsoleMessage>& messages = EditorConsole::Get().GetMessages();
        const bool hasSelection = mSelectedID != 0 && !messages.empty() && mSelectedID >= messages.front().ID && mSelectedID <= messages.back().ID;
        const float detailsHeight = hasSelection ? ImGui::GetTextLineHeightWithSpacing() * 6.0f : 0.0f;

        constexpr ImGuiTableFlags tableFlags = ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV;
        ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(6.0f, 2.0f));
        if(ImGui::BeginTable("##ConsoleTable", 4, tableFlags, ImVec2(0.0f, -detailsHeight)))
        {
            ImGui::TableSetupColumn("TIME", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoResize, ImGui::CalcTextSize("00:00:00").x);
            ImGui::TableSetupColumn("LEVEL", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("ERROR").x);
            ImGui::TableSetupColumn("MESSAGE", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("COUNT", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoResize, ImGui::CalcTextSize("x9999").x);

            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(mFiltered.size()));
            while(clipper.Step())
            {
                for(int row = clipper.DisplayStart; row < clipper.DisplayEnd; row++)
                {
                    const ConsoleMessage& message = messages[mFiltered[row]];
                    const ImVec4 color = EditorUI::SeverityColor(message.Level);
                    const bool emphasize = message.Level >= Severity::Warn;

                    ImGui::PushID(static_cast<int>(message.ID));
                    ImGui::TableNextRow();

                    ImGui::TableSetColumnIndex(0);
                    ImGui::PushStyleColor(ImGuiCol_Text, EditorUI::Colors::TextMuted);
                    if(ImGui::Selectable(message.Time, message.ID == mSelectedID, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap | ImGuiSelectableFlags_AllowDoubleClick))
                    {
                        // Double click: the message's first script location in the Script Editor
                        const bool doubleClicked = ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
                        Vector<ScriptLocation> locations = doubleClicked ? FindScriptLocations(message.Text, 1) : Vector<ScriptLocation>();
                        if(!locations.empty())
                        {
                            mSelectedID = message.ID;
                            mOpenScript = locations.front().Script;
                            mOpenScriptLine = locations.front().Line;
                        }
                        else
                            mSelectedID = (message.ID == mSelectedID && !doubleClicked) ? 0 : message.ID;
                    }
                    ImGui::PopStyleColor();
                    if(ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_Stationary))
                    {
                        const Vector<ScriptLocation> locations = FindScriptLocations(message.Text, 1);
                        if(!locations.empty())
                            ImGui::SetTooltip("Double click: open %s at line %d in the Script Editor", locations.front().Path.c_str(), locations.front().Line);
                    }

                    ImGui::TableSetColumnIndex(1);
                    {
                        EditorUI::ScopedBoldFont font;
                        ImGui::TextColored(color, "%s", SeverityTag(message.Level));
                    }

                    // First line only, the details pane shows the rest
                    ImGui::TableSetColumnIndex(2);
                    const char* textBegin = message.Text.c_str();
                    const char* textEnd = std::strchr(textBegin, '\n');
                    if(emphasize)
                        ImGui::PushStyleColor(ImGuiCol_Text, color);
                    ImGui::TextUnformatted(textBegin, textEnd ? textEnd : textBegin + message.Text.size());
                    if(emphasize)
                        ImGui::PopStyleColor();

                    ImGui::TableSetColumnIndex(3);
                    if(message.Count > 1)
                        ImGui::Text("X%u", message.Count);

                    ImGui::PopID();
                }
            }

            if(mScrollToBottom || (mAutoScroll && ImGui::GetScrollY() >= ImGui::GetScrollMaxY()))
                ImGui::SetScrollHereY(1.0f);
            mScrollToBottom = false;

            ImGui::EndTable();
        }
        ImGui::PopStyleVar();
    }

    void ConsolePanel::DrawDetails()
    {
        const std::deque<ConsoleMessage>& messages = EditorConsole::Get().GetMessages();
        if(mSelectedID == 0 || messages.empty() || mSelectedID < messages.front().ID || mSelectedID > messages.back().ID)
            return;

        // IDs are consecutive, so the slot is a subtraction away
        const ConsoleMessage& message = messages[static_cast<size_t>(mSelectedID - messages.front().ID)];

        EditorUI::StyledSeparator();
        if(ImGui::BeginChild("##ConsoleDetails"))
        {
            {
                EditorUI::ScopedBoldFont font;
                ImGui::TextColored(EditorUI::SeverityColor(message.Level), "%s", SeverityTag(message.Level));
            }
            ImGui::SameLine();
            ImGui::TextDisabled("%s", message.Time);
            if(message.Count > 1)
            {
                ImGui::SameLine();
                ImGui::Text("(Logged %u times in a row)", message.Count);
            }
            ImGui::SameLine();
            if(ImGui::SmallButton("Copy"))
                ImGui::SetClipboardText(message.Text.c_str());

            // Every script location of the message (the error, then its traceback frames): click opens it in the Script Editor
            const Vector<ScriptLocation> locations = FindScriptLocations(message.Text, 8);
            for(size_t i = 0; i < locations.size(); i++)
            {
                if(i > 0)
                    ImGui::SameLine();
                const String link = locations[i].Path + ":" + std::to_string(locations[i].Line) + "##ScriptLink" + std::to_string(i);
                if(ImGui::TextLink(link.c_str()))
                {
                    mOpenScript = locations[i].Script;
                    mOpenScriptLine = locations[i].Line;
                }
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip("Open in the Script Editor");
            }

            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextUnformatted(message.Text.c_str(), message.Text.c_str() + message.Text.size());
            ImGui::PopTextWrapPos();
        }
        ImGui::EndChild();
    }

    Vector<ConsolePanel::ScriptLocation> ConsolePanel::FindScriptLocations(const String& text, size_t maxCount)
    {
        // "<path>.lua:<line>" as Lua writes it ('@' + the asset path is the chunk name, Lua drops the '@'), resolved against the registry
        Vector<ScriptLocation> locations;
        AssetManager* assetManager = Core::GetAssetManager();
        auto isPathStop = [](char c) { return std::isspace(static_cast<unsigned char>(c)) || c == '"' || c == '\'' || c == '(' || c == '[' || c == ']' || c == '<' || c == '>' || c == ',' || c == ':' || c == '@'; };

        for(size_t position = text.find(".lua:"); position != String::npos && locations.size() < maxCount; position = text.find(".lua:", position + 5))
        {
            size_t end = position + 5;
            int line = 0;
            while(end < text.size() && std::isdigit(static_cast<unsigned char>(text[end])) && line < 10000000)
                line = line * 10 + (text[end++] - '0');
            if(end == position + 5 || line <= 0)
                continue;

            size_t start = position;
            while(start > 0 && !isPathStop(text[start - 1]))
                start--;
            String path = text.substr(start, position + 4 - start);
            std::replace(path.begin(), path.end(), '\\', '/');
            if(const size_t assets = path.rfind("Assets/"); assets != String::npos) // An absolute path: the part inside the Assets folder
                path = path.substr(assets + 7);

            // Not GetIDFromPath: its case-only miss warning would Log, and this runs under the console lock
            AssetID id = UUID::INVALID;
            if(assetManager)
            {
                for(const auto& [scriptID, metadata] : assetManager->GetRegistryMap())
                {
                    if(metadata.Type == AssetType::SCRIPT && metadata.RelativePath == path)
                    {
                        id = scriptID;
                        break;
                    }
                }
            }
            if(!id.IsValid())
                continue;
            const bool duplicate = std::any_of(locations.begin(), locations.end(), [&](const ScriptLocation& other) { return other.Script == id && other.Line == line; });
            if(!duplicate)
                locations.push_back({ id, path, line });
        }
        return locations;
    }

    void ConsolePanel::RebuildFilter()
    {
        EditorConsole& console = EditorConsole::Get();
        const std::deque<ConsoleMessage>& messages = console.GetMessages();

        mFiltered.clear();
        mFiltered.reserve(messages.size());
        for(size_t i = 0; i < messages.size(); i++)
        {
            if(PassesFilter(messages[i]))
                mFiltered.push_back(static_cast<Uint>(i));
        }

        mFilteredRevision = console.GetRevision();
        mFilterDirty = false;
    }

    bool ConsolePanel::PassesFilter(const ConsoleMessage& message) const
    {
        switch(message.Level)
        {
            case Severity::Trace:
            case Severity::Info:
            case Severity::Debug:
                if(!mShowLogs)
                    return false;
                break;
            case Severity::Warn:
                if(!mShowWarnings)
                    return false;
                break;
            case Severity::Error:
            case Severity::Fatal:
                if(!mShowErrors)
                    return false;
                break;
        }

        if(mSearch[0] == '\0') // No search
            return true;

        const char* searchEnd = mSearch + std::strlen(mSearch);
        auto it = std::search(message.Text.begin(), message.Text.end(), mSearch, searchEnd,
                              [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); });

        return it != message.Text.end();
    }

} // namespace Surge
