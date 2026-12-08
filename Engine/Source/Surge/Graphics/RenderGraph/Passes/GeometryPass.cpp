// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Surge/Core/Profiler.hpp"
#include "Surge/Graphics/Renderer/Renderer.hpp"
#include "Surge/Graphics/RenderGraph/Passes/GeometryPass.hpp"
#include "Surge/Graphics/Lighting/LightingData.hpp"
#include "SurgeMath/Frustum.hpp"
#include <imgui.h>

namespace Surge
{
    static constexpr Uint INITIAL_INSTANCE_CAPACITY = 1024; // 64 KB per frame in flight, grows on demand
    static constexpr Uint INITIAL_SKINNED_INSTANCE_CAPACITY = 64;
    static constexpr Uint INITIAL_CLUSTER_INDEX_CAPACITY = 16384; // 16 bit light indices: 32 KB per frame in flight, grows on demand
    static_assert(sizeof(LightUBOData::Lights) / sizeof(Light) == GeometryPass::MAX_LIGHTS, "LightUBOData::Lights must hold GeometryPass::MAX_LIGHTS lights");

    static bool SortDrawItems(const Material* materialA, const Mesh* meshA, Uint submeshA, const Material* materialB, const Mesh* meshB, Uint submeshB)
    {
        // Material first (descriptor set binds), then mesh (vertex/index buffer binds), then submesh (instancing runs)
        if(materialA != materialB)
            return materialA < materialB;
        if(meshA != meshB)
            return meshA < meshB;
        return submeshA < submeshB;
    }

