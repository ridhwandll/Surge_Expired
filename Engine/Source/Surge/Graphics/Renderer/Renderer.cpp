// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Surge/Graphics/Renderer/Renderer.hpp"
#include "Surge/Core/Core.hpp"
#include "Surge/Core/Profiler.hpp"
#include "Surge/Graphics/RHI/RHI.hpp"
#include "Surge/Graphics/RenderGraph/Passes/Renderer2DPass.hpp"
#include "Surge/Graphics/RenderGraph/Passes/GeometryPass.hpp"
#include "Surge/Graphics/RenderGraph/Passes/PostProcessPass.hpp"
#include "Surge/Graphics/RenderGraph/Passes/SwapchainPass.hpp"
#include "Surge/Graphics/RenderGraph/Passes/SkyPass.hpp"
#include "Surge/Graphics/RenderGraph/Passes/TransparentPass.hpp"
#include "Surge/Graphics/RenderGraph/Passes/ShadowPass.hpp"
#include "Surge/Graphics/RenderGraph/Passes/UIOverlayPass.hpp"
#include "Surge/Graphics/RenderGraph/Passes/AmbientOcclusionPass.hpp"
#include "Surge/Graphics/RenderGraph/Passes/BloomPass.hpp"
#include "Surge/Graphics/RenderGraph/Passes/ParticlePass.hpp"
#include "Surge/Graphics/RenderGraph/Passes/SMAAPass.hpp"
#include "Surge/Graphics/RenderGraph/Passes/LocalShadowPass.hpp"
#include "Surge/Graphics/RenderGraph/Passes/GIProbeViewPass.hpp"
#include "Surge/Graphics/Renderer/DFGLut.hpp"

#include "Surge/Graphics/UISystem/UIManager.hpp"
#include "Surge/Asset/Format/Font/FontFormat.hpp"
#include "Surge/Core/Input/Input.hpp"
#include <chrono>

#define ENGINE_SHADER_PATH "Engine/Assets/Shaders"

namespace Surge
{
    static constexpr Uint INITIAL_SKIN_MATRIX_CAPACITY = 256; // 12 KB per frame in flight, grows on demand

    // Appends a palette to a blackboard's skin matrices, INVALID_SKIN_OFFSET past the frame's budget
    static Uint PushPalette(FrameBlackboard& blackBoard, const SkinMatrix* palette, Uint paletteSize)
    {
        const size_t used = blackBoard.Submissions.SkinMatrices.size();
        if(paletteSize == 0 || used + paletteSize > blackBoard.Settings.Animation.MaxSkinMatrices)
        {
            blackBoard.Stats.Animation.OverBudget++;
            return INVALID_SKIN_OFFSET;
        }

        blackBoard.Submissions.SkinMatrices.insert(blackBoard.Submissions.SkinMatrices.end(), palette, palette + paletteSize); // Capacity is kept across frames
        return static_cast<Uint>(used);
    }

