// Copyright (c) - SurgeTechnologies - All rights reserved
#include "RenderGraph.hpp"
#include "Surge/Graphics/RHI/RHI.hpp"
#include "Surge/Core/Profiler.hpp"
#include <algorithm>
#include <bit>
#include <format>

namespace Surge
{
    namespace
    {
        constexpr GraphImageMask OUTPUT_BIT = ImageBit(GraphImage::OUTPUT);

        template<typename Fn>
        void ForEachSlot(GraphImageMask mask, Fn&& fn)
        {
            while(mask != 0)
            {
                fn(static_cast<GraphImage>(std::countr_zero(mask)));
                mask &= mask - 1;
            }
        }

        float ClampScale(float scale) { return glm::clamp(scale, RenderScaleSettings::MIN_SCALE, RenderScaleSettings::MAX_SCALE); }
    }

    void RenderGraph::Setup(const RenderGraphContext& context)
    {
        mContext = context;
        mRHI = context.RHI;
        mImGuiEnabled = context.ImGuiEnabled;
        mOutputSize = glm::max(glm::uvec2(context.WindowSize), glm::uvec2(1));
        mTargetScale = ClampScale(mBlackboard.Settings.RenderScale);

        for(auto& pass : mPasses)
            pass->mContext = context;

        // Before the passes set up: they create their pipelines against the graph's framebuffers
        CreateTargets();

        // Registration order: producers set up before their consumers (images they publish in the slots)
        for(auto& pass : mPasses)
            pass->Setup(mRHI, mBlackboard);
    }

    void RenderGraph::Compile()
    {
        SCOPED_TIMER("RenderGraph::Compile");
        mOrder.clear();
        for(auto& pass : mPasses)
            mOrder.push_back(pass.get());

        // The frame's shape: PassGroup order, AddPass order inside a group
        std::stable_sort(mOrder.begin(), mOrder.end(), [](const RenderPass* a, const RenderPass* b) { return a->GetGroup() < b->GetGroup(); });
        mReads.assign(mOrder.size(), 0);

        // A pass may only sample a slot after the passes that write it, or it would see last frame's image
        GraphImageMask writtenAnywhere = 0;
        for(const RenderPass* pass : mOrder)
            writtenAnywhere |= pass->GetWrites();

        GraphImageMask writtenBefore = 0;
        for(const RenderPass* pass : mOrder)
        {
            [[maybe_unused]] const GraphImageMask early = pass->GetDeclaredReads() & writtenAnywhere & ~writtenBefore;
            SG_ASSERT(early == 0, "[RenderGraph] {} samples {} before the pass that writes it, register it later", pass->GetName(), GraphImageToString(static_cast<GraphImage>(std::countr_zero(early))));
            SG_ASSERT(pass->ManagesOwnExecution() || (pass->GetDeclaredReads() & pass->GetAttachments()) == 0, "[RenderGraph] {} samples its own attachment", pass->GetName());
            writtenBefore |= pass->GetWrites();
        }

        mCompiled = true;
    }

    void RenderGraph::Execute(FrameContext& ctx)
    {
        SURGE_PROFILE_FUNC("RenderGraph::Execute");
        SG_ASSERT(mCompiled, "[RenderGraph] Execute before Compile");

        // A render scale change (scene settings, Lua): the scene targets follow at frame end, this frame renders with the current ones
        if(!mResizePending && ClampScale(mBlackboard.Settings.RenderScale) != mTargetScale)
            Resize(mOutputSize.x, mOutputSize.y);

        // What every active pass may sample under this frame's settings: a lazily allocated target turns into a real image (or back) before anything prepares, so the passes rewrite their descriptors in Prepare
        GraphImageMask possibleReads = 0;
        for(size_t i = 0; i < mOrder.size(); i++)
        {
            const RenderPass& pass = *mOrder[i];
            mReads[i] = IsActive(pass) ? (pass.GetReads(mBlackboard) & pass.GetDeclaredReads()) : 0;
            possibleReads |= mReads[i];
        }
        UpdateLazyTargets(possibleReads);

        mBlackboard.HasSceneGeometry = false; // Set by GeometryPass::Prepare and SMAAPass::Prepare, they stay false when the pass is disabled
        mBlackboard.HasAntiAliasedColor = false;
        mBlackboard.HasFirstPersonDepth = false;
        for(RenderPass* pass : mOrder)
        {
            if(IsActive(*pass))
                pass->Prepare(ctx, mBlackboard);
        }

        BuildPlan();

        // A GPU scope per group label: consecutive steps of one group share it (Shadow + LocalShadow), barriers sit outside a new scope
        bool scopeOpen = false;
        PassGroup scopeGroup = PassGroup::SHADOW;
        for(const GraphStep& step : mPlan.Steps)
        {
            const bool newScope = !scopeOpen || step.Group != scopeGroup;
            if(newScope && scopeOpen)
            {
                mRHI->CmdEndGPUScope(ctx);
                scopeOpen = false;
            }

            TransitionReads(ctx, step.Reads);
            if(step.Swapchain)
                mRHI->CmdWaitForSwapchainImage(ctx); // The wait for the display would otherwise count as this step's work

            if(newScope)
            {
                mRHI->CmdBeginGPUScope(ctx, PassGroupToString(step.Group));
                scopeOpen = true;
                scopeGroup = step.Group;
            }
            RecordStep(ctx, step);
        }
        if(scopeOpen)
            mRHI->CmdEndGPUScope(ctx);
    }

