// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Panels/ProjectSettingsPanel.hpp"
#include "Surge/Core/Core.hpp"
#include "Surge/Asset/AssetManager.hpp"
#include "Surge/Physics/Physics.hpp"
#include "Surge/Audio/AudioEngine.hpp"
#include "Panels/AudioMixerPanel.hpp"
#include "Utility/EditorUI.hpp"
#include "Editor.hpp"

#include <imgui.h>
#include <imgui_stdlib.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <format>

namespace Surge
{
    namespace
    {
        constexpr float LABEL_WIDTH = 130.0f;
        constexpr float PAGE_LIST_WIDTH = 150.0f;
        constexpr std::array<const char*, static_cast<size_t>(ProjectSettingsPanel::Page::COUNT)> PAGE_NAMES = { "General", "Physics", "Audio" };
    }

    void ProjectSettingsPanel::Init(void*)
    {
        mCode = GetStaticCode();
    }

    void ProjectSettingsPanel::Open(Page page)
    {
        mPage = page;
        mFocusRequested = true;
    }

    void ProjectSettingsPanel::Render(bool* show)
    {
        if(mFocusRequested)
            *show = true;
        if(!*show)
            return;

        const char* name = PanelCodeToString(mCode);
        if(mFocusRequested)
        {
            ImGui::SetNextWindowFocus();
            mFocusRequested = false;
        }

        // First run with an older imgui.ini: take the place of the Physics panel this one replaced, else float in the middle
        if(!ImGui::FindWindowSettingsByID(ImHashStr(name)))
        {
            const ImGuiWindowSettings* old = ImGui::FindWindowSettingsByID(ImHashStr("Physics"));
            if(old && old->DockId != 0 && ImGui::DockBuilderGetNode(old->DockId))
                ImGui::SetNextWindowDockID(old->DockId, ImGuiCond_FirstUseEver);
            else
            {
                const ImGuiViewport* viewport = ImGui::GetMainViewport();
                ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f, viewport->WorkPos.y + viewport->WorkSize.y * 0.5f), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
            }
        }

