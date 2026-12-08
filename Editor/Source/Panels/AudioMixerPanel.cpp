// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Panels/AudioMixerPanel.hpp"
#include "Surge/Core/Core.hpp"
#include "Surge/Audio/AudioEngine.hpp"
#include "Utility/EditorUI.hpp"
#include "Editor.hpp"

#include <imgui.h>
#include <imgui_stdlib.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <format>

namespace Surge
{
    namespace
    {
        using namespace EditorUI;

        constexpr float STRIP_WIDTH = 124.0f;
        constexpr float FADER_HEIGHT = 170.0f;
        constexpr float FADER_WIDTH = 24.0f;
        constexpr float METER_WIDTH = 8.0f;
        constexpr float SCALE_WIDTH = 24.0f; // dB labels left of the fader
        constexpr float SCALE_FONT_SIZE = 11.0f;
        constexpr float MIN_DB = -60.0f; // The fader's bottom: silence
        constexpr float MAX_DB = 6.0f;   // AudioSettings::MAX_BUS_VOLUME
        constexpr float METER_FALL_DB_PER_SECOND = 30.0f;
        constexpr float SNAPSHOT_PREVIEW_SECONDS = 0.5f;
        constexpr std::array<float, 5> SCALE_TICKS = { 6.0f, 0.0f, -12.0f, -24.0f, -48.0f };
        constexpr std::array<const char*, 5> SCALE_LABELS = { "+6", "0", "-12", "-24", "-48" };

        float ToDb(float linear) { return linear <= 0.001f ? MIN_DB : std::clamp(20.0f * std::log10(linear), MIN_DB, MAX_DB); }
        float FromDb(float db) { return db <= MIN_DB ? 0.0f : std::min(std::pow(10.0f, db / 20.0f), AudioSettings::MAX_BUS_VOLUME); }

        // Fader law (position 0..1 <-> dB): square law over -60..+6, so the useful range gets the travel (0 dB at 70%, -24 dB at 30%)
        float DbToPosition(float db) { return db <= MIN_DB ? 0.0f : 1.0f - std::sqrt((MAX_DB - db) / (MAX_DB - MIN_DB)); }
        float PositionToDb(float position) { return position <= 0.001f ? MIN_DB : MAX_DB - (MAX_DB - MIN_DB) * (1.0f - position) * (1.0f - position); }

        const char* BusName(const AudioSettings& settings, uint16_t id)
        {
            const int index = settings.FindBusByID(id);
            return index >= 0 ? settings.Buses[static_cast<size_t>(index)].Name.c_str() : "?";
        }

        // A bus picker; exclude = a bus whose subtree (itself included) can't be chosen (a parent must not sit under its child)
        bool BusCombo(const char* id, const AudioSettings& settings, uint16_t& value, int exclude = -1, bool allowMaster = true)
        {
            bool changed = false;
            if(ImGui::BeginCombo(id, BusName(settings, value)))
            {
                for(const AudioBusSettings& bus : settings.Buses)
                {
                    if((!allowMaster && bus.ID == AudioSettings::MASTER) || (exclude >= 0 && settings.IsDescendant(bus.ID, static_cast<uint16_t>(exclude))))
                        continue;
                    if(ImGui::Selectable(bus.Name.c_str(), bus.ID == value))
                    {
                        value = bus.ID;
                        changed = true;
                    }
                }
                ImGui::EndCombo();
            }
            return changed;
        }

        bool ToggleButton(const char* label, bool active, const ImVec4& activeColor, const ImVec2& size)
        {
            ScopedButtonColor color(active ? activeColor : Colors::Tone22, active ? Colors::OnAccent : Colors::Text);
            return Button(label, size);
        }
    } // namespace

    void AudioMixerPanel::Init(void*)
    {
        mCode = GetStaticCode();
        mMeterDb.fill(MIN_DB);
    }

    void AudioMixerPanel::Shutdown()
    {
        SetMetering(false);
    }

    void AudioMixerPanel::Open()
    {
        mFocusRequested = true;
    }

    void AudioMixerPanel::SetMetering(bool enabled)
    {
        if(mMetering == enabled)
            return;
        mMetering = enabled;
        if(AudioEngine* audio = Core::GetAudioEngine())
            audio->SetMeteringEnabled(enabled);
        mMeterDb.fill(MIN_DB);
    }

