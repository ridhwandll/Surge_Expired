// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Scope.hpp"
#include "Surge/Graphics/RHI/RHIFrameContext.hpp"
#include "Surge/Graphics/RenderGraph/RenderPass.hpp"
#include "Surge/Graphics/RenderGraph/FrameBlackboard.hpp"
#include <functional>

namespace Surge
{
    class GraphicsRHI;

    // One step of a frame: a render pass the graph begins for a run of consecutive passes drawing into the same attachments (or the swapchain), or one self managed pass
    struct GraphStep
    {
        PassGroup Group = PassGroup::MAIN_SCENE; // Its GPU scope's label: the first pass's group, SWAPCHAIN for the swapchain render pass
        Uint FirstPass = 0;                      // Into FramePlan::Passes
        Uint PassCount = 0;
        GraphImageMask Reads = 0;                // Transitioned to SAMPLED right before the step, in one barrier
        GraphImageMask Attachments = 0;          // Drawn into (graph render passes only, 0 for the swapchain)
        GraphImageMask Stored = 0;               // Attachments stored at the end: sampled later this frame, or the output. The rest is DONT_CARE
        bool SelfManaged = false;
        bool Swapchain = false;
    };

    // What the last Execute ran, rebuilt every frame from the passes that have work (capacity kept btw; No allocation once warm)
    struct FramePlan
    {
        Vector<RenderPass*> Passes; // Running passes, step after step
        Vector<GraphStep> Steps;
    };

    // (Rid) The frame's shape is fixed (PassGroup order, then AddPass order), what runs in it is not: every frame the graph looks at the passes that have work
    // and derives the barriers (one per step), the render passes and the store ops from their declared slots. It owns the targets passes declare (main color/depth, the output) and resizes everything in one frame-end step
    class RenderGraph
    {
    public:
        void Setup(const RenderGraphContext& context); // Creates the declared targets and the graph's framebuffers, then sets every pass up

        // Fixes the execution order and checks it against the declared reads/writes
        void Compile();

        // Called every frame
        void Execute(FrameContext& ctx);

        void ClearLists() { mBlackboard.ClearLists(); }

        // Output size (window or view). Applied at frame end in one step: the graph's targets, then every pass's Resize. A render scale change (Settings.RenderScale) resizes by itself
        void Resize(Uint width, Uint height);
        void OnWindowResize(Uint width, Uint height); // Only a graph that presents follows the window
        glm::uvec2 GetOutputSize() const { return mOutputSize; }

        // Disabled: only the swapchain passes run (Editor: the scene is drawn by the Renderer's views, the main graph just presents ImGui)
        void SetSceneEnabled(bool enabled) { mSceneEnabled = enabled; }
        bool IsSceneEnabled() const { return mSceneEnabled; }

        // Destroys all passes and the graph's targets
        void Shutdown();

        template<typename T, typename... Args>
        T* AddPass(Args&&... args)
        {
            static_assert(std::is_base_of_v<RenderPass, T>, "T must derive from RenderPass");
            auto node = CreateScope<T>(std::forward<Args>(args)...);
            T* raw = node.get();
            mPasses.push_back(std::move(node));
            return raw;
        }

        // Run inside the swapchain pass (ImGui frame), the debug UI (Editor's Diagnostics panel) lives in these
        void AddImGuiRenderCallback(std::function<void()> callback);

        FrameBlackboard& GetBlackboard() { return mBlackboard; }
        const FrameBlackboard& GetBlackboard() const { return mBlackboard; }
        const FramePlan& GetFramePlan() const { return mPlan; }               // The last executed frame (Editor visualizer, Diagnostics)
        const Vector<RenderPass*>& GetExecutionOrder() const { return mOrder; } // Every pass in execution order, running or not
        const Vector<Scope<RenderPass>>& GetPasses() const { return mPasses; }   // Registration order
        bool OutputIsSwapchain() const { return mContext.OutputIsSwapchain; }
        GraphicsRHI* GetRHI() const { return mRHI; }
        const RenderGraphContext& GetContext() const { return mContext; }

    private:
        struct OwnedTarget // (Rid) A declared target: image belongs to this RenderGraph, not any pass
        {
            GraphTargetDesc Desc;
            glm::uvec2 Size = { 1, 1 };
            bool Sampleable = true;     // false: lazily allocated transient attachment
        };

        struct TargetFramebuffer // One attachment set and its store op variants (render pass compatible: pipelines work with every one)
        {
            GraphImageMask Attachments = 0;
            Vector<std::pair<GraphImageMask, FramebufferHandle>> Variants; // Stored attachments -> framebuffer, created on first use
        };

        bool IsActive(const RenderPass& pass) const { return pass.IsEnabled() && (mSceneEnabled || pass.GetGroup() == PassGroup::SWAPCHAIN); }
        bool TargetsSwapchain(const RenderPass& pass) const;
        const OwnedTarget* FindOwnedTarget(GraphImage slot) const;
        glm::uvec2 GetTargetSize(GraphTargetSize size) const; // For the current output size and render scale
        ImageDesc MakeImageDesc(const OwnedTarget& target) const;
        void CreateTargets();
        FramebufferHandle GetFramebuffer(TargetFramebuffer& target, GraphImageMask stored);
        TargetFramebuffer* FindTargetFramebuffer(GraphImageMask attachments);
        void RebuildFramebuffers(); // New sizes or image views: every variant, same handles
        void UpdateLazyTargets(GraphImageMask possibleReads);
        void BuildPlan();
        void TransitionReads(const FrameContext& ctx, GraphImageMask reads);
        void RecordStep(const FrameContext& ctx, const GraphStep& step);
        void ApplyResize();
        void RenderImGuiCallbacks();

    private:
        bool mImGuiEnabled = false;
        bool mSceneEnabled = true;
        bool mCompiled = false;

        Vector<Scope<RenderPass>> mPasses;
        Vector<RenderPass*> mOrder;      // Execution order
        Vector<GraphImageMask> mReads;   // Parallel to mOrder: example: mReads[2] belongs to mOrder[2]
        // Explanaion 101 by Rid
        // mOrder:  Shadow   Geometry         Bloom         PostProcess        ...
        // mReads:  0        ShadowAtlases    MAIN_COLOR    MAIN_COLOR, BLOOM, ...

        Vector<OwnedTarget> mOwnedTargets;
        Vector<TargetFramebuffer> mFramebuffers;
        glm::uvec2 mOutputSize = { 1, 1 };
        glm::uvec2 mPendingSize = { 0, 0 };
        float mTargetScale = 1.0f; // Render scale the scene targets were built at
        bool mResizePending = false;

        FramePlan mPlan;
        Vector<std::function<void()>> mImGuiRenderCallbacks;
        FrameBlackboard mBlackboard;
        RenderGraphContext mContext;
        GraphicsRHI* mRHI = nullptr;
    };
}
