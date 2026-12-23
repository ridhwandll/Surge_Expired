// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Defines.hpp"
#include <glm/glm.hpp>

#define MAX_SHADOW_CASCADE_COUNT 3

namespace Surge
{
    // Which RenderSettings of a RendererSettingsComponent apply: Android uses MOBILE, Windows DESKTOP (the Editor previews either one)
    enum class RenderProfile : uint8_t
    {
        DESKTOP,
        MOBILE
    };

#ifdef SURGE_PLATFORM_ANDROID
    constexpr RenderProfile PLATFORM_RENDER_PROFILE = RenderProfile::MOBILE;
#else
    constexpr RenderProfile PLATFORM_RENDER_PROFILE = RenderProfile::DESKTOP;
#endif

    // How the main pass shades a pixel. Same inputs, lights and light units in both, Full PBR is the more accurate (and costlier) one
    enum class ShadingModel : uint8_t
    {
        MOBILE,  // Energy conserving normalized Blinn-Phong + analytic environment BRDF, mediump (Renderer3DFragment.glsli)
        FULL_PBR // GGX + correlated Smith + Fresnel, DFG LUT + multiple scattering, specular AA, material AO (Renderer3DFragmentPBR.glsli)
    };

    // Full PBR exists only on desktop: Android never loads its shaders or creates its pipelines, and its branches compile out there
    constexpr bool FULL_PBR_AVAILABLE = PLATFORM_RENDER_PROFILE == RenderProfile::DESKTOP;

    // The model a graph really renders with: the Mobile profile, Android and unknown (corrupt) values all mean MOBILE
    constexpr ShadingModel ResolveShadingModel(ShadingModel requested)
    {
        return FULL_PBR_AVAILABLE && requested == ShadingModel::FULL_PBR ? ShadingModel::FULL_PBR : ShadingModel::MOBILE;
    }

    enum class ShadowQuality : uint8_t
    {
        LOW,    // 2 cascades of 2048, 3x3 tent PCF (4 taps), dithered cascade blend (Mobile default)
        MEDIUM, // 3 cascades of 2048, 5x5 tent PCF (9 taps)
        HIGH,   // 3 cascades of 2048, 7x7 tent PCF (16 taps)
        ULTRA   // 3 cascades of 4096, 7x7 tent PCF (16 taps) (Desktop default)
    };

    // Directional light cascaded shadow maps, every cascade is a region of one D16 atlas rendered in a single render pass
    struct ShadowSettings
    {
        static constexpr Uint MIN_RESOLUTION = 512;
        static constexpr Uint MAX_RESOLUTION = 4096;

        bool Enable = true;
        ShadowQuality Quality = ShadowQuality::LOW;

        // Driven by Quality via ApplyQualityPreset(), can be tweaked individually afterwards
        int CascadeCount = 2;        // Every cascade draws its casters again
        Uint Resolution = 2048;      // Per cascade, the atlas is CascadeCount * Resolution wide
        int FilterSize = 3;          // Tent PCF width in texels: 3 (4 taps), 5 (9 taps) or 7 (16 taps)
        bool DitheredBlend = true;   // Cascade blend picks one cascade per pixel (noise) instead of sampling both

        float Distance = 50.0f;      // View depth covered by the cascades, shadows fade out over the last FadeRange of it
        float FadeRange = 0.1f;
        float CascadeSplitLambda = 0.9f;
        float CascadeBlend = 0.1f;   // Fraction of each cascade blended into the next one, hides the resolution jump
        bool ShowCascades = false;   // Debug, not saved

        float NormalBias = 1.0f;     // Receiver offset along its normal in shadow texels, so it scales with each cascade
        float DepthBiasConstant = 1.25f;
        float DepthBiasClamp = 0.0f;
        float DepthBiasSlope = 1.75f;

        bool operator==(const ShadowSettings&) const = default;

