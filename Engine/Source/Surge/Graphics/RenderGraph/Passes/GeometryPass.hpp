// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Graphics/RenderGraph/RenderPass.hpp"
#include "Surge/Graphics/RHI/RHIHandle.hpp"
#include "Surge/Graphics/RHI/RHIDescs.hpp"
#include "Surge/Graphics/Lighting/LightClusters.hpp"
#include "SurgeMath/OcclusionBuffer.hpp"

namespace Surge
{
    struct Frustum;
    /*
    * GeometryPass:
    * Reads : BlackBoard.ShadowAtlas, BlackBoard.EnvironmentMap + IrradianceMap (EnvironmentMap, the Renderer keeps them sampled)
    * Writes: Blackboard.MainPassColorImage, BlackBoard.MainPassDepthImage
    *
    * Per frame (Prepare): frustum culls every submitted submesh, sorts the survivors by material/mesh and merges identical
    * (material, mesh, submesh) runs into one instanced draw. Per-instance transforms live in a per-frame storage buffer
    * indexed with gl_InstanceIndex (Renderer3D.glsl). Skinned meshes get the same treatment in a second list drawn with
    * Renderer3DSkinned.glsl: each instance also carries its palette offset, so copies of one character stay one draw per submesh
    *
    * Shading models (FrameBlackboard::Lighting.Shading): Mobile (Renderer3D*.glsl) everywhere, Full PBR (Renderer3D*PBR.glsl) only where
    * FULL_PBR_AVAILABLE. Each model has its pipelines and its set 2, picked once per frame in Prepare. Sets 0 and 1 are identical between
    * the models, so the frame sets and every material's set bind with either
    *
    * Lights: Mobile loops every uploaded light per pixel (set 0 UBO, MAX_LIGHTS). Full PBR is Clustered Forward+: the set 0 UBO only holds
    * the directional lights, point/spot lights are binned by LightClusters into set 2 bindings 9-12 and a pixel loops its cluster's list
    */
    class GraphicsRHI;
    class Material;
    class GeometryPass : public RenderPass
    {
    public:
        GeometryPass() { mName = "GeometryPass"; mGroup = PassGroup::MAIN_SCENE; }
        virtual ~GeometryPass() = default;

        void Setup(GraphicsRHI* rhi, FrameBlackboard& blackBoard) override;
        void Prepare(const FrameContext& ctx, FrameBlackboard& blackBoard) override;
        void Execute(const FrameContext& ctx, const FrameBlackboard& blackBoard) override;
        void Resize(Uint width, Uint height, FrameBlackboard& blackBoard) override;
        void RenderStatsViaImGui(FrameBlackboard& blackBoard) override;
        void Shutdown(FrameBlackboard& blackBoard) override;

    public:
        static constexpr Uint MAX_LIGHTS = 64; // Size of the Lights[] array in Renderer3DFragment.glsli, the per-platform budget is FrameBlackboard::Lighting
        static constexpr Uint MAX_CLUSTERED_LIGHTS = LightClusters::MAX_LIGHTS; // Full PBR: point + spot lights in the cluster light buffer

    private:
        struct PushConstantData
        {
            Uint LightCount;
        };

        struct DrawItem
        {
            const Material* Material_;
            const Mesh* Mesh_;
            Uint SubmeshIndex;
            Uint TransformIndex; // Into mVisibleTransforms
        };

        struct InstancedDraw
        {
            const Material* Material_;
            const Mesh* Mesh_;
            Uint SubmeshIndex;
            Uint FirstInstance;
            Uint InstanceCount;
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
            PipelineHandle Static;
            PipelineHandle Skinned;
            DescriptorSetHandle LightingSet;
            Uint ShadowAtlasVersion[RHISettings::FRAMES_IN_FLIGHT] = {}; // FrameBlackboard::ShadowAtlasVersion each frame's set was written with
            Uint EnvironmentVersion[RHISettings::FRAMES_IN_FLIGHT] = {}; // FrameBlackboard::EnvironmentVersion each frame's set was written with
            Uint LocalShadowAtlasVersion[RHISettings::FRAMES_IN_FLIGHT] = {}; // Full PBR only: FrameBlackboard::LocalShadowAtlasVersion
            BufferHandle ProbeBuffer[RHISettings::FRAMES_IN_FLIGHT];          // Full PBR only: the probe buffer bound at binding 7
        };

        // (Rid) Full PBR set 2 binding 8: how the probes at binding 7 light this frame. Mirrored in Renderer3DFragmentPBR.glsli
        struct ProbeParamsUBO
        {
            glm::vec4 Params; // x: 1 = sample the probes, y: intensity, z: specular occlusion
        };
        static_assert(sizeof(ProbeParamsUBO) % 16 == 0, "ProbeParamsUBO is mirrored by Renderer3DFragmentPBR.glsli (std140)");
        static constexpr Uint SHADING_MODEL_COUNT = 2; // Indexed by ShadingModel

