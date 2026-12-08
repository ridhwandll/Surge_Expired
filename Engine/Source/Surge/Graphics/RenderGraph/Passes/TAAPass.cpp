// Copyright (c) - SurgeTechnologies - All rights reserved
#include "TAAPass.hpp"
#include "Surge/Core/Profiler.hpp"
#include "Surge/Graphics/Renderer/Renderer.hpp"
#include <imgui.h>

namespace Surge
{
    namespace
    {
        constexpr Uint INITIAL_INSTANCE_CAPACITY = 64;
        constexpr Uint INITIAL_SKINNED_INSTANCE_CAPACITY = 16;

        // (Rid) "No object moved here": TAA.glsl tests velocity.x < 1e3, a real velocity in UV units never gets close. RG16F holds it fine
        constexpr float NO_VELOCITY = 1e4f;

        constexpr int FLAG_HISTORY_VALID = BIT(0);
        constexpr int FLAG_OBJECT_VELOCITY = BIT(1);

        // Same order as the push_constant block in TAA.glsl
        struct ResolvePushConstants
        {
            glm::mat4 Reprojection;
            glm::vec4 TexelSize;
            glm::vec2 Jitter;
            float Feedback;
            int Flags;
        };
        static_assert(sizeof(ResolvePushConstants) == 96, "ResolvePushConstants must match TAA.glsl");

        struct VelocityPushConstants
        {
            glm::mat4 CurrentViewProjection;
            glm::mat4 PreviousViewProjection;
        };
        static_assert(sizeof(VelocityPushConstants) == 128, "VelocityPushConstants must match Velocity.glsl");

        PipelineDesc FullscreenPipeline(const Shader& shader, FramebufferHandle target, const char* debugName)
        {
            PipelineDesc desc = {};
            desc.Shader_ = shader;
            desc.Raster.Topo = Topology::TRIANGLE_LIST;
            desc.Raster.Polygon = PolygonMode::FILL;
            desc.Raster.Cull = CullMode::NONE;
            desc.Blend.Enable = false;
            desc.Depth.TestEnable = false;
            desc.Depth.WriteEnable = false;
            desc.Stencil.Enable = false;
            desc.TargetSwapchain = false;
            desc.TargetFramebuffer = target;
            desc.DebugName = debugName;
            return desc;
        }
    }

    void TAAPass::Setup(GraphicsRHI* rhi, FrameBlackboard& blackBoard)
    {
        mRHI = rhi;
        const glm::vec2 windowSize = mContext.WindowSize;
        mSize = blackBoard.GetSceneSize(static_cast<Uint>(windowSize.x), static_cast<Uint>(windowSize.y));

        // Only what the graph needs to order the groups: the images themselves wait for the first frame TAA runs
        mImageReads.push_back(blackBoard.MainPassColorImage);
        mImageReads.push_back(blackBoard.MainPassDepthImage);
        mImageWrites.push_back(blackBoard.MainPassColorImage);
    }

