// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Surge/Graphics/Renderer/EnvironmentMap.hpp"
#include "Surge/Core/Profiler.hpp"
#include "Surge/Graphics/RHI/RHI.hpp"
#include "Surge/Graphics/Shader/ShaderManager.hpp"
#include <format>

namespace Surge
{
    namespace
    {
        // Mirrors the push_constant block of EnvironmentCapture.glsl
        struct CapturePushConstants
        {
            glm::vec3 CloudLightDirection;
            float CloudCoverage;
            glm::vec3 SkyAmbient;
            float Exposure;
            glm::vec3 HorizonAmbient;
            int Face;
            glm::vec3 GroundAmbient;
            int Mode;
            glm::vec3 CloudColor;
            float CloudDensity;
            glm::vec2 CloudWind;
            float CloudScale;
            int CloudSteps;
        };
        static_assert(sizeof(CapturePushConstants) == 96, "CapturePushConstants must match EnvironmentCapture.glsl");

        // Mirrors the push_constant block of EnvironmentFilter.glsl
        struct FilterPushConstants
        {
            int Face;
            int Mode;
            float Roughness;
            float SourceSize;
            float SourceMaxLod;
            int SampleCount;
        };
        static_assert(sizeof(FilterPushConstants) == 24, "FilterPushConstants must match EnvironmentFilter.glsl");

        constexpr int CAPTURE_MODE_SKY = 0;
        constexpr int CAPTURE_MODE_AMBIENT_COLORS = 1;
        constexpr int FILTER_MODE_SPECULAR = 0;
        constexpr int FILTER_MODE_IRRADIANCE = 1;
        constexpr int CAPTURE_CLOUD_STEPS = 3; // Parallax slices, the map is too blurry for more
        constexpr Uint FACE_COUNT = 6;

        // Power of two inside the supported range
        Uint ClampResolution(Uint resolution)
        {
            const Uint clamped = glm::clamp(resolution, ReflectionSettings::MIN_RESOLUTION, ReflectionSettings::MAX_RESOLUTION);
            Uint size = ReflectionSettings::MIN_RESOLUTION;
            while(size * 2 <= clamped)
                size *= 2;
            return size;
        }

        bool UsesSky(const Environnment& env) { return env.HasEnvironment && env.ShowSky; }

        void HashBytes(uint64_t& hash, const void* data, size_t size)
        {
            const Byte* bytes = static_cast<const Byte*>(data);
            for(size_t i = 0; i < size; i++)
            {
                hash ^= bytes[i];
                hash *= 1099511628211ull; // FNV-1a
            }
        }
    } // namespace

    void EnvironmentMap::Initialize(GraphicsRHI* rhi, const ShaderManager& shaders, Uint resolution, const String& debugName)
    {
        SURGE_PROFILE_FUNC("EnvironmentMap::Initialize");
        mRHI = rhi;
        mDebugName = debugName;

        SamplerDesc samplerDesc = {};
        samplerDesc.Min = FilterMode::LINEAR;
        samplerDesc.Mag = FilterMode::LINEAR;
        samplerDesc.Mip = MipmapMode::LINEAR;
        samplerDesc.WrapU = WrapMode::CLAMP;
        samplerDesc.WrapV = WrapMode::CLAMP;
        samplerDesc.DebugName = debugName + " Sampler";
        mSampler = mRHI->CreateSampler(samplerDesc);

        mSky.Initialize(mRHI, shaders, debugName);
        BuildTargets(ClampResolution(resolution));

        // Fullscreen triangles, every target of one format shares a render pass (DONT_CARE load, STORE), so one pipeline serves all of them
        PipelineDesc desc = {};
        desc.Shader_ = shaders.Get("EnvironmentCapture.glsl");
        desc.Raster.Cull = CullMode::NONE;
        desc.Depth.TestEnable = false;
        desc.Depth.WriteEnable = false;
        desc.Blend.Enable = false;
        desc.TargetFramebuffer = mSourceTargets[0];
        desc.DebugName = debugName + " Capture";
        mCapturePipeline = mRHI->CreatePipeline(desc);

        desc.Shader_ = shaders.Get("EnvironmentFilter.glsl");
        desc.TargetFramebuffer = mSlots[0].SpecularTargets[0];
        desc.DebugName = debugName + " Filter";
        mFilterPipeline = mRHI->CreatePipeline(desc);

        WriteCaptureSet();
        WriteFilterSet();
    }

