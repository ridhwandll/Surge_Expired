// Copyright (c) - SurgeTechnologies - All rights reserved
// DiagnosticsPanel's Rendering tab: GPU scope timings, the render graph visualizer, per pass stats and the RHI metrics
#include "Panels/DiagnosticsPanel.hpp"
#include "Surge/Core/Core.hpp"
#include "Surge/Core/Time/Clock.hpp"
#include "Surge/Graphics/RHI/RHI.hpp"
#include "Surge/Graphics/Renderer/Renderer.hpp"
#include "Utility/EditorUI.hpp"

#include <imgui.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <format>

namespace Surge
{
    namespace
    {
        namespace Colors = EditorUI::Colors;
        using EditorUI::ToU32;
        using EditorUI::WithAlpha;
        constexpr ImU32 GPU_PLOT_COLOR = ToU32(Colors::Blue);

        // Called for every scope in pre-order: groups get their color, passes inherit their group's, graphs (depth 0) have none
        ImU32 ScopeColor(const DiagnosticsScope& scope, ImU32& groupColor)
        {
            if(scope.Depth == 1)
                groupColor = DiagnosticsPanel::GroupColor(scope.Name);
            return scope.Depth == 0 ? 0 : groupColor;
        }

        String FormatCount(uint64_t value)
        {
            if(value >= 1000000)
                return std::format("{:.2f} M", static_cast<double>(value) / 1000000.0);
            if(value >= 10000)
                return std::format("{:.1f} k", static_cast<double>(value) / 1000.0);
            return std::format("{}", value);
        }
    } // namespace

    ImU32 DiagnosticsPanel::GroupColor(const String& name)
    {
        struct GroupColorEntry
        {
            const char* Name;
            ImU32 Color;
        };
        static constexpr std::array<GroupColorEntry, 8> GROUP_COLORS = { {
            { "Shadow", ToU32(Colors::PassGroup::Shadow) },
            { "MainScene", ToU32(Colors::PassGroup::MainScene) },
            { "AntiAliasing", ToU32(Colors::PassGroup::AntiAliasing) },
            { "AmbientOcclusion", ToU32(Colors::PassGroup::AmbientOcclusion) },
            { "Bloom", ToU32(Colors::PassGroup::Bloom) },
            { "PostProcess", ToU32(Colors::PassGroup::PostProcess) },
            { "UIOverlay", ToU32(Colors::PassGroup::UIOverlay) },
            { "Swapchain", ToU32(Colors::PassGroup::Swapchain) },
        } };
        for(const GroupColorEntry& entry : GROUP_COLORS)
            if(name == entry.Name)
                return entry.Color;

        // Unknown group: FNV-1a hashed hue
        uint32_t hash = 2166136261u;
        for(char c : name)
            hash = (hash ^ static_cast<uint8_t>(c)) * 16777619u;
        return ImColor::HSV(static_cast<float>(hash % 360u) / 360.0f, 0.5f, 0.9f);
    }

