// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Material.hpp"
#include "Surge/Graphics/Renderer/Renderer.hpp"
#include "Texture2D.hpp"

#undef FindResource // FUCK ASS WIN32

namespace Surge
{
    Material::Material(Renderer& renderer, const PipelineHandle& pipeline, const Shader& shader, const String& materialBufferName)
    {
        mShaderName = shader.GetName();
        Initialize(renderer, pipeline, shader, materialBufferName);
    }

    Material::~Material()
    {
        //mRHI->WaitIdle();

        for(Uint i = 0; i < RHISettings::FRAMES_IN_FLIGHT; i++)
            mRHI->DestroyBuffer(mGPUBuffers[i]);

        // (Rid) DO NOT destroy images here
        // Ref<Texture2D> is an Asset and lifetime is managed by AssetManager when ref count reaches zero
        // Asset entries (white texture etc.) are borrowed, never owned by Material
        //for(const auto& [name, tex] : mTextures)
        //{
        //    if(tex.Data1)
        //        mRHI->DestroyImage(tex.Data2);
        //}

        mRHI->DestroyDescriptorSet(mDescriptorSet);
    }

    void Material::Bind(const FrameContext& ctx, PipelineHandle pipeline) const
    {
        UpdateForRendering(ctx);
        mRHI->CmdBindDescriptorSet(ctx, pipeline, mDescriptorSet, mMaterialDescriptorSlot);
    }

    const Ref<Texture2D>& Material::GetTexture(const String& name)
    {
        SG_ASSERT(FindResource(name), "Material::GetTexture: '{}' is not a reflected texture name!", name);
        return mTextures[name].Data1;
    }

    void Material::SetTexture(const String& name, const Ref<Texture2D>& texture)
    {
        SG_ASSERT(FindResource(name), "Material::SetTexture: '{}' is not a reflected texture name!", name);

        texture ?
        mTextures[name] = Pair<Ref<Texture2D>, ImageHandle>(texture, texture->GetRHIImage()) :
        mTextures[name] = Pair<Ref<Texture2D>, ImageHandle>(nullptr, mWhiteTexture);

        MarkDirty();
    }

    void Material::SetTexture(const String& name, ImageHandle handle)
    {
        SG_ASSERT(FindResource(name), "Material::SetTexture: '{}' is not a reflected texture name!", name);

        mTextures[name] = Pair<Ref<Texture2D>, ImageHandle>(nullptr, handle);
        MarkDirty();
    }

    void Material::UpdateForRendering(const FrameContext& ctx) const
    {
        if(!mIsDirty[ctx.FrameIndex])
            return;

        Vector<DescriptorWrite> writes;
        writes.reserve(mTextures.size() + 1);

        DescriptorWrite bufferWrite = {};
        bufferWrite.Binding = mBufferBinding;
        bufferWrite.Type = DescriptorType::UNIFORM_BUFFER;
        bufferWrite.Buffer = mGPUBuffers[ctx.FrameIndex];
        bufferWrite.BufferRange = mReflectedBuffer.Size;
        writes.push_back(bufferWrite);

        for(const auto& [name, tex] : mTextures)
        {
            const ShaderResource* resource = FindResource(name);
            SG_ASSERT(resource, "Material::UpdateForRendering: '{}' is not a reflected texture name!", name);

            DescriptorWrite write = {};
            write.Binding = resource->Binding;
            write.Type = DescriptorType::TEXTURE;
            write.Texture = tex.Data2; // tex.Data2 is always a valid ImageHandle, even if we don't own the texture. If we have a Ref<Texture2D>, we get the ImageHandle from it else we use the Wwhite texture ImageHandle
            write.Sampler = mSampler;
            writes.push_back(write);
        }

        mRHI->UploadBuffer(mGPUBuffers[ctx.FrameIndex], mCPUData.As<void>(), mCPUData.GetSize());
        mRHI->UpdateDescriptorSet(mDescriptorSet, writes.data(), (Uint)writes.size(), ctx.FrameIndex);
        mIsDirty[ctx.FrameIndex] = false;
    }

    Ref<Material> Material::Create(Renderer& renderer, const String& name)
    {
        // TODO: NOT HARDCODE Pipelines and shader names!
        Ref<Material> material = Ref<Material>::Create(renderer, renderer.GetRenderGraphBlackBoard().Resources.MaterialPipeline, renderer.GetShaderManager().Get("Renderer3D.glsl"), "Material");
        material->SetName(name);

        material->Set<glm::vec3>("Albedo", glm::vec3(0.8f));
        material->Set<float>("Roughness", 0.5f);
        material->Set<float>("Reflectance", 0.5f);
        material->Set<float>("EmissionIntensity", 1.0f);
        material->Set<float>("Opacity", 1.0f);
        material->Set<float>("AlphaCutoff", 0.5f);
        return material;
    }

    void Material::Initialize(Renderer& renderer, const PipelineHandle& pipeline, const Shader& shader, const String& materialBufferName)
    {
        mRHI = renderer.GetRHI().get();
        mSampler = renderer.GetDefaultSampler();
        mReflectedBuffer = shader.GetReflectionData().GetBuffer(materialBufferName);
        mReflectedResources = shader.GetReflectionData().GetResources();

        mBufferBinding = mReflectedBuffer.Binding;
        mCPUData.Allocate(mReflectedBuffer.Size);
        mCPUData.ZeroInitialize();
        mMaterialDescriptorSlot = static_cast<DescriptorSetSlot>(mReflectedBuffer.Set);

        mDescriptorSet = mRHI->CreateDescriptorSet(pipeline, mMaterialDescriptorSlot, DescriptorUpdateFrequency::DYNAMIC, materialBufferName.c_str());

        BufferDesc bufferDesc = {};
        bufferDesc.Size = mReflectedBuffer.Size;
        bufferDesc.InitialData = nullptr;
        bufferDesc.Usage = BufferUsage::UNIFORM;
        bufferDesc.HostVisible = true;
        bufferDesc.DebugName = materialBufferName;

        // (RID) Instead of creating RHISettings::FRAMES_IN_FLIGHT amount of VkBuffer for each material, we could have a
        // global giant VkBuffer for each shader buffer block, and suballocate from that for each material. This would
        // reduce memory fragmentation and the number of buffers we have to manage, but it would add complexity to buffer
        // management and synchronization. For now we will stick with the simpler approach of one buffer per material per frame

        for(Uint i = 0; i < RHISettings::FRAMES_IN_FLIGHT; i++)
            mGPUBuffers[i] = mRHI->CreateBuffer(bufferDesc);

        for(Uint i = 0; i < RHISettings::FRAMES_IN_FLIGHT; i++)
        {
            DescriptorWrite write = {};
            write.Binding = mBufferBinding;
            write.Buffer = mGPUBuffers[i];
            write.Type = DescriptorType::UNIFORM_BUFFER;
            write.BufferRange = mReflectedBuffer.Size;
            mRHI->UpdateDescriptorSet(mDescriptorSet, &write, 1, i);
        }
        MarkDirty();

        mWhiteTexture = renderer.GetWhiteTexture();
        SetTexture("AlbedoMap", mWhiteTexture);
        SetTexture("NormalMap", mWhiteTexture);
        SetTexture("RoughnessMetallicMap", mWhiteTexture);
        SetTexture("EmissionMap", mWhiteTexture);
    }

    const Surge::ShaderResource* Material::FindResource(const String& name) const
    {
        for(const ShaderResource& resource : mReflectedResources)
        {
            if(resource.Name == name)
                return &resource;
        }
        return nullptr;
    }

}
