// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Graphics/RHI/RHIHandle.hpp"
#include "Surge/Graphics/RHI/RHIDescs.hpp"
#include "Surge/Graphics/RHI/RHISettings.hpp"
#include "Surge/Graphics/Sky/SkyAtmosphere.hpp"
#include <array>

namespace Surge
{
    // (Rid) Images the passes hand to each other through the graph. Passes declare the slots they read and write, the graph derives every
    // barrier and store op from the passes that run this frame. An image may be rebuilt (new handle or new view), its slot never changes
    enum class GraphImage : uint8_t
    {
        MAIN_COLOR,         // Scene color at scene size (render scale), a graph target
        MAIN_DEPTH,         // Scene depth, a graph target: lazily allocated (transient, never stored) while no pass may sample it
        SHADOW_ATLAS,       // ShadowPass, D16 cascades side by side
        LOCAL_SHADOW_ATLAS, // LocalShadowPass (desktop), D16 tiles
        ANTI_ALIASED_COLOR, // SMAAPass (desktop), MAIN_COLOR with smooth edges: what Bloom and PostProcess sample on the frames it ran
        AO,                 // AmbientOcclusionPass, R8, 1 = unoccluded
        AO_LINEAR_DEPTH,    // AmbientOcclusionPass, R32F positive view depth
        BLOOM,              // BloomPass, top mip of the upsample chain
        OUTPUT,             // The graph's output at output size: FinalImage offscreen, the swapchain when the graph presents (no image then)
        COUNT
    };

    using GraphImageMask = uint32_t;
    static_assert(static_cast<uint32_t>(GraphImage::COUNT) <= 32, "GraphImageMask holds one bit per slot");
    constexpr GraphImageMask ImageBit(GraphImage image) { return 1u << static_cast<uint32_t>(image); }
    inline constexpr Uint GRAPH_IMAGE_COUNT = static_cast<Uint>(GraphImage::COUNT);

    inline const char* GraphImageToString(GraphImage image)
    {
        switch(image)
        {
            case GraphImage::MAIN_COLOR:         return "MainColor";
            case GraphImage::MAIN_DEPTH:         return "MainDepth";
            case GraphImage::SHADOW_ATLAS:       return "ShadowAtlas";
            case GraphImage::LOCAL_SHADOW_ATLAS: return "LocalShadowAtlas";
            case GraphImage::ANTI_ALIASED_COLOR: return "AntiAliasedColor";
            case GraphImage::AO:                 return "AO";
            case GraphImage::AO_LINEAR_DEPTH:    return "AOLinearDepth";
            case GraphImage::BLOOM:              return "Bloom";
            case GraphImage::OUTPUT:             return "Output";
            case GraphImage::COUNT:              break;
        }
        return "Unknown";
    }

    enum class GraphTargetSize : uint8_t
    {
        SCENE, // Output size x render scale (FrameBlackboard::GetSceneSize)
        OUTPUT // The window, or the Editor view
    };

    // A render target the graph creates, resizes and destroys for the pass that declares it (RenderPass::DeclareTarget). Passes that draw into it inside the graph's render passes list it in their attachments, consecutive ones share one render pass
    struct GraphTargetDesc
    {
        GraphImage Slot = GraphImage::COUNT;
        ImageFormat Format = ImageFormat::RGBA8_UNORM;
        GraphTargetSize Size = GraphTargetSize::SCENE;
        std::array<float, 4> ClearColor = { 0.0f, 0.0f, 0.0f, 1.0f };
        bool LazyWhenUnread = false; // Lazily allocated transient attachment while no pass may sample it (zero DRAM on tilers)
        const char* DebugName = "";

        bool IsDepth() const { return Format == ImageFormat::D32_SFLOAT || Format == ImageFormat::D16_UNORM; }
    };

    // GPU resources of one graph: the image slots, the graph's framebuffers and what the Renderer shares between graphs
    struct GraphResources
    {
        ImageHandle Get(GraphImage image) const { return Images[static_cast<size_t>(image)]; }
        bool IsSampleable(GraphImage image) const { return (Sampleable & ImageBit(image)) != 0 && !Get(image).IsNull(); }

        // Publishes a pass's image. A new handle bumps Version, a rebuild that keeps its handle (Resize/RecreateImage: new view) calls MarkChanged
        void Set(GraphImage image, ImageHandle handle)
        {
            ImageHandle& slot = Images[static_cast<size_t>(image)];
            if(slot != handle)
            {
                slot = handle;
                MarkChanged();
            }
        }
        void MarkChanged() { Version++; }

