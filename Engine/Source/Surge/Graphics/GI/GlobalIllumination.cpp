// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Surge/Graphics/GI/GlobalIllumination.hpp"
#include "Surge/Graphics/RHI/RHI.hpp"
#include "Surge/Graphics/RenderGraph/FrameBlackboard.hpp"
#include "Surge/Graphics/Shader/ShaderManager.hpp"
#include "Surge/Core/Profiler.hpp"
#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <array>
#include <cmath>

namespace Surge
{
    namespace
    {
        // DDGIVolume.glsli
        constexpr Uint IRRADIANCE_TILE = 8;
        constexpr Uint DISTANCE_TILE = 16;
        constexpr Uint MAX_RAYS = 256;
        constexpr Uint TRACE_GROUP_SIZE = 32; // local_size_x of DDGITrace.glsl
        constexpr Uint FIXED_RAYS = 32;       // DDGI_FIXED_RAYS: after a probe's turned rays, never turned, distance only (relocation)
        static_assert(FIXED_RAYS % TRACE_GROUP_SIZE == 0, "The fixed rays fill whole trace groups");

        constexpr float BACKFACE_SHARE_INSIDE = 0.25f; // More backface hits than this: the probe is inside geometry
        constexpr float MIN_FRONTFACE_DISTANCE = 0.25f; // In units of the smallest spacing: closer surfaces push a probe away
        constexpr float SELF_SHADOW_BIAS = 0.3f * 0.75f; // In units of the smallest spacing (RTXGI's default)
        constexpr float MAX_RAY_DISTANCE = 4.0f;        // In units of the volume's diagonal, at least 50 m
        constexpr float MIN_VOLUME_SIZE = 0.1f;
        constexpr float BOUNCE_RESIDUAL = 0.02f; // The share of the old bounce light left when a change's fast refresh ends

        // A lamp within these of the one the probes last reacted to is the same lamp: a torch's flicker is left to the still refresh
        constexpr float LAMP_POWER_TOLERANCE = 0.25f; // Of its light
        constexpr float LAMP_RANGE_TOLERANCE = 0.05f; // Of its range
        constexpr float LAMP_MOVE_TOLERANCE = 0.05f;  // Meters
        constexpr float LAMP_TURN_TOLERANCE = 0.999f; // Cosine, ~2.5 degrees

