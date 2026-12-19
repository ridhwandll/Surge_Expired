// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Panels/DiagnosticsPanel.hpp"
#include "Panels/ProjectSettingsPanel.hpp"
#include "Panels/AudioMixerPanel.hpp"
#include "Surge/Audio/AudioEngine.hpp"
#include "Surge/Audio/Audio.hpp"
#include "Surge/Asset/AssetManager.hpp"
#include "Surge/Core/Core.hpp"
#include "Surge/Asset/Asset.hpp"
#include "Surge/Graphics/RHI/RHI.hpp"
#include "Surge/Graphics/Renderer/Renderer.hpp"
#include "Surge/Network/Network.hpp"
#include "Surge/Physics/Physics.hpp"
#include "SurgeReflect/Enum.hpp"
#include "Utility/EditorUI.hpp"
#include "Editor.hpp"

#include <imgui.h>
#include <algorithm>
#include <cmath>
#include <array>
#include <format>

namespace Surge
{
    namespace
    {
        constexpr std::array<float, 4> BUDGET_RATES = { 30.0f, 60.0f, 90.0f, 120.0f };
        constexpr std::array<const char*, 4> BUDGET_NAMES = { "30 Hz", "60 Hz", "90 Hz", "120 Hz" };
        constexpr std::array<const char*, static_cast<size_t>(DiagnosticsPanel::Tab::COUNT)> TAB_NAMES = { "Overview", "Rendering", "Scripting", "Physics", "Audio", "Network", "Memory" };

        namespace Colors = EditorUI::Colors;
        using EditorUI::ToU32;
        using EditorUI::WithAlpha;

        // One color per system, the Inspector's component colors where there is one
        constexpr ImU32 GPU_COLOR = ToU32(Colors::Blue);
        constexpr ImU32 RENDER_COLOR = ToU32(Colors::Component::Camera);
        constexpr ImU32 SCRIPT_COLOR = ToU32(Colors::Component::Script);
        constexpr ImU32 PHYSICS_COLOR = ToU32(Colors::Component::Physics);
        constexpr ImU32 AUDIO_COLOR = ToU32(Colors::Component::Audio);
        constexpr ImU32 NETWORK_COLOR = ToU32(Colors::Asset::Prefab);
        constexpr float GRAPH_HEIGHT = 96.0f;
        constexpr float SMALL_GRAPH_HEIGHT = 72.0f;

        // Frame time is what the game gets: on target (within a few % of jitter) is green
        ImU32 FrameColor(float milliseconds, float budget)
        {
            if(milliseconds <= budget * 1.05f)
                return ImGui::GetColorU32(Colors::Success);
            return ImGui::GetColorU32(milliseconds <= budget * 1.25f ? Colors::Warning : Colors::Error);
        }

        void Note(const char* text)
        {
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::TextWrapped("%s", text);
            ImGui::PopStyleColor();
        }

        EditorUI::GraphRing Ring(const FrameHistory& history) { return { FrameHistory::SIZE, history.Offset, history.Count }; }

        Editor* GetEditor() { return static_cast<Editor*>(Core::GetClient()); }
    } // namespace

    void DiagnosticsPanel::Init(void*)
    {
        mCode = GetStaticCode();
    }

    void DiagnosticsPanel::Open(Tab tab)
    {
        mRequestedTab = static_cast<int>(tab);
        mFocusRequested = true;
    }

    float DiagnosticsPanel::GetBudget() const
    {
        return 1000.0f / BUDGET_RATES[mBudgetIndex];
    }

    ImU32 DiagnosticsPanel::BudgetColor(float milliseconds, float budget)
    {
        if(milliseconds <= budget * 0.8f)
            return ImGui::GetColorU32(Colors::Success);
        return ImGui::GetColorU32(milliseconds <= budget ? Colors::Warning : Colors::Error);
    }

    void DiagnosticsPanel::Render(bool* show)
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

        // First run with an older imgui.ini: take the place of the Renderer panel this one replaced
        if(!ImGui::FindWindowSettingsByID(ImHashStr(name)))
        {
            const ImGuiWindowSettings* old = ImGui::FindWindowSettingsByID(ImHashStr("Renderer"));
            if(old && old->DockId != 0 && ImGui::DockBuilderGetNode(old->DockId))
                ImGui::SetNextWindowDockID(old->DockId, ImGuiCond_FirstUseEver);
        }