        std::array<ImageHandle, GRAPH_IMAGE_COUNT> Images = {};
        GraphImageMask Sampleable = ~0u; // A lazily allocated target clears its bit while it can't be sampled
        Uint Version = 0;                // Any slot's image or view changed: passes sampling the slots rewrite their descriptors

        // The graph's render passes, for creating pipelines (the graph picks a store op variant each frame, all are render pass compatible)
        FramebufferHandle MainFramebuffer;   // MAIN_COLOR + MAIN_DEPTH
        FramebufferHandle OutputFramebuffer; // OUTPUT offscreen, null when the graph presents (pipelines target the swapchain)

        // Shared by every graph (created by the Renderer)
        BufferHandle FrameUBOs[RHISettings::FRAMES_IN_FLIGHT]; // The graph's own camera
        BufferHandle FirstPersonFrameUBOs[RHISettings::FRAMES_IN_FLIGHT]; // The same for FrameCamera::FirstPerson, only written while it is Enabled
        ImageHandle WhiteImage;
        ImageHandle ParticleDefaultImage; // Soft round particle, used by emitters without a texture
        ImageHandle DFGLut;               // Full PBR's split sum LUT (DFGLut.hpp). Null where !FULL_PBR_AVAILABLE
        SamplerHandle DefaultSampler;
        SamplerHandle TextSampler;
        SamplerHandle PointClampSampler;
        SamplerHandle LinearClampSampler;
        PipelineHandle MaterialPipeline; // TODO: Remove this (It is currently GeometryPassPipeline(set by GeometryPass::Setup))

        // Shadows: atlases keep their handles when resized, these bump instead (GeometryPass rewrites its bindings: new image view)
        BufferHandle ShadowUBOs[RHISettings::FRAMES_IN_FLIGHT];
        Uint ShadowAtlasVersion = 0;
        BufferHandle LocalShadowUBOs[RHISettings::FRAMES_IN_FLIGHT]; // Desktop only
        Uint LocalShadowAtlasVersion = 0;

        // Skinning palettes of the frame, uploaded by the Renderer once per graph before the passes prepare
        BufferHandle SkinBuffers[RHISettings::FRAMES_IN_FLIGHT];
        Uint SkinBufferCapacity[RHISettings::FRAMES_IN_FLIGHT] = {}; // In SkinMatrix entries
        Uint SkinBufferVersion[RHISettings::FRAMES_IN_FLIGHT] = {};  // Bumped when a frame's buffer is recreated, passes rewrite their descriptors

        // This frame's cloth vertices, one buffer for every graph, set by the Renderer. Null while nothing submits cloth
        BufferHandle ClothBuffer;

        // Environment lighting, set by the Renderer before the graph executes (EnvironmentMap: the main one, or an isolated view's own)
        ImageHandle EnvironmentMap;  // GGX prefiltered cube, mip = roughness * EnvironmentMaxLod
        ImageHandle IrradianceMap;   // Diffuse cube
        SamplerHandle EnvironmentSampler;
        ImageHandle SkyViewLut;      // The sky's color by direction (SkyLut, the environment map's): what SkyPass draws
        ImageHandle CloudNoise;
        SamplerHandle SkyViewSampler;
        SamplerHandle CloudNoiseSampler;
        Sky::Horizon SkyHorizon;     // What fog colored by the sky looks like (SkyLut)
        float EnvironmentMaxLod = 0.0f;
        Uint EnvironmentVersion = 0;    // Bumped when the maps swap or are recreated, samplers rewrite their descriptors
        bool HasEnvironmentMap = false; // Baked from this frame's environment: false = reflections off, the ambient colors light the scene

        // Real-time GI probes (GlobalIllumination, Full PBR set 2 bindings 11-14), set by the Renderer before the graph executes. Never null:
        // 1x1 placeholders + a UBO saying "off" while there is no volume (and always in isolated views)
        BufferHandle GIVolumeUBOs[RHISettings::FRAMES_IN_FLIGHT];
        ImageHandle GIIrradiance;  // Octahedral irradiance per probe, 8x8 texel tiles with a border
        ImageHandle GIDistance;    // Mean distance + its square per probe, 16x16 texel tiles with a border
        ImageHandle GIProbeData;   // One texel per probe: relocation offset + state
        SamplerHandle GISampler;
        Uint GIVersion = 0;        // Bumped when any of them is recreated, GeometryPass rewrites its bindings
        Uint GIProbeCount = 0;     // Probes of the active volume, 0 = none (GIProbeViewPass draws one sphere each)
    };
}