    void RenderGraph::BuildPlan()
    {
        mPlan.Passes.clear();
        mPlan.Steps.clear();

        // Consecutive running passes drawing into the same attachments share one render pass (Geometry, Sky, 2D, Particles; PostProcess + UI),
        // a pass without work in between doesn't split them. Self managed passes are a step each
        int open = -1;
        for(size_t i = 0; i < mOrder.size(); i++)
        {
            RenderPass* pass = mOrder[i];
            if(!IsActive(*pass) || !pass->HasWork(mBlackboard))
                continue;

            const bool selfManaged = pass->ManagesOwnExecution();
            const bool swapchain = !selfManaged && TargetsSwapchain(*pass);
            const GraphImageMask attachments = (selfManaged || swapchain) ? 0 : pass->GetAttachments();
            SG_ASSERT(selfManaged || swapchain || attachments != 0, "[RenderGraph] {} draws inside the graph's render pass without attachments", pass->GetName());

            const bool merge = open >= 0 && !selfManaged && !mPlan.Steps[open].SelfManaged && mPlan.Steps[open].Swapchain == swapchain && mPlan.Steps[open].Attachments == attachments;
            if(!merge)
            {
                GraphStep& step = mPlan.Steps.emplace_back();
                step.Group = swapchain ? PassGroup::SWAPCHAIN : pass->GetGroup();
                step.FirstPass = static_cast<Uint>(mPlan.Passes.size());
                step.SelfManaged = selfManaged;
                step.Swapchain = swapchain;
                step.Attachments = attachments;
                open = static_cast<int>(mPlan.Steps.size()) - 1;
            }

            GraphStep& step = mPlan.Steps[open];
            step.Reads |= mReads[i];
            step.PassCount++;
            mPlan.Passes.push_back(pass);
        }

        // Store an attachment only when a later step samples it this frame, or it is the output (shown or presented). Main depth with AO
        // off is never written back to DRAM, a main color nothing reads isn't either
        GraphImageMask laterReads = 0;
        [[maybe_unused]] GraphImageMask begun = 0; // Only the assert below reads it
        for(auto it = mPlan.Steps.rbegin(); it != mPlan.Steps.rend(); ++it)
        {
            it->Stored = it->Attachments & (laterReads | OUTPUT_BIT);
            laterReads |= it->Reads;
            SG_ASSERT((it->Reads & it->Attachments) == 0, "[RenderGraph] A render pass samples its own attachment");
            SG_ASSERT((begun & it->Attachments) == 0, "[RenderGraph] Two render passes clear the same target in one frame (a self managed pass splits a run?)");
            begun |= it->Attachments;
        }
    }

    void RenderGraph::TransitionReads(const FrameContext& ctx, GraphImageMask reads)
    {
        // Null slots (a pass this graph doesn't have) and lazily allocated targets are never sampled
        std::array<ImageHandle, GRAPH_IMAGE_COUNT> images;
        Uint count = 0;
        const GraphResources& resources = mBlackboard.Resources;
        ForEachSlot(reads, [&](GraphImage slot)
        {
            if(resources.IsSampleable(slot))
                images[count++] = resources.Get(slot);
        });

        if(count > 0)
            mRHI->CmdTransitionImageLayouts(ctx, images.data(), count, ImageUsage::SAMPLED);
    }

