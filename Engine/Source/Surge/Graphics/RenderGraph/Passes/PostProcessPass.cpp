// Copyright (c) - SurgeTechnologies - All rights reserved
#include "PostProcessPass.hpp"
#include "Surge/Graphics/Renderer/Renderer.hpp"
#include <imgui.h>
#include <cmath>

namespace Surge
{
    // White balance: what a light of that temperature/tint looks white under, as a gain per cone response (LMS). The same scale as Unity's:
    // +-100 is about as far as a real camera goes
    static glm::mat3 GetWhiteBalance(float temperature, float tint)
    {
        const glm::vec3 D65_LMS = { 0.949237f, 1.03542f, 1.08728f };
        const glm::mat3 linearToLMS = { 0.390405f, 0.0708416f, 0.0231082f, 0.549941f, 0.963172f, 0.128021f, 0.00892632f, 0.00135775f, 0.936245f }; // Columns

        const float warm = temperature / 65.0f;
        const float x = 0.31271f - warm * (warm < 0.0f ? 0.1f : 0.05f);
        const float y = 2.87f * x - 3.0f * x * x - 0.27509507f + (tint / 65.0f) * 0.05f; // Daylight locus
        const float X = x / y;
        const float Z = (1.0f - x - y) / y;
        const glm::vec3 whiteLMS = { 0.7328f * X + 0.4296f - 0.1624f * Z, -0.7036f * X + 1.6975f + 0.0061f * Z, 0.0030f * X + 0.0136f + 0.9834f * Z };

        const glm::vec3 gain = D65_LMS / whiteLMS;
        return glm::inverse(linearToLMS) * glm::mat3(gain.x, 0.0f, 0.0f, 0.0f, gain.y, 0.0f, 0.0f, 0.0f, gain.z) * linearToLMS;
    }

    static glm::mat3 GetSaturation(float saturation)
    {
        const glm::vec3 LUMINANCE = { 0.2126f, 0.7152f, 0.0722f };
        const glm::vec3 grey = LUMINANCE * (1.0f - saturation);
        return glm::mat3(glm::vec3(grey.r), glm::vec3(grey.g), glm::vec3(grey.b)) + glm::mat3(saturation);
    }

    static ColorGradingUBO MakeGradingUBO(const ColorGradingSettings& settings)
    {
        ColorGradingUBO data;
        if(!settings.Enable)
            return data;

        const glm::mat3 filter = { settings.Filter.r, 0.0f, 0.0f, 0.0f, settings.Filter.g, 0.0f, 0.0f, 0.0f, settings.Filter.b };
        const glm::mat3 linear = GetSaturation(settings.Saturation) * filter * GetWhiteBalance(glm::clamp(settings.Temperature, -100.0f, 100.0f), glm::clamp(settings.Tint, -100.0f, 100.0f));
        data.LinearX = glm::vec4(linear[0], 1.0f);
        data.LinearY = glm::vec4(linear[1], std::max(settings.Contrast, 0.0f));
        data.LinearZ = glm::vec4(linear[2], 0.0f);
        data.Lift = glm::vec4(settings.Lift, 0.0f);
        data.InverseGamma = glm::vec4(1.0f / glm::max(settings.Gamma, glm::vec3(0.01f)), 0.0f);
        data.Gain = glm::vec4(settings.Gain, 0.0f);
        return data;
    }

    void PostProcessPass::Setup(GraphicsRHI* rhi, FrameBlackboard& blackBoard)
    {
        mRHI = rhi;

        PipelineDesc fsDesc = {};
        fsDesc.Shader_ = mContext.Shaders->Get("PostProcess.glsl");
        fsDesc.DebugName = "PostProcess";
        fsDesc.Raster.Topo = Topology::TRIANGLE_LIST;
        fsDesc.Raster.Polygon = PolygonMode::FILL;
        fsDesc.Raster.Cull = CullMode::NONE;
        fsDesc.Blend.Enable = false;
        fsDesc.Depth.TestEnable = false;
        fsDesc.Depth.WriteEnable = false;
        fsDesc.Stencil.Enable = false;

        // The Player's output is the swapchain: tonemap + post straight into it (the UI is drawn on top in the same render pass).
        // Saves a full-screen RGBA8 write + read and the separate present copy, the biggest bandwidth cost on tile based GPUs
        fsDesc.TargetSwapchain = mContext.OutputIsSwapchain;
        fsDesc.TargetFramebuffer = blackBoard.Resources.OutputFramebuffer; // The graph's, null with the swapchain

        mPipeline = rhi->CreatePipeline(fsDesc);
        if constexpr(FULL_PBR_AVAILABLE)
        {
            // Same inputs and push constants (one layout), so the descriptor set below binds with both
            fsDesc.Shader_ = mContext.Shaders->Get("PostProcessPBR.glsl");
            fsDesc.DebugName = "PostProcessPBR";
            mPBRPipeline = rhi->CreatePipeline(fsDesc);
        }
        mPostProcessDescriptorSet = mRHI->CreateDescriptorSet(mPipeline, DescriptorSetSlot::ZERO, DescriptorUpdateFrequency::DYNAMIC, "SceneInputs");

        const ColorGradingUBO neutral;
        BufferDesc gradingDesc = {};
        gradingDesc.Size = sizeof(ColorGradingUBO);
        gradingDesc.InitialData = &neutral;
        gradingDesc.Usage = BufferUsage::UNIFORM;
        gradingDesc.HostVisible = true;
        gradingDesc.DebugName = "ColorGradingUBO";
        for(Uint i = 0; i < RHISettings::FRAMES_IN_FLIGHT; i++)
        {
            mGradingUBOs[i] = mRHI->CreateBuffer(gradingDesc);

            std::array<DescriptorWrite, 2> writes;
            writes[0].Binding = 5; // The fog: it covers the AO behind it
            writes[0].Type = DescriptorType::UNIFORM_BUFFER;
            writes[0].Buffer = blackBoard.Resources.FrameUBOs[i];
            writes[1].Binding = 6;
            writes[1].Type = DescriptorType::UNIFORM_BUFFER;
            writes[1].Buffer = mGradingUBOs[i];
            mRHI->UpdateDescriptorSet(mPostProcessDescriptorSet, writes.data(), static_cast<Uint>(writes.size()), i);
            mWrittenVersion[i] = UINT32_MAX;
        }
    }