    void DiagnosticsPanel::DrawRendering()
    {
        if(!ImGui::BeginTabBar("##RenderingTabs"))
            return;

        if(ImGui::BeginTabItem("Performance"))
        {
            DrawRenderingPerformance();
            ImGui::EndTabItem();
        }

        if(ImGui::BeginTabItem("Graph"))
        {
            mTarget.DrawSelector(std::min(ImGui::GetContentRegionAvail().x, 240.0f)); // Before Resolve(): a new pick applies this frame
            mVisualizer.Draw(*mTarget.Resolve(), mTarget);
            ImGui::EndTabItem();
        }

        if(ImGui::BeginTabItem("Stats"))
        {
            mTarget.DrawSelector(std::min(ImGui::GetContentRegionAvail().x, 240.0f));
            DrawRenderingStats(*mTarget.Resolve());
            ImGui::EndTabItem();
        }

        if(ImGui::BeginTabItem("RHI"))
        {
            if(ImGui::BeginChild("##RHI"))
                Core::GetRenderer()->GetRHI()->ShowMetricsWindow(Core::GetClock().GetMilliseconds());
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }

    void DiagnosticsPanel::DrawRenderingStats(RenderGraph& graph)
    {
        if(mTarget.IsMainGraph() && !graph.IsSceneEnabled())
            ImGui::TextColored(Colors::Warning, "The main graph only presents ImGui in the Editor, pick a viewport.");

        if(ImGui::BeginChild("##Stats"))
        {
            // Stats of the selected graph's own frame, so read its blackboard (submission counts differ per view)
            for(const Scope<RenderPass>& pass : graph.GetPasses())
            {
                if(!pass->IsEnabled())
                    continue;
                ImGui::PushID(pass.get());
                pass->RenderStatsViaImGui(graph.GetBlackboard());
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
    }

    void DiagnosticsPanel::DrawRenderingPerformance()
    {
        const FrameTimings& timings = Timings();
        const FrameCounters& counters = Counters();

        // What the frame drew: valid with or without GPU timing
        EditorUI::SeparatorTitle("FRAME");
        const std::array<EditorUI::StatRow, 10> rows = { {
            { "Draw calls", std::format("{}", counters.DrawCalls) },
            { "Triangles", FormatCount(counters.Triangles) },
            { "Meshes", std::format("{}", counters.Meshes) },
            { "Lights", std::format("{} / {}", counters.Lights, counters.MaxLights) },
            { "Sprites", std::format("{}", counters.Sprites) },
            { "Texts", std::format("{}", counters.Texts) },
            { "UI items", std::format("{}", counters.UIItems) },
            { "Particles", std::format("{} / {}", FormatCount(counters.Particles), FormatCount(counters.MaxParticles)) },
            { "Animators", std::format("{}", counters.Animators) },
            { "Render CPU", std::format("{:.2f} ms  peak {:.2f}", timings.RenderMs, timings.RenderMaxMs) },
        } };
        EditorUI::StatGrid("##RenderCounters", rows);

        // Real-time GI (desktop, Full PBR): its GPU time is the "Global Illumination" scope below
        const Renderer* renderer = Core::GetRenderer();
        if(const GIStats& gi = renderer->GetGIStats(); gi.Active)
        {
            constexpr std::array<const char*, 5> QUALITY_NAMES = { "Off", "Low", "Medium", "High", "Ultra" };
            EditorUI::SeparatorTitle("GLOBAL ILLUMINATION", 4.0f);
            const std::array<EditorUI::StatRow, 10> giRows = { {
                { "Quality", QUALITY_NAMES[static_cast<size_t>(gi.Quality)] },
                { "Probes", std::format("{}  ({} x {} x {})", gi.ProbeCount, gi.ProbeCounts.x, gi.ProbeCounts.y, gi.ProbeCounts.z) },
                { "Spacing", std::format("{:.2f} x {:.2f} x {:.2f} m", gi.ProbeSpacing.x, gi.ProbeSpacing.y, gi.ProbeSpacing.z) },
                { "Refreshed", std::format("{} probes x {} rays", gi.ProbesUpdated, gi.RaysPerProbe) },
                { "Light", std::format("{}  hysteresis {:.2f}", gi.Changing ? "changing" : (gi.Paused ? "settled, rays paused" : "still"), gi.Hysteresis) },
                { "Traced", std::format("{} instances, {} meshes", gi.Instances, gi.Meshes) },
                { "Lamps", std::format("{} / {}", gi.Lights, GlobalIllumination::MAX_LOCAL_LIGHTS) },
                { "Glowing", std::format("{} material slots", gi.EmissiveMaterials) },
                { "Triangles", FormatCount(gi.Triangles) },
                { "GPU memory", std::format("{:.1f} MB", static_cast<double>(gi.GPUBytes) / (1024.0 * 1024.0)) },
            } };
            EditorUI::StatGrid("##GICounters", giRows);
        }

        EditorUI::SeparatorTitle("GPU", 4.0f);
        Diagnostics* diagnostics = Core::GetDiagnostics();
        if(!diagnostics->SupportsGPUTiming())
        {
            ImGui::TextDisabled(RHISettings::GPU_TIMING ? "This GPU's queue has no timestamp support." : "GPU timing is compiled out (RHISettings::GPU_TIMING).");
            return;
        }
        if(!diagnostics->IsGPUTimingEnabled() || !timings.GPUTiming)
        {
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::TextWrapped("%s", diagnostics->IsGPUTimingEnabled() ? "Waiting for the first results..." : "GPU Timing is off: no queries are written or read back.");
            ImGui::PopStyleColor();
            return;
        }

        if(!Core::GetRenderer()->GetRHI()->SupportsGPUTimingInRenderPass())
            ImGui::TextColored(Colors::Warning, "Tile based GPU: passes sharing a render pass are timed together.");
        if(timings.GPUOverflowed)
            ImGui::TextColored(Colors::Warning, "More scopes than the query pool holds, the last ones were dropped.");

        DrawTimingSummary();
        ImGui::Spacing();

        const FrameHistory& history = History();
        const std::array<EditorUI::GraphSeries, 3> series = { {
            { "GPU", history.GPUWorkMs.data(), GPU_PLOT_COLOR, 1.5f, true },
            { "CPU", history.CPUWorkMs.data(), ToU32(WithAlpha(Colors::Tone80, 0.78f)), 1.0f, false },
            { "Frame", history.FrameMs.data(), ToU32(WithAlpha(Colors::Tone80, 0.31f)), 1.0f, false },
        } };
        EditorUI::HistoryGraph("##TimingHistory", series, { FrameHistory::SIZE, history.Offset, history.Count }, GetBudget(), 96.0f, "ms");
        ImGui::Spacing();
        DrawTimingBreakdown();
        ImGui::Spacing();
        DrawTimingTable();
    }

    void DiagnosticsPanel::DrawTimingSummary()
    {
        const FrameTimings& timings = Timings();
        const float budget = GetBudget();

        // The most expensive scope without children (a pass, or a group when its passes aren't timed)
        const Vector<DiagnosticsScope>& scopes = timings.Scopes;
        const DiagnosticsScope* hottest = nullptr;
        const DiagnosticsScope* hottestGraph = nullptr;
        const DiagnosticsScope* graph = nullptr;
        ImU32 hottestColor = 0;
        ImU32 groupColor = 0;
        for(size_t i = 0; i < scopes.size(); i++)
        {
            const DiagnosticsScope& scope = scopes[i];
            const ImU32 color = ScopeColor(scope, groupColor);
            if(scope.Depth == 0)
                graph = &scope;
            const bool isLeaf = i + 1 == scopes.size() || scopes[i + 1].Depth <= scope.Depth;
            if(isLeaf && (!hottest || scope.AverageMs > hottest->AverageMs))
            {
                hottest = &scope;
                hottestGraph = graph;
                hottestColor = color;
            }
        }

        const float totalWork = std::max(timings.GPUWorkMs, 0.0001f);
        const float budgetUse = timings.GPUWorkMs / budget;
        const std::array<EditorUI::StatCard, 3> cards = { {
            { "GPU", std::format("{:.2f} ms", timings.GPUWorkMs), std::format("{:.0f}% of {:.1f} ms  peak {:.2f}", budgetUse * 100.0f, budget, timings.GPUWorkMaxMs),
              std::format("Every timed scope (views + main graph), averaged over {:.1f} s\nWaiting for the display (vsync, not work): {:.2f} ms\nWhole command buffer: {:.2f} ms", Diagnostics::WINDOW, timings.GPUDisplayWaitMs, timings.GPUCommandBufferMs),
              BudgetColor(timings.GPUWorkMs, budget), budgetUse },
            { "CPU", std::format("{:.2f} ms", timings.CPUWorkMs), std::format("frame {:.2f} ms  {:.0f} fps", timings.FrameMs, timings.FPS),
              std::format("The frame's own CPU work, without waiting on the GPU, the swapchain or the frame cap (peak {:.2f} ms)\nFrame time {:.2f} ms (peak {:.2f}) includes those waits", timings.CPUWorkMaxMs, timings.FrameMs, timings.FrameMaxMs),
              BudgetColor(timings.CPUWorkMs, budget), timings.CPUWorkMs / budget },
            { "Hottest", hottest ? hottest->Name : String("-"),
              hottest ? std::format("{:.2f} ms  {:.0f}%  {}", hottest->AverageMs, hottest->AverageMs / totalWork * 100.0f, hottestGraph ? hottestGraph->Name : String()) : String(),
              String("The most expensive scope without children, share of the GPU work"), hottestColor != 0 ? hottestColor : GPU_PLOT_COLOR, -1.0f },
        } };
        EditorUI::StatCards("##TimingCards", cards, 130.0f);
    }

    void DiagnosticsPanel::DrawTimingBreakdown()
    {
        const FrameTimings& timings = Timings();
        const ImVec2 size = ImVec2(std::max(ImGui::GetContentRegionAvail().x, 1.0f), ImGui::GetFrameHeight());
        const ImVec2 min = ImGui::GetCursorScreenPos();
        const ImVec2 max = ImVec2(min.x + size.x, min.y + size.y);
        ImGui::InvisibleButton("##TimingBreakdown", size);
        const bool hovered = ImGui::IsItemHovered();
        const float mouseX = ImGui::GetIO().MousePos.x;

        ImDrawList* drawList = ImGui::GetWindowDrawList();
        const float rounding = ImGui::GetStyle().FrameRounding;
        drawList->AddRectFilled(min, max, ImGui::GetColorU32(ImGuiCol_FrameBg), rounding);
        drawList->PushClipRect(min, max, true);

        // One segment per group of every graph in execution order (a graph without groups is one segment),
        // graphs separated by a gap. Time a graph spends outside its groups (barriers, uploads) stays background.
        const Vector<DiagnosticsScope>& scopes = timings.Scopes;
        const float total = std::max(timings.GPUWorkMs, 0.0001f);
        const ImU32 separatorColor = ImGui::GetColorU32(ImGuiCol_WindowBg);
        const ImU32 labelColor = ToU32(Colors::OnAccent);
        const DiagnosticsScope* graph = nullptr;
        const DiagnosticsScope* hoveredRow = nullptr;
        const DiagnosticsScope* hoveredGraph = nullptr;
        ImU32 groupColor = 0;
        float x = min.x;
        for(size_t i = 0; i < scopes.size(); i++)
        {
            const DiagnosticsScope& row = scopes[i];
            const ImU32 rowColor = ScopeColor(row, groupColor);
            const bool hasChildren = i + 1 < scopes.size() && scopes[i + 1].Depth > row.Depth;
            if(row.Depth == 0)
            {
                if(x > min.x)
                    drawList->AddLine(ImVec2(x, min.y), ImVec2(x, max.y), separatorColor, 2.0f);
                graph = &row;
                if(hasChildren)
                    continue;
            }
            else if(row.Depth != 1)
                continue;

            const float width = size.x * std::clamp(row.AverageMs / total, 0.0f, 1.0f);
            const bool isHovered = hovered && mouseX >= x && mouseX < x + width;
            const ImU32 color = rowColor != 0 ? rowColor : GPU_PLOT_COLOR;
            drawList->AddRectFilled(ImVec2(x, min.y), ImVec2(x + width, max.y), isHovered ? color : WithAlpha(color, 0.8f), rounding, x == min.x ? ImDrawFlags_RoundCornersLeft : ImDrawFlags_RoundCornersNone);

            const ImVec2 textSize = ImGui::CalcTextSize(row.Name.c_str());
            if(textSize.x + 8.0f <= width)
                drawList->AddText(ImVec2(x + 4.0f, min.y + (size.y - textSize.y) * 0.5f), labelColor, row.Name.c_str());
            if(isHovered)
            {
                hoveredRow = &row;
                hoveredGraph = graph;
            }
            x += width;
        }
        drawList->PopClipRect();

        if(hoveredRow)
        {
            if(hoveredGraph && hoveredGraph != hoveredRow)
                ImGui::SetTooltip("%s > %s\n%.2f ms, %.1f%% of the GPU work", hoveredGraph->Name.c_str(), hoveredRow->Name.c_str(), hoveredRow->AverageMs, hoveredRow->AverageMs / total * 100.0f);
            else
                ImGui::SetTooltip("%s\n%.2f ms, %.1f%% of the GPU work", hoveredRow->Name.c_str(), hoveredRow->AverageMs, hoveredRow->AverageMs / total * 100.0f);
        }
    }

    void DiagnosticsPanel::DrawTimingTable()
    {
        constexpr ImGuiTableFlags tableFlags = ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit;
        if(!ImGui::BeginTable("##GPUTimings", 4, tableFlags))
            return;

        const FrameTimings& timings = Timings();
        const float numberWidth = ImGui::CalcTextSize("Avg msex").x;
        const float percentWidth = ImGui::CalcTextSize("100.0%").x;
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Scope", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Avg ms", ImGuiTableColumnFlags_WidthFixed, numberWidth);
        ImGui::TableSetupColumn("Max ms", ImGuiTableColumnFlags_WidthFixed, numberWidth);
        ImGui::TableSetupColumn("Share", ImGuiTableColumnFlags_WidthFixed, percentWidth * 2.2f);
        ImGui::TableHeadersRow();

        const ImGuiStyle& style = ImGui::GetStyle();
        const Vector<DiagnosticsScope>& scopes = timings.Scopes;
        const float total = std::max(timings.GPUWorkMs, 0.0001f);
        const float indent = style.IndentSpacing * 0.75f;
        const float lineHeight = ImGui::GetTextLineHeight();
        const float swatchSize = std::floor(lineHeight * 0.6f);
        ImFont* boldFont = EditorUI::BoldFont();
        ImDrawList* drawList = ImGui::GetWindowDrawList();
        const ImU32 graphRowBackground = ImGui::GetColorU32(ImGuiCol_TableHeaderBg);
        const ImU32 barBackground = ImGui::GetColorU32(ImGuiCol_FrameBg);
        const ImU32 textColor = ImGui::GetColorU32(ImGuiCol_Text);

        // Rows are pre-order: a closed node hides the deeper rows that follow it
        Uint hiddenBelow = ~0u;
        ImU32 groupColor = 0;
        for(size_t i = 0; i < scopes.size(); i++)
        {
            const DiagnosticsScope& row = scopes[i];
            const ImU32 rowColor = ScopeColor(row, groupColor); // Before skipping: a hidden group still sets its passes' color
            if(row.Depth > hiddenBelow)
                continue;
            hiddenBelow = ~0u;

            const bool hasChildren = i + 1 < scopes.size() && scopes[i + 1].Depth > row.Depth;
            const float share = std::clamp(row.AverageMs / total, 0.0f, 1.0f);
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            if(row.Depth == 0)
                ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, graphRowBackground);

            ImGui::TableSetColumnIndex(0);
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + indent * static_cast<float>(row.Depth));
            if(rowColor != 0) // Same color as the breakdown bar, passes dimmed
            {
                const ImVec2 pos = ImGui::GetCursorScreenPos();
                const float y = pos.y + (lineHeight - swatchSize) * 0.5f;
                drawList->AddRectFilled(ImVec2(pos.x, y), ImVec2(pos.x + swatchSize, y + swatchSize), row.Depth == 1 ? rowColor : WithAlpha(rowColor, 0.45f), 2.0f);
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + swatchSize + style.ItemInnerSpacing.x);
            }
            ImGuiTreeNodeFlags nodeFlags = ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_DefaultOpen;
            if(!hasChildren)
                nodeFlags |= ImGuiTreeNodeFlags_Leaf;
            if(row.Depth == 0)
                ImGui::PushFont(boldFont, 0.0f);
            const bool open = ImGui::TreeNodeEx("##Scope", nodeFlags, "%s", row.Name.c_str());
            if(row.Depth == 0)
                ImGui::PopFont();
            if(!open && hasChildren)
                hiddenBelow = row.Depth;

            // Heat: the scopes that eat the frame stand out
            ImGui::TableSetColumnIndex(1);
            if(row.Depth > 0 && share >= 0.25f)
                ImGui::TextColored(Colors::HeatHigh, "%.2f", row.AverageMs);
            else if(row.Depth > 0 && share >= 0.1f)
                ImGui::TextColored(Colors::HeatMedium, "%.2f", row.AverageMs);
            else
                ImGui::Text("%.2f", row.AverageMs);

            ImGui::TableSetColumnIndex(2);
            if(row.MaxMs > row.AverageMs * 2.0f && row.MaxMs - row.AverageMs > 0.25f)
            {
                ImGui::TextColored(Colors::Warning, "%.2f", row.MaxMs);
                ImGui::SetItemTooltip("Spiky: the peak is over twice the average");
            }
            else
                ImGui::TextDisabled("%.2f", row.MaxMs);

            // Share of the GPU work (not the GPU frame, which includes the swapchain wait)
            ImGui::TableSetColumnIndex(3);
            char percent[16];
            std::snprintf(percent, sizeof(percent), "%.1f%%", share * 100.0f);
            const ImVec2 min = ImGui::GetCursorScreenPos();
            const ImVec2 size = ImVec2(ImGui::GetContentRegionAvail().x, lineHeight);
            const float barWidth = std::max(size.x - percentWidth - style.ItemInnerSpacing.x, 0.0f);
            const ImU32 barColor = rowColor != 0 ? rowColor : GPU_PLOT_COLOR;
            drawList->AddRectFilled(ImVec2(min.x, min.y + 3.0f), ImVec2(min.x + barWidth, min.y + size.y - 3.0f), barBackground, 2.0f);
            drawList->AddRectFilled(ImVec2(min.x, min.y + 3.0f), ImVec2(min.x + barWidth * share, min.y + size.y - 3.0f), row.Depth <= 1 ? barColor : WithAlpha(barColor, 0.6f), 2.0f);
            drawList->AddText(ImVec2(min.x + size.x - ImGui::CalcTextSize(percent).x, min.y), textColor, percent);
            ImGui::Dummy(size);

            ImGui::PopID();
        }
        ImGui::EndTable();
    }

} // namespace Surge