    void EnvironmentMap::Shutdown()
    {
        DestroyTargets();
        mRHI->DestroyDescriptorSet(mCaptureSet);
        mSky.Shutdown();
        mRHI->DestroyPipeline(mCapturePipeline);
        mRHI->DestroyPipeline(mFilterPipeline);
        mRHI->DestroySampler(mSampler);
    }

    void EnvironmentMap::BuildTargets(Uint resolution)
    {
        mResolution = resolution;
        Uint sizeLog2 = 0;
        while((2u << sizeLog2) <= resolution)
            sizeLog2++;
        mSourceMips = sizeLog2 + 1;   // Down to 1x1, the filters read whatever level matches their sample footprint
        mSpecularMips = sizeLog2 - 1; // Down to 4x4 (roughness 1), smaller levels only add seams

        auto makeTarget = [this](ImageHandle image, Uint face, Uint mip, Uint size, const String& name) -> FramebufferHandle
        {
            FramebufferAttachment attachment = {};
            attachment.Handle = image;
            attachment.Load = LoadOp::DONT_CARE; // Every texel is overwritten
            attachment.Store = StoreOp::STORE;
            attachment.Layer = face;
            attachment.Mip = mip;

            FramebufferDesc fbDesc = {};
            fbDesc.ColorAttachments[0] = attachment;
            fbDesc.ColorAttachmentCount = 1;
            fbDesc.HasDepth = false;
            fbDesc.Width = size;
            fbDesc.Height = size;
            fbDesc.DebugName = name;
            return mRHI->CreateFramebuffer(fbDesc);
        };

        // RGBA16F: blittable on every Vulkan device (the mip chain is generated with blits), only sampled while a rebuild runs
        ImageDesc sourceDesc = {};
        sourceDesc.Width = resolution;
        sourceDesc.Height = resolution;
        sourceDesc.MipLevel = mSourceMips;
        sourceDesc.Layers = FACE_COUNT;
        sourceDesc.Cube = true;
        sourceDesc.Format = ImageFormat::R16G16B16A16_SFLOAT;
        sourceDesc.Usage = ImageUsage::SAMPLED | ImageUsage::COLOR_ATTACHMENT | ImageUsage::TRANSFER_DST;
        sourceDesc.Sampler = mSampler;
        sourceDesc.DebugName = mDebugName + " Source";
        mSource = mRHI->CreateImage(sourceDesc);
        for(Uint face = 0; face < FACE_COUNT; face++)
            mSourceTargets[face] = makeTarget(mSource, face, 0, resolution, std::format("{} Source [{}]", mDebugName, face));

        // R11G11B10: what the scene renders in, half the bandwidth of RGBA16F when every lit pixel samples them
        for(Uint s = 0; s < static_cast<Uint>(mSlots.size()); s++)
        {
            Slot& slot = mSlots[s];

            ImageDesc specularDesc = {};
            specularDesc.Width = resolution;
            specularDesc.Height = resolution;
            specularDesc.MipLevel = mSpecularMips;
            specularDesc.Layers = FACE_COUNT;
            specularDesc.Cube = true;
            specularDesc.Format = ImageFormat::B10G11R11_UFLOAT_PACK32;
            specularDesc.Usage = ImageUsage::SAMPLED | ImageUsage::COLOR_ATTACHMENT;
            specularDesc.Sampler = mSampler;
            specularDesc.DebugName = std::format("{} Specular [{}]", mDebugName, s);
            slot.Specular = mRHI->CreateImage(specularDesc);

            ImageDesc irradianceDesc = specularDesc;
            irradianceDesc.Width = IRRADIANCE_SIZE;
            irradianceDesc.Height = IRRADIANCE_SIZE;
            irradianceDesc.MipLevel = 1;
            irradianceDesc.DebugName = std::format("{} Irradiance [{}]", mDebugName, s);
            slot.Irradiance = mRHI->CreateImage(irradianceDesc);

            slot.SpecularTargets.clear();
            slot.SpecularTargets.reserve(FACE_COUNT * mSpecularMips);
            for(Uint face = 0; face < FACE_COUNT; face++)
            {
                for(Uint mip = 0; mip < mSpecularMips; mip++)
                    slot.SpecularTargets.push_back(makeTarget(slot.Specular, face, mip, glm::max(resolution >> mip, 1u), std::format("{} Specular [{}] Face {} Mip {}", mDebugName, s, face, mip)));
                slot.IrradianceTargets[face] = makeTarget(slot.Irradiance, face, 0, IRRADIANCE_SIZE, std::format("{} Irradiance [{}] Face {}", mDebugName, s, face));
            }
        }

        // New images: nothing baked, nothing in a sampled layout yet. The version tells the graphs to bind the new handles
        mFront = 0;
        mFrontValid = false;
        mFrontSampled = false;
        mBuilding = false;
        mStep = 0;
        mVersion++;
    }

