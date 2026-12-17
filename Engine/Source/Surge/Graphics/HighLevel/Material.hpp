// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Defines.hpp"
#include "Surge/Core/Memory.hpp"
#include "Surge/Graphics/RHI/RHIHandle.hpp"
#include "Surge/Graphics/RHI/RHISettings.hpp"
#include "Surge/Graphics/RHI/RHIFrameContext.hpp"
#include "Surge/Graphics/RHI/RHIDescs.hpp"
#include "Surge/Graphics/Shader/Shader.hpp"
#include "Surge/Core/MemoryBlock.hpp"
#include "Surge/Asset/Asset.hpp"
#include "Texture2D.hpp"

namespace Surge
{
    class GraphicsRHI;
    class Renderer;

    enum class SurfaceType : uint8_t
    {
        SOLID,      // Opaque, the Albedo Map's alpha is ignored
        CUTOUT,     // Pixels below AlphaCutoff are holes: leaves, fences, hair. Drawn, lit and shadowed like SOLID everywhere else
        TRANSLUCENT // Blended over what is behind it, sorted back to front: glass, water, ghosts. No depth, casts no shadow
    };

    class Material : public Asset
    {
    public:
        Material(Renderer& renderer, const PipelineHandle& pipeline, const Shader& shader, const String& materialBufferName = "Material");
        ~Material();
        SURGE_ASSET_TYPE(AssetType::MATERIAL)
        static Ref<Material> Create(Renderer& renderer, const String& name);

        void SetName(const String& name) { mName = name; }
        const String& GetName() const { return mName; }

        // Render state: which pipeline draws the material (GeometryPass, the shadow passes). Unlike the shader properties it isn't uploaded
        void SetSurface(SurfaceType surface) { mSurface = surface; }
        SurfaceType GetSurface() const { return mSurface; }
        void SetDoubleSided(bool doubleSided) { mDoubleSided = doubleSided; }
        bool IsDoubleSided() const { return mDoubleSided; }

        template <typename T>
        void Set(const String& name, const T& value) const
        {
            static_assert(std::is_trivially_copyable_v<T>, "Material::Set can only be used with trivially copyable types!");

            const ShaderBufferMember* member = mReflectedBuffer.GetMember(name);
            SG_ASSERT(member, "Invalid shader member name!");
            SG_ASSERT(sizeof(T) <= member->Size, "The data type you are passing is larger than the allocated shader property block size!");

            mCPUData.Write((void*)&value, sizeof(T), member->MemoryOffset);
            MarkDirty();
        }

        template <typename T>
        const T& Get(const String& name) const
        {
            static_assert(std::is_trivially_copyable_v<T>, "Material::Get can only be used with trivially copyable types!");

            const ShaderBufferMember* member = mReflectedBuffer.GetMember(name);
            SG_ASSERT(member, "Invalid shader member name!");
            SG_ASSERT(sizeof(T) <= member->Size, "The data type requested is larger than the actual shader property block size!");

            return mCPUData.Read<T>(member->MemoryOffset);
        }

        const auto& GetTextures() const { return mTextures; }
        const Ref<Texture2D>& GetTexture(const String& name);
        void SetTexture(const String& name, const Ref<Texture2D>& texture);
        void SetTexture(const String& name, ImageHandle handle);

        void Bind(const FrameContext& ctx, PipelineHandle pipeline) const;

        // Uploads pending GPU data to the registry buffer
        void UpdateForRendering(const FrameContext& ctx) const;
        void MarkDirty() const
        {
            for(Uint i = 0; i < RHISettings::FRAMES_IN_FLIGHT; i++)
                mIsDirty[i] = true;
        }

        const MemoryBlock& GetCPUData() const { return mCPUData; }
        MemoryBlock& GetCPUData() { return mCPUData; }
         const ShaderBuffer& GetReflectedBuffer() const { return mReflectedBuffer; }

    private:
        void Initialize(Renderer& renderer, const PipelineHandle& pipeline, const Shader& shader, const String& materialBufferName);
        const ShaderResource* FindResource(const String& name) const;
    private:
        String mName;
        String mShaderName;
        SurfaceType mSurface = SurfaceType::SOLID;
        bool mDoubleSided = false; // Back faces are drawn too, lit with their normal turned around
        ShaderBuffer mReflectedBuffer;
        Vector<ShaderResource> mReflectedResources;
        Uint mBufferBinding;

        BufferHandle mGPUBuffers[RHISettings::FRAMES_IN_FLIGHT];
        DescriptorSetSlot mMaterialDescriptorSlot;
        DescriptorSetHandle mDescriptorSet;

        mutable MemoryBlock mCPUData;
        std::unordered_map<String, Pair<Ref<Texture2D>, ImageHandle>> mTextures;
        ImageHandle mWhiteTexture;
        SamplerHandle mSampler;
        mutable bool mIsDirty[RHISettings::FRAMES_IN_FLIGHT];
        GraphicsRHI* mRHI;

    };

} // namespace Surge
