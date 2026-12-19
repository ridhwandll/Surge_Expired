// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Surge/Graphics/Sky/SkyLut.hpp"
#include "Surge/Core/Profiler.hpp"
#include "Surge/Graphics/RHI/RHI.hpp"
#include "Surge/Graphics/RenderGraph/FrameBlackboard.hpp"
#include "Surge/Graphics/Shader/ShaderManager.hpp"
#include <bit>

namespace Surge
{
    void SkyLut::Initialize(GraphicsRHI* rhi, const ShaderManager& shaders, const String& debugName)
    {
        SURGE_PROFILE_FUNC("SkyLut::Initialize");
        mRHI = rhi;

        SamplerDesc samplerDesc = {};
        samplerDesc.WrapU = WrapMode::CLAMP;
        samplerDesc.WrapV = WrapMode::CLAMP;
        samplerDesc.DebugName = debugName + " Sky LUT Sampler";
        mLutSampler = mRHI->CreateSampler(samplerDesc);

        samplerDesc.WrapU = WrapMode::REPEAT;
        samplerDesc.DebugName = debugName + " Sky View Sampler";
        mViewSampler = mRHI->CreateSampler(samplerDesc);

        samplerDesc.WrapV = WrapMode::REPEAT;
        samplerDesc.DebugName = debugName + " Cloud Noise Sampler";
        mNoiseSampler = mRHI->CreateSampler(samplerDesc);

        // Half floats for the light, 8 bits for the noise: both are renderable and filterable on every Vulkan device
        constexpr ImageFormat LIGHT = ImageFormat::R16G16B16A16_SFLOAT;
        CreateTarget(mTransmittance, shaders, "SkyTransmittance.glsl", 256, 64, LIGHT, 1, debugName + " Sky Transmittance");
        CreateTarget(mMultiScattering, shaders, "SkyMultiScattering.glsl", 32, 32, LIGHT, 1, debugName + " Sky Multi Scattering");
        CreateTarget(mView, shaders, "SkyView.glsl", VIEW_WIDTH, VIEW_HEIGHT, LIGHT, 1, debugName + " Sky View");
        CreateTarget(mNoise, shaders, "CloudNoise.glsl", NOISE_SIZE, NOISE_SIZE, ImageFormat::RGBA8_UNORM, static_cast<Uint>(std::bit_width(NOISE_SIZE)), debugName + " Cloud Noise");

        // The handles never change, so the sets are written once
        DescriptorWrite writes[2] = {};
        writes[0].Binding = 0;
        writes[0].Type = DescriptorType::TEXTURE;
        writes[0].Texture = mTransmittance.Image;
        writes[0].Sampler = mLutSampler;
        writes[1].Binding = 1;
        writes[1].Type = DescriptorType::TEXTURE;
        writes[1].Texture = mMultiScattering.Image;
        writes[1].Sampler = mLutSampler;

        mMultiScattering.Set = mRHI->CreateDescriptorSet(mMultiScattering.Pipeline, DescriptorSetSlot::ZERO, DescriptorUpdateFrequency::STATIC, "SkyMultiScattering [Set0]");
        mRHI->UpdateDescriptorSet(mMultiScattering.Set, writes, 1, 0);
        mView.Set = mRHI->CreateDescriptorSet(mView.Pipeline, DescriptorSetSlot::ZERO, DescriptorUpdateFrequency::STATIC, "SkyView [Set0]");
        mRHI->UpdateDescriptorSet(mView.Set, writes, 2, 0);
    }

    void SkyLut::Shutdown()
    {
        DestroyTarget(mTransmittance);
        DestroyTarget(mMultiScattering);
        DestroyTarget(mView);
        DestroyTarget(mNoise);
        mRHI->DestroySampler(mLutSampler);
        mRHI->DestroySampler(mViewSampler);
        mRHI->DestroySampler(mNoiseSampler);
    }

    void SkyLut::CreateTarget(Target& target, const ShaderManager& shaders, const char* shader, Uint width, Uint height, ImageFormat format, Uint mips, const String& name)
    {
        ImageDesc imageDesc = {};
        imageDesc.Width = width;
        imageDesc.Height = height;
        imageDesc.MipLevel = mips;
        imageDesc.Format = format;
        imageDesc.Usage = ImageUsage::SAMPLED | ImageUsage::COLOR_ATTACHMENT;
        if(mips > 1)
            imageDesc.Usage = imageDesc.Usage | ImageUsage::TRANSFER_DST; // CmdGenerateMipmaps
        imageDesc.DebugName = name;
        target.Image = mRHI->CreateImage(imageDesc);

        FramebufferDesc framebufferDesc = {};
        framebufferDesc.ColorAttachments[0].Handle = target.Image;
        framebufferDesc.ColorAttachments[0].Load = LoadOp::DONT_CARE; // Every texel is overwritten
        framebufferDesc.ColorAttachments[0].Store = StoreOp::STORE;
        framebufferDesc.ColorAttachmentCount = 1;
        framebufferDesc.Width = width;
        framebufferDesc.Height = height;
        framebufferDesc.DebugName = name;
        target.Framebuffer = mRHI->CreateFramebuffer(framebufferDesc);

        PipelineDesc pipelineDesc = {};
        pipelineDesc.Shader_ = shaders.Get(shader);
        pipelineDesc.Raster.Cull = CullMode::NONE;
        pipelineDesc.Depth.TestEnable = false;
        pipelineDesc.Depth.WriteEnable = false;
        pipelineDesc.Blend.Enable = false;
        pipelineDesc.TargetFramebuffer = target.Framebuffer;
        pipelineDesc.DebugName = name;
        target.Pipeline = mRHI->CreatePipeline(pipelineDesc);
    }