    void TAAPass::CreateResources(FrameBlackboard& blackBoard)
    {
        SURGE_PROFILE_FUNC("TAAPass::CreateResources");
        SG_ASSERT(!mCreated, "[TAAPass] Resources created twice");

        // Velocity: RG16F at scene size + the main depth, loaded and only tested against
        ImageDesc velocityDesc = {};
        velocityDesc.Width = mSize.x;
        velocityDesc.Height = mSize.y;
        velocityDesc.Format = ImageFormat::R16G16_SFLOAT;
        velocityDesc.Usage = ImageUsage::COLOR_ATTACHMENT | ImageUsage::SAMPLED;
        velocityDesc.Sampler = blackBoard.PointClampSampler;
        velocityDesc.GenerateImGuiID = true;
        velocityDesc.DebugName = "TAAVelocity";
        blackBoard.VelocityImage = mRHI->CreateImage(velocityDesc);

        FramebufferDesc velocityFB = {};
        velocityFB.ColorAttachments[0].Handle = blackBoard.VelocityImage;
        velocityFB.ColorAttachments[0].Load = LoadOp::CLEAR;
        velocityFB.ColorAttachments[0].Store = StoreOp::STORE;
        velocityFB.ColorAttachments[0].ClearColor = { NO_VELOCITY, NO_VELOCITY, 0.0f, 0.0f };
        velocityFB.ColorAttachmentCount = 1;
        velocityFB.DepthAttachment.Handle = blackBoard.MainPassDepthImage;
        velocityFB.DepthAttachment.Load = LoadOp::LOAD;
        velocityFB.DepthAttachment.Store = StoreOp::STORE; // AO and the resolve sample it after this pass
        velocityFB.HasDepth = true;
        velocityFB.Width = mSize.x;
        velocityFB.Height = mSize.y;
        velocityFB.DebugName = "TAAVelocity Framebuffer";
        mVelocityFramebuffer = mRHI->CreateFramebuffer(velocityFB);

        PipelineDesc velocityPipeline = FullscreenPipeline(mContext.Shaders->Get("Velocity.glsl"), mVelocityFramebuffer, "TAAVelocity");
        velocityPipeline.Depth.TestEnable = true;
        velocityPipeline.Depth.WriteEnable = false;
        velocityPipeline.Depth.Op = CompareOp::LESS_OR_EQUAL; // Same invariant position as the main pass: the visible surface passes, hidden ones don't
        mVelocityPipeline = mRHI->CreatePipeline(velocityPipeline);
        velocityPipeline.Shader_ = mContext.Shaders->Get("VelocitySkinned.glsl");
        velocityPipeline.DebugName = "TAAVelocitySkinned";
        mVelocitySkinnedPipeline = mRHI->CreatePipeline(velocityPipeline);

        mVelocitySet = mRHI->CreateDescriptorSet(mVelocityPipeline, DescriptorSetSlot::ZERO, DescriptorUpdateFrequency::DYNAMIC, "TAAVelocity [Set0]");
        mVelocitySkinnedSet = mRHI->CreateDescriptorSet(mVelocitySkinnedPipeline, DescriptorSetSlot::ZERO, DescriptorUpdateFrequency::DYNAMIC, "TAAVelocitySkinned [Set0]");
        for(Uint i = 0; i < RHISettings::FRAMES_IN_FLIGHT; i++)
        {
            EnsureInstanceCapacity(i, INITIAL_INSTANCE_CAPACITY, INITIAL_SKINNED_INSTANCE_CAPACITY);
            mSkinBufferVersion[i] = UINT32_MAX; // Written by UpdateDescriptors on the slot's first frame
            mPrevSkinBufferVersion[i] = UINT32_MAX;
        }

        // History: RGBA16F (the resolve blends HDR colors, R11G11B10 would band the slow convergence)
        ImageDesc historyDesc = {};
        historyDesc.Width = mSize.x;
        historyDesc.Height = mSize.y;
        historyDesc.Format = ImageFormat::R16G16B16A16_SFLOAT;
        historyDesc.Usage = ImageUsage::COLOR_ATTACHMENT | ImageUsage::SAMPLED;
        historyDesc.Sampler = blackBoard.LinearClampSampler;
        historyDesc.GenerateImGuiID = true;
        for(Uint i = 0; i < 2; i++)
        {
            historyDesc.DebugName = std::format("TAAHistory [{}]", i);
            mHistory[i] = mRHI->CreateImage(historyDesc);

            FramebufferDesc fbDesc = {};
            fbDesc.ColorAttachments[0].Handle = mHistory[i];
            fbDesc.ColorAttachments[0].Load = LoadOp::DONT_CARE; // Every texel is written
            fbDesc.ColorAttachments[0].Store = StoreOp::STORE;
            fbDesc.ColorAttachmentCount = 1;
            fbDesc.HasDepth = false;
            fbDesc.Width = mSize.x;
            fbDesc.Height = mSize.y;
            fbDesc.DebugName = std::format("TAAHistory [{}] Framebuffer", i);
            mHistoryFramebuffers[i] = mRHI->CreateFramebuffer(fbDesc);
        }

        FramebufferDesc copyFB = {};
        copyFB.ColorAttachments[0].Handle = blackBoard.MainPassColorImage;
        copyFB.ColorAttachments[0].Load = LoadOp::DONT_CARE;
        copyFB.ColorAttachments[0].Store = StoreOp::STORE;
        copyFB.ColorAttachmentCount = 1;
        copyFB.HasDepth = false;
        copyFB.Width = mSize.x;
        copyFB.Height = mSize.y;
        copyFB.DebugName = "TAACopy Framebuffer";
        mCopyFramebuffer = mRHI->CreateFramebuffer(copyFB);

        mResolvePipeline = mRHI->CreatePipeline(FullscreenPipeline(mContext.Shaders->Get("TAA.glsl"), mHistoryFramebuffers[0], "TAAResolve"));
        mCopyPipeline = mRHI->CreatePipeline(FullscreenPipeline(mContext.Shaders->Get("TAASharpen.glsl"), mCopyFramebuffer, "TAASharpen"));
        for(Uint i = 0; i < 2; i++)
        {
            mResolveSets[i] = mRHI->CreateDescriptorSet(mResolvePipeline, DescriptorSetSlot::ZERO, DescriptorUpdateFrequency::DYNAMIC, "TAAResolve [Set0]");
            mCopySets[i] = mRHI->CreateDescriptorSet(mCopyPipeline, DescriptorSetSlot::ZERO, DescriptorUpdateFrequency::DYNAMIC, "TAACopy [Set0]");
        }

        for(Uint i = 0; i < RHISettings::FRAMES_IN_FLIGHT; i++)
            mDescriptorsDirty[i] = true;

        mInstanceData.reserve(INITIAL_INSTANCE_CAPACITY);
        mSkinnedInstanceData.reserve(INITIAL_SKINNED_INSTANCE_CAPACITY);
        mHistoryIndex = 0;
        mCreated = true;
        blackBoard.HasTemporalHistory = false;
    }