    void RenderGraph::RecordStep(const FrameContext& ctx, const GraphStep& step)
    {
        FramebufferHandle framebuffer;
        if(step.Swapchain)
            mRHI->CmdBeginSwapchainRenderpass(ctx);
        else if(!step.SelfManaged)
        {
            TargetFramebuffer* target = FindTargetFramebuffer(step.Attachments);
            SG_ASSERT(target, "[RenderGraph] No framebuffer for a render pass's attachments");
            framebuffer = GetFramebuffer(*target, step.Stored);
            mRHI->CmdBeginRenderPass(ctx, framebuffer);
        }

        // Self managed passes begin their own render passes, a graph render pass is one: time its passes only where that means something
        const bool timePasses = step.SelfManaged || mRHI->SupportsGPUTimingInRenderPass();
        for(Uint i = 0; i < step.PassCount; i++)
        {
            RenderPass* pass = mPlan.Passes[step.FirstPass + i];
            if(timePasses)
                mRHI->CmdBeginGPUScope(ctx, pass->GetName());
            else
                mRHI->CmdBeginDebugLabel(ctx, pass->GetName()); // Not timed, still named in RenderDoc
            pass->Execute(ctx, mBlackboard);
            if(timePasses)
                mRHI->CmdEndGPUScope(ctx);
            else
                mRHI->CmdEndDebugLabel(ctx);
        }

        if(step.Swapchain)
        {
            if(mImGuiEnabled)
                RenderImGuiCallbacks();
            mRHI->CmdEndSwapchainRenderpass(ctx);
        }
        else if(!step.SelfManaged)
            mRHI->CmdEndRenderPass(ctx, framebuffer);
    }

    bool RenderGraph::TargetsSwapchain(const RenderPass& pass) const
    {
        return pass.DrawsIntoSwapchain() || (mContext.OutputIsSwapchain && pass.GetAttachments() == OUTPUT_BIT);
    }

    const RenderGraph::OwnedTarget* RenderGraph::FindOwnedTarget(GraphImage slot) const
    {
        for(const OwnedTarget& target : mOwnedTargets)
        {
            if(target.Desc.Slot == slot)
                return &target;
        }
        return nullptr;
    }

    glm::uvec2 RenderGraph::GetTargetSize(GraphTargetSize size) const
    {
        return size == GraphTargetSize::SCENE ? mBlackboard.GetSceneSize(mOutputSize.x, mOutputSize.y) : mOutputSize;
    }

    ImageDesc RenderGraph::MakeImageDesc(const OwnedTarget& target) const
    {
        ImageDesc desc = {};
        desc.Width = target.Size.x;
        desc.Height = target.Size.y;
        desc.Format = target.Desc.Format;
        desc.Usage = (target.Desc.IsDepth() ? ImageUsage::DEPTH_ATTACHMENT : ImageUsage::COLOR_ATTACHMENT) | (target.Sampleable ? ImageUsage::SAMPLED : ImageUsage {});
        desc.Transient = !target.Sampleable;
        desc.Sampler = mBlackboard.Resources.DefaultSampler;
        desc.GenerateImGuiID = target.Sampleable;
        desc.DebugName = target.Desc.DebugName;
        return desc;
    }

