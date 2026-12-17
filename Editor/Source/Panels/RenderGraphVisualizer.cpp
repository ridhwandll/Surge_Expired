// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Panels/RenderGraphVisualizer.hpp"
#include "Surge/Core/Core.hpp"
#include "Surge/Graphics/RHI/RHI.hpp"
#include "Surge/Graphics/Renderer/Renderer.hpp"
#include "Utility/EditorUI.hpp"

#include <algorithm>
#include <bit>
#include <format>

namespace Surge
{
    namespace
    {
        namespace Colors = EditorUI::Colors;
        using EditorUI::ToU32;
        using EditorUI::WithAlpha;

        constexpr float MARGIN = 12.0f;
        constexpr float GROUP_MIN_WIDTH = 210.0f;
        constexpr float GROUP_GAP = 46.0f;
        constexpr float HEADER_HEIGHT = 28.0f;
        constexpr float HEADER_FONT_SIZE = 17.0f;
        constexpr float PASS_MIN_HEIGHT = 24.0f;
        constexpr float PASS_GAP = 4.0f;
        constexpr float PAD_X = 8.0f;
        constexpr float PAD_Y = 8.0f;
        constexpr float ROUNDING = 5.0f;
        constexpr float LANE_GAP = 18.0f;
        constexpr float PORT_INSET = 10.0f;
        constexpr float PORT_GAP = 8.0f;
        constexpr float ARROW_LENGTH = 9.0f;
        constexpr float ARROW_HALF_WIDTH = 5.0f;
        constexpr float EDGE_HOVER_DISTANCE = 5.0f;
        constexpr float GRID_STEP = 24.0f;

        template<typename Fn>
        void ForEachSlot(GraphImageMask mask, Fn&& fn)
        {
            while(mask != 0)
            {
                fn(static_cast<GraphImage>(std::countr_zero(mask)));
                mask &= mask - 1;
            }
        }

        Uint SlotCount(GraphImageMask mask) { return static_cast<Uint>(std::popcount(mask)); }

        // "MainColor, MainDepth", "None" when empty
        const char* SlotsToString(GraphImageMask mask, char (&buffer)[160])
        {
            char* out = buffer;
            const char* end = buffer + sizeof(buffer) - 1;
            ForEachSlot(mask, [&](GraphImage slot)
            {
                if(out != buffer)
                    out = std::format_to_n(out, end - out, ", ").out;
                out = std::format_to_n(out, end - out, "{}", GraphImageToString(slot)).out;
            });
            *out = '\0';
            return out == buffer ? "None" : buffer;
        }

        // The slots of a mask that hold an image a pass can sample (null slots and lazily allocated targets are never transitioned)
        GraphImageMask SampleableSlots(const GraphResources& resources, GraphImageMask mask)
        {
            GraphImageMask result = 0;
            ForEachSlot(mask, [&](GraphImage slot)
            {
                if(resources.IsSampleable(slot))
                    result |= ImageBit(slot);
            });
            return result;
        }

        // The step of the last frame the pass ran in, null when it didn't run
        const GraphStep* FindStep(const FramePlan& plan, const RenderPass* pass)
        {
            for(const GraphStep& step : plan.Steps)
            {
                for(Uint i = 0; i < step.PassCount; i++)
                {
                    if(plan.Passes[step.FirstPass + i] == pass)
                        return &step;
                }
            }
            return nullptr;
        }

        bool DrawsIntoSwapchain(const RenderGraph& graph, const RenderPass& pass)
        {
            return pass.DrawsIntoSwapchain() || (graph.OutputIsSwapchain() && pass.GetAttachments() == ImageBit(GraphImage::OUTPUT));
        }

        ImU32 GroupColor(PassGroup type)
        {
            switch(type)
            {
                case PassGroup::SHADOW:            return ToU32(Colors::PassGroup::Shadow);
                case PassGroup::MAIN_SCENE:        return ToU32(Colors::PassGroup::MainScene);
                case PassGroup::ANTI_ALIASING:     return ToU32(Colors::PassGroup::AntiAliasing);
                case PassGroup::AMBIENT_OCCLUSION: return ToU32(Colors::PassGroup::AmbientOcclusion);
                case PassGroup::BLOOM:             return ToU32(Colors::PassGroup::Bloom);
                case PassGroup::POST_PROCESS:      return ToU32(Colors::PassGroup::PostProcess);
                case PassGroup::UI_OVERLAY:        return ToU32(Colors::PassGroup::UIOverlay);
                case PassGroup::SWAPCHAIN:         return ToU32(Colors::PassGroup::Swapchain);
                default:                           return ToU32(Colors::PassGroup::Unknown);
            }
        }

        ImVec2 FitImage(const ImageDesc& desc, float maxDim)
        {
            const float aspect = static_cast<float>(desc.Width) / static_cast<float>(std::max(desc.Height, 1u));
            return aspect >= 1.0f ? ImVec2(maxDim, maxDim / aspect) : ImVec2(maxDim * aspect, maxDim);
        }

        float DistToSegmentSq(const ImVec2& p, const ImVec2& a, const ImVec2& b)
        {
            const float abX = b.x - a.x, abY = b.y - a.y;
            const float apX = p.x - a.x, apY = p.y - a.y;
            const float lenSq = abX * abX + abY * abY;
            float t = lenSq > 0.0f ? (apX * abX + apY * abY) / lenSq : 0.0f;
            t = std::clamp(t, 0.0f, 1.0f);
            const float dx = apX - abX * t, dy = apY - abY * t;
            return dx * dx + dy * dy;
        }