    void TAAPass::EnsureInstanceCapacity(Uint frameIndex, Uint staticCount, Uint skinnedCount)
    {
        // (Rid) Same growth as ShadowPass: double until it fits, the old buffer goes through the RHI's deletion queue
        const auto grow = [this, frameIndex](BufferHandle& buffer, Uint& capacity, Uint needed, Uint initial, uint64_t stride, const char* name)
        {
            if(needed <= capacity && !buffer.IsNull())
                return;

            Uint newCapacity = std::max(capacity, initial);
            while(newCapacity < needed)
                newCapacity *= 2;

            if(!buffer.IsNull())
                mRHI->DestroyBuffer(buffer);

            BufferDesc desc = {};
            desc.Usage = BufferUsage::STORAGE;
            desc.HostVisible = true;
            desc.Size = stride * newCapacity;
            desc.DebugName = std::format("{} Frame: {}", name, frameIndex);
            buffer = mRHI->CreateBuffer(desc);
            capacity = newCapacity;
            mInstanceSetDirty[frameIndex] = true;
        };

        grow(mInstanceBuffers[frameIndex], mInstanceCapacity[frameIndex], staticCount, INITIAL_INSTANCE_CAPACITY, sizeof(MotionInstance), "TAAMotionInstances");
        grow(mSkinnedInstanceBuffers[frameIndex], mSkinnedInstanceCapacity[frameIndex], skinnedCount, INITIAL_SKINNED_INSTANCE_CAPACITY, sizeof(SkinnedMotionInstance), "TAASkinnedMotionInstances");
    }

