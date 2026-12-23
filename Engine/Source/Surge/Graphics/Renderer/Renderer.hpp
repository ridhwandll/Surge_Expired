// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Memory.hpp"
#include "Surge/Graphics/RHI/RHI.hpp"
#include "Surge/Graphics/RenderGraph/RenderGraph.hpp"
#include "Surge/Graphics/Shader/ShaderManager.hpp"
#include "Surge/Graphics/Renderer/Text.hpp"
#include "Surge/Graphics/Renderer/RenderView.hpp"
#include "Surge/Graphics/Renderer/EnvironmentMap.hpp"
#include "Surge/Graphics/GI/GlobalIllumination.hpp"
#include "Surge/Graphics/UISystem/UIManager.hpp"
#include "Surge/Graphics/HighLevel/Font.hpp"

namespace Surge
{
    class Window;
    struct ClientOptions;

    // Space for one emitter's particles in the frame's lists, see Renderer::SubmitParticles
    struct ParticleSubmission
    {
        ParticleRecord* Records = nullptr; // RecordCount entries to fill right away: the next SubmitParticles call may move them
        Uint EmitterIndex = 0;             // Goes into every record (ParticleRecord::VelocityZEmitter)
    };

    // Submissions of the last finished frame (main graph, captured before its lists are cleared), shown by the performance overlay
    struct RendererFrameCounts
    {
        Uint Meshes = 0;
        Uint Lights = 0;
        Uint Sprites = 0;
        Uint Texts = 0;
        Uint UIItems = 0; // UI sprites + text blocks
    };

    class Renderer
    {
    public:
        void Initialize(Window* window, const ClientOptions& clientOptions);
        String GetInitSummary() const; // Core's "[Name] Initialized" log line
        void Shutdown();
        void OnEvent(Event& e);

        void BeginFrame(const glm::mat4& viewMatrix, const glm::mat4& projectionMatrix, const glm::vec2& cameraNearFar, const FirstPersonCamera& firstPerson = {});
        void EndFrame();