    void Renderer::Initialize(Window* window, const ClientOptions& clientOptions)
    {
        SURGE_PROFILE_FUNC("Renderer::Initialize()");

        mWindow = window;
        mImGuiEnabled = clientOptions.EnableImGui;
        RHISettings::RENDER_TO_SWAPCHAIN = clientOptions.RenderFinalImageToSwapchian;

        mShaderManager.Initialize(ENGINE_SHADER_PATH);
        mShaderManager.Load("Renderer2D.glsl");
        mShaderManager.Load("Renderer2DLine.glsl");
        mShaderManager.Load("Renderer2DText.glsl");
        mShaderManager.Load("UI.glsl");
        mShaderManager.Load("Renderer3D.glsl");
        mShaderManager.Load("PostProcess.glsl");
        mShaderManager.Load("Sky.glsl");
        mShaderManager.Load("SkyTransmittance.glsl");
        mShaderManager.Load("SkyMultiScattering.glsl");
        mShaderManager.Load("SkyView.glsl");
        mShaderManager.Load("CloudNoise.glsl");
        mShaderManager.Load("Shadow.glsl");
        mShaderManager.Load("ShadowCutout.glsl");
        mShaderManager.Load("ShadowCutoutSkinned.glsl");
        mShaderManager.Load("AOLinearDepth.glsl");
        mShaderManager.Load("GTAO.glsl");
        mShaderManager.Load("AOBlur.glsl");
        mShaderManager.Load("Bloom.glsl");
        mShaderManager.Load("BloomCompute.glsl", ShaderType::COMPUTE);
        mShaderManager.Load("Particle.glsl");
        mShaderManager.Load("Renderer3DSkinned.glsl");
        mShaderManager.Load("ShadowSkinned.glsl");
        mShaderManager.Load("EnvironmentCapture.glsl");
        mShaderManager.Load("EnvironmentFilter.glsl");
        if constexpr(FULL_PBR_AVAILABLE) // Desktop only: Android never reads these files
        {
            mShaderManager.Load("Renderer3DPBR.glsl");
            mShaderManager.Load("Renderer3DSkinnedPBR.glsl");
            mShaderManager.Load("PostProcessPBR.glsl");
            mShaderManager.Load("SMAAEdges.glsl");
            mShaderManager.Load("SMAAWeights.glsl");
            mShaderManager.Load("SMAABlend.glsl");
            mShaderManager.Load("DDGITrace.glsl", ShaderType::COMPUTE);
            mShaderManager.Load("DDGIBlend.glsl", ShaderType::COMPUTE);
            mShaderManager.Load("DDGIProbes.glsl");
        }

        mRHI = CreateScope<GraphicsRHI>();
        mRHI->Initialize(window, clientOptions.EnableImGui);

        FrameBlackboard& blackBoard = mMainRenderGraph.GetBlackboard();

        //Sampler
        {
            SamplerDesc samplerDesc = {};
            samplerDesc.DebugName = "DefaultSampler";
            samplerDesc.Min = FilterMode::NEAREST; // We set to NEAREST as Rendergraph Passes uses this internally
            samplerDesc.Mag = FilterMode::NEAREST;
            samplerDesc.Mip = MipmapMode::LINEAR;
            samplerDesc.WrapU = WrapMode::REPEAT;
            samplerDesc.WrapV = WrapMode::REPEAT;
            samplerDesc.Anisotropy = true;
            samplerDesc.MaxAniso = 4;
            blackBoard.Resources.DefaultSampler = mRHI->CreateSampler(samplerDesc);
        }
        {
            SamplerDesc samplerDesc = {};
            samplerDesc.DebugName = "TextSampler";
            samplerDesc.Min = FilterMode::LINEAR;
            samplerDesc.Mag = FilterMode::LINEAR;
            samplerDesc.Mip = MipmapMode::NEAREST;
            samplerDesc.WrapU = WrapMode::CLAMP;
            samplerDesc.WrapV = WrapMode::CLAMP;
            blackBoard.Resources.TextSampler = mRHI->CreateSampler(samplerDesc);
        }
        {
            SamplerDesc samplerDesc = {};
            samplerDesc.DebugName = "PointClampSampler";
            samplerDesc.Min = FilterMode::NEAREST;
            samplerDesc.Mag = FilterMode::NEAREST;
            samplerDesc.Mip = MipmapMode::NEAREST;
            samplerDesc.WrapU = WrapMode::CLAMP;
            samplerDesc.WrapV = WrapMode::CLAMP;
            blackBoard.Resources.PointClampSampler = mRHI->CreateSampler(samplerDesc);
        }
        {
            SamplerDesc samplerDesc = {};
            samplerDesc.DebugName = "LinearClampSampler";
            samplerDesc.Min = FilterMode::LINEAR;
            samplerDesc.Mag = FilterMode::LINEAR;
            samplerDesc.Mip = MipmapMode::NEAREST;
            samplerDesc.WrapU = WrapMode::CLAMP;
            samplerDesc.WrapV = WrapMode::CLAMP;
            blackBoard.Resources.LinearClampSampler = mRHI->CreateSampler(samplerDesc);
        }

        Byte whitePixel[] = { 255, 255, 255, 255 };
        ImageDesc texDesc = {};
        texDesc.Width = 1;
        texDesc.Height = 1;
        texDesc.Format = ImageFormat::RGBA8_UNORM;
        texDesc.Usage = ImageUsage::SAMPLED | ImageUsage::TRANSFER_DST;
        texDesc.DebugName = "WhiteTexture";
        texDesc.InitialData = whitePixel;
        texDesc.GenerateImGuiID = true;
        texDesc.DataSize = sizeof(whitePixel);
        texDesc.Sampler = blackBoard.Resources.DefaultSampler;
        blackBoard.Resources.WhiteImage = mRHI->CreateImage(texDesc);

        // Default particle: white with a soft round alpha falloff
        {
            constexpr Uint size = 64;
            Vector<Byte> pixels(size * size * 4);
            for(Uint y = 0; y < size; y++)
            {
                for(Uint x = 0; x < size; x++)
                {
                    const glm::vec2 p = (glm::vec2(static_cast<float>(x), static_cast<float>(y)) + 0.5f) / static_cast<float>(size) * 2.0f - 1.0f;
                    const float falloff = glm::clamp(1.0f - glm::length(p), 0.0f, 1.0f);
                    Byte* pixel = &pixels[(y * size + x) * 4];
                    pixel[0] = pixel[1] = pixel[2] = 255;
                    pixel[3] = static_cast<Byte>(falloff * falloff * (3.0f - 2.0f * falloff) * 255.0f + 0.5f);
                }
            }

            ImageDesc particleDesc = {};
            particleDesc.Width = size;
            particleDesc.Height = size;
            particleDesc.Format = ImageFormat::RGBA8_UNORM;
            particleDesc.Usage = ImageUsage::SAMPLED | ImageUsage::TRANSFER_DST;
            particleDesc.DebugName = "ParticleDefaultTexture";
            particleDesc.InitialData = pixels.data();
            particleDesc.DataSize = static_cast<Uint>(pixels.size());
            particleDesc.Sampler = blackBoard.Resources.LinearClampSampler;
            blackBoard.Resources.ParticleDefaultImage = mRHI->CreateImage(particleDesc);
        }

        CreateFrameUBOs(blackBoard, "FrameUBO");
        CreateSkinBuffers(blackBoard, "SkinMatrices");

        // Before the passes set up: GeometryPass binds it in the Full PBR lighting set. Built once, every graph shares it
        if constexpr(FULL_PBR_AVAILABLE)
            blackBoard.Resources.DFGLut = DFGLut::Create(*mRHI, blackBoard.Resources.LinearClampSampler);

        // Before the passes set up: GeometryPass writes the maps into its descriptor sets
        mEnvironmentMap.Initialize(mRHI.get(), mShaderManager, blackBoard.Settings.Reflections.Resolution, "Environment");
        mEnvironmentMap.WriteTo(blackBoard);
        mGlobalIllumination.Initialize(mRHI.get(), mShaderManager);
        mDefaultGIQuality = GlobalIllumination::PickQuality(mRHI->GetStats());
        mGlobalIllumination.SetQuality(mDefaultGIQuality);
        mGlobalIllumination.WriteTo(blackBoard);

        AddScenePasses(mMainRenderGraph, true);
        mMainRenderGraph.AddPass<SwapchainPass>();
        mMainRenderGraph.Setup(MakeGraphContext(RHISettings::RENDER_TO_SWAPCHAIN)); // Player: PostProcess + UI draw into the swapchain
        mMainRenderGraph.Compile();

        mUIManager.Initialize();
    }

    void Renderer::AddScenePasses(RenderGraph& graph, bool withUI)
    {
        graph.AddPass<ShadowPass>();
        if constexpr(FULL_PBR_AVAILABLE)
            graph.AddPass<LocalShadowPass>();  // Desktop only, before GeometryPass: it sets the lights' ShadowIndex and creates the atlas set 2 binds
        GeometryPass* geometry = graph.AddPass<GeometryPass>();
        if constexpr(FULL_PBR_AVAILABLE)
            graph.AddPass<GIProbeViewPass>(); // Desktop only debug view, in GeometryPass's render pass before the sky fills the far plane
        graph.AddPass<SkyPass>();
        graph.AddPass<TransparentPass>(*geometry); // Over the sky, under the sprites and the particles
        graph.AddPass<Renderer2DPass>();
        graph.AddPass<ParticlePass>();         // After the opaque passes: no depth writes, premultiplied alpha
        if constexpr(FULL_PBR_AVAILABLE)
            graph.AddPass<SMAAPass>();         // Desktop only, over the finished scene color, before PostProcessPass (consumes the anti-aliased one)
        graph.AddPass<AmbientOcclusionPass>(); // After GeometryPass (needs MainPassDepthImage), before PostProcessPass (consumes AOImage)
        graph.AddPass<BloomPass>();            // After GeometryPass (needs MainPassColorImage), before PostProcessPass (consumes BloomImage)
        graph.AddPass<PostProcessPass>();
        if(withUI)
            graph.AddPass<UIOverlayPass>();
    }

    RenderGraphContext Renderer::MakeGraphContext(bool outputIsSwapchain)
    {
        RenderGraphContext context;
        context.RHI = mRHI.get();
        context.Shaders = &mShaderManager;
        context.TextSampler = mMainRenderGraph.GetBlackboard().Resources.TextSampler;
        context.WindowSize = mWindow->GetSize();
        context.ImGuiEnabled = mImGuiEnabled;
        context.DeferToFrameEnd = &Core::AddFrameEndCallback;
        context.OutputIsSwapchain = outputIsSwapchain;
        return context;
    }