    void GeometryPass::Setup(GraphicsRHI* rhi, FrameBlackboard& blackBoard)
    {
        SURGE_PROFILE_FUNC("GeometryPass::Setup");
        mRHI = rhi;

        // Offscreen color image (blackBoard.FinalImage)
        // 2D pass will use this image to write
        const glm::vec2 windowSize = mContext.WindowSize;
        const glm::uvec2 size = blackBoard.GetSceneSize(static_cast<Uint>(windowSize.x), static_cast<Uint>(windowSize.y));
        mSceneSize = size;

        ImageDesc colorDesc = {};
        colorDesc.Width = size.x;
        colorDesc.Height = size.y;
        colorDesc.Format = ImageFormat::B10G11R11_UFLOAT_PACK32;
        colorDesc.Usage = ImageUsage::COLOR_ATTACHMENT | ImageUsage::SAMPLED;
        colorDesc.DebugName = "GPassColor";
        colorDesc.Sampler = blackBoard.DefaultSampler;
        colorDesc.GenerateImGuiID = true;
        blackBoard.MainPassColorImage = mRHI->CreateImage(colorDesc);

        // Offscreen color image (blackBoard.DepthImage)
        ImageDesc depthDesc = {};
        depthDesc.Width = size.x;
        depthDesc.Height = size.y;
        depthDesc.Format = ImageFormat::D32_SFLOAT;
        depthDesc.Usage = ImageUsage::DEPTH_ATTACHMENT | ImageUsage::SAMPLED; // Sampled by AO + PostProcess (AO upsample)
        depthDesc.GenerateImGuiID = true;
        depthDesc.DebugName = "GPassDepth";
        blackBoard.MainPassDepthImage = mRHI->CreateImage(depthDesc);

        // Offscreen framebuffer
        FramebufferAttachment colorAttachment = {};
        colorAttachment.Handle = blackBoard.MainPassColorImage;
        colorAttachment.Load = LoadOp::CLEAR;
        colorAttachment.Store = StoreOp::STORE;

        FramebufferAttachment depthAttachment = {};
        depthAttachment.Handle = blackBoard.MainPassDepthImage;
        depthAttachment.Load = LoadOp::CLEAR;
        depthAttachment.Store = StoreOp::STORE; // Switched to DONT_CARE in Prepare() while nothing samples it
        mDepthStored = true;

        FramebufferDesc fbDesc = {};
        fbDesc.ColorAttachments[0] = colorAttachment;
        fbDesc.ColorAttachmentCount = 1;
        fbDesc.DepthAttachment = depthAttachment;
        fbDesc.HasDepth = true;
        fbDesc.Width = size.x;
        fbDesc.Height = size.y;
        fbDesc.DebugName = "GPass Framebuffer";
        blackBoard.MainPassFramebuffer = mRHI->CreateFramebuffer(fbDesc);

        // Create Shadow UBOs + the comparison sampler, every shading model's lighting set (set 2) points at them
        BufferDesc shadowUBODesc = {};
        shadowUBODesc.Usage = BufferUsage::UNIFORM;
        shadowUBODesc.HostVisible = true;
        shadowUBODesc.DebugName = "Renderer3D_Shadows";
        shadowUBODesc.Size = sizeof(ShadowUBO);
        for(Uint i = 0; i < RHISettings::FRAMES_IN_FLIGHT; i++)
            blackBoard.ShadowUBOs[i] = mRHI->CreateBuffer(shadowUBODesc);

        SamplerDesc shadowSamplerDesc = {};
        shadowSamplerDesc.WrapU = WrapMode::CLAMP;
        shadowSamplerDesc.WrapV = WrapMode::CLAMP;
        shadowSamplerDesc.CompareEnable = true;
        shadowSamplerDesc.CompareOp_ = CompareOp::LESS_OR_EQUAL;
        shadowSamplerDesc.DebugName = "ShadowComparisonSampler";
        mShadowSampler = mRHI->CreateSampler(shadowSamplerDesc);

        // 3D pipelines: the render state every shading model shares, the shaders differ
        PipelineDesc desc = {};
        desc.Raster.Topo = Topology::TRIANGLE_LIST;
        desc.Raster.Polygon = PolygonMode::FILL;
        desc.Raster.Cull = CullMode::BACK;
        desc.Stencil.Enable = false;
        desc.Depth.TestEnable = true;
        desc.Depth.WriteEnable = true;
        desc.Depth.Op = CompareOp::LESS_OR_EQUAL;
        desc.Blend.Enable = false;
        desc.TargetFramebuffer = blackBoard.MainPassFramebuffer;
        desc.TargetSwapchain = false;

        if constexpr(FULL_PBR_AVAILABLE)
        {
            // (Rid) Probe buffers for Full PBR's set 2, created before its pipelines write them: a header saying "no volumes" for scenes
            // without baked lighting, and the per-frame params
            const ProbeBufferHeader emptyHeader = {};
            BufferDesc emptyDesc = {};
            emptyDesc.Usage = BufferUsage::STORAGE;
            emptyDesc.Size = sizeof(ProbeBufferHeader);
            emptyDesc.InitialData = &emptyHeader;
            emptyDesc.DebugName = "Renderer3D_NoProbes";
            mEmptyProbeBuffer = mRHI->CreateBuffer(emptyDesc);

            BufferDesc paramsDesc = {};
            paramsDesc.Usage = BufferUsage::UNIFORM;
            paramsDesc.HostVisible = true;
            paramsDesc.Size = sizeof(ProbeParamsUBO);
            paramsDesc.DebugName = "Renderer3D_ProbeParams";
            for(Uint i = 0; i < RHISettings::FRAMES_IN_FLIGHT; i++)
                mProbeParamsUBOs[i] = mRHI->CreateBuffer(paramsDesc);

            // (Rid) Clustered Forward+ buffers, fixed size except the index list: 64 KB of lights + 27 KB of grid + 32 KB of indices per slot
            BufferDesc clusterDesc = {};
            clusterDesc.Usage = BufferUsage::STORAGE;
            clusterDesc.HostVisible = true;
            BufferDesc clusterUBODesc = {};
            clusterUBODesc.Usage = BufferUsage::UNIFORM;
            clusterUBODesc.HostVisible = true;
            clusterUBODesc.Size = sizeof(ClusterUBO);
            clusterUBODesc.DebugName = "Renderer3D_ClusterParams";
            for(Uint i = 0; i < RHISettings::FRAMES_IN_FLIGHT; i++)
            {
                clusterDesc.Size = sizeof(Light) * MAX_CLUSTERED_LIGHTS;
                clusterDesc.DebugName = std::format("Renderer3D_ClusterLights Frame: {}", i);
                mClusterLightBuffers[i] = mRHI->CreateBuffer(clusterDesc);
                clusterDesc.Size = sizeof(glm::uvec2) * LightClusters::CLUSTER_COUNT;
                clusterDesc.DebugName = std::format("Renderer3D_ClusterGrid Frame: {}", i);
                mClusterGridBuffers[i] = mRHI->CreateBuffer(clusterDesc);
                mClusterUBOs[i] = mRHI->CreateBuffer(clusterUBODesc);
                EnsureClusterIndexCapacity(i, INITIAL_CLUSTER_INDEX_CAPACITY);
                mClusterGridEmpty[i] = false; // Fresh memory: the first frame writes the grid
            }
            mClusteredLights.reserve(MAX_CLUSTERED_LIGHTS);
        }

        CreateShadingPipelines(ShadingModel::MOBILE, desc, blackBoard);
        if constexpr(FULL_PBR_AVAILABLE) // Desktop always has both: the Editor switches profiles live
            CreateShadingPipelines(ShadingModel::FULL_PBR, desc, blackBoard);
        const ShadingPipelines& mobile = mShading[static_cast<Uint>(ShadingModel::MOBILE)];

        // Create Lights UBO
        BufferDesc gpuLightDesc = {};
        gpuLightDesc.Usage = BufferUsage::UNIFORM;
        gpuLightDesc.HostVisible = true;
        gpuLightDesc.DebugName = "Renderer3D_Lights";
        gpuLightDesc.Size = sizeof(LightUBOData);
        for(Uint i = 0; i < RHISettings::FRAMES_IN_FLIGHT; i++)
            mLightUBOs[i] = mRHI->CreateBuffer(gpuLightDesc);

        // Per-instance transforms
        for(Uint i = 0; i < RHISettings::FRAMES_IN_FLIGHT; i++)
        {
            EnsureInstanceCapacity(i, INITIAL_INSTANCE_CAPACITY);
            EnsureSkinnedInstanceCapacity(i, INITIAL_SKINNED_INSTANCE_CAPACITY);
        }

        // Create DescriptorSetSlot::ZERO
        mFrameDescriptorSet = mRHI->CreateDescriptorSet(mobile.Static, DescriptorSetSlot::ZERO, DescriptorUpdateFrequency::DYNAMIC, "3D_FrameData [Set0]");
        for(Uint i = 0; i < RHISettings::FRAMES_IN_FLIGHT; i++)
        {
            std::array<DescriptorWrite, 3> writes = {};
            writes[0].Binding = 0;
            writes[0].Type = DescriptorType::UNIFORM_BUFFER;
            writes[0].Buffer = blackBoard.FrameUBOs[i];
            writes[0].BufferRange = sizeof(FrameUBO);
            writes[1].Binding = 1;
            writes[1].Type = DescriptorType::UNIFORM_BUFFER;
            writes[1].Buffer = mLightUBOs[i];
            writes[1].BufferRange = sizeof(LightUBOData);
            writes[2].Binding = 2;
            writes[2].Type = DescriptorType::STORAGE_BUFFER;
            writes[2].Buffer = mInstanceBuffers[i];
            writes[2].BufferRange = sizeof(glm::mat4) * mInstanceCapacity[i];
            mRHI->UpdateDescriptorSet(mFrameDescriptorSet, writes.data(), static_cast<Uint>(writes.size()), i);
        }

        mSkinnedFrameDescriptorSet = mRHI->CreateDescriptorSet(mobile.Skinned, DescriptorSetSlot::ZERO, DescriptorUpdateFrequency::DYNAMIC, "3D_SkinnedFrameData [Set0]");
        for(Uint i = 0; i < RHISettings::FRAMES_IN_FLIGHT; i++)
        {
            std::array<DescriptorWrite, 4> writes = {};
            writes[0].Binding = 0;
            writes[0].Type = DescriptorType::UNIFORM_BUFFER;
            writes[0].Buffer = blackBoard.FrameUBOs[i];
            writes[0].BufferRange = sizeof(FrameUBO);
            writes[1].Binding = 1;
            writes[1].Type = DescriptorType::UNIFORM_BUFFER;
            writes[1].Buffer = mLightUBOs[i];
            writes[1].BufferRange = sizeof(LightUBOData);
            writes[2].Binding = 2;
            writes[2].Type = DescriptorType::STORAGE_BUFFER;
            writes[2].Buffer = mSkinnedInstanceBuffers[i];
            writes[2].BufferRange = sizeof(SkinnedInstance) * mSkinnedInstanceCapacity[i];
            writes[3].Binding = 3;
            writes[3].Type = DescriptorType::STORAGE_BUFFER;
            writes[3].Buffer = blackBoard.SkinBuffers[i];
            writes[3].BufferRange = sizeof(SkinMatrix) * blackBoard.SkinBufferCapacity[i];
            mRHI->UpdateDescriptorSet(mSkinnedFrameDescriptorSet, writes.data(), static_cast<Uint>(writes.size()), i);
            mSkinBufferVersion[i] = blackBoard.SkinBufferVersion[i];
        }

        mImageReads.push_back(blackBoard.ShadowAtlas);

        mImageWrites.push_back(blackBoard.MainPassColorImage);
        mImageWrites.push_back(blackBoard.MainPassDepthImage);

        mVisibleTransforms.reserve(INITIAL_INSTANCE_CAPACITY);
        mDrawItems.reserve(INITIAL_INSTANCE_CAPACITY);
        mDraws.reserve(256);
        mVisibleSkinned.reserve(INITIAL_SKINNED_INSTANCE_CAPACITY);
        mSkinnedDrawItems.reserve(INITIAL_SKINNED_INSTANCE_CAPACITY);

        blackBoard.MaterialPipeline = mobile.Static; // TODO: Remove. Materials create their set 1 from it, it binds with every model's pipelines
    }