    GraphImageMask PostProcessPass::GetReads(const FrameBlackboard& blackBoard) const
    {
        // AO/Bloom images are bound either way (kept in the sampled layout), the depth only exists as a real image while something samples it
        return blackBoard.Settings.AO.Enable ? mReads : (mReads & ~ImageBit(GraphImage::MAIN_DEPTH));
    }

    void PostProcessPass::Prepare(const FrameContext& ctx, FrameBlackboard& blackBoard)
    {
        UploadGrading(ctx, blackBoard.Settings.ColorGrading);
        WriteImages(ctx, blackBoard);
        mGrainSeed++;
    }

    void PostProcessPass::UploadGrading(const FrameContext& ctx, const ColorGradingSettings& settings)
    {
        ColorGradingSettings& uploaded = mUploadedGrading[ctx.FrameIndex];
        if(uploaded == settings)
            return;

        const ColorGradingUBO data = MakeGradingUBO(settings);
        mRHI->UploadBuffer(mGradingUBOs[ctx.FrameIndex], &data, sizeof(ColorGradingUBO));
        uploaded = settings;
    }

    void PostProcessPass::WriteImages(const FrameContext& ctx, const FrameBlackboard& blackBoard)
    {
        const GraphResources& resources = blackBoard.Resources;
        const Uint frame = ctx.FrameIndex;
        const bool sampleDepth = blackBoard.Settings.AO.Enable && resources.IsSampleable(GraphImage::MAIN_DEPTH);
        const bool antiAliased = blackBoard.HasAntiAliasedColor;
        if(mWrittenVersion[frame] == resources.Version && mWrittenDepth[frame] == sampleDepth && mWrittenAntiAliased[frame] == antiAliased)
            return;

        std::array<DescriptorWrite, 5> writes;
        writes[0].Binding = 0;
        writes[0].Type = DescriptorType::TEXTURE;
        writes[0].Texture = resources.Get(antiAliased ? GraphImage::ANTI_ALIASED_COLOR : GraphImage::MAIN_COLOR); // Same size
        writes[0].Sampler = resources.LinearClampSampler; // Bilinear upscale when the scene renders below output resolution
        writes[1].Binding = 1;
        writes[1].Type = DescriptorType::TEXTURE;
        writes[1].Texture = sampleDepth ? resources.Get(GraphImage::MAIN_DEPTH) : resources.WhiteImage; // Only read by the AO upsample
        writes[1].Sampler = resources.DefaultSampler;
        writes[2].Binding = 2;
        writes[2].Type = DescriptorType::TEXTURE;
        writes[2].Texture = resources.Get(GraphImage::AO);
        writes[2].Sampler = resources.PointClampSampler; // Gathered for the bilateral upsample, clamp avoids wrapping at screen edges
        writes[3].Binding = 3;
        writes[3].Type = DescriptorType::TEXTURE;
        writes[3].Texture = resources.Get(GraphImage::AO_LINEAR_DEPTH);
        writes[3].Sampler = resources.PointClampSampler;
        writes[4].Binding = 4;
        writes[4].Type = DescriptorType::TEXTURE;
        writes[4].Texture = resources.Get(GraphImage::BLOOM);
        writes[4].Sampler = resources.LinearClampSampler;
        mRHI->UpdateDescriptorSet(mPostProcessDescriptorSet, writes.data(), static_cast<Uint>(writes.size()), frame);
        mWrittenVersion[frame] = resources.Version;
        mWrittenDepth[frame] = sampleDepth;
        mWrittenAntiAliased[frame] = antiAliased;
    }

