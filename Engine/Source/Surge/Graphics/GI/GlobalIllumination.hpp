// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Graphics/GI/GIScene.hpp"
#include "Surge/Graphics/RHI/RHIFrameContext.hpp"
#include "Surge/Graphics/RenderGraph/RenderSettings.hpp"
#include "Surge/Graphics/Renderer/Lights.hpp"
#include <chrono>
#include <random>

namespace Surge
{
    class ShaderManager;
    struct FrameBlackboard;
    struct RHIStats;

    // DDGIVolume.glsli's DDGI_VOLUME_MEMBERS (std140)
    struct DDGIVolumeUBO
    {
        glm::vec4 Origin = glm::vec4(0.0f);  // xyz: home of probe (0, 0, 0), w: Intensity
        glm::vec4 Spacing = glm::vec4(0.0f); // xyz, w: 1 = active
        glm::uvec4 Counts = glm::uvec4(1u);  // xyz: probes per axis, w: tiles per atlas row
        glm::vec4 BoxMin = glm::vec4(0.0f);  // xyz, w: fade distance outside the box
        glm::vec4 BoxMax = glm::vec4(0.0f);  // xyz, w: self shadow bias
        glm::vec4 Atlas = glm::vec4(1.0f);   // xy: 1 / irradiance atlas size, zw: 1 / distance atlas size
        glm::vec4 Debug = glm::vec4(0.0f);   // x: 1 = show the ambient light only
    };
    static_assert(sizeof(DDGIVolumeUBO) == 112 && sizeof(DDGIVolumeUBO) % 16 == 0, "'DDGIVolumeUBO' is mirrored by DDGIVolume.glsli (std140)");

    // DDGIVolume.glsli's DDGI_UPDATE_MEMBERS (std140)
    struct DDGIUpdateUBO
    {
        glm::vec4 RayRotation[3];
        glm::vec4 Sun;            // xyz: toward the sun, w: longest ray
        glm::vec4 SunColor;       // rgb: color x intensity, w: environment map mip for missed rays
        glm::vec4 SkyAmbient;     // rgb, w: >= 0 = misses read the environment map scaled by it, < 0 = the ambient colors
        glm::vec4 HorizonAmbient; // rgb, w: hysteresis
        glm::vec4 GroundAmbient;  // rgb, w: bounce
        glm::uvec4 Rays;          // x: rays per probe, y: first probe, z: probes this frame, w: probe count
        glm::uvec4 Params;        // x: frame, y: instance count, z: point/spot lights in the light buffer
        glm::vec4 Relocation;     // x: closest a surface may come to a probe, y: backface share of a probe inside geometry
    };
    static_assert(sizeof(DDGIUpdateUBO) == 176 && sizeof(DDGIUpdateUBO) % 16 == 0, "'DDGIUpdateUBO' is mirrored by DDGIVolume.glsli (std140)");

    // What a GIQuality spends. While the light is still, StillFraction of the probes is traced per frame; while it changes, as many as
    // RayBudget allows (a small volume: all of them). Everything per frame is at 60 fps: above it a frame traces less (the same rays and the
    // same reaction per second)
    struct GIQualityPreset
    {
        float Spacing = 2.0f;        // Meters between probes, grown when the volume would need more than MaxProbes
        Uint MaxProbes = 4096;
        Uint RaysPerProbe = 96;      // A multiple of 32 (DDGITrace.glsl's group), at most DDGI_MAX_RAYS
        float StillFraction = 1.0f / 16.0f;
        Uint RayBudget = 100000;     // Rays per frame at most, at 60 fps
        Uint SettleFrames = 60;      // While changing, a probe keeps 5% of its old light after this many frames
        float MinHysteresis = 0.5f;  // But never less than this per refresh: a big volume on a small budget settles later instead of boiling
    };

    struct GIStats
    {
        bool Active = false;
        GIQuality Quality = GIQuality::OFF;
        glm::uvec3 ProbeCounts = glm::uvec3(0u);
        Uint ProbeCount = 0;
        glm::vec3 ProbeSpacing = glm::vec3(0.0f);
        Uint RaysPerProbe = 0;
        Uint ProbesUpdated = 0; // This frame
        Uint Lights = 0;        // Point + spot lights the rays see (at most GlobalIllumination::MAX_LOCAL_LIGHTS)
        bool Changing = false;  // The light or the scene changed lately: probes refresh at the fast rate
        bool Paused = false;    // Still for so long that the light settled: no rays until something changes
        float Hysteresis = 0.0f;
        Uint Instances = 0;
        Uint Meshes = 0;
        Uint Triangles = 0;
        Uint EmissiveMaterials = 0; // Material slots in the GI scene that give off light
        uint64_t GPUBytes = 0;
    };