    void GeometryPass::CreateShadingPipelines(ShadingModel model, PipelineDesc desc, const FrameBlackboard& blackBoard)
    {
        const bool pbr = model == ShadingModel::FULL_PBR;
        SG_ASSERT(!pbr || FULL_PBR_AVAILABLE, "[GeometryPass] Full PBR shaders are only loaded on desktop");
        SG_ASSERT(!pbr || !blackBoard.DFGLut.IsNull(), "[GeometryPass] Full PBR samples the DFG LUT: the Renderer creates it before the passes set up");
        ShadingPipelines& shading = mShading[static_cast<Uint>(model)];
        SG_ASSERT(shading.Static.IsNull(), "[GeometryPass] Shading model pipelines created twice");

        desc.Shader_ = mContext.Shaders->Get(pbr ? "Renderer3DPBR.glsl" : "Renderer3D.glsl");
        desc.DebugName = pbr ? "Renderer3DPBR" : "Renderer3D";
        shading.Static = mRHI->CreatePipeline(desc);

        // Same state, skinned vertex layout. Its sets 1 and 2 are the static pipeline's (same fragment include), so the materials'
        // sets and this model's lighting set bind with it too
        desc.Shader_ = mContext.Shaders->Get(pbr ? "Renderer3DSkinnedPBR.glsl" : "Renderer3DSkinned.glsl");
        desc.DebugName = pbr ? "Renderer3DSkinnedPBR" : "Renderer3DSkinned";
        shading.Skinned = mRHI->CreatePipeline(desc);

        // Set 2: the atlas binding is rewritten when ShadowPass recreates the atlas, the environment maps' when the Renderer's
        // EnvironmentMap swaps or recreates them. The DFG LUT never changes
        shading.LightingSet = mRHI->CreateDescriptorSet(shading.Static, DescriptorSetSlot::TWO, DescriptorUpdateFrequency::DYNAMIC, pbr ? "Lighting PBR [Set2]" : "Lighting [Set2]");
        SG_ASSERT(!pbr || (!blackBoard.LocalShadowAtlas.IsNull() && !blackBoard.LocalShadowUBOs[0].IsNull()), "[GeometryPass] Full PBR samples local shadows: LocalShadowPass sets up before this pass");
        for(Uint i = 0; i < RHISettings::FRAMES_IN_FLIGHT; i++)
        {
            std::array<DescriptorWrite, 13> writes = {};
            writes[0].Binding = 0;
            writes[0].Type = DescriptorType::TEXTURE;
            writes[0].Sampler = mShadowSampler;
            writes[0].Texture = blackBoard.ShadowAtlas;
            writes[1].Binding = 1;
            writes[1].Type = DescriptorType::UNIFORM_BUFFER;
            writes[1].Buffer = blackBoard.ShadowUBOs[i];
            writes[1].BufferRange = sizeof(ShadowUBO);
            writes[2].Binding = 2;
            writes[2].Type = DescriptorType::TEXTURE;
            writes[2].Sampler = blackBoard.EnvironmentSampler;
            writes[2].Texture = blackBoard.EnvironmentMap;
            writes[3].Binding = 3;
            writes[3].Type = DescriptorType::TEXTURE;
            writes[3].Sampler = blackBoard.EnvironmentSampler;
            writes[3].Texture = blackBoard.IrradianceMap;
            writes[4].Binding = 4;
            writes[4].Type = DescriptorType::TEXTURE;
            writes[4].Sampler = blackBoard.LinearClampSampler;
            writes[4].Texture = blackBoard.DFGLut;
            // (Rid) Full PBR: the spot/point shadow atlas (same comparison sampler as the cascades) + where each light's tiles are
            writes[5].Binding = 5;
            writes[5].Type = DescriptorType::TEXTURE;
            writes[5].Sampler = mShadowSampler;
            writes[5].Texture = blackBoard.LocalShadowAtlas;
            writes[6].Binding = 6;
            writes[6].Type = DescriptorType::UNIFORM_BUFFER;
            writes[6].Buffer = blackBoard.LocalShadowUBOs[i];
            writes[6].BufferRange = sizeof(LocalShadowUBO);
            // (Rid) Full PBR: baked light probes (no volumes until a scene submits some, UpdateProbes) + how they light
            writes[7].Binding = 7;
            writes[7].Type = DescriptorType::STORAGE_BUFFER;
            writes[7].Buffer = mEmptyProbeBuffer;
            writes[8].Binding = 8;
            writes[8].Type = DescriptorType::UNIFORM_BUFFER;
            writes[8].Buffer = mProbeParamsUBOs[i];
            writes[8].BufferRange = sizeof(ProbeParamsUBO);
            // (Rid) Full PBR: Clustered Forward+, the point/spot lights + each cluster's (first, count) + the light indices + the lookup params
            writes[9].Binding = 9;
            writes[9].Type = DescriptorType::STORAGE_BUFFER;
            writes[9].Buffer = mClusterLightBuffers[i];
            writes[9].BufferRange = sizeof(Light) * MAX_CLUSTERED_LIGHTS;
            writes[10].Binding = 10;
            writes[10].Type = DescriptorType::STORAGE_BUFFER;
            writes[10].Buffer = mClusterGridBuffers[i];
            writes[10].BufferRange = sizeof(glm::uvec2) * LightClusters::CLUSTER_COUNT;
            writes[11].Binding = 11;
            writes[11].Type = DescriptorType::STORAGE_BUFFER;
            writes[11].Buffer = mClusterIndexBuffers[i];
            writes[11].BufferRange = sizeof(uint16_t) * mClusterIndexCapacity[i];
            writes[12].Binding = 12;
            writes[12].Type = DescriptorType::UNIFORM_BUFFER;
            writes[12].Buffer = mClusterUBOs[i];
            writes[12].BufferRange = sizeof(ClusterUBO);
            mRHI->UpdateDescriptorSet(shading.LightingSet, writes.data(), pbr ? 13u : 4u, i);
            shading.ProbeBuffer[i] = mEmptyProbeBuffer;
            shading.ShadowAtlasVersion[i] = blackBoard.ShadowAtlasVersion;
            shading.EnvironmentVersion[i] = blackBoard.EnvironmentVersion;
            shading.LocalShadowAtlasVersion[i] = blackBoard.LocalShadowAtlasVersion;
        }
    }

    void GeometryPass::DestroyShadingPipelines(ShadingPipelines& shading)
    {
        if(shading.Static.IsNull())
            return; // Full PBR on Android: never created

        mRHI->DestroyPipeline(shading.Static);
        mRHI->DestroyPipeline(shading.Skinned);
        mRHI->DestroyDescriptorSet(shading.LightingSet);
        shading = {};
    }

    void GeometryPass::EnsureInstanceCapacity(Uint frameIndex, Uint instanceCount)
    {
        if(instanceCount <= mInstanceCapacity[frameIndex] && !mInstanceBuffers[frameIndex].IsNull())
            return;

        Uint capacity = std::max(mInstanceCapacity[frameIndex], INITIAL_INSTANCE_CAPACITY);
        while(capacity < instanceCount)
            capacity *= 2;

        if(!mInstanceBuffers[frameIndex].IsNull())
            mRHI->DestroyBuffer(mInstanceBuffers[frameIndex]); // Deferred, the previous use of this frame slot has already retired

        BufferDesc desc = {};
        desc.Usage = BufferUsage::STORAGE;
        desc.HostVisible = true;
        desc.Size = sizeof(glm::mat4) * capacity;
        desc.DebugName = std::format("Renderer3D_Instances Frame: {}", frameIndex);
        mInstanceBuffers[frameIndex] = mRHI->CreateBuffer(desc);

        const bool resized = mInstanceCapacity[frameIndex] != 0;
        mInstanceCapacity[frameIndex] = capacity;

        // Setup writes the full set itself, afterwards only this frame's binding needs refreshing (done before the set is bound this frame)
        if(resized)
        {
            DescriptorWrite write = {};
            write.Binding = 2;
            write.Type = DescriptorType::STORAGE_BUFFER;
            write.Buffer = mInstanceBuffers[frameIndex];
            write.BufferRange = sizeof(glm::mat4) * capacity;
            mRHI->UpdateDescriptorSet(mFrameDescriptorSet, &write, 1, frameIndex);
        }
    }