    void TAAPass::UpdateDescriptors(const FrameContext& ctx, const FrameBlackboard& blackBoard)
    {
        const Uint frame = ctx.FrameIndex;
        const BufferHandle frameUBO = blackBoard.FrameUBOs[frame];

        // Velocity sets: the frame UBO, this slot's instances and (skinned) both palettes. Rewritten when a buffer was recreated
        const bool skinChanged = mSkinBufferVersion[frame] != blackBoard.SkinBufferVersion[frame] || mPrevSkinBufferVersion[frame] != blackBoard.PrevSkinBufferVersion[frame];
        if(mInstanceSetDirty[frame] || skinChanged)
        {
            std::array<DescriptorWrite, 2> staticWrites = {};
            staticWrites[0].Binding = 0;
            staticWrites[0].Type = DescriptorType::UNIFORM_BUFFER;
            staticWrites[0].Buffer = frameUBO;
            staticWrites[1].Binding = 1;
            staticWrites[1].Type = DescriptorType::STORAGE_BUFFER;
            staticWrites[1].Buffer = mInstanceBuffers[frame];
            mRHI->UpdateDescriptorSet(mVelocitySet, staticWrites.data(), static_cast<Uint>(staticWrites.size()), frame);

            // No skinned mesh yet: the palettes don't exist, the skinned set waits (it is never bound without skinned draws)
            if(!blackBoard.SkinBuffers[frame].IsNull() && !blackBoard.PrevSkinBuffers[frame].IsNull())
            {
                std::array<DescriptorWrite, 4> skinnedWrites = {};
                skinnedWrites[0] = staticWrites[0];
                skinnedWrites[1].Binding = 1;
                skinnedWrites[1].Type = DescriptorType::STORAGE_BUFFER;
                skinnedWrites[1].Buffer = mSkinnedInstanceBuffers[frame];
                skinnedWrites[2].Binding = 2;
                skinnedWrites[2].Type = DescriptorType::STORAGE_BUFFER;
                skinnedWrites[2].Buffer = blackBoard.SkinBuffers[frame];
                skinnedWrites[2].BufferRange = sizeof(SkinMatrix) * blackBoard.SkinBufferCapacity[frame];
                skinnedWrites[3].Binding = 3;
                skinnedWrites[3].Type = DescriptorType::STORAGE_BUFFER;
                skinnedWrites[3].Buffer = blackBoard.PrevSkinBuffers[frame];
                skinnedWrites[3].BufferRange = sizeof(SkinMatrix) * blackBoard.PrevSkinBufferCapacity[frame];
                mRHI->UpdateDescriptorSet(mVelocitySkinnedSet, skinnedWrites.data(), static_cast<Uint>(skinnedWrites.size()), frame);
                mSkinBufferVersion[frame] = blackBoard.SkinBufferVersion[frame];
                mPrevSkinBufferVersion[frame] = blackBoard.PrevSkinBufferVersion[frame];
            }
            mInstanceSetDirty[frame] = false;
        }

        if(!mDescriptorsDirty[frame])
            return;

        // Resolve [i] writes history i and reads history 1 - i; copy [i] reads history i. Constant until a resize recreates the views
        for(Uint i = 0; i < 2; i++)
        {
            std::array<DescriptorWrite, 4> writes = {};
            writes[0].Binding = 0;
            writes[0].Texture = blackBoard.MainPassColorImage;
            writes[0].Sampler = blackBoard.LinearClampSampler;
            writes[1].Binding = 1;
            writes[1].Texture = mHistory[1 - i];
            writes[1].Sampler = blackBoard.LinearClampSampler;
            writes[2].Binding = 2;
            writes[2].Texture = blackBoard.MainPassDepthImage;
            writes[2].Sampler = blackBoard.PointClampSampler;
            writes[3].Binding = 3;
            writes[3].Texture = blackBoard.VelocityImage;
            writes[3].Sampler = blackBoard.PointClampSampler;
            mRHI->UpdateDescriptorSet(mResolveSets[i], writes.data(), static_cast<Uint>(writes.size()), frame);

            DescriptorWrite copy = {};
            copy.Binding = 0;
            copy.Texture = mHistory[i];
            copy.Sampler = blackBoard.PointClampSampler; // Same size, one texel per pixel
            mRHI->UpdateDescriptorSet(mCopySets[i], &copy, 1, frame);
        }
        mDescriptorsDirty[frame] = false;
    }