    /*
    * GlobalIllumination: real-time diffuse GI (DDGI, Majercik et al. 2019), desktop + Full PBR only. The Renderer owns one and updates it once
    * a frame before the graphs execute (like EnvironmentMap), so every Scene view shares it; isolated views (previews) get a disabled one.
    *   Volume : the scene's GIVolumeComponent box filled with a grid of probes (spacing from the GIQuality, grown to fit MaxProbes)
    *   Scene  : GIScene, the rays' copy of the static meshes (BVHs of their cooked GI proxies), rebuilt where it changed
    *   Trace  : DDGITrace.glsl, this frame's share of the probes cast RaysPerProbe rays each (a new random rotation per frame), hits give off
    *            their material's emission and are lit by the sun (shadow ray), one of the point/spot lights reaching the volume (picked by
    *            its light, shadow ray) and last frame's probes (the next bounce), misses by the sky. Meshes without DropShadow cast no shadow
    *            in the rays either (a lamp's glass)
    *            + 32 fixed rays per probe, never turned and distance only, for relocation and classification (RTXGI's rule: decided by the
    *            turned rays, probes by a wall moved a little at every refresh)
    *   Blend  : DDGIBlend.glsl, into the irradiance + distance atlases with hysteresis, plus relocation out of walls and classification
    * The probes refresh round robin: a small share per frame while nothing changes, a big one after the sun, a lamp (by more than a flicker), the sky,
    * the environment, a material's color or emission or an instance (a door) changed, and none at all once the light settled. The Full PBR fragment reads them instead of the sky's
    * diffuse light (set 2 bindings 11-14, FrameBlackboard::Resources.GI*), dims its reflections where they are darker, and fades back to the
    * sky outside. GIProbeViewPass draws the probes as spheres (GISettings::ShowProbes).
    * One volume at a time: another box (a second GIVolumeComponent turned on, the volume moved or resized, a Scene.Load) starts its probes
    * over, which is how a story game moves the GI along with the player, area by area. The GI scene's BVHs are kept across the switch
    */
    class GlobalIllumination
    {
    public:
        static constexpr Uint CHANGE_FRAMES = 120; // At least: longer while the bounce light of the change settles (GetBounceSettleFrames)
        static constexpr Uint STILL_SETTLE_FRAMES = 600;
        static constexpr Uint STILL_PAUSE_FRAMES = 900; // 15 s at 60 fps without a change: the rays pause until the next one
        static constexpr float STILL_MAX_HYSTERESIS = 0.98f; // A running mean while still stops here: fp16 rounding freezes a texel ~2.5% off
        static constexpr Uint MAX_LOCAL_LIGHTS = 64; // Point + spot lights the rays see, the brightest first. A hit loops them all, shadows one

        GlobalIllumination() = default;
        ~GlobalIllumination() = default;
        SURGE_DISABLE_COPY_AND_MOVE(GlobalIllumination);

        void Initialize(GraphicsRHI* rhi, const ShaderManager& shaders);
        void Shutdown();

        // Outside of render passes, after the EnvironmentMap's Update (missed rays read its maps) and before the graphs execute.
        // sceneMeshCount: how many of MeshList's entries are the scene's (the Editor's overlay meshes follow)
        void Update(const FrameContext& ctx, const FrameBlackboard& blackBoard, Uint sceneMeshCount);

        void WriteTo(FrameBlackboard& blackBoard) const;         // This frame's probes for a graph's GeometryPass (disabled ones when inactive)
        void WriteDisabledTo(FrameBlackboard& blackBoard) const; // Never lit by the probes (isolated views)

        void SetQuality(GIQuality quality) { mQuality = quality; }
        GIQuality GetQuality() const { return mQuality; }
        static GIQuality PickQuality(const RHIStats& stats); // From the GPU: OFF on integrated ones, then by dedicated memory
        static const GIQualityPreset& GetPreset(GIQuality quality);
        const GIStats& GetStats() const { return mStats; }