    void AudioMixerPanel::Render(bool* show)
    {
        if(mFocusRequested)
            *show = true;
        if(!*show)
        {
            SetMetering(false);
            return;
        }

        if(mFocusRequested)
        {
            ImGui::SetNextWindowFocus();
            mFocusRequested = false;
        }

        const bool visible = ImGui::Begin(PanelCodeToString(mCode), show);
        SetMetering(visible && *show); // Docked behind another tab: no taps in the graph
        if(visible)
        {
            Editor* editor = static_cast<Editor*>(Core::GetClient());
            AudioSettings& settings = editor->GetAudioSettings();
            bool structureChanged = false;
            bool changed = DrawStrips(settings, structureChanged);
            changed |= DrawDucking(settings);
            changed |= DrawSnapshots(settings);

            if(structureChanged)
                settings.Sanitize();
            if(changed || structureChanged)
                Core::GetAudioEngine()->ApplySettings(settings);
            mPendingSave |= changed || structureChanged;

            // Faders and fields change the settings every frame, the project file is written once they are released
            if(mPendingSave && !ImGui::IsAnyItemActive())
            {
                editor->SaveProject();
                mPendingSave = false;
            }
        }
        ImGui::End();
    }

    bool AudioMixerPanel::DrawStrips(AudioSettings& settings, bool& structureChanged)
    {
        bool changed = false;

        // Toolbar
        const bool full = settings.Buses.size() >= AudioSettings::MAX_BUSES || settings.NextBusID == 0xFFFF;
        ImGui::BeginDisabled(full);
        if(Button("+ BUS"))
        {
            AudioBusSettings& bus = settings.Buses.emplace_back();
            bus.ID = settings.NextBusID++;
            bus.Name = std::format("Bus {}", bus.ID);
            bus.Parent = AudioSettings::MASTER;
            structureChanged = true;
        }
        ImGui::EndDisabled();
        ItemTooltip(full ? "16 buses at most" : "Add a bus under Master");
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%zu / %u buses. Double click a custom bus' name to rename it, right click for more", settings.Buses.size(), static_cast<Uint>(AudioSettings::MAX_BUSES));

        // Sized to the strips measured last frame: no vertical scrollbar, a horizontal one only when they don't fit
        const ImGuiStyle& style = ImGui::GetStyle();
        if(mStripsHeight <= 0.0f)
            mStripsHeight = FADER_HEIGHT + ImGui::GetFrameHeightWithSpacing() * 8.0f;
        const float height = mStripsHeight + style.WindowPadding.y * 2.0f + style.ScrollbarSize;
        if(!ImGui::BeginChild("##Strips", ImVec2(0.0f, height), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
        {
            ImGui::EndChild();
            return false;
        }

        // Index loop: a strip may delete its bus (structureChanged), the rest of the frame draws the shortened list
        float tallest = 0.0f;
        for(size_t i = 0; i < settings.Buses.size(); i++)
        {
            if(i > 0)
                ImGui::SameLine();
            changed |= DrawStrip(settings, i, structureChanged);
            tallest = std::max(tallest, ImGui::GetItemRectSize().y);
        }
        if(tallest > 0.0f)
            mStripsHeight = tallest;
        ImGui::EndChild();
        return changed;
    }

    bool AudioMixerPanel::DrawStrip(AudioSettings& settings, size_t index, bool& structureChanged)
    {
        AudioEngine* audio = Core::GetAudioEngine();
        AudioBusSettings& bus = settings.Buses[index];
        const bool builtin = AudioSettings::IsBuiltin(bus.ID);
        const AudioBusInfo info = audio->GetBusInfo(static_cast<int>(index));
        bool changed = false;

        ImGui::PushID(static_cast<int>(bus.ID));
        ImGui::BeginChild("##Strip", ImVec2(STRIP_WIDTH, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);
        const float width = ImGui::GetContentRegionAvail().x;

        // Name: right click renames/deletes custom buses
        if(mRenameBus == static_cast<int>(index))
        {
            ImGui::SetNextItemWidth(width);
            if(ImGui::IsWindowAppearing() || !ImGui::IsAnyItemActive())
                ImGui::SetKeyboardFocusHere();
            const bool commit = ImGui::InputText("##Rename", &mRenameText, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
            if(commit || ImGui::IsItemDeactivated())
            {
                if(!mRenameText.empty() && mRenameText != bus.Name)
                {
                    bus.Name = mRenameText;
                    structureChanged = true; // Sanitize keeps names unique
                }
                mRenameBus = -1;
            }
        }
        else
        {
            ScopedBoldFont bold;
            const ImVec4 nameColor = bus.ID == AudioSettings::MASTER ? Colors::Accent : Colors::Text;
            ImGui::PushStyleColor(ImGuiCol_Text, nameColor);
            ImGui::Selectable(bus.Name.c_str(), false, ImGuiSelectableFlags_None, ImVec2(width, 0.0f));
            ImGui::PopStyleColor();
            if(!builtin && ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
            {
                mRenameBus = static_cast<int>(index);
                mRenameText = bus.Name;
            }
        }
        if(BeginStyledPopupContextItem("##StripMenu"))
        {
            if(StyledMenuItem("Rename", nullptr, nullptr, !builtin))
            {
                mRenameBus = static_cast<int>(index);
                mRenameText = bus.Name;
            }
            if(StyledMenuItem("Reset Volume"))
            {
                bus.Volume = 1.0f;
                changed = true;
            }
            if(StyledMenuItem("Delete", nullptr, nullptr, !builtin))
            {
                // Its sources fall back to SFX, child buses to Master, rules and snapshot entries go (Sanitize)
                settings.Buses.erase(settings.Buses.begin() + static_cast<std::ptrdiff_t>(index));
                structureChanged = true;
                EndStyledPopup();
                ImGui::EndChild();
                ImGui::PopID();
                return changed;
            }
            if(builtin)
            {
                ImGui::Separator();
                ImGui::TextDisabled("Built-in buses can't be renamed or deleted");
            }
            EndStyledPopup();
        }

        // Output
        ImGui::SetNextItemWidth(width);
        if(bus.ID == AudioSettings::MASTER)
        {
            ImGui::BeginDisabled();
            ImGui::Button("DEVICE", ImVec2(width, 0.0f));
            ImGui::EndDisabled();
        }
        else if(BusCombo("##Parent", settings, bus.Parent, bus.ID))
            structureChanged = true;
        ItemTooltip("Output: the bus this one mixes into");

        // Scale | fader | meter, sharing one fader law so the ticks line up with both
        ImDrawList* drawList = ImGui::GetWindowDrawList();
        const float blockWidth = SCALE_WIDTH + 4.0f + FADER_WIDTH + 4.0f + METER_WIDTH;
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max((width - blockWidth) * 0.5f, 0.0f));
        const ImVec2 scaleMin = ImGui::GetCursorScreenPos();
        const float top = scaleMin.y;
        const float bottom = scaleMin.y + FADER_HEIGHT;
        const float grab = 2.0f + ImGui::GetStyle().GrabMinSize * 0.5f; // Where ImGui's slider puts the grab's center at the ends (2 px padding + half a grab)
        auto yOf = [&](float db) { return bottom - grab - (FADER_HEIGHT - grab * 2.0f) * DbToPosition(db); };
        for(size_t t = 0; t < SCALE_TICKS.size(); t++)
        {
            const float y = yOf(SCALE_TICKS[t]);
            const ImVec2 labelSize = ImGui::GetFont()->CalcTextSizeA(SCALE_FONT_SIZE, FLT_MAX, 0.0f, SCALE_LABELS[t]);
            drawList->AddText(ImGui::GetFont(), SCALE_FONT_SIZE, ImVec2(scaleMin.x + SCALE_WIDTH - 4.0f - labelSize.x, y - labelSize.y * 0.5f),
                              ToU32(SCALE_TICKS[t] == 0.0f ? Colors::Text : Colors::TextMuted), SCALE_LABELS[t]);
            drawList->AddLine(ImVec2(scaleMin.x + SCALE_WIDTH - 2.0f, y), ImVec2(scaleMin.x + SCALE_WIDTH + 2.0f, y), ToU32(Colors::Tone50));
        }
        ImGui::Dummy(ImVec2(SCALE_WIDTH, FADER_HEIGHT));

        ImGui::SameLine(0.0f, 4.0f);
        const float db = ToDb(bus.Volume);
        float position = bus.Volume <= 0.0f ? 0.0f : DbToPosition(db);
        if(ImGui::VSliderFloat("##Fader", ImVec2(FADER_WIDTH, FADER_HEIGHT), &position, 0.0f, 1.0f, "", ImGuiSliderFlags_NoRoundToFormat))
        {
            bus.Volume = FromDb(PositionToDb(position));
            changed = true;
        }
        if(ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        {
            bus.Volume = 1.0f;
            changed = true;
        }
        ItemTooltip("Volume (double click: 0 dB). Lua's Audio.SetBusVolume and snapshots work on top of / instead of it at runtime");

        ImGui::SameLine(0.0f, 4.0f);
        const ImVec2 meterMin = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2(METER_WIDTH, FADER_HEIGHT));
        {
            const float peak = audio->ReadBusPeak(static_cast<int>(index));
            float& shown = mMeterDb[index];
            shown = std::max(ToDb(peak), shown - METER_FALL_DB_PER_SECOND * ImGui::GetIO().DeltaTime);
            const float x0 = meterMin.x;
            const float x1 = meterMin.x + METER_WIDTH;
            drawList->AddRectFilled(ImVec2(x0, top), ImVec2(x1, bottom), ToU32(Colors::Tone10), 2.0f);
            if(shown > MIN_DB)
            {
                // Green to -6 dB, amber to 0 dB, red above: segments clipped at the level, so the colors stay at their dB
                const float levelY = yOf(shown);
                const float warnY = yOf(-6.0f);
                const float hotY = yOf(0.0f);
                drawList->AddRectFilled(ImVec2(x0, std::max(levelY, warnY)), ImVec2(x1, bottom), ToU32(Colors::Success));
                if(levelY < warnY)
                    drawList->AddRectFilled(ImVec2(x0, std::max(levelY, hotY)), ImVec2(x1, warnY), ToU32(Colors::Warning));
                if(levelY < hotY)
                    drawList->AddRectFilled(ImVec2(x0, levelY), ImVec2(x1, hotY), ToU32(Colors::Error));
            }
        }

        {
            const String volumeText = bus.Volume <= 0.0f ? String("-inf dB") : std::format("{:+.1f} dB", db);
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (width - ImGui::CalcTextSize(volumeText.c_str()).x) * 0.5f);
            ImGui::TextUnformatted(volumeText.c_str());
        }

        // Mute / solo
        const float half = (width - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
        if(ToggleButton("MUTE", bus.Muted, Colors::ErrorMuted, ImVec2(half, 0.0f)))
        {
            bus.Muted = !bus.Muted;
            changed = true;
        }
        ItemTooltip("Saved with the project. Lua: Audio.SetBusMuted");
        ImGui::SameLine();
        const bool solo = audio->IsBusSolo(static_cast<int>(index));
        if(ToggleButton("SOLO", solo, Colors::Accent, ImVec2(half, 0.0f)))
            audio->SetBusSolo(static_cast<int>(index), !solo);
        ItemTooltip("Audition: only soloed buses (and the buses above/under them) are heard. Editor only, never saved");

        // Low-pass: the top of the range means no filter in the graph at all
        ImGui::SetNextItemWidth(width);
        const bool filterOff = bus.LowPassHz >= AudioSettings::MAX_LOW_PASS_HZ - 1.0f;
        if(ImGui::DragFloat("##LowPass", &bus.LowPassHz, 25.0f, AudioSettings::MIN_LOW_PASS_HZ, AudioSettings::MAX_LOW_PASS_HZ, filterOff ? "LPF OFF" : "LPF %.0f Hz",
                            ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp))
            changed = true;
        ItemTooltip("Low-pass cutoff (muffled: under water, behind a wall, a pause menu). At 20 kHz the bus has no filter and costs nothing");

        // Game pause
        ImGui::BeginDisabled(bus.ID == AudioSettings::MASTER);
        if(ImGui::Checkbox("Game pause", &bus.PausesWithGame))
            changed = true;
        ImGui::EndDisabled();
        ItemTooltip(bus.ID == AudioSettings::MASTER ? "Master never pauses with the game: it would freeze the UI and music too"
                                                    : "Audio.SetPaused(true) freezes this bus (sounds resume where they stopped)");

        // Live state
        ImGui::PushStyleColor(ImGuiCol_Text, Colors::TextMuted);
        ImGui::Text("%u voice%s", info.Voices, info.Voices == 1 ? "" : "s");
        if(info.Paused)
            ImGui::TextColored(Colors::Warning, "PAUSED");
        else if(info.DuckDb < -0.1f)
            ImGui::Text("Duck %.1f dB", info.DuckDb);
        else
            ImGui::TextUnformatted(info.LowPassHz < AudioSettings::MAX_LOW_PASS_HZ - 1.0f ? "Filtered" : " ");
        ImGui::PopStyleColor();

        ImGui::EndChild();
        ImGui::PopID();
        return changed;
    }

    bool AudioMixerPanel::DrawDucking(AudioSettings& settings)
    {
        bool changed = false;
        SeparatorTitle("DUCKING", 6.0f);
        ImGui::TextDisabled("A bus gets quieter while anything plays on the trigger bus (or under it): music under voice lines");

        int remove = -1;
        constexpr ImGuiTableFlags TABLE_FLAGS = ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_NoHostExtendX | ImGuiTableFlags_RowBg | ImGuiTableFlags_PadOuterX;
        if(!settings.DuckRules.empty() && ImGui::BeginTable("##Ducking", 6, TABLE_FLAGS))
        {
            ImGui::TableSetupColumn("Bus to duck", ImGuiTableColumnFlags_WidthFixed, 140.0f);
            ImGui::TableSetupColumn("While this plays", ImGuiTableColumnFlags_WidthFixed, 140.0f);
            ImGui::TableSetupColumn("Amount (dB)", ImGuiTableColumnFlags_WidthFixed, 96.0f);
            ImGui::TableSetupColumn("Attack (s)", ImGuiTableColumnFlags_WidthFixed, 80.0f);
            ImGui::TableSetupColumn("Release (s)", ImGuiTableColumnFlags_WidthFixed, 80.0f);
            ImGui::TableSetupColumn("##Remove", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFrameHeight());
            ImGui::TableHeadersRow();
            for(size_t i = 0; i < settings.DuckRules.size(); i++)
            {
                AudioDuckRule& rule = settings.DuckRules[i];
                ImGui::PushID(static_cast<int>(i));
                ImGui::TableNextColumn();
                ImGui::SetNextItemWidth(-1.0f);
                changed |= BusCombo("##Target", settings, rule.Target, -1, false);
                ImGui::TableNextColumn();
                ImGui::SetNextItemWidth(-1.0f);
                changed |= BusCombo("##Trigger", settings, rule.Trigger);
                ImGui::TableNextColumn();
                ImGui::SetNextItemWidth(-1.0f);
                changed |= ImGui::DragFloat("##Amount", &rule.AmountDb, 0.1f, AudioSettings::MIN_DUCK_DB, 0.0f, "%.1f", ImGuiSliderFlags_AlwaysClamp);
                ImGui::TableNextColumn();
                ImGui::SetNextItemWidth(-1.0f);
                changed |= ImGui::DragFloat("##Attack", &rule.AttackSeconds, 0.01f, 0.0f, 10.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
                ImGui::TableNextColumn();
                ImGui::SetNextItemWidth(-1.0f);
                changed |= ImGui::DragFloat("##Release", &rule.ReleaseSeconds, 0.01f, 0.0f, 10.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
                ImGui::TableNextColumn();
                if(Button("X", ImVec2(ImGui::GetFrameHeight(), 0.0f)))
                    remove = static_cast<int>(i);
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        if(remove >= 0)
        {
            settings.DuckRules.erase(settings.DuckRules.begin() + remove);
            changed = true;
        }

        ImGui::BeginDisabled(settings.DuckRules.size() >= AudioSettings::MAX_DUCK_RULES);
        if(Button("ADD RULE"))
        {
            settings.DuckRules.emplace_back(); // Music under Voice, -10 dB
            changed = true;
        }
        ImGui::EndDisabled();

        // A rule whose buses are invalid (target = trigger) would be dropped by the engine: say so instead of silently ignoring it
        for(const AudioDuckRule& rule : settings.DuckRules)
        {
            if(rule.Target == rule.Trigger)
            {
                ImGui::SameLine();
                ImGui::TextColored(Colors::Warning, "A bus can't duck itself");
                break;
            }
        }
        return changed;
    }

    bool AudioMixerPanel::DrawSnapshots(AudioSettings& settings)
    {
        AudioEngine* audio = Core::GetAudioEngine();
        bool changed = false;
        SeparatorTitle("SNAPSHOTS", 6.0f);
        ImGui::TextDisabled("Named mixes (volume + low-pass per bus). Lua: Audio.SetSnapshot(\"Name\", seconds). Default = the strips above");

        const String& active = audio->GetSnapshot();
        int remove = -1;
        if(ImGui::BeginTable("##Snapshots", 2, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_NoHostExtendX | ImGuiTableFlags_RowBg | ImGuiTableFlags_PadOuterX))
        {
            ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed, 220.0f);
            ImGui::TableSetupColumn("##Actions", ImGuiTableColumnFlags_WidthFixed, ActionButtonWidth("CAPTURE") + ActionButtonWidth("APPLY") + ImGui::GetFrameHeight() + 16.0f);

            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(active == AudioSettings::DEFAULT_SNAPSHOT ? Colors::Accent : Colors::Text, "%s", AudioSettings::DEFAULT_SNAPSHOT);
            ImGui::TableNextColumn();
            if(Button("APPLY##Default"))
                audio->SetSnapshot(AudioSettings::DEFAULT_SNAPSHOT, SNAPSHOT_PREVIEW_SECONDS);

            for(size_t i = 0; i < settings.Snapshots.size(); i++)
            {
                AudioSnapshot& snapshot = settings.Snapshots[i];
                ImGui::PushID(static_cast<int>(i));
                ImGui::TableNextColumn();
                ImGui::SetNextItemWidth(-1.0f);
                if(snapshot.Name == active)
                    ImGui::PushStyleColor(ImGuiCol_Text, Colors::Accent);
                String name = snapshot.Name;
                // Lua finds snapshots by name: empty, "Default" and duplicates are not taken
                if(ImGui::InputText("##Name", &name) && !name.empty() && name != AudioSettings::DEFAULT_SNAPSHOT && settings.FindSnapshot(name) < 0)
                {
                    snapshot.Name = std::move(name);
                    changed = true;
                }
                if(snapshot.Name == active)
                    ImGui::PopStyleColor();

                ImGui::TableNextColumn();
                if(Button("CAPTURE"))
                {
                    snapshot.Buses.clear();
                    snapshot.Buses.reserve(settings.Buses.size());
                    for(const AudioBusSettings& bus : settings.Buses)
                        snapshot.Buses.push_back(AudioSnapshotBus { bus.ID, bus.Volume, bus.LowPassHz });
                    changed = true;
                }
                ItemTooltip("Store every strip's volume and low-pass in this snapshot");
                ImGui::SameLine();
                if(Button("APPLY"))
                    audio->SetSnapshot(snapshot.Name, SNAPSHOT_PREVIEW_SECONDS);
                ItemTooltip(snapshot.Buses.empty() ? "Empty: CAPTURE the strips first" : "Blend to it over 0.5 s (also in edit mode, to listen)");
                ImGui::SameLine();
                if(Button("X", ImVec2(ImGui::GetFrameHeight(), 0.0f)))
                    remove = static_cast<int>(i);
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        if(remove >= 0)
        {
            settings.Snapshots.erase(settings.Snapshots.begin() + remove);
            changed = true;
        }

        ImGui::BeginDisabled(settings.Snapshots.size() >= AudioSettings::MAX_SNAPSHOTS);
        if(Button("ADD SNAPSHOT"))
        {
            AudioSnapshot& snapshot = settings.Snapshots.emplace_back();
            snapshot.Name = std::format("Snapshot {}", settings.Snapshots.size());
            changed = true;
        }
        ImGui::EndDisabled();
        return changed;
    }

} // namespace Surge
