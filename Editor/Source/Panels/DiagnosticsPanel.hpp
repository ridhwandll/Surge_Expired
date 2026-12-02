// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Panels/IPanel.hpp"
#include "Panels/RenderGraphTarget.hpp"
#include "Panels/RenderGraphVisualizer.hpp"
#include "Surge/Core/Diagnostics/Diagnostics.hpp"
#include <imgui.h>

namespace Surge
{
    // Every engine system's measurements, read from Core's Diagnostics (it measures nothing itself).
    // Only the selected tab draws, so Diagnostics measures only while the panel is on screen:
    //  - Overview:  frame/CPU/GPU/memory cards, frame history, CPU breakdown by system, GPU breakdown by group, device
    //  - Rendering: Performance (GPU scopes), Graph (RenderGraphVisualizer), Stats (RenderPass::OnImGuiRender), RHI
    //  - Scripting, Physics, Audio, Network, Memory
    // Rendering lives in DiagnosticsRendering.cpp
    class DiagnosticsPanel : public IPanel
    {
    public:
        enum class Tab
        {
            OVERVIEW = 0,
            RENDERING,
            SCRIPTING,
            PHYSICS,
            AUDIO,
            NETWORK,
            MEMORY,
            COUNT
        };

        DiagnosticsPanel() = default;
        virtual ~DiagnosticsPanel() override = default;

        virtual void Init(void* panelInitArgs) override;
        virtual void OnEvent([[maybe_unused]] Event& e) override {}
        virtual void Render(bool* show) override;
        virtual void Shutdown() override {}

        void Open(Tab tab); // Shows, focuses and selects the tab (title bar frame stats)

        static PanelCode GetStaticCode() { return PanelCode::Diagnostics; }

    private:
        void DrawHeader();
        void DrawOverview();
        void DrawScripting();
        void DrawPhysics();
        void DrawAudio();
        void DrawNetwork();
        void DrawMemory();

        // DiagnosticsRendering.cpp
        void DrawRendering();
        void DrawRenderingPerformance();
        void DrawRenderingStats(RenderGraph& graph);
        void DrawTimingSummary();
        void DrawTimingBreakdown();
        void DrawTimingTable();

        // The live numbers, or the snapshot taken when FREEZE was pressed
        const FrameTimings& Timings() const { return mFrozen ? mFrozenTimings : *mTimings; }
        const FrameCounters& Counters() const { return mFrozen ? mFrozenCounters : *mCounters; }
        const FrameHistory& History() const { return mFrozen ? mFrozenHistory : *mHistory; }
        float GetBudget() const;

    public:
        // Shared by both .cpp files
        static ImU32 BudgetColor(float milliseconds, float budget); // Green under 80% of the budget, amber up to it, red past it
        static ImU32 GroupColor(const String& name);                // Fixed per render graph group, so it keeps its color everywhere

    private:
        PanelCode mCode;
        RenderGraphTarget mTarget; // Shared by the Graph and Stats sub tabs
        RenderGraphVisualizer mVisualizer;
        Uint mBudgetIndex = 1;     // Into BUDGET_RATES (DiagnosticsPanel.cpp), 60 Hz
        int mRequestedTab = -1;    // Selected on the next frame (Open)
        bool mFocusRequested = false;

        const FrameTimings* mTimings = nullptr; // Diagnostics::GetTimings() of this frame, set before a tab draws
        const FrameCounters* mCounters = nullptr;
        const FrameHistory* mHistory = nullptr;
        bool mFrozen = false;
        FrameTimings mFrozenTimings;
        FrameCounters mFrozenCounters;
        FrameHistory mFrozenHistory;
    };

} // namespace Surge
