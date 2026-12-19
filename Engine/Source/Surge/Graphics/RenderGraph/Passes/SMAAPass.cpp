// Copyright (c) - SurgeTechnologies - All rights reserved
#ifndef SURGE_PLATFORM_ANDROID // (Rid) Its tables would be 180 KB of every APK, the linker can't drop them (the vtable is exported)
#include "SMAAPass.hpp"
#include "Surge/Core/Profiler.hpp"
#include "Surge/Graphics/Renderer/Renderer.hpp"
#include <smaa/AreaTex.h>
#include <smaa/SearchTex.h>
#include <imgui.h>
#include <cmath>

namespace Surge
{
    void SMAAPass::Setup(GraphicsRHI* rhi, FrameBlackboard& blackBoard)
    {
        mRHI = rhi;
        mSize = blackBoard.GetSceneSize(static_cast<Uint>(mContext.WindowSize.x), static_cast<Uint>(mContext.WindowSize.y));

        // The images themselves wait for the first frame the pass runs
    }

    void SMAAPass::CreateStep(Step& step, const char* shader, ImageFormat format, LoadOp load, const char* debugName)
    {
        ImageDesc imageDesc = {};
        imageDesc.Width = mSize.x;
        imageDesc.Height = mSize.y;
        imageDesc.Format = format;
        imageDesc.Usage = ImageUsage::COLOR_ATTACHMENT | ImageUsage::SAMPLED;
        imageDesc.GenerateImGuiID = true;
        imageDesc.DebugName = debugName;
        step.Target = mRHI->CreateImage(imageDesc);

        FramebufferDesc framebufferDesc = {};
        framebufferDesc.ColorAttachments[0].Handle = step.Target;
        framebufferDesc.ColorAttachments[0].Load = load;
        framebufferDesc.ColorAttachments[0].Store = StoreOp::STORE;
        framebufferDesc.ColorAttachments[0].ClearColor = { 0.0f, 0.0f, 0.0f, 0.0f };
        framebufferDesc.ColorAttachmentCount = 1;
        framebufferDesc.Width = mSize.x;
        framebufferDesc.Height = mSize.y;
        framebufferDesc.DebugName = std::format("{} Framebuffer", debugName);
        step.Framebuffer = mRHI->CreateFramebuffer(framebufferDesc);

        PipelineDesc pipelineDesc = {};
        pipelineDesc.Shader_ = mContext.Shaders->Get(shader);
        pipelineDesc.Raster.Topo = Topology::TRIANGLE_LIST;
        pipelineDesc.Raster.Polygon = PolygonMode::FILL;
        pipelineDesc.Raster.Cull = CullMode::NONE;
        pipelineDesc.Blend.Enable = false;
        pipelineDesc.Depth.TestEnable = false;
        pipelineDesc.Depth.WriteEnable = false;
        pipelineDesc.Stencil.Enable = false;
        pipelineDesc.TargetSwapchain = false;
        pipelineDesc.TargetFramebuffer = step.Framebuffer;
        pipelineDesc.DebugName = debugName;
        step.Pipeline = mRHI->CreatePipeline(pipelineDesc);
        step.Set = mRHI->CreateDescriptorSet(step.Pipeline, DescriptorSetSlot::ZERO, DescriptorUpdateFrequency::DYNAMIC, debugName);
    }

