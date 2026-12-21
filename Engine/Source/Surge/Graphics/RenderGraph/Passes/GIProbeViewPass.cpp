// Copyright (c) - SurgeTechnologies - All rights reserved
#ifndef SURGE_PLATFORM_ANDROID // (Rid) Desktop only: phones have no GI
#include "GIProbeViewPass.hpp"
#include "Surge/Graphics/Renderer/Renderer.hpp"
#include <array>

namespace Surge
{
    namespace
    {
        constexpr Uint QUAD_VERTICES = 6; // Two triangles per probe, made from gl_VertexIndex
    }

    void GIProbeViewPass::Setup(GraphicsRHI* rhi, FrameBlackboard& blackBoard)
    {
        mRHI = rhi;

        PipelineDesc desc = {};
        desc.Shader_ = mContext.Shaders->Get("DDGIProbes.glsl");
        desc.TargetFramebuffer = blackBoard.Resources.MainFramebuffer;
        desc.Raster.Cull = CullMode::NONE;
        desc.Depth.TestEnable = true;
        desc.Depth.WriteEnable = true; // The sky only fills what is left at the far plane, after this pass
        desc.Depth.Op = CompareOp::LESS_OR_EQUAL;
        desc.Blend.Enable = false;
        desc.DebugName = "GIProbeView";
        mPipeline = mRHI->CreatePipeline(desc);
        mSet = mRHI->CreateDescriptorSet(mPipeline, DescriptorSetSlot::ZERO, DescriptorUpdateFrequency::DYNAMIC, "GIProbeView [Set0]");
        for(Uint& version : mSetVersions)
            version = UINT32_MAX;
    }

    bool GIProbeViewPass::HasWork(const FrameBlackboard& blackBoard) const
    {
        return blackBoard.Settings.GI.ShowProbes && blackBoard.Resources.GIProbeCount > 0;
    }

    void GIProbeViewPass::Prepare(const FrameContext& ctx, FrameBlackboard& blackBoard)
    {
        const GraphResources& resources = blackBoard.Resources;
        if(!HasWork(blackBoard) || mSetVersions[ctx.FrameIndex] == resources.GIVersion)
            return;
        mSetVersions[ctx.FrameIndex] = resources.GIVersion;

        std::array<DescriptorWrite, 4> writes = {};
        writes[0].Binding = 0;
        writes[0].Type = DescriptorType::UNIFORM_BUFFER;
        writes[0].Buffer = resources.FrameUBOs[ctx.FrameIndex];
        writes[1].Binding = 1;
        writes[1].Type = DescriptorType::UNIFORM_BUFFER;
        writes[1].Buffer = resources.GIVolumeUBOs[ctx.FrameIndex];
        writes[2].Binding = 2;
        writes[2].Type = DescriptorType::TEXTURE;
        writes[2].Texture = resources.GIIrradiance;
        writes[2].Sampler = resources.GISampler;
        writes[3].Binding = 3;
        writes[3].Type = DescriptorType::TEXTURE;
        writes[3].Texture = resources.GIProbeData;
        writes[3].Sampler = resources.GISampler;
        mRHI->UpdateDescriptorSet(mSet, writes.data(), static_cast<Uint>(writes.size()), ctx.FrameIndex);
    }

    void GIProbeViewPass::Execute(const FrameContext& ctx, const FrameBlackboard& blackBoard)
    {
        mRHI->CmdBindPipeline(ctx, mPipeline);
        mRHI->CmdBindDescriptorSet(ctx, mPipeline, mSet, DescriptorSetSlot::ZERO);
        mRHI->CmdDraw(ctx, QUAD_VERTICES, blackBoard.Resources.GIProbeCount, 0, 0);
    }

    void GIProbeViewPass::Shutdown(FrameBlackboard&)
    {
        mRHI->DestroyDescriptorSet(mSet);
        mRHI->DestroyPipeline(mPipeline);
    }
}
#endif
