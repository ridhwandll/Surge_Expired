// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Panels/RenderGraphTarget.hpp"
#include "Surge/Core/Vector.hpp"
#include "Surge/Graphics/RenderGraph/RenderGraph.hpp"
#include <imgui.h>

namespace Surge
{
    // Draws a RenderGraph (its passes in execution order grouped by PassGroup, the image slots between them and what the last frame ran:
    // render passes, barriers, store ops) with a pass inspector (slots read/written + previews)
    // Hosted by the Diagnostics panel's Rendering > Graph tab
    class RenderGraphVisualizer
    {
    public:
        void Draw(RenderGraph& graph, const RenderGraphTarget& target);

    private:
        struct GroupBlock // Consecutive passes of one PassGroup in the execution order
        {
            PassGroup Group = PassGroup::SHADOW;
            Uint FirstPass = 0; // Into RenderGraph::GetExecutionOrder()
            Uint PassCount = 0;
            GraphImageMask Transitioned = 0; // Last frame: sampled slots transitioned before this block's render passes (one barrier each)
        };

        struct GroupLayout
        {
            ImVec2 Min, Max;
        };

        struct GraphEdge
        {
            size_t Src, Dst;               // Indices into mGroups
            size_t FirstImage, ImageCount; // Range into mEdgeImages
            int Lane;                      // -1 = straight edge between neighbouring groups, otherwise a routing lane right of the groups
            float ExitY, EntryY;
        };

        void BuildGroups(const RenderGraph& graph);
        void DrawToolbar(RenderGraph& graph, const RenderGraphTarget& target);
        void DrawGraph(RenderGraph& graph);
        void DrawInspector(RenderGraph& graph);
        void DrawFrameStep(RenderGraph& graph, const RenderPass* pass);
        void DrawSlotList(RenderGraph& graph, const char* title, GraphImageMask slots, GraphImageMask usedThisFrame, bool isReads, const RenderPass* self);
        void DrawPassLinks(RenderGraph& graph, const char* label, GraphImage slot, bool producers, const RenderPass* self);

        RenderPass* FindSelectedPass(RenderGraph& graph, size_t& outGroup, int& outOrder) const;
        void SetPassEnabled(RenderPass* pass, bool enabled);
        const char* ImageName(ImageHandle h) const;

    private:
        GraphicsRHI* mRHI = nullptr;

        String mSelectedPass;     // By name: the selection follows when switching graphs (every view runs the same passes)
        float mPreviewSize = 220.0f;
        bool mLinkToggles = true; // Enabling/disabling a pass applies to every graph

        // Layout scratch, reused every frame
        Vector<GroupBlock> mGroups;
        Vector<GroupLayout> mLayouts;
        Vector<GraphEdge> mEdges;
        Vector<GraphImage> mEdgeImages;
    };

} // namespace Surge