    void TAAPass::Prepare(const FrameContext& ctx, FrameBlackboard& blackBoard)
    {
        SURGE_PROFILE_FUNC("TAAPass::Prepare");
        if(!blackBoard.TemporalAA)
            return;

        if(!mCreated)
            CreateResources(blackBoard);

        // (Rid) Instances of everything that moved: static meshes from MotionList (Scene fills it only for transforms that changed),
        // skinned ones always (their pose moves even in place). One instance per mesh, every submesh draws it
        mInstanceData.clear();
        mSkinnedInstanceData.clear();
        mDraws.clear();
        mSkinnedDraws.clear();
        for(const MotionSubmitCmd& motion : blackBoard.MotionList)
        {
            SG_ASSERT(motion.MeshIndex < blackBoard.MeshList.size(), "[TAAPass] MotionSubmitCmd points past MeshList");
            const MeshSubmitCmd& mesh = blackBoard.MeshList[motion.MeshIndex];
            if(mesh.SkinOffset != INVALID_SKIN_OFFSET)
            {
                mSkinnedDraws.push_back({ mesh.Mesh_, static_cast<Uint>(mSkinnedInstanceData.size()) });
                mSkinnedInstanceData.push_back({ mesh.Transform, motion.PreviousTransform, mesh.SkinOffset, {} });
            }
            else
            {
                mDraws.push_back({ mesh.Mesh_, static_cast<Uint>(mInstanceData.size()) });
                mInstanceData.push_back({ mesh.Transform, motion.PreviousTransform });
            }
        }
        mMovingObjects = static_cast<Uint>(mDraws.size() + mSkinnedDraws.size());

        // Without the previous palettes (first skinned frame) a skinned mesh can't know where it was: it reprojects with the camera
        if(blackBoard.PrevSkinBuffers[ctx.FrameIndex].IsNull())
        {
            mSkinnedDraws.clear();
            mSkinnedInstanceData.clear();
        }

        EnsureInstanceCapacity(ctx.FrameIndex, static_cast<Uint>(mInstanceData.size()), static_cast<Uint>(mSkinnedInstanceData.size()));
        if(!mInstanceData.empty())
            mRHI->UploadBuffer(mInstanceBuffers[ctx.FrameIndex], mInstanceData.data(), static_cast<Uint>(sizeof(MotionInstance) * mInstanceData.size()), 0);
        if(!mSkinnedInstanceData.empty())
            mRHI->UploadBuffer(mSkinnedInstanceBuffers[ctx.FrameIndex], mSkinnedInstanceData.data(), static_cast<Uint>(sizeof(SkinnedMotionInstance) * mSkinnedInstanceData.size()), 0);

        UpdateDescriptors(ctx, blackBoard);
    }

    void TAAPass::DrawVelocity(const FrameContext& ctx, const FrameBlackboard& blackBoard)
    {
        VelocityPushConstants pc = {};
        pc.CurrentViewProjection = blackBoard.ViewProjection;
        pc.PreviousViewProjection = blackBoard.PreviousViewProjection;

        const Mesh* boundMesh = nullptr;
        const auto drawList = [&](const Vector<MotionDraw>& draws, PipelineHandle pipeline, DescriptorSetHandle set)
        {
            if(draws.empty())
                return;

            mRHI->CmdBindPipeline(ctx, pipeline);
            mRHI->CmdBindDescriptorSet(ctx, pipeline, set, DescriptorSetSlot::ZERO);
            mRHI->CmdPushConstants(ctx, pipeline, ShaderType::VERTEX | ShaderType::FRAGMENT, 0, sizeof(pc), &pc);
            for(const MotionDraw& draw : draws)
            {
                if(draw.Mesh_ != boundMesh)
                {
                    mRHI->CmdBindVertexBuffer(ctx, draw.Mesh_->GetVertexBuffer());
                    mRHI->CmdBindIndexBuffer(ctx, draw.Mesh_->GetIndexBuffer());
                    boundMesh = draw.Mesh_;
                }
                for(const Submesh& submesh : draw.Mesh_->GetSubmeshes())
                    mRHI->CmdDrawIndexed(ctx, submesh.IndexCount, 1, submesh.BaseIndex, submesh.BaseVertex, draw.Instance);
            }
        };

        // The depth was transitioned for sampling before this group, the render pass loads it as an attachment
        mRHI->CmdTransitionImageLayout(ctx, blackBoard.MainPassDepthImage, ImageUsage::DEPTH_ATTACHMENT);
        mRHI->CmdBeginRenderPass(ctx, mVelocityFramebuffer);
        drawList(mDraws, mVelocityPipeline, mVelocitySet);
        drawList(mSkinnedDraws, mVelocitySkinnedPipeline, mVelocitySkinnedSet);
        mRHI->CmdEndRenderPass(ctx, mVelocityFramebuffer);
        mRHI->CmdTransitionImageLayout(ctx, blackBoard.MainPassDepthImage, ImageUsage::SAMPLED);
    }