    void GeometryPass::EnsureSkinnedInstanceCapacity(Uint frameIndex, Uint instanceCount)
    {
        if(instanceCount <= mSkinnedInstanceCapacity[frameIndex] && !mSkinnedInstanceBuffers[frameIndex].IsNull())
            return;

        Uint capacity = std::max(mSkinnedInstanceCapacity[frameIndex], INITIAL_SKINNED_INSTANCE_CAPACITY);
        while(capacity < instanceCount)
            capacity *= 2;

        if(!mSkinnedInstanceBuffers[frameIndex].IsNull())
            mRHI->DestroyBuffer(mSkinnedInstanceBuffers[frameIndex]); // Deferred, the previous use of this frame slot has already retired

        BufferDesc desc = {};
        desc.Usage = BufferUsage::STORAGE;
        desc.HostVisible = true;
        desc.Size = sizeof(SkinnedInstance) * capacity;
        desc.DebugName = std::format("Renderer3D_SkinnedInstances Frame: {}", frameIndex);
        mSkinnedInstanceBuffers[frameIndex] = mRHI->CreateBuffer(desc);

        const bool resized = mSkinnedInstanceCapacity[frameIndex] != 0;
        mSkinnedInstanceCapacity[frameIndex] = capacity;
        if(resized)
        {
            DescriptorWrite write = {};
            write.Binding = 2;
            write.Type = DescriptorType::STORAGE_BUFFER;
            write.Buffer = mSkinnedInstanceBuffers[frameIndex];
            write.BufferRange = sizeof(SkinnedInstance) * capacity;
            mRHI->UpdateDescriptorSet(mSkinnedFrameDescriptorSet, &write, 1, frameIndex);
        }
    }

    void GeometryPass::EnsureClusterIndexCapacity(Uint frameIndex, Uint indexCount)
    {
        if(indexCount <= mClusterIndexCapacity[frameIndex] && !mClusterIndexBuffers[frameIndex].IsNull())
            return;

        Uint capacity = std::max(mClusterIndexCapacity[frameIndex], INITIAL_CLUSTER_INDEX_CAPACITY);
        while(capacity < indexCount)
            capacity *= 2;

        if(!mClusterIndexBuffers[frameIndex].IsNull())
            mRHI->DestroyBuffer(mClusterIndexBuffers[frameIndex]); // Deferred, the previous use of this frame slot has already retired

        BufferDesc desc = {};
        desc.Usage = BufferUsage::STORAGE;
        desc.HostVisible = true;
        desc.Size = sizeof(uint16_t) * capacity;
        desc.DebugName = std::format("Renderer3D_ClusterIndices Frame: {}", frameIndex);
        mClusterIndexBuffers[frameIndex] = mRHI->CreateBuffer(desc);

        const bool resized = mClusterIndexCapacity[frameIndex] != 0;
        mClusterIndexCapacity[frameIndex] = capacity;

        // Setup's CreateShadingPipelines writes the whole set, afterwards only this frame's binding is refreshed (before it binds)
        if(resized)
        {
            DescriptorWrite write = {};
            write.Binding = 11;
            write.Type = DescriptorType::STORAGE_BUFFER;
            write.Buffer = mClusterIndexBuffers[frameIndex];
            write.BufferRange = sizeof(uint16_t) * capacity;
            mRHI->UpdateDescriptorSet(mShading[static_cast<Uint>(ShadingModel::FULL_PBR)].LightingSet, &write, 1, frameIndex);
        }
    }

    void GeometryPass::UpdateSkinDescriptors(const FrameContext& ctx, const FrameBlackboard& blackBoard)
    {
        // Renderer::UploadSkinMatrices grew this frame's buffer (before any pass prepared)
        if(mSkinBufferVersion[ctx.FrameIndex] == blackBoard.SkinBufferVersion[ctx.FrameIndex])
            return;

        DescriptorWrite write = {};
        write.Binding = 3;
        write.Type = DescriptorType::STORAGE_BUFFER;
        write.Buffer = blackBoard.SkinBuffers[ctx.FrameIndex];
        write.BufferRange = sizeof(SkinMatrix) * blackBoard.SkinBufferCapacity[ctx.FrameIndex];
        mRHI->UpdateDescriptorSet(mSkinnedFrameDescriptorSet, &write, 1, ctx.FrameIndex);
        mSkinBufferVersion[ctx.FrameIndex] = blackBoard.SkinBufferVersion[ctx.FrameIndex];
    }

    void GeometryPass::UpdateDepthStoreOp(const FrameBlackboard& blackBoard)
    {
        // Writing a full resolution D32 buffer back to DRAM every frame is pure bandwidth unless AO (and the AO upsample in PostProcess) or TAA reads it
        const bool depthNeeded = blackBoard.AOSettings.Enable || blackBoard.TemporalAA;
        if(depthNeeded == mDepthStored)
            return;

        FramebufferDesc desc = mRHI->GetDesc(blackBoard.MainPassFramebuffer);
        desc.DepthAttachment.Store = depthNeeded ? StoreOp::STORE : StoreOp::DONT_CARE;
        mRHI->RecreateFramebuffer(blackBoard.MainPassFramebuffer, desc); // Render pass compatible, pipelines stay valid
        mDepthStored = depthNeeded;
    }

    void GeometryPass::UpdateShadowDescriptors(const FrameContext& ctx, const FrameBlackboard& blackBoard, ShadingPipelines& shading)
    {
        // ShadowPass::Prepare (runs before this pass) recreated the atlas: new image view. Only this frame's copy is rewritten,
        // the other frame in flight may still be reading its own until its slot comes around. A model that was inactive catches
        // up the frame it becomes active (its versions are older)
        if(shading.ShadowAtlasVersion[ctx.FrameIndex] == blackBoard.ShadowAtlasVersion)
            return;

        DescriptorWrite write = {};
        write.Binding = 0;
        write.Type = DescriptorType::TEXTURE;
        write.Sampler = mShadowSampler;
        write.Texture = blackBoard.ShadowAtlas;
        mRHI->UpdateDescriptorSet(shading.LightingSet, &write, 1, ctx.FrameIndex);
        shading.ShadowAtlasVersion[ctx.FrameIndex] = blackBoard.ShadowAtlasVersion;
    }

    void GeometryPass::UpdateEnvironmentDescriptors(const FrameContext& ctx, const FrameBlackboard& blackBoard, ShadingPipelines& shading)
    {
        // The Renderer's EnvironmentMap swapped its double buffered maps (a rebuild finished) or recreated them (resolution change)
        if(shading.EnvironmentVersion[ctx.FrameIndex] == blackBoard.EnvironmentVersion)
            return;

        std::array<DescriptorWrite, 2> writes = {};
        writes[0].Binding = 2;
        writes[0].Type = DescriptorType::TEXTURE;
        writes[0].Sampler = blackBoard.EnvironmentSampler;
        writes[0].Texture = blackBoard.EnvironmentMap;
        writes[1].Binding = 3;
        writes[1].Type = DescriptorType::TEXTURE;
        writes[1].Sampler = blackBoard.EnvironmentSampler;
        writes[1].Texture = blackBoard.IrradianceMap;
        mRHI->UpdateDescriptorSet(shading.LightingSet, writes.data(), static_cast<Uint>(writes.size()), ctx.FrameIndex);
        shading.EnvironmentVersion[ctx.FrameIndex] = blackBoard.EnvironmentVersion;
    }

    void GeometryPass::UpdateLocalShadowDescriptors(const FrameContext& ctx, const FrameBlackboard& blackBoard, ShadingPipelines& shading)
    {
        // LocalShadowPass::Prepare gave the atlas its real size (or a new one): new image view, Full PBR only binds it
        if(mShadingModel != ShadingModel::FULL_PBR || shading.LocalShadowAtlasVersion[ctx.FrameIndex] == blackBoard.LocalShadowAtlasVersion)
            return;

        DescriptorWrite write = {};
        write.Binding = 5;
        write.Type = DescriptorType::TEXTURE;
        write.Sampler = mShadowSampler;
        write.Texture = blackBoard.LocalShadowAtlas;
        mRHI->UpdateDescriptorSet(shading.LightingSet, &write, 1, ctx.FrameIndex);
        shading.LocalShadowAtlasVersion[ctx.FrameIndex] = blackBoard.LocalShadowAtlasVersion;
    }

