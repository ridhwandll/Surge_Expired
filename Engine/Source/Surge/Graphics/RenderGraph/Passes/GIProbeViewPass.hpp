// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Graphics/RHI/RHISettings.hpp"
#include "Surge/Graphics/RenderGraph/RenderPass.hpp"

namespace Surge
{
    /*
    * GIProbeViewPass (desktop only, never added to an Android graph):
    * Reads : Resources.GIIrradiance + GIProbeData + GIVolumeUBOs (GlobalIllumination, sampled before the graph executes)
    * Draws into: MAIN_COLOR + MAIN_DEPTH, in the main render pass right after GeometryPass
    *
    * (Rid) Debug view of the real-time GI (GISettings::ShowProbes, not saved): every probe of the volume as a small sphere at its relocated
    * position, each point of it lit by what the probe learned arrives from that direction (a white ball held there). Probes inside geometry
    * are pink, new ones black. DDGIProbes.glsl draws a camera facing quad per probe (instanced, no vertex buffer) and ray traces the sphere
    * in it, so every sphere is round with the right depth. Off, it records nothing
    */
    class GraphicsRHI;
    class GIProbeViewPass : public RenderPass
    {
    public:
        GIProbeViewPass()
        {
            mName = "GIProbeViewPass";
            mGroup = PassGroup::MAIN_SCENE;
            mAttachments = ImageBit(GraphImage::MAIN_COLOR) | ImageBit(GraphImage::MAIN_DEPTH);
        }
        virtual ~GIProbeViewPass() = default;

        void Setup(GraphicsRHI* rhi, FrameBlackboard& blackBoard) override;
        void Prepare(const FrameContext& ctx, FrameBlackboard& blackBoard) override;
        void Execute(const FrameContext& ctx, const FrameBlackboard& blackBoard) override;
        bool HasWork(const FrameBlackboard& blackBoard) const override;
        void Resize(Uint, Uint, FrameBlackboard&) override {}
        void RenderStatsViaImGui(FrameBlackboard&) override {}
        void Shutdown(FrameBlackboard& blackBoard) override;

    private:
        GraphicsRHI* mRHI = nullptr;
        PipelineHandle mPipeline;
        DescriptorSetHandle mSet; // DYNAMIC: one per frame slot
        Uint mSetVersions[RHISettings::FRAMES_IN_FLIGHT] = {}; // GraphResources::GIVersion each slot was written with (0 = never, GI's start at 1)
    };
}
