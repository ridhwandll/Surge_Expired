// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Graphics/RHI/RHIHandle.hpp"
#include "Surge/Graphics/RHI/RHISettings.hpp"
#include "Surge/Graphics/RenderGraph/RenderSettings.hpp"
#include "Surge/Graphics/RenderGraph/GraphResources.hpp"
#include "Surge/Graphics/Renderer/Lights.hpp"
#include "Surge/Graphics/HighLevel/Mesh.hpp"
#include "Surge/Graphics/HighLevel/Font.hpp"
#include "Surge/Graphics/Renderer/Text.hpp"
#include "Surge/Graphics/Particles/ParticleRenderData.hpp"
#include "SurgeMath/Frustum.hpp"

#include <glm/glm.hpp>


namespace Surge
{
    class LightingData;

    struct FrameUBO // Mirrored by Include/FrameUBO.glsli
    {
        glm::mat4 View;
        glm::mat4 ViewProjection;        // 64 bytes
        glm::mat4 InverseViewProjection; // 64 bytes
        glm::vec3 CameraPos;             // 12 bytes
        float FogHeightFalloff;          // 4 bytes
        glm::vec4 FogColor;              // Sky::FogParams
        glm::vec4 FogGlow;
        glm::vec4 FogSun;
    };
    static_assert(sizeof(FrameUBO) % 16 == 0, "Size of 'FrameUBO' struct must be 16 bytes aligned!");

    // Mirrored in Renderer3D.glsl (set 2, binding 1)
    struct ShadowUBO
    {
        glm::mat4 LightSpaceMatrix;                         // World -> cascade 0 (xy: [-1, 1], z: [0, 1])
        glm::vec4 CascadeScale[MAX_SHADOW_CASCADE_COUNT];   // xyz: cascade 0 -> cascade i, w: world size of one shadow texel
        glm::vec4 CascadeOffset[MAX_SHADOW_CASCADE_COUNT];  // xyz: cascade 0 -> cascade i
        glm::vec4 CascadeEnds;                              // Positive view depth where each cascade ends
        glm::vec2 AtlasTexelSize;                           // 1 / atlas size
        float NormalBias;                                   // In shadow texels
        float CascadeBlend;
        float FadeStart;                                    // View depth where shadows start fading out
        float Distance;                                     // View depth where they are gone
        Uint CascadeCount;
        int FilterSize;                                     // Tent PCF width in texels: 3, 5 or 7
        int DitheredBlend;
        int ShowCascades;
        int Enabled;
        float _pad0;
    };
    static_assert(sizeof(ShadowUBO) % 16 == 0, "Size of 'ShadowUBO' struct must be 16 bytes aligned!");

    // (Rid) Spot + point light shadows (LocalShadowPass, desktop Full PBR). The atlas is a grid of LOCAL_SHADOW_TILES_PER_ROW^2 tiles, shadowed
    // light k owns tiles [k * 6, k * 6 + 6): a spot light uses the first one, a point light all six (cube faces +X -X +Y -Y +Z -Z)
    inline constexpr Uint MAX_LOCAL_SHADOWS = LocalShadowSettings::MAX_SHADOWED_LIGHTS;
    inline constexpr Uint LOCAL_SHADOW_TILES_PER_ROW = 8;
    inline constexpr Uint LOCAL_SHADOW_TILES_PER_LIGHT = 6;
    static_assert(MAX_LOCAL_SHADOWS * LOCAL_SHADOW_TILES_PER_LIGHT <= LOCAL_SHADOW_TILES_PER_ROW * LOCAL_SHADOW_TILES_PER_ROW, "Local shadow tiles don't fit the atlas grid");

    struct LocalShadowData // Mirrored in Renderer3DFragmentPBR.glsli (std140)
    {
        glm::mat4 Faces[LOCAL_SHADOW_TILES_PER_LIGHT]; // World -> clip of each face it was drawn with (spot: [0] only)
        glm::vec4 PositionTile;                        // xyz: light position when drawn, w: first tile
        glm::vec4 Params;                              // x: 1 = point (cube), y: normal offset per unit of distance to the light, zw: unused
    };