    void GeometryPass::UpdateProbes(const FrameContext& ctx, const FrameBlackboard& blackBoard, ShadingPipelines& shading)
    {
        mProbesActive = false;
        if(mShadingModel != ShadingModel::FULL_PBR)
            return;

        // (Rid) Rebind only when the asset changed (scene switch, a new bake); the params are 16 bytes a frame
        const LightingData* data = blackBoard.Probes.Enable ? blackBoard.BakedLighting : nullptr;
        mProbesActive = data && !data->GetVolumes().empty();
        const BufferHandle buffer = mProbesActive ? data->GetBuffer() : mEmptyProbeBuffer;
        if(shading.ProbeBuffer[ctx.FrameIndex] != buffer)
        {
            DescriptorWrite write = {};
            write.Binding = 7;
            write.Type = DescriptorType::STORAGE_BUFFER;
            write.Buffer = buffer;
            write.BufferRange = mProbesActive ? data->GetBufferSize() : sizeof(ProbeBufferHeader);
            mRHI->UpdateDescriptorSet(shading.LightingSet, &write, 1, ctx.FrameIndex);
            shading.ProbeBuffer[ctx.FrameIndex] = buffer;
        }

        ProbeParamsUBO params = {};
        params.Params = { mProbesActive ? 1.0f : 0.0f, glm::max(blackBoard.Probes.Intensity, 0.0f), glm::clamp(blackBoard.Probes.SpecularOcclusion, 0.0f, 1.0f), 0.0f };
        mRHI->UploadBuffer(mProbeParamsUBOs[ctx.FrameIndex], &params, sizeof(params), 0);
    }

    void GeometryPass::UploadLights(const FrameContext& ctx, const FrameBlackboard& blackBoard)
    {
        // Pick the lights that matter: every directional light first, then point/spot lights that touch the view frustum, nearest first.
        // Mobile: the shader loops over all uploaded lights per pixel, so this cap is the per-pixel lighting budget. Full PBR: the
        // directional lights stay in the UBO, the point/spot lights are binned into clusters (UploadClusters), a pixel loops only its own
        const bool clustered = mShadingModel == ShadingModel::FULL_PBR;
        const Uint budget = std::min(blackBoard.Lighting.MaxLights, clustered ? MAX_CLUSTERED_LIGHTS : MAX_LIGHTS);
        const Frustum frustum(blackBoard.ViewProjection);

        Uint count = 0;
        mPointLightOrder.clear();
        mClusteredLights.clear();
        for(Uint i = 0; i < static_cast<Uint>(blackBoard.LightList.size()); i++)
        {
            const Light& light = blackBoard.LightList[i].GPULight;
            if(light.PositionType.w == static_cast<float>(LightType::DIRECTIONAL))
            {
                if(count < std::min(budget, MAX_LIGHTS))
                    mLightData.Lights[count++] = light;
                continue;
            }

            // Spot lights cull with the sphere around their cone, which is tighter than the one of their range
            const glm::vec4 sphere = GetLightBoundingSphere(light);
            if(!frustum.IntersectsSphere(glm::vec3(sphere), sphere.w))
                continue;

            const float distance = glm::length(glm::vec3(sphere) - blackBoard.CameraPosition) - sphere.w;
            mPointLightOrder.push_back({ distance, i });
        }

        if(count < budget && !mPointLightOrder.empty())
        {
            const Uint remaining = std::min(budget - count, static_cast<Uint>(mPointLightOrder.size()));
            std::partial_sort(mPointLightOrder.begin(), mPointLightOrder.begin() + remaining, mPointLightOrder.end(),
                              [](const Pair<float, Uint>& a, const Pair<float, Uint>& b) { return a.Data1 < b.Data1; });

            for(Uint i = 0; i < remaining; i++)
            {
                const Light& light = blackBoard.LightList[mPointLightOrder[i].Data2].GPULight;
                if(clustered)
                    mClusteredLights.push_back(light);
                else
                    mLightData.Lights[count++] = light;
            }
        }
        SG_ASSERT(count <= MAX_LIGHTS && mClusteredLights.size() <= MAX_CLUSTERED_LIGHTS, "[GeometryPass] Light budget overflow");

        const Environnment& env = blackBoard.Env;
        if(env.HasEnvironment)
        {
            mLightData.SkyAmbient = env.SkyAmbient;
            mLightData.HorizonAmbient = env.HorizonAmbient;
            mLightData.GroundAmbient = env.GroundAmbient;
        }
        else
        {
            mLightData.SkyAmbient = glm::vec3(0.0f);
            mLightData.HorizonAmbient = glm::vec3(0.0f);
            mLightData.GroundAmbient = glm::vec3(0.0f);
        }

        // Without a map (reflections off) the shader falls back to the ambient colors for both diffuse and reflections. The irradiance
        // map only replaces the colors when it holds the sky: a map of the colors' own gradient lights like the colors, for one more sample
        const bool hasMap = blackBoard.HasEnvironmentMap;
        mLightData.EnvironmentIntensity = hasMap ? glm::max(blackBoard.Reflections.Intensity, 0.0f) : 0.0f;
        mLightData.EnvironmentMaxLod = hasMap ? blackBoard.EnvironmentMaxLod : -1.0f;
        mLightData.DiffuseFromEnvironment = hasMap && env.HasEnvironment && env.ShowSky && env.AmbientFromSky ? glm::max(env.SkyLightIntensity, 0.0f) : -1.0f;

        // Only the header + the lights in use, not the whole MAX_LIGHTS entry array
        const Uint uploadSize = static_cast<Uint>(offsetof(LightUBOData, Lights) + sizeof(Light) * count);
        mRHI->UploadBuffer(mLightUBOs[ctx.FrameIndex], &mLightData, uploadSize, 0);
        mUploadedLightCount = count;

        if(clustered)
            UploadClusters(ctx, blackBoard);
    }

    void GeometryPass::UploadClusters(const FrameContext& ctx, const FrameBlackboard& blackBoard)
    {
        SG_ASSERT(FULL_PBR_AVAILABLE && !mClusterUBOs[ctx.FrameIndex].IsNull(), "[GeometryPass] Clusters are Full PBR only");
        LightClusters::ViewDesc view = {};
        view.View = blackBoard.ViewMatrix;
        view.Projection = blackBoard.ProjectionMatrix; // Unjittered: the TAA jitter is sub-pixel, a cluster's box is not
        view.TargetSize = mSceneSize;
        view.Near = blackBoard.CameraNearFarPlane.x;
        view.Far = blackBoard.CameraNearFarPlane.y;
        view.ClusterDistance = glm::clamp(blackBoard.Lighting.ClusterDistance, LightingSettings::MIN_CLUSTER_DISTANCE, LightingSettings::MAX_CLUSTER_DISTANCE);
        view.HeatMap = blackBoard.Lighting.ShowClusters;
        mClusters.Build(view, mClusteredLights);

        // Only the bytes in use. A frame without point/spot lights leaves the slot's grid at zero after one upload
        const Uint frame = ctx.FrameIndex;
        if(!mClusteredLights.empty())
            mRHI->UploadBuffer(mClusterLightBuffers[frame], mClusteredLights.data(), static_cast<Uint>(sizeof(Light) * mClusteredLights.size()), 0);

        const bool empty = mClusters.GetIndexCount() == 0;
        if(!empty || !mClusterGridEmpty[frame])
        {
            mRHI->UploadBuffer(mClusterGridBuffers[frame], mClusters.GetGrid().data(), static_cast<Uint>(sizeof(glm::uvec2) * mClusters.GetGrid().size()), 0);
            mClusterGridEmpty[frame] = empty;
        }

        const Vector<uint16_t>& indices = mClusters.GetIndices();
        if(!indices.empty())
        {
            EnsureClusterIndexCapacity(frame, static_cast<Uint>(indices.size()));
            mRHI->UploadBuffer(mClusterIndexBuffers[frame], indices.data(), static_cast<Uint>(sizeof(uint16_t) * indices.size()), 0);
        }
        mRHI->UploadBuffer(mClusterUBOs[frame], &mClusters.GetParams(), sizeof(ClusterUBO), 0);
    }