    void Renderer::BeginFrame(const glm::mat4& viewMatrix, const glm::mat4& projectionMatrix, const glm::vec2& cameraNearFar, const FirstPersonCamera& firstPerson)
    {
        SURGE_PROFILE_FUNC("Renderer::BeginFrame(Camera)");
        FrameBlackboard& blackBoard = mMainRenderGraph.GetBlackboard();
        blackBoard.Submissions.Env.HasEnvironment = false; //SHOULD we do it here? Seems hacky

        // Camera setup
        if (!RHISettings::RENDER_TO_SWAPCHAIN)
        {
            blackBoard.Camera.ScreenWidth = mScreenSize.x;
            blackBoard.Camera.ScreenHeight = mScreenSize.y;

            // The main scene isn't drawn, its screen size only feeds the UI layout: the view that shows the UI decides it
            const RenderView* uiView = mMainRenderGraph.IsSceneEnabled() ? nullptr : FindView(mUIView);
            if(uiView && uiView->Size.x > 0 && uiView->Size.y > 0)
            {
                blackBoard.Camera.ScreenWidth = static_cast<float>(uiView->Size.x);
                blackBoard.Camera.ScreenHeight = static_cast<float>(uiView->Size.y);
            }
        }
        else
        {
            glm::vec2 windowSize = mWindow->GetSize();
            blackBoard.Camera.ScreenWidth = windowSize.x; blackBoard.Camera.ScreenHeight = windowSize.y;
        }

        blackBoard.Camera.View = viewMatrix;
        blackBoard.Camera.Projection = projectionMatrix;
        blackBoard.Camera.ViewProjection = blackBoard.Camera.Projection * blackBoard.Camera.View;
        blackBoard.Camera.InverseViewProjection = glm::inverse(blackBoard.Camera.ViewProjection);
        blackBoard.Camera.Position = glm::inverse(viewMatrix)[3];
        blackBoard.Camera.NearFar = cameraNearFar;
        blackBoard.Camera.Right = { viewMatrix[0][0], viewMatrix[1][0], viewMatrix[2][0] };
        blackBoard.Camera.Up = { viewMatrix[0][1], viewMatrix[1][1], viewMatrix[2][1] };
        blackBoard.Camera.Frustum_.Extract(blackBoard.Camera.ViewProjection);
        blackBoard.Camera.FirstPerson = firstPerson;

        mCurrentFrameCtx = mRHI->BeginFrame();
    }

    void Renderer::CreateFrameUBOs(FrameBlackboard& blackBoard, const String& debugName)
    {
        BufferDesc desc = {};
        desc.Usage = BufferUsage::UNIFORM;
        desc.HostVisible = true;
        desc.Size = sizeof(FrameUBO);
        for(Uint i = 0; i < RHISettings::FRAMES_IN_FLIGHT; i++)
        {
            desc.DebugName = debugName;
            blackBoard.Resources.FrameUBOs[i] = mRHI->CreateBuffer(desc);
            desc.DebugName = debugName + " (first person)";
            blackBoard.Resources.FirstPersonFrameUBOs[i] = mRHI->CreateBuffer(desc);
        }
    }

    void Renderer::DestroyFrameUBOs(FrameBlackboard& blackBoard)
    {
        for(Uint i = 0; i < RHISettings::FRAMES_IN_FLIGHT; i++)
        {
            mRHI->DestroyBuffer(blackBoard.Resources.FrameUBOs[i]);
            mRHI->DestroyBuffer(blackBoard.Resources.FirstPersonFrameUBOs[i]);
        }
    }

    void Renderer::UploadFrameUBOs(const FrameBlackboard& blackBoard)
    {
        const FrameCamera& camera = blackBoard.Camera;
        const Sky::FogParams fog = Sky::GetFog(blackBoard.Submissions.Env, blackBoard.Resources.SkyHorizon, camera.Position);

        FrameUBO data = {};
        data.View = camera.View;
        data.ViewProjection = camera.ViewProjection;
        data.InverseViewProjection = camera.InverseViewProjection;
        data.CameraPos = camera.Position;
        data.FogHeightFalloff = fog.HeightFalloff;
        data.FogColor = fog.Color;
        data.FogGlow = fog.Glow;
        data.FogSun = fog.Sun;
        mRHI->UploadBuffer(blackBoard.Resources.FrameUBOs[mCurrentFrameCtx.FrameIndex], &data, sizeof(FrameUBO));

        // The same frame through the first person camera: the mesh shaders read it like any other, so light, fog and shadows stay those of
        // where the hands really are
        if(!camera.FirstPerson.Enabled)
            return;
        data.View = camera.FirstPerson.View;
        data.ViewProjection = camera.FirstPerson.Projection * camera.FirstPerson.View;
        data.InverseViewProjection = glm::inverse(data.ViewProjection);
        data.CameraPos = glm::inverse(camera.FirstPerson.View)[3];
        mRHI->UploadBuffer(blackBoard.Resources.FirstPersonFrameUBOs[mCurrentFrameCtx.FrameIndex], &data, sizeof(FrameUBO));
    }