        void ApplyQualityPreset(ShadowQuality quality)
        {
            Quality = quality;
            switch(quality)
            {
                case ShadowQuality::LOW:    CascadeCount = 2; Resolution = 2048; FilterSize = 3; DitheredBlend = true;  break;
                case ShadowQuality::MEDIUM: CascadeCount = 3; Resolution = 2048; FilterSize = 5; DitheredBlend = false; break;
                case ShadowQuality::HIGH:   CascadeCount = 3; Resolution = 2048; FilterSize = 7; DitheredBlend = false; break;
                case ShadowQuality::ULTRA:  CascadeCount = 3; Resolution = 4096; FilterSize = 7; DitheredBlend = false; break;
            }
        }

        static ShadowSettings Default(RenderProfile profile)
        {
            ShadowSettings settings;
            const bool mobile = profile == RenderProfile::MOBILE;
            settings.ApplyQualityPreset(mobile ? ShadowQuality::LOW : ShadowQuality::ULTRA);
            settings.Distance = mobile ? 50.0f : 150.0f;
            return settings;
        }
    };

    enum class AOQuality : uint8_t
    {
        LOW,    // Half res, 1 slice x 3 steps, derivative normals (Mobile default)
        MEDIUM, // Half res, 2 slices x 3 steps, wide blur
        HIGH,   // Full res, 2 slices x 3 steps, wide blur (Desktop default)
        ULTRA   // Full res, 4 slices x 8 steps, wide blur
    };

    // GTAO (Ground Truth Ambient Occlusion), computed from depth only
    // Applied as a multiply on the lit scene color in PostProcess
    struct AmbientOcclusionSettings
    {
        bool Enable = true;
        AOQuality Quality = AOQuality::LOW;

        // Driven by Quality via ApplyQualityPreset(), can be tweaked individually afterwards
        float ResolutionScale = 0.5f; // AO render target size relative to the screen (0.25 - 1.0)
        int SliceCount = 1;
        int StepsPerSlice = 3;
        int BlurRadius = 2;           // In AO texels, 0 disables the blur
        bool AccurateNormals = false; // 4 tap normal reconstruction instead of screen space derivatives

        float Radius = 0.75f;      // World space units
        float Intensity = 1.0f;    // Final visibility power
        float FalloffRange = 0.6f; // Fraction of Radius over which occluders fade out
        float MaxDistance = 80.0f; // AO fades out completely at this view distance
        float BlurSharpness = 8.0f;

        bool operator==(const AmbientOcclusionSettings&) const = default;

        // What keeps AO still while the camera moves is resolution and blur, not samples: half res drops every other pixel of thin
        // geometry (railings, chair legs), which shimmers in moire patterns whatever the sample count
        void ApplyQualityPreset(AOQuality quality)
        {
            Quality = quality;
            switch(quality)
            {
                case AOQuality::LOW:    ResolutionScale = 0.5f; SliceCount = 1; StepsPerSlice = 3; BlurRadius = 2; AccurateNormals = false; break;
                case AOQuality::MEDIUM: ResolutionScale = 0.5f; SliceCount = 2; StepsPerSlice = 3; BlurRadius = 5; AccurateNormals = true;  break;
                case AOQuality::HIGH:   ResolutionScale = 1.0f; SliceCount = 2; StepsPerSlice = 3; BlurRadius = 6; AccurateNormals = true;  break;
                case AOQuality::ULTRA:  ResolutionScale = 1.0f; SliceCount = 4; StepsPerSlice = 8; BlurRadius = 6; AccurateNormals = true;  break;
            }
        }

        static AmbientOcclusionSettings Default(RenderProfile profile)
        {
            AmbientOcclusionSettings settings;
            if(profile == RenderProfile::MOBILE)
            {
                // 4 extra render passes + a stored full-res depth buffer, opt-in on mobile
                settings.ApplyQualityPreset(AOQuality::LOW);
                settings.Enable = false;
            }
            else
                settings.ApplyQualityPreset(AOQuality::HIGH); // Full res: MEDIUM (half res) is several times cheaper but shimmers on thin geometry
            return settings;
        }
    };

