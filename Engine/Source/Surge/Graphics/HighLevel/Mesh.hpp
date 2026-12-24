// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Defines.hpp"
#include "Surge/Core/Memory.hpp"
#include "Surge/Graphics/RHI/RHIHandle.hpp"
#include "Surge/Asset/Asset.hpp"
#include "SurgeMath/AABB.hpp"
#include "Surge/Graphics/Animation/AnimationClip.hpp"
#include "Material.hpp"
#include "DefaultMeshes.hpp"
#include <array>

namespace Surge
{
    class Renderer;
    class GraphicsRHI;
    class AssetManager;

    // (Rid) A simpler copy of a submesh (level of detail aka LOD), made by MeshCooker: its own triangles over the submesh's vertices, stored in the
    // index buffer after every submesh's full detail triangles, so GetIndices() and everything reading submesh ranges (physics, picking,
    // cloth, the proxies) only ever see full detail
    struct SubmeshLod
    {
        Uint BaseIndex = 0;
        Uint IndexCount = 0;
        float Error = 0.0f; // How far it strays from full detail at most, in the submesh's vertex units (its surface, plus its normals' turn x 0.5 x size)
    };

    struct SubmeshLods
    {
        static constexpr Uint MAX = 3;
        Uint Count = 0;
        std::array<SubmeshLod, MAX> Levels = {}; // Coarser and with a larger Error with every level
    };

    struct Submesh
    {
        Uint BaseVertex;
        Uint BaseIndex;
        Uint MaterialIndex;

        Uint IndexCount;
        Uint VertexCount;
        AABB BoundingBox;

        glm::mat4 Transform;
        glm::mat4 LocalTransform;
        String NodeName, MeshName;
        SubmeshLods Lods;

        // lod 0 = full detail, 1 to Lods.Count = the simpler copies
        Uint GetLodBaseIndex(Uint lod) const
        {
            SG_ASSERT(lod <= Lods.Count, "LOD out of range!");
            return lod == 0 ? BaseIndex : Lods.Levels[lod - 1].BaseIndex;
        }
        Uint GetLodIndexCount(Uint lod) const
        {
            SG_ASSERT(lod <= Lods.Count, "LOD out of range!");
            return lod == 0 ? IndexCount : Lods.Levels[lod - 1].IndexCount;
        }
    };

    struct MeshSpecification
    {
        Vector<Submesh> Submeshes;
        Vector<Vertex> Vertices;
        Vector<Index> Indices;
        Vector<AssetID> MaterialOverrides;
        Vector<Ref<Material>> Materials;

        // Animated meshes only (empty otherwise): every vertex is skinned, Skin runs parallel to Vertices
        Skeleton Skeleton_;
        Vector<VertexSkin> Skin;
        Vector<AnimationClip> Clips;

        Vector<uint8_t> VertexColors; // The red of the glTF's COLOR_0, parallel to Vertices, empty when the model has none. Only cloth reads it (how freely a vertex moves)

        // (Rid) Occlusion culling proxy (OcclusionBuffer): a low poly copy of the static geometry in model space (submesh transforms applied), made by MeshCooker.
        // Empty = the mesh never hides anything (skinned meshes, tiny or open models)
        Vector<glm::vec3> OccluderPositions;
        Vector<uint32_t> OccluderIndices; // 3 per triangle
        Vector<Uint> OccluderMaterials;   // Material slots of the submeshes it was made from, all SOLID when it was

        // (Rid) Real-time GI trace proxy (Graphics/GI, desktop only): every submesh in model space, simplified by MeshCooker, the material slot of
        // each triangle. Empty for skinned meshes, Mesh drops it where !FULL_PBR_AVAILABLE
        Vector<glm::vec3> GIPositions;
        Vector<uint32_t> GIIndices;    // 3 per triangle, every index < GIPositions count
        Vector<uint16_t> GIMaterials;  // One per triangle, every slot < material count
    };

    class Mesh : public Asset
    {
    public:
        // AssetManager resolves the spec's material overrides
        Mesh(Renderer& renderer, AssetManager& assetManager, MeshSpecification&& spec);
        ~Mesh();
        SURGE_ASSET_TYPE(AssetType::MESH);
        static Ref<Mesh> Create(Renderer& renderer, AssetManager& assetManager, MeshSpecification&& spec);

        const Vector<Vertex>& GetVertices() const { return mVertices; }
        const Vector<Index>& GetIndices() const { return mIndices; }

        BufferHandle GetVertexBuffer() const { return mVertexBuffer; }
        BufferHandle GetIndexBuffer() const { return mIndexBuffer; }

