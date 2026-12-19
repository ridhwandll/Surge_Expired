// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Defines.hpp"
#include "Surge/Graphics/RHI/RHIFrameContext.hpp"
#include "Surge/Graphics/RenderGraph/FrameBlackboard.hpp"
#include <glm/glm.hpp>
#include <functional>

namespace Surge
{
    // (Rid) The execution order is this enum's value, then AddPass order inside one pass group, example:
    // Between groups: the order of the values in the enum. SHADOW is listed before MAIN_SCENE, so shadow passes always run first, even if you added them last.
    // Inside the same group : the order you called AddPass.
    enum class PassGroup : uint8_t
    {
        SHADOW,
        MAIN_SCENE,
        ANTI_ALIASING,
        AMBIENT_OCCLUSION,
        BLOOM,
        POST_PROCESS,
        UI_OVERLAY,
        SWAPCHAIN
    };

    inline const char* PassGroupToString(PassGroup group)
    {
        switch(group)
        {
            case PassGroup::SHADOW:            return "Shadow";
            case PassGroup::MAIN_SCENE:        return "MainScene";
            case PassGroup::ANTI_ALIASING:     return "AntiAliasing";
            case PassGroup::AMBIENT_OCCLUSION: return "AmbientOcclusion";
            case PassGroup::BLOOM:             return "Bloom";
            case PassGroup::POST_PROCESS:      return "PostProcess";
            case PassGroup::UI_OVERLAY:        return "UIOverlay";
            case PassGroup::SWAPCHAIN:         return "Swapchain";
        }
        return "Unknown";
    }

    class GraphicsRHI;
    class ShaderManager;

    // What a RenderGraph and its passes use from outside the graph, filled by the Renderer: passes never reach into Core
    struct RenderGraphContext
    {
        GraphicsRHI* RHI = nullptr;
        ShaderManager* Shaders = nullptr;
        SamplerHandle TextSampler;
        glm::vec2 WindowSize = { 1.0f, 1.0f }; // Output size when the graph was set up, Resize() follows
        bool ImGuiEnabled = false;
        bool OutputIsSwapchain = false; // GraphImage::OUTPUT is the swapchain (the Player's main graph): its passes create swapchain pipelines
        void (*DeferToFrameEnd)(const std::function<void()>& work) = nullptr; // Runs work at the very end of the frame (Core's AddFrameEndCallback)
    };

    class RenderPass
    {
    public:
        RenderPass() = default;
        virtual ~RenderPass() = default;
        SURGE_DISABLE_COPY_AND_MOVE(RenderPass);

        virtual void Setup(GraphicsRHI* rhi, FrameBlackboard& blackBoard) = 0;
        virtual void Execute(const FrameContext& ctx, const FrameBlackboard& blackboard) = 0;

        // Called for every enabled pass before any render pass of the frame begins: culling, instance/uniform uploads, descriptor updates,
        // rebuilds of the pass's own targets or framebuffers: nothing that records commands
        virtual void Prepare([[maybe_unused]] const FrameContext& ctx, [[maybe_unused]] FrameBlackboard& blackboard) {}

        // After Prepare: a pass without work this frame doesn't run (no barriers, store ops or render pass for it). A render pass whose passes
        // all have no work is skipped entirely (no begin/clear/store)
        virtual bool HasWork([[maybe_unused]] const FrameBlackboard& blackboard) const { return true; }

        // Slots this pass may sample this frame (a subset of mReads), from the settings only: called before Prepare, it decides whether
        // a lazily allocated target must become sampleable. Every slot returned is in the SAMPLED layout when the pass runs
        virtual GraphImageMask GetReads([[maybe_unused]] const FrameBlackboard& blackboard) const { return mReads; }

        // The graph resized its targets (output size given) and bumped GraphResources::Version: rebuild the pass's own size dependent images now
        virtual void Resize(Uint width, Uint height, FrameBlackboard& blackBoard) = 0;
        virtual void RenderStatsViaImGui(FrameBlackboard& blackBoard) = 0;
        virtual void Shutdown(FrameBlackboard& blackBoard) = 0;

        const String& GetName() const { return mName; }
        PassGroup GetGroup() const { return mGroup; }

        void SetEnabled(bool isEnabled) { mEnabled = isEnabled; }
        bool IsEnabled() const { return mEnabled; }

        GraphImageMask GetDeclaredReads() const { return mReads; }
        GraphImageMask GetWrites() const { return mWrites | mAttachments; }
        GraphImageMask GetAttachments() const { return mAttachments; }
        bool ManagesOwnExecution() const { return mManagesOwnExecution; }
        bool DrawsIntoSwapchain() const { return mDrawsIntoSwapchain; }
        const Vector<GraphTargetDesc>& GetDeclaredTargets() const { return mTargets; }

    protected:
        void DeclareTarget(const GraphTargetDesc& desc) { mTargets.push_back(desc); }

    protected:
        // Each pass sets these in its constructor
        String mName;
        PassGroup mGroup = PassGroup::MAIN_SCENE;

        // (Rid) Declarations, constant for the pass's life: the graph derives barriers and store ops from them every frame
        GraphImageMask mReads = 0;         // Sampled (the most it may sample, GetReads narrows it per frame)
        GraphImageMask mWrites = 0;        // Written by a self managed pass, left in any layout: the graph transitions them for later readers
        GraphImageMask mAttachments = 0;   // Drawn into inside the graph's render pass: consecutive passes with the same attachments share one
        bool mManagesOwnExecution = false; // Begins its own render passes / dispatches in Execute (internal chains), never inside the graph's
        bool mDrawsIntoSwapchain = false;  // Draws into the swapchain render pass (SwapchainPass: ImGui)
        Vector<GraphTargetDesc> mTargets;  // Created, resized and destroyed by the graph

        bool mEnabled = true;
        RenderGraphContext mContext; // Set by the RenderGraph right before Setup

        friend class RenderGraph;
    };
}