    private:
        struct Layout
        {
            glm::uvec3 Counts = glm::uvec3(0u);
            glm::vec3 Spacing = glm::vec3(0.0f);
            Uint ProbeCount = 0;
            Uint TilesPerRow = 0;
            Uint Rows = 0;
            bool operator==(const Layout&) const = default;
        };

        struct LightState
        {
            glm::vec3 SunDirection = glm::vec3(0.0f);
            glm::vec3 SunColor = glm::vec3(0.0f);
            glm::vec3 SkyAmbient = glm::vec3(0.0f);
            glm::vec3 HorizonAmbient = glm::vec3(0.0f);
            glm::vec3 GroundAmbient = glm::vec3(0.0f);
            float SkyLight = -1.0f;
            Uint EnvironmentVersion = 0;
            bool operator==(const LightState&) const = default;
        };

        // Bindings the trace + blend sets were written with, per frame slot
        struct SetKey
        {
            Uint Version = UINT32_MAX;
            Uint SceneBuffers = UINT32_MAX;
            Uint EnvironmentVersion = UINT32_MAX;
            bool operator==(const SetKey&) const = default;
        };

        static Layout ComputeLayout(const glm::vec3& size, const GIQualityPreset& preset);
        void CreateVolume(const Layout& layout, Uint raysPerProbe, Uint maxProbesPerFrame);
        void ResetProbes(); // A new probe data image: every probe starts over (never mixed with what its tile held)
        void ReleaseVolume();
        void WriteSets(const FrameContext& ctx, const FrameBlackboard& blackBoard);
        LightState ReadLights(const FrameBlackboard& blackBoard) const;
        uint64_t GatherLocalLights(const FrameBlackboard& blackBoard, const glm::vec3& boxMin, const glm::vec3& boxMax); // Into mLocalLights, returns their hash
        void FillRotation(DDGIUpdateUBO& data);

    private:
        GraphicsRHI* mRHI = nullptr;
        GIQuality mQuality = GIQuality::OFF;
        GIScene mScene;

        PipelineHandle mTracePipeline;
        PipelineHandle mBlendPipeline;
        DescriptorSetHandle mTraceSet; // DYNAMIC: one per frame slot
        DescriptorSetHandle mBlendSet;
        SetKey mSetKeys[RHISettings::FRAMES_IN_FLIGHT];

        SamplerHandle mSampler; // Linear, clamped: the atlases (the probe data is read with texelFetch)
        BufferHandle mVolumeUBOs[RHISettings::FRAMES_IN_FLIGHT];
        BufferHandle mUpdateUBOs[RHISettings::FRAMES_IN_FLIGHT];
        BufferHandle mLightBuffers[RHISettings::FRAMES_IN_FLIGHT]; // MAX_LOCAL_LIGHTS Lights, host visible
        BufferHandle mDisabledUBO;
        ImageHandle mPlaceholderImage; // 1x1 zero: a probe that is never active
        DDGIVolumeUBO mVolumeData;

        // The volume, while active
        ImageHandle mIrradiance;
        ImageHandle mDistance;
        ImageHandle mProbeData;
        ImageHandle mRays;
        Layout mLayout;
        glm::vec3 mOrigin = glm::vec3(0.0f);
        GIQuality mVolumeQuality = GIQuality::OFF;
        Uint mRaysPerProbe = 0;
        Uint mMaxProbesPerFrame = 0; // At 60 fps and below, the height of mRays
        bool mActive = false;
        float mFrameRateScale = 1.0f; // Frames per 1/60 s, smoothed: the frame counts' scale
        std::chrono::steady_clock::time_point mLastUpdate;

        Uint mFirstProbe = 0;
        Uint mChangeFrames = 0;
        Uint mStillFrames = 0; // Since the last change settled
        Uint mFrame = 0;
        LightState mLights;
        uint64_t mLampHash = 0; // Of mLocalLights: any difference, a flicker too
        Vector<Light> mLocalLights;                  // This frame's, uploaded to mLightBuffers
        Vector<Light> mReferenceLights;              // mLocalLights when the light last changed: a lamp has to differ clearly from these to count
        Vector<std::pair<float, Uint>> mLightOrder;  // Importance, LightList index
        Uint mVersion = 1; // Bumped when an image handle the graphs bind changes
        std::mt19937 mRandom { 0x5EEDu };
        GIStats mStats;
    };
}