    enum class BloomQuality : uint8_t
    {
        LOW,    // Fragment, 3 mips, dual filter (5/8 taps), bilinear composite (Mobile default)
        MEDIUM, // Fragment, 5 mips, 13 tap down + 9 tap tent up, anti flicker
        HIGH,   // Compute, 6 mips, 13 tap down + 9 tap tent up, anti flicker
        ULTRA   // Compute, 8 mips, 13 tap down + 9 tap tent up, anti flicker (Desktop default)
    };

    // Physically based style bloom (CoD: Advanced Warfare / Unity URP / Hazel), mip chain starts at half resolution
    // Fragment path renders each mip with a renderpass (tile friendly, keeps framebuffer compression on mobile, R11G11B10)
    // Compute path writes storage images (RGBA16F), used on desktop
    struct BloomSettings
    {
        static constexpr int MIN_MIP_COUNT = 2;
        static constexpr int MAX_MIP_COUNT = 8;

        bool Enable = true;
        BloomQuality Quality = BloomQuality::LOW;

        // Driven by Quality via ApplyQualityPreset(), can be tweaked individually afterwards
        bool UseCompute = false;           // Falls back to the fragment path if the device queue has no compute support
        int MipCount = 3;                  // 2 - 8, clamped further so the smallest mip stays >= 2px
        bool HighQualityFilter = false;    // 13 tap downsample + 9 tap tent upsample, otherwise ARM dual filter
        bool AntiFlicker = false;          // Karis average on the first downsample, kills fireflies from tiny HDR highlights
        bool HighQualityComposite = false; // 9 tap tent when upscaling the half res bloom in PostProcess

        float Threshold = 1.0f;  // Linear HDR brightness where bloom starts
        float Knee = 0.5f;       // Soft threshold, fraction of Threshold
        float Intensity = 0.8f;
        float Scatter = 0.7f;    // How far the glow spreads (mix factor between mips)
        float ClampValue = 65000.0f; // Max HDR value fed into bloom
        glm::vec3 Tint = glm::vec3(1.0f);

        bool operator==(const BloomSettings&) const = default;

        void ApplyQualityPreset(BloomQuality quality)
        {
            Quality = quality;
            switch(quality)
            {
                case BloomQuality::LOW:    UseCompute = false; MipCount = 3; HighQualityFilter = false; AntiFlicker = false; HighQualityComposite = false; break;
                case BloomQuality::MEDIUM: UseCompute = false; MipCount = 5; HighQualityFilter = true;  AntiFlicker = true;  HighQualityComposite = true;  break;
                case BloomQuality::HIGH:   UseCompute = true;  MipCount = 6; HighQualityFilter = true;  AntiFlicker = true;  HighQualityComposite = true;  break;
                case BloomQuality::ULTRA:  UseCompute = true;  MipCount = 8; HighQualityFilter = true;  AntiFlicker = true;  HighQualityComposite = true;  break;
            }
        }

        static BloomSettings Default(RenderProfile profile)
        {
            BloomSettings settings;
            if(profile == RenderProfile::MOBILE)
            {
                settings.Enable = false;
                settings.ApplyQualityPreset(BloomQuality::LOW);
            }
            else
                settings.ApplyQualityPreset(BloomQuality::ULTRA);
            return settings;
        }
    };

    // Resolution of the 3D scene (main pass, AO, bloom) relative to the output, UI and post-processing stay at full resolution
    struct RenderScaleSettings
    {
        static constexpr float MIN_SCALE = 0.5f;
        static constexpr float MAX_SCALE = 1.0f;

        static float Default(RenderProfile profile) { return profile == RenderProfile::MOBILE ? 0.8f : 1.0f; }
    };

    // HDR -> display curve of PostProcess. Only the Full PBR shading model picks one, the Mobile model always uses ACES
    enum class Tonemapper : uint8_t
    {
        ACES,        // Narkowicz's ACES fit: punchy, shifts saturated colors (the Mobile curve)
        PBR_NEUTRAL, // Khronos PBR Neutral: keeps base colors as authored up to ~0.8, then compresses highlights
        AGX          // AgX (Wrensch's fit): soft highlight rolloff toward white, no hue skew on bright saturated light
    };

