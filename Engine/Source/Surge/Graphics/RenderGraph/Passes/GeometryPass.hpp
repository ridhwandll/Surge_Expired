// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Graphics/RenderGraph/RenderPass.hpp"
#include "Surge/Graphics/RHI/RHIHandle.hpp"
#include "Surge/Graphics/RHI/RHIDescs.hpp"
#include "Surge/Graphics/Lighting/LightClusters.hpp"
#include "Surge/Graphics/HighLevel/Material.hpp"
#include "SurgeMath/OcclusionBuffer.hpp"

namespace Surge
{
    struct Frustum;
    /*
    * GeometryPass:
    * Reads : SHADOW_ATLAS, LOCAL_SHADOW_ATLAS (desktop), the environment maps (EnvironmentMap, the Renderer keeps them sampled)
    * Draws into: MAIN_COLOR + MAIN_DEPTH, declared here and owned by the graph (depth is lazily allocated while nothing samples it)
    *
    * Per frame (Prepare): frustum culls every submitted submesh, sorts the survivors by material/mesh and merges identical
    * (material, mesh, submesh) runs into one instanced draw. Per-instance transforms live in a per-frame storage buffer
    * indexed with gl_InstanceIndex (Renderer3D.glsl). Skinned meshes get the same treatment in a second list drawn with
    * Renderer3DSkinned.glsl: each instance also carries its palette offset, so copies of one character stay one draw per submesh
    *
    * Surface types (Material::GetSurface): solid draws come first, then cutout ones (a discard turns early depth writes off, the solid
    * geometry already hides most of them). Translucent submeshes are culled, instanced and lit like the others but drawn by TransparentPass,
    * after the sky: one draw each, the farthest first. Every combination of surface type, double sided, fog and skinning has its own
    * pipeline (a variant: one shader, specialization constants), compiled the first time a submitted mesh needs it
    *
    * First person meshes (MeshSubmitFlags::FIRST_PERSON, where FrameCamera::FirstPerson is Enabled) are never culled, draw first with the
    * same pipelines, the first person camera's set 0 and a viewport that keeps them in the nearest slice of the depth range
    *
    * Shading models (FrameBlackboard::Lighting.Shading): Mobile (Renderer3D*.glsl) everywhere, Full PBR (Renderer3D*PBR.glsl) only where
    * FULL_PBR_AVAILABLE. Each model has its pipelines and its set 2, picked once per frame in Prepare. Sets 0 and 1 are identical between
    * the models, so the frame sets and every material's set bind with either
    *
    * Lights: Mobile loops every uploaded light per pixel (set 0 UBO, MAX_LIGHTS). Full PBR is Clustered Forward+: the set 0 UBO only holds
    * the directional lights, point/spot lights are binned by LightClusters into set 2 bindings 7-10 and a pixel loops its cluster's list
    */
    class GraphicsRHI;
    class GeometryPass : public RenderPass
    {
    public:
        GeometryPass()
        {
            mName = "GeometryPass";
            mGroup = PassGroup::MAIN_SCENE;
            mReads = ImageBit(GraphImage::SHADOW_ATLAS) | ImageBit(GraphImage::LOCAL_SHADOW_ATLAS);
            mAttachments = ImageBit(GraphImage::MAIN_COLOR) | ImageBit(GraphImage::MAIN_DEPTH);
            DeclareTarget({ .Slot = GraphImage::MAIN_COLOR, .Format = ImageFormat::B10G11R11_UFLOAT_PACK32, .Size = GraphTargetSize::SCENE, .DebugName = "MainColor" });
            DeclareTarget({ .Slot = GraphImage::MAIN_DEPTH, .Format = ImageFormat::D32_SFLOAT, .Size = GraphTargetSize::SCENE, .LazyWhenUnread = true, .DebugName = "MainDepth" });
        }
        virtual ~GeometryPass() = default;

        void Setup(GraphicsRHI* rhi, FrameBlackboard& blackBoard) override;
        void Prepare(const FrameContext& ctx, FrameBlackboard& blackBoard) override;
        void Execute(const FrameContext& ctx, const FrameBlackboard& blackBoard) override;
        void Resize(Uint width, Uint height, FrameBlackboard& blackBoard) override;
        void RenderStatsViaImGui(FrameBlackboard& blackBoard) override;
        void Shutdown(FrameBlackboard& blackBoard) override;

        bool HasTranslucentDraws() const { return mEnabled && !mTranslucentDraws.empty(); } // Valid after Prepare
        void DrawTranslucent(const FrameContext& ctx);                                      // TransparentPass, inside the main render pass

    public:
        static constexpr Uint MAX_LIGHTS = 64; // Size of the Lights[] array in Renderer3DFragment.glsli, the per-platform budget is FrameBlackboard::Lighting
        static constexpr Uint MAX_CLUSTERED_LIGHTS = LightClusters::MAX_LIGHTS; // Full PBR: point + spot lights in the cluster light buffer

    private:
        struct PushConstantData
        {
            Uint LightCount;
        };

