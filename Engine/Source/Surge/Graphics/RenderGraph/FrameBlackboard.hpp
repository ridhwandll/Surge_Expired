// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Graphics/RHI/RHIHandle.hpp"
#include "Surge/Graphics/RHI/RHISettings.hpp"
#include "Surge/Graphics/RenderGraph/RenderSettings.hpp"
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

    struct FrameUBO
    {
        glm::mat4 View;
        glm::mat4 ViewProjection;        // 64 bytes, jittered while TAA runs (FrameBlackboard::JitteredViewProjection)
        glm::mat4 InverseViewProjection; // 64 bytes, of the jittered one: depth reconstructs where the jittered pass drew it
        glm::vec3 CameraPos;             // 12 bytes
        float TextureLodBias = 0.0f;     // 4 bytes, material mip bias (Full PBR, AntiAliasingSettings::TextureLodBias while TAA runs). Other shaders: padding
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
        float Turbidity = 2.0f;
        float Exposure = 0.02f;
        float SunIntensity = 5.0f;
        bool EnableSunDisk = true;

        // GI
        bool AmbientFromSky = true; // Diffuse ambient from the environment map's sky instead of the three colors (needs reflections enabled)
        float SkyLightIntensity = 1.0f; // Scales that diffuse sky light (shading only, no rebuild)
        glm::vec3 SkyAmbient { 0.35f, 0.55f, 0.90f };
        glm::vec3 HorizonAmbient { 0.45f, 0.52f, 0.60f };
        glm::vec3 GroundAmbient { 0.12f, 0.11f, 0.10f };

        glm::vec3 GetSunDirection() const { return Surge::GetSunDirection(Elevation, Azimuth); } // Toward the sun
    };

    // CPU-side submit commands
    // Pushed by Renderer::Submit*(), consumed by nodes in Execute()

    static constexpr Uint INVALID_SKIN_OFFSET = UINT32_MAX;

    struct MeshSubmitCmd  // Pushed by Renderer::SubmitMesh() / SubmitSkinnedMesh()
    {
        glm::mat4 Transform;
        const Mesh* Mesh_;
        bool DropShadow;
        Uint SkinOffset = INVALID_SKIN_OFFSET; // Skinned meshes: first palette entry in FrameBlackboard::SkinMatrices
        AABB SkinBounds = {};                  // Skinned meshes: model space bounds of this pose, culls the whole mesh
        uint8_t Flags = 0;                     // MeshSubmitFlags
    };

    // MeshSubmitCmd::Flags, set by the scene from MeshComponent
    namespace MeshSubmitFlags
    {
        inline constexpr uint8_t OCCLUDER = BIT(0);           // Rasterized into the occlusion buffer (its mesh has a cooked occluder proxy)
        inline constexpr uint8_t CONTRIBUTES_TO_BAKE = BIT(1); // Drawn by the LightBaker's probe captures
    }

    // Previous world transform of a mesh that moved (or is skinned) this frame, only submitted while TAA runs (Renderer::WantsMotionVectors)
    struct MotionSubmitCmd
    {
        glm::mat4 PreviousTransform;
        Uint MeshIndex; // Into FrameBlackboard::MeshList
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

    struct FrameBlackboard
    {
        // Written by Renderer::BeginFrame()
        float ScreenWidth, ScreenHeight;
        float RenderScale = RenderScaleSettings::Default(PLATFORM_RENDER_PROFILE);
        glm::vec3 CameraPosition;
        glm::mat4 ViewMatrix;
        glm::mat4 ProjectionMatrix;
        glm::mat4 ViewProjection;        // Never jittered: culling, picking, reprojection
        glm::mat4 InverseViewProjection;
        glm::vec2 CameraNearFarPlane;
        glm::vec3 CameraRight;
        glm::vec3 CameraUp;
        Frustum CameraFrustum; // Of ViewProjection, culls the particle systems before they submit

        // Temporal anti-aliasing (Renderer::BeginFrame / ExecuteViews), every graph keeps its own history
        AntiAliasingSettings AntiAliasing = AntiAliasingSettings::Default(PLATFORM_RENDER_PROFILE);
        bool TemporalAA = false;                    // ResolveTemporalAA this frame: the FrameUBO is jittered, VelocityPass + TAAPass run
        glm::vec2 TemporalJitter = { 0.0f, 0.0f };  // NDC offset of this frame's projection (Halton 2, 3)
        glm::mat4 JitteredViewProjection;           // What the FrameUBO holds
        glm::mat4 PreviousViewProjection;           // Last frame's unjittered one, TAAPass reprojects static pixels with it
        bool HasTemporalHistory = false;            // false: the history is reset this frame (first frame, camera cut, resize, settings)
        Uint TemporalFrameIndex = 0;
        ImageHandle VelocityImage;                  // RG16F, scene size, UV motion of moving objects (TAAPass, created the first frame TAA runs)
        glm::mat4 LastViewProjection = glm::mat4(1.0f); // Unjittered, of the last frame this graph ran TAA (Renderer::FinishTemporal)
        uint64_t TemporalLastFrame = UINT64_MAX;    // Renderer frame number of that frame: a skipped frame (hidden Editor view) drops the history
        bool TemporalResetRequested = false;        // Renderer::ResetTemporalHistory (camera cut)

        bool HasDirectionalLight = false;
        glm::vec3 DirectionalLightDir; //Set by Renderer.cpp

        Uint FrameIndex;
        BufferHandle FrameUBOs[RHISettings::FRAMES_IN_FLIGHT];
        BufferHandle ShadowUBOs[RHISettings::FRAMES_IN_FLIGHT];
        ImageHandle WhiteImage;
        ImageHandle ParticleDefaultImage; // Soft round particle, used by emitters without a texture

        ImageHandle MainPassColorImage;
        ImageHandle MainPassDepthImage;
        ImageHandle AOImage;       // R8, AO resolution, 1.0 = unoccluded
        ImageHandle AOLinearDepth; // R32F, AO resolution, positive view space depth
        ImageHandle BloomImage;    // Half res, final (top) mip of the bloom upsample chain
        ImageHandle UIOverlayImage;
        ImageHandle FinalImage;
        ImageHandle ShadowAtlas;     // D16, cascades side by side (ShadowPass)
        Uint ShadowAtlasVersion = 0; // Bumped when the atlas is recreated (resolution/cascade count change), samplers rewrite their descriptors

        // Spot + point light shadows (LocalShadowPass, desktop only: null on Android)
        LocalShadowSettings LocalShadows = LocalShadowSettings::Default(PLATFORM_RENDER_PROFILE);
        ImageHandle LocalShadowAtlas;
        Uint LocalShadowAtlasVersion = 0;
        BufferHandle LocalShadowUBOs[RHISettings::FRAMES_IN_FLIGHT];

        OcclusionSettings Occlusion = OcclusionSettings::Default(PLATFORM_RENDER_PROFILE);

        // Baked indirect light: the scene's LIGHTING_DATA (Renderer::SubmitLightingData), null without one
        ProbeSettings Probes = ProbeSettings::Default(PLATFORM_RENDER_PROFILE);
        const LightingData* BakedLighting = nullptr;

        // Skinning palettes of the frame (SkinMatrices), uploaded by the Renderer once per graph before the passes prepare
        BufferHandle SkinBuffers[RHISettings::FRAMES_IN_FLIGHT];
        Uint SkinBufferCapacity[RHISettings::FRAMES_IN_FLIGHT] = {}; // In SkinMatrix entries
        Uint SkinBufferVersion[RHISettings::FRAMES_IN_FLIGHT] = {};  // Bumped when a frame's buffer is recreated, passes rewrite their descriptors

        // Last frame's palettes, same offsets as SkinMatrices (VelocityPass only: uploaded while TAA runs, desktop only)
        BufferHandle PrevSkinBuffers[RHISettings::FRAMES_IN_FLIGHT];
        Uint PrevSkinBufferCapacity[RHISettings::FRAMES_IN_FLIGHT] = {};
        Uint PrevSkinBufferVersion[RHISettings::FRAMES_IN_FLIGHT] = {};

        FramebufferHandle PostProcessFramebuffer;
        FramebufferHandle UIOverlayFramebuffer;
        FramebufferHandle MainPassFramebuffer;

        SamplerHandle DefaultSampler;
        SamplerHandle TextSampler;
        SamplerHandle PointClampSampler;
        SamplerHandle LinearClampSampler;

        PipelineHandle MaterialPipeline; // TODO: Remove this (It is currently GeometryPassPipeline(set by GeometryPass::Setup))

        //Shadow Settings
        ShadowSettings ShadowSettings_ = ShadowSettings::Default(PLATFORM_RENDER_PROFILE);

        // GI & skybox
        Environnment Env;

        // Environment lighting, set by the Renderer before the graph executes (EnvironmentMap: the main one, or an isolated view's own)
        ReflectionSettings Reflections = ReflectionSettings::Default(PLATFORM_RENDER_PROFILE);
        ImageHandle EnvironmentMap;           // GGX prefiltered cube, mip = roughness * EnvironmentMaxLod
        ImageHandle IrradianceMap;            // Diffuse cube
        SamplerHandle EnvironmentSampler;
        float EnvironmentMaxLod = 0.0f;
        Uint EnvironmentVersion = 0;          // Bumped when the maps swap or are recreated, samplers rewrite their descriptors
        bool HasEnvironmentMap = false;       // Baked from this frame's environment: false = reflections off, the ambient colors light the scene
        ImageHandle DFGLut;                   // Full PBR's split sum LUT (DFGLut.hpp), shared by every graph. Null where !FULL_PBR_AVAILABLE

        LightingSettings Lighting = LightingSettings::Default(PLATFORM_RENDER_PROFILE);
        ParticleSettings Particles = ParticleSettings::Default(PLATFORM_RENDER_PROFILE);
        ParticleStats ParticleStatistics; // Written by the scene each frame
        AnimationSettings Animation = AnimationSettings::Default(PLATFORM_RENDER_PROFILE);
        AnimationStats AnimationStatistics;

        // Screen Space options
        PostProcessSettings PostProcessSettings_;
        AmbientOcclusionSettings AOSettings = AmbientOcclusionSettings::Default(PLATFORM_RENDER_PROFILE);
        BloomSettings Bloom = BloomSettings::Default(PLATFORM_RENDER_PROFILE);
        bool HasSceneGeometry = false; // 3D draws survived culling this frame (GeometryPass::Prepare), reset by RenderGraph::Execute

        // CMD lists
        Vector<MeshSubmitCmd> MeshList;
        Vector<LightSubmitCmd> LightList;
        Vector<QuadSubmitCmd> QuadList;
        Vector<LineSubmitCmd> LineList;
        Vector<TextSubmitCmd> TextList;
        Vector<ParticleRecord> ParticleList;            // Renderer::SubmitParticles
        Vector<ParticleEmitterCmd> ParticleEmitterList; // One per submitted emitter, records are contiguous per emitter
        Vector<SkinMatrix> SkinMatrices;                 // Palettes of the skinned meshes in MeshList (MeshSubmitCmd::SkinOffset)
        Vector<SkinMatrix> PrevSkinMatrices;             // Parallel to SkinMatrices while TAA runs, empty otherwise
        Vector<MotionSubmitCmd> MotionList;              // While TAA runs: meshes that moved, skinned ones always

        // UI
        bool ShowUI = true;
        glm::vec2 UIResolution = { 0.0f, 0.0f }; // Size the UI was laid out at, 0 = ScreenWidth/Height (Editor views share one layout)
        Vector<UISpriteCmd> UISpriteList;
        Vector<TextSubmitCmd> UITextList;
        Vector<UIDrawItem> UIDrawOrder;
        Vector<glm::vec4> UIClipRects; // (minX, minY, maxX, maxY) pixels

        // Screen space effects only run when the main pass has something for them, a UI only scene skips them (PostProcess composites what ran)
        bool RunsAO() const { return AOSettings.Enable && HasSceneGeometry; }
        bool RunsBloom() const { return Bloom.Enable && Bloom.Intensity > 0.0f && HasMainPassContent(); }
        bool HasMainPassContent() const // 3D, sky, sprites/text/lines or particles
        {
            return HasSceneGeometry || (Env.HasEnvironment && Env.ShowSky) || !QuadList.empty() || !TextList.empty() || !LineList.empty() || !ParticleEmitterList.empty();
        }

        // Size of the scene targets (main pass, AO, bloom) for a given output size
        glm::uvec2 GetSceneSize(Uint outputWidth, Uint outputHeight) const
        {
            const float scale = glm::clamp(RenderScale, RenderScaleSettings::MIN_SCALE, RenderScaleSettings::MAX_SCALE);
            return glm::max(glm::uvec2(glm::vec2(static_cast<float>(outputWidth), static_cast<float>(outputHeight)) * scale + 0.5f), glm::uvec2(1));
        }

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
            PrevSkinMatrices.clear();
            MotionList.clear();

            UISpriteList.clear();
            UITextList.clear();
            UIDrawOrder.clear();
            UIClipRects.clear();
        }
    };
}