        const Vector<Submesh>& GetSubmeshes() const { return mSubmeshes; }

        // Skinned meshes (a skeleton came with the glTF) always draw with the skinned pipelines: their vertex buffer holds SkinnedVertex.
        // Without an animator they show the rest pose
        bool IsSkinned() const { return mSkeleton.IsValid(); }
        const Skeleton& GetSkeleton() const { return mSkeleton; }
        const Vector<AnimationClip>& GetClips() const { return mClips; }
        int FindClip(const String& name) const;
        const Vector<SkinMatrix>& GetRestPalette() const { return mRestPalette; }
        const glm::mat4& GetRestNodeTransform(int node) const { return mRestNodes[node]; } // Model space, of a skeleton node
        const AABB& GetRestBounds() const { return mRestBounds; } // Model space
        const Vector<VertexSkin>& GetSkin() const { return mSkin; } // Parallel to GetVertices(), skinned meshes only
        const Vector<uint8_t>& GetVertexColors() const { return mVertexColors; } // Red channel, parallel to GetVertices() or empty

        bool CanOcclude() const; // Has a proxy, and every material in it is still SOLID
        const Vector<glm::vec3>& GetOccluderPositions() const { return mOccluderPositions; }
        const Vector<uint32_t>& GetOccluderIndices() const { return mOccluderIndices; }
        const AABB& GetOccluderBounds() const { return mOccluderBounds; } // Model space, valid with a proxy

        // GI trace proxy (GIScene builds its BVH once per mesh). Empty on Android, for skinned meshes and meshes cooked before it existed
        bool HasGIProxy() const { return !mGIIndices.empty(); }
        uint64_t GetSerial() const { return mSerial; } // Unique per Mesh object ever created: caches keyed by the pointer check it (a reload can reuse the address)
        const Vector<glm::vec3>& GetGIPositions() const { return mGIPositions; }
        const Vector<uint32_t>& GetGIIndices() const { return mGIIndices; }
        const Vector<uint16_t>& GetGIMaterials() const { return mGIMaterials; }

        // Model space position of a vertex as drawn without an animator: skinned with the rest palette, or through its submesh node
        glm::vec3 GetRestPosition(const Submesh& submesh, Uint vertexIndex) const;

        void SetMaterialOverride(Uint index, Ref<Material> material)
        {
            SG_ASSERT(index < mGLTFMaterials.size(), "Slot index out of range!");
            if(mMaterialOverrides.size() <= index)
                mMaterialOverrides.resize(mGLTFMaterials.size(), material);

            mMaterialOverrides[index] = material;
        }

        void ClearMaterialOverride(Uint index)
        {
            if(index < mMaterialOverrides.size())
                mMaterialOverrides[index].Reset();
        }

        bool HasOverride(Uint index) const
        {
            return index < mMaterialOverrides.size() && mMaterialOverrides[index];
        }

        void SetGLTFMaterial(Uint index, const Ref<Material>& material)
        {
            SG_ASSERT(index < mGLTFMaterials.size(), "Slot index out of range!");
            mGLTFMaterials[index] = material;
        }

        Ref<Material> GetMaterialAtIndex(Uint index) const;
        const Material* GetMaterialPtrAtIndex(Uint index) const; // Render loops: no refcount traffic

        const Vector<Ref<Material>>& GetMaterials() const { return mGLTFMaterials; }
        const Vector<Ref<Material>>& GetMaterialOverrides() const { return mMaterialOverrides; }

    private:
        Vector<Vertex> mVertices; //TODO: Remove, currently used for physics convex hull generation
        Vector<Index> mIndices;
        Vector<VertexSkin> mSkin; // CPU copy like mVertices: picking and colliders skin positions with it
        Vector<uint8_t> mVertexColors;

        Vector<glm::vec3> mOccluderPositions;
        Vector<uint32_t> mOccluderIndices;
        Vector<Uint> mOccluderMaterials;
        AABB mOccluderBounds;

        Vector<glm::vec3> mGIPositions;
        Vector<uint32_t> mGIIndices;
        Vector<uint16_t> mGIMaterials;
        uint64_t mSerial;

        Vector<Submesh> mSubmeshes;
        Skeleton mSkeleton;
        Vector<AnimationClip> mClips;
        Vector<glm::mat4> mRestNodes;
        Vector<SkinMatrix> mRestPalette;
        AABB mRestBounds;
        BufferHandle mVertexBuffer;
        BufferHandle mIndexBuffer;
        GraphicsRHI* mRHI;

        Vector<Ref<Material>> mGLTFMaterials;
        Vector<Ref<Material>> mMaterialOverrides;
    };

} // namespace Surge