    struct LocalShadowUBO
    {
        LocalShadowData Shadows[MAX_LOCAL_SHADOWS];
        glm::vec4 Atlas; // x: 1 / tiles per row, y: 1 / atlas size, z: tile border in tile UV, w: filter size (1, 3 or 5)
    };
    static_assert(sizeof(LocalShadowUBO) % 16 == 0, "Size of 'LocalShadowUBO' struct must be 16 bytes aligned!");

    struct Environnment
    {
        bool HasEnvironment = false;
        bool ShowSky = true; // false: only the ambient below lights the scene, the background stays clear

        // Sky
        float Elevation = 30.0f; // In degrees
        float Azimuth = 0.0f;   // In degrees
        float Haze = 1.0f; // Aerosols (Mie) multiplier: 1 = a clear day, higher = hazier, a wider glow and a more orange low sun
        float Exposure = 0.02f;
        float SunIntensity = 5.0f;
        bool EnableSunDisk = true;
        float SunSize = 0.9f;        // Radius of the disk in degrees
        float SunGlow = 1.0f;
        bool SunLightFromSky = true; // FollowSun lights take the color of the air they crossed, and shine from the moon at night

        // Night: stars and moon come out as the sun sets
        float StarIntensity = 1.0f;
        float MoonIntensity = 1.0f;
        float MoonSize = 1.6f;       // Radius in degrees
        bool MoonOppositeSun = true; // Full moon rising at sunset, MoonElevation/MoonAzimuth unused
        float MoonElevation = 35.0f;
        float MoonAzimuth = 180.0f;

        // Clouds
        bool Clouds = false;
        float CloudCoverage = 0.5f;  // 0 = clear, 1 = overcast
        float CloudDensity = 1.0f;
        float CloudSize = 1.0f;
        float CloudSpeed = 1.0f;
        float CloudDirection = 45.0f; // Where the wind blows to, degrees like Azimuth

        float Time = 0.0f; // Seconds: the clouds drift, the stars twinkle

        // Fog: 3D geometry, the sky and particles. World space sprites and text stay clear
        bool Fog = false;
        float FogDensity = 0.02f;        // Per meter at FogHeight: half of what is 35 meters away is gone
        float FogHeight = 0.0f;          // World height FogDensity is measured at
        float FogHeightFalloff = 0.15f;  // Per meter: how fast it thins out above FogHeight (and thickens below). 0 = the same everywhere, the sky is gone too
        float FogStart = 0.0f;           // Meters around the camera without fog
        float FogMaxOpacity = 1.0f;
        bool FogColorFromSky = true;     // The color of the horizon, through the day and the night
        glm::vec3 FogColor { 0.5f, 0.55f, 0.6f };
        float FogSunGlow = 1.0f;         // Brighter toward the sun
        bool HasFog() const { return HasEnvironment && Fog && FogDensity > 0.0f && FogMaxOpacity > 0.0f; }

        // GI
        bool AmbientFromSky = true; // Diffuse ambient from the environment map's sky instead of the three colors (needs reflections enabled)
        float SkyLightIntensity = 1.0f; // Scales that diffuse sky light (shading only, no rebuild)
        glm::vec3 SkyAmbient { 0.35f, 0.55f, 0.90f };
        glm::vec3 HorizonAmbient { 0.45f, 0.52f, 0.60f };
        glm::vec3 GroundAmbient { 0.12f, 0.11f, 0.10f };

        glm::vec3 GetSunDirection() const { return Surge::GetSunDirection(Elevation, Azimuth); } // Toward the sun
        glm::vec3 GetMoonDirection() const { return MoonOppositeSun ? -GetSunDirection() : Surge::GetSunDirection(MoonElevation, MoonAzimuth); }
    };

    // CPU-side submit commands
    // Pushed by Renderer::Submit*(), consumed by nodes in Execute()

    static constexpr Uint INVALID_SKIN_OFFSET = UINT32_MAX;

    // MeshSubmitCmd::Flags, set by the scene from MeshComponent
    enum class MeshSubmitFlags : uint8_t
    {
        NONE = 0,
        OCCLUDER = BIT(0),           // Rasterized into the occlusion buffer (its mesh has a cooked occluder proxy)
        CONTRIBUTES_TO_BAKE = BIT(1) // Drawn by the LightBaker's probe captures
    };
    MAKE_BIT_ENUM(MeshSubmitFlags, uint8_t);

