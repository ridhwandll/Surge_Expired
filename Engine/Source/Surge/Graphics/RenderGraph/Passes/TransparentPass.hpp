// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Graphics/RenderGraph/Passes/GeometryPass.hpp"

namespace Surge
{
    /*
    * TransparentPass:
    * Reads : what GeometryPass reads, they share its lighting
    * Draws into: MAIN_COLOR + MAIN_DEPTH (tested, not written), in the main render pass
    *
    * The translucent half of GeometryPass, which culled, sorted and uploaded everything in its Prepare: only the place in the frame is its own.
    * After the sky (it has no depth, a window drawn before it would be painted over), before the particles and the world space sprites, which
    * always blend on top. Sorted per submesh: two that cut through each other can't both be right, a concave one may show its own far side
    */
    class TransparentPass : public RenderPass
    {
    public:
        explicit TransparentPass(GeometryPass& geometry)
            : mGeometry(geometry)
        {
            mName = "TransparentPass";
            mGroup = PassGroup::MAIN_SCENE;
            mReads = geometry.GetDeclaredReads();
            mAttachments = geometry.GetAttachments();
        }
        virtual ~TransparentPass() = default;

        void Setup(GraphicsRHI*, FrameBlackboard&) override {}
        bool HasWork(const FrameBlackboard&) const override { return mGeometry.HasTranslucentDraws(); }
        void Execute(const FrameContext& ctx, const FrameBlackboard&) override { mGeometry.DrawTranslucent(ctx); }
        void Resize(Uint, Uint, FrameBlackboard&) override {}
        void RenderStatsViaImGui(FrameBlackboard&) override {}
        void Shutdown(FrameBlackboard&) override {}

    private:
        GeometryPass& mGeometry;
    };

} // namespace Surge
