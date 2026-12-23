// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Surge/Graphics/GI/GIScene.hpp"
#include "Surge/Graphics/RHI/RHI.hpp"
#include "Surge/Graphics/RenderGraph/FrameBlackboard.hpp"
#include "Surge/Graphics/HighLevel/Mesh.hpp"
#include "Surge/Graphics/HighLevel/Material.hpp"
#include "Surge/Graphics/HighLevel/Texture2D.hpp"
#include "Surge/Core/Profiler.hpp"
#include <algorithm>

namespace Surge
{
    namespace
    {
        constexpr Uint BLAS_LEAF_SIZE = 4;
        constexpr float BLAS_SPLIT_SHARE = 0.25f; // Most extra leaf slots for large triangles (BVH::BuildTriangles), more of them hardly help
        constexpr Uint TLAS_LEAF_SIZE = 2;
        constexpr Uint MATERIAL_REFRESH_FRAMES = 15; // Material edits (a screen's glow turned on from Lua) reach the GI within a quarter second
        constexpr float MAX_EMISSION = 10000.0f;     // Per channel: the rays' radiance is stored in half floats
        constexpr Uint UNUSED_MESH_FRAMES = 600;  // A mesh no instance used for this long leaves the buffers at the next repack

        // A texture's average color (Texture2D::GetAverageColor), white when the material has none bound there
        glm::vec4 GetMapAverage(const Material& material, const String& map)
        {
            const auto& textures = material.GetTextures();
            const auto it = textures.find(map);
            return it != textures.end() && it->second.Data1 ? it->second.Data1->GetAverageColor() : glm::vec4(1.0f);
        }

        // What a ray sees on a slot: linear albedo, alpha = how much of the surface blocks light (+ 2 when double sided), and the light the
        // surface gives off. BVH.glsli lets a ray through a slot with less than 1 at random, so cutout foliage only blocks part of the light.
        // Translucent slots let every ray through: their glow never reaches the probes
        GIMaterial GetTraceMaterial(const Material* material)
        {
            static const String ALBEDO = "Albedo";
            static const String USE_ALBEDO_MAP = "UseAlbedoMap";
            static const String ALBEDO_MAP = "AlbedoMap";
            static const String OPACITY = "Opacity";
            static const String EMISSION = "Emission";
            static const String EMISSION_INTENSITY = "EmissionIntensity";
            static const String USE_EMISSION_MAP = "UseEmissionMap";
            static const String EMISSION_MAP = "EmissionMap";
            if(!material || !material->GetReflectedBuffer().GetMember(ALBEDO))
                return { glm::vec4(0.8f, 0.8f, 0.8f, 1.0f), glm::vec4(0.0f) };

            glm::vec4 color(material->Get<glm::vec3>(ALBEDO), 1.0f);
            if(material->Get<int>(USE_ALBEDO_MAP) == 1)
                color *= GetMapAverage(*material, ALBEDO_MAP);

            // Like the fragment shaders: Emission x EmissionIntensity x the map. Black for most materials
            glm::vec3 emission = material->Get<glm::vec3>(EMISSION) * material->Get<float>(EMISSION_INTENSITY);
            if(material->Get<int>(USE_EMISSION_MAP) == 1)
                emission *= glm::vec3(GetMapAverage(*material, EMISSION_MAP));

            switch(material->GetSurface())
            {
                case SurfaceType::SOLID:       color.a = 1.0f; break;
                case SurfaceType::CUTOUT:      color.a = glm::clamp(color.a * material->Get<float>(OPACITY), 0.0f, 1.0f); break;
                case SurfaceType::TRANSLUCENT: color.a = 0.0f; break; // Glass lets the light through
            }
            if(material->IsDoubleSided())
                color.a += 2.0f;
            return { glm::vec4(glm::clamp(glm::vec3(color), glm::vec3(0.0f), glm::vec3(GIScene::MAX_ALBEDO)), color.a),
                     glm::vec4(glm::clamp(emission, glm::vec3(0.0f), glm::vec3(MAX_EMISSION)), 0.0f) };
        }