    struct PostProcessSettings
    {
        float VignetteIntensity = 0.0f;
        float VignetteSoftness = 0.25f;
        float Grain = 0.0f;
        Tonemapper Tonemap = Tonemapper::ACES; // Full PBR only
        float Exposure = 0.0f;                 // Full PBR only, in stops (EV): +1 doubles the light before tonemapping
        bool ShowAOOnly = false; // Debug view, outputs the upsampled AO buffer, not saved

        bool operator==(const PostProcessSettings&) const = default;
    };

    // The look of the film, over the finished image (both shading models, 3D and 2D, not the UI). Off it costs nothing, on a matrix and two
    // pows per pixel. The first group works on scene light before the tonemapper, Lift/Gamma/Gain on what the screen shows
    struct ColorGradingSettings
    {
        bool Enable = false;
        float Temperature = 0.0f; // -100 (blue, cold) to 100 (orange, warm)
        float Tint = 0.0f;        // -100 (green) to 100 (magenta)
        glm::vec3 Filter { 1.0f };
        float Saturation = 1.0f;  // 0 = black and white
        float Contrast = 1.0f;    // Around mid grey

        glm::vec3 Lift { 0.0f };  // Added to the shadows, white stays white
        glm::vec3 Gamma { 1.0f }; // Midtones, higher = brighter
        glm::vec3 Gain { 1.0f };  // Scales the highlights

        bool operator==(const ColorGradingSettings&) const = default;
    };

    // Forward lighting. Mobile: every lit pixel loops over all MaxLights lights (at most 64, a UBO). Full PBR: Clustered Forward+, point
    // and spot lights are binned into screen tiles x depth slices and a pixel loops only its cluster's (LightClusters, at most 1024)
    struct LightingSettings
    {
        static constexpr float MIN_CLUSTER_DISTANCE = 10.0f;
        static constexpr float MAX_CLUSTER_DISTANCE = 2000.0f;

        Uint MaxLights = 256;                          // Directional first, then the nearest point/spot lights touching the view
        ShadingModel Shading = ShadingModel::FULL_PBR; // The Mobile profile always renders MOBILE (Renderer::SubmitRenderSettings)
        float ClusterDistance = 150.0f;                // Full PBR: meters the depth slices cover, farther pixels share the last slice
        bool ShowClusters = false;                     // Debug heat map of the lights per cluster (Full PBR), not saved

        bool operator==(const LightingSettings&) const = default;
        static LightingSettings Default(RenderProfile profile)
        {
            const bool mobile = profile == RenderProfile::MOBILE;
            return { mobile ? 8u : 256u, mobile ? ShadingModel::MOBILE : ShadingModel::FULL_PBR, 150.0f, false };
        }
    };

    // Global particle budget of a frame
    struct ParticleSettings
    {
        static constexpr float MIN_EMISSION_QUALITY = 0.1f;

        Uint MaxParticles = 131072;
        float EmissionQuality = 1.0f; // Scales every emission rate and burst count (0.1 - 1)

        bool operator==(const ParticleSettings&) const = default;
        static ParticleSettings Default(RenderProfile profile) { return { profile == RenderProfile::MOBILE ? 8192u : 131072u, 1.0f }; }
    };

    // Skin matrices uploaded per frame (48 bytes each) by everything the scene animates, past the budget animators are not drawn
    struct AnimationSettings
    {
        Uint MaxSkinMatrices = 32768; // 1.5 MB per frame (Mobile: 4096, 192 KB)

        bool operator==(const AnimationSettings&) const = default;
        static AnimationSettings Default(RenderProfile profile) { return { profile == RenderProfile::MOBILE ? 4096u : 32768u }; }
    };

    // Environment lighting (EnvironmentMap): the sky captured into a cube map, GGX prefiltered for reflections (mip = roughness) and
    // convolved for diffuse sky light. Rebuilt only when the sky or the ambient colors change. Off: the ambient colors light the scene
    struct ReflectionSettings
    {
        static constexpr Uint MIN_RESOLUTION = 32;
        static constexpr Uint MAX_RESOLUTION = 256;

