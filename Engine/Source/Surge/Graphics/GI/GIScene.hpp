// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Graphics/GI/BVH.hpp"
#include "Surge/Graphics/RHI/RHIHandle.hpp"
#include "Surge/Graphics/RHI/RHISettings.hpp"
#include <unordered_map>

namespace Surge
{
    class GraphicsRHI;
    class Mesh;
    struct MeshSubmitCmd;

    // BVH.glsli mirrors (std430)
    struct GITriangle
    {
        glm::vec3 V0;    // First corner, model space
        Uint Slot;       // Material slot
        glm::vec3 Edge1; // Second corner - first
        Uint ID;         // The same for every copy of a triangle that is in several leaves (BVH::BuildTriangles)
        glm::vec3 Edge2; // Third corner - first
        Uint Padding = 0;
    };
    static_assert(sizeof(GITriangle) == 48, "'GITriangle' is mirrored by BVH.glsli (std430)");

    struct GIInstance
    {
        glm::vec4 WorldToObject[3]; // Rows of the inverse transform (3x4)
        Uint RootNode;              // Its mesh's BVH in the bottom level node buffer
        Uint MaterialBase;          // Its mesh's first slot in the material buffer
        int HiddenSlot;             // The cloth slot the mesh is drawn without (MeshSubmitCmd::MaterialSlot), -1 = none
        Uint Flags = 0;             // GI_INSTANCE_* in BVH.glsli
    };
    static_assert(sizeof(GIInstance) == 64, "'GIInstance' is mirrored by BVH.glsli (std430)");
    constexpr Uint GI_INSTANCE_CASTS_SHADOW = 1u; // MeshSubmitCmd::DropShadow: shadow rays (sun, lamps) pass through the others

    // What a ray sees on a mesh's material slot
    struct GIMaterial
    {
        glm::vec4 Color = glm::vec4(-1.0f);   // rgb: linear albedo (at most GIScene::MAX_ALBEDO), a: how much of the surface blocks light (0..1), + 2 when double sided
        glm::vec4 Emission = glm::vec4(0.0f); // rgb: the light the surface gives off (Emission x EmissionIntensity x the map's average), w: unused
        bool operator==(const GIMaterial&) const = default;
    };
    static_assert(sizeof(GIMaterial) == 32, "'GIMaterial' is mirrored by BVH.glsli (std430)");

    // (Rid) What the real-time GI rays hit (GlobalIllumination): a copy of the scene's static meshes in storage buffers, two levels deep like
    // hardware ray tracing (so the Phase 3 ray query path builds the same thing). The bottom level is a BVH per mesh, built once from its cooked
    // GI proxy (Mesh::GetGIPositions) and kept while the mesh is used; the top level is a BVH over the instances, rebuilt on the CPU only in a
    // frame where one of them moved, came or went (a door swinging). Every mesh slot has a color: its material's albedo times the albedo map's
    // average, alpha = how much of the surface blocks light (cutout coverage, 0 for translucent) + 2 when it is double sided, and the light it
    // gives off (its material's emission: a glowing screen lights the room). Left out: skinned meshes, cloth, first person meshes,
    // MeshComponent::AffectsGI off. Desktop only
    class GIScene
    {
    public:
        // The most light a surface returns to the rays, per channel. Real diffuse surfaces stay below (fresh snow ~0.9): a white 1.0 would
        // keep a closed room's bounce light from ever dying out
        static constexpr float MAX_ALBEDO = 0.9f;

        void Initialize(GraphicsRHI* rhi);
        void Shutdown();
        void Clear(); // Forgets every mesh and instance (no volume left): the buffers shrink back to a placeholder

        // This frame's instances from the scene's part of the mesh list, uploaded into the frame slot's buffers when they changed.
        // True when what a ray sees changed: an instance moved, came or went, a mesh's colors or emission changed
        bool Update(Uint frameIndex, const Vector<MeshSubmitCmd>& meshes, Uint sceneMeshCount);