        AABB TransformBounds(const AABB& box, const glm::mat4& transform)
        {
            const glm::vec3 center = glm::vec3(transform * glm::vec4((box.Min + box.Max) * 0.5f, 1.0f));
            const glm::vec3 halfExtent = (box.Max - box.Min) * 0.5f;
            const glm::vec3 extent = glm::abs(glm::vec3(transform[0])) * halfExtent.x + glm::abs(glm::vec3(transform[1])) * halfExtent.y +
                                     glm::abs(glm::vec3(transform[2])) * halfExtent.z;
            return AABB(center - extent, center + extent);
        }
    }

    void GIScene::Initialize(GraphicsRHI* rhi)
    {
        mRHI = rhi;
        Clear(); // Placeholders: the descriptor sets always have buffers to bind
    }

    void GIScene::Shutdown()
    {
        for(FrameData& frame : mFrames)
        {
            for(FrameBuffer* buffer : { &frame.TLAS, &frame.Instances, &frame.Materials })
            {
                if(!buffer->Buffer.IsNull())
                    mRHI->DestroyBuffer(buffer->Buffer);
                *buffer = {};
            }
        }
        if(!mNodeBuffer.IsNull())
            mRHI->DestroyBuffer(mNodeBuffer);
        if(!mTriangleBuffer.IsNull())
            mRHI->DestroyBuffer(mTriangleBuffer);
        mNodeBuffer = BufferHandle::Invalid();
        mTriangleBuffer = BufferHandle::Invalid();
        mMeshes.clear();
        mMeshIndex.clear();
    }

    void GIScene::Clear()
    {
        mMeshes.clear();
        mMeshIndex.clear();
        mNeedsRepack = false;
        mTriangleCount = 0;
        mNodes.clear();
        mTriangles.clear();
        mMaterials.clear();
        mEmissiveSlots = 0;
        mKeys.clear();
        mPreviousKeys.clear();
        mKeyMeshes.clear();
        mInstances.clear();
        mTLASNodes.clear();
        UploadDeviceBuffers();

        // Back to small buffers: a big scene's ones go with it
        for(FrameData& frame : mFrames)
        {
            for(FrameBuffer* buffer : { &frame.TLAS, &frame.Instances, &frame.Materials })
            {
                if(!buffer->Buffer.IsNull())
                    mRHI->DestroyBuffer(buffer->Buffer);
                *buffer = {};
            }
            EnsureCapacity(frame.TLAS, sizeof(BVH::Node) * 64, "GI TLAS");
            EnsureCapacity(frame.Instances, sizeof(GIInstance) * 64, "GI Instances");
            EnsureCapacity(frame.Materials, sizeof(GIMaterial) * 256, "GI Materials");
            frame.TLASVersion = UINT32_MAX;
            frame.MaterialVersion = UINT32_MAX;
        }
        mTLASVersion++;
        mMaterialVersion++;
    }

    bool GIScene::Update(Uint frameIndex, const Vector<MeshSubmitCmd>& meshes, Uint sceneMeshCount)
    {
        SURGE_PROFILE_FUNC("GIScene::Update");
        mFrameCounter++;

        // The instances a ray may hit. The meshes of this frame's list are alive until the frame ends: only they are ever dereferenced
        std::swap(mKeys, mPreviousKeys);
        mKeys.clear();
        mKeyMeshes.clear();
        const Uint count = std::min(sceneMeshCount, static_cast<Uint>(meshes.size()));
        for(Uint i = 0; i < count; i++)
        {
            const MeshSubmitCmd& cmd = meshes[i];
            if(!cmd.Mesh_ || cmd.IsCloth() || cmd.IsFirstPerson() || (cmd.Flags & MeshSubmitFlags::SKIP_GI) || cmd.SkinOffset != INVALID_SKIN_OFFSET)
                continue;
            if(std::abs(glm::determinant(glm::mat3(cmd.Transform))) < 1e-12f)
                continue; // Scaled to nothing: no inverse
            const Uint meshIndex = FindOrBuildMesh(cmd.Mesh_);
            if(meshIndex == UINT32_MAX)
                continue;
            mMeshes[meshIndex].LastUsedFrame = mFrameCounter;
            mKeys.push_back({ cmd.Mesh_, cmd.Transform, cmd.MaterialSlot, cmd.DropShadow });
            mKeyMeshes.push_back(meshIndex);
        }

        bool changed = false;
        bool rebuildTLAS = mKeys != mPreviousKeys;
        const bool cleanup = mFrameCounter % UNUSED_MESH_FRAMES == 0 &&
                             std::any_of(mMeshes.begin(), mMeshes.end(), [this](const MeshEntry& e) { return mFrameCounter - e.LastUsedFrame > UNUSED_MESH_FRAMES; });
        if(mNeedsRepack || cleanup)
        {
            Repack(); // Moves every mesh in the buffers: the instances point at new places
            for(size_t i = 0; i < mKeys.size(); i++)
                mKeyMeshes[i] = mMeshIndex.at(mKeys[i].Mesh_);
            rebuildTLAS = true;
            changed = true;
        }
        else if(mFrameCounter % MATERIAL_REFRESH_FRAMES == 0)
            changed = RefreshMaterials();

        if(rebuildTLAS)
        {
            BuildTLAS();
            changed = true;
        }
        UploadFrame(frameIndex);
        return changed;
    }