        bool Enable = true;
        Uint Resolution = 128;   // Face size of the environment map, power of two (Mobile: 64)
        float Intensity = 1.0f;  // Scales the reflections (specular), not the diffuse sky light
        bool TimeSliced = false; // A rebuild is spread over EnvironmentMap::TIME_SLICED_STEPS frames (moving sun) instead of one (Mobile: on)

        bool operator==(const ReflectionSettings&) const = default;
        static ReflectionSettings Default(RenderProfile profile)
        {
            const bool mobile = profile == RenderProfile::MOBILE;
            return { true, mobile ? 64u : 128u, 1.0f, mobile };
        }
    };

    // (Rid) Anti-aliasing of the 3D scene. SMAA works on the finished frame alone: no jitter, motion vectors or history, so it can't ghost.
    // It smooths edges, not specular shimmer inside a surface (the PBR shader's specular AA does what it can there)
    enum class AntiAliasingMode : uint8_t
    {
        OFF,
        SMAA // Desktop only (SMAAPass), with either shading model
    };

    struct AntiAliasingSettings
    {
        static constexpr float MIN_EDGE_THRESHOLD = 0.05f;
        static constexpr float MAX_EDGE_THRESHOLD = 0.2f;

        AntiAliasingMode Mode = AntiAliasingMode::SMAA;
        float EdgeThreshold = 0.1f; // Brightness step on screen that counts as an edge: lower finds fainter edges and costs more

        bool operator==(const AntiAliasingSettings&) const = default;
        static AntiAliasingSettings Default(RenderProfile profile)
        {
            AntiAliasingSettings settings;
            if(profile == RenderProfile::MOBILE)
                settings.Mode = AntiAliasingMode::OFF; // (Rid) Never on mobile: three more fullscreen passes are bandwidth a tiler can't spare
            return settings;
        }
    };

    // Shadows of spot and point lights (desktop, Full PBR): one D16 atlas of tiles, a spot light takes one, a point light six (cube faces).
    // (Rid) A tile is only drawn again when its light or a caster in its range moved, a static lamp costs nothing after its first frame
    struct LocalShadowSettings
    {
        static constexpr Uint MAX_SHADOWED_LIGHTS = 8;
        static constexpr Uint MIN_ATLAS_RESOLUTION = 1024;
        static constexpr Uint MAX_ATLAS_RESOLUTION = 8192;

        Uint MaxShadowedLights = 4;  // Lights with CastShadows that get a shadow, the ones covering the most of the screen first (Mobile: 0)
        Uint AtlasResolution = 4096; // An 8x8 grid of tiles: a spot light gets one tile (an eighth of the side), a point light six (its cube faces)
        Uint UpdatesPerFrame = 2;    // Lights whose tiles may be redrawn in one frame, the others wait (time sliced)
        int FilterSize = 3;          // Tent PCF width: 1 (hard), 3 (4 taps) or 5 (9 taps)
        float NormalBias = 1.5f;     // Receiver offset along its normal, in shadow texels at its distance
        float DepthBiasConstant = 1.0f;
        float DepthBiasSlope = 2.0f;

        bool operator==(const LocalShadowSettings&) const = default;
        static LocalShadowSettings Default(RenderProfile profile)
        {
            LocalShadowSettings settings;
            if(profile == RenderProfile::MOBILE)
                settings.MaxShadowedLights = 0; // Not even compiled into the mobile shaders
            return settings;
        }
    };

    // CPU software occlusion culling: cooked low poly occluders are rasterized into a small depth buffer (SSE2 / NEON), submeshes behind
    // them are never drawn. Same frame (no popping), no GPU work
    struct OcclusionSettings
    {
        static constexpr Uint MIN_BUFFER_WIDTH = 128;
        static constexpr Uint MAX_BUFFER_WIDTH = 512;