        ImGui::SetNextWindowSize(ImVec2(720.0f, 560.0f), ImGuiCond_FirstUseEver);
        if(ImGui::Begin(name, show))
        {
            Editor* editor = static_cast<Editor*>(Core::GetClient());

            // Page list
            if(ImGui::BeginChild("##Pages", ImVec2(PAGE_LIST_WIDTH, 0.0f), ImGuiChildFlags_ResizeX))
            {
                for(size_t i = 0; i < PAGE_NAMES.size(); i++)
                {
                    const bool selected = mPage == static_cast<Page>(i);
                    if(selected)
                        ImGui::PushFont(EditorUI::BoldFont(), 0.0f);
                    if(ImGui::Selectable(PAGE_NAMES[i], selected, ImGuiSelectableFlags_None, ImVec2(0.0f, ImGui::GetFrameHeight())))
                        mPage = static_cast<Page>(i);
                    if(selected)
                        ImGui::PopFont();
                }
            }
            ImGui::EndChild();

            ImGui::SameLine();
            bool physicsChanged = false;
            bool audioChanged = false;
            bool projectChanged = false;
            if(ImGui::BeginChild("##Page"))
            {
                switch(mPage)
                {
                    case Page::GENERAL:
                        projectChanged = DrawGeneral();
                        break;
                    case Page::PHYSICS:
                    {
                        {
                            EditorUI::ScopedBoldFont bold { 20.0f };
                            EditorUI::TextCentered("JOLT Physics");
                        }
                        EditorUI::TextLinkOpenURLCentered("https://github.com/jrouwe/joltphysics", "https://github.com/jrouwe/joltphysics");

                        physicsChanged = DrawPhysicsWorld();
                        physicsChanged |= DrawPhysicsLayers();
                        physicsChanged |= DrawCollisionMatrix();
                        break;
                    }
                    case Page::AUDIO:
                        audioChanged = DrawAudio();
                        break;
                    default:
                        break;
                }
            }
            ImGui::EndChild();

            if(physicsChanged)
                Core::GetPhysics()->ApplySettings(editor->GetPhysicsSettings());
            if(audioChanged)
                Core::GetAudioEngine()->ApplySettings(editor->GetAudioSettings());
            mPendingSave |= physicsChanged || audioChanged || projectChanged;

            // Drags and text fields change the settings every frame, the project file is written once they are released
            if(mPendingSave && !ImGui::IsAnyItemActive())
            {
                editor->SaveProject();
                mPendingSave = false;
            }
        }
        ImGui::End();
    }

    bool ProjectSettingsPanel::DrawGeneral()
    {
        Editor* editor = static_cast<Editor*>(Core::GetClient());
        Project& project = editor->GetCurrentProjectForEdit();
        AssetManager* assetManager = Core::GetAssetManager();
        bool changed = false;

        EditorUI::SeparatorTitle("PROJECT");
        if(EditorUI::BeginPropertyTable("##General", LABEL_WIDTH))
        {
            EditorUI::TString("Name", "%s", project.Name.c_str());
            EditorUI::TLabel("Version");
            ImGui::InputText("##Version", &project.Version);
            changed |= ImGui::IsItemEdited();

            // Scene assets, sorted by path
            Vector<Pair<String, AssetID>> scenes;
            for(const auto& [id, metadata] : assetManager->GetRegistryMap())
            {
                if(metadata.Type == AssetType::SCENE && !HasFlag(metadata.Flags, AssetFlags::MISSING))
                    scenes.emplace_back(metadata.RelativePath, id);
            }
            std::sort(scenes.begin(), scenes.end(), [](const auto& a, const auto& b) { return a.Data1 < b.Data1; });

            EditorUI::TLabel("Start Scene", "The scene a build opens first");
            const char* preview = "None";
            for(const auto& [path, id] : scenes)
                if(id == project.StartScene)
                    preview = path.c_str();
            if(ImGui::BeginCombo("##StartScene", preview))
            {
                if(scenes.empty())
                    ImGui::TextDisabled("No scenes in the project");
                for(const auto& [path, id] : scenes)
                {
                    ImGui::PushID(static_cast<int>(id.Get() & 0x7FFFFFFF));
                    if(ImGui::Selectable(path.c_str(), id == project.StartScene))
                        editor->SetStartScene(id); // Saves the project
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }

            EditorUI::TString("File", "%s", editor->GetProjectFilePath().string().c_str());
            ImGui::EndTable();
        }
        return changed;
    }

    bool ProjectSettingsPanel::DrawAudio()
    {
        Editor* editor = static_cast<Editor*>(Core::GetClient());
        AudioSettings& settings = editor->GetAudioSettings();
        bool changed = false;

        {
            EditorUI::ScopedBoldFont bold { 20.0f };
            EditorUI::TextCentered("miniaudio");
        }
        EditorUI::TextLinkOpenURLCentered("https://miniaud.io", "https://miniaud.io");

        EditorUI::SeparatorTitle("VOICES");
        if(EditorUI::BeginPropertyTable("##Voices", LABEL_WIDTH))
        {
            changed |= EditorUI::TSlider<int>("Max Voices Mobile", &settings.MaxVoicesMobile, AudioSettings::MIN_VOICES, AudioSettings::MAX_VOICES);
            EditorUI::ItemTooltip("Sounds mixing at once on Android. Past it the least important sound (Priority, then loudness) gives its voice up:\n"
                                  "a loop goes virtual (keeps its time, comes back when a voice frees), a one-shot ends. Each voice costs mixer CPU every audio callback.");
            changed |= EditorUI::TSlider<int>("Max Voices Desktop", &settings.MaxVoicesDesktop, AudioSettings::MIN_VOICES, AudioSettings::MAX_VOICES);
            EditorUI::ItemTooltip("Sounds mixing at once on Windows (the Editor included). Music and Editor previews never take a voice.");
            ImGui::EndTable();
        }

        EditorUI::SeparatorTitle("ONE-SHOTS");
        if(EditorUI::BeginPropertyTable("##OneShots", LABEL_WIDTH))
        {
            changed |= EditorUI::TSlider<int>("Instances per Clip", &settings.MaxInstancesPerClip, 1, AudioSettings::MAX_INSTANCES_PER_CLIP);
            EditorUI::ItemTooltip("One-shots of the same clip playing at once (Audio.PlayOneShot): a new one replaces the oldest. Stops 30 stacked gunshots from clipping.");
            changed |= EditorUI::TSlider<float>("Repeat Guard (ms)", &settings.RepeatGuardMs, 0.0f, AudioSettings::MAX_REPEAT_GUARD_MS, "%.0f");
            EditorUI::ItemTooltip("A one-shot of a clip that started less than this ago is dropped: 20 coins picked up in one frame play one sound. 0 = off.");
            ImGui::EndTable();
        }

        if(EditorUI::Button("Reset Limits"))
        {
            const AudioSettings defaults;
            settings.MaxVoicesMobile = defaults.MaxVoicesMobile;
            settings.MaxVoicesDesktop = defaults.MaxVoicesDesktop;
            settings.MaxInstancesPerClip = defaults.MaxInstancesPerClip;
            settings.RepeatGuardMs = defaults.RepeatGuardMs;
            changed = true;
        }

        EditorUI::SeparatorTitle("MIXER");
        ImGui::TextDisabled("%zu buses, %zu ducking rules, %zu snapshots", settings.Buses.size(), settings.DuckRules.size(), settings.Snapshots.size());
        if(EditorUI::Button("OPEN MIXER", ImVec2(-1.0f, 0.0f)))
            editor->GetPanelManager().GetPanel<AudioMixerPanel>()->Open();
        return changed;
    }

    bool ProjectSettingsPanel::DrawPhysicsWorld()
    {
        PhysicsSettings& settings = static_cast<Editor*>(Core::GetClient())->GetPhysicsSettings();
        bool changed = false;

        EditorUI::SeparatorTitle("WORLD");
        if(EditorUI::BeginPropertyTable("##World", LABEL_WIDTH))
        {
            changed |= EditorUI::TProperty<glm::vec3>("Gravity", &settings.Gravity);
            changed |= EditorUI::TSlider<int>("Fixed Rate (Hz)", &settings.FixedRate, PhysicsSettings::MIN_FIXED_RATE, PhysicsSettings::MAX_FIXED_RATE);
            EditorUI::ItemTooltip("Simulation steps per second. Every step costs CPU: 30-60 Hz suits phones, higher rates only help fast or stacked bodies.");
            changed |= EditorUI::TSlider<int>("Substeps", &settings.CollisionSubsteps, 1, PhysicsSettings::MAX_SUBSTEPS);
            EditorUI::ItemTooltip("Collision iterations per step. More = stabler stacks and joints, linearly more CPU.");
            changed |= EditorUI::TSlider<int>("Max Bodies", &settings.MaxBodies, PhysicsSettings::MIN_BODIES, PhysicsSettings::MAX_BODIES);
            EditorUI::ItemTooltip("Body slots Jolt allocates up front (about 200 bytes each), character inner bodies included. Creating more fails with an error.\n"
                                  "Applies when no body exists: right away in edit mode, after Play stops otherwise.");
            changed |= EditorUI::TProperty<int>("Cloth Vertices (Mobile)", &settings.MobileClothVertices, 0, PhysicsSettings::MAX_CLOTH_VERTICES);
            EditorUI::ItemTooltip("Simulated cloth vertices at once on Android. A cloth over the budget is drawn as its plain mesh.\n"
                                  "Inspector > Cloth shows how many a mesh needs.");
            changed |= EditorUI::TProperty<int>("Cloth Vertices (Desktop)", &settings.DesktopClothVertices, 0, PhysicsSettings::MAX_CLOTH_VERTICES);
            EditorUI::ItemTooltip("The same on Windows, the Editor's Play included");
            EditorUI::TString("Fixed Step", "%.2f ms (Time.GetFixedDeltaTime)", settings.GetFixedTimestep() * 1000.0f);
            ImGui::EndTable();
        }

        if(EditorUI::Button("Reset World"))
        {
            const PhysicsSettings defaults;
            settings.Gravity = defaults.Gravity;
            settings.FixedRate = defaults.FixedRate;
            settings.CollisionSubsteps = defaults.CollisionSubsteps;
            settings.MaxBodies = defaults.MaxBodies;
            settings.MobileClothVertices = defaults.MobileClothVertices;
            settings.DesktopClothVertices = defaults.DesktopClothVertices;
            changed = true;
        }
        return changed;
    }

    bool ProjectSettingsPanel::DrawPhysicsLayers()
    {
        PhysicsSettings& settings = static_cast<Editor*>(Core::GetClient())->GetPhysicsSettings();
        bool changed = false;
        int removeLayer = -1;
        int freeLayer = -1;

        EditorUI::SeparatorTitle("LAYERS");

        if(ImGui::BeginTable("##Layers", 3, ImGuiTableFlags_SizingFixedFit))
        {
            const float buttonSize = ImGui::GetFrameHeight();
            ImGui::TableSetupColumn("Index", ImGuiTableColumnFlags_WidthFixed, LABEL_WIDTH);
            ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Remove", ImGuiTableColumnFlags_WidthFixed, buttonSize);

            for(int i = 0; i < PhysicsSettings::MAX_LAYERS; i++)
            {
                if(settings.LayerNames[i].empty())
                {
                    if(freeLayer < 0)
                        freeLayer = i;
                    continue;
                }

                ImGui::PushID(i);
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                ImGui::Text("Layer %d", i);
                ImGui::TableNextColumn();
                ImGui::SetNextItemWidth(-1.0f);

                // Edited through a copy: an emptied field is not applied (an empty name means unused, the row would vanish while typing)
                String name = settings.LayerNames[i];
                ImGui::BeginDisabled(i == 0); // "Default": every body starts there
                if(ImGui::InputText("##Name", &name) && !name.empty())
                {
                    settings.LayerNames[i] = name;
                    changed = true;
                }
                ImGui::TableNextColumn();
                if(i != 0 && EditorUI::Button("X", ImVec2(buttonSize, buttonSize)))
                    removeLayer = i;
                if(i != 0)
                    EditorUI::ItemTooltip("Remove the layer. Bodies still on it keep its index until they are moved to another layer");
                ImGui::EndDisabled();
                ImGui::PopID();
            }
            ImGui::EndTable();
        }

        // A removed layer collides with everything again, so adding it back starts clean
        if(removeLayer > 0)
        {
            settings.LayerNames[removeLayer].clear();
            for(int i = 0; i < PhysicsSettings::MAX_LAYERS; i++)
                settings.SetCollision(removeLayer, i, true);
            changed = true;
        }

        ImGui::BeginDisabled(freeLayer < 0);
        if(EditorUI::Button("ADD LAYER", ImVec2(-1.0f, 0.0f)))
        {
            settings.LayerNames[freeLayer] = std::format("Layer {}", freeLayer);
            changed = true;
        }
        ImGui::EndDisabled();
        if(freeLayer < 0)
            EditorUI::ItemTooltip("Every layer is in use");
        return changed;
    }

    bool ProjectSettingsPanel::DrawCollisionMatrix()
    {
        PhysicsSettings& settings = static_cast<Editor*>(Core::GetClient())->GetPhysicsSettings();
        bool changed = false;

        EditorUI::SeparatorTitle("COLLISION MATRIX");
        int layers[PhysicsSettings::MAX_LAYERS];
        int layerCount = 0;
        float labelWidth = 0.0f;
        for(int i = 0; i < PhysicsSettings::MAX_LAYERS; i++)
        {
            if(settings.LayerNames[i].empty())
                continue;
            layers[layerCount++] = i;
            labelWidth = std::max(labelWidth, ImGui::CalcTextSize(settings.LayerNames[i].c_str()).x);
        }

        // Unity layout: rows are layers top to bottom, columns the same layers reversed (rotated names on top),
        // so the symmetric matrix is one triangle and row r has cells for the layers >= its own.
        // Labels are "<index> <name>", indices right aligned in a two digit slot so the names line up
        const ImGuiStyle& style = ImGui::GetStyle();
        const float cell = ImGui::GetFrameHeight();
        const float pitch = cell + 3.0f;
        const float labelGap = style.ItemInnerSpacing.x * 2.0f;
        const float indexWidth = ImGui::CalcTextSize("00").x;
        const float indexGap = style.ItemInnerSpacing.x;
        labelWidth += indexWidth + indexGap;
        const float rowLabelWidth = labelWidth + labelGap;
        const float headerHeight = labelWidth + labelGap;
        const ImVec2 size(rowLabelWidth + pitch * static_cast<float>(layerCount), headerHeight + pitch * static_cast<float>(layerCount));
        auto columnLayerIndex = [layerCount](int column) { return layerCount - 1 - column; };

        ImGui::BeginChild("##CollisionMatrix", ImVec2(0.0f, size.y + style.ScrollbarSize), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("##Matrix", size);
        const bool hovered = ImGui::IsItemHovered();
        const bool activated = ImGui::IsItemActivated();
        const bool active = ImGui::IsItemActive();

        // Hit test: a cell, a row label or a column label (rotated name)
        const ImVec2 local(ImGui::GetMousePos().x - origin.x, ImGui::GetMousePos().y - origin.y);
        const int mouseRow = local.y >= headerHeight ? static_cast<int>((local.y - headerHeight) / pitch) : -1;
        const int mouseColumn = local.x >= rowLabelWidth ? static_cast<int>((local.x - rowLabelWidth) / pitch) : -1;
        const bool rowInRange = mouseRow >= 0 && mouseRow < layerCount;
        const bool columnInRange = mouseColumn >= 0 && mouseColumn < layerCount;

        int hoveredRow = -1;
        int hoveredColumn = -1;
        int hoveredLabelLayer = -1; // Index into layers
        if(hovered || active)
        {
            if(rowInRange && columnInRange && columnLayerIndex(mouseColumn) >= mouseRow)
            {
                hoveredRow = mouseRow;
                hoveredColumn = mouseColumn;
            }
            else if(hovered && rowInRange && local.x < rowLabelWidth)
                hoveredLabelLayer = mouseRow;
            else if(hovered && columnInRange && local.y < headerHeight)
                hoveredLabelLayer = columnLayerIndex(mouseColumn);
        }

        if(activated)
        {
            mPainting = hoveredRow >= 0; // A press on a layer name toggles that layer, dragging from it paints nothing
            if(mPainting)
                mPaintValue = !settings.ShouldCollide(layers[hoveredRow], layers[columnLayerIndex(hoveredColumn)]);
        }

        if(active && mPainting && hoveredRow >= 0)
        {
            const int a = layers[hoveredRow];
            const int b = layers[columnLayerIndex(hoveredColumn)];
            if(settings.ShouldCollide(a, b) != mPaintValue)
            {
                settings.SetCollision(a, b, mPaintValue);
                changed = true;
            }
        }

        // A layer name: every pair on (all off when they all collide already)
        if(activated && hoveredLabelLayer >= 0)
        {
            const int a = layers[hoveredLabelLayer];
            bool allOn = true;
            for(int i = 0; i < layerCount; i++)
                allOn &= settings.ShouldCollide(a, layers[i]);
            for(int i = 0; i < layerCount; i++)
                settings.SetCollision(a, layers[i], !allOn);
            changed = true;
        }

        ImDrawList* drawList = ImGui::GetWindowDrawList();
        const ImU32 textColor = ImGui::GetColorU32(ImGuiCol_Text);
        const ImU32 highlightColor = EditorUI::ToU32(EditorUI::Colors::Accent);
        const ImU32 bandColor = ImGui::GetColorU32(ImGuiCol_HeaderHovered, 0.35f);
        const int focusLayer = hoveredRow >= 0 ? hoveredRow : hoveredLabelLayer;
        const int focusColumnLayer = hoveredColumn >= 0 ? columnLayerIndex(hoveredColumn) : hoveredLabelLayer;

        // Crosshair: the hovered cell's row and column, from their labels
        if(hoveredRow >= 0)
        {
            const float rowY = origin.y + headerHeight + pitch * static_cast<float>(hoveredRow);
            const float columnX = origin.x + rowLabelWidth + pitch * static_cast<float>(hoveredColumn);
            drawList->AddRectFilled(ImVec2(origin.x, rowY - 1.5f), ImVec2(columnX + cell, rowY + cell + 1.5f), bandColor, 3.0f);
            drawList->AddRectFilled(ImVec2(columnX - 1.5f, origin.y), ImVec2(columnX + cell + 1.5f, rowY + cell), bandColor, 3.0f);
        }

        const ImVec2 rotatedLayoutPos = drawList->GetClipRectMin();
        const ImU32 indexColor = ImGui::GetColorU32(ImGuiCol_TextDisabled);
        for(int r = 0; r < layerCount; r++)
        {
            const char* name = settings.LayerNames[layers[r]].c_str();
            const bool focused = r == focusLayer || r == focusColumnLayer;
            const ImU32 color = focused ? highlightColor : textColor;
            char index[4];
            std::snprintf(index, sizeof(index), "%d", layers[r]);
            const float indexOffset = indexWidth - ImGui::CalcTextSize(index).x;
            const float textHeight = ImGui::GetTextLineHeight();

            // Row label
            const float rowY = origin.y + headerHeight + pitch * static_cast<float>(r);
            const float textY = rowY + (cell - textHeight) * 0.5f;
            drawList->AddText(ImVec2(origin.x + indexOffset, textY), focused ? highlightColor : indexColor, index);
            drawList->AddText(ImVec2(origin.x + indexWidth + indexGap, textY), color, name);

            // Column label of the same layer, reading bottom to top
            const int column = layerCount - 1 - r;
            const float columnX = origin.x + rowLabelWidth + pitch * static_cast<float>(column) + (cell - textHeight) * 0.5f;
            const float bottom = origin.y + headerHeight - labelGap * 0.5f;
            EditorUI::AddTextRotated(drawList, rotatedLayoutPos, ImVec2(columnX, bottom - indexOffset), focused ? highlightColor : indexColor, index);
            EditorUI::AddTextRotated(drawList, rotatedLayoutPos, ImVec2(columnX, bottom - indexWidth - indexGap), color, name);
        }

        const ImU32 cellColor = ImGui::GetColorU32(ImGuiCol_FrameBg);
        const ImU32 cellHoveredColor = ImGui::GetColorU32(ImGuiCol_FrameBgHovered);
        const ImU32 borderColor = ImGui::GetColorU32(ImGuiCol_Border);
        const float bulletRadius = cell * 0.3f;
        for(int r = 0; r < layerCount; r++)
        {
            for(int c = 0; c <= columnLayerIndex(r); c++)
            {
                const bool isHovered = r == hoveredRow && c == hoveredColumn;
                const ImVec2 min(origin.x + rowLabelWidth + pitch * static_cast<float>(c), origin.y + headerHeight + pitch * static_cast<float>(r));
                const ImVec2 max(min.x + cell, min.y + cell);
                drawList->AddRectFilled(min, max, isHovered ? cellHoveredColor : cellColor, 3.0f);
                drawList->AddRect(min, max, borderColor, 3.0f);

                // Bullet when the pair collides, an empty cell when it does not
                if(settings.ShouldCollide(layers[r], layers[columnLayerIndex(c)]))
                    drawList->AddCircleFilled(ImVec2((min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f), bulletRadius, highlightColor);
            }
        }
        ImGui::EndChild();

        if(hoveredRow >= 0 && !active)
        {
            const int a = layers[hoveredRow];
            const int b = layers[columnLayerIndex(hoveredColumn)];
            ImGui::SetTooltip("%s & %s\n%s", settings.LayerNames[a].c_str(), settings.LayerNames[b].c_str(), settings.ShouldCollide(a, b) ? "Collide with each other" : "Ignore each other");
        }
        else if(hoveredLabelLayer >= 0)
            ImGui::SetTooltip("Layer %d: click to toggle all of its pairs", layers[hoveredLabelLayer]);

        if(EditorUI::Button("Enable All"))
        {
            settings.CollisionMatrix.fill(0xFFFF);
            changed = true;
        }
        ImGui::SameLine();
        if(EditorUI::Button("Disable All"))
        {
            settings.CollisionMatrix.fill(0);
            changed = true;
        }

        int pairs = 0;
        int colliding = 0;
        for(int r = 0; r < layerCount; r++)
        {
            for(int c = r; c < layerCount; c++)
            {
                pairs++;
                colliding += settings.ShouldCollide(layers[r], layers[c]) ? 1 : 0;
            }
        }
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%d / %d pairs collide", colliding, pairs);
        return changed;
    }

} // namespace Surge