    void SMAAPass::CreateResources(FrameBlackboard& blackBoard)
    {
        SURGE_PROFILE_FUNC("SMAAPass::CreateResources");
        SG_ASSERT(!mCreated, "[SMAAPass] Resources created twice");

        // The edges pass discards every pixel without an edge, the other two write all of them
        CreateStep(mEdges, "SMAAEdges.glsl", ImageFormat::R8G8_UNORM, LoadOp::CLEAR, "SMAAEdges");
        CreateStep(mWeights, "SMAAWeights.glsl", ImageFormat::RGBA8_UNORM, LoadOp::DONT_CARE, "SMAAWeights");
        CreateStep(mBlend, "SMAABlend.glsl", ImageFormat::B10G11R11_UFLOAT_PACK32, LoadOp::DONT_CARE, "AntiAliasedColor"); // Like the main color

        static_assert(sizeof(areaTexBytes) == AREATEX_SIZE && sizeof(searchTexBytes) == SEARCHTEX_SIZE, "The SMAA tables don't match their size");
        ImageDesc tableDesc = {};
        tableDesc.Width = AREATEX_WIDTH;
        tableDesc.Height = AREATEX_HEIGHT;
        tableDesc.Format = ImageFormat::R8G8_UNORM;
        tableDesc.Usage = ImageUsage::SAMPLED | ImageUsage::TRANSFER_DST;
        tableDesc.InitialData = areaTexBytes;
        tableDesc.DataSize = AREATEX_SIZE;
        tableDesc.DebugName = "SMAAAreaTexture";
        mAreaTexture = mRHI->CreateImage(tableDesc);

        tableDesc.Width = SEARCHTEX_WIDTH;
        tableDesc.Height = SEARCHTEX_HEIGHT;
        tableDesc.Format = ImageFormat::R8_UNORM;
        tableDesc.InitialData = searchTexBytes;
        tableDesc.DataSize = SEARCHTEX_SIZE;
        tableDesc.DebugName = "SMAASearchTexture";
        mSearchTexture = mRHI->CreateImage(tableDesc);

        for(Uint& version : mWrittenVersion)
            version = UINT32_MAX; // Written on the slot's first frame
        mCreated = true;
        blackBoard.Resources.Set(GraphImage::ANTI_ALIASED_COLOR, mBlend.Target);
    }

    void SMAAPass::UpdateDescriptors(const FrameContext& ctx, const GraphResources& resources)
    {
        const Uint frame = ctx.FrameIndex;
        if(mWrittenVersion[frame] == resources.Version)
            return;

        const auto texture = [](Uint binding, ImageHandle image, SamplerHandle sampler)
        {
            DescriptorWrite write = {};
            write.Binding = binding;
            write.Type = DescriptorType::TEXTURE;
            write.Texture = image;
            write.Sampler = sampler;
            return write;
        };

        const ImageHandle sceneColor = resources.Get(GraphImage::MAIN_COLOR);
        const std::array edges = { texture(0, sceneColor, resources.PointClampSampler) };
        const std::array weights = { texture(0, mEdges.Target, resources.LinearClampSampler), // Bilinear: one fetch tells 4 edges apart
                                     texture(1, mAreaTexture, resources.LinearClampSampler), texture(2, mSearchTexture, resources.PointClampSampler) };
        const std::array blend = { texture(0, sceneColor, resources.PointClampSampler), texture(1, mWeights.Target, resources.PointClampSampler) };
        mRHI->UpdateDescriptorSet(mEdges.Set, edges.data(), static_cast<Uint>(edges.size()), frame);
        mRHI->UpdateDescriptorSet(mWeights.Set, weights.data(), static_cast<Uint>(weights.size()), frame);
        mRHI->UpdateDescriptorSet(mBlend.Set, blend.data(), static_cast<Uint>(blend.size()), frame);
        mWrittenVersion[frame] = resources.Version;
    }

    void SMAAPass::Prepare(const FrameContext& ctx, FrameBlackboard& blackBoard)
    {
        // A frame without 3D geometry has no edges worth it: 2D and UI only scenes keep their exact pixels. GeometryPass prepared before
        blackBoard.HasAntiAliasedColor = blackBoard.Settings.AntiAliasing.Mode == AntiAliasingMode::SMAA && blackBoard.HasSceneGeometry;
        if(!blackBoard.HasAntiAliasedColor)
            return;

        if(!mCreated)
            CreateResources(blackBoard);
        UpdateDescriptors(ctx, blackBoard.Resources);
    }