        // Integrated GPUs play with GI off (the Mobile preset on Windows), the rest scale up with dedicated memory: the closest cheap
        // proxy for its class that every vendor reports the same way
        constexpr std::array<GIQualityPreset, 5> PRESETS = { {
            { 2.0f, 0, 0, 0.0f, 0, 60 },                         // OFF
            { 2.0f, 4096, 96, 1.0f / 16.0f, 100'000, 60 },       // LOW: GTX 1650, RX 550
            { 1.5f, 8192, 128, 1.0f / 16.0f, 150'000, 30, 0.7f }, // MEDIUM: GTX 1660, RTX 2060, RX 5600
            { 1.0f, 16384, 192, 1.0f / 8.0f, 800'000, 20 },      // HIGH: RTX 3060, RX 6600
            { 0.75f, 32768, 256, 1.0f / 16.0f, 800'000, 20 },    // ULTRA: RTX 4070, RX 7800 XT and up. Finer, not faster to react
        } };

        float MinComponent(const glm::vec3& v) { return glm::min(v.x, glm::min(v.y, v.z)); }

        // How much of its old light a probe keeps per refresh, from how often it is refreshed: 5% is left after settleFrames,
        // later where minimum holds it back
        float GetHysteresis(float framesPerRefresh, float settleFrames, float minimum)
        {
            return glm::clamp(std::pow(0.05f, framesPerRefresh / settleFrames), minimum, 0.97f);
        }

        // Frames of fast refresh after a change: the light bouncing between the probes has to die down too. A refresh keeps the hysteresis
        // share of a probe's light and takes the rest from what its rays see, lit by last frame's probes times at most GIScene::MAX_ALBEDO:
        // a lamp turned off in a white room loses only ~20% of its glow per refresh. Ended after a fixed 120 frames, the rest faded at the
        // still rate and the room glowed on for tens of seconds
        Uint GetBounceSettleFrames(float hysteresis, float framesPerRefresh)
        {
            const float keptPerRefresh = hysteresis + (1.0f - hysteresis) * GIScene::MAX_ALBEDO;
            const float refreshes = std::log(BOUNCE_RESIDUAL) / std::log(keptPerRefresh);
            return static_cast<Uint>(std::ceil(refreshes * framesPerRefresh));
        }

        bool IsSameLamp(const Light& a, const Light& b)
        {
            const glm::vec3 move = glm::vec3(a.PositionType) - glm::vec3(b.PositionType);
            if(a.PositionType.w != b.PositionType.w || glm::dot(move, move) > LAMP_MOVE_TOLERANCE * LAMP_MOVE_TOLERANCE)
                return false;
            if(glm::abs(a.Radius - b.Radius) > LAMP_RANGE_TOLERANCE * glm::max(a.Radius, b.Radius) || a.Falloff != b.Falloff)
                return false;
            if(a.ConeOffset != b.ConeOffset || a.DirectionScale.w != b.DirectionScale.w)
                return false;
            if(a.PositionType.w == static_cast<float>(LightType::SPOT) && glm::dot(glm::vec3(a.DirectionScale), glm::vec3(b.DirectionScale)) < LAMP_TURN_TOLERANCE)
                return false;
            const glm::vec3 powerA = a.Color * a.Intensity;
            const glm::vec3 powerB = b.Color * b.Intensity;
            const glm::vec3 brightest = glm::max(powerA, powerB);
            const glm::vec3 change = glm::abs(powerA - powerB);
            return glm::max(change.x, glm::max(change.y, change.z)) <= LAMP_POWER_TOLERANCE * glm::max(brightest.x, glm::max(brightest.y, brightest.z));
        }

        // Matched by what they are, not by index: over MAX_LOCAL_LIGHTS the list is sorted by brightness, a flicker reorders it
        bool AreSameLamps(const Vector<Light>& lamps, const Vector<Light>& reference)
        {
            return lamps.size() == reference.size() && std::all_of(lamps.begin(), lamps.end(), [&](const Light& lamp) {
                       return std::any_of(reference.begin(), reference.end(), [&](const Light& other) { return IsSameLamp(lamp, other); });
                   });
        }
    }

    const GIQualityPreset& GlobalIllumination::GetPreset(GIQuality quality)
    {
        const size_t index = static_cast<size_t>(quality);
        return PRESETS[index < PRESETS.size() ? index : 0];
    }

    GIQuality GlobalIllumination::PickQuality(const RHIStats& stats)
    {
        if(!FULL_PBR_AVAILABLE || stats.IntegratedGPU)
            return GIQuality::OFF;
        if(stats.DedicatedMemoryMB < 4608)
            return GIQuality::LOW;
        if(stats.DedicatedMemoryMB < 8704)
            return GIQuality::MEDIUM;
        if(stats.DedicatedMemoryMB < 12800)
            return GIQuality::HIGH;
        return GIQuality::ULTRA;
    }

    void GlobalIllumination::Initialize(GraphicsRHI* rhi, const ShaderManager& shaders)
    {
        SURGE_PROFILE_FUNC("GlobalIllumination::Initialize");
        if constexpr(!FULL_PBR_AVAILABLE)
            return;

        mRHI = rhi;

        SamplerDesc samplerDesc = {};
        samplerDesc.Min = FilterMode::LINEAR;
        samplerDesc.Mag = FilterMode::LINEAR;
        samplerDesc.Mip = MipmapMode::NEAREST;
        samplerDesc.WrapU = WrapMode::CLAMP;
        samplerDesc.WrapV = WrapMode::CLAMP;
        samplerDesc.DebugName = "GI Sampler";
        mSampler = mRHI->CreateSampler(samplerDesc);

        BufferDesc uboDesc = {};
        uboDesc.Size = sizeof(DDGIVolumeUBO);
        uboDesc.Usage = BufferUsage::UNIFORM;
        uboDesc.HostVisible = true;
        uboDesc.InitialData = &mVolumeData; // Inactive (Spacing.w = 0)
        uboDesc.DebugName = "GI Disabled Volume";
        mDisabledUBO = mRHI->CreateBuffer(uboDesc);
        for(Uint i = 0; i < RHISettings::FRAMES_IN_FLIGHT; i++)
        {
            uboDesc.DebugName = "GI Volume";
            mVolumeUBOs[i] = mRHI->CreateBuffer(uboDesc);
        }

        const uint64_t zero = 0; // One RGBA16F texel
        ImageDesc placeholderDesc = {};
        placeholderDesc.Format = ImageFormat::R16G16B16A16_SFLOAT;
        placeholderDesc.Usage = ImageUsage::SAMPLED | ImageUsage::TRANSFER_DST;
        placeholderDesc.Sampler = mSampler;
        placeholderDesc.InitialData = &zero;
        placeholderDesc.DataSize = sizeof(zero);
        placeholderDesc.DebugName = "GI Placeholder";
        mPlaceholderImage = mRHI->CreateImage(placeholderDesc);

        if(mRHI->SupportsCompute())
        {
            ComputePipelineDesc pipelineDesc = {};
            pipelineDesc.Shader_ = shaders.Get("DDGITrace.glsl");
            pipelineDesc.DebugName = "DDGITrace";
            mTracePipeline = mRHI->CreateComputePipeline(pipelineDesc);
            pipelineDesc.Shader_ = shaders.Get("DDGIBlend.glsl");
            pipelineDesc.DebugName = "DDGIBlend";
            mBlendPipeline = mRHI->CreateComputePipeline(pipelineDesc);
            mTraceSet = mRHI->CreateDescriptorSet(mTracePipeline, DescriptorSetSlot::ZERO, DescriptorUpdateFrequency::DYNAMIC, "DDGITrace [Set0]");
            mBlendSet = mRHI->CreateDescriptorSet(mBlendPipeline, DescriptorSetSlot::ZERO, DescriptorUpdateFrequency::DYNAMIC, "DDGIBlend [Set0]");

            uboDesc.Size = sizeof(DDGIUpdateUBO);
            uboDesc.InitialData = nullptr;
            uboDesc.DebugName = "GI Update";
            for(BufferHandle& ubo : mUpdateUBOs)
                ubo = mRHI->CreateBuffer(uboDesc);

            BufferDesc lightDesc = {};
            lightDesc.Size = sizeof(Light) * MAX_LOCAL_LIGHTS;
            lightDesc.Usage = BufferUsage::STORAGE;
            lightDesc.HostVisible = true;
            lightDesc.DebugName = "GI Lights";
            for(BufferHandle& buffer : mLightBuffers)
                buffer = mRHI->CreateBuffer(lightDesc);
            mLocalLights.reserve(MAX_LOCAL_LIGHTS);
            mReferenceLights.reserve(MAX_LOCAL_LIGHTS);
            mScene.Initialize(mRHI);
        }
        mStats.Quality = mQuality;
    }

    void GlobalIllumination::Shutdown()
    {
        if(!mRHI)
            return;
        ReleaseVolume();
        if(!mTracePipeline.IsNull())
        {
            mScene.Shutdown();
            mRHI->DestroyDescriptorSet(mTraceSet);
            mRHI->DestroyDescriptorSet(mBlendSet);
            mRHI->DestroyPipeline(mTracePipeline);
            mRHI->DestroyPipeline(mBlendPipeline);
            for(BufferHandle ubo : mUpdateUBOs)
                mRHI->DestroyBuffer(ubo);
            for(BufferHandle buffer : mLightBuffers)
                mRHI->DestroyBuffer(buffer);
        }
        for(BufferHandle ubo : mVolumeUBOs)
            mRHI->DestroyBuffer(ubo);
        mRHI->DestroyBuffer(mDisabledUBO);
        mRHI->DestroyImage(mPlaceholderImage);
        mRHI->DestroySampler(mSampler);
    }

    GlobalIllumination::Layout GlobalIllumination::ComputeLayout(const glm::vec3& size, const GIQualityPreset& preset)
    {
        SG_ASSERT(preset.MaxProbes >= 8, "[GI] A volume needs at least 2 probes per axis");
        const glm::vec3 box = glm::max(size, glm::vec3(MIN_VOLUME_SIZE));
        float spacing = preset.Spacing;
        Layout layout;
        for(int attempt = 0; attempt < 64; attempt++)
        {
            layout.Counts = glm::max(glm::uvec3(glm::ceil(box / spacing)) + 1u, glm::uvec3(2u));
            const uint64_t total = static_cast<uint64_t>(layout.Counts.x) * layout.Counts.y * layout.Counts.z;
            if(total <= preset.MaxProbes)
                break;
            spacing *= std::cbrt(static_cast<float>(total) / static_cast<float>(preset.MaxProbes)) * 1.01f; // A big volume gets sparser probes
        }
        layout.ProbeCount = layout.Counts.x * layout.Counts.y * layout.Counts.z;
        SG_ASSERT(layout.ProbeCount <= preset.MaxProbes, "[GI] The probe grid outgrew its preset");
        layout.Spacing = box / glm::vec3(layout.Counts - 1u); // The grid spans the box exactly
        layout.TilesPerRow = static_cast<Uint>(std::ceil(std::sqrt(static_cast<double>(layout.ProbeCount))));
        layout.Rows = (layout.ProbeCount + layout.TilesPerRow - 1) / layout.TilesPerRow;
        return layout;
    }

    void GlobalIllumination::CreateVolume(const Layout& layout, Uint raysPerProbe, Uint maxProbesPerFrame)
    {
        ImageDesc desc = {};
        desc.Format = ImageFormat::R16G16B16A16_SFLOAT;
        desc.Usage = ImageUsage::SAMPLED | ImageUsage::STORAGE;
        desc.Sampler = mSampler;
        if(!(layout.TilesPerRow == mLayout.TilesPerRow && layout.Rows == mLayout.Rows && !mIrradiance.IsNull()))
        {
            // Never read before a probe's first blend writes its whole tile (DDGIGetIrradiance skips new probes): no clear needed
            if(!mIrradiance.IsNull())
                mRHI->DestroyImage(mIrradiance);
            if(!mDistance.IsNull())
                mRHI->DestroyImage(mDistance);
            desc.Width = layout.TilesPerRow * IRRADIANCE_TILE;
            desc.Height = layout.Rows * IRRADIANCE_TILE;
            desc.DebugName = "GI Irradiance Atlas";
            mIrradiance = mRHI->CreateImage(desc);
            desc.Width = layout.TilesPerRow * DISTANCE_TILE;
            desc.Height = layout.Rows * DISTANCE_TILE;
            desc.DebugName = "GI Distance Atlas";
            mDistance = mRHI->CreateImage(desc);
        }
        if(raysPerProbe != mRaysPerProbe || maxProbesPerFrame != mMaxProbesPerFrame || mRays.IsNull())
        {
            if(!mRays.IsNull())
                mRHI->DestroyImage(mRays);
            desc.Width = raysPerProbe + FIXED_RAYS;
            desc.Height = maxProbesPerFrame;
            desc.DebugName = "GI Rays";
            mRays = mRHI->CreateImage(desc);
        }
        mLayout = layout;
        mRaysPerProbe = raysPerProbe;
        mMaxProbesPerFrame = maxProbesPerFrame;
        ResetProbes();
    }

    void GlobalIllumination::ResetProbes()
    {
        if(!mProbeData.IsNull())
            mRHI->DestroyImage(mProbeData);

        // Zero: no offset, state 0 (new). Uploaded with the image, it starts in the sampled layout
        Vector<uint64_t> zeros(static_cast<size_t>(mLayout.TilesPerRow) * mLayout.Rows, 0);
        ImageDesc desc = {};
        desc.Width = mLayout.TilesPerRow;
        desc.Height = mLayout.Rows;
        desc.Format = ImageFormat::R16G16B16A16_SFLOAT;
        desc.Usage = ImageUsage::SAMPLED | ImageUsage::STORAGE | ImageUsage::TRANSFER_DST;
        desc.Sampler = mSampler;
        desc.InitialData = zeros.data();
        desc.DataSize = static_cast<Uint>(zeros.size() * sizeof(uint64_t));
        desc.DebugName = "GI Probe Data";
        mProbeData = mRHI->CreateImage(desc);

        mFirstProbe = 0;
        mVersion++;
    }

    void GlobalIllumination::ReleaseVolume()
    {
        for(ImageHandle* image : { &mIrradiance, &mDistance, &mProbeData, &mRays })
        {
            if(!image->IsNull())
                mRHI->DestroyImage(*image);
            *image = ImageHandle::Invalid();
        }
        if(mActive && !mTracePipeline.IsNull())
            mScene.Clear(); // A level without GI keeps no BVHs around
        mLayout = {};
        mRaysPerProbe = 0;
        mMaxProbesPerFrame = 0;
        mVolumeQuality = GIQuality::OFF;
        mActive = false;
        mVersion++;
    }

    GlobalIllumination::LightState GlobalIllumination::ReadLights(const FrameBlackboard& blackBoard) const
    {
        LightState state;
        for(const LightSubmitCmd& light : blackBoard.Submissions.LightList)
        {
            // The first directional light is the sun, as GeometryPass sorts it to Lights[0]
            if(light.GPULight.PositionType.w != 0.0f)
                continue;
            const glm::vec3 travel = glm::vec3(light.GPULight.PositionType);
            if(glm::dot(travel, travel) < 1e-12f)
                continue;
            state.SunDirection = -glm::normalize(travel);
            state.SunColor = light.GPULight.Color * glm::max(light.GPULight.Intensity, 0.0f);
            break;
        }

        // The sky's light like GeometryPass picks it: the environment map's sky, or the three ambient colors
        const Environnment& env = blackBoard.Submissions.Env;
        const bool hasMap = blackBoard.Resources.HasEnvironmentMap;
        if(env.HasEnvironment)
        {
            state.SkyAmbient = env.SkyAmbient;
            state.HorizonAmbient = env.HorizonAmbient;
            state.GroundAmbient = env.GroundAmbient;
        }
        state.SkyLight = hasMap && env.HasEnvironment && env.ShowSky && env.AmbientFromSky ? glm::max(env.SkyLightIntensity, 0.0f) : -1.0f;
        state.EnvironmentVersion = state.SkyLight >= 0.0f ? blackBoard.Resources.EnvironmentVersion : 0;
        return state;
    }

    uint64_t GlobalIllumination::GatherLocalLights(const FrameBlackboard& blackBoard, const glm::vec3& boxMin, const glm::vec3& boxMax)
    {
        // Point + spot lights with AffectsGI whose range reaches the volume. Over the cap, the brightest over the largest area win (intensity x range^2)
        mLightOrder.clear();
        const Vector<LightSubmitCmd>& list = blackBoard.Submissions.LightList;
        for(Uint i = 0; i < static_cast<Uint>(list.size()); i++)
        {
            const Light& light = list[i].GPULight;
            if(!list[i].AffectsGI || light.PositionType.w == static_cast<float>(LightType::DIRECTIONAL) || light.Radius <= 0.0f || light.Intensity <= 0.0f)
                continue;
            const glm::vec4 sphere = GetLightBoundingSphere(light);
            const glm::vec3 offset = glm::clamp(glm::vec3(sphere), boxMin, boxMax) - glm::vec3(sphere);
            if(glm::dot(offset, offset) > sphere.w * sphere.w)
                continue;
            const float luminance = glm::dot(light.Color, glm::vec3(0.2126f, 0.7152f, 0.0722f));
            mLightOrder.emplace_back(luminance * light.Intensity * light.Radius * light.Radius, i);
        }
        const size_t count = std::min<size_t>(mLightOrder.size(), MAX_LOCAL_LIGHTS);
        if(mLightOrder.size() > count)
        {
            std::partial_sort(mLightOrder.begin(), mLightOrder.begin() + static_cast<std::ptrdiff_t>(count), mLightOrder.end(),
                              [](const std::pair<float, Uint>& a, const std::pair<float, Uint>& b) { return a.first > b.first || (a.first == b.first && a.second < b.second); });
        }

        mLocalLights.clear();
        uint64_t hash = 14695981039346656037ull; // FNV-1a over what the rays see
        for(size_t i = 0; i < count; i++)
        {
            Light& light = mLocalLights.emplace_back(list[mLightOrder[i].second].GPULight);
            light.ShadowIndex = -1; // LocalShadowPass's, set later in the frame: the rays cast their own shadows
            const Byte* bytes = reinterpret_cast<const Byte*>(&light);
            for(size_t b = 0; b < sizeof(Light); b++)
                hash = (hash ^ bytes[b]) * 1099511628211ull;
        }
        return hash;
    }

    void GlobalIllumination::FillRotation(DDGIUpdateUBO& data)
    {
        // Uniform random rotation (Shoemake): a new ray pattern every frame, so a probe's updates cover the sphere between them
        std::uniform_real_distribution<float> uniform(0.0f, 1.0f);
        const float u1 = uniform(mRandom);
        const float u2 = uniform(mRandom) * glm::two_pi<float>();
        const float u3 = uniform(mRandom) * glm::two_pi<float>();
        const float a = std::sqrt(1.0f - u1);
        const float b = std::sqrt(u1);
        const glm::mat3 rotation = glm::mat3_cast(glm::quat(a * std::cos(u2), a * std::sin(u2), b * std::sin(u3), b * std::cos(u3)));
        for(int i = 0; i < 3; i++)
            data.RayRotation[i] = glm::vec4(rotation[i], 0.0f); // Columns as rows: the transpose of a random rotation is one too
    }

    void GlobalIllumination::Update(const FrameContext& ctx, const FrameBlackboard& blackBoard, Uint sceneMeshCount)
    {
        SURGE_PROFILE_FUNC("GlobalIllumination::Update");
        mFrame++;
        mStats.ProbesUpdated = 0;
        mStats.Quality = mQuality;

        const GIVolumeSubmit& volume = blackBoard.Submissions.GIVolume;
        const RenderSettings& settings = blackBoard.Settings;
        const bool fullPBR = ResolveShadingModel(settings.Lighting.Shading) == ShadingModel::FULL_PBR;
        const bool active = !mTracePipeline.IsNull() && mQuality != GIQuality::OFF && settings.GI.Enable && volume.Active && fullPBR;

        mVolumeData = {};
        mVolumeData.Debug.x = settings.GI.ShowIrradiance ? 1.0f : 0.0f;
        if(!active)
        {
            if(mActive || !mIrradiance.IsNull())
                ReleaseVolume();
            mStats = {};
            mStats.Quality = mQuality;
            mRHI->UploadBuffer(mVolumeUBOs[ctx.FrameIndex], &mVolumeData, static_cast<Uint>(sizeof(DDGIVolumeUBO)));
            return;
        }

        // The probe grid: a new layout, box or quality starts every probe over
        const GIQualityPreset& preset = GetPreset(mQuality);
        const Layout layout = ComputeLayout(volume.Size, preset);
        const glm::vec3 origin = volume.Center - glm::max(volume.Size, glm::vec3(MIN_VOLUME_SIZE)) * 0.5f;
        const Uint raysPerProbe = glm::clamp(preset.RaysPerProbe / TRACE_GROUP_SIZE * TRACE_GROUP_SIZE, TRACE_GROUP_SIZE, MAX_RAYS);
        const Uint budgetProbes = glm::max(preset.RayBudget / raysPerProbe, 1u);
        const Uint maxProbesPerFrame = glm::min(budgetProbes, layout.ProbeCount);
        const bool newVolume = !mActive || layout != mLayout || mQuality != mVolumeQuality || glm::any(glm::greaterThan(glm::abs(origin - mOrigin), glm::vec3(1e-4f)));
        if(newVolume)
        {
            CreateVolume(layout, raysPerProbe, maxProbesPerFrame);
            mOrigin = origin;
            mVolumeQuality = mQuality;
            mActive = true;
        }
        // The preset's frame and probe counts are at 60 fps. Above it a frame refreshes fewer probes, so the rays per second, the settling
        // time in seconds and the noise stay the same: a higher frame rate costs no extra GI. Below it the budget per frame holds
        const auto now = std::chrono::steady_clock::now();
        if(mLastUpdate != std::chrono::steady_clock::time_point {})
        {
            const float framesPerTick = 1.0f / glm::max(std::chrono::duration<float>(now - mLastUpdate).count() * 60.0f, 1e-3f);
            mFrameRateScale = glm::mix(mFrameRateScale, glm::clamp(framesPerTick, 0.5f, 16.0f), 0.05f); // 30..960 fps, hitches smoothed out
        }
        mLastUpdate = now;
        const float changeSettleFrames = static_cast<float>(preset.SettleFrames) * mFrameRateScale;

        const auto probesThisFrame = [&](float probesAt60) {
            return glm::clamp(static_cast<Uint>(std::ceil(probesAt60 / glm::max(mFrameRateScale, 1.0f))), 1u, mMaxProbesPerFrame);
        };
        const Uint changingProbes = probesThisFrame(static_cast<float>(mMaxProbesPerFrame));
        const float changingFramesPerRefresh = static_cast<float>(layout.ProbeCount) / static_cast<float>(changingProbes);
        const float changingHysteresis = GetHysteresis(changingFramesPerRefresh, changeSettleFrames, preset.MinHysteresis);
        const Uint changeFrames = std::max(static_cast<Uint>(static_cast<float>(CHANGE_FRAMES) * mFrameRateScale), GetBounceSettleFrames(changingHysteresis, changingFramesPerRefresh));

        // What rays see: the scene's static meshes, the sun, the lamps reaching the volume, the sky. Any change refreshes probes at the
        // fast rate until its bounce light settled
        const glm::vec3 boxSize = glm::max(volume.Size, glm::vec3(MIN_VOLUME_SIZE));
        const glm::vec3 lightMargin = glm::vec3(2.0f * glm::max(layout.Spacing.x, glm::max(layout.Spacing.y, layout.Spacing.z))); // Walls just outside bounce in
        const bool sceneChanged = mScene.Update(ctx.FrameIndex, blackBoard.Submissions.MeshList, sceneMeshCount);
        const LightState lights = ReadLights(blackBoard);
        const uint64_t lampHash = GatherLocalLights(blackBoard, origin - lightMargin, origin + boxSize + lightMargin);
        const bool lampsTouched = lampHash != mLampHash;
        // Lamps are compared with the ones of the last change, not of the last frame: a slow fade adds up and counts
        if(newVolume || sceneChanged || !(lights == mLights) || (lampsTouched && !AreSameLamps(mLocalLights, mReferenceLights)))
        {
            mChangeFrames = changeFrames;
            mReferenceLights = mLocalLights;
        }
        mLights = lights;
        mLampHash = lampHash;
        const bool changing = mChangeFrames > 0;
        if(mChangeFrames > 0)
            mChangeFrames--;
        mStillFrames = changing || lampsTouched ? 0u : mStillFrames + 1u; // A flicker costs no extra rays, but keeps the running mean below from freezing

        // The light settled long ago: more rays would only repeat it. The probes keep what they have until a change (or a flicker) resets this
        const bool paused = static_cast<float>(mStillFrames) > static_cast<float>(STILL_PAUSE_FRAMES) * mFrameRateScale;

        const Uint probeCount = changing ? changingProbes : probesThisFrame(static_cast<float>(layout.ProbeCount) * preset.StillFraction);

        // Hysteresis from how often one probe is refreshed: it keeps 5% of its old light after SettleFrames (changing) or 10 s (still)
        const float framesPerRefresh = static_cast<float>(layout.ProbeCount) / static_cast<float>(probeCount);
        const float settleFrames = changing ? changeSettleFrames : static_cast<float>(STILL_SETTLE_FRAMES) * mFrameRateScale;
        float hysteresis = GetHysteresis(framesPerRefresh, settleFrames, preset.MinHysteresis);
        if(!changing)
        {
            // Still: nothing the rays see changes, so every refresh is one more sample of the same light. A running mean over the refreshes
            // since the light settled (hysteresis 1 - 1/n, starting from the still rate) takes the noise down the longer it stays still: at a
            // fixed 0.92, bright spots few rays hit (the Bistro's lamps beside walls) made the probes boil. Any change is fast again at once
            const float refreshes = static_cast<float>(mStillFrames) / framesPerRefresh;
            hysteresis = glm::max(hysteresis, glm::min(1.0f - 1.0f / (1.0f / (1.0f - hysteresis) + refreshes), STILL_MAX_HYSTERESIS));
        }

        const float minSpacing = MinComponent(layout.Spacing);
        mVolumeData.Origin = glm::vec4(origin, glm::max(volume.Intensity, 0.0f));
        mVolumeData.Spacing = glm::vec4(layout.Spacing, 1.0f);
        mVolumeData.Counts = glm::uvec4(layout.Counts, layout.TilesPerRow);
        mVolumeData.BoxMin = glm::vec4(origin, glm::max(layout.Spacing.x, glm::max(layout.Spacing.y, layout.Spacing.z)));
        mVolumeData.BoxMax = glm::vec4(origin + boxSize, minSpacing * SELF_SHADOW_BIAS);
        mVolumeData.Atlas = glm::vec4(1.0f / static_cast<float>(layout.TilesPerRow * IRRADIANCE_TILE), 1.0f / static_cast<float>(layout.Rows * IRRADIANCE_TILE),
                                      1.0f / static_cast<float>(layout.TilesPerRow * DISTANCE_TILE), 1.0f / static_cast<float>(layout.Rows * DISTANCE_TILE));
        mRHI->UploadBuffer(mVolumeUBOs[ctx.FrameIndex], &mVolumeData, static_cast<Uint>(sizeof(DDGIVolumeUBO)));

        mStats.Active = true;
        mStats.ProbeCounts = layout.Counts;
        mStats.ProbeCount = layout.ProbeCount;
        mStats.ProbeSpacing = layout.Spacing;
        mStats.RaysPerProbe = raysPerProbe;
        mStats.ProbesUpdated = paused ? 0u : probeCount;
        mStats.Lights = static_cast<Uint>(mLocalLights.size());
        mStats.Changing = changing;
        mStats.Paused = paused;
        mStats.Hysteresis = hysteresis;
        mStats.Instances = mScene.GetInstanceCount();
        mStats.Meshes = mScene.GetMeshCount();
        mStats.Triangles = mScene.GetTriangleCount();
        mStats.EmissiveMaterials = mScene.GetEmissiveSlotCount();
        mStats.GPUBytes = mScene.GetGPUBytes() + (static_cast<uint64_t>(layout.TilesPerRow) * layout.Rows * (IRRADIANCE_TILE * IRRADIANCE_TILE + DISTANCE_TILE * DISTANCE_TILE + 1) +
                                                  static_cast<uint64_t>(raysPerProbe + FIXED_RAYS) * mMaxProbesPerFrame) * 8ull;

        if(paused)
            return; // The images stay sampled as they are

        DDGIUpdateUBO update = {};
        FillRotation(update);
        update.Sun = glm::vec4(lights.SunDirection, glm::max(glm::length(boxSize) * MAX_RAY_DISTANCE, 50.0f));
        update.SunColor = glm::vec4(lights.SunColor, glm::max(blackBoard.Resources.EnvironmentMaxLod * 0.5f, 0.0f)); // A blurred sky: fewer rays needed
        update.SkyAmbient = glm::vec4(lights.SkyAmbient, lights.SkyLight);
        update.HorizonAmbient = glm::vec4(lights.HorizonAmbient, hysteresis);
        update.GroundAmbient = glm::vec4(lights.GroundAmbient, 1.0f);
        update.Rays = glm::uvec4(raysPerProbe, mFirstProbe, probeCount, layout.ProbeCount);
        update.Params = glm::uvec4(mFrame, mScene.GetInstanceCount(), static_cast<Uint>(mLocalLights.size()), 0u);
        update.Relocation = glm::vec4(minSpacing * MIN_FRONTFACE_DISTANCE, BACKFACE_SHARE_INSIDE, 0.0f, 0.0f);
        mRHI->UploadBuffer(mUpdateUBOs[ctx.FrameIndex], &update, static_cast<Uint>(sizeof(DDGIUpdateUBO)));
        if(!mLocalLights.empty())
            mRHI->UploadBuffer(mLightBuffers[ctx.FrameIndex], mLocalLights.data(), static_cast<Uint>(sizeof(Light) * mLocalLights.size()));

        WriteSets(ctx, blackBoard);

        mRHI->CmdBeginGPUScope(ctx, "Global Illumination");
        {
            // Trace: the atlases are read (the next bounce), the rays written, the probe data read
            const std::array<ImageHandle, 2> atlases = { mIrradiance, mDistance };
            const std::array<ImageHandle, 2> traceTargets = { mProbeData, mRays };
            mRHI->CmdTransitionImageLayouts(ctx, atlases.data(), static_cast<Uint>(atlases.size()), ImageUsage::SAMPLED);
            mRHI->CmdTransitionImageLayouts(ctx, traceTargets.data(), static_cast<Uint>(traceTargets.size()), ImageUsage::STORAGE);
            mRHI->CmdBeginDebugLabel(ctx, "Trace");
            mRHI->CmdBindPipeline(ctx, mTracePipeline);
            mRHI->CmdBindDescriptorSet(ctx, mTracePipeline, mTraceSet, DescriptorSetSlot::ZERO);
            mRHI->CmdDispatch(ctx, (raysPerProbe + FIXED_RAYS) / TRACE_GROUP_SIZE, probeCount);
            mRHI->CmdEndDebugLabel(ctx);

            // Blend: the rays are read, the atlases + probe data written. The rays' barrier also orders the trace's probe data reads
            // before the blend's writes (compute -> compute)
            mRHI->CmdTransitionImageLayout(ctx, mRays, ImageUsage::SAMPLED);
            mRHI->CmdTransitionImageLayouts(ctx, atlases.data(), static_cast<Uint>(atlases.size()), ImageUsage::STORAGE);
            mRHI->CmdBeginDebugLabel(ctx, "Blend");
            mRHI->CmdBindPipeline(ctx, mBlendPipeline);
            mRHI->CmdBindDescriptorSet(ctx, mBlendPipeline, mBlendSet, DescriptorSetSlot::ZERO);
            mRHI->CmdDispatch(ctx, probeCount, 1);
            mRHI->CmdEndDebugLabel(ctx);

            // For the Full PBR fragments of every graph this frame
            const std::array<ImageHandle, 3> results = { mIrradiance, mDistance, mProbeData };
            mRHI->CmdTransitionImageLayouts(ctx, results.data(), static_cast<Uint>(results.size()), ImageUsage::SAMPLED);
        }
        mRHI->CmdEndGPUScope(ctx);
        mFirstProbe = (mFirstProbe + probeCount) % layout.ProbeCount;
    }

    void GlobalIllumination::WriteSets(const FrameContext& ctx, const FrameBlackboard& blackBoard)
    {
        const SetKey key = { mVersion, mScene.GetBufferVersion(), blackBoard.Resources.EnvironmentVersion };
        if(mSetKeys[ctx.FrameIndex] == key)
            return;
        mSetKeys[ctx.FrameIndex] = key;

        auto storageImage = [](Uint binding, ImageHandle image) {
            DescriptorWrite write = {};
            write.Binding = binding;
            write.Type = DescriptorType::STORAGE_TEXTURE;
            write.Texture = image;
            return write;
        };
        auto texture = [](Uint binding, ImageHandle image, SamplerHandle sampler) {
            DescriptorWrite write = {};
            write.Binding = binding;
            write.Type = DescriptorType::TEXTURE;
            write.Texture = image;
            write.Sampler = sampler;
            return write;
        };
        auto buffer = [](Uint binding, DescriptorType type, BufferHandle handle) {
            DescriptorWrite write = {};
            write.Binding = binding;
            write.Type = type;
            write.Buffer = handle;
            return write;
        };

        const Uint frame = ctx.FrameIndex;
        const std::array<DescriptorWrite, 14> traceWrites = {
            storageImage(0, mRays),
            storageImage(1, mProbeData),
            texture(2, mIrradiance, mSampler),
            texture(3, mDistance, mSampler),
            buffer(4, DescriptorType::UNIFORM_BUFFER, mVolumeUBOs[frame]),
            buffer(5, DescriptorType::UNIFORM_BUFFER, mUpdateUBOs[frame]),
            buffer(6, DescriptorType::STORAGE_BUFFER, mScene.GetNodeBuffer()),
            buffer(7, DescriptorType::STORAGE_BUFFER, mScene.GetTriangleBuffer()),
            buffer(8, DescriptorType::STORAGE_BUFFER, mScene.GetTLASBuffer(frame)),
            buffer(9, DescriptorType::STORAGE_BUFFER, mScene.GetInstanceBuffer(frame)),
            buffer(10, DescriptorType::STORAGE_BUFFER, mScene.GetMaterialBuffer(frame)),
            texture(11, blackBoard.Resources.EnvironmentMap, blackBoard.Resources.EnvironmentSampler),
            texture(12, blackBoard.Resources.IrradianceMap, blackBoard.Resources.EnvironmentSampler),
            buffer(13, DescriptorType::STORAGE_BUFFER, mLightBuffers[frame]),
        };
        mRHI->UpdateDescriptorSet(mTraceSet, traceWrites.data(), static_cast<Uint>(traceWrites.size()), frame);

        const std::array<DescriptorWrite, 6> blendWrites = {
            storageImage(0, mIrradiance),
            storageImage(1, mDistance),
            storageImage(2, mProbeData),
            texture(3, mRays, mSampler),
            buffer(4, DescriptorType::UNIFORM_BUFFER, mVolumeUBOs[frame]),
            buffer(5, DescriptorType::UNIFORM_BUFFER, mUpdateUBOs[frame]),
        };
        mRHI->UpdateDescriptorSet(mBlendSet, blendWrites.data(), static_cast<Uint>(blendWrites.size()), frame);
    }

    void GlobalIllumination::WriteTo(FrameBlackboard& blackBoard) const
    {
        GraphResources& resources = blackBoard.Resources;
        for(Uint i = 0; i < RHISettings::FRAMES_IN_FLIGHT; i++)
            resources.GIVolumeUBOs[i] = mVolumeUBOs[i];
        const bool active = mActive && !mIrradiance.IsNull();
        resources.GIIrradiance = active ? mIrradiance : mPlaceholderImage;
        resources.GIDistance = active ? mDistance : mPlaceholderImage;
        resources.GIProbeData = active ? mProbeData : mPlaceholderImage;
        resources.GISampler = mSampler;
        resources.GIVersion = mVersion;
        resources.GIProbeCount = active ? mLayout.ProbeCount : 0;
    }

    void GlobalIllumination::WriteDisabledTo(FrameBlackboard& blackBoard) const
    {
        GraphResources& resources = blackBoard.Resources;
        for(Uint i = 0; i < RHISettings::FRAMES_IN_FLIGHT; i++)
            resources.GIVolumeUBOs[i] = mDisabledUBO;
        resources.GIIrradiance = mPlaceholderImage;
        resources.GIDistance = mPlaceholderImage;
        resources.GIProbeData = mPlaceholderImage;
        resources.GISampler = mSampler;
        resources.GIVersion = 0; // mVersion starts at 1
        resources.GIProbeCount = 0;
    }
}