    void Renderer::EndFrame()
    {
        SURGE_PROFILE_FUNC("Renderer::EndFrame()");
        const bool timed = mCPUTiming;
        const std::chrono::steady_clock::time_point start = timed ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point();
        const float waitBefore = timed ? mRHI->GetStats().CPUWaitMilliseconds : 0.0f;

        mUIManager.ExtractRenderData(mMainRenderGraph.GetBlackboard());

        // Outside of any render pass, before every graph that samples the maps. Records nothing while the environment stays the same
        FrameBlackboard& mainBlackBoard = mMainRenderGraph.GetBlackboard();
        mEnvironmentMap.Update(mCurrentFrameCtx, mainBlackBoard.Submissions.Env, mainBlackBoard.Settings.Reflections);
        mEnvironmentMap.WriteTo(mainBlackBoard);
        if constexpr(FULL_PBR_AVAILABLE)
        {
            // After the environment (missed rays read its maps), once for every graph. The Editor's overlay meshes block no light
            const Uint sceneMeshes = static_cast<Uint>(mOverlayMark.Set ? mOverlayMark.Meshes : mainBlackBoard.Submissions.MeshList.size());
            mGlobalIllumination.Update(mCurrentFrameCtx, mainBlackBoard, sceneMeshes);
            mGlobalIllumination.WriteTo(mainBlackBoard);
        }
        UploadFrameUBOs(mainBlackBoard); // After the scene submitted its environment: the fog is in it

        UploadClothVertices();
        if(!mViews.empty())
            ExecuteViews();

        if(mMainRenderGraph.IsSceneEnabled()) // The Editor only draws the scene through its views
            UploadSkinMatrices(mMainRenderGraph.GetBlackboard());
        mRHI->CmdBeginGPUScope(mCurrentFrameCtx, "Main Graph");
        mMainRenderGraph.Execute(mCurrentFrameCtx);
        mRHI->CmdEndGPUScope(mCurrentFrameCtx);

        mRHI->EndFrame(mCurrentFrameCtx); // Stops command buffer recording & presents image to swapchain
        if(timed)
        {
            const double waited = static_cast<double>(mRHI->GetStats().CPUWaitMilliseconds - waitBefore) * 0.001;
            mEndFrameCPUSeconds += std::max(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() - waited, 0.0);
        }

        const FrameBlackboard& blackBoard = mMainRenderGraph.GetBlackboard();
        mLastFrameCounts = { .Meshes = static_cast<Uint>(blackBoard.Submissions.MeshList.size()), .Lights = static_cast<Uint>(blackBoard.Submissions.LightList.size()),
                             .Sprites = static_cast<Uint>(blackBoard.Submissions.QuadList.size()), .Texts = static_cast<Uint>(blackBoard.Submissions.TextList.size()),
                             .UIItems = static_cast<Uint>(blackBoard.Submissions.UISpriteList.size() + blackBoard.Submissions.UITextList.size()) };
        mMainRenderGraph.ClearLists();
        mMainRenderGraph.GetBlackboard().Submissions.HasDirectionalLight = false; // Follows LightList: no sun next frame = no shadow cascades rendered
        mMainRenderGraph.GetBlackboard().Submissions.GIVolume.Active = false;      // Submitted every frame, like the environment
        mOverlayMark.Set = false;
    }

    const Ref<Font>& Renderer::GetEngineFont()
    {
        if(!mEngineFontLoaded)
        {
            mEngineFontLoaded = true;
            CookedFile file;
            FontSpecification spec;
            if(CookedFileIO::Read(EngineFont::COOKED_PATH, AssetType::FONT, FontBinary::VERSION, file) == CookedFileError::NONE)
            {
                Rapt0R::Reader payload = file.GetPayload();
                if(FontBinary::Read(payload, spec))
                {
                    mEngineFont = Font::Create(*this, std::move(spec));
                }
            }
            if(!mEngineFont)
                Log<Severity::Warn>("[Renderer] Engine UI font {} is missing, open the Editor once to cook it", EngineFont::COOKED_PATH);
        }
        return mEngineFont;
    }

    void Renderer::OnWindowResize(Uint width, Uint height)
    {
        mScreenSize = { width, height };
        mMainRenderGraph.OnWindowResize(width, height);
    }

    void Renderer::SubmitRenderSettings(const RenderSettings& settings)
    {
        if(mHasAppliedSettings && settings == mAppliedSettings)
            return;

        mAppliedSettings = settings;
        mHasAppliedSettings = true;

        // Passes compare these with what they built and rebuild their targets themselves (shadow atlas, AO targets, bloom chain),
        // the graph resizes its own on a render scale change
        FrameBlackboard& blackBoard = mMainRenderGraph.GetBlackboard();
        blackBoard.Settings = settings;
        if(mRenderProfile == RenderProfile::MOBILE) // Android, or the Editor previewing it: a profile copied from Desktop shows what a phone draws
        {
            blackBoard.Settings.Lighting.Shading = ShadingModel::MOBILE;
            blackBoard.Settings.AntiAliasing.Mode = AntiAliasingMode::OFF;
        }
        SetRenderScale(settings.RenderScale);
    }

    void Renderer::SetRenderScale(float scale)
    {
        // Every graph compares it with the scale its targets were built at and resizes the scene targets at the frame end
        // (views get it with the settings in ExecuteViews). The output keeps its size
        mMainRenderGraph.GetBlackboard().Settings.RenderScale = glm::clamp(scale, RenderScaleSettings::MIN_SCALE, RenderScaleSettings::MAX_SCALE);
    }

    void Renderer::SetMainSceneEnabled(bool enabled)
    {
        if(mMainRenderGraph.IsSceneEnabled() == enabled)
            return;

        mMainRenderGraph.SetSceneEnabled(enabled);

        // Unused targets shrink to a minimum while the views draw the scene (they still exist: the passes and their ImGui stay valid)
        constexpr Uint minimalSize = 64;
        const glm::uvec2 size = enabled ? glm::uvec2(mWindow->GetSize()) : glm::uvec2(minimalSize);
        mScreenSize = glm::max(size, glm::uvec2(1));
        mMainRenderGraph.Resize(mScreenSize.x, mScreenSize.y);
    }

    void Renderer::BeginEditorOverlay()
    {
        const FrameBlackboard& blackBoard = mMainRenderGraph.GetBlackboard();
        mOverlayMark.Meshes = blackBoard.Submissions.MeshList.size();
        mOverlayMark.Lights = blackBoard.Submissions.LightList.size();
        mOverlayMark.Quads = blackBoard.Submissions.QuadList.size();
        mOverlayMark.Lines = blackBoard.Submissions.LineList.size();
        mOverlayMark.Texts = blackBoard.Submissions.TextList.size();
        mOverlayMark.ParticleEmitters = blackBoard.Submissions.ParticleEmitterList.size();
        mOverlayMark.ParticleRecords = blackBoard.Submissions.ParticleList.size();
        mOverlayMark.Set = true;
    }

    ParticleSubmission Renderer::SubmitParticles(const ParticleEmitterCmd& cmd, Uint count, RenderViewID view)
    {
        FrameBlackboard* blackBoard = &mMainRenderGraph.GetBlackboard();
        if(view != INVALID_RENDER_VIEW)
        {
            blackBoard = FindIsolatedBlackboard(view);
            if(!blackBoard)
                return {};
        }

        // The emitter index is 16 bits in ParticleRecord
        if(count == 0 || blackBoard->Submissions.ParticleEmitterList.size() >= 0xFFFF)
            return {};

        ParticleSubmission submission;
        submission.EmitterIndex = static_cast<Uint>(blackBoard->Submissions.ParticleEmitterList.size());

        ParticleEmitterCmd& emitter = blackBoard->Submissions.ParticleEmitterList.emplace_back(cmd);
        emitter.FirstRecord = static_cast<Uint>(blackBoard->Submissions.ParticleList.size());
        emitter.RecordCount = count;
        blackBoard->Submissions.ParticleList.resize(blackBoard->Submissions.ParticleList.size() + count); // Capacity is kept across frames, no allocation after warm-up
        submission.Records = blackBoard->Submissions.ParticleList.data() + emitter.FirstRecord;
        return submission;
    }