        // "SAMPLED | COLOR_ATTACHMENT", the Vulkan helper for this isn't visible to the Editor
        const char* UsageToString(ImageUsage usage, char (&buffer)[160])
        {
            struct Flag
            {
                ImageUsage Bit;
                const char* Name;
            };
            constexpr Flag flags[] = {
                { ImageUsage::SAMPLED, "SAMPLED" },
                { ImageUsage::COLOR_ATTACHMENT, "COLOR_ATTACHMENT" },
                { ImageUsage::DEPTH_ATTACHMENT, "DEPTH_ATTACHMENT" },
                { ImageUsage::TRANSIENT_ATTACHMENT, "TRANSIENT_ATTACHMENT" },
                { ImageUsage::STORAGE, "STORAGE" },
                { ImageUsage::TRANSFER_SRC, "TRANSFER_SRC" },
                { ImageUsage::TRANSFER_DST, "TRANSFER_DST" },
            };

            char* out = buffer;
            const char* end = buffer + sizeof(buffer) - 1;
            for(const Flag& flag : flags)
            {
                if(!(usage & flag.Bit))
                    continue;

                if(out != buffer)
                    out = std::format_to_n(out, end - out, " | ").out;
                out = std::format_to_n(out, end - out, "{}", flag.Name).out;
            }
            *out = '\0';
            return out == buffer ? "NONE" : buffer;
        }
    } // namespace

    const char* RenderGraphVisualizer::ImageName(ImageHandle h) const
    {
        // A slot may hold an image a pass destroyed since, never look it up
        if(!mRHI->IsValid(h))
            return "<Destroyed Image>";
        const String& name = mRHI->GetDesc(h).DebugName;
        return name.empty() ? "<Unnamed Image>" : name.c_str();
    }

    void RenderGraphVisualizer::BuildGroups(const RenderGraph& graph)
    {
        mGroups.clear();
        const Vector<RenderPass*>& order = graph.GetExecutionOrder();
        for(Uint i = 0; i < static_cast<Uint>(order.size()); i++)
        {
            if(mGroups.empty() || mGroups.back().Group != order[i]->GetGroup())
            {
                GroupBlock& block = mGroups.emplace_back();
                block.Group = order[i]->GetGroup();
                block.FirstPass = i;
            }
            mGroups.back().PassCount++;
        }

        // Last frame's barriers: a step's batch is recorded before its first pass, so it belongs to that pass's block
        const FramePlan& plan = graph.GetFramePlan();
        const GraphResources& resources = graph.GetBlackboard().Resources;
        for(const GraphStep& step : plan.Steps)
        {
            if(step.PassCount == 0)
                continue;

            const RenderPass* first = plan.Passes[step.FirstPass];
            for(GroupBlock& block : mGroups)
            {
                const auto begin = order.begin() + block.FirstPass;
                if(std::find(begin, begin + block.PassCount, first) != begin + block.PassCount)
                {
                    block.Transitioned |= SampleableSlots(resources, step.Reads);
                    break;
                }
            }
        }
    }

    RenderPass* RenderGraphVisualizer::FindSelectedPass(RenderGraph& graph, size_t& outGroup, int& outOrder) const
    {
        if(mSelectedPass.empty())
            return nullptr;

        const Vector<RenderPass*>& order = graph.GetExecutionOrder();
        for(size_t groupIndex = 0; groupIndex < mGroups.size(); groupIndex++)
        {
            const GroupBlock& block = mGroups[groupIndex];
            for(Uint i = block.FirstPass; i < block.FirstPass + block.PassCount; i++)
            {
                if(order[i]->GetName() == mSelectedPass)
                {
                    outGroup = groupIndex;
                    outOrder = static_cast<int>(i);
                    return order[i];
                }
            }
        }
        return nullptr;
    }

    void RenderGraphVisualizer::SetPassEnabled(RenderPass* pass, bool enabled)
    {
        if(!mLinkToggles)
        {
            pass->SetEnabled(enabled);
            return;
        }

        // Every graph runs the same passes (names are unique per graph): one toggle for all viewports
        const String name = pass->GetName();
        const auto apply = [&](RenderGraph& graph) {
            for(const Scope<RenderPass>& other : graph.GetPasses())
            {
                if(other->GetName() == name)
                    other->SetEnabled(enabled);
            }
        };

        Renderer* renderer = Core::GetRenderer();
        apply(renderer->GetMainRenderGraph());
        renderer->ForEachView([&](RenderViewID id, const RenderViewDesc&) {
            if(RenderGraph* viewGraph = renderer->GetViewGraph(id))
                apply(*viewGraph);
        });
    }

    void RenderGraphVisualizer::Draw(RenderGraph& graph, const RenderGraphTarget& target)
    {
        mRHI = graph.GetRHI();
        if(!mRHI || graph.GetExecutionOrder().empty())
        {
            ImGui::TextDisabled("This RenderGraph has not been compiled yet.");
            return;
        }

        BuildGroups(graph);
        DrawToolbar(graph, target);

        // Side by side when there is room, otherwise the inspector goes under the graph (narrow docks)
        const ImVec2 available = ImGui::GetContentRegionAvail();
        if(available.x >= 640.0f)
        {
            if(ImGui::BeginTable("##RenderGraphLayout", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV, available))
            {
                ImGui::TableSetupColumn("Graph", ImGuiTableColumnFlags_WidthStretch, 0.6f);
                ImGui::TableSetupColumn("Inspector", ImGuiTableColumnFlags_WidthStretch, 0.4f);
                ImGui::TableNextRow();

                ImGui::TableSetColumnIndex(0);
                if(ImGui::BeginChild("##GraphCanvas", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar))
                    DrawGraph(graph);
                ImGui::EndChild();

                ImGui::TableSetColumnIndex(1);
                if(ImGui::BeginChild("##PassInspector", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar))
                    DrawInspector(graph);
                ImGui::EndChild();

                ImGui::EndTable();
            }
        }
        else
        {
            if(ImGui::BeginChild("##GraphCanvas", ImVec2(0.0f, std::max(available.y * 0.55f, 120.0f)), ImGuiChildFlags_ResizeY, ImGuiWindowFlags_HorizontalScrollbar))
                DrawGraph(graph);
            ImGui::EndChild();

            if(ImGui::BeginChild("##PassInspector", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar))
                DrawInspector(graph);
            ImGui::EndChild();
        }
    }