    bool GeometryPass::PrepareOcclusion(const FrameBlackboard& blackBoard, const Frustum& frustum)
    {
        mOccludersDrawn = 0;
        const OcclusionSettings& settings = blackBoard.Occlusion;
        if(!settings.Enable || settings.MaxOccluders == 0 || blackBoard.ScreenWidth <= 0.0f || blackBoard.ScreenHeight <= 0.0f)
            return false;
        SURGE_PROFILE_FUNC("GeometryPass::PrepareOcclusion");

        // (Rid) The occluders that cover the most screen: (radius / distance)^2 of their proxy's bounds, frustum culled first.
        // Everything in the camera's way (distance < radius) scores highest, unless its box holds the eye
        mOccluderOrder.clear();
        for(Uint i = 0; i < static_cast<Uint>(blackBoard.MeshList.size()); i++)
        {
            const MeshSubmitCmd& cmd = blackBoard.MeshList[i];
            if(cmd.SkinOffset != INVALID_SKIN_OFFSET || !cmd.Mesh_->HasOccluder())
                continue;

            const AABB& bounds = cmd.Mesh_->GetOccluderBounds();
            if(!frustum.IntersectsAABB(bounds, cmd.Transform))
                continue;

            const glm::vec3 center = glm::vec3(cmd.Transform * glm::vec4((bounds.Min + bounds.Max) * 0.5f, 1.0f));
            const glm::vec3 scale = { glm::length(glm::vec3(cmd.Transform[0])), glm::length(glm::vec3(cmd.Transform[1])), glm::length(glm::vec3(cmd.Transform[2])) };
            const float radius = glm::length((bounds.Max - bounds.Min) * scale) * 0.5f;
            const glm::vec3 toCenter = center - blackBoard.CameraPosition;
            const float distanceSquare = glm::dot(toCenter, toCenter);
            if(distanceSquare <= radius * radius)
            {
                // (Rid) An occluder around the eye (the camera inside or on a building's box) is seen from inside: the renderer culls those
                // back faces and shows what lies past them, but the buffer took the box as solid and culled the whole view. Skipped, with
                // 10 cm of margin so standing on a face counts as inside. Only tested inside the bounding sphere: one inverse, rarely
                const glm::vec3 local = glm::vec3(glm::inverse(cmd.Transform) * glm::vec4(blackBoard.CameraPosition, 1.0f));
                const glm::vec3 margin = 0.1f / glm::max(scale, glm::vec3(1e-6f));
                if(glm::all(glm::greaterThanEqual(local, bounds.Min - margin)) && glm::all(glm::lessThanEqual(local, bounds.Max + margin)))
                    continue;
            }
            const float score = distanceSquare <= radius * radius ? FLT_MAX : (radius * radius) / distanceSquare;
            mOccluderOrder.push_back({ score, i });
        }
        if(mOccluderOrder.empty())
            return false;

        const Uint occluderCount = std::min(settings.MaxOccluders, static_cast<Uint>(mOccluderOrder.size()));
        std::partial_sort(mOccluderOrder.begin(), mOccluderOrder.begin() + occluderCount, mOccluderOrder.end(),
                          [](const Pair<float, Uint>& a, const Pair<float, Uint>& b) { return a.Data1 > b.Data1; });

        // The buffer keeps the screen's aspect ratio, so its pixels stay square
        const Uint width = std::clamp(settings.BufferWidth, OcclusionSettings::MIN_BUFFER_WIDTH, OcclusionSettings::MAX_BUFFER_WIDTH);
        const Uint height = std::max(static_cast<Uint>(static_cast<float>(width) * blackBoard.ScreenHeight / blackBoard.ScreenWidth + 0.5f), 4u);
        mOcclusion.Begin(blackBoard.ViewProjection, width, height);
        for(Uint i = 0; i < occluderCount; i++)
        {
            const MeshSubmitCmd& cmd = blackBoard.MeshList[mOccluderOrder[i].Data2];
            mOcclusion.RasterizeOccluder(cmd.Transform, cmd.Mesh_->GetOccluderPositions(), cmd.Mesh_->GetOccluderIndices());
        }
        mOccludersDrawn = occluderCount;
        return true;
    }

    void GeometryPass::BuildDrawList(const FrameContext& ctx, const FrameBlackboard& blackBoard)
    {
        SURGE_PROFILE_FUNC("GeometryPass::BuildDrawList");

        const Frustum frustum(blackBoard.ViewProjection);
        mVisibleTransforms.clear();
        mDrawItems.clear();
        mDraws.clear();
        mSubmittedSubmeshes = 0;
        mOccludedSubmeshes = 0;
        mOcclusionActive = PrepareOcclusion(blackBoard, frustum);

        for(const MeshSubmitCmd& cmd : blackBoard.MeshList)
        {
            if(cmd.SkinOffset != INVALID_SKIN_OFFSET)
                continue; // BuildSkinnedDrawList

            const Mesh& mesh = *cmd.Mesh_;
            const Vector<Submesh>& submeshes = mesh.GetSubmeshes();
            mSubmittedSubmeshes += static_cast<Uint>(submeshes.size());

            for(Uint i = 0; i < static_cast<Uint>(submeshes.size()); i++)
            {
                const Submesh& submesh = submeshes[i];
                const glm::mat4 transform = cmd.Transform * submesh.Transform;
                if(!frustum.IntersectsAABB(submesh.BoundingBox, transform))
                    continue;
                if(mOcclusionActive && !mOcclusion.IsVisible(submesh.BoundingBox, transform))
                {
                    mOccludedSubmeshes++;
                    continue;
                }

                mDrawItems.push_back({ mesh.GetMaterialPtrAtIndex(submesh.MaterialIndex), &mesh, i, static_cast<Uint>(mVisibleTransforms.size()) });
                mVisibleTransforms.push_back(transform);
            }
        }
        mVisibleSubmeshes = static_cast<Uint>(mDrawItems.size());

        if(mDrawItems.empty())
            return;

        std::sort(mDrawItems.begin(), mDrawItems.end(), [](const DrawItem& a, const DrawItem& b)
        {
            return SortDrawItems(a.Material_, a.Mesh_, a.SubmeshIndex, b.Material_, b.Mesh_, b.SubmeshIndex);
        });

        const Uint instanceCount = static_cast<Uint>(mDrawItems.size());
        EnsureInstanceCapacity(ctx.FrameIndex, instanceCount);

        // Transforms in sorted order, so every run of identical draws is one contiguous instance range
        mSortedTransforms.resize(instanceCount);
        for(Uint i = 0; i < instanceCount; i++)
            mSortedTransforms[i] = mVisibleTransforms[mDrawItems[i].TransformIndex];
        mRHI->UploadBuffer(mInstanceBuffers[ctx.FrameIndex], mSortedTransforms.data(), static_cast<Uint>(sizeof(glm::mat4) * instanceCount), 0);

        for(Uint i = 0; i < instanceCount; i++)
        {
            const DrawItem& item = mDrawItems[i];
            if(!mDraws.empty())
            {
                InstancedDraw& last = mDraws.back();
                if(last.Material_ == item.Material_ && last.Mesh_ == item.Mesh_ && last.SubmeshIndex == item.SubmeshIndex)
                {
                    last.InstanceCount++;
                    continue;
                }
            }
            mDraws.push_back({ item.Material_, item.Mesh_, item.SubmeshIndex, i, 1 });
        }
    }