    void Renderer::SubmitMesh(const glm::mat4& transform, const Mesh* mesh, bool dropShadow, RenderViewID view)
    {
        FrameBlackboard* blackBoard = FindIsolatedBlackboard(view);
        if(!blackBoard)
            return;

        if(!mesh->IsSkinned())
        {
            blackBoard->Submissions.MeshList.emplace_back(MeshSubmitCmd { transform, mesh, dropShadow });
            return;
        }

        const Vector<SkinMatrix>& palette = mesh->GetRestPalette();
        const Uint offset = PushPalette(*blackBoard, palette.data(), static_cast<Uint>(palette.size()));
        if(offset != INVALID_SKIN_OFFSET)
            blackBoard->Submissions.MeshList.emplace_back(MeshSubmitCmd { transform, mesh, dropShadow, offset, mesh->GetRestBounds() });
    }

    Uint Renderer::SubmitSkinnedMesh(const glm::mat4& transform, const Mesh* mesh, bool dropShadow, const SkinMatrix* palette, Uint paletteSize, const AABB& bounds, int hiddenSlot, MeshSubmitFlags flags)
    {
        FrameBlackboard& blackBoard = mMainRenderGraph.GetBlackboard();
        SG_ASSERT(mesh->IsSkinned() && paletteSize == mesh->GetSkeleton().GetPaletteSize(), "SubmitSkinnedMesh: the palette doesn't match the mesh's skeleton!");

        const Uint offset = PushPalette(blackBoard, palette, paletteSize);
        if(offset != INVALID_SKIN_OFFSET)
            blackBoard.Submissions.MeshList.emplace_back(MeshSubmitCmd { .Transform = transform, .Mesh_ = mesh, .DropShadow = dropShadow, .SkinOffset = offset, .SkinBounds = bounds, .Flags = flags, .MaterialSlot = hiddenSlot });
        return offset;
    }

    void Renderer::SubmitCloth(const Mesh* mesh, int materialSlot, const Vector<Vertex>& vertices, const AABB& worldBounds, Uint version, bool dropShadow, MeshSubmitFlags flags)
    {
        SG_ASSERT(mesh && !vertices.empty(), "[Renderer] SubmitCloth without a mesh or vertices");
        FrameSubmissions& submissions = mMainRenderGraph.GetBlackboard().Submissions;
        submissions.MeshList.emplace_back(MeshSubmitCmd { .Transform = glm::mat4(1.0f), .Mesh_ = mesh, .DropShadow = dropShadow, .SkinBounds = worldBounds,
                                                          .Flags = flags, .MaterialSlot = materialSlot, .ClothVertex = submissions.ClothVertexCount, .ClothVersion = version });
        const Uint count = static_cast<Uint>(vertices.size());
        submissions.ClothRanges.push_back({ vertices.data(), count });
        submissions.ClothVertexCount += count;
    }

    void Renderer::UploadClothVertices()
    {
        const FrameSubmissions& submissions = mMainRenderGraph.GetBlackboard().Submissions;
        if(submissions.ClothRanges.empty())
            return;

        SURGE_PROFILE_FUNC("Renderer::UploadClothVertices");
        const Uint frameIndex = mCurrentFrameCtx.FrameIndex;
        BufferHandle& buffer = mClothBuffers[frameIndex];
        Uint& capacity = mClothBufferCapacity[frameIndex];
        if(submissions.ClothVertexCount > capacity)
        {
            constexpr Uint INITIAL_CAPACITY = 1024;
            capacity = std::max(capacity, INITIAL_CAPACITY);
            while(capacity < submissions.ClothVertexCount)
                capacity *= 2;

            if(!buffer.IsNull())
                mRHI->DestroyBuffer(buffer); // Deferred
            BufferDesc desc = {};
            desc.Usage = BufferUsage::VERTEX;
            desc.HostVisible = true;
            desc.Size = static_cast<Uint>(sizeof(Vertex)) * capacity;
            desc.DebugName = std::format("ClothVertices Frame: {}", frameIndex);
            buffer = mRHI->CreateBuffer(desc);
        }

        Uint offset = 0;
        for(const ClothVertexRange& range : submissions.ClothRanges)
        {
            const Uint size = static_cast<Uint>(sizeof(Vertex)) * range.Count;
            mRHI->UploadBuffer(buffer, range.Vertices, size, offset);
            offset += size;
        }

        mMainRenderGraph.GetBlackboard().Resources.ClothBuffer = buffer;
        for(const Scope<RenderView>& view : mViews)
            view->Graph->GetBlackboard().Resources.ClothBuffer = buffer;
    }

    void Renderer::CreateSkinBuffers(FrameBlackboard& blackBoard, const String& debugName)
    {
        for(Uint i = 0; i < RHISettings::FRAMES_IN_FLIGHT; i++)
        {
            BufferDesc desc = {};
            desc.Usage = BufferUsage::STORAGE;
            desc.HostVisible = true;
            desc.Size = sizeof(SkinMatrix) * INITIAL_SKIN_MATRIX_CAPACITY;
            desc.DebugName = std::format("{} Frame: {}", debugName, i);
            blackBoard.Resources.SkinBuffers[i] = mRHI->CreateBuffer(desc);
            blackBoard.Resources.SkinBufferCapacity[i] = INITIAL_SKIN_MATRIX_CAPACITY;
        }
    }

    void Renderer::DestroySkinBuffers(FrameBlackboard& blackBoard)
    {
        for(Uint i = 0; i < RHISettings::FRAMES_IN_FLIGHT; i++)
        {
            mRHI->DestroyBuffer(blackBoard.Resources.SkinBuffers[i]);
        }
    }

    void Renderer::UploadSkinMatrices(FrameBlackboard& blackBoard)
    {
        const Uint count = static_cast<Uint>(blackBoard.Submissions.SkinMatrices.size());
        if(count == 0)
            return;

        const Uint frameIndex = mCurrentFrameCtx.FrameIndex;
        if(count > blackBoard.Resources.SkinBufferCapacity[frameIndex])
        {
            Uint capacity = blackBoard.Resources.SkinBufferCapacity[frameIndex];
            while(capacity < count)
                capacity *= 2;

            mRHI->DestroyBuffer(blackBoard.Resources.SkinBuffers[frameIndex]); // Deferred, the previous use of this frame slot has already retired
            BufferDesc desc = {};
            desc.Usage = BufferUsage::STORAGE;
            desc.HostVisible = true;
            desc.Size = sizeof(SkinMatrix) * capacity;
            desc.DebugName = std::format("SkinMatrices Frame: {}", frameIndex);
            blackBoard.Resources.SkinBuffers[frameIndex] = mRHI->CreateBuffer(desc);
            blackBoard.Resources.SkinBufferCapacity[frameIndex] = capacity;
            blackBoard.Resources.SkinBufferVersion[frameIndex]++; // The passes rewrite this frame's binding in Prepare
        }
        mRHI->UploadBuffer(blackBoard.Resources.SkinBuffers[frameIndex], blackBoard.Submissions.SkinMatrices.data(), static_cast<Uint>(sizeof(SkinMatrix) * count), 0);
    }