    void RenderGraphVisualizer::DrawToolbar(RenderGraph& graph, const RenderGraphTarget& target)
    {
        const ImGuiStyle& style = ImGui::GetStyle();
        const Vector<RenderPass*>& order = graph.GetExecutionOrder();
        const FramePlan& plan = graph.GetFramePlan();

        Uint enabledCount = 0;
        for(const RenderPass* pass : order)
            enabledCount += pass->IsEnabled() ? 1 : 0;

        Uint renderPassCount = 0;
        for(const GraphStep& step : plan.Steps)
            renderPassCount += step.SelfManaged ? 0 : 1;

        Uint transitioned = 0;
        for(const GroupBlock& block : mGroups)
            transitioned += SlotCount(block.Transitioned);

        // Right of the target selector when it fits, own row otherwise
        const char* enableAllLabel = "Enable All";
        const char* linkLabel = "All Viewports";
        const float buttonWidth = ImGui::CalcTextSize(enableAllLabel).x + style.FramePadding.x * 2.0f;
        const float linkWidth = ImGui::GetFrameHeight() + style.ItemInnerSpacing.x + ImGui::CalcTextSize(linkLabel).x;
        const float needed = linkWidth + style.ItemSpacing.x + buttonWidth;
        ImGui::SameLine();
        if(ImGui::GetContentRegionAvail().x < needed)
            ImGui::NewLine();
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(ImGui::GetContentRegionAvail().x - needed, 0.0f));

        ImGui::Checkbox(linkLabel, &mLinkToggles);
        ImGui::SetItemTooltip("Enabling or disabling a pass applies to every viewport's graph");
        ImGui::SameLine();

        const Uint passCount = static_cast<Uint>(order.size());
        ImGui::BeginDisabled(enabledCount == passCount);
        if(ImGui::Button(enableAllLabel))
        {
            for(RenderPass* pass : order)
                SetPassEnabled(pass, true);
        }
        ImGui::EndDisabled();

        const glm::uvec2 size = graph.GetOutputSize();
        ImGui::TextDisabled("%u x %u  |  %u/%u passes enabled, %u ran  |  %u render passes  |  %u images transitioned", size.x, size.y, enabledCount, passCount,
                            static_cast<Uint>(plan.Passes.size()), renderPassCount, transitioned);
        ImGui::SetItemTooltip("Last frame: passes without work are left out, consecutive passes drawing into the same targets share one render pass\n"
                              "and every render pass gets at most one barrier batch (the images it samples)");