        bool Enable = true;          // Mobile: off until measured on the device, it trades CPU time for draw calls
        Uint BufferWidth = 256;      // Height follows the aspect ratio. Smaller = cheaper, less culling (the test stays conservative)
        Uint MaxOccluders = 64;      // The largest occluders on screen are rasterized first
        bool ShowBuffer = false;     // Debug, not saved

        bool operator==(const OcclusionSettings&) const = default;
        static OcclusionSettings Default(RenderProfile profile)
        {
            OcclusionSettings settings;
            if(profile == RenderProfile::MOBILE)
            {
                settings.Enable = false;
                settings.BufferWidth = 160;
            }
            return settings;
        }
    };

    // (Rid) Mesh LODs: cooked meshes carry simpler copies of their submeshes (SubmeshLod, MeshCooker). Every frame each visible submesh
    // draws the simplest copy whose difference to full detail covers at most MaxPixelError pixels on screen; shadows draw what the
    // camera picked. Costs a few multiplies per submesh on the CPU, saves vertex work on the GPU
    struct LodSettings
    {
        static constexpr float MIN_PIXEL_ERROR = 0.25f;
        static constexpr float MAX_PIXEL_ERROR = 8.0f;
        static constexpr float MAX_MIN_PIXEL_SIZE = 16.0f;

        bool Enable = true;
        float MaxPixelError = 1.0f; // Larger = simpler copies sooner. Mobile: 2, its pixels are tiny and the scene renders below full size
        float MinPixelSize = 1.0f;  // A submesh whose bounding sphere is narrower on screen is not drawn, nor its shadow (Unity's Culled level). 0 = off. Mobile: 2
        int ForceLod = -1;          // Debug, not saved: -1 = picked by distance, 1..3 every submesh draws that copy (or its simplest), 0 = full detail

        bool operator==(const LodSettings&) const = default;
        static LodSettings Default(RenderProfile profile)
        {
            LodSettings settings;
            if(profile == RenderProfile::MOBILE)
            {
                settings.MaxPixelError = 2.0f;
                settings.MinPixelSize = 2.0f;
            }
            return settings;
        }
    };

    // (Rid) Real-time global illumination (DDGI, Graphics/GI): a grid of light probes inside the scene's GIVolumeComponent learns the bounced light
    // by tracing rays through a simplified copy of the scene, Full PBR reads them instead of the flat sky light. Desktop + Full PBR only.
    // How many probes and rays is the device's GIQuality (Renderer::SetGIQuality), not the scene's: the same scene scales with the GPU
    struct GISettings
    {
        bool Enable = true;          // The Mobile profile is never lit by it (no Full PBR on phones)
        bool ShowIrradiance = false; // Debug: surfaces show only their ambient light (probes, or the sky outside the volume), not saved
        bool ShowProbes = false;     // Debug: the probes as spheres lit by what they learned (GIProbeViewPass), not saved

        bool operator==(const GISettings&) const = default;
        static GISettings Default(RenderProfile profile)
        {
            GISettings settings;
            settings.Enable = profile == RenderProfile::DESKTOP;
            return settings;
        }
    };

    // The device's GI budget (Renderer::SetGIQuality, picked from the GPU at startup, a game's settings menu can change it). Never saved in a scene
    enum class GIQuality : uint8_t
    {
        OFF,    // Integrated GPUs: the sky light alone
        LOW,    // GTX 1650 / RX 550 class: 2 m probes, 96 rays, ~1 ms
        MEDIUM, // 1.5 m probes, 128 rays, ~1.3 ms
        HIGH,   // 1 m probes, 192 rays, ~2 ms
        ULTRA   // 0.75 m probes, 256 rays, ~3 ms
    };

    // Everything a scene saves about rendering: RendererSettingsComponent holds one per RenderProfile, Renderer::SubmitRenderSettings applies it
    struct RenderSettings
    {
        float RenderScale = 1.0f;
        LightingSettings Lighting;
        ParticleSettings Particles;
        AnimationSettings Animation;
        ShadowSettings Shadows;
        AmbientOcclusionSettings AO;
        BloomSettings Bloom;
        PostProcessSettings PostProcess;
        ColorGradingSettings ColorGrading;
        ReflectionSettings Reflections;
        AntiAliasingSettings AntiAliasing;
        LocalShadowSettings LocalShadows;
        OcclusionSettings Occlusion;
        GISettings GI;
        LodSettings Lod;