        // Pipeline variant: a bit per feature, the surface type above them, so sorted draws go solid, cutout, translucent
        using Variant = Uint;
        static constexpr Variant VARIANT_SKINNED = BIT(0);
        static constexpr Variant VARIANT_DOUBLE_SIDED = BIT(1);
        static constexpr Variant VARIANT_FOG = BIT(2);
        static constexpr Uint VARIANT_SURFACE_SHIFT = 3;
        static constexpr Uint VARIANT_COUNT = (static_cast<Uint>(SurfaceType::TRANSLUCENT) + 1) << VARIANT_SURFACE_SHIFT;
        static constexpr SurfaceType GetSurface(Variant variant) { return static_cast<SurfaceType>(variant >> VARIANT_SURFACE_SHIFT); }
        Variant GetVariant(const Material& material, bool skinned) const;

        struct DrawItem
        {
            const Material* Material_;
            const Mesh* Mesh_;
            Uint SubmeshIndex;
            Uint TransformIndex; // Into mVisibleTransforms
            Variant Variant_;
            float DistanceSquared; // Camera to the middle of its bounds, translucent draws sort by it
            Uint ClothVertex = INVALID_CLOTH_VERTEX; // Its vertices in the cloth buffer instead of the mesh's
            bool FirstPerson = false;
            Uint Lod = 0; // Submesh::GetLodBaseIndex/GetLodIndexCount
        };

        struct InstancedDraw
        {
            const Material* Material_;
            const Mesh* Mesh_;
            Uint SubmeshIndex;
            Uint FirstInstance;
            Uint InstanceCount;
            Variant Variant_;
            float DistanceSquared;
            Uint ClothVertex = INVALID_CLOTH_VERTEX;
            bool FirstPerson = false;
            Uint Lod = 0;
        };

        struct SkinnedInstance // Mirrored in Renderer3DSkinned.glsl
        {
            glm::mat4 Transform;
            Uint SkinOffset;
            Uint _pad[3];
        };
        static_assert(sizeof(SkinnedInstance) == 80, "SkinnedInstance is mirrored by Renderer3DSkinned.glsl (std430)");

        void BuildDrawList(const FrameContext& ctx, const FrameBlackboard& blackBoard);
        void BuildSkinnedDrawList(const FrameContext& ctx, const FrameBlackboard& blackBoard);
        void EnsureSkinnedInstanceCapacity(Uint frameIndex, Uint instanceCount);
        void UpdateSkinDescriptors(const FrameContext& ctx, const FrameBlackboard& blackBoard);
        // The pipelines of one shading model and its set 2: shadow atlas + ShadowUBO + environment maps (+ the DFG LUT for Full PBR)
        struct ShadingPipelines
        {
            std::array<PipelineHandle, VARIANT_COUNT> Variants; // Null until needed. 0 and VARIANT_SKINNED always exist: the sets are created from them
            DescriptorSetHandle LightingSet;
            Uint ShadowAtlasVersion[RHISettings::FRAMES_IN_FLIGHT] = {}; // FrameBlackboard::ShadowAtlasVersion each frame's set was written with
            Uint EnvironmentVersion[RHISettings::FRAMES_IN_FLIGHT] = {}; // FrameBlackboard::EnvironmentVersion each frame's set was written with
            Uint LocalShadowAtlasVersion[RHISettings::FRAMES_IN_FLIGHT] = {}; // Full PBR only: FrameBlackboard::LocalShadowAtlasVersion
            Uint GIVersion[RHISettings::FRAMES_IN_FLIGHT] = {};               // Full PBR only: GraphResources::GIVersion
        };

        static constexpr Uint SHADING_MODEL_COUNT = 2; // Indexed by ShadingModel

        void CreateShadingPipelines(ShadingModel model, const FrameBlackboard& blackBoard);
        void RequirePipeline(ShadingModel model, Variant variant, FramebufferHandle target); // Compiles it unless it exists
        void DestroyShadingPipelines(ShadingPipelines& shading);
        ShadingPipelines& GetActiveShading() { return mShading[static_cast<Uint>(mShadingModel)]; }

        static void SortItems(Vector<DrawItem>& items);
        void MergeRuns(const Vector<DrawItem>& sortedItems, Vector<InstancedDraw>& draws);
        void DrawRuns(const FrameContext& ctx, const Vector<InstancedDraw>& draws, const char* label);
        void SetDepthRange(const FrameContext& ctx, bool firstPerson);
        void UploadLights(const FrameContext& ctx, const FrameBlackboard& blackBoard);
        void UploadClusters(const FrameContext& ctx, const FrameBlackboard& blackBoard);
        void EnsureClusterIndexCapacity(Uint frameIndex, Uint indexCount);
        void EnsureInstanceCapacity(Uint frameIndex, Uint instanceCount);
        void UpdateShadowDescriptors(const FrameContext& ctx, const FrameBlackboard& blackBoard, ShadingPipelines& shading);
        void UpdateEnvironmentDescriptors(const FrameContext& ctx, const FrameBlackboard& blackBoard, ShadingPipelines& shading);
        void UpdateGIDescriptors(const FrameContext& ctx, const FrameBlackboard& blackBoard, ShadingPipelines& shading);
        void UpdateLocalShadowDescriptors(const FrameContext& ctx, const FrameBlackboard& blackBoard, ShadingPipelines& shading);
        bool PrepareOcclusion(const FrameBlackboard& blackBoard, const Frustum& frustum); // True when mOcclusion holds this frame's occluders