    void EnvironmentMap::WriteCaptureSet()
    {
        mCaptureSet = mRHI->CreateDescriptorSet(mCapturePipeline, DescriptorSetSlot::ZERO, DescriptorUpdateFrequency::STATIC, "EnvironmentCapture [Set0]");
        DescriptorWrite writes[2] = {};
        writes[0].Binding = 0;
        writes[0].Type = DescriptorType::TEXTURE;
        writes[0].Texture = mSky.GetView();
        writes[0].Sampler = mSky.GetViewSampler();
        writes[1].Binding = 1;
        writes[1].Type = DescriptorType::TEXTURE;
        writes[1].Texture = mSky.GetNoise();
        writes[1].Sampler = mSky.GetNoiseSampler();
        mRHI->UpdateDescriptorSet(mCaptureSet, writes, 2, 0);
    }

    void EnvironmentMap::WriteFilterSet()
    {
        mFilterSet = mRHI->CreateDescriptorSet(mFilterPipeline, DescriptorSetSlot::ZERO, DescriptorUpdateFrequency::STATIC, "EnvironmentFilter [Set0]");
        DescriptorWrite write = {};
        write.Binding = 0;
        write.Type = DescriptorType::TEXTURE;
        write.Texture = mSource;
        write.Sampler = mSampler;
        mRHI->UpdateDescriptorSet(mFilterSet, &write, 1, 0);
    }

    void EnvironmentMap::DestroyTargets()
    {
        // Every Destroy* is deferred by the RHI until the in-flight frames retire
        if(!mFilterSet.IsNull())
            mRHI->DestroyDescriptorSet(mFilterSet);
        mFilterSet = DescriptorSetHandle::Invalid();

        for(FramebufferHandle target : mSourceTargets)
            mRHI->DestroyFramebuffer(target);
        mRHI->DestroyImage(mSource);

        for(Slot& slot : mSlots)
        {
            for(FramebufferHandle target : slot.SpecularTargets)
                mRHI->DestroyFramebuffer(target);
            for(FramebufferHandle target : slot.IrradianceTargets)
                mRHI->DestroyFramebuffer(target);
            mRHI->DestroyImage(slot.Specular);
            mRHI->DestroyImage(slot.Irradiance);
            slot.SpecularTargets.clear();
        }
    }

    uint64_t EnvironmentMap::HashInputs(const Environnment& env) const
    {
        // Only what the capture reads: the sun's disk/intensity and AmbientFromSky change the shading, not the maps. Nor does the wind:
        // clouds drifting by don't rebuild anything, the next rebuild takes them where they are
        uint64_t hash = 14695981039346656037ull;
        const bool sky = UsesSky(env);
        HashBytes(hash, &env.HasEnvironment, sizeof(bool));
        HashBytes(hash, &sky, sizeof(bool));
        HashBytes(hash, &env.GroundAmbient, sizeof(glm::vec3));
        if(sky)
        {
            // The LUT's sky, not the environment's: the capture reads the LUT, so it rebuilds when the LUT was baked again
            const Sky::ViewParams& params = mSky.GetBakedView();
            HashBytes(hash, &params, sizeof(params));
            HashBytes(hash, &env.Exposure, sizeof(float));
            HashBytes(hash, &env.Clouds, sizeof(bool));
            if(env.Clouds)
            {
                HashBytes(hash, &env.CloudCoverage, sizeof(float));
                HashBytes(hash, &env.CloudDensity, sizeof(float));
                HashBytes(hash, &env.CloudSize, sizeof(float));
            }
        }
        else
        {
            HashBytes(hash, &env.SkyAmbient, sizeof(glm::vec3));
            HashBytes(hash, &env.HorizonAmbient, sizeof(glm::vec3));
        }
        return hash;
    }