    Uint GIScene::FindOrBuildMesh(const Mesh* mesh)
    {
        Uint index = 0;
        if(const auto it = mMeshIndex.find(mesh); it != mMeshIndex.end())
        {
            index = it->second;
            MeshEntry& entry = mMeshes[index];
            if(entry.Serial != mesh->GetSerial()) // Another mesh at the address of a freed one (a reload)
            {
                entry.Serial = mesh->GetSerial();
                BuildMesh(entry);
                mNeedsRepack = true;
            }
        }
        else
        {
            index = static_cast<Uint>(mMeshes.size());
            MeshEntry& entry = mMeshes.emplace_back();
            entry.Mesh_ = mesh;
            entry.Serial = mesh->GetSerial();
            BuildMesh(entry);
            mMeshIndex.emplace(mesh, index);
            mNeedsRepack = true; // Kept even without a proxy: the mesh isn't looked at again every frame
        }
        return mMeshes[index].Nodes.empty() ? UINT32_MAX : index;
    }

    void GIScene::BuildMesh(MeshEntry& entry) const
    {
        SURGE_PROFILE_FUNC("GIScene::BuildMesh");
        entry.Nodes.clear();
        entry.Triangles.clear();
        entry.TriangleCount = 0;
        entry.Bounds.Reset();
        const Mesh& mesh = *entry.Mesh_;
        entry.SlotMaterials.assign(mesh.GetMaterials().size(), GIMaterial {}); // Filled by RefreshMaterials
        if(!mesh.HasGIProxy() || mesh.IsSkinned())
            return;

        // Cooked + validated by MeshBinary::Read: every index and slot is in range
        const Vector<glm::vec3>& positions = mesh.GetGIPositions();
        const Vector<uint32_t>& indices = mesh.GetGIIndices();
        const Vector<uint16_t>& slots = mesh.GetGIMaterials();
        const Uint triangleCount = static_cast<Uint>(indices.size() / 3);
        SG_ASSERT(slots.size() == triangleCount, "[GIScene] One material slot per proxy triangle");

        Vector<BVH::Triangle> triangles(triangleCount);
        for(Uint t = 0; t < triangleCount; t++)
        {
            for(Uint corner = 0; corner < 3; corner++)
            {
                const glm::vec3& position = positions[indices[t * 3 + corner]];
                triangles[t][corner] = position;
                entry.Bounds.Min = glm::min(entry.Bounds.Min, position);
                entry.Bounds.Max = glm::max(entry.Bounds.Max, position);
            }
        }

        Vector<Uint> order;
        BVH::BuildTriangles(triangles, BLAS_LEAF_SIZE, BLAS_SPLIT_SHARE, entry.Nodes, order);
        entry.TriangleCount = triangleCount;
        entry.Triangles.reserve(order.size());
        for(const Uint t : order)
        {
            const auto& [p0, p1, p2] = triangles[t];
            entry.Triangles.push_back({ p0, slots[t], p1 - p0, t, p2 - p0 });
        }
    }