    struct MeshSubmitCmd  // Pushed by Renderer::SubmitMesh() / SubmitSkinnedMesh()
    {
        glm::mat4 Transform;
        const Mesh* Mesh_;
        bool DropShadow;
        Uint SkinOffset = INVALID_SKIN_OFFSET; // Skinned meshes: first palette entry in FrameBlackboard::SkinMatrices
        AABB SkinBounds = {};                  // Skinned meshes: model space bounds of this pose, culls the whole mesh
        MeshSubmitFlags Flags = MeshSubmitFlags::NONE;
    };

    struct AnimationStats
    {
        Uint Animators = 0;  // Written by the scene each frame
        Uint Culled = 0;     // Off screen: time advanced, pose not evaluated
        Uint OverBudget = 0; // Submissions the Renderer dropped (AnimationSettings::MaxSkinMatrices)
    };

    struct LightSubmitCmd // Pushed by Renderer::SubmitLight()
    {
        Light GPULight; // Pre-converted from LightComponent at submit time
        Uint ID = 0;              // Stable across frames (the entity), keys the cached local shadow tiles
        bool CastShadows = false; // Point + spot lights: may get a local shadow (LocalShadowPass writes GPULight.ShadowIndex)
        float ShadowBias = 1.0f;  // Scales LocalShadowSettings::NormalBias
    };

    struct QuadSubmitCmd // Pushed by Renderer::SubmitQuad()
    {
        glm::mat4 Transform;
        glm::vec4 Color;
        ImageHandle Texture;
        bool Billboard;
    };

    struct LineSubmitCmd // Pushed by Renderer::SubmitLine()
    {
        glm::vec3 P0;
        glm::vec3 P1;
        glm::vec4 Color;
    };

    struct TextSubmitCmd // Pushed by Renderer::SubmitText()
    {
        glm::mat4 Transform;
        String Text;
        glm::vec4 Color = { 1.0f, 1.0f, 1.0f, 1.0f };

        float MaxWidth = 0.0f; // 0.0 means no wrapping

        float LetterSpacing = 0.0f;
        float LineSpacing = 0.0f;
        TextAlignment Alignment = TextAlignment::LEFT;
        TextVerticalAlignment VerticalAlignment = TextVerticalAlignment::CENTER;

        bool Italic = false;
        bool Underline = false;
        bool Billboard = false;

        // Shadows
        bool EnableShadow = false;
        glm::vec2 ShadowOffset = { 0.0f, 0.0f };
        glm::vec4 ShadowColor = { 0.0f, 0.0f, 0.0f, 0.0f };

        const Font* FontAsset;
    };

    // Screen space UI sprite, pushed by UI::Manager (pixels, (0,0) = top left of the UI target)
    struct UISpriteCmd
    {
        glm::vec2 Min;
        glm::vec2 Max;
        glm::vec2 UVMin = { 0.0f, 0.0f }; // Sub-rect of Texture, lets 9-slice and filled images reuse the same quad path
        glm::vec2 UVMax = { 1.0f, 1.0f };
        glm::vec4 Color;
        ImageHandle Texture;
        float CornerRadius = 0.0f; // Pixels, rounded in UI.glsl (signed distance), 0 = sharp
    };

    // Screen space UI draw order: sprites and text are interleaved in hierarchy order
    struct UIDrawItem
    {
        bool IsText;
        uint16_t ClipIndex; // UI_NO_CLIP or index + 1 into UIClipRects, applied on the CPU (no scissor, batches stay intact)
        Uint Index;         // Into UITextList or UISpriteList
    };
    static constexpr uint16_t UI_NO_CLIP = 0;

    // The camera a graph renders with this frame (Renderer::BeginFrame, or the view's own)
    struct FrameCamera
    {
        float ScreenWidth = 0.0f, ScreenHeight = 0.0f; // Output size
        glm::vec3 Position = {};
        glm::mat4 View = glm::mat4(1.0f);
        glm::mat4 Projection = glm::mat4(1.0f);
        glm::mat4 ViewProjection = glm::mat4(1.0f);
        glm::mat4 InverseViewProjection = glm::mat4(1.0f);
        glm::vec2 NearFar = { 0.1f, 1000.0f };
        glm::vec3 Right = { 1.0f, 0.0f, 0.0f };
        glm::vec3 Up = { 0.0f, 1.0f, 0.0f };
        Frustum Frustum_; // Of ViewProjection, culls the particle systems before they submit
    };