    void Renderer::SubmitLight(const Light& light, RenderViewID view)
    {
        FrameBlackboard* blackBoard = FindIsolatedBlackboard(view);
        if(!blackBoard)
            return;

        if(light.PositionType.w == (float)LightType::DIRECTIONAL)
        {
            blackBoard->Submissions.HasDirectionalLight = true; // Reset with the view's lists after it executed
            blackBoard->Submissions.DirectionalLightDir = glm::vec3(light.PositionType);
        }
        blackBoard->Submissions.LightList.emplace_back(LightSubmitCmd { light });
    }

    void Renderer::SubmitEnvironment(const Environnment& env, RenderViewID view)
    {
        if(FrameBlackboard* blackBoard = FindIsolatedBlackboard(view))
        {
            blackBoard->Submissions.Env = env; // Reset with the view's lists after it executed
            blackBoard->Submissions.Env.HasEnvironment = true;
        }
    }

    //////////////////////////////////////////////////////////////////////////
    // Views
    //////////////////////////////////////////////////////////////////////////

    RenderViewID Renderer::CreateView(const RenderViewDesc& desc)
    {
        SG_ASSERT(!RHISettings::RENDER_TO_SWAPCHAIN, "Render views need offscreen targets, set ClientOptions::RenderFinalImageToSwapchain to false");

        Scope<RenderView> view = CreateScope<RenderView>();
        view->ID = mNextViewID++;
        view->Desc = desc;
        view->Graph = CreateScope<RenderGraph>();

        // Shared resources and settings come from the main graph, the targets and per-frame buffers are the view's own
        const FrameBlackboard& mainBoard = mMainRenderGraph.GetBlackboard();
        FrameBlackboard& blackBoard = view->Graph->GetBlackboard();
        blackBoard.Settings = mainBoard.Settings;
        blackBoard.Resources.WhiteImage = mainBoard.Resources.WhiteImage;
        blackBoard.Resources.ParticleDefaultImage = mainBoard.Resources.ParticleDefaultImage;
        blackBoard.Resources.DefaultSampler = mainBoard.Resources.DefaultSampler;
        blackBoard.Resources.TextSampler = mainBoard.Resources.TextSampler;
        blackBoard.Resources.PointClampSampler = mainBoard.Resources.PointClampSampler;
        blackBoard.Resources.LinearClampSampler = mainBoard.Resources.LinearClampSampler;
        blackBoard.Resources.DFGLut = mainBoard.Resources.DFGLut;
        blackBoard.Submissions.ShowUI = desc.ShowUI;

        // Before the passes set up (GeometryPass binds the maps). Previews get their own: their environment is not the scene's
        if(desc.Isolated)
        {
            view->Environment = CreateScope<EnvironmentMap>();
            view->Environment->Initialize(mRHI.get(), mShaderManager, blackBoard.Settings.Reflections.Resolution, desc.DebugName + " Environment");
            view->Environment->WriteTo(blackBoard);
            mGlobalIllumination.WriteDisabledTo(blackBoard);
        }
        else
        {
            mEnvironmentMap.WriteTo(blackBoard);
            mGlobalIllumination.WriteTo(blackBoard);
        }

        CreateFrameUBOs(blackBoard, desc.DebugName + " FrameUBO");
        CreateSkinBuffers(blackBoard, desc.DebugName + " SkinMatrices");

        AddScenePasses(*view->Graph, desc.ShowUI);
        view->Graph->Setup(MakeGraphContext(false)); // Shown by ImGui: its OUTPUT is an image
        view->Graph->Compile();

        const RenderViewID id = view->ID;
        mViews.push_back(std::move(view));
        return id;
    }

    void Renderer::DestroyView(RenderViewID id)
    {
        RenderView* view = FindView(id);
        if(!view || view->Destroyed)
            return;

        // Callbacks the view's passes already queued (resizes) run first, nothing new is queued for a destroyed view
        view->Destroyed = true;
        if(mUIView == id)
            mUIView = INVALID_RENDER_VIEW;

        Core::AddFrameEndCallback([this, id]() {
            for(size_t i = 0; i < mViews.size(); i++)
            {
                if(mViews[i]->ID != id)
                    continue;

                DestroyViewImmediate(*mViews[i]);
                mViews.erase(mViews.begin() + static_cast<std::ptrdiff_t>(i));
                return;
            }
        });
    }

    void Renderer::DestroyViewImmediate(RenderView& view)
    {
        FrameBlackboard& blackBoard = view.Graph->GetBlackboard();
        view.Graph->Shutdown(); // RHI destruction is deferred until the GPU is done with the in-flight frames
        if(view.Environment)
            view.Environment->Shutdown();
        DestroyFrameUBOs(blackBoard);
        DestroySkinBuffers(blackBoard);
    }

    void Renderer::ResizeView(RenderViewID id, Uint width, Uint height)
    {
        RenderView* view = FindView(id);
        if(!view || view->Destroyed || width == 0 || height == 0 || view->RequestedSize == glm::uvec2(width, height))
            return;

        view->RequestedSize = { width, height };
        QueueViewResize(id, view->RequestedSize);
    }

    void Renderer::QueueViewResize(RenderViewID id, glm::uvec2 size)
    {
        // At frame end: this frame still draws with the current targets. The graph's resize lands right behind this callback, in the same
        // frame end; old targets go through the deletion queue, nothing waits for the GPU
        Core::AddFrameEndCallback([this, id, size]() {
            RenderView* view = FindView(id);
            if(!view || view->Destroyed || view->RequestedSize != size)
                return; // Destroyed, or resized again in the meantime

            view->Size = size;
            view->HasOutput = false; // ImGui must not show the new OUTPUT before the view drew into it
            view->Graph->Resize(size.x, size.y);
        });
    }

    void Renderer::SetViewCamera(RenderViewID id, const glm::mat4& viewMatrix, const glm::mat4& projectionMatrix, const glm::vec2& cameraNearFar, const FirstPersonCamera& firstPerson)
    {
        RenderView* view = FindView(id);
        if(!view)
            return;

        view->ViewMatrix = viewMatrix;
        view->ProjectionMatrix = projectionMatrix;
        view->NearFar = cameraNearFar;
        view->FirstPerson = firstPerson;
        view->HasCamera = true;
    }