    void GIScene::Repack()
    {
        SURGE_PROFILE_FUNC("GIScene::Repack");
        mNeedsRepack = false;
        const Uint now = mFrameCounter;
        std::erase_if(mMeshes, [now](const MeshEntry& entry) { return now - entry.LastUsedFrame > UNUSED_MESH_FRAMES; });

        mMeshIndex.clear();
        mNodes.clear();
        mTriangles.clear();
        mTriangleCount = 0;
        for(Uint i = 0; i < static_cast<Uint>(mMeshes.size()); i++)
        {
            MeshEntry& entry = mMeshes[i];
            mMeshIndex.emplace(entry.Mesh_, i);
            entry.FirstNode = static_cast<Uint>(mNodes.size());
            entry.FirstTriangle = static_cast<Uint>(mTriangles.size());
            for(BVH::Node node : entry.Nodes)
            {
                node.LeftFirst += node.Count == 0 ? entry.FirstNode : entry.FirstTriangle;
                mNodes.push_back(node);
            }
            for(GITriangle triangle : entry.Triangles)
            {
                triangle.ID += entry.FirstTriangle; // Unique over all meshes
                mTriangles.push_back(triangle);
            }
            mTriangleCount += entry.TriangleCount;
        }
        UploadDeviceBuffers();
        RefreshMaterials();
        mMaterialVersion++; // The table's layout moved even where no material changed
    }

    bool GIScene::RefreshMaterials()
    {
        bool changed = false;
        mMaterials.clear();
        mEmissiveSlots = 0;
        for(MeshEntry& entry : mMeshes)
        {
            entry.MaterialBase = static_cast<Uint>(mMaterials.size());
            if(entry.Nodes.empty())
                continue;

            // Only meshes of this frame's list are alive: the others keep the materials they had
            const bool alive = entry.LastUsedFrame == mFrameCounter;
            for(Uint slot = 0; slot < static_cast<Uint>(entry.SlotMaterials.size()); slot++)
            {
                if(alive)
                {
                    const GIMaterial material = GetTraceMaterial(entry.Mesh_->GetMaterialPtrAtIndex(slot));
                    changed |= material != entry.SlotMaterials[slot];
                    entry.SlotMaterials[slot] = material;
                    const float coverage = material.Color.a >= 2.0f ? material.Color.a - 2.0f : material.Color.a; // Rays never stop on 0: no glow seen
                    if(coverage > 0.0f && glm::any(glm::greaterThan(glm::vec3(material.Emission), glm::vec3(0.0f))))
                        mEmissiveSlots++;
                }
                mMaterials.push_back(entry.SlotMaterials[slot]);
            }
        }
        if(changed)
            mMaterialVersion++;
        return changed;
    }

    void GIScene::BuildTLAS()
    {
        SURGE_PROFILE_FUNC("GIScene::BuildTLAS");
        const Uint count = static_cast<Uint>(mKeys.size());
        mInstanceBounds.resize(count);
        for(Uint i = 0; i < count; i++)
            mInstanceBounds[i] = TransformBounds(mMeshes[mKeyMeshes[i]].Bounds, mKeys[i].Transform);
        BVH::Build(mInstanceBounds, TLAS_LEAF_SIZE, mTLASNodes, mInstanceOrder);

        mInstances.resize(count);
        for(Uint i = 0; i < count; i++)
        {
            const Uint key = mInstanceOrder[i];
            const MeshEntry& mesh = mMeshes[mKeyMeshes[key]];
            const glm::mat4 inverse = glm::inverse(mKeys[key].Transform);
            GIInstance& instance = mInstances[i];
            for(int row = 0; row < 3; row++)
                instance.WorldToObject[row] = glm::vec4(inverse[0][row], inverse[1][row], inverse[2][row], inverse[3][row]);
            instance.RootNode = mesh.FirstNode;
            instance.MaterialBase = mesh.MaterialBase;
            instance.HiddenSlot = mKeys[key].HiddenSlot;
            instance.Flags = mKeys[key].CastsShadow ? GI_INSTANCE_CASTS_SHADOW : 0u;
        }
        mTLASVersion++;
    }