    void PostProcessPass::Execute(const FrameContext& ctx, const FrameBlackboard& blackBoard)
    {
        const bool fullPBR = ResolveShadingModel(blackBoard.Settings.Lighting.Shading) == ShadingModel::FULL_PBR;
        const PipelineHandle pipeline = fullPBR ? mPBRPipeline : mPipeline;
        SG_ASSERT(!pipeline.IsNull(), "[PostProcessPass] The shading model's post process pipeline was not created");
        mRHI->CmdBindPipeline(ctx, pipeline);
        mRHI->CmdBindDescriptorSet(ctx, pipeline, mPostProcessDescriptorSet, DescriptorSetSlot::ZERO);

        // Same order as the push_constant block in PostProcessCommon.glsli: vec4s, then vec2s, then scalars, no padding on either side
        struct PostProcessPushConstants
        {
            glm::vec4 DepthParams; // x: P[2][2], y: P[3][2], z: 1 = perspective / 0 = orthographic, w: first person meshes are below this depth
            glm::vec4 BloomTint; // rgb: tint * intensity
            glm::vec2 ScreenResolution;
            Uint GrainSeed;
            float _pad0;
            glm::vec2 AOResolution;
            glm::vec2 BloomTexelSize;
            float VignetteIntensity;
            float VignetteSoftness;
            float Grain;
            int AOMode; // 0 = off, 1 = on, 2 = AO only (debug)
            int BloomMode; // 0 = off, 1 = bilinear, 2 = 9 tap tent
            int SurfaceRotation; // Quarter turns, GraphicsRHI::GetSurfaceRotation() when drawing into the swapchain
            float Exposure; // Linear multiplier, PostProcessPBR.glsl only
            int Tonemapper; // Tonemapper enum, PostProcessPBR.glsl only
        };
        static_assert(sizeof(PostProcessPushConstants) == 96, "PostProcessPushConstants must match the push_constant block in PostProcessCommon.glsli");
        PostProcessPushConstants pc = {};
        // Size of the scene image, it is smaller than the output with a render scale < 1
        const ImageDesc& sceneDesc = mRHI->GetDesc(blackBoard.Resources.Get(GraphImage::MAIN_COLOR));
        pc.ScreenResolution = glm::vec2(static_cast<float>(sceneDesc.Width), static_cast<float>(sceneDesc.Height));
        pc.VignetteIntensity = blackBoard.Settings.PostProcess.VignetteIntensity;
        pc.VignetteSoftness = blackBoard.Settings.PostProcess.VignetteSoftness;
        pc.Grain = blackBoard.Settings.PostProcess.Grain;
        pc.Exposure = std::exp2(blackBoard.Settings.PostProcess.Exposure); // Once here instead of per pixel
        pc.Tonemapper = static_cast<int>(blackBoard.Settings.PostProcess.Tonemap);
        pc.GrainSeed = mGrainSeed;

        const glm::mat4& proj = blackBoard.Camera.Projection;
        pc.DepthParams = glm::vec4(proj[2][2], proj[3][2], proj[2][3] != 0.0f ? 1.0f : 0.0f, blackBoard.GetFirstPersonDepth());
        const ImageDesc& aoDesc = mRHI->GetDesc(blackBoard.Resources.Get(GraphImage::AO));
        pc.AOResolution = glm::vec2(static_cast<float>(aoDesc.Width), static_cast<float>(aoDesc.Height));
        pc.AOMode = blackBoard.RunsAO() ? (blackBoard.Settings.PostProcess.ShowAOOnly ? 2 : 1) : 0;
        pc.SurfaceRotation = mContext.OutputIsSwapchain ? static_cast<int>(mRHI->GetSurfaceRotation()) : 0;

        const BloomSettings& bloom = blackBoard.Settings.Bloom;
        const ImageDesc& bloomDesc = mRHI->GetDesc(blackBoard.Resources.Get(GraphImage::BLOOM));
        pc.BloomTint = glm::vec4(bloom.Tint * bloom.Intensity, 0.0f);
        pc.BloomTexelSize = 1.0f / glm::vec2(static_cast<float>(bloomDesc.Width), static_cast<float>(bloomDesc.Height));
        pc.BloomMode = blackBoard.RunsBloom() ? (bloom.HighQualityComposite ? 2 : 1) : 0;
        mRHI->CmdPushConstants(ctx, pipeline, ShaderType::FRAGMENT | ShaderType::VERTEX, 0, sizeof(PostProcessPushConstants), &pc);
        mRHI->CmdDraw(ctx, 3, 1, 0, 0);
    }

    void PostProcessPass::Resize(Uint, Uint, FrameBlackboard&) {} // OUTPUT is the graph's

    void PostProcessPass::RenderStatsViaImGui(FrameBlackboard&) {}

    void PostProcessPass::Shutdown(FrameBlackboard&)
    {
        for(const BufferHandle buffer : mGradingUBOs)
            mRHI->DestroyBuffer(buffer);
        mRHI->DestroyDescriptorSet(mPostProcessDescriptorSet);
        mRHI->DestroyPipeline(mPipeline);
        if(!mPBRPipeline.IsNull())
            mRHI->DestroyPipeline(mPBRPipeline);
    }
}