    void TAAPass::Execute(const FrameContext& ctx, const FrameBlackboard& blackBoard)
    {
        SURGE_PROFILE_FUNC("TAAPass::Execute");
        if(!blackBoard.TemporalAA || !mCreated)
            return;

        // 1. Velocity, only when something moved. Otherwise the image keeps whatever it held: the flag tells TAA.glsl not to read it
        const bool objectVelocity = !mDraws.empty() || !mSkinnedDraws.empty();
        if(objectVelocity)
            DrawVelocity(ctx, blackBoard);
        mRHI->CmdTransitionImageLayout(ctx, blackBoard.VelocityImage, ImageUsage::SAMPLED); // Bound either way: its layout must be valid

        // 2. Resolve into this frame's history
        const Uint write = mHistoryIndex;
        const Uint read = 1 - write;
        mRHI->CmdTransitionImageLayout(ctx, mHistory[read], ImageUsage::SAMPLED);
        mRHI->CmdBeginRenderPass(ctx, mHistoryFramebuffers[write]);
        mRHI->CmdBindPipeline(ctx, mResolvePipeline);
        mRHI->CmdBindDescriptorSet(ctx, mResolvePipeline, mResolveSets[write], DescriptorSetSlot::ZERO);

        ResolvePushConstants pc = {};
        pc.Reprojection = blackBoard.PreviousViewProjection * glm::inverse(blackBoard.JitteredViewProjection);
        pc.TexelSize = glm::vec4(1.0f / glm::vec2(mSize), glm::vec2(mSize));
        pc.Jitter = blackBoard.TemporalJitter;
        pc.Feedback = glm::clamp(blackBoard.AntiAliasing.HistoryFeedback, 0.5f, 0.98f);
        pc.Flags = (blackBoard.HasTemporalHistory ? FLAG_HISTORY_VALID : 0) | (objectVelocity ? FLAG_OBJECT_VELOCITY : 0);
        mRHI->CmdPushConstants(ctx, mResolvePipeline, ShaderType::VERTEX | ShaderType::FRAGMENT, 0, sizeof(pc), &pc);
        mRHI->CmdDraw(ctx, 3, 1, 0, 0);
        mRHI->CmdEndRenderPass(ctx, mHistoryFramebuffers[write]);
        mRHI->CmdTransitionImageLayout(ctx, mHistory[write], ImageUsage::SAMPLED);

        // 3. Back into the main color, sharpened (CAS): everything after this pass reads the anti-aliased image
        mRHI->CmdBeginRenderPass(ctx, mCopyFramebuffer);
        mRHI->CmdBindPipeline(ctx, mCopyPipeline);
        mRHI->CmdBindDescriptorSet(ctx, mCopyPipeline, mCopySets[write], DescriptorSetSlot::ZERO);
        const float sharpness = glm::clamp(blackBoard.AntiAliasing.Sharpness, 0.0f, 1.0f);
        mRHI->CmdPushConstants(ctx, mCopyPipeline, ShaderType::VERTEX | ShaderType::FRAGMENT, 0, sizeof(float), &sharpness);
        mRHI->CmdDraw(ctx, 3, 1, 0, 0);
        mRHI->CmdEndRenderPass(ctx, mCopyFramebuffer);
        mRHI->CmdTransitionImageLayout(ctx, blackBoard.MainPassColorImage, ImageUsage::SAMPLED);

        mHistoryIndex = read; // Execute is const on the blackboard: the Renderer flips HasTemporalHistory on after the graph ran
    }