        bool operator==(const RenderSettings&) const = default;

        static RenderSettings Default(RenderProfile profile)
        {
            RenderSettings settings;
            settings.RenderScale = RenderScaleSettings::Default(profile);
            settings.Lighting = LightingSettings::Default(profile);
            settings.Particles = ParticleSettings::Default(profile);
            settings.Animation = AnimationSettings::Default(profile);
            settings.Shadows = ShadowSettings::Default(profile);
            settings.AO = AmbientOcclusionSettings::Default(profile);
            settings.Bloom = BloomSettings::Default(profile);
            settings.Reflections = ReflectionSettings::Default(profile);
            settings.AntiAliasing = AntiAliasingSettings::Default(profile);
            settings.LocalShadows = LocalShadowSettings::Default(profile);
            settings.Occlusion = OcclusionSettings::Default(profile);
            settings.GI = GISettings::Default(profile);
            settings.Lod = LodSettings::Default(profile);
            return settings;
        }

        static const RenderSettings& GetDefault(RenderProfile profile)
        {
            static const RenderSettings sDesktop = Default(RenderProfile::DESKTOP);
            static const RenderSettings sMobile = Default(RenderProfile::MOBILE);
            return profile == RenderProfile::MOBILE ? sMobile : sDesktop;
        }

        // Every saved field once, fn(group, name, field&): drives the JSON scene source, the cooked SceneBinary and its schema hash
        // Fields are bool, int, Uint, float, glm::vec3 or an enum. Appending is fine
        template <typename Self, typename Fn>
        static void VisitSavedFields(Self& settings, Fn&& fn)
        {
            fn("General", "RenderScale", settings.RenderScale);
            fn("General", "MaxLights", settings.Lighting.MaxLights);
            fn("General", "Shading", settings.Lighting.Shading);
            fn("General", "ClusterDistance", settings.Lighting.ClusterDistance);

            fn("Particles", "MaxParticles", settings.Particles.MaxParticles);
            fn("Particles", "EmissionQuality", settings.Particles.EmissionQuality);
            fn("Animation", "MaxSkinMatrices", settings.Animation.MaxSkinMatrices);

            auto& shadows = settings.Shadows;
            fn("Shadows", "Enable", shadows.Enable);
            fn("Shadows", "Quality", shadows.Quality);
            fn("Shadows", "CascadeCount", shadows.CascadeCount);
            fn("Shadows", "Resolution", shadows.Resolution);
            fn("Shadows", "FilterSize", shadows.FilterSize);
            fn("Shadows", "DitheredBlend", shadows.DitheredBlend);
            fn("Shadows", "Distance", shadows.Distance);
            fn("Shadows", "FadeRange", shadows.FadeRange);
            fn("Shadows", "CascadeSplitLambda", shadows.CascadeSplitLambda);
            fn("Shadows", "CascadeBlend", shadows.CascadeBlend);
            fn("Shadows", "NormalBias", shadows.NormalBias);
            fn("Shadows", "DepthBiasConstant", shadows.DepthBiasConstant);
            fn("Shadows", "DepthBiasClamp", shadows.DepthBiasClamp);
            fn("Shadows", "DepthBiasSlope", shadows.DepthBiasSlope);

            auto& ao = settings.AO;
            fn("AO", "Enable", ao.Enable);
            fn("AO", "Quality", ao.Quality);
            fn("AO", "ResolutionScale", ao.ResolutionScale);
            fn("AO", "SliceCount", ao.SliceCount);
            fn("AO", "StepsPerSlice", ao.StepsPerSlice);
            fn("AO", "BlurRadius", ao.BlurRadius);
            fn("AO", "AccurateNormals", ao.AccurateNormals);
            fn("AO", "Radius", ao.Radius);
            fn("AO", "Intensity", ao.Intensity);
            fn("AO", "FalloffRange", ao.FalloffRange);
            fn("AO", "MaxDistance", ao.MaxDistance);
            fn("AO", "BlurSharpness", ao.BlurSharpness);

            auto& bloom = settings.Bloom;
            fn("Bloom", "Enable", bloom.Enable);
            fn("Bloom", "Quality", bloom.Quality);
            fn("Bloom", "UseCompute", bloom.UseCompute);
            fn("Bloom", "MipCount", bloom.MipCount);
            fn("Bloom", "HighQualityFilter", bloom.HighQualityFilter);
            fn("Bloom", "AntiFlicker", bloom.AntiFlicker);
            fn("Bloom", "HighQualityComposite", bloom.HighQualityComposite);
            fn("Bloom", "Threshold", bloom.Threshold);
            fn("Bloom", "Knee", bloom.Knee);
            fn("Bloom", "Intensity", bloom.Intensity);
            fn("Bloom", "Scatter", bloom.Scatter);
            fn("Bloom", "ClampValue", bloom.ClampValue);
            fn("Bloom", "Tint", bloom.Tint);

            fn("PostProcess", "VignetteIntensity", settings.PostProcess.VignetteIntensity);
            fn("PostProcess", "VignetteSoftness", settings.PostProcess.VignetteSoftness);
            fn("PostProcess", "Grain", settings.PostProcess.Grain);
            fn("PostProcess", "Tonemapper", settings.PostProcess.Tonemap);
            fn("PostProcess", "Exposure", settings.PostProcess.Exposure);

            auto& grading = settings.ColorGrading;
            fn("ColorGrading", "Enable", grading.Enable);
            fn("ColorGrading", "Temperature", grading.Temperature);
            fn("ColorGrading", "Tint", grading.Tint);
            fn("ColorGrading", "Filter", grading.Filter);
            fn("ColorGrading", "Saturation", grading.Saturation);
            fn("ColorGrading", "Contrast", grading.Contrast);
            fn("ColorGrading", "Lift", grading.Lift);
            fn("ColorGrading", "Gamma", grading.Gamma);
            fn("ColorGrading", "Gain", grading.Gain);

            auto& reflections = settings.Reflections;
            fn("Reflections", "Enable", reflections.Enable);
            fn("Reflections", "Resolution", reflections.Resolution);
            fn("Reflections", "Intensity", reflections.Intensity);
            fn("Reflections", "TimeSliced", reflections.TimeSliced);

            auto& aa = settings.AntiAliasing;
            fn("AntiAliasing", "Mode", aa.Mode);
            fn("AntiAliasing", "EdgeThreshold", aa.EdgeThreshold);

            auto& localShadows = settings.LocalShadows;
            fn("LocalShadows", "MaxShadowedLights", localShadows.MaxShadowedLights);
            fn("LocalShadows", "AtlasResolution", localShadows.AtlasResolution);
            fn("LocalShadows", "UpdatesPerFrame", localShadows.UpdatesPerFrame);
            fn("LocalShadows", "FilterSize", localShadows.FilterSize);
            fn("LocalShadows", "NormalBias", localShadows.NormalBias);
            fn("LocalShadows", "DepthBiasConstant", localShadows.DepthBiasConstant);
            fn("LocalShadows", "DepthBiasSlope", localShadows.DepthBiasSlope);

            fn("Occlusion", "Enable", settings.Occlusion.Enable);
            fn("Occlusion", "BufferWidth", settings.Occlusion.BufferWidth);
            fn("Occlusion", "MaxOccluders", settings.Occlusion.MaxOccluders);

            fn("GI", "Enable", settings.GI.Enable);

            fn("Lod", "Enable", settings.Lod.Enable);
            fn("Lod", "MaxPixelError", settings.Lod.MaxPixelError);
            fn("Lod", "MinPixelSize", settings.Lod.MinPixelSize);
        }
    };

} // namespace Surge