    void SkyLut::DestroyTarget(Target& target)
    {
        if(!target.Set.IsNull())
            mRHI->DestroyDescriptorSet(target.Set);
        mRHI->DestroyPipeline(target.Pipeline);
        mRHI->DestroyFramebuffer(target.Framebuffer);
        mRHI->DestroyImage(target.Image);
        target = {};
    }

    void SkyLut::Draw(const FrameContext& ctx, const char* label, const Target& target, const void* pushConstants, Uint pushConstantSize)
    {
        mRHI->CmdBeginDebugLabel(ctx, label);
        mRHI->CmdTransitionImageLayout(ctx, target.Image, ImageUsage::COLOR_ATTACHMENT);
        mRHI->CmdBeginRenderPass(ctx, target.Framebuffer);
        mRHI->CmdBindPipeline(ctx, target.Pipeline);
        if(!target.Set.IsNull())
            mRHI->CmdBindDescriptorSet(ctx, target.Pipeline, target.Set, DescriptorSetSlot::ZERO);
        if(pushConstants)
            mRHI->CmdPushConstants(ctx, target.Pipeline, ShaderType::VERTEX | ShaderType::FRAGMENT, 0, pushConstantSize, pushConstants);
        mRHI->CmdDraw(ctx, 3, 1, 0, 0);
        mRHI->CmdEndRenderPass(ctx, target.Framebuffer);
        mRHI->CmdEndDebugLabel(ctx);
    }

    void SkyLut::Update(const FrameContext& ctx, const Environnment& env)
    {
        SURGE_PROFILE_FUNC("SkyLut::Update");
        if(!mSampled)
        {
            mRHI->CmdTransitionImageLayout(ctx, mView.Image, ImageUsage::SAMPLED);
            mRHI->CmdTransitionImageLayout(ctx, mNoise.Image, ImageUsage::SAMPLED);
            mSampled = true;
        }
        if(!env.HasEnvironment || !env.ShowSky)
            return;

        const Sky::ViewParams params = Sky::GetViewParams(env);
        const bool bakeView = !mViewBaked || !Sky::IsSameBake(mBakedView, params);
        const bool bakeNoise = !mNoiseBaked && (env.Clouds || Sky::GetNight(params.SunDirection) > 0.0f); // The moon and the milky way use it too
        if(bakeView || bakeNoise)
            Bake(ctx, params, bakeView, bakeNoise);

        if(!mHorizonBaked && env.HasFog() && env.FogColorFromSky)
        {
            mHorizon = Sky::GetHorizon(mBakedView);
            mHorizonBaked = true;
        }
    }

    void SkyLut::Bake(const FrameContext& ctx, const Sky::ViewParams& params, bool bakeView, bool bakeNoise)
    {
        mRHI->CmdBeginGPUScope(ctx, "SkyLut");
        if(bakeNoise)
        {
            Draw(ctx, "Cloud Noise", mNoise, nullptr, 0);
            mRHI->CmdGenerateMipmaps(ctx, mNoise.Image); // Leaves it SAMPLED
            mNoiseBaked = true;
        }

        if(bakeView && params.Haze != mBakedHaze)
        {
            Draw(ctx, "Transmittance", mTransmittance, &params.Haze, sizeof(params.Haze));
            mRHI->CmdTransitionImageLayout(ctx, mTransmittance.Image, ImageUsage::SAMPLED);
            Draw(ctx, "Multi Scattering", mMultiScattering, &params.Haze, sizeof(params.Haze));
            mRHI->CmdTransitionImageLayout(ctx, mMultiScattering.Image, ImageUsage::SAMPLED);
            mBakedHaze = params.Haze;
        }
        if(bakeView)
        {
            Draw(ctx, "Sky View", mView, &params, sizeof(params));
            mRHI->CmdTransitionImageLayout(ctx, mView.Image, ImageUsage::SAMPLED);
            mBakedView = params;
            mViewBaked = true;
            mHorizonBaked = false;
        }
        mRHI->CmdEndGPUScope(ctx);
    }

    void SkyLut::WriteTo(FrameBlackboard& blackBoard) const
    {
        blackBoard.Resources.SkyViewLut = mView.Image;
        blackBoard.Resources.CloudNoise = mNoise.Image;
        blackBoard.Resources.SkyViewSampler = mViewSampler;
        blackBoard.Resources.CloudNoiseSampler = mNoiseSampler;
        blackBoard.Resources.SkyHorizon = mHorizon;
    }

} // namespace Surge