        FORCEINLINE void SubmitQuad(const glm::mat4& transform, const glm::vec4& color, bool billboard = false, ImageHandle texture = ImageHandle::Invalid())
        {
            mMainRenderGraph.GetBlackboard().Submissions.QuadList.emplace_back(QuadSubmitCmd { .Transform = transform, .Color = color, .Texture = texture, .Billboard = billboard });
        }
        FORCEINLINE void SubmitLine(const glm::vec3& point0, const glm::vec3& point1, const glm::vec4& color)
        {
            mMainRenderGraph.GetBlackboard().Submissions.LineList.emplace_back(LineSubmitCmd { .P0 = point0, .P1 = point1, .Color = color, });
        }
        FORCEINLINE void SubmitText(const glm::mat4& transform, const String& txt, const glm::vec4& color, float maxWidth, float letterSpacing,
                        float lineSpacing, TextAlignment alignment, TextVerticalAlignment vAlignment, bool italic, bool underline,
                        bool enableShadow, const glm::vec2& shadowOffset, const glm::vec4& shadowColor, const Font* font, bool billboard = false)
        {
            mMainRenderGraph.GetBlackboard().Submissions.TextList.emplace_back(TextSubmitCmd { .Transform = transform, .Text = txt, .Color = color, .MaxWidth = maxWidth, .LetterSpacing = letterSpacing,
                                                         .LineSpacing = lineSpacing, .Alignment = alignment, .VerticalAlignment = vAlignment, .Italic = italic, .Underline = underline, .Billboard = billboard,
                                                          .EnableShadow = enableShadow, .ShadowOffset = shadowOffset, .ShadowColor = shadowColor, .FontAsset = font });
        }
        FORCEINLINE void SubmitMesh(const glm::mat4& transform, const Mesh* mesh, bool dropShadow) { SubmitMeshWithoutSlot(transform, mesh, dropShadow, NO_MATERIAL_SLOT); }
        // The mesh without the submeshes of one material slot (SubmitCloth draws those), NO_MATERIAL_SLOT = all of it
        FORCEINLINE void SubmitMeshWithoutSlot(const glm::mat4& transform, const Mesh* mesh, bool dropShadow, int hiddenSlot, MeshSubmitFlags flags = MeshSubmitFlags::NONE)
        {
            if(mesh->IsSkinned()) // Skinned vertex layout: without an animator it shows its rest pose
                SubmitSkinnedMesh(transform, mesh, dropShadow, mesh->GetRestPalette().data(), static_cast<Uint>(mesh->GetRestPalette().size()), mesh->GetRestBounds(), hiddenSlot, flags);
            else
                mMainRenderGraph.GetBlackboard().Submissions.MeshList.emplace_back(MeshSubmitCmd { .Transform = transform, .Mesh_ = mesh, .DropShadow = dropShadow, .Flags = flags, .MaterialSlot = hiddenSlot });
        }
        // A skinned mesh drawn with a palette (one SkinMatrix per palette entry of its skeleton) and the model space bounds of that pose.
        // Returns the palette's offset in the frame's skin matrices, INVALID_SKIN_OFFSET when the frame's budget (FrameBlackboard::Animation)
        // is used up: nothing is drawn then
        Uint SubmitSkinnedMesh(const glm::mat4& transform, const Mesh* mesh, bool dropShadow, const SkinMatrix* palette, Uint paletteSize, const AABB& bounds, int hiddenSlot = NO_MATERIAL_SLOT,
                               MeshSubmitFlags flags = MeshSubmitFlags::NONE);
        // The submeshes of 'materialSlot' (NO_MATERIAL_SLOT: all) with other vertices: world space, the vertices of each submesh one after the
        // other. They are read at EndFrame. version: changes when they do (cached shadows)
        void SubmitCloth(const Mesh* mesh, int materialSlot, const Vector<Vertex>& vertices, const AABB& worldBounds, Uint version, bool dropShadow, MeshSubmitFlags flags = MeshSubmitFlags::NONE);
        // id: stable across frames (the entity), keys the cached local shadow tiles. castShadows: point/spot lights that may get a local shadow,
        // affectsGI: point/spot lights the real-time GI bounces
        FORCEINLINE void SubmitLight(const Light& light) { SubmitLight(light, 0, false, 1.0f, true); }
        FORCEINLINE void SubmitLight(const Light& light, Uint id, bool castShadows, float shadowBias, bool affectsGI)
        {
            FrameBlackboard& bb = mMainRenderGraph.GetBlackboard();
            if(light.PositionType.w == (float)LightType::DIRECTIONAL)
            {
                bb.Submissions.HasDirectionalLight = true;
                bb.Submissions.DirectionalLightDir = glm::vec3(light.PositionType);
            }
            bb.Submissions.LightList.emplace_back(LightSubmitCmd { light, id, castShadows, shadowBias, affectsGI });
        }
        // Reserves 'count' records for one emitter (ParticleRuntime::Submit packs into them). view: an isolated Editor view (previews),
        // INVALID_RENDER_VIEW = the frame's scene. Records = null when nothing could be reserved
        ParticleSubmission SubmitParticles(const ParticleEmitterCmd& cmd, Uint count, RenderViewID view = INVALID_RENDER_VIEW);

        // Isolated Editor views only (previews), ignored for any other view. The scene path keeps the inline overloads above
        void SubmitMesh(const glm::mat4& transform, const Mesh* mesh, bool dropShadow, RenderViewID view);
        void SubmitLight(const Light& light, RenderViewID view);
        void SubmitEnvironment(const Environnment& env, RenderViewID view);
        FORCEINLINE void SubmitEnvironment(Environnment&& env)
        {
            env.HasEnvironment = true;
            mMainRenderGraph.GetBlackboard().Submissions.Env = std::move(env);
        }
        // The scene's GI Volume (GIVolumeComponent): an axis aligned box of real-time GI probes, every frame (none = no GI this frame)
        FORCEINLINE void SubmitGIVolume(const glm::vec3& center, const glm::vec3& size, float intensity)
        {
            mMainRenderGraph.GetBlackboard().Submissions.GIVolume = GIVolumeSubmit { true, center, size, intensity };
        }

        // The device's GI budget: picked from the GPU at startup (GlobalIllumination::PickQuality), a game's options menu can change it
        void SetGIQuality(GIQuality quality) { mGlobalIllumination.SetQuality(quality); }
        GIQuality GetGIQuality() const { return mGlobalIllumination.GetQuality(); }
        GIQuality GetDefaultGIQuality() const { return mDefaultGIQuality; }
        const GIStats& GetGIStats() const { return mGlobalIllumination.GetStats(); }

        void OnWindowResize(Uint width, Uint height);
        void OnSurfaceDestroyed() { mRHI->OnSurfaceDestroyed(); }
        void OnSurfaceCreated(Window* window) { mRHI->OnSurfaceCreated(window); }