    private:
        GraphicsRHI* mRHI;
        // Set 0, one per camera ([1]: first person meshes), they only differ in the frame UBO
        static constexpr Uint CAMERA_COUNT = 2;
        std::array<DescriptorSetHandle, CAMERA_COUNT> mFrameDescriptorSets;
        SamplerHandle mShadowSampler;
        BufferHandle mLightUBOs[RHISettings::FRAMES_IN_FLIGHT];

        // Mobile is always built, Full PBR only where FULL_PBR_AVAILABLE (its slot stays null on Android)
        ShadingPipelines mShading[SHADING_MODEL_COUNT];
        ShadingModel mShadingModel = ShadingModel::MOBILE; // This frame's, set in Prepare

        // Instancing
        BufferHandle mInstanceBuffers[RHISettings::FRAMES_IN_FLIGHT];
        Uint mInstanceCapacity[RHISettings::FRAMES_IN_FLIGHT] = {};
        Vector<glm::mat4> mVisibleTransforms;
        Vector<glm::mat4> mSortedTransforms;
        Vector<DrawItem> mDrawItems;
        Vector<InstancedDraw> mDraws;

        // Skinned meshes
        std::array<DescriptorSetHandle, CAMERA_COUNT> mSkinnedFrameDescriptorSets; // Frame UBO + lights + skinned instances + skin matrices
        BufferHandle mSkinnedInstanceBuffers[RHISettings::FRAMES_IN_FLIGHT];
        Uint mSkinnedInstanceCapacity[RHISettings::FRAMES_IN_FLIGHT] = {};
        Uint mSkinBufferVersion[RHISettings::FRAMES_IN_FLIGHT] = {}; // FrameBlackboard::SkinBufferVersion each frame's set was written with
        Vector<SkinnedInstance> mVisibleSkinned;
        Vector<SkinnedInstance> mSortedSkinned;
        Vector<DrawItem> mSkinnedDrawItems;
        Vector<InstancedDraw> mSkinnedDraws;

        BufferHandle mClothBuffer; // This frame's GraphResources::ClothBuffer
        Vector<InstancedDraw> mTranslucentDraws; // Static and skinned, the farthest first
        Variant mFrameVariant = 0;               // VARIANT_FOG while the frame has fog: every draw's variant starts from it
        uint32_t mNeededVariants = 0;            // Bit per variant a submitted mesh uses, visible or not: turning the camera never compiles one
        static_assert(VARIANT_COUNT <= 32);

        // Lights (scratch, reused every frame)
        LightUBOData mLightData = {};
        Vector<Pair<float, Uint>> mPointLightOrder;
        Uint mUploadedLightCount = 0; // In the set 0 UBO (the push constant): every light on Mobile, the directional ones on Full PBR

        // (Rid) Clustered Forward+ (Full PBR only, null on Android): point/spot lights, the per-cluster runs and the lookup params, one copy per frame slot. Only
        // the index list grows (doubles) when a frame bins more pairs than it holds
        LightClusters mClusters;
        Vector<Light> mClusteredLights; // This frame's point/spot lights, nearest first: the cluster indices point into it
        BufferHandle mClusterLightBuffers[RHISettings::FRAMES_IN_FLIGHT];
        BufferHandle mClusterGridBuffers[RHISettings::FRAMES_IN_FLIGHT];
        BufferHandle mClusterIndexBuffers[RHISettings::FRAMES_IN_FLIGHT];
        Uint mClusterIndexCapacity[RHISettings::FRAMES_IN_FLIGHT] = {}; // In 16 bit indices
        BufferHandle mClusterUBOs[RHISettings::FRAMES_IN_FLIGHT];
        bool mClusterGridEmpty[RHISettings::FRAMES_IN_FLIGHT] = {};     // The slot's grid already holds zeros: an unlit frame skips the upload
        glm::uvec2 mSceneSize = { 0, 0 };                               // Main pass size, for the clusters' tiles (in its pixels) and SetDepthRange

        // CPU occlusion culling (OcclusionSettings): rasterized at the start of BuildDrawList, tested by both draw lists
        OcclusionBuffer mOcclusion;
        Vector<Pair<float, Uint>> mOccluderOrder; // Screen size score, MeshList index
        bool mOcclusionActive = false;
        Uint mOccludersDrawn = 0;
        Uint mOccludedSubmeshes = 0;
        Uint mOccludedSkinned = 0;

        // Stats
        Uint mSubmittedSubmeshes = 0;
        Uint mVisibleSubmeshes = 0;
        std::array<Uint, SubmeshLods::MAX + 1> mLodCounts = {}; // Visible submeshes (skinned included) per level, stats only
        Uint mTinySubmeshes = 0; // In view but under LodSettings::MinPixelSize (skinned: their submeshes), stats only
        Uint mSubmittedSkinned = 0;
        Uint mVisibleSkinnedMeshes = 0;
    };
}