    void TAAPass::Resize(Uint width, Uint height, FrameBlackboard& blackBoard)
    {
        if(width == 0 || height == 0)
            return;

        const glm::uvec2 size = blackBoard.GetSceneSize(width, height);
        FrameBlackboard* board = &blackBoard;
        mContext.DeferToFrameEnd([this, size, board]()
        {
            mSize = size;
            board->HasTemporalHistory = false;
            if(!mCreated)
                return;

            // (Rid) Queued after GeometryPass's resize (passes resize in graph order), so the main depth already has its new size:
            // the velocity framebuffer is rebuilt around it without touching it
            mRHI->ResizeImage(board->VelocityImage, size.x, size.y);
            mRHI->ResizeFramebuffer(mVelocityFramebuffer, size.x, size.y, false);
            for(Uint i = 0; i < 2; i++)
                mRHI->ResizeFramebuffer(mHistoryFramebuffers[i], size.x, size.y);
            mRHI->ResizeFramebuffer(mCopyFramebuffer, size.x, size.y, false);
            for(Uint i = 0; i < RHISettings::FRAMES_IN_FLIGHT; i++)
                mDescriptorsDirty[i] = true;
        });
    }

    void TAAPass::RenderStatsViaImGui(FrameBlackboard& blackBoard)
    {
        if(!blackBoard.TemporalAA || !mCreated)
            return;

        ImGui::SeparatorText("Temporal AA");
        const double megabytes = static_cast<double>(mSize.x) * mSize.y * (8.0 * 2.0 + 4.0) / (1024.0 * 1024.0);
        ImGui::Text("History: 2x %ux%u RGBA16F + RG16F velocity (%.1f MB)", mSize.x, mSize.y, megabytes);
        ImGui::Text("Moving objects: %u (velocity draws)", mMovingObjects);
        ImGui::Text("Jitter: %.2f, %.2f px", blackBoard.TemporalJitter.x * 0.5f * mSize.x, blackBoard.TemporalJitter.y * 0.5f * mSize.y);
        if(!blackBoard.HasTemporalHistory)
            ImGui::TextDisabled("History reset this frame");
    }

    void TAAPass::Shutdown(FrameBlackboard& blackBoard)
    {
        if(!mCreated)
            return;

        mRHI->DestroyDescriptorSet(mVelocitySet);
        mRHI->DestroyDescriptorSet(mVelocitySkinnedSet);
        for(Uint i = 0; i < 2; i++)
        {
            mRHI->DestroyDescriptorSet(mResolveSets[i]);
            mRHI->DestroyDescriptorSet(mCopySets[i]);
            mRHI->DestroyFramebuffer(mHistoryFramebuffers[i]);
            mRHI->DestroyImage(mHistory[i]);
        }
        for(Uint i = 0; i < RHISettings::FRAMES_IN_FLIGHT; i++)
        {
            mRHI->DestroyBuffer(mInstanceBuffers[i]);
            mRHI->DestroyBuffer(mSkinnedInstanceBuffers[i]);
        }
        mRHI->DestroyFramebuffer(mVelocityFramebuffer);
        mRHI->DestroyFramebuffer(mCopyFramebuffer);
        mRHI->DestroyImage(blackBoard.VelocityImage);
        mRHI->DestroyPipeline(mVelocityPipeline);
        mRHI->DestroyPipeline(mVelocitySkinnedPipeline);
        mRHI->DestroyPipeline(mResolvePipeline);
        mRHI->DestroyPipeline(mCopyPipeline);
        mCreated = false;
    }
}