    void SMAAPass::RecordStep(const FrameContext& ctx, const char* label, const Step& step, const PushConstants& constants)
    {
        mRHI->CmdBeginDebugLabel(ctx, label);
        mRHI->CmdBeginRenderPass(ctx, step.Framebuffer);
        mRHI->CmdBindPipeline(ctx, step.Pipeline);
        mRHI->CmdBindDescriptorSet(ctx, step.Pipeline, step.Set, DescriptorSetSlot::ZERO);
        mRHI->CmdPushConstants(ctx, step.Pipeline, ShaderType::VERTEX | ShaderType::FRAGMENT, 0, sizeof(PushConstants), &constants);
        mRHI->CmdDraw(ctx, 3, 1, 0, 0);
        mRHI->CmdEndRenderPass(ctx, step.Framebuffer);
        mRHI->CmdEndDebugLabel(ctx);
    }

    void SMAAPass::Execute(const FrameContext& ctx, const FrameBlackboard& blackBoard)
    {
        SURGE_PROFILE_FUNC("SMAAPass::Execute");
        SG_ASSERT(mCreated, "[SMAAPass] Execute without its images, Prepare didn't run");

        // Only PostProcessPBR.glsl applies an exposure
        const bool fullPBR = ResolveShadingModel(blackBoard.Settings.Lighting.Shading) == ShadingModel::FULL_PBR;
        PushConstants constants = {};
        constants.Metrics = glm::vec4(1.0f / glm::vec2(mSize), glm::vec2(mSize));
        constants.EdgeThreshold = glm::clamp(blackBoard.Settings.AntiAliasing.EdgeThreshold, AntiAliasingSettings::MIN_EDGE_THRESHOLD, AntiAliasingSettings::MAX_EDGE_THRESHOLD);
        constants.Exposure = fullPBR ? std::exp2(blackBoard.Settings.PostProcess.Exposure) : 1.0f;

        RecordStep(ctx, "Edges", mEdges, constants);
        mRHI->CmdTransitionImageLayout(ctx, mEdges.Target, ImageUsage::SAMPLED);
        RecordStep(ctx, "Weights", mWeights, constants);
        mRHI->CmdTransitionImageLayout(ctx, mWeights.Target, ImageUsage::SAMPLED);
        RecordStep(ctx, "Blend", mBlend, constants); // Left as an attachment: the graph transitions it for PostProcess
    }

    void SMAAPass::Resize(Uint width, Uint height, FrameBlackboard& blackBoard)
    {
        const glm::uvec2 size = blackBoard.GetSceneSize(width, height);
        if(size == mSize)
            return;

        mSize = size;
        if(!mCreated)
            return;

        for(const Step* step : { &mEdges, &mWeights, &mBlend })
            mRHI->ResizeFramebuffer(step->Framebuffer, mSize.x, mSize.y); // With its image
        blackBoard.Resources.MarkChanged();
    }

    void SMAAPass::RenderStatsViaImGui(FrameBlackboard& blackBoard)
    {
        if(blackBoard.Settings.AntiAliasing.Mode != AntiAliasingMode::SMAA)
            return;

        ImGui::SeparatorText("Anti-Aliasing (SMAA)");
        if(!blackBoard.HasAntiAliasedColor)
            ImGui::TextDisabled("Skipped: no 3D geometry this frame");
        if(!mCreated)
            return;
        constexpr double bytesPerPixel = 2.0 + 4.0 + 4.0; // Edges, weights, the anti-aliased color
        ImGui::Text("Resolution: %u x %u (%.1f MB)", mSize.x, mSize.y, static_cast<double>(mSize.x) * mSize.y * bytesPerPixel / (1024.0 * 1024.0));
    }

    void SMAAPass::Shutdown(FrameBlackboard& blackBoard)
    {
        if(!mCreated)
            return;

        for(const Step* step : { &mEdges, &mWeights, &mBlend })
        {
            mRHI->DestroyDescriptorSet(step->Set);
            mRHI->DestroyPipeline(step->Pipeline);
            mRHI->DestroyFramebuffer(step->Framebuffer);
            mRHI->DestroyImage(step->Target);
        }
        mRHI->DestroyImage(mAreaTexture);
        mRHI->DestroyImage(mSearchTexture);
        blackBoard.Resources.Set(GraphImage::ANTI_ALIASED_COLOR, ImageHandle::Invalid());
        mCreated = false;
    }
}
#endif