        void CreateShadingPipelines(ShadingModel model, PipelineDesc desc, const FrameBlackboard& blackBoard);
        void DestroyShadingPipelines(ShadingPipelines& shading);
        ShadingPipelines& GetActiveShading() { return mShading[static_cast<Uint>(mShadingModel)]; }

        void DrawRuns(const FrameContext& ctx, PipelineHandle pipeline, DescriptorSetHandle lightingSet, const Vector<InstancedDraw>& draws);
        void UploadLights(const FrameContext& ctx, const FrameBlackboard& blackBoard);
        void UploadClusters(const FrameContext& ctx, const FrameBlackboard& blackBoard);
        void EnsureClusterIndexCapacity(Uint frameIndex, Uint indexCount);
        void EnsureInstanceCapacity(Uint frameIndex, Uint instanceCount);
        void UpdateDepthStoreOp(const FrameBlackboard& blackBoard);
        void UpdateShadowDescriptors(const FrameContext& ctx, const FrameBlackboard& blackBoard, ShadingPipelines& shading);
        void UpdateEnvironmentDescriptors(const FrameContext& ctx, const FrameBlackboard& blackBoard, ShadingPipelines& shading);
        void UpdateLocalShadowDescriptors(const FrameContext& ctx, const FrameBlackboard& blackBoard, ShadingPipelines& shading);
        void UpdateProbes(const FrameContext& ctx, const FrameBlackboard& blackBoard, ShadingPipelines& shading);
        bool PrepareOcclusion(const FrameBlackboard& blackBoard, const Frustum& frustum); // True when mOcclusion holds this frame's occluders

    private:
        GraphicsRHI* mRHI;
        DescriptorSetHandle mFrameDescriptorSet;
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
        DescriptorSetHandle mSkinnedFrameDescriptorSet; // Frame UBO + lights + skinned instances + skin matrices
        BufferHandle mSkinnedInstanceBuffers[RHISettings::FRAMES_IN_FLIGHT];
        Uint mSkinnedInstanceCapacity[RHISettings::FRAMES_IN_FLIGHT] = {};
        Uint mSkinBufferVersion[RHISettings::FRAMES_IN_FLIGHT] = {}; // FrameBlackboard::SkinBufferVersion each frame's set was written with
        Vector<SkinnedInstance> mVisibleSkinned;
        Vector<SkinnedInstance> mSortedSkinned;
        Vector<DrawItem> mSkinnedDrawItems;
        Vector<InstancedDraw> mSkinnedDraws;

        // Lights (scratch, reused every frame)
        LightUBOData mLightData = {};
        Vector<Pair<float, Uint>> mPointLightOrder;
        Uint mUploadedLightCount = 0; // In the set 0 UBO (the push constant): every light on Mobile, the directional ones on Full PBR

        // (Rid) Clustered Forward+ (Full PBR only, null on Android): point/spot lights, the per-cluster runs and the lookup params, one
        // copy per frame slot. Only the index list grows (doubles) when a frame bins more pairs than it holds
        LightClusters mClusters;
        Vector<Light> mClusteredLights; // This frame's point/spot lights, nearest first: the cluster indices point into it
        BufferHandle mClusterLightBuffers[RHISettings::FRAMES_IN_FLIGHT];
        BufferHandle mClusterGridBuffers[RHISettings::FRAMES_IN_FLIGHT];
        BufferHandle mClusterIndexBuffers[RHISettings::FRAMES_IN_FLIGHT];
        Uint mClusterIndexCapacity[RHISettings::FRAMES_IN_FLIGHT] = {}; // In 16 bit indices
        BufferHandle mClusterUBOs[RHISettings::FRAMES_IN_FLIGHT];
        bool mClusterGridEmpty[RHISettings::FRAMES_IN_FLIGHT] = {};     // The slot's grid already holds zeros: an unlit frame skips the upload
        glm::uvec2 mSceneSize = { 0, 0 };                               // Main pass size, the clusters' tiles are in its pixels

        // Baked probes (Full PBR only, null on Android): an empty probe buffer stands in when the scene has none, binding 7 is never unset
        BufferHandle mEmptyProbeBuffer;
        BufferHandle mProbeParamsUBOs[RHISettings::FRAMES_IN_FLIGHT];
        bool mProbesActive = false; // Stats

        // CPU occlusion culling (OcclusionSettings): rasterized at the start of BuildDrawList, tested by both draw lists
        OcclusionBuffer mOcclusion;
        Vector<Pair<float, Uint>> mOccluderOrder; // Screen size score, MeshList index
        bool mOcclusionActive = false;
        Uint mOccludersDrawn = 0;
        Uint mOccludedSubmeshes = 0;
        Uint mOccludedSkinned = 0;

        bool mDepthStored = true; // Depth is only written back to memory when something samples it later (Example: AO)

        // Stats
        Uint mSubmittedSubmeshes = 0;
        Uint mVisibleSubmeshes = 0;
        Uint mSubmittedSkinned = 0;
        Uint mVisibleSkinnedMeshes = 0;
    };
}