    void GeometryPass::BuildSkinnedDrawList(const FrameContext& ctx, const FrameBlackboard& blackBoard)
    {
        SURGE_PROFILE_FUNC("GeometryPass::BuildSkinnedDrawList");

        const Frustum frustum(blackBoard.ViewProjection);
        mVisibleSkinned.clear();
        mSkinnedDrawItems.clear();
        mSkinnedDraws.clear();
        mSubmittedSkinned = 0;
        mVisibleSkinnedMeshes = 0;
        mOccludedSkinned = 0;

        for(const MeshSubmitCmd& cmd : blackBoard.MeshList)
        {
            if(cmd.SkinOffset == INVALID_SKIN_OFFSET)
                continue;

            // One box for the whole pose: the submesh bounds are rest pose, the skin moves the vertices anywhere
            mSubmittedSkinned++;
            if(!frustum.IntersectsAABB(cmd.SkinBounds, cmd.Transform))
                continue;
            if(mOcclusionActive && !mOcclusion.IsVisible(cmd.SkinBounds, cmd.Transform))
            {
                mOccludedSkinned++;
                continue;
            }

            mVisibleSkinnedMeshes++;
            const Mesh& mesh = *cmd.Mesh_;
            const Uint submeshCount = static_cast<Uint>(mesh.GetSubmeshes().size());
            for(Uint i = 0; i < submeshCount; i++)
            {
                mSkinnedDrawItems.push_back({ mesh.GetMaterialPtrAtIndex(mesh.GetSubmeshes()[i].MaterialIndex), &mesh, i, static_cast<Uint>(mVisibleSkinned.size()) });
                mVisibleSkinned.push_back({ cmd.Transform, cmd.SkinOffset, {} });
            }
        }

        if(mSkinnedDrawItems.empty())
            return;

        std::sort(mSkinnedDrawItems.begin(), mSkinnedDrawItems.end(), [](const DrawItem& a, const DrawItem& b)
        {
            return SortDrawItems(a.Material_, a.Mesh_, a.SubmeshIndex, b.Material_, b.Mesh_, b.SubmeshIndex);
        });

        const Uint instanceCount = static_cast<Uint>(mSkinnedDrawItems.size());
        EnsureSkinnedInstanceCapacity(ctx.FrameIndex, instanceCount);

        mSortedSkinned.resize(instanceCount);
        for(Uint i = 0; i < instanceCount; i++)
            mSortedSkinned[i] = mVisibleSkinned[mSkinnedDrawItems[i].TransformIndex];
        mRHI->UploadBuffer(mSkinnedInstanceBuffers[ctx.FrameIndex], mSortedSkinned.data(), static_cast<Uint>(sizeof(SkinnedInstance) * instanceCount), 0);

        for(Uint i = 0; i < instanceCount; i++)
        {
            const DrawItem& item = mSkinnedDrawItems[i];
            if(!mSkinnedDraws.empty())
            {
                InstancedDraw& last = mSkinnedDraws.back();
                if(last.Material_ == item.Material_ && last.Mesh_ == item.Mesh_ && last.SubmeshIndex == item.SubmeshIndex)
                {
                    last.InstanceCount++;
                    continue;
                }
            }
            mSkinnedDraws.push_back({ item.Material_, item.Mesh_, item.SubmeshIndex, i, 1 });
        }
    }

    void GeometryPass::Prepare(const FrameContext& ctx, FrameBlackboard& blackBoard)
    {
        SURGE_PROFILE_FUNC("GeometryPass::Prepare");
        UpdateDepthStoreOp(blackBoard);

        // Constant MOBILE where !FULL_PBR_AVAILABLE: Android only ever touches the mobile slot
        mShadingModel = ResolveShadingModel(blackBoard.Lighting.Shading);
        ShadingPipelines& shading = GetActiveShading();
        SG_ASSERT(!shading.Static.IsNull(), "[GeometryPass] The active shading model has no pipelines");
        UpdateShadowDescriptors(ctx, blackBoard, shading);
        UpdateEnvironmentDescriptors(ctx, blackBoard, shading);
        UpdateLocalShadowDescriptors(ctx, blackBoard, shading);
        UpdateProbes(ctx, blackBoard, shading);
        UpdateSkinDescriptors(ctx, blackBoard);
        UploadLights(ctx, blackBoard);
        BuildDrawList(ctx, blackBoard);
        BuildSkinnedDrawList(ctx, blackBoard);
        blackBoard.HasSceneGeometry = !mDraws.empty() || !mSkinnedDraws.empty();
    }

    void GeometryPass::Execute(const FrameContext& ctx, const FrameBlackboard&)
    {
        SURGE_PROFILE_FUNC("GeometryPass::Execute");
        const ShadingPipelines& shading = GetActiveShading();

        if(!mDraws.empty())
        {
            mRHI->CmdBindPipeline(ctx, shading.Static);
            mRHI->CmdBindDescriptorSet(ctx, shading.Static, mFrameDescriptorSet, DescriptorSetSlot::ZERO);
            DrawRuns(ctx, shading.Static, shading.LightingSet, mDraws);
        }

        if(!mSkinnedDraws.empty())
        {
            // Set 0 differs between the two pipelines, so binding this one disturbs every set: they are bound again in DrawRuns
            mRHI->CmdBindPipeline(ctx, shading.Skinned);
            mRHI->CmdBindDescriptorSet(ctx, shading.Skinned, mSkinnedFrameDescriptorSet, DescriptorSetSlot::ZERO);
            DrawRuns(ctx, shading.Skinned, shading.LightingSet, mSkinnedDraws);
        }
    }

    void GeometryPass::DrawRuns(const FrameContext& ctx, PipelineHandle pipeline, DescriptorSetHandle lightingSet, const Vector<InstancedDraw>& draws)
    {
        mRHI->CmdBindDescriptorSet(ctx, pipeline, lightingSet, DescriptorSetSlot::TWO);

        PushConstantData pushConstants = {};
        pushConstants.LightCount = mUploadedLightCount;
        mRHI->CmdPushConstants(ctx, pipeline, ShaderType::VERTEX | ShaderType::FRAGMENT, 0, sizeof(PushConstantData), &pushConstants);

        const Material* boundMaterial = nullptr;
        const Mesh* boundMesh = nullptr;
        for(const InstancedDraw& draw : draws)
        {
            if(draw.Material_ != boundMaterial)
            {
                draw.Material_->Bind(ctx, pipeline); // Uploads its uniforms/descriptors first if dirty
                boundMaterial = draw.Material_;
            }

            if(draw.Mesh_ != boundMesh)
            {
                mRHI->CmdBindVertexBuffer(ctx, draw.Mesh_->GetVertexBuffer());
                mRHI->CmdBindIndexBuffer(ctx, draw.Mesh_->GetIndexBuffer());
                boundMesh = draw.Mesh_;
            }

            const Submesh& submesh = draw.Mesh_->GetSubmeshes()[draw.SubmeshIndex];
            mRHI->CmdDrawIndexed(ctx, submesh.IndexCount, draw.InstanceCount, submesh.BaseIndex, submesh.BaseVertex, draw.FirstInstance);
        }
    }