    void EnvironmentMap::Update(const FrameContext& ctx, const Environnment& env, const ReflectionSettings& settings)
    {
        SURGE_PROFILE_FUNC("EnvironmentMap::Update");
        mSky.Update(ctx, env); // SkyPass draws it, reflections or not
        mEnabled = settings.Enable;
        if(!settings.Enable)
        {
            // GeometryPass binds the front maps either way: they need a sampled layout even though the shader never reads them
            if(!mFrontSampled)
            {
                mRHI->CmdTransitionImageLayout(ctx, mSlots[mFront].Specular, ImageUsage::SAMPLED);
                mRHI->CmdTransitionImageLayout(ctx, mSlots[mFront].Irradiance, ImageUsage::SAMPLED);
                mFrontSampled = true;
            }
            return;
        }

        const Uint resolution = ClampResolution(settings.Resolution);
        if(resolution != mResolution)
        {
            DestroyTargets();
            BuildTargets(resolution);
            WriteFilterSet();
        }

        const uint64_t key = HashInputs(env);
        if(!mBuilding)
        {
            if(mFrontValid && key == mFrontKey)
                return;

            mBuilding = true;
            mStep = 0;
            mBuildKey = key;
        }

        // Nothing to show yet (first frame, new resolution) or no time slicing: the whole rebuild in this frame
        const Uint lastStep = (!mFrontValid || !settings.TimeSliced) ? TIME_SLICED_STEPS : mStep + 1;
        mRHI->CmdBeginGPUScope(ctx, "EnvironmentMap");
        for(; mStep < lastStep; mStep++)
            RunStep(ctx, mStep, env);
        mRHI->CmdEndGPUScope(ctx);

        if(mStep == TIME_SLICED_STEPS)
        {
            mFront ^= 1;
            mFrontValid = true;
            mFrontSampled = true;
            mFrontKey = mBuildKey;
            mBuilding = false;
            mVersion++;
            mRebuildCount++;
        }
    }

    void EnvironmentMap::RunStep(const FrameContext& ctx, Uint step, const Environnment& env)
    {
        // The RHI tracks one layout per image: the back maps go to COLOR_ATTACHMENT as a whole before any face/mip is drawn (render
        // passes leave the subresources they draw in it), and back to SAMPLED as a whole once every subresource was written
        Slot& back = mSlots[mFront ^ 1];
        mRHI->CmdBeginDebugLabel(ctx, step == 0 ? "Capture Sky" : (step <= FACE_COUNT ? "Filter Specular Face" : "Filter Irradiance"));
        if(step == 0)
        {
            mRHI->CmdTransitionImageLayout(ctx, back.Specular, ImageUsage::COLOR_ATTACHMENT);
            mRHI->CmdTransitionImageLayout(ctx, back.Irradiance, ImageUsage::COLOR_ATTACHMENT);
            Capture(ctx, env);
        }
        else if(step <= FACE_COUNT)
        {
            const Uint face = step - 1;
            for(Uint mip = 0; mip < mSpecularMips; mip++)
            {
                const float roughness = mSpecularMips > 1 ? static_cast<float>(mip) / static_cast<float>(mSpecularMips - 1) : 0.0f;
                Filter(ctx, back.SpecularTargets[face * mSpecularMips + mip], face, FILTER_MODE_SPECULAR, roughness, SPECULAR_SAMPLES);
            }
        }
        else
        {
            for(Uint face = 0; face < FACE_COUNT; face++)
                Filter(ctx, back.IrradianceTargets[face], face, FILTER_MODE_IRRADIANCE, 1.0f, IRRADIANCE_SAMPLES);

            mRHI->CmdTransitionImageLayout(ctx, back.Specular, ImageUsage::SAMPLED);
            mRHI->CmdTransitionImageLayout(ctx, back.Irradiance, ImageUsage::SAMPLED);
        }
        mRHI->CmdEndDebugLabel(ctx);
    }