        // Scene render settings (RendererSettingsComponent), submitted every frame, written to the main blackboard only when they changed
        // Views copy them from there. The profile is the platform's, the Editor previews the other one by switching it
        void SubmitRenderSettings(const RenderSettings& settings);
        RenderProfile GetRenderProfile() const { return mRenderProfile; }
        void SetRenderProfile(RenderProfile profile) { mRenderProfile = profile; mHasAppliedSettings = false; } // Re-applied: the profile decides the shading model

        // Scene resolution relative to the output (0.5 - 1.0), UI and post-processing stay at full resolution
        void SetRenderScale(float scale);
        float GetRenderScale() const { return mMainRenderGraph.GetBlackboard().Settings.RenderScale; }
        void ShowUI(bool show) { mMainRenderGraph.GetBlackboard().Submissions.ShowUI = show; }

        const UI::Manager& GetUIManager() const { return mUIManager; }
        UI::Manager& GetUIManager() { return mUIManager; }

        const FrameBlackboard& GetRenderGraphBlackBoard() const { return mMainRenderGraph.GetBlackboard(); }
        FrameBlackboard& GetRenderGraphBlackBoard() { return mMainRenderGraph.GetBlackboard(); }

        ImageHandle GetWhiteTexture() const { return mMainRenderGraph.GetBlackboard().Resources.WhiteImage; }

        ShaderManager& GetShaderManager() { return mShaderManager; }
        const RendererFrameCounts& GetLastFrameCounts() const { return mLastFrameCounts; }

        // CPU time of EndFrame (views + main graph prepare/record, submit, present) without the RHI's fence/acquire/present waits.
        // Running total, measured only while SetCPUTiming(true) (Diagnostics, while it measures)
        void SetCPUTiming(bool enabled) { mCPUTiming = enabled; }
        double GetEndFrameCPUSeconds() const { return mEndFrameCPUSeconds; }

        // Engine UI font (EngineFont::COOKED_PATH), loaded on first use. nullptr when the cooked file is missing (warned once)
        const Ref<Font>& GetEngineFont();

        SamplerHandle GetDefaultSampler() const { return mMainRenderGraph.GetBlackboard().Resources.DefaultSampler; }
        SamplerHandle GetTextSampler() const { return mMainRenderGraph.GetBlackboard().Resources.TextSampler; }

        const Scope<GraphicsRHI>& GetRHI() const { return mRHI; }
        Scope<GraphicsRHI>& GetRHI() { return mRHI; }

        void AddImGuiRenderCallback(std::function<void()>&& callback) { mMainRenderGraph.AddImGuiRenderCallback(std::move(callback)); }

        // Offscreen views (Editor Scene/Game viewports): each one draws the frame's submissions with its own camera, size and render targets.
        // They execute right before the main graph, whose ImGui pass shows their final images. Nothing creates one at runtime, the Player
        // (and the mobile path) stays a single graph
        RenderViewID CreateView(const RenderViewDesc& desc);
        void DestroyView(RenderViewID id);
        void ResizeView(RenderViewID id, Uint width, Uint height); // Applied at frame end, the view is not drawn before its first size
        void SetViewCamera(RenderViewID id, const glm::mat4& viewMatrix, const glm::mat4& projectionMatrix, const glm::vec2& cameraNearFar, const FirstPersonCamera& firstPerson = {});
        void RequestViewRender(RenderViewID id);                   // Every frame the view is on screen, draws it in the next EndFrame (ImGui runs after the views)
        uint64_t GetViewImGuiID(RenderViewID id) const;
        bool HasViewOutput(RenderViewID id) const; // The current targets were drawn at least once: the image can be shown (sampled)
        glm::uvec2 GetViewSize(RenderViewID id) const;
        void SetUIView(RenderViewID id) { mUIView = id; }         // The in-game UI is laid out at this view's size (main scene disabled)

        // Editor: the scene is only drawn through views, the main graph just runs the swapchain pass (ImGui)
        void SetMainSceneEnabled(bool enabled);
        // Submissions after this call (until EndFrame) are editor-only debug geometry, only views with EditorOverlay draw them
        void BeginEditorOverlay();