        ImGui::SetNextWindowSize(ImVec2(460.0f, 680.0f), ImGuiCond_FirstUseEver);
        if(ImGui::Begin(name, show))
        {
            // Reading the timings keeps Diagnostics measuring: only while this window is visible and not frozen
            Diagnostics* diagnostics = Core::GetDiagnostics();
            if(!mFrozen)
                mTimings = &diagnostics->GetTimings();
            mCounters = &diagnostics->GetCounters();
            mHistory = &diagnostics->GetHistory();

            DrawHeader();

            if(ImGui::BeginTabBar("##DiagnosticsTabs", ImGuiTabBarFlags_DrawSelectedOverline | ImGuiTabBarFlags_FittingPolicyScroll))
            {
                for(int i = 0; i < static_cast<int>(Tab::COUNT); i++)
                {
                    const ImGuiTabItemFlags flags = mRequestedTab == i ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
                    if(!ImGui::BeginTabItem(TAB_NAMES[static_cast<size_t>(i)], nullptr, flags))
                        continue;

                    const Tab tab = static_cast<Tab>(i);
                    if(tab == Tab::RENDERING) // Sub tabs, the Graph visualizer and the scope table manage their own space
                        DrawRendering();
                    else
                    {
                        if(ImGui::BeginChild("##TabBody"))
                        {
                            switch(tab)
                            {
                                case Tab::OVERVIEW: DrawOverview(); break;
                                case Tab::SCRIPTING: DrawScripting(); break;
                                case Tab::PHYSICS: DrawPhysics(); break;
                                case Tab::AUDIO: DrawAudio(); break;
                                case Tab::NETWORK: DrawNetwork(); break;
                                case Tab::MEMORY: DrawMemory(); break;
                                default: break;
                            }
                        }
                        ImGui::EndChild();
                    }
                    ImGui::EndTabItem();
                }
                mRequestedTab = -1;
                ImGui::EndTabBar();
            }
        }
        ImGui::End();
    }

    void DiagnosticsPanel::DrawHeader()
    {
        Diagnostics* diagnostics = Core::GetDiagnostics();
        const ImGuiStyle& style = ImGui::GetStyle();

        const bool supported = diagnostics->SupportsGPUTiming();
        bool gpuTiming = supported && diagnostics->IsGPUTimingEnabled();
        ImGui::BeginDisabled(!supported);
        if(ImGui::Checkbox("GPU Timing", &gpuTiming))
            diagnostics->SetGPUTimingEnabled(gpuTiming);
        ImGui::EndDisabled();
        if(supported)
            EditorUI::ItemTooltip("Timestamp queries around every render graph group and pass, results arrive 2 frames late");
        else
            EditorUI::ItemTooltip(RHISettings::GPU_TIMING ? "This GPU's queue has no timestamp support" : "GPU timing is compiled out (RHISettings::GPU_TIMING)");

        if(gpuTiming && Core::GetRenderer()->GetRHI()->IsValidationLayerEnabled())
        {
            ImGui::SameLine();
            ImGui::TextColored(EditorUI::Colors::Warning, "Validation layer on: GPU times read high numbers!");
            EditorUI::ItemTooltip("The Vulkan validation layer adds CPU and GPU overhead to every command, so these timings are not representative. Profile a Release build with Validation Layer OFF for real numbers!");
        }

        // Target budget + FREEZE, right aligned
        const float comboWidth = ImGui::CalcTextSize("120 Hz").x + ImGui::GetFrameHeight() + style.FramePadding.x * 2.0f;
        const float labelWidth = ImGui::CalcTextSize("Target").x + style.ItemInnerSpacing.x;
        const float freezeWidth = ImGui::CalcTextSize("FREEZE").x + style.FramePadding.x * 2.0f;
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(ImGui::GetContentRegionAvail().x - comboWidth - labelWidth - freezeWidth - style.ItemSpacing.x, 0.0f));
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("Target");
        ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
        ImGui::SetNextItemWidth(comboWidth);
        if(ImGui::BeginCombo("##Budget", BUDGET_NAMES[mBudgetIndex]))
        {
            for(Uint i = 0; i < BUDGET_RATES.size(); i++)
                if(ImGui::Selectable(BUDGET_NAMES[i], i == mBudgetIndex))
                    mBudgetIndex = i;
            ImGui::EndCombo();
        }
        EditorUI::ItemTooltip("Frame budget the timings are judged against: green under 80%, amber up to it, red past it");

        ImGui::SameLine();
        const bool wasFrozen = mFrozen;
        EditorUI::ColoredToggle("FREEZE", mFrozen, Colors::Accent);
        EditorUI::ItemTooltip("Holds the numbers shown, measuring goes idle while frozen");
        if(mFrozen && !wasFrozen && mTimings)
        {
            mFrozenTimings = *mTimings;
            mFrozenCounters = *mCounters;
            mFrozenHistory = *mHistory;
        }
    }

    void DiagnosticsPanel::DrawOverview()
    {
        const FrameTimings& timings = Timings();
        const FrameCounters& counters = Counters();
        const FrameHistory& history = History();
        const float budget = GetBudget();
        const bool gpu = timings.GPUTiming;

        std::array<EditorUI::StatCard, 4> cards = { {
            { "Frame", std::format("{:.2f} ms", timings.FrameMs), std::format("{:.0f} fps  peak {:.2f}", timings.FPS, timings.FrameMaxMs),
              std::format("Frame time: the CPU work plus every wait (GPU, swapchain, frame pacing, frame cap), averaged over {:.1f} s", Diagnostics::WINDOW),
              FrameColor(timings.FrameMs, budget), timings.FrameMs / budget },
            { "CPU work", std::format("{:.2f} ms", timings.CPUWorkMs), std::format("{:.0f}% of {:.1f} ms  peak {:.2f}", timings.CPUWorkMs / budget * 100.0f, budget, timings.CPUWorkMaxMs),
              String("The frame's own CPU time, without waiting on the GPU, the swapchain or the frame cap"), BudgetColor(timings.CPUWorkMs, budget), timings.CPUWorkMs / budget },
            { "GPU work", String("-"), String("GPU timing off"), String("Turn GPU Timing on to measure the GPU"), 0, -1.0f },
            { "GPU memory", std::format("{} MB", counters.GPUMemoryMB),
              std::format("of {} MB  process {:.0f} MB", counters.GPUMemoryBudgetMB, counters.ProcessMemoryMB),
              String("Device memory the RHI allocated, of the budget the driver reports"), ToU32(Colors::Tone60),
              counters.GPUMemoryBudgetMB > 0 ? static_cast<float>(counters.GPUMemoryMB) / static_cast<float>(counters.GPUMemoryBudgetMB) : 0.0f },
        } };
        if(gpu)
        {
            cards[2] = { "GPU work", std::format("{:.2f} ms", timings.GPUWorkMs),
                         std::format("{:.0f}%  display wait {:.2f}", timings.GPUWorkMs / budget * 100.0f, timings.GPUDisplayWaitMs),
                         std::format("Every timed scope (views + main graph)\nWaiting for the display (vsync, not work): {:.2f} ms\nWhole command buffer: {:.2f} ms", timings.GPUDisplayWaitMs, timings.GPUCommandBufferMs),
                         BudgetColor(timings.GPUWorkMs, budget), timings.GPUWorkMs / budget };
        }
        EditorUI::StatCards("##OverviewCards", cards);
        ImGui::Spacing();

        const std::array<EditorUI::GraphSeries, 3> series = { {
            { "GPU", history.GPUWorkMs.data(), GPU_COLOR, 1.5f, true },
            { "CPU", history.CPUWorkMs.data(), ToU32(WithAlpha(Colors::Tone80, 0.78f)), 1.0f, false },
            { "Frame", history.FrameMs.data(), ToU32(WithAlpha(Colors::Tone80, 0.31f)), 1.0f, false },
        } };
        const std::span<const EditorUI::GraphSeries> allSeries = series;
        EditorUI::HistoryGraph("##FrameHistory", gpu ? allSeries : allSeries.subspan(1), Ring(history), budget, GRAPH_HEIGHT, "ms");

        // CPU work by system: whatever no system measures (scene update, UI, the Editor's panels) is Other
        EditorUI::SeparatorTitle("CPU BY SYSTEM", 4.0f);
        const float measured = timings.RenderMs + timings.ScriptMs + timings.PhysicsMs + timings.NetworkMs;
        const float other = std::max(timings.CPUWorkMs - measured, 0.0f);
        const std::array<String, 5> labels = { std::format("Render {:.1f}", timings.RenderMs), std::format("Scripts {:.1f}", timings.ScriptMs),
                                               std::format("Physics {:.1f}", timings.PhysicsMs), std::format("Net {:.1f}", timings.NetworkMs),
                                               std::format("Other {:.1f}", other) };
        const std::array<EditorUI::BarSegment, 5> segments = { {
            { labels[0].c_str(), timings.RenderMs, RENDER_COLOR },
            { labels[1].c_str(), timings.ScriptMs, SCRIPT_COLOR },
            { labels[2].c_str(), timings.PhysicsMs, PHYSICS_COLOR },
            { labels[3].c_str(), timings.NetworkMs, NETWORK_COLOR },
            { labels[4].c_str(), other, ToU32(Colors::Tone50) },
        } };
        EditorUI::StackedBar("##CPUBreakdown", segments, std::max(timings.CPUWorkMs, measured), "ms", "CPU work");

        const std::array<EditorUI::StatRow, 6> systemRows = { {
            { "Render", std::format("{:.2f} ms  peak {:.2f}", timings.RenderMs, timings.RenderMaxMs) },
            { "Scripts", std::format("{:.2f} ms  peak {:.2f}", timings.ScriptMs, timings.ScriptMaxMs) },
            { "Physics", std::format("{:.2f} ms  peak {:.2f}", timings.PhysicsMs, timings.PhysicsMaxMs) },
            { "Network", std::format("{:.2f} ms", timings.NetworkMs) },
            { "Other", std::format("{:.2f} ms", other) },
            { "Process CPU", timings.CPUUsage >= 0.0f ? std::format("{:.0f}% of {} threads", timings.CPUUsage, counters.CPUThreads) : String("-") },
        } };
        EditorUI::StatGrid("##Systems", systemRows);

        EditorUI::SeparatorTitle("GPU BY GROUP", 4.0f);
        if(gpu && !timings.Groups.empty())
        {
            Vector<EditorUI::BarSegment> groups;
            groups.reserve(timings.Groups.size());
            for(const DiagnosticsGroup& group : timings.Groups)
                groups.emplace_back(group.Name.c_str(), group.AverageMs, GroupColor(group.Name));
            EditorUI::StackedBar("##GPUBreakdown", groups, timings.GPUWorkMs, "ms", "GPU work");
            Note("Groups summed over every graph (Scene views, then the main graph). The Rendering tab has every scope.");
        }
        else
            Note(gpu ? "Waiting for the first results..." : "GPU Timing is off: no queries are written or read back.");

        EditorUI::SeparatorTitle("DEVICE", 4.0f);
        const float frameCap = Core::GetFrameCap();
        const char* thermal = Diagnostics::ThermalStatusToString(timings.ThermalStatus);
        const std::array<EditorUI::StatRow, 8> deviceRows = { {
            { "GPU", counters.GPUName },
            { "CPU", counters.CPUName.empty() ? std::format("{} threads", counters.CPUThreads) : std::format("{}  {} threads", counters.CPUName, counters.CPUThreads) },
            { "Thermal", thermal[0] != '\0' ? String(thermal) : String("Unknown") },
            { "Screen", std::format("{}x{}", counters.ScreenWidth, counters.ScreenHeight) },
            { "Scene", std::format("{}x{}  {:.0f}%", counters.RenderWidth, counters.RenderHeight, counters.RenderScale * 100.0f) },
            { "Entities", std::format("{}", counters.Entities) },
            { "Frame cap", frameCap > 0.0f ? std::format("{:.0f} Hz", frameCap) : String("Off") },
            { "Frame pacing", Core::IsFramePacingEnabled() ? String("On") : String("Off (profiling)") },
        } };
        EditorUI::StatGrid("##Device", deviceRows);
    }

    void DiagnosticsPanel::DrawScripting()
    {
        const FrameTimings& timings = Timings();
        const FrameCounters& counters = Counters();
        const FrameHistory& history = History();
        const float budget = GetBudget();

        const std::array<EditorUI::StatCard, 4> cards = { {
            { "Scripts", std::format("{:.2f} ms", timings.ScriptMs), std::format("peak {:.2f}  {:.0f}% of budget", timings.ScriptMaxMs, timings.ScriptMs / budget * 100.0f),
              String("Lua callbacks per frame (OnUpdate, OnFixedUpdate & co, outermost calls), with the GC steps their allocations trigger"), SCRIPT_COLOR, timings.ScriptMs / budget },
            { "Lua heap", std::format("{:.1f} MB", counters.LuaMemoryMB), String("live data + garbage"), String("Lua heap in use: live data plus garbage not collected yet"), SCRIPT_COLOR, -1.0f },
            { "Allocated", std::format("{:.1f} KB", timings.LuaAllocKBPerFrame), std::format("{:.0f} allocations / frame", timings.LuaAllocsPerFrame),
              String("What Lua allocated per frame: the garbage the GC has to find again. Its work grows with this, not with the heap"), SCRIPT_COLOR, -1.0f },
            { "Instances", std::format("{}", counters.ScriptInstances), std::format("{} modules loaded", counters.ScriptModules),
              String("Running entity scripts in the scene and require() modules of this session, counted once a second"), SCRIPT_COLOR, -1.0f },
        } };
        EditorUI::StatCards("##ScriptCards", cards);
        ImGui::Spacing();

        const std::array<EditorUI::GraphSeries, 1> timeSeries = { { { "Scripts", history.ScriptMs.data(), SCRIPT_COLOR, 1.5f, true } } };
        EditorUI::HistoryGraph("##ScriptHistory", timeSeries, Ring(history), 0.0f, SMALL_GRAPH_HEIGHT, "ms", 0.5f);
        ImGui::Spacing();
        const std::array<EditorUI::GraphSeries, 1> allocSeries = { { { "Allocated", history.LuaAllocKB.data(), ToU32(Colors::Tone70), 1.5f, true } } };
        EditorUI::HistoryGraph("##AllocHistory", allocSeries, Ring(history), 0.0f, SMALL_GRAPH_HEIGHT, "KB", 1.0f);

        EditorUI::SeparatorTitle("PROJECT", 4.0f);
        const ScriptChecker& checker = GetEditor()->GetScriptChecker();
        const size_t problems = checker.GetProblemCount();
        const std::array<EditorUI::StatRow, 2> rows = { {
            { "Script problems", problems > 0 ? std::format("{}  Play blocked", problems) : String("0  Play allowed"), problems > 0 ? Colors::Error : ImVec4() },
            { "Checker", checker.IsBusy() ? String("Checking...") : String("Up to date") },
        } };
        EditorUI::StatGrid("##ScriptProject", rows);
        Note("On phones (A53/A73 cores) watch the allocations per frame: the GC's work follows them, and a hitch usually means a burst of garbage.");
    }

    void DiagnosticsPanel::DrawPhysics()
    {
        const FrameTimings& timings = Timings();
        const FrameCounters& counters = Counters();
        const FrameHistory& history = History();
        const float budget = GetBudget();
        Physics* physics = Core::GetPhysics();
        const PhysicsSettings& settings = physics->GetSettings();
        const bool playing = GetEditor()->IsPlaying();

        const Uint sleeping = counters.PhysicsBodies - std::min(counters.PhysicsActiveBodies, counters.PhysicsBodies);
        const std::array<EditorUI::StatCard, 4> cards = { {
            { "Step", std::format("{:.2f} ms", timings.PhysicsMs), std::format("peak {:.2f}  {:.0f}% of budget", timings.PhysicsMaxMs, timings.PhysicsMs / budget * 100.0f),
              String("Physics steps per frame (body snapshots + Jolt), without the scripts' OnFixedUpdate (in Scripting)"), PHYSICS_COLOR, timings.PhysicsMs / budget },
            { "Steps / frame", std::format("{:.2f}", timings.PhysicsStepsPerFrame), std::format("{} Hz  {} substeps", settings.FixedRate, settings.CollisionSubsteps),
              String("Fixed steps simulated per rendered frame: under 1 when the game renders faster than the fixed rate"), PHYSICS_COLOR, -1.0f },
            { "Bodies", std::format("{} / {}", counters.PhysicsBodies, counters.PhysicsMaxBodies), std::format("{} active  {} sleeping", counters.PhysicsActiveBodies, sleeping),
              String("Sleeping bodies cost nothing until something wakes them. The second number is Max Bodies (Project Settings)"), PHYSICS_COLOR,
              counters.PhysicsMaxBodies > 0 ? static_cast<float>(counters.PhysicsBodies) / static_cast<float>(counters.PhysicsMaxBodies) : -1.0f },
            { "State", String(!playing ? "Edit mode" : (physics->IsPaused() ? "Paused" : "Running")), std::format("interpolation {:.2f}", physics->GetInterpolationAlpha()),
              String("Rendering blends between the last two fixed steps by the interpolation factor"), PHYSICS_COLOR, -1.0f },
        } };
        EditorUI::StatCards("##PhysicsCards", cards);
        ImGui::Spacing();

        const std::array<EditorUI::GraphSeries, 1> series = { { { "Step", history.PhysicsMs.data(), PHYSICS_COLOR, 1.5f, true } } };
        EditorUI::HistoryGraph("##PhysicsHistory", series, Ring(history), 0.0f, SMALL_GRAPH_HEIGHT, "ms", 0.5f);
        if(!playing)
            Note("Bodies exist only in Play mode.");

        // Settings are edited in Project Settings, shown here to read the numbers against
        int layers = 0;
        int pairs = 0;
        int colliding = 0;
        for(int a = 0; a < PhysicsSettings::MAX_LAYERS; a++)
        {
            if(settings.LayerNames[a].empty())
                continue;
            layers++;
            for(int b = a; b < PhysicsSettings::MAX_LAYERS; b++)
            {
                if(settings.LayerNames[b].empty())
                    continue;
                pairs++;
                colliding += settings.ShouldCollide(a, b) ? 1 : 0;
            }
        }

        EditorUI::SeparatorTitle("WORLD", 4.0f);
        const std::array<EditorUI::StatRow, 5> worldRows = { {
            { "Characters", std::format("{}", counters.PhysicsCharacters) },
            { "Joints", std::format("{}", counters.PhysicsJoints) },
            { "Cloth", std::format("{}  ({} active, {} off-screen)", counters.PhysicsCloths, counters.PhysicsClothsActive, counters.PhysicsClothsFrozen) },
            { "Cloth vertices", std::format("{} / {}", counters.PhysicsClothVertices, settings.GetMaxClothVertices()) },
            { "Queries / frame", std::format("{:.1f}", timings.PhysicsQueriesPerFrame) },
        } };
        EditorUI::StatGrid("##PhysicsWorld", worldRows);

        EditorUI::SeparatorTitle("CONFIGURATION", 4.0f);
        const std::array<EditorUI::StatRow, 6> rows = { {
            { "Gravity", std::format("{:.2f}, {:.2f}, {:.2f}", settings.Gravity.x, settings.Gravity.y, settings.Gravity.z) },
            { "Fixed rate", std::format("{} Hz  {:.2f} ms", settings.FixedRate, settings.GetFixedTimestep() * 1000.0f) },
            { "Substeps", std::format("{}", settings.CollisionSubsteps) },
            { "Layers", std::format("{} of {}", layers, PhysicsSettings::MAX_LAYERS) },
            { "Colliding pairs", std::format("{} / {}", colliding, pairs) },
            { "Shared mesh shapes", std::format("{}", counters.PhysicsShapeCache) },
        } };
        EditorUI::StatGrid("##PhysicsConfig", rows);
        if(EditorUI::Button("EDIT IN PROJECT SETTINGS"))
            GetEditor()->GetPanelManager().GetPanel<ProjectSettingsPanel>()->Open(ProjectSettingsPanel::Page::PHYSICS);
    }

    void DiagnosticsPanel::DrawAudio()
    {
        const FrameCounters& counters = Counters();
        const float voiceFill = counters.AudioMaxVoices > 0 ? static_cast<float>(counters.AudioVoices) / static_cast<float>(counters.AudioMaxVoices) : 0.0f;
        const std::array<EditorUI::StatCard, 4> cards = { {
            { "Voices", std::format("{} / {}", counters.AudioVoices, counters.AudioMaxVoices),
              std::format("{} virtual  {} one-shots", counters.AudioVirtualVoices, counters.AudioOneShots),
              String("Sounds mixing now, of the project's limit for this platform (Project Settings > Audio). Virtual sounds lost their voice and keep "
                     "their time until one frees. Music and Editor previews take no voice"), AUDIO_COLOR, voiceFill },
            { "Live sounds", std::format("{}", counters.AudioSounds),
              std::format("{} streaming  {} cached", counters.AudioStreamingSounds, counters.AudioCachedOneShots),
              String("Initialized sounds: sources, one-shots, music, and finished one-shot sounds kept for their clip's next shot (no allocation then)"), AUDIO_COLOR, -1.0f },
            { "Decoded clips", std::format("{}", counters.AudioDecodedClips), std::format("{:.1f} MB s16 PCM", counters.AudioDecodedMB),
              String("Clips decoded once and shared by their non-streaming sounds. Long tracks (music, ambience) should stream instead"), AUDIO_COLOR, -1.0f },
            { "Stolen / dropped", std::format("{} / {}", counters.AudioStolenPerSecond, counters.AudioDroppedPerSecond), String("per second"),
              String("Stolen: voices taken by more important sounds. Dropped: one-shots refused (no voice for their priority, repeat guard). "
                     "Steady numbers here mean the voice limit is too low or a script spams sounds"),
              counters.AudioStolenPerSecond + counters.AudioDroppedPerSecond > 0 ? EditorUI::ToU32(Colors::Warning) : AUDIO_COLOR, -1.0f },
        } };
        EditorUI::StatCards("##AudioCards", cards);

        // Buses: read from the engine directly (a few values per bus, only while this tab is shown)
        AudioEngine* audio = Core::GetAudioEngine();
        const AudioSettings& settings = audio->GetSettings();
        EditorUI::SeparatorTitle("BUSES", 4.0f);
        if(ImGui::BeginTable("##AudioBuses", 5, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg))
        {
            ImGui::TableSetupColumn("Bus");
            ImGui::TableSetupColumn("Voices");
            ImGui::TableSetupColumn("Gain");
            ImGui::TableSetupColumn("Duck");
            ImGui::TableSetupColumn("State");
            ImGui::TableHeadersRow();
            for(size_t i = 0; i < settings.Buses.size(); i++)
            {
                const AudioBusInfo info = audio->GetBusInfo(static_cast<int>(i));
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(settings.Buses[i].Name.c_str());
                ImGui::TableNextColumn();
                ImGui::Text("%u", info.Voices);
                ImGui::TableNextColumn();
                if(info.Gain <= 0.0001f)
                    ImGui::TextDisabled("-inf dB");
                else
                    ImGui::Text("%.1f dB", 20.0f * std::log10(info.Gain));
                ImGui::TableNextColumn();
                if(info.DuckDb < -0.05f)
                    ImGui::Text("%.1f dB", info.DuckDb);
                else
                    ImGui::TextDisabled("-");
                ImGui::TableNextColumn();
                if(info.Paused)
                    ImGui::TextColored(Colors::Warning, "Paused");
                else if(audio->IsBusMuted(static_cast<int>(i)))
                    ImGui::TextColored(Colors::Warning, "Muted");
                else if(info.LowPassHz < AudioSettings::MAX_LOW_PASS_HZ - 1.0f)
                    ImGui::Text("LPF %.0f Hz", info.LowPassHz);
                else
                    ImGui::TextDisabled("-");
            }
            ImGui::EndTable();
        }

        EditorUI::SeparatorTitle("MIXER", 4.0f);
        const Audio* music = audio->GetMusicClip();
        const std::array<EditorUI::StatRow, 3> mixerRows = { {
            { "Snapshot", audio->GetSnapshot() },
            { "Game paused", audio->IsGamePaused() ? String("Yes") : String("No"), audio->IsGamePaused() ? Colors::Warning : ImVec4() },
            { "Music", music ? Core::GetAssetManager()->GetMetadata(music->GetID()).RelativePath : String("None") },
        } };
        EditorUI::StatGrid("##AudioMixer", mixerRows);
        if(EditorUI::Button("OPEN MIXER"))
            GetEditor()->GetPanelManager().GetPanel<AudioMixerPanel>()->Open();

        EditorUI::SeparatorTitle("DEVICE", 4.0f);
        const bool hasDevice = counters.AudioBackend[0] != '\0';
        const std::array<EditorUI::StatRow, 4> rows = { {
            { "Backend", hasDevice ? String(counters.AudioBackend) : String("None") },
            { "Sample rate", counters.AudioSampleRate > 0 ? std::format("{} Hz", counters.AudioSampleRate) : String("-") },
            { "Channels", counters.AudioChannels > 0 ? std::format("{}", counters.AudioChannels) : String("-") },
            { "State", !hasDevice ? String("No device") : (counters.AudioRunning ? String("Running") : String("Stopped")),
              hasDevice && counters.AudioRunning ? ImVec4() : Colors::Warning },
        } };
        EditorUI::StatGrid("##AudioDevice", rows);
        Note("Voices, sounds and clips are counted on change; the AudioEngine's per frame update costs the same whether this tab is shown or not.");
    }

    void DiagnosticsPanel::DrawNetwork()
    {
        const FrameTimings& timings = Timings();
        const FrameCounters& counters = Counters();
        Network* network = Core::GetNetwork();
        NetSession& session = network->GetSession();
        LanDiscovery& discovery = network->GetDiscovery();
        const bool hasSession = session.IsActive();

        const std::array<EditorUI::StatCard, 4> cards = { {
            { "Role", hasSession ? String(counters.NetRole) : String("None"), hasSession ? std::format("{} peers", counters.NetPeers) : String("no session"),
              String("Network session: a server sees its clients as peers, a client the server"), NETWORK_COLOR, -1.0f },
            { "Ping", hasSession ? std::format("{:.0f} ms", counters.NetPingMs) : String("-"), String("client: server, server: average"),
              String("Round trip time ENet measures"), NETWORK_COLOR, -1.0f },
            { "Traffic", std::format("{:.1f} / {:.1f}", counters.NetKBInPerSec, counters.NetKBOutPerSec), String("KB/s in / out"),
              String("ENet's wire bytes over the last second"), NETWORK_COLOR, -1.0f },
            { "CPU", std::format("{:.2f} ms", timings.NetworkMs), String("Poll + Flush"),
              String("Network::Poll and Flush per frame: ENet, discovery, finished HTTP callbacks and the Lua message handlers"), NETWORK_COLOR, -1.0f },
        } };
        EditorUI::StatCards("##NetworkCards", cards);

        EditorUI::SeparatorTitle("STATE", 4.0f);
        const char* sessionState = !hasSession ? "Off" : (network->IsConnecting() ? "Connecting" : (session.IsConnected() ? "Connected" : "Open"));
        const char* discoveryState = discovery.IsAdvertising() ? (discovery.IsDiscovering() ? "Advertising + discovering" : "Advertising")
                                                               : (discovery.IsDiscovering() ? "Discovering" : "Off");
        const std::array<EditorUI::StatRow, 6> rows = { {
            { "Session", String(sessionState) },
            { "Max peers", hasSession ? std::format("{}", session.GetMaxPeers()) : String("-") },
            { "Discovery", String(discoveryState) },
            { "Servers found", std::format("{}", discovery.GetServers().size()) },
            { "HTTP pending", std::format("{}", counters.NetHttpPending) },
            { "Ports", std::format("{} game  {} discovery", Network::DEFAULT_PORT, Network::DISCOVERY_PORT) },
        } };
        EditorUI::StatGrid("##NetworkState", rows);
        Note("Play stop resets the network: the session, discovery and pending HTTP callbacks end with Play mode.");
    }

    void DiagnosticsPanel::DrawMemory()
    {
        const FrameCounters& counters = Counters();
        const float gpuFill = counters.GPUMemoryBudgetMB > 0 ? static_cast<float>(counters.GPUMemoryMB) / static_cast<float>(counters.GPUMemoryBudgetMB) : 0.0f;
        const std::array<EditorUI::StatCard, 4> cards = { {
            { "Process", counters.ProcessMemoryMB > 0.0f ? std::format("{:.0f} MB", counters.ProcessMemoryMB) : String("-"), String("physical memory"),
              String("Memory the process holds in RAM right now (Windows working set, Android resident set), sampled once a second"), ToU32(Colors::Tone60), -1.0f },
            { "GPU", std::format("{} MB", counters.GPUMemoryMB), std::format("of {} MB budget", counters.GPUMemoryBudgetMB),
              String("Device memory the RHI allocated, of the budget the driver reports"), ToU32(Colors::Tone60), gpuFill },
            { "Lua", std::format("{:.1f} MB", counters.LuaMemoryMB), String("heap"), String("Lua heap in use (live data + garbage not collected yet)"), SCRIPT_COLOR, -1.0f },
            { "Audio", std::format("{:.1f} MB", counters.AudioDecodedMB), String("decoded clips"), String("Decoded PCM of the non-streaming clips"), AUDIO_COLOR, -1.0f },
        } };
        EditorUI::StatCards("##MemoryCards", cards);

        EditorUI::SeparatorTitle("LOADED ASSETS", 4.0f);
        Vector<EditorUI::StatRow> rows;
        rows.reserve(sAssetTypeArray.size() + 1);
        rows.emplace_back("Total", std::format("{}", counters.LoadedAssetCount));
        for(const AssetType type : sAssetTypeArray)
        {
            const size_t index = static_cast<size_t>(type);
            if(index < counters.LoadedAssets.size())
                rows.emplace_back(SurgeReflect::EnumToString(type).data(), std::format("{}", counters.LoadedAssets[index]));
        }
        EditorUI::StatGrid("##LoadedAssets", rows);
        Note("Counted once a second. The Editor keeps what its panels and previews use loaded, a game holds only its scenes' assets.");
    }

} // namespace Surge