    // What the frame draws: pushed by Renderer::Submit*(), consumed by the passes, cleared after every frame (capacity is kept).
    // Editor views copy the main graph's (up to the editor overlay mark)
    struct FrameSubmissions
    {
        Environnment Env;
        const LightingData* BakedLighting = nullptr; // The scene's LIGHTING_DATA (Renderer::SubmitBakedLighting), null without one
        bool HasDirectionalLight = false;
        glm::vec3 DirectionalLightDir = { 0.0f, -1.0f, 0.0f };

        Vector<MeshSubmitCmd> MeshList;
        Vector<LightSubmitCmd> LightList;
        Vector<QuadSubmitCmd> QuadList;
        Vector<LineSubmitCmd> LineList;
        Vector<TextSubmitCmd> TextList;
        Vector<ParticleRecord> ParticleList;            // Renderer::SubmitParticles
        Vector<ParticleEmitterCmd> ParticleEmitterList; // One per submitted emitter, records are contiguous per emitter
        Vector<SkinMatrix> SkinMatrices;                // Palettes of the skinned meshes in MeshList (MeshSubmitCmd::SkinOffset)

        // UI
        bool ShowUI = true;
        glm::vec2 UIResolution = { 0.0f, 0.0f }; // Size the UI was laid out at, 0 = the camera's screen size (Editor views share one layout)
        Vector<UISpriteCmd> UISpriteList;
        Vector<TextSubmitCmd> UITextList;
        Vector<UIDrawItem> UIDrawOrder;
        Vector<glm::vec4> UIClipRects; // (minX, minY, maxX, maxY) pixels

        void ClearLists()
        {
            MeshList.clear();
            LightList.clear();
            TextList.clear();
            QuadList.clear();
            LineList.clear();
            ParticleList.clear();
            ParticleEmitterList.clear();
            SkinMatrices.clear();

            UISpriteList.clear();
            UITextList.clear();
            UIDrawOrder.clear();
            UIClipRects.clear();
        }
    };

    struct FrameStats // Written by the scene each frame, shown by the passes and Diagnostics
    {
        ParticleStats Particles;
        AnimationStats Animation;
    };

    // Everything a graph's passes share, one owner per part: the Renderer writes Camera, Settings (assigned whole, never field by field) and Submissions; the graph and the passes own Resources
    struct FrameBlackboard
    {
        FrameCamera Camera;
        RenderSettings Settings = RenderSettings::GetDefault(PLATFORM_RENDER_PROFILE);
        FrameSubmissions Submissions;
        GraphResources Resources;
        FrameStats Stats;

        // Set while the passes prepare, reset by RenderGraph::Execute (a disabled pass leaves them false)
        bool HasSceneGeometry = false;    // 3D draws survived culling this frame (GeometryPass)
        bool HasAntiAliasedColor = false; // This frame's scene color is ANTI_ALIASED_COLOR (SMAAPass), MAIN_COLOR otherwise

        // Screen space effects only run when the main pass has something for them, a UI only scene skips them (PostProcess composites what ran)
        bool RunsAO() const { return Settings.AO.Enable && HasSceneGeometry; }
        bool RunsBloom() const { return Settings.Bloom.Enable && Settings.Bloom.Intensity > 0.0f && HasMainPassContent(); }
        bool HasMainPassContent() const // 3D, sky, sprites/text/lines or particles
        {
            return HasSceneGeometry || (Submissions.Env.HasEnvironment && Submissions.Env.ShowSky) || !Submissions.QuadList.empty() ||
                   !Submissions.TextList.empty() || !Submissions.LineList.empty() || !Submissions.ParticleEmitterList.empty();
        }

        // Size of the scene targets (main pass, AO, bloom) for a given output size
        glm::uvec2 GetSceneSize(Uint outputWidth, Uint outputHeight) const
        {
            const float scale = glm::clamp(Settings.RenderScale, RenderScaleSettings::MIN_SCALE, RenderScaleSettings::MAX_SCALE);
            return glm::max(glm::uvec2(glm::vec2(static_cast<float>(outputWidth), static_cast<float>(outputHeight)) * scale + 0.5f), glm::uvec2(1));
        }

        void ClearLists() { Submissions.ClearLists(); }
    };
}