    void Renderer::RequestViewRender(RenderViewID id)
    {
        if(RenderView* view = FindView(id))
            view->RenderRequested = true;
    }

    uint64_t Renderer::GetViewImGuiID(RenderViewID id) const
    {
        const RenderView* view = FindView(id);
        return view ? mRHI->GetImGuiImage(view->Graph->GetBlackboard().Resources.Get(GraphImage::OUTPUT)) : 0;
    }

    bool Renderer::HasViewOutput(RenderViewID id) const
    {
        const RenderView* view = FindView(id);
        return view && view->HasOutput && !view->Destroyed;
    }

    glm::uvec2 Renderer::GetViewSize(RenderViewID id) const
    {
        const RenderView* view = FindView(id);
        return view ? view->Size : glm::uvec2(0);
    }

    RenderGraph* Renderer::GetViewGraph(RenderViewID id) const
    {
        const RenderView* view = FindView(id);
        return view && !view->Destroyed ? view->Graph.get() : nullptr;
    }

    Renderer::RenderView* Renderer::FindView(RenderViewID id) const
    {
        for(const Scope<RenderView>& view : mViews)
        {
            if(view->ID == id)
                return view.get();
        }
        return nullptr;
    }

    FrameBlackboard* Renderer::FindIsolatedBlackboard(RenderViewID id) const
    {
        RenderView* view = FindView(id);
        if(!view || view->Destroyed || !view->Desc.Isolated)
            return nullptr;
        return &view->Graph->GetBlackboard();
    }

    void Renderer::ExecuteViews()
    {
        SURGE_PROFILE_FUNC("Renderer::ExecuteViews");
        const FrameBlackboard& mainBlackBoard = mMainRenderGraph.GetBlackboard();
        const OverlayMark& mark = mOverlayMark;

        for(Scope<RenderView>& viewPtr : mViews)
        {
            RenderView& view = *viewPtr;
            const bool requested = view.RenderRequested;
            view.RenderRequested = false; // Requested again by the next ImGui frame while the view stays on screen
            if(view.Destroyed || !requested || !view.HasCamera || view.Size.x == 0 || view.Size.y == 0)
            {
                if(view.Desc.Isolated)
                {
                    view.Graph->ClearLists(); // Its submissions were for this frame only
                    view.Graph->GetBlackboard().Submissions.HasDirectionalLight = false;
                    view.Graph->GetBlackboard().Submissions.Env = Environnment {};
                }
                continue;
            }

            FrameBlackboard& blackBoard = view.Graph->GetBlackboard();

            // Camera
            blackBoard.Camera.ScreenWidth = static_cast<float>(view.Size.x);
            blackBoard.Camera.ScreenHeight = static_cast<float>(view.Size.y);
            blackBoard.Camera.View = view.ViewMatrix;
            blackBoard.Camera.Projection = view.ProjectionMatrix;
            blackBoard.Camera.ViewProjection = view.ProjectionMatrix * view.ViewMatrix;
            blackBoard.Camera.InverseViewProjection = glm::inverse(blackBoard.Camera.ViewProjection);
            blackBoard.Camera.Position = glm::inverse(view.ViewMatrix)[3];
            blackBoard.Camera.NearFar = view.NearFar;
            blackBoard.Camera.Right = { view.ViewMatrix[0][0], view.ViewMatrix[1][0], view.ViewMatrix[2][0] };
            blackBoard.Camera.Up = { view.ViewMatrix[0][1], view.ViewMatrix[1][1], view.ViewMatrix[2][1] };
            blackBoard.Camera.FirstPerson = view.FirstPerson;

            // Settings submitted to the main graph (the scene's RendererSettingsComponent): passes rebuild their targets themselves when these
            // change, the graph resizes its scene targets on a render scale change
            blackBoard.Settings = mainBlackBoard.Settings;
            blackBoard.Stats = mainBlackBoard.Stats;

            // The scene's environment maps (updated in EndFrame), or the preview's own from what was submitted to it
            if(view.Environment)
            {
                view.Environment->Update(mCurrentFrameCtx, blackBoard.Submissions.Env, blackBoard.Settings.Reflections);
                view.Environment->WriteTo(blackBoard);
                mGlobalIllumination.WriteDisabledTo(blackBoard);
            }
            else
            {
                mEnvironmentMap.WriteTo(blackBoard);
                mGlobalIllumination.WriteTo(blackBoard);
            }

            // Isolated views draw only what was submitted to them (previews): no scene lights, sky or environment
            if(!view.Desc.Isolated)
            {
                blackBoard.Submissions.Env = mainBlackBoard.Submissions.Env;
                blackBoard.Submissions.HasDirectionalLight = mainBlackBoard.Submissions.HasDirectionalLight;
                blackBoard.Submissions.DirectionalLightDir = mainBlackBoard.Submissions.DirectionalLightDir;

                // Submissions, assign() reuses the view's capacity so this does no allocations
                const bool overlay = view.Desc.EditorOverlay || (mark.Set == false);
                const auto copyList = [overlay](auto& destination, const auto& source, size_t sceneCount) {
                    destination.assign(source.begin(), source.begin() + static_cast<std::ptrdiff_t>(overlay ? source.size() : sceneCount));
                };
                copyList(blackBoard.Submissions.MeshList, mainBlackBoard.Submissions.MeshList, mark.Meshes);
                copyList(blackBoard.Submissions.LightList, mainBlackBoard.Submissions.LightList, mark.Lights);
                copyList(blackBoard.Submissions.QuadList, mainBlackBoard.Submissions.QuadList, mark.Quads);
                copyList(blackBoard.Submissions.LineList, mainBlackBoard.Submissions.LineList, mark.Lines);
                copyList(blackBoard.Submissions.TextList, mainBlackBoard.Submissions.TextList, mark.Texts);
                copyList(blackBoard.Submissions.ParticleEmitterList, mainBlackBoard.Submissions.ParticleEmitterList, mark.ParticleEmitters);
                copyList(blackBoard.Submissions.ParticleList, mainBlackBoard.Submissions.ParticleList, mark.ParticleRecords);
                blackBoard.Submissions.SkinMatrices.assign(mainBlackBoard.Submissions.SkinMatrices.begin(), mainBlackBoard.Submissions.SkinMatrices.end()); // Indexed by the copied lists
            }

            UploadFrameUBOs(blackBoard);

            if(view.Desc.ShowUI)
            {
                blackBoard.Submissions.ShowUI = mainBlackBoard.Submissions.ShowUI;
                blackBoard.Submissions.UIResolution = { mainBlackBoard.Camera.ScreenWidth, mainBlackBoard.Camera.ScreenHeight }; // Laid out once (UI view size), stretched to this view
                blackBoard.Submissions.UISpriteList.assign(mainBlackBoard.Submissions.UISpriteList.begin(), mainBlackBoard.Submissions.UISpriteList.end());
                blackBoard.Submissions.UITextList.assign(mainBlackBoard.Submissions.UITextList.begin(), mainBlackBoard.Submissions.UITextList.end());
                blackBoard.Submissions.UIDrawOrder.assign(mainBlackBoard.Submissions.UIDrawOrder.begin(), mainBlackBoard.Submissions.UIDrawOrder.end());
                blackBoard.Submissions.UIClipRects.assign(mainBlackBoard.Submissions.UIClipRects.begin(), mainBlackBoard.Submissions.UIClipRects.end());
            }

            UploadSkinMatrices(blackBoard);
            mRHI->CmdBeginGPUScope(mCurrentFrameCtx, view.Desc.DebugName);
            view.Graph->Execute(mCurrentFrameCtx);

            // ImGui samples it in the main graph's swapchain pass (the view's graph leaves OUTPUT as an attachment: nothing in it reads it)
            mRHI->CmdTransitionImageLayout(mCurrentFrameCtx, blackBoard.Resources.Get(GraphImage::OUTPUT), ImageUsage::SAMPLED);
            mRHI->CmdEndGPUScope(mCurrentFrameCtx);
            view.HasOutput = true;

            if(view.Desc.Isolated)
            {
                view.Graph->ClearLists();
                blackBoard.Submissions.HasDirectionalLight = false;
                blackBoard.Submissions.Env = Environnment {};
            }
        }
    }