        // Debug tools (Editor Diagnostics panel). Settings live on the main graph's blackboard, views copy them every frame
        RenderGraph& GetMainRenderGraph() { return mMainRenderGraph; }
        RenderGraph* GetViewGraph(RenderViewID id) const; // nullptr once the view is destroyed
        template<typename Fn>
        void ForEachView(Fn&& fn) const // fn(RenderViewID, const RenderViewDesc&), live views in creation order
        {
            for(const Scope<RenderView>& view : mViews)
            {
                if(!view->Destroyed)
                    fn(view->ID, view->Desc);
            }
        }

    private:
        struct RenderView
        {
            RenderViewID ID = INVALID_RENDER_VIEW;
            RenderViewDesc Desc;
            Scope<RenderGraph> Graph;
            Scope<EnvironmentMap> Environment;   // Isolated views only: lit by their own environment (previews), the others share the scene's
            glm::uvec2 Size = { 0, 0 };          // Size of the render targets, 0 until the first resize landed
            glm::uvec2 RequestedSize = { 0, 0 };
            glm::mat4 ViewMatrix = glm::mat4(1.0f);
            glm::mat4 ProjectionMatrix = glm::mat4(1.0f);
            glm::vec2 NearFar = { 0.1f, 1000.0f };
            FirstPersonCamera FirstPerson;
            bool HasCamera = false;
            bool HasOutput = false; // Cleared when the targets are (re)created, they hold garbage in an undefined layout until drawn
            bool RenderRequested = false;
            bool Destroyed = false;
        };

        // Submissions before BeginEditorOverlay(), set = false: everything is scene content
        struct OverlayMark
        {
            size_t Meshes, Lights, Quads, Lines, Texts, ParticleEmitters, ParticleRecords;
            bool Set = false;
        };

        void AddScenePasses(RenderGraph& graph, bool withUI);
        RenderGraphContext MakeGraphContext(bool outputIsSwapchain); // What every graph's passes get instead of reaching into Core
        RenderView* FindView(RenderViewID id) const;
        FrameBlackboard* FindIsolatedBlackboard(RenderViewID id) const; // nullptr unless it is a live isolated view
        void QueueViewResize(RenderViewID id, glm::uvec2 size);
        void ExecuteViews();
        void DestroyViewImmediate(RenderView& view);

        // Skin matrices: one storage buffer per frame in flight on every graph's blackboard, uploaded right before the graph executes
        void CreateSkinBuffers(FrameBlackboard& blackBoard, const String& debugName);
        void DestroySkinBuffers(FrameBlackboard& blackBoard);
        void UploadSkinMatrices(FrameBlackboard& blackBoard);
        void UploadClothVertices(); // Once per frame, every graph draws from the same buffer

        // Camera + fog, one for the frame's camera and one for its first person meshes
        void CreateFrameUBOs(FrameBlackboard& blackBoard, const String& debugName);
        void DestroyFrameUBOs(FrameBlackboard& blackBoard);
        void UploadFrameUBOs(const FrameBlackboard& blackBoard); // After the environment is set

    private:
        FrameContext mCurrentFrameCtx;

        Vector<Scope<RenderView>> mViews;
        RenderViewID mNextViewID = 1;
        RenderViewID mUIView = INVALID_RENDER_VIEW;
        OverlayMark mOverlayMark;

        glm::uvec2 mScreenSize = { 0, 0 };
        RenderGraph mMainRenderGraph;
        BufferHandle mClothBuffers[RHISettings::FRAMES_IN_FLIGHT]; // Created by the first cloth, grown by doubling
        Uint mClothBufferCapacity[RHISettings::FRAMES_IN_FLIGHT] = {}; // In vertices
        EnvironmentMap mEnvironmentMap; // The scene's: the main graph and every non isolated view sample it
        GlobalIllumination mGlobalIllumination; // The scene's probes, shared like mEnvironmentMap (isolated views get disabled ones)
        GIQuality mDefaultGIQuality = GIQuality::OFF;

        RenderProfile mRenderProfile = PLATFORM_RENDER_PROFILE;
        RenderSettings mAppliedSettings;
        bool mHasAppliedSettings = false;

        UI::Manager mUIManager;
        ShaderManager mShaderManager;
        RendererFrameCounts mLastFrameCounts;
        double mEndFrameCPUSeconds = 0.0;
        bool mCPUTiming = false;
        Ref<Font> mEngineFont;
        bool mEngineFontLoaded = false;

        Scope<GraphicsRHI> mRHI;
        Window* mWindow = nullptr;
        bool mImGuiEnabled = false;
    };
} // namespace Surge