    void GeometryPass::Resize(Uint width, Uint height, FrameBlackboard& blackBoard)
    {
        const glm::uvec2 size = blackBoard.GetSceneSize(width, height);
        const FramebufferHandle framebuffer = blackBoard.MainPassFramebuffer;
        mContext.DeferToFrameEnd([this, size, framebuffer]()
        {
            mRHI->ResizeFramebuffer(framebuffer, size.x, size.y);
            mSceneSize = size; // The clusters' tiles follow from the next frame on, with the framebuffer
        });
    }

    void GeometryPass::RenderStatsViaImGui(FrameBlackboard& blackBoard)
    {
        ImGui::SeparatorText("Geometry");
        ImGui::Text("Shading: %s", mShadingModel == ShadingModel::FULL_PBR ? "Full PBR" : "Mobile");
        ImGui::Text("Submeshes: %u visible / %u submitted", mVisibleSubmeshes, mSubmittedSubmeshes);
        ImGui::Text("Draw calls: %u (instanced)", static_cast<Uint>(mDraws.size() + mSkinnedDraws.size()));
        if(mSubmittedSkinned > 0)
        {
            const Uint skinMatrices = static_cast<Uint>(blackBoard.SkinMatrices.size());
            ImGui::Text("Skinned: %u visible / %u submitted, %u draws", mVisibleSkinnedMeshes, mSubmittedSkinned, static_cast<Uint>(mSkinnedDraws.size()));
            ImGui::Text("Skin matrices: %u (%.1f KB)", skinMatrices, static_cast<float>(skinMatrices * sizeof(SkinMatrix)) / 1024.0f);
        }
        const AnimationStats& animation = blackBoard.AnimationStatistics;
        if(animation.Animators > 0)
            ImGui::Text("Animators: %u, %u culled, %u over budget", animation.Animators, animation.Culled, animation.OverBudget);
        if(mShadingModel == ShadingModel::FULL_PBR)
        {
            ImGui::Text("Lights: %u directional + %u clustered / %u submitted", mUploadedLightCount, static_cast<Uint>(mClusteredLights.size()),
                        static_cast<Uint>(blackBoard.LightList.size()));
            ImGui::Text("Clusters: %u / %u lit, max %u lights in one, %u indices", mClusters.GetUsedClusters(), LightClusters::CLUSTER_COUNT,
                        mClusters.GetMaxLightsInCluster(), mClusters.GetIndexCount());
            ImGui::Text("Cluster binning: %.3f ms (CPU)", mClusters.GetBuildMilliseconds());
        }
        else
            ImGui::Text("Lights: %u uploaded / %u submitted", mUploadedLightCount, static_cast<Uint>(blackBoard.LightList.size()));
        if(blackBoard.HasEnvironmentMap)
            ImGui::Text("Environment map: %u px, %u mips%s", blackBoard.Reflections.Resolution, static_cast<Uint>(blackBoard.EnvironmentMaxLod) + 1u, mLightData.DiffuseFromEnvironment >= 0.0f ? ", sky diffuse" : "");
        else
            ImGui::Text("Environment map: off (ambient colors)");
        if(mOcclusionActive)
        {
            ImGui::Text("Occlusion: %u occluders, %u triangles, %u submeshes + %u skinned culled", mOccludersDrawn, mOcclusion.GetRasterizedTriangles(),
                        mOccludedSubmeshes, mOccludedSkinned);
            if(blackBoard.Occlusion.ShowBuffer)
            {
                // (Rid) Debug view: the buffer at a quarter of its size as cells (bright = near occluder, black = nothing), drawn
                // with ImDrawList rectangles so no texture upload is needed for a debug toggle
                constexpr Uint STEP = 4;
                constexpr float CELL = 3.0f;
                const Uint columns = mOcclusion.GetWidth() / STEP, rows = mOcclusion.GetHeight() / STEP;
                const ImVec2 origin = ImGui::GetCursorScreenPos();
                ImDrawList* drawList = ImGui::GetWindowDrawList();
                for(Uint y = 0; y < rows; y++)
                {
                    for(Uint x = 0; x < columns; x++)
                    {
                        const float brightness = mOcclusion.GetDebugShade(x * STEP, y * STEP);
                        if(brightness < 0.0f)
                            continue;
                        const int shade = static_cast<int>(brightness * 255.0f);
                        // Row 0 is the bottom of the screen (NDC -1): flipped so the view reads upright
                        const ImVec2 min = { origin.x + static_cast<float>(x) * CELL, origin.y + static_cast<float>(rows - 1 - y) * CELL };
                        drawList->AddRectFilled(min, ImVec2(min.x + CELL, min.y + CELL), IM_COL32(shade, shade, shade, 255));
                    }
                }
                drawList->AddRect(origin, ImVec2(origin.x + static_cast<float>(columns) * CELL, origin.y + static_cast<float>(rows) * CELL), IM_COL32(110, 110, 110, 255));
                ImGui::Dummy(ImVec2(static_cast<float>(columns) * CELL, static_cast<float>(rows) * CELL));
            }
        }
        if(mProbesActive)
            ImGui::Text("Light probes: %u volumes, %u probes", static_cast<Uint>(blackBoard.BakedLighting->GetVolumes().size()), static_cast<Uint>(blackBoard.BakedLighting->GetProbes().size()));
        ImGui::Text("Depth stored: %s", mDepthStored ? "Yes" : "No (transient, AO off)");
    }

    void GeometryPass::Shutdown(FrameBlackboard& blackBoard)
    {
        SURGE_PROFILE_FUNC("GeometryPass::Shutdown");
        mRHI->DestroySampler(mShadowSampler);
        mRHI->DestroyFramebuffer(blackBoard.MainPassFramebuffer);
        mRHI->DestroyImage(blackBoard.MainPassColorImage);
        mRHI->DestroyImage(blackBoard.MainPassDepthImage);
        for(ShadingPipelines& shading : mShading)
            DestroyShadingPipelines(shading);

        for(Uint i = 0; i < RHISettings::FRAMES_IN_FLIGHT; i++)
        {
            mRHI->DestroyBuffer(mLightUBOs[i]);
            mRHI->DestroyBuffer(mInstanceBuffers[i]);
            mRHI->DestroyBuffer(mSkinnedInstanceBuffers[i]);
            mRHI->DestroyBuffer(blackBoard.ShadowUBOs[i]);
            if(!mProbeParamsUBOs[i].IsNull())
                mRHI->DestroyBuffer(mProbeParamsUBOs[i]);
            for(BufferHandle buffer : { mClusterLightBuffers[i], mClusterGridBuffers[i], mClusterIndexBuffers[i], mClusterUBOs[i] })
            {
                if(!buffer.IsNull())
                    mRHI->DestroyBuffer(buffer);
            }
        }
        if(!mEmptyProbeBuffer.IsNull())
            mRHI->DestroyBuffer(mEmptyProbeBuffer);

        mRHI->DestroyDescriptorSet(mFrameDescriptorSet);
        mRHI->DestroyDescriptorSet(mSkinnedFrameDescriptorSet);
    }
}