    String Renderer::GetInitSummary() const
    {
        constexpr const char* GI_QUALITY_NAMES[] = { "off", "Low", "Medium", "High", "Ultra" };
        return std::format("Vulkan, {}, {} profile, GI {}{}", mRHI->GetStats().GPUName, mRenderProfile == RenderProfile::MOBILE ? "Mobile" : "Desktop",
                           GI_QUALITY_NAMES[static_cast<size_t>(mDefaultGIQuality) % std::size(GI_QUALITY_NAMES)], mImGuiEnabled ? ", ImGui" : "");
    }

    void Renderer::Shutdown()
    {
        SURGE_PROFILE_FUNC("Renderer::Shutdown()");
        FrameBlackboard& blackBoard = mMainRenderGraph.GetBlackboard();

        mUIManager.Shutdown();
        mEngineFont = nullptr; // After the UI, its texts hold references

        mRHI->WaitIdle();
        for(Scope<RenderView>& view : mViews)
            DestroyViewImmediate(*view); // No frame end left for the ones DestroyView() queued
        mViews.clear();
        mMainRenderGraph.Shutdown();
        mEnvironmentMap.Shutdown();
        mGlobalIllumination.Shutdown();

        mRHI->DestroyImage(blackBoard.Resources.WhiteImage);
        mRHI->DestroyImage(blackBoard.Resources.ParticleDefaultImage);
        if(!blackBoard.Resources.DFGLut.IsNull())
            mRHI->DestroyImage(blackBoard.Resources.DFGLut);

        DestroyFrameUBOs(blackBoard);
        DestroySkinBuffers(blackBoard);
        for(const BufferHandle buffer : mClothBuffers)
        {
            if(!buffer.IsNull())
                mRHI->DestroyBuffer(buffer);
        }

        mRHI->DestroySampler(blackBoard.Resources.DefaultSampler);
        mRHI->DestroySampler(blackBoard.Resources.TextSampler);
        mRHI->DestroySampler(blackBoard.Resources.PointClampSampler);
        mRHI->DestroySampler(blackBoard.Resources.LinearClampSampler);
        mRHI->Shutdown();
    }

    void Renderer::OnEvent(Event& e)
    {
        EventDispatcher dispatcher(e);
        // Hover follows the mouse and the primary touch (mouse events synthesized from touch), presses come from the left mouse
        // button and from every touch, the synthesized clicks are skipped so a tap is not processed twice
        dispatcher.Dispatch<MouseMovedEvent>([&](MouseMovedEvent& e) {
            mUIManager.ProcessMouseMove(e.GetX(), e.GetY());
            if(!e.IsFromTouch())
                mUIManager.ProcessPointerMove(UI::Manager::MOUSE_POINTER_ID, e.GetX(), e.GetY());
        });
        dispatcher.Dispatch<MouseScrolledEvent>([&](MouseScrolledEvent& e) {
            const auto [x, y] = Input::GetMousePosition();
            mUIManager.ProcessScroll(x, y, e.GetDelta());
        });
        dispatcher.Dispatch<MouseButtonPressedEvent>([&](MouseButtonPressedEvent& e) {
            if(!e.IsFromTouch() && e.GetMouseButton() == static_cast<MouseCode>(Mouse::ButtonLeft))
                mUIManager.ProcessPointerDown(UI::Manager::MOUSE_POINTER_ID, e.GetX(), e.GetY());
        });
        dispatcher.Dispatch<MouseButtonReleasedEvent>([&](MouseButtonReleasedEvent& e) {
            if(!e.IsFromTouch() && e.GetMouseButton() == static_cast<MouseCode>(Mouse::ButtonLeft))
                mUIManager.ProcessPointerUp(UI::Manager::MOUSE_POINTER_ID, e.GetX(), e.GetY(), false);
        });
        dispatcher.Dispatch<TouchPressedEvent>([&](TouchPressedEvent& e) { mUIManager.ProcessPointerDown(e.GetPointerID(), e.GetX(), e.GetY()); });
        dispatcher.Dispatch<TouchReleasedEvent>([&](TouchReleasedEvent& e) { mUIManager.ProcessPointerUp(e.GetPointerID(), e.GetX(), e.GetY(), e.IsCanceled()); });
        dispatcher.Dispatch<TouchMovedEvent>([&](TouchMovedEvent& e) { mUIManager.ProcessPointerMove(e.GetPointerID(), e.GetX(), e.GetY()); });

        // Keys reach the focused text field, Back/Escape closes popups first (Handled keeps Android Back from exiting the app)
        dispatcher.Dispatch<KeyPressedEvent>([&](KeyPressedEvent& e) {
            if(mUIManager.ProcessKeyPressed(e.GetKeyCode()))
                e.Handled = true;
        });
        dispatcher.Dispatch<KeyTypedEvent>([&](KeyTypedEvent& e) { mUIManager.ProcessTextInput(static_cast<Uint>(e.GetKeyCode())); });
        dispatcher.Dispatch<WindowLostFocusEvent>([&](WindowLostFocusEvent&) { mUIManager.ProcessPointerUp(UI::Manager::MOUSE_POINTER_ID, -1.0f, -1.0f, true); });
    }

} // namespace Surge