    void GIScene::UploadFrame(Uint frameIndex)
    {
        FrameData& frame = mFrames[frameIndex];
        if(frame.TLASVersion != mTLASVersion)
        {
            EnsureCapacity(frame.TLAS, std::max<uint64_t>(mTLASNodes.size(), 1) * sizeof(BVH::Node), "GI TLAS");
            EnsureCapacity(frame.Instances, std::max<uint64_t>(mInstances.size(), 1) * sizeof(GIInstance), "GI Instances");
            if(!mTLASNodes.empty())
                mRHI->UploadBuffer(frame.TLAS.Buffer, mTLASNodes.data(), static_cast<Uint>(mTLASNodes.size() * sizeof(BVH::Node)));
            if(!mInstances.empty())
                mRHI->UploadBuffer(frame.Instances.Buffer, mInstances.data(), static_cast<Uint>(mInstances.size() * sizeof(GIInstance)));
            frame.TLASVersion = mTLASVersion;
        }
        if(frame.MaterialVersion != mMaterialVersion)
        {
            EnsureCapacity(frame.Materials, std::max<uint64_t>(mMaterials.size(), 1) * sizeof(GIMaterial), "GI Materials");
            if(!mMaterials.empty())
                mRHI->UploadBuffer(frame.Materials.Buffer, mMaterials.data(), static_cast<Uint>(mMaterials.size() * sizeof(GIMaterial)));
            frame.MaterialVersion = mMaterialVersion;
        }
    }

    void GIScene::EnsureCapacity(FrameBuffer& buffer, uint64_t bytes, const char* name)
    {
        if(!buffer.Buffer.IsNull() && buffer.Capacity >= bytes)
            return;

        uint64_t capacity = std::max<uint64_t>(buffer.Capacity, 4096);
        while(capacity < bytes)
            capacity *= 2;
        if(!buffer.Buffer.IsNull())
            mRHI->DestroyBuffer(buffer.Buffer); // Deferred until the GPU is done with it

        BufferDesc desc;
        desc.Size = capacity;
        desc.Usage = BufferUsage::STORAGE;
        desc.HostVisible = true;
        desc.DebugName = name;
        buffer.Buffer = mRHI->CreateBuffer(desc);
        buffer.Capacity = capacity;
        mBufferVersion++;
    }

    void GIScene::UploadDeviceBuffers()
    {
        if(!mNodeBuffer.IsNull())
            mRHI->DestroyBuffer(mNodeBuffer);
        if(!mTriangleBuffer.IsNull())
            mRHI->DestroyBuffer(mTriangleBuffer);

        // Never empty: a descriptor needs a buffer even while nothing can be hit
        static const BVH::Node EMPTY_NODE = {};
        static const GITriangle EMPTY_TRIANGLE = {};
        BufferDesc desc;
        desc.Usage = BufferUsage::STORAGE;
        desc.Size = std::max<uint64_t>(mNodes.size(), 1) * sizeof(BVH::Node);
        desc.InitialData = mNodes.empty() ? static_cast<const void*>(&EMPTY_NODE) : mNodes.data();
        desc.DebugName = "GI BLAS Nodes";
        mNodeBuffer = mRHI->CreateBuffer(desc);
        mDeviceBytes = desc.Size;

        desc.Size = std::max<uint64_t>(mTriangles.size(), 1) * sizeof(GITriangle);
        desc.InitialData = mTriangles.empty() ? static_cast<const void*>(&EMPTY_TRIANGLE) : mTriangles.data();
        desc.DebugName = "GI Triangles";
        mTriangleBuffer = mRHI->CreateBuffer(desc);
        mDeviceBytes += desc.Size;
        mBufferVersion++;
    }

    uint64_t GIScene::GetGPUBytes() const
    {
        uint64_t bytes = mDeviceBytes;
        for(const FrameData& frame : mFrames)
            bytes += frame.TLAS.Capacity + frame.Instances.Capacity + frame.Materials.Capacity;
        return bytes;
    }
}