        BufferHandle GetNodeBuffer() const { return mNodeBuffer; }
        BufferHandle GetTriangleBuffer() const { return mTriangleBuffer; }
        BufferHandle GetTLASBuffer(Uint frameIndex) const { return mFrames[frameIndex].TLAS.Buffer; }
        BufferHandle GetInstanceBuffer(Uint frameIndex) const { return mFrames[frameIndex].Instances.Buffer; }
        BufferHandle GetMaterialBuffer(Uint frameIndex) const { return mFrames[frameIndex].Materials.Buffer; }
        Uint GetBufferVersion() const { return mBufferVersion; } // Bumped when any of them is recreated: descriptor sets rewrite them

        Uint GetInstanceCount() const { return static_cast<Uint>(mInstances.size()); }
        Uint GetMeshCount() const { return static_cast<Uint>(mMeshes.size()); }
        Uint GetTriangleCount() const { return mTriangleCount; } // Of the meshes, each counted once
        Uint GetEmissiveSlotCount() const { return mEmissiveSlots; } // Material slots of the meshes in use that give off light
        uint64_t GetGPUBytes() const;

    private:
        struct MeshEntry
        {
            const Mesh* Mesh_ = nullptr;
            uint64_t Serial = 0;
            AABB Bounds;                    // Model space, of the proxy
            Vector<BVH::Node> Nodes;        // Local indices, offset by Repack
            Vector<GITriangle> Triangles;   // In leaf order, a split one more than once
            Uint TriangleCount = 0;         // Without the copies
            Vector<GIMaterial> SlotMaterials;
            Uint FirstNode = 0;             // In the packed buffers
            Uint FirstTriangle = 0;
            Uint MaterialBase = 0;
            Uint LastUsedFrame = 0;
        };

        struct InstanceKey
        {
            const Mesh* Mesh_;
            glm::mat4 Transform;
            int HiddenSlot;
            bool CastsShadow;
            bool operator==(const InstanceKey& other) const
            {
                return Mesh_ == other.Mesh_ && HiddenSlot == other.HiddenSlot && CastsShadow == other.CastsShadow && Transform == other.Transform;
            }
        };

        // A host visible buffer per frame slot, grown by doubling
        struct FrameBuffer
        {
            BufferHandle Buffer;
            uint64_t Capacity = 0; // Bytes
        };

        struct FrameData
        {
            FrameBuffer TLAS;
            FrameBuffer Instances;
            FrameBuffer Materials;
            Uint TLASVersion = UINT32_MAX;     // mTLASVersion its TLAS + instances hold
            Uint MaterialVersion = UINT32_MAX; // mMaterialVersion its materials hold
        };

        Uint FindOrBuildMesh(const Mesh* mesh); // Index in mMeshes, UINT32_MAX when the mesh has no proxy
        void BuildMesh(MeshEntry& entry) const;
        void Repack();
        bool RefreshMaterials();
        void BuildTLAS();
        void UploadFrame(Uint frameIndex);
        void EnsureCapacity(FrameBuffer& buffer, uint64_t bytes, const char* name);
        void UploadDeviceBuffers();

    private:
        GraphicsRHI* mRHI = nullptr;

        Vector<MeshEntry> mMeshes;
        std::unordered_map<const Mesh*, Uint> mMeshIndex;
        bool mNeedsRepack = false;
        Uint mTriangleCount = 0;

        // Packed bottom levels (device local, re-uploaded by Repack)
        Vector<BVH::Node> mNodes;
        Vector<GITriangle> mTriangles;
        Vector<GIMaterial> mMaterials;
        BufferHandle mNodeBuffer;
        BufferHandle mTriangleBuffer;
        uint64_t mDeviceBytes = 0;

        // Top level
        Vector<InstanceKey> mKeys;
        Vector<InstanceKey> mPreviousKeys;
        Vector<Uint> mKeyMeshes;           // MeshEntry of each key
        Vector<GIInstance> mInstances;     // In TLAS leaf order
        Vector<BVH::Node> mTLASNodes;
        Vector<AABB> mInstanceBounds;      // Build scratch
        Vector<Uint> mInstanceOrder;       // Build scratch
        Uint mTLASVersion = 0;
        Uint mMaterialVersion = 0;
        Uint mEmissiveSlots = 0;

        FrameData mFrames[RHISettings::FRAMES_IN_FLIGHT];
        Uint mBufferVersion = 0;
        Uint mFrameCounter = 0;
    };
}