    void RenderGraph::CreateTargets()
    {
        // A lazily allocated target starts as a real image when the settings already have a pass sample it
        GraphImageMask possibleReads = 0;
        for(const auto& pass : mPasses)
        {
            if(pass->IsEnabled())
                possibleReads |= pass->GetReads(mBlackboard) & pass->GetDeclaredReads();
        }

        GraphResources& resources = mBlackboard.Resources;
        for(const auto& pass : mPasses)
        {
            for(const GraphTargetDesc& desc : pass->GetDeclaredTargets())
            {
                SG_ASSERT(desc.Slot < GraphImage::COUNT, "[RenderGraph] {} declared a target without a slot", pass->GetName());
                SG_ASSERT(!FindOwnedTarget(desc.Slot), "[RenderGraph] {} is declared twice", GraphImageToString(desc.Slot));
                if(desc.Slot == GraphImage::OUTPUT && mContext.OutputIsSwapchain)
                    continue; // The swapchain is the output

                OwnedTarget& target = mOwnedTargets.emplace_back();
                target.Desc = desc;
                target.Size = GetTargetSize(desc.Size);
                target.Sampleable = !desc.LazyWhenUnread || (possibleReads & ImageBit(desc.Slot)) != 0;
                resources.Set(desc.Slot, mRHI->CreateImage(MakeImageDesc(target)));
                if(!target.Sampleable)
                    resources.Sampleable &= ~ImageBit(desc.Slot);
            }
        }

        // One framebuffer per attachment set the graph begins, the swapchain needs none
        for(const auto& pass : mPasses)
        {
            const GraphImageMask attachments = pass->GetAttachments();
            if(pass->ManagesOwnExecution() || TargetsSwapchain(*pass) || attachments == 0 || FindTargetFramebuffer(attachments))
                continue;

            TargetFramebuffer& target = mFramebuffers.emplace_back();
            target.Attachments = attachments;
            ForEachSlot(attachments, [&](GraphImage slot)
            {
                [[maybe_unused]] const OwnedTarget* owned = FindOwnedTarget(slot);
                SG_ASSERT(owned, "[RenderGraph] {} draws into {}, which no pass declared as a target", pass->GetName(), GraphImageToString(slot));
                SG_ASSERT(!owned || owned->Desc.Size == FindOwnedTarget(static_cast<GraphImage>(std::countr_zero(attachments)))->Desc.Size, "[RenderGraph] {}'s attachments have different sizes", pass->GetName());
            });

            const FramebufferHandle framebuffer = GetFramebuffer(target, attachments);
            if(attachments & ImageBit(GraphImage::MAIN_COLOR))
                resources.MainFramebuffer = framebuffer;
            if(attachments == OUTPUT_BIT)
                resources.OutputFramebuffer = framebuffer;
        }
    }

    RenderGraph::TargetFramebuffer* RenderGraph::FindTargetFramebuffer(GraphImageMask attachments)
    {
        for(TargetFramebuffer& target : mFramebuffers)
        {
            if(target.Attachments == attachments)
                return &target;
        }
        return nullptr;
    }

    FramebufferHandle RenderGraph::GetFramebuffer(TargetFramebuffer& target, GraphImageMask stored)
    {
        for(const auto& [variantStored, framebuffer] : target.Variants)
        {
            if(variantStored == stored)
                return framebuffer;
        }

        // A new store op combination (at most 2^attachments, created once): only load/store ops differ, so it is render pass compatible
        FramebufferDesc desc = {};
        ForEachSlot(target.Attachments, [&](GraphImage slot)
        {
            const OwnedTarget* owned = FindOwnedTarget(slot);
            if(!owned)
                return;

            FramebufferAttachment attachment = {};
            attachment.Handle = mBlackboard.Resources.Get(slot);
            attachment.Load = LoadOp::CLEAR;
            attachment.Store = (stored & ImageBit(slot)) ? StoreOp::STORE : StoreOp::DONT_CARE;
            attachment.ClearColor = owned->Desc.ClearColor;
            if(owned->Desc.IsDepth())
            {
                SG_ASSERT(!desc.HasDepth, "[RenderGraph] A render pass with two depth targets");
                desc.DepthAttachment = attachment;
                desc.HasDepth = true;
            }
            else
                desc.ColorAttachments[desc.ColorAttachmentCount++] = attachment;
            desc.Width = owned->Size.x;
            desc.Height = owned->Size.y;
        });
        desc.DebugName = std::format("RenderGraph Framebuffer [attachments {:#x}, stored {:#x}]", target.Attachments, stored);

        const FramebufferHandle framebuffer = mRHI->CreateFramebuffer(desc);
        target.Variants.emplace_back(stored, framebuffer);
        return framebuffer;
    }