        const ImVec4 warningColor(1.0f, 0.75f, 0.3f, 1.0f);
        if(target.IsMainGraph() && !graph.IsSceneEnabled())
            ImGui::TextColored(warningColor, "Scene groups skipped: in the Editor the main graph only presents ImGui.");
        else if(!target.IsMainGraph() && !Core::GetRenderer()->HasViewOutput(target.GetViewID()))
            ImGui::TextColored(warningColor, "Not drawn yet (hidden tab, no camera or just resized).");
        ImGui::Separator();
    }

    void RenderGraphVisualizer::DrawGraph(RenderGraph& graph)
    {
        const ImGuiIO& io = ImGui::GetIO();
        ImFont* boldFont = EditorUI::BoldFont();
        const Vector<RenderPass*>& order = graph.GetExecutionOrder();
        const FramePlan& plan = graph.GetFramePlan();
        const size_t groupCount = mGroups.size();
        const bool sceneSkipped = !graph.IsSceneEnabled();

        ImDrawList* drawList = ImGui::GetWindowDrawList();
        const ImVec2 canvasPos = ImGui::GetCursorScreenPos(); // Already accounts for scrolling
        const float lineHeight = ImGui::GetTextLineHeight();
        const float checkSize = ImGui::GetFrameHeight();
        const float passHeight = std::max(PASS_MIN_HEIGHT, checkSize + 4.0f);
        const float orderColumnWidth = ImGui::CalcTextSize("00").x + 6.0f;

        // Uniform group width that fits the longest label
        float groupWidth = GROUP_MIN_WIDTH;
        ImGui::PushFont(boldFont, HEADER_FONT_SIZE);
        for(const GroupBlock& block : mGroups)
            groupWidth = std::max(groupWidth, ImGui::CalcTextSize(PassGroupToString(block.Group)).x + PAD_X * 4.0f);
        ImGui::PopFont();

        for(const GroupBlock& block : mGroups)
        {
            for(Uint i = block.FirstPass; i < block.FirstPass + block.PassCount; i++)
                groupWidth = std::max(groupWidth, PAD_X * 2.0f + 6.0f + orderColumnWidth + ImGui::CalcTextSize(order[i]->GetName().c_str()).x + 8.0f + checkSize + 6.0f);

            ForEachSlot(block.Transitioned, [&](GraphImage slot) { groupWidth = std::max(groupWidth, PAD_X * 2.0f + 14.0f + ImGui::CalcTextSize(GraphImageToString(slot)).x); });
        }

        // Vertical layout in execution order
        mLayouts.resize(groupCount);
        {
            const float x = canvasPos.x + MARGIN;
            float y = canvasPos.y + MARGIN;
            for(size_t groupIndex = 0; groupIndex < groupCount; ++groupIndex)
            {
                const GroupBlock& block = mGroups[groupIndex];
                float height = HEADER_HEIGHT + PAD_Y;
                if(block.Transitioned != 0)
                    height += lineHeight + 2.0f + static_cast<float>(SlotCount(block.Transitioned)) * lineHeight + PAD_Y;

                const size_t rows = std::max<size_t>(block.PassCount, 1);
                height += static_cast<float>(rows) * passHeight + static_cast<float>(rows - 1) * PASS_GAP + PAD_Y;

                mLayouts[groupIndex] = { ImVec2(x, y), ImVec2(x + groupWidth, y + height) };
                y += height + GROUP_GAP;
            }
        }

        // Dependency edges: every slot a group samples comes from the most recent group before it that writes the slot
        const auto groupWrites = [&](size_t groupIndex) {
            GraphImageMask writes = 0;
            const GroupBlock& block = mGroups[groupIndex];
            for(Uint i = block.FirstPass; i < block.FirstPass + block.PassCount; i++)
                writes |= order[i]->GetWrites();
            return writes;
        };
        const auto groupReads = [&](size_t groupIndex) {
            GraphImageMask reads = 0;
            const GroupBlock& block = mGroups[groupIndex];
            for(Uint i = block.FirstPass; i < block.FirstPass + block.PassCount; i++)
                reads |= order[i]->GetDeclaredReads();
            return reads;
        };

        mEdges.clear();
        mEdgeImages.clear();
        for(size_t dst = 0; dst < groupCount; ++dst)
        {
            GraphImageMask unresolved = groupReads(dst);
            for(size_t src = dst; src-- > 0 && unresolved != 0;)
            {
                const GraphImageMask produced = unresolved & groupWrites(src);
                if(produced == 0)
                    continue;

                unresolved &= ~produced;
                const size_t first = mEdgeImages.size();
                ForEachSlot(produced, [&](GraphImage slot) { mEdgeImages.push_back(slot); });
                mEdges.push_back({ src, dst, first, mEdgeImages.size() - first, -1, 0.0f, 0.0f });
            }
        }

        // Edges that skip groups are routed through lanes on the right, shortest spans get the innermost lanes
        int laneCount = 0;
        for(size_t span = 2; span < groupCount; ++span)
        {
            for(GraphEdge& edge : mEdges)
            {
                if(edge.Dst - edge.Src != span)
                    continue;

                int lane = 0;
                for(bool taken = true; taken;)
                {
                    taken = false;
                    for(const GraphEdge& other : mEdges)
                    {
                        if(&other != &edge && other.Lane == lane && other.Src < edge.Dst && edge.Src < other.Dst)
                        {
                            taken = true;
                            lane++;
                            break;
                        }
                    }
                }
                edge.Lane = lane;
                laneCount = std::max(laneCount, lane + 1);
            }
        }

        // Ports on the group's right side. Inner lanes leave lowest and enter highest, so lane segments never cross each other
        for(GraphEdge& edge : mEdges)
        {
            if(edge.Lane < 0)
                continue;

            int outSlot = 0, inSlot = 0;
            for(const GraphEdge& other : mEdges)
            {
                if(&other == &edge || other.Lane < 0 || other.Lane >= edge.Lane)
                    continue;
                outSlot += (other.Src == edge.Src) ? 1 : 0;
                inSlot += (other.Dst == edge.Dst) ? 1 : 0;
            }

            const GroupLayout& src = mLayouts[edge.Src];
            const GroupLayout& dst = mLayouts[edge.Dst];
            edge.ExitY = std::max(src.Max.y - PORT_INSET - static_cast<float>(outSlot) * PORT_GAP, src.Min.y + HEADER_HEIGHT);
            edge.EntryY = std::min(dst.Min.y + HEADER_HEIGHT * 0.5f + static_cast<float>(inSlot) * PORT_GAP, dst.Max.y - PORT_INSET);
        }

        const auto edgePoints = [&](const GraphEdge& edge, ImVec2* points) -> int {
            const GroupLayout& src = mLayouts[edge.Src];
            const GroupLayout& dst = mLayouts[edge.Dst];
            if(edge.Lane < 0)
            {
                const float centerX = (src.Min.x + src.Max.x) * 0.5f;
                points[0] = ImVec2(centerX, src.Max.y);
                points[1] = ImVec2(centerX, dst.Min.y);
                return 2;
            }

            const float laneX = src.Max.x + LANE_GAP * static_cast<float>(edge.Lane + 1);
            points[0] = ImVec2(src.Max.x, edge.ExitY);
            points[1] = ImVec2(laneX, edge.ExitY);
            points[2] = ImVec2(laneX, edge.EntryY);
            points[3] = ImVec2(dst.Max.x, edge.EntryY);
            return 4;
        };

        const bool canvasHovered = ImGui::IsWindowHovered();

        // Background grid (visible region only)
        {
            const ImVec2 windowMin = ImGui::GetWindowPos();
            const ImVec2 windowMax(windowMin.x + ImGui::GetWindowSize().x, windowMin.y + ImGui::GetWindowSize().y);
            const ImU32 gridColor = ToU32(WithAlpha(Colors::Ink, 0.04f));
            const float startX = canvasPos.x + static_cast<float>(static_cast<int>((windowMin.x - canvasPos.x) / GRID_STEP) - 1) * GRID_STEP;
            const float startY = canvasPos.y + static_cast<float>(static_cast<int>((windowMin.y - canvasPos.y) / GRID_STEP) - 1) * GRID_STEP;
            for(float gridX = startX; gridX < windowMax.x; gridX += GRID_STEP)
                drawList->AddLine(ImVec2(gridX, windowMin.y), ImVec2(gridX, windowMax.y), gridColor);
            for(float gridY = startY; gridY < windowMax.y; gridY += GRID_STEP)
                drawList->AddLine(ImVec2(windowMin.x, gridY), ImVec2(windowMax.x, gridY), gridColor);
        }

        // Groups
        size_t selectedGroup = SIZE_MAX;
        int unusedOrder = 0;
        RenderPass* selectedPass = FindSelectedPass(graph, selectedGroup, unusedOrder);

        for(size_t groupIndex = 0; groupIndex < groupCount; ++groupIndex)
        {
            const GroupBlock& block = mGroups[groupIndex];
            const GroupLayout& layout = mLayouts[groupIndex];
            const char* groupName = PassGroupToString(block.Group);
            const bool skipped = sceneSkipped && block.Group != PassGroup::SWAPCHAIN; // RenderGraph::SetSceneEnabled(false)
            const ImU32 color = skipped ? ToU32(Colors::Tone34) : GroupColor(block.Group);
            const ImVec2 headerMax(layout.Max.x, layout.Min.y + HEADER_HEIGHT);

            drawList->AddRectFilled(layout.Min, layout.Max, ToU32(WithAlpha(Colors::Tone07, 0.92f)), ROUNDING);
            drawList->AddRectFilled(layout.Min, headerMax, color, ROUNDING, ImDrawFlags_RoundCornersTop);
            drawList->AddRect(layout.Min, layout.Max, color, ROUNDING, 0, groupIndex == selectedGroup ? 2.5f : 1.5f);

            ImGui::PushFont(boldFont, HEADER_FONT_SIZE);
            char header[96];
            *std::format_to_n(header, sizeof(header) - 1, "{}{}", groupName, skipped ? " (Skipped)" : "").out = '\0';
            const ImVec2 nameSize = ImGui::CalcTextSize(header);
            drawList->AddText(ImVec2(std::floor(layout.Min.x + (groupWidth - nameSize.x) * 0.5f), std::floor(layout.Min.y + (HEADER_HEIGHT - nameSize.y) * 0.5f)), ToU32(Colors::OnAccent), header);
            ImGui::PopFont();

            if(canvasHovered && ImGui::IsMouseHoveringRect(layout.Min, headerMax) && ImGui::BeginTooltip())
            {
                bool selfManaged = true, swapchain = false;
                for(Uint i = block.FirstPass; i < block.FirstPass + block.PassCount; i++)
                {
                    selfManaged = selfManaged && order[i]->ManagesOwnExecution();
                    swapchain = swapchain || DrawsIntoSwapchain(graph, *order[i]);
                }

                char slots[160];
                ImGui::TextUnformatted(groupName);
                ImGui::Separator();
                ImGui::Text("Passes: %u", block.PassCount);
                ImGui::Text("Render pass: %s", selfManaged ? "Begun by its passes" : (swapchain ? "Swapchain" : "Begun by RenderGraph"));
                ImGui::Text("Barrier last frame: %s", SlotsToString(block.Transitioned, slots));
                if(skipped)
                    ImGui::TextDisabled("Skipped: the scene is disabled on this graph");
                ImGui::EndTooltip();
            }

            float y = layout.Min.y + HEADER_HEIGHT + PAD_Y;

            // One barrier batch per render pass: the images the group's render passes sampled last frame
            if(block.Transitioned != 0)
            {
                drawList->AddText(ImVec2(layout.Min.x + PAD_X, y), ToU32(Colors::Warning), "BARRIER");
                y += lineHeight + 2.0f;
                ForEachSlot(block.Transitioned, [&](GraphImage slot)
                {
                    drawList->AddCircleFilled(ImVec2(layout.Min.x + PAD_X + 4.0f, y + lineHeight * 0.5f), 2.5f, ToU32(Colors::Warning));
                    drawList->AddText(ImVec2(layout.Min.x + PAD_X + 14.0f, y), ToU32(Colors::Tone86), GraphImageToString(slot));
                    y += lineHeight;
                });
                drawList->AddLine(ImVec2(layout.Min.x + PAD_X, y + PAD_Y * 0.5f), ImVec2(layout.Max.x - PAD_X, y + PAD_Y * 0.5f), ToU32(WithAlpha(Colors::Tone30, 0.78f)));
                y += PAD_Y;
            }

            for(Uint passIndex = block.FirstPass; passIndex < block.FirstPass + block.PassCount; passIndex++)
            {
                RenderPass* pass = order[passIndex];
                bool enabled = pass->IsEnabled();
                const bool ran = FindStep(plan, pass) != nullptr;
                const bool presents = pass->DrawsIntoSwapchain();
                const ImVec2 passMin(layout.Min.x + PAD_X, y);
                const ImVec2 passMax(layout.Max.x - PAD_X, y + passHeight);
                const ImVec2 checkPos(passMax.x - checkSize - 3.0f, passMin.y + (passHeight - checkSize) * 0.5f);

                ImGui::PushID(pass);

                // Whole row (minus the checkbox) selects the pass
                ImGui::SetCursorScreenPos(passMin);
                if(ImGui::InvisibleButton("##Pass", ImVec2(std::max(checkPos.x - passMin.x - 2.0f, 1.0f), passHeight)))
                {
                    mSelectedPass = pass->GetName();
                    selectedPass = pass;
                    selectedGroup = groupIndex;
                }
                const bool hovered = ImGui::IsItemHovered();
                if(ImGui::BeginItemTooltip())
                {
                    ImGui::TextUnformatted(pass->GetName().c_str());
                    ImGui::TextDisabled("Reads: %u  |  Writes: %u", SlotCount(pass->GetDeclaredReads()), SlotCount(pass->GetWrites()));
                    ImGui::TextDisabled("%s", ran ? "Ran last frame" : (enabled ? "Didn't run last frame (no work)" : "Disabled"));
                    ImGui::TextDisabled("Click to inspect");
                    ImGui::EndTooltip();
                }

                const bool selected = pass == selectedPass;
                const ImU32 fillColor = selected ? ToU32(Colors::AccentDeep) : hovered ? ToU32(Colors::Tone25) : enabled ? ToU32(Colors::Tone19) : ToU32(Colors::ErrorDeep);
                const ImU32 borderColor = selected ? ToU32(Colors::Accent) : hovered ? color : enabled ? ToU32(Colors::Tone30) : ToU32(Colors::ErrorMuted);
                drawList->AddRectFilled(passMin, passMax, fillColor, 4.0f);
                drawList->AddRect(passMin, passMax, borderColor, 4.0f, 0, (selected || hovered) ? 1.5f : 1.0f);

                char orderText[16];
                *std::format_to_n(orderText, sizeof(orderText) - 1, "{}", passIndex + 1).out = '\0';
                const float textY = std::floor(passMin.y + (passHeight - lineHeight) * 0.5f);
                drawList->AddText(ImVec2(passMin.x + 6.0f, textY), ToU32(Colors::TextMuted), orderText);

                const char* passName = pass->GetName().c_str();
                const ImVec2 nameMin(passMin.x + 6.0f + orderColumnWidth, textY);
                drawList->AddText(nameMin, enabled && ran ? ToU32(Colors::Tone88) : ToU32(Colors::Tone60), passName);
                if(!enabled)
                {
                    const float strikeY = textY + lineHeight * 0.55f;
                    drawList->AddLine(ImVec2(nameMin.x, strikeY), ImVec2(nameMin.x + ImGui::CalcTextSize(passName).x, strikeY), ToU32(Colors::Danger), 1.0f);
                }

                // The swapchain pass presents the frame (and ImGui): disabling it would leave no way to turn it back on
                ImGui::SetCursorScreenPos(checkPos);
                ImGui::BeginDisabled(presents);
                if(ImGui::Checkbox("##Enabled", &enabled))
                    SetPassEnabled(pass, enabled);
                ImGui::EndDisabled();
                ImGui::SetItemTooltip("%s", presents ? "Presents the frame, can't be disabled" : (enabled ? "Disable pass" : "Enable pass"));

                ImGui::PopID();
                y += passHeight + PASS_GAP;
            }
        }

        // Edges
        int hoveredEdge = -1;
        ImVec2 points[4];
        if(canvasHovered && !ImGui::IsAnyItemHovered())
        {
            float bestDistSq = EDGE_HOVER_DISTANCE * EDGE_HOVER_DISTANCE;
            for(size_t i = 0; i < mEdges.size(); ++i)
            {
                const int count = edgePoints(mEdges[i], points);
                for(int s = 0; s + 1 < count; ++s)
                {
                    const float distSq = DistToSegmentSq(io.MousePos, points[s], points[s + 1]);
                    if(distSq < bestDistSq)
                    {
                        bestDistSq = distSq;
                        hoveredEdge = static_cast<int>(i);
                    }
                }
            }
        }

        for(size_t i = 0; i < mEdges.size(); ++i)
        {
            const GraphEdge& edge = mEdges[i];

            // Highlight the edges the selected pass produces or consumes
            bool related = false;
            if(selectedPass)
            {
                for(size_t k = edge.FirstImage; k < edge.FirstImage + edge.ImageCount && !related; ++k)
                {
                    const GraphImageMask bit = ImageBit(mEdgeImages[k]);
                    related = (selectedGroup == edge.Src && (selectedPass->GetWrites() & bit)) || (selectedGroup == edge.Dst && (selectedPass->GetDeclaredReads() & bit));
                }
            }

            const bool hovered = static_cast<int>(i) == hoveredEdge;
            const ImU32 edgeColor = hovered ? ToU32(Colors::Ink) : related ? ToU32(Colors::AccentLight) : ToU32(WithAlpha(Colors::Accent, 0.55f));
            const float thickness = (hovered || related) ? 2.5f : 1.5f;

            const int count = edgePoints(edge, points);
            const ImVec2 tip = points[count - 1];
            const ImVec2 previous = points[count - 2];
            const float dirX = tip.x > previous.x ? 1.0f : (tip.x < previous.x ? -1.0f : 0.0f);
            const float dirY = tip.y > previous.y ? 1.0f : (tip.y < previous.y ? -1.0f : 0.0f);
            const ImVec2 base(tip.x - dirX * ARROW_LENGTH, tip.y - dirY * ARROW_LENGTH);

            for(int s = 0; s + 1 < count; ++s)
                drawList->AddLine(points[s], (s + 2 == count) ? base : points[s + 1], edgeColor, thickness);
            drawList->AddTriangleFilled(tip, ImVec2(base.x - dirY * ARROW_HALF_WIDTH, base.y + dirX * ARROW_HALF_WIDTH), ImVec2(base.x + dirY * ARROW_HALF_WIDTH, base.y - dirX * ARROW_HALF_WIDTH), edgeColor);

            // Straight edges have room for a label in the gap between groups
            if(edge.Lane < 0)
            {
                char label[128];
                const char* firstName = GraphImageToString(mEdgeImages[edge.FirstImage]);
                const float labelX = points[0].x + 8.0f;
                const float maxLabelWidth = mLayouts[edge.Src].Max.x - labelX;

                if(edge.ImageCount == 1)
                    *std::format_to_n(label, sizeof(label) - 1, "{}", firstName).out = '\0';
                else
                    *std::format_to_n(label, sizeof(label) - 1, "{} +{}", firstName, edge.ImageCount - 1).out = '\0';

                if(ImGui::CalcTextSize(label).x > maxLabelWidth)
                    *std::format_to_n(label, sizeof(label) - 1, "{} image(s)", edge.ImageCount).out = '\0';

                drawList->AddText(ImVec2(labelX, std::floor((points[0].y + points[1].y - lineHeight) * 0.5f)), hovered ? ToU32(Colors::Ink) : ToU32(WithAlpha(Colors::Tone78, 0.78f)), label);
            }
        }

        if(hoveredEdge >= 0 && ImGui::BeginTooltip())
        {
            const GraphEdge& edge = mEdges[static_cast<size_t>(hoveredEdge)];
            ImGui::Text("%s  ->  %s", PassGroupToString(mGroups[edge.Src].Group), PassGroupToString(mGroups[edge.Dst].Group));
            ImGui::Separator();
            for(size_t k = edge.FirstImage; k < edge.FirstImage + edge.ImageCount; ++k)
            {
                const GraphImage slot = mEdgeImages[k];
                ImGui::BulletText("%s  (%s)", GraphImageToString(slot), (mGroups[edge.Dst].Transitioned & ImageBit(slot)) ? "sampled last frame" : "not sampled last frame");
            }
            ImGui::EndTooltip();
        }

        // Declare the canvas extents so the child window scrolls correctly
        const float canvasWidth = MARGIN * 2.0f + groupWidth + LANE_GAP * static_cast<float>(laneCount + 1);
        const float canvasHeight = (groupCount > 0 ? mLayouts.back().Max.y - canvasPos.y : 0.0f) + MARGIN;
        ImGui::SetCursorScreenPos(canvasPos);
        ImGui::Dummy(ImVec2(canvasWidth, canvasHeight));
    }

    void RenderGraphVisualizer::DrawPassLinks(RenderGraph& graph, const char* label, GraphImage slot, bool producers, const RenderPass* self)
    {
        const ImGuiStyle& style = ImGui::GetStyle();
        const float maxX = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
        ImGui::TextDisabled("%s", label);

        bool any = false;
        for(RenderPass* pass : graph.GetExecutionOrder())
        {
            const GraphImageMask slots = producers ? pass->GetWrites() : pass->GetDeclaredReads();
            if(pass == self || (slots & ImageBit(slot)) == 0)
                continue;

            const char* name = pass->GetName().c_str();
            const float buttonWidth = ImGui::CalcTextSize(name).x + style.FramePadding.x * 2.0f;
            if(ImGui::GetItemRectMax().x + style.ItemSpacing.x + buttonWidth <= maxX)
                ImGui::SameLine();

            ImGui::PushID(pass);
            if(ImGui::SmallButton(name))
                mSelectedPass = pass->GetName();
            ImGui::SetItemTooltip("Inspect %s", name);
            ImGui::PopID();
            any = true;
        }

        if(!any)
        {
            ImGui::SameLine();
            ImGui::TextDisabled("-");
        }
    }

    void RenderGraphVisualizer::DrawFrameStep(RenderGraph& graph, const RenderPass* pass)
    {
        if(!ImGui::CollapsingHeader("Last Frame", ImGuiTreeNodeFlags_DefaultOpen))
            return;

        const FramePlan& plan = graph.GetFramePlan();
        const GraphStep* step = FindStep(plan, pass);
        if(!step)
        {
            ImGui::TextDisabled("%s", pass->IsEnabled() ? "Didn't run (no work, or the scene is disabled on this graph)" : "Disabled");
            ImGui::Spacing();
            return;
        }

        const GraphResources& resources = graph.GetBlackboard().Resources;
        char slots[160];
        ImGui::Text("Render pass: %s", step->SelfManaged ? "its own (self managed)" : (step->Swapchain ? "the swapchain's" : "begun by RenderGraph"));
        if(step->PassCount > 1)
        {
            ImGui::TextDisabled("Shared with:");
            for(Uint i = 0; i < step->PassCount; i++)
            {
                RenderPass* other = plan.Passes[step->FirstPass + i];
                if(other == pass)
                    continue;

                ImGui::SameLine();
                ImGui::PushID(other);
                if(ImGui::SmallButton(other->GetName().c_str()))
                    mSelectedPass = other->GetName();
                ImGui::PopID();
            }
        }

        ImGui::Text("Barrier before: %s", SlotsToString(SampleableSlots(resources, step->Reads), slots));
        if(!step->SelfManaged && !step->Swapchain)
        {
            ImGui::Text("Stored: %s", SlotsToString(step->Stored, slots));
            ImGui::Text("Discarded (DONT_CARE): %s", SlotsToString(step->Attachments & ~step->Stored, slots));
            ImGui::SetItemTooltip("Nothing samples them later this frame: a tiler never writes them back to memory");
        }
        ImGui::Spacing();
    }

    void RenderGraphVisualizer::DrawSlotList(RenderGraph& graph, const char* title, GraphImageMask slots, GraphImageMask usedThisFrame, bool isReads, const RenderPass* self)
    {
        char header[64];
        *std::format_to_n(header, sizeof(header) - 1, "{} ({})###{}", title, SlotCount(slots), title).out = '\0';
        if(!ImGui::CollapsingHeader(header, ImGuiTreeNodeFlags_DefaultOpen))
            return;

        if(slots == 0)
        {
            ImGui::TextDisabled("None");
            return;
        }

        const GraphResources& resources = graph.GetBlackboard().Resources;
        ImFont* boldFont = EditorUI::BoldFont();
        ImGui::PushID(title);
        Uint index = 0;
        const Uint count = SlotCount(slots);
        ForEachSlot(slots, [&](GraphImage slot)
        {
            ImGui::PushID(static_cast<int>(slot));

            ImGui::PushFont(boldFont, 0.0f);
            ImGui::TextUnformatted(GraphImageToString(slot));
            ImGui::PopFont();
            if(!(usedThisFrame & ImageBit(slot)))
            {
                ImGui::SameLine();
                ImGui::TextDisabled("%s", isReads ? "(not sampled under the current settings)" : "(not written last frame)");
            }

            const ImageHandle h = resources.Get(slot);
            if(h.IsNull())
                ImGui::TextDisabled("%s", slot == GraphImage::OUTPUT && graph.OutputIsSwapchain() ? "The swapchain" : "No image in this graph");
            else if(mRHI->IsValid(h))
            {
                const ImageDesc& desc = mRHI->GetDesc(h);
                char usage[160];
                ImGui::TextDisabled("%s  |  %u x %u  |  Mips: %u  |  Layers: %u%s", ImageName(h), desc.Width, desc.Height, desc.MipLevel, desc.Layers,
                                    desc.Transient ? "  |  Lazily allocated" : "");
                ImGui::TextDisabled("Usage: %s", UsageToString(desc.Usage, usage));
                DrawPassLinks(graph, isReads ? "Produced by:" : "Consumed by:", slot, isReads, self);

                // ImGui samples it later in this frame's swapchain pass: only images that ended up in the SAMPLED layout can be shown, anything
                // else (never drawn, still an attachment, lazily allocated) would be an invalid descriptor read
                const bool previewable = desc.GenerateImGuiID && (desc.Usage & ImageUsage::SAMPLED) && !desc.Transient && desc.Layers == 1 && desc.Width > 0 && desc.Height > 0;
                const bool sampleable = previewable && mRHI->IsImageSampleable(h);
                const ImTextureID textureID = sampleable ? mRHI->GetImGuiImage(h) : ImTextureID{};
                if(textureID)
                {
                    const float maxDim = std::min(mPreviewSize, std::max(ImGui::GetContentRegionAvail().x, 32.0f));
                    ImGui::Image(textureID, FitImage(desc, maxDim));
                    ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), ToU32(Colors::Tone35));
                    if(ImGui::BeginItemTooltip())
                    {
                        ImGui::Image(textureID, FitImage(desc, 512.0f));
                        ImGui::EndTooltip();
                    }
                }
                else if(!previewable)
                    ImGui::TextDisabled("%s", desc.Layers > 1 ? "No preview (layered image)" : (desc.Transient ? "No preview (lazily allocated: nothing samples it)" : "No preview (not visible to ImGui)"));
                else
                    ImGui::TextDisabled("No preview this frame (not drawn, or not in a sampled layout)");
            }

            ImGui::Spacing();
            if(++index < count)
                ImGui::Separator();
            ImGui::PopID();
        });
        ImGui::PopID();
    }

    void RenderGraphVisualizer::DrawInspector(RenderGraph& graph)
    {
        size_t groupIndex = 0;
        int order = 0;
        RenderPass* pass = FindSelectedPass(graph, groupIndex, order);
        if(!pass)
        {
            ImGui::TextDisabled(mSelectedPass.empty() ? "Select a pass in the graph to inspect it." : "The selected pass isn't part of this graph.");
            return;
        }

        ImGui::PushFont(EditorUI::BoldFont(), 20.0f);
        ImGui::TextColored(Colors::Accent, "%s", pass->GetName().c_str());
        ImGui::PopFont();
        ImGui::TextDisabled("Group: %s  |  Execution order: #%d", PassGroupToString(pass->GetGroup()), order + 1);

        const bool presents = pass->DrawsIntoSwapchain();
        bool enabled = pass->IsEnabled();
        ImGui::BeginDisabled(presents);
        if(ImGui::Checkbox("Enabled", &enabled))
            SetPassEnabled(pass, enabled);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if(ImGui::SmallButton("Deselect"))
            mSelectedPass.clear();

        ImGui::SetNextItemWidth(std::max(ImGui::GetContentRegionAvail().x * 0.6f, 100.0f));
        ImGui::SliderFloat("Preview Size", &mPreviewSize, 64.0f, 1024.0f, "%.0f px", ImGuiSliderFlags_AlwaysClamp);
        ImGui::Separator();

        DrawFrameStep(graph, pass);

        const bool ran = FindStep(graph.GetFramePlan(), pass) != nullptr;
        const GraphImageMask reads = pass->GetDeclaredReads();
        DrawSlotList(graph, "Reads", reads, pass->IsEnabled() ? (pass->GetReads(graph.GetBlackboard()) & reads) : 0, true, pass);
        DrawSlotList(graph, "Writes", pass->GetWrites(), ran ? pass->GetWrites() : 0, false, pass);
    }

} // namespace Surge