    void EnvironmentMap::Capture(const FrameContext& ctx, const Environnment& env)
    {
        mRHI->CmdTransitionImageLayout(ctx, mSource, ImageUsage::COLOR_ATTACHMENT);

        // No environment: black, like the zero ambient the scene gets without one
        CapturePushConstants pc = {};
        pc.Mode = UsesSky(env) ? CAPTURE_MODE_SKY : CAPTURE_MODE_AMBIENT_COLORS;
        pc.Exposure = env.Exposure;
        if(env.Clouds)
        {
            const Sky::CloudLayer clouds = Sky::GetCloudLayer(env);
            pc.CloudLightDirection = clouds.LightDirection;
            pc.CloudCoverage = clouds.Coverage;
            pc.CloudColor = clouds.LightColor;
            pc.CloudDensity = clouds.Density;
            pc.CloudWind = clouds.Wind;
            pc.CloudScale = clouds.Scale;
            pc.CloudSteps = CAPTURE_CLOUD_STEPS;
        }
        if(env.HasEnvironment)
        {
            pc.SkyAmbient = env.SkyAmbient;
            pc.HorizonAmbient = env.HorizonAmbient;
            pc.GroundAmbient = UsesSky(env) ? Sky::GetGroundColor(env) : env.GroundAmbient;
        }
        else
        {
            pc.SkyAmbient = glm::vec3(0.0f);
            pc.HorizonAmbient = glm::vec3(0.0f);
            pc.GroundAmbient = glm::vec3(0.0f);
        }

        for(Uint face = 0; face < FACE_COUNT; face++)
        {
            pc.Face = static_cast<int>(face);
            mRHI->CmdBeginRenderPass(ctx, mSourceTargets[face]);
            mRHI->CmdBindPipeline(ctx, mCapturePipeline);
            mRHI->CmdBindDescriptorSet(ctx, mCapturePipeline, mCaptureSet, DescriptorSetSlot::ZERO);
            mRHI->CmdPushConstants(ctx, mCapturePipeline, ShaderType::VERTEX | ShaderType::FRAGMENT, 0, sizeof(pc), &pc);
            mRHI->CmdDraw(ctx, 3, 1, 0, 0);
            mRHI->CmdEndRenderPass(ctx, mSourceTargets[face]);
        }

        mRHI->CmdGenerateMipmaps(ctx, mSource); // Leaves it SAMPLED for the filter steps
    }

    void EnvironmentMap::Filter(const FrameContext& ctx, FramebufferHandle target, Uint face, int mode, float roughness, Uint sampleCount)
    {
        FilterPushConstants pc = {};
        pc.Face = static_cast<int>(face);
        pc.Mode = mode;
        pc.Roughness = roughness;
        pc.SourceSize = static_cast<float>(mResolution);
        pc.SourceMaxLod = static_cast<float>(mSourceMips - 1);
        pc.SampleCount = static_cast<int>(sampleCount);

        mRHI->CmdBeginRenderPass(ctx, target);
        mRHI->CmdBindPipeline(ctx, mFilterPipeline);
        mRHI->CmdBindDescriptorSet(ctx, mFilterPipeline, mFilterSet, DescriptorSetSlot::ZERO);
        mRHI->CmdPushConstants(ctx, mFilterPipeline, ShaderType::VERTEX | ShaderType::FRAGMENT, 0, sizeof(pc), &pc);
        mRHI->CmdDraw(ctx, 3, 1, 0, 0);
        mRHI->CmdEndRenderPass(ctx, target);
    }

    void EnvironmentMap::WriteTo(FrameBlackboard& blackBoard) const
    {
        const Slot& front = mSlots[mFront];
        blackBoard.Resources.EnvironmentMap = front.Specular;
        blackBoard.Resources.IrradianceMap = front.Irradiance;
        blackBoard.Resources.EnvironmentSampler = mSampler;
        mSky.WriteTo(blackBoard);
        blackBoard.Resources.EnvironmentMaxLod = static_cast<float>(mSpecularMips - 1);
        blackBoard.Resources.EnvironmentVersion = mVersion;
        blackBoard.Resources.HasEnvironmentMap = mEnabled && mFrontValid;
    }

} // namespace Surge