    void RenderGraph::RebuildFramebuffers()
    {
        // Same handles, new sizes/image views: the old VkFramebuffers go through the RHI's deletion queue
        for(TargetFramebuffer& target : mFramebuffers)
        {
            // The images' built size: a render scale change waiting for the frame-end resize must not size a framebuffer before its images
            const OwnedTarget* first = FindOwnedTarget(static_cast<GraphImage>(std::countr_zero(target.Attachments)));
            SG_ASSERT(first, "[RenderGraph] A framebuffer without a graph target");
            const glm::uvec2 size = first ? first->Size : glm::uvec2(1);
            for(const auto& [stored, framebuffer] : target.Variants)
                mRHI->ResizeFramebuffer(framebuffer, size.x, size.y, false);
        }
    }

    void RenderGraph::UpdateLazyTargets(GraphImageMask possibleReads)
    {
        GraphResources& resources = mBlackboard.Resources;
        bool changed = false;
        for(OwnedTarget& target : mOwnedTargets)
        {
            const GraphImageMask bit = ImageBit(target.Desc.Slot);
            const bool wanted = !target.Desc.LazyWhenUnread || (possibleReads & bit) != 0;
            if(wanted == target.Sampleable)
                continue;

            // (Rid) Same handle, new usage: a real image while a pass may sample it, lazily allocated (no memory on tilers) otherwise. Nothing of
            // this graph is recorded yet this frame, the old image goes through the RHI's deletion queue
            target.Sampleable = wanted;
            mRHI->RecreateImage(resources.Get(target.Desc.Slot), MakeImageDesc(target));
            resources.Sampleable = wanted ? (resources.Sampleable | bit) : (resources.Sampleable & ~bit);
            changed = true;
        }

        if(changed)
        {
            RebuildFramebuffers();
            resources.MarkChanged();
        }
    }

    void RenderGraph::Resize(Uint width, Uint height)
    {
        if(width == 0 || height == 0)
            return;

        mPendingSize = { width, height };
        if(mResizePending)
            return;

        mResizePending = true;
        mContext.DeferToFrameEnd([this]() { ApplyResize(); });
    }

    void RenderGraph::OnWindowResize(Uint width, Uint height)
    {
        if(mContext.OutputIsSwapchain)
            Resize(width, height);
    }

    void RenderGraph::ApplyResize()
    {
        // (Rid) One step, in order: the graph's targets, their framebuffers, then every pass rebuilds what it owns. The frame that asked
        // rendered with the old targets, nothing waits for the GPU (old images go through the deletion queue)
        mResizePending = false;
        mOutputSize = mPendingSize;
        mTargetScale = ClampScale(mBlackboard.Settings.RenderScale);

        GraphResources& resources = mBlackboard.Resources;
        for(OwnedTarget& target : mOwnedTargets)
        {
            // Only what changed: a render scale change keeps OUTPUT (the image ImGui shows in the Editor), a window resize at the same
            // scene size keeps nothing else
            const glm::uvec2 size = GetTargetSize(target.Desc.Size);
            if(size == target.Size)
                continue;

            target.Size = size;
            mRHI->ResizeImage(resources.Get(target.Desc.Slot), size.x, size.y);
        }
        RebuildFramebuffers();
        resources.MarkChanged();

        for(auto& pass : mPasses)
            pass->Resize(mOutputSize.x, mOutputSize.y, mBlackboard);
    }

    void RenderGraph::Shutdown()
    {
        for(auto& pass : mPasses)
            pass->Shutdown(mBlackboard);

        GraphResources& resources = mBlackboard.Resources;
        for(TargetFramebuffer& target : mFramebuffers)
        {
            for(const auto& [stored, framebuffer] : target.Variants)
                mRHI->DestroyFramebuffer(framebuffer);
        }
        for(const OwnedTarget& target : mOwnedTargets)
        {
            mRHI->DestroyImage(resources.Get(target.Desc.Slot));
            resources.Set(target.Desc.Slot, ImageHandle::Invalid());
        }
        mFramebuffers.clear();
        mOwnedTargets.clear();
        resources.MainFramebuffer = FramebufferHandle::Invalid();
        resources.OutputFramebuffer = FramebufferHandle::Invalid();
    }

    void RenderGraph::AddImGuiRenderCallback(std::function<void()> callback)
    {
        if(callback && mImGuiEnabled)
            mImGuiRenderCallbacks.push_back(std::move(callback));
    }

    void RenderGraph::RenderImGuiCallbacks()
    {
        for(auto& callback : mImGuiRenderCallbacks)
            callback();
    }
}
