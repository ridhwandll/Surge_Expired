// Copyright (c) - SurgeTechnologies - All rights reserved
// Physics' cloth half: geometry, the shared Jolt settings, the live instances and what is drawn from them
#include "Cloth.hpp"
#include "Physics.hpp"
#include "PhysicsInternal.hpp"
#include "Surge/Core/Profiler.hpp"
#include "Surge/ECS/Components/Components.hpp"
#include "Surge/Graphics/HighLevel/Mesh.hpp"

#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/BodyLockInterface.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/SoftBody/SoftBodyCreationSettings.h>
#include <Jolt/Physics/SoftBody/SoftBodyMotionProperties.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <unordered_map>
#include <unordered_set>

namespace Surge
{
    static constexpr float TELEPORT_DISTANCE = 2.0f;  // A mesh jumping this far in one frame was teleported: the cloth goes with it
    static constexpr float BACK_STOP_RADIUS = 10.0f;  // Big enough to act like a plane behind the vertex
    static constexpr float MAX_VERTEX_SPEED = 100.0f; // m/s
    static constexpr float AIR_FORCE = 0.72f;         // Half the air density * the drag coefficient of a flat plate
    static constexpr int MAX_ITERATIONS = 20;

    //////////////////////////////////////////////////////////////////////////
    // Geometry
    //////////////////////////////////////////////////////////////////////////

    ClothShapeDesc ClothShapeDesc::From(const ClothComponent& cloth, const Mesh& mesh, const glm::mat4& world)
    {
        ClothShapeDesc desc;
        desc.Source = &mesh;
        desc.MeshID = mesh.GetID().Get();
        desc.MaterialSlot = std::max(cloth.MaterialSlot, -1);
        desc.PinMode = cloth.GetPinMode();
        desc.PinAmount = std::clamp(cloth.PinAmount, 0.0f, 1.0f);
        desc.MaxDistance = std::max(cloth.MaxDistance, 0.0f);
        desc.BackStop = std::max(cloth.BackStop, 0.0f);
        desc.Stretch = std::clamp(cloth.Stretch, 0.01f, 1.0f); // Never 0: the edges hold the cloth together
        desc.Shear = std::clamp(cloth.Shear, 0.0f, 1.0f);
        desc.Bend = std::clamp(cloth.Bend, 0.0f, 1.0f);
        desc.Mass = std::max(cloth.Mass, 0.01f);
        desc.Scale = glm::vec3(glm::length(glm::vec3(world[0])), glm::length(glm::vec3(world[1])), glm::length(glm::vec3(world[2])));
        return desc;
    }

    bool ClothShapeDesc::Matches(const ClothShapeDesc& other) const
    {
        ClothShapeDesc compared = other;
        if(glm::all(glm::lessThanEqual(glm::abs(other.Scale - Scale), Scale * 0.001f)))
            compared.Scale = Scale;
        return *this == compared;
    }

    glm::vec3 ClothGeometry::GetSkinnedPosition(const glm::mat4* joints, Uint vertex) const
    {
        const glm::vec4 position(BindPositions[vertex], 1.0f);
        if(Skin.empty())
            return glm::vec3(joints[0] * position);

        const SkinWeights& skin = Skin[vertex];
        glm::vec3 result(0.0f);
        for(Uint i = 0; i < 4 && skin.Weights[i] > 0.0f; i++)
            result += skin.Weights[i] * glm::vec3(joints[skin.Joints[i]] * position);
        return result;
    }

    namespace
    {
        size_t HashThree(uint32_t a, uint32_t b, uint32_t c) { return static_cast<size_t>(a * 73856093u ^ b * 19349663u ^ c * 83492791u); }

        struct CellHash
        {
            size_t operator()(const glm::ivec3& cell) const { return HashThree(static_cast<uint32_t>(cell.x), static_cast<uint32_t>(cell.y), static_cast<uint32_t>(cell.z)); }
        };

        // A triangle by its sorted vertices: both sides of a model with a modelled back have the same key
        using TriangleKey = std::array<Uint, 3>;
        struct TriangleHash
        {
            size_t operator()(const TriangleKey& key) const { return HashThree(key[0], key[1], key[2]); }
        };

        // How far 'position' is from the pinned edge: 0 on it, 1 at the opposite one
        float GetEdgeDistance(ClothPinMode mode, const glm::vec3& position, const AABB& bounds)
        {
            const glm::vec3 extent = bounds.Max - bounds.Min;
            const float flat = std::max({ extent.x, extent.y, extent.z }) * 0.001f;
            const auto along = [&](int axis, bool fromMax) {
                return extent[axis] > 0.0f ? (fromMax ? bounds.Max[axis] - position[axis] : position[axis] - bounds.Min[axis]) / extent[axis] : 0.0f;
            };
            switch(mode)
            {
                case ClothPinMode::TOP_EDGE: return extent.y < flat ? along(2, false) : along(1, true); // Lying in XZ: standing it up turns -Z into the top
                case ClothPinMode::BOTTOM_EDGE: return extent.y < flat ? along(2, true) : along(1, false);
                case ClothPinMode::LEFT_EDGE: return extent.x < flat ? along(2, false) : along(0, false); // Standing in YZ: its sides are along Z
                case ClothPinMode::RIGHT_EDGE: return extent.x < flat ? along(2, true) : along(0, true);
                default: SG_ASSERT_INTERNAL("[Physics] Not an edge pin mode"); return 1.0f;
            }
        }

        AABB GetBounds(const Vector<glm::vec3>& positions)
        {
            AABB bounds;
            bounds.Reset();
            for(const glm::vec3& position : positions)
            {
                bounds.Min = glm::min(bounds.Min, position);
                bounds.Max = glm::max(bounds.Max, position);
            }
            return bounds;
        }

        // Per vertex, weighted by the area of its triangles. Not normalized
        void SumNormals(const Vector<glm::vec3>& positions, const Vector<Uint>& triangles, Vector<glm::vec3>& outNormals)
        {
            outNormals.assign(positions.size(), glm::vec3(0.0f));
            for(size_t i = 0; i < triangles.size(); i += 3)
            {
                const glm::vec3& origin = positions[triangles[i]];
                const glm::vec3 normal = glm::cross(positions[triangles[i + 1]] - origin, positions[triangles[i + 2]] - origin);
                for(size_t corner = 0; corner < 3; corner++)
                    outNormals[triangles[i + corner]] += normal;
            }
        }

        // A cloth only keeps the joints it uses: their palette indices in 'joints', jointOfPalette is the way back (-1: not used yet)
        using JointOfPalette = std::array<int, Skeleton::MAX_PALETTE_SIZE>;
        ClothGeometry::SkinWeights ReadSkinWeights(const VertexSkin& skin, JointOfPalette& jointOfPalette, Vector<Uint>& joints)
        {
            ClothGeometry::SkinWeights result;
            Uint count = 0;
            for(Uint i = 0; i < 4; i++)
            {
                const Uint weight = (skin.Weights >> (i * 8)) & 0xFFu;
                if(weight == 0)
                    continue;
                const Uint paletteIndex = (skin.Joints >> (i * 8)) & 0xFFu;
                int& joint = jointOfPalette[paletteIndex];
                if(joint < 0)
                {
                    joint = static_cast<int>(joints.size());
                    joints.push_back(paletteIndex);
                }
                result.Joints[count] = static_cast<uint8_t>(joint);
                result.Weights[count] = static_cast<float>(weight) / 255.0f;
                count++;
            }
            return result;
        }
    } // namespace

    bool ClothGeometry::Build(const ClothShapeDesc& desc)
    {
        SURGE_PROFILE_FUNC("ClothGeometry::Build");
        SG_ASSERT(desc.Source, "[Physics] A cloth needs a mesh");
        *this = {};

        const Mesh& mesh = *desc.Source;
        const Vector<Vertex>& vertices = mesh.GetVertices();
        const Vector<Index>& indices = mesh.GetIndices();
        const bool skinned = mesh.IsSkinned();
        const uint8_t* colors = desc.PinMode == ClothPinMode::VERTEX_COLOR && !mesh.GetVertexColors().empty() ? mesh.GetVertexColors().data() : nullptr;

        Vector<const Submesh*> submeshes; // The cloth's
        Vector<glm::vec3> rest;           // Per render vertex, entity space
        size_t triangleCount = 0;
        for(const Submesh& submesh : mesh.GetSubmeshes())
        {
            if(desc.MaterialSlot >= 0 && submesh.MaterialIndex != static_cast<Uint>(desc.MaterialSlot))
                continue;
            submeshes.push_back(&submesh);
            triangleCount += submesh.IndexCount / 3;
            for(Uint i = 0; i < submesh.VertexCount; i++)
                rest.push_back(mesh.GetRestPosition(submesh, submesh.BaseVertex + i));
        }
        if(rest.empty() || triangleCount == 0)
            return false;
        const AABB bounds = GetBounds(rest);
        const float size = glm::length(bounds.Max - bounds.Min);
        if(size <= 0.0f)
            return false;

        RenderVertices.reserve(rest.size());
        RenderTriangles.reserve(triangleCount);
        Triangles.reserve(triangleCount * 3);
        Vector<glm::vec3> restNormals; // Parallel to rest
        restNormals.reserve(rest.size());

        const float cellSize = size * 1e-5f;
        std::unordered_map<glm::ivec3, Uint, CellHash> welded;
        welded.reserve(rest.size());
        std::unordered_set<TriangleKey, TriangleHash> uniqueTriangles;
        uniqueTriangles.reserve(triangleCount);
        JointOfPalette jointOfPalette;
        jointOfPalette.fill(-1);

        for(const Submesh* submesh : submeshes)
        {
            const glm::mat3 normalMatrix = skinned ? glm::mat3(1.0f) : glm::transpose(glm::inverse(glm::mat3(submesh->Transform)));
            const Uint firstRenderVertex = static_cast<Uint>(RenderVertices.size());
            for(Uint i = 0; i < submesh->VertexCount; i++)
            {
                const Uint source = submesh->BaseVertex + i;
                const Vertex& vertex = vertices[source];
                const glm::vec3& position = rest[firstRenderVertex + i];
                const float freedom = colors ? static_cast<float>(colors[source]) / 255.0f : 1.0f;

                const auto [it, added] = welded.try_emplace(glm::ivec3(glm::round((position - bounds.Min) / cellSize)), GetVertexCount());
                if(added)
                {
                    RestPositions.push_back(position);
                    BindPositions.push_back(skinned ? vertex.Position : position);
                    Freedom.push_back(freedom);
                    if(skinned)
                        Skin.push_back(ReadSkinWeights(mesh.GetSkin()[source], jointOfPalette, Joints));
                }
                else
                    Freedom[it->second] = std::min(Freedom[it->second], freedom);

                if(skinned) // Through the rest pose like the positions
                {
                    const SkinMatrix* palette = mesh.GetRestPalette().data();
                    restNormals.push_back(SkinPosition(palette, mesh.GetSkin()[source], vertex.Position + vertex.Normal) - position);
                }
                else
                    restNormals.push_back(normalMatrix * vertex.Normal);

                const bool mirrored = glm::dot(glm::cross(vertex.Normal, vertex.Tangent), vertex.Bitangent) < 0.0f;
                RenderVertices.push_back({ .Simulated = it->second, .NormalSign = 1.0f, .Handedness = mirrored ? -1.0f : 1.0f, .TexCoord = vertex.TexCoord });
            }

            const Uint firstTriangle = submesh->BaseIndex / 3;
            for(Uint i = 0; i < submesh->IndexCount / 3; i++)
            {
                const Index& index = indices[firstTriangle + i];
                const Uint corners[3] = { firstRenderVertex + index.V1, firstRenderVertex + index.V2, firstRenderVertex + index.V3 };
                const Uint a = RenderVertices[corners[0]].Simulated;
                const Uint b = RenderVertices[corners[1]].Simulated;
                const Uint c = RenderVertices[corners[2]].Simulated;
                if(a == b || b == c || a == c)
                    continue; // Nothing left of it after the weld

                const glm::vec2 uv1 = RenderVertices[corners[1]].TexCoord - RenderVertices[corners[0]].TexCoord;
                const glm::vec2 uv2 = RenderVertices[corners[2]].TexCoord - RenderVertices[corners[0]].TexCoord;
                const float flip = uv1.x * uv2.y - uv2.x * uv1.y < 0.0f ? -1.0f : 1.0f;
                RenderTriangles.push_back({ .Vertices = { corners[0], corners[1], corners[2] }, .TangentU = uv2.y * flip, .TangentV = -uv1.y * flip });

                TriangleKey key = { a, b, c };
                std::sort(key.begin(), key.end());
                if(uniqueTriangles.insert(key).second)
                    Triangles.insert(Triangles.end(), { a, b, c });
            }
        }
        if(Triangles.empty())
            return false;

        if(desc.PinMode != ClothPinMode::VERTEX_COLOR && desc.PinMode != ClothPinMode::NONE)
        {
            const float limit = std::max(desc.PinAmount, 0.0001f);
            for(Uint i = 0; i < GetVertexCount(); i++)
                Freedom[i] = GetEdgeDistance(desc.PinMode, RestPositions[i], bounds) <= limit ? 0.0f : 1.0f;
        }
        PinnedCount = static_cast<Uint>(std::count(Freedom.begin(), Freedom.end(), 0.0f));

        // Which side of the simulated surface each render vertex is on
        Vector<glm::vec3> normals;
        SumNormals(RestPositions, Triangles, normals);
        for(size_t i = 0; i < RenderVertices.size(); i++)
            RenderVertices[i].NormalSign = glm::dot(restNormals[i], normals[RenderVertices[i].Simulated]) < 0.0f ? -1.0f : 1.0f;
        return true;
    }

    //////////////////////////////////////////////////////////////////////////
    // Shared shape
    //////////////////////////////////////////////////////////////////////////

    // Stiffness 0..1 -> XPBD compliance. Relative to the vertex mass, so a setting feels the same on a light or a fine cloth:
    // at 0.5 a constraint has about as much say as the vertices' inertia in one solver iteration.
    // Never 0: a fine mesh whose edges can't give at all has constraints that contradict each other once it folds, and the solver throws it into
    // the air. 'stepTime' / 5 is about the least give that keeps it calm at any iteration count, and too little to see
    static float GetCompliance(float stiffness, float inverseMass, float stepTime)
    {
        if(stiffness <= 0.0f)
            return FLT_MAX; // No constraint at all
        const float leastGive = stepTime * stepTime / 25.0f;
        return inverseMass * std::max(2.2e-5f * std::pow(10.0f, 3.0f - 6.0f * stiffness), leastGive);
    }

    static float GetInverseVertexMass(const ClothShapeDesc& desc, const ClothGeometry& geometry) { return static_cast<float>(geometry.GetVertexCount()) / desc.Mass; }
    static JPH::Float3 ToFloat3(const glm::vec3& v) { return JPH::Float3(v.x, v.y, v.z); }

    static JPH::Ref<JPH::SoftBodySharedSettings> CreateSharedSettings(const ClothShapeDesc& desc, const ClothGeometry& geometry, float stepTime)
    {
        SURGE_PROFILE_FUNC("CreateClothSharedSettings");
        using JoltCloth = JPH::SoftBodySharedSettings;
        const Uint vertexCount = geometry.GetVertexCount();
        const float inverseMass = GetInverseVertexMass(desc, geometry);

        // The constraints take their lengths from the rest pose in meters
        JPH::Ref<JoltCloth> settings = new JoltCloth();
        settings->mVertices.reserve(vertexCount);
        for(Uint i = 0; i < vertexCount; i++)
            settings->mVertices.emplace_back(ToFloat3(geometry.RestPositions[i] * desc.Scale), JPH::Float3(0.0f, 0.0f, 0.0f), geometry.Freedom[i] == 0.0f ? 0.0f : inverseMass);

        settings->mFaces.reserve(geometry.Triangles.size() / 3);
        for(size_t i = 0; i < geometry.Triangles.size(); i += 3)
            settings->AddFace(JoltCloth::Face(geometry.Triangles[i], geometry.Triangles[i + 1], geometry.Triangles[i + 2]));

        // Long range attachments to the pins keep hanging cloth from stretching under its own weight without more iterations
        const JoltCloth::ELRAType attachment = geometry.PinnedCount > 0 ? JoltCloth::ELRAType::GeodesicDistance : JoltCloth::ELRAType::None;
        const JoltCloth::VertexAttributes attributes(GetCompliance(desc.Stretch, inverseMass, stepTime), GetCompliance(desc.Shear, inverseMass, stepTime), GetCompliance(desc.Bend, inverseMass, stepTime),
                                                     attachment, 1.02f + (1.0f - desc.Stretch) * 0.5f);
        settings->CreateConstraints(&attributes, 1, desc.Bend > 0.0f ? JoltCloth::EBendType::Distance : JoltCloth::EBendType::None);

        // Skin constraints: the pinned vertices, and every one with a limit
        const bool hasBackStop = desc.BackStop > 0.0f; // Its normals need every vertex of a face skinned
        for(Uint i = 0; i < vertexCount; i++)
        {
            const float freedom = geometry.Freedom[i];
            const bool pinned = freedom == 0.0f;
            if(!pinned && !hasBackStop && desc.MaxDistance <= 0.0f)
                continue;

            const float maxDistance = pinned ? 0.0f : (desc.MaxDistance > 0.0f ? desc.MaxDistance * freedom : FLT_MAX);
            JoltCloth::Skinned& skinned = settings->mSkinnedConstraints.emplace_back(i, maxDistance, hasBackStop ? desc.BackStop : FLT_MAX, BACK_STOP_RADIUS);
            if(geometry.Skin.empty())
                skinned.mWeights[0] = JoltCloth::SkinWeight(0, 1.0f);
            else
            {
                const ClothGeometry::SkinWeights& weights = geometry.Skin[i];
                for(Uint w = 0; w < 4; w++)
                    skinned.mWeights[w] = JoltCloth::SkinWeight(weights.Joints[w], weights.Weights[w]);
            }
        }
        // The joint matrices handed over each step already contain the inverse bind
        const Uint jointCount = geometry.GetJointCount();
        settings->mInvBindMatrices.reserve(jointCount);
        for(Uint i = 0; i < jointCount; i++)
            settings->mInvBindMatrices.emplace_back(i, JPH::Mat44::sIdentity());
        if(hasBackStop)
            settings->CalculateSkinnedConstraintNormals();
        settings->Optimize();

        // The constraints are done, from here on Jolt only reads the positions to skin them, which takes the bind pose
        // (a skinned mesh's may have another scale than its rest pose)
        for(Uint i = 0; i < vertexCount; i++)
            settings->mVertices[i].mPosition = ToFloat3(geometry.BindPositions[i]);
        return settings;
    }

    Ref<ClothShape> Physics::GetClothShape(const ClothShapeDesc& desc, const String& name)
    {
        for(const Ref<ClothShape>& shape : mClothShapes)
        {
            if(shape->Desc.Matches(desc))
                return shape;
        }

        Ref<ClothShape> shape = Ref<ClothShape>::Create();
        shape->Desc = desc;
        if(!shape->Geometry.Build(desc))
        {
            Log<Severity::Warn>("[Physics] Cloth '{}' has no triangles to simulate (Material Slot {})", name, desc.MaterialSlot);
            return nullptr;
        }
        if(shape->Geometry.PinnedCount == shape->Geometry.GetVertexCount())
        {
            Log<Severity::Warn>("[Physics] Every vertex of cloth '{}' is pinned: nothing to simulate", name);
            return nullptr;
        }
        if(desc.PinMode == ClothPinMode::VERTEX_COLOR && desc.Source->GetVertexColors().empty())
            Log<Severity::Warn>("[Physics] Cloth '{}' is pinned by vertex color, but its mesh has none: nothing holds it", name);

        // Dragging a setting in the Inspector makes a shape per value: the unused ones go once a few piled up
        constexpr size_t MAX_UNUSED_SHAPES = 16;
        if(mClothShapes.size() >= MAX_UNUSED_SHAPES)
            std::erase_if(mClothShapes, [](const Ref<ClothShape>& cached) { return cached->GetRefCount() == 1; });
        mClothShapes.push_back(shape);
        return shape;
    }

    //////////////////////////////////////////////////////////////////////////
    // Instances
    //////////////////////////////////////////////////////////////////////////

    static JPH::SoftBodyMotionProperties& GetMotion(JPH::Body& body) { return *static_cast<JPH::SoftBodyMotionProperties*>(body.GetMotionProperties()); }

    static JPH::Body& GetClothBody(const JPH::PhysicsSystem& system, const ClothInstance& cloth)
    {
        JPH::Body* body = system.GetBodyLockInterfaceNoLock().TryGetBody(JPH::BodyID(cloth.BodyID));
        SG_ASSERT(body && body->IsSoftBody(), "[Physics] A cloth lost its body");
        return *body;
    }

    static void WakeCloth(JPH::PhysicsSystem& system, const JPH::Body& body)
    {
        if(body.IsInBroadPhase()) // Not while it is frozen
            system.GetBodyInterfaceNoLock().ActivateBody(body.GetID());
    }

    // Nothing moves anymore: no step left to interpolate from
    static void SettleCloth(ClothInstance& cloth)
    {
        cloth.PreviousOffsets = cloth.Offsets;
        cloth.Settled = true;
        cloth.Changed = true;
    }

    // World matrices of the joints the cloth uses, true when one moved. The palette already contains the inverse bind matrices
    static bool WriteJoints(const ClothGeometry& geometry, const glm::mat4& world, std::span<const SkinMatrix> palette, Vector<glm::mat4>& outJoints)
    {
        if(geometry.Skin.empty())
            return std::exchange(outJoints[0], world) != world;

        bool moved = false;
        for(size_t i = 0; i < outJoints.size(); i++)
        {
            SG_ASSERT(geometry.Joints[i] < palette.size(), "[Physics] The palette doesn't belong to the cloth's mesh");
            const SkinMatrix& m = palette[geometry.Joints[i]];
            const glm::mat4 joint = world * glm::transpose(glm::mat4(m.Rows[0], m.Rows[1], m.Rows[2], glm::vec4(0.0f, 0.0f, 0.0f, 1.0f)));
            moved |= std::exchange(outJoints[i], joint) != joint;
        }
        return moved;
    }

    bool Physics::UpdateCloth(ClothComponent& cloth, const Mesh& mesh, const glm::mat4& world, std::span<const SkinMatrix> palette, uint64_t owner, const String& name)
    {
        ClothRuntime& runtime = cloth.Runtime;
        const ClothShapeDesc desc = ClothShapeDesc::From(cloth, mesh, world);
        if(runtime.Instance && !runtime.Instance->Shape->Desc.Matches(desc))
            DestroyCloth(runtime);
        if(!runtime.Instance && !CreateCloth(cloth, desc, world, palette, owner, name))
            return false;

        ApplyClothSettings(cloth, *runtime.Instance);
        SetClothPose(*runtime.Instance, world, palette);
        return true;
    }

    bool Physics::CreateCloth(ClothComponent& cloth, const ClothShapeDesc& desc, const glm::mat4& world, std::span<const SkinMatrix> palette, uint64_t owner, const String& name)
    {
        SG_ASSERT(!cloth.Runtime.Instance, "[Physics] This cloth already exists");
        ClothRuntime& runtime = cloth.Runtime;
        const Uint budget = static_cast<Uint>(mSettings.GetMaxClothVertices());
        if(runtime.Rejected.Matches(desc) && (runtime.RejectedVertices == 0 || mClothVertices + runtime.RejectedVertices > budget))
            return false; // Logged when it was rejected

        SURGE_PROFILE_FUNC("Physics::CreateCloth");
        runtime.Rejected = desc; // Until it made it through
        runtime.RejectedVertices = 0;
        Ref<ClothShape> shape = GetClothShape(desc, name);
        if(!shape)
            return false;

        const ClothGeometry& geometry = shape->Geometry;
        const Uint vertexCount = geometry.GetVertexCount();
        if(mClothVertices + vertexCount > budget)
        {
            runtime.RejectedVertices = vertexCount;
            Log<Severity::Warn>("[Physics] Cloth '{}' ({} vertices) is over the cloth budget ({} of {} in use): drawn without simulation. See Project Settings > Physics", name,
                                vertexCount, mClothVertices, budget);
            return false;
        }
        if(!shape->Settings)
            shape->Settings = CreateSharedSettings(shape->Desc, geometry, mFixedTimestep / static_cast<float>(mSettings.CollisionSubsteps));

        ClothInstance* instance = new ClothInstance();
        JPH::SoftBodyCreationSettings settings(shape->Settings, JPH::RVec3::sZero(), JPH::Quat::sIdentity(), PhysicsLayers::Make(PhysicsSettings::ClampLayer(cloth.Layer), false));
        settings.mUserData = reinterpret_cast<uint64_t>(instance);
        settings.mMaxLinearVelocity = MAX_VERTEX_SPEED;
        JPH::BodyInterface& bodies = mPhysicsSystem->GetBodyInterfaceNoLock();
        const JPH::Body* body = bodies.CreateSoftBody(settings);
        if(!body)
        {
            Log<Severity::Error>("[Physics] Cloth '{}': no body slot left, raise Max Bodies in Project Settings > Physics (now {})", name, mSystemMaxBodies);
            delete instance;
            return false;
        }

        instance->Shape = shape;
        instance->BodyID = body->GetID().GetIndexAndSequenceNumber();
        instance->Owner = owner;
        instance->TargetJoints.resize(geometry.GetJointCount());
        WriteJoints(geometry, world, palette, instance->TargetJoints);
        instance->Offsets.resize(vertexCount, glm::vec3(0.0f));
        instance->Vertices.resize(geometry.RenderVertices.size());
        for(size_t i = 0; i < geometry.RenderVertices.size(); i++)
            instance->Vertices[i].TexCoord = geometry.RenderVertices[i].TexCoord;

        mCloths.push_back(instance);
        mClothVertices += vertexCount;
        runtime.Instance = instance;
        runtime.Rejected = {};
        PlaceCloth(*instance);
        bodies.AddBody(body->GetID(), JPH::EActivation::Activate);
        return true;
    }

    void Physics::DestroyCloth(ClothRuntime& runtime)
    {
        if(!runtime.Instance)
            return;

        ClothInstance* cloth = std::exchange(runtime.Instance, nullptr);
        JPH::BodyInterface& bodies = mPhysicsSystem->GetBodyInterfaceNoLock();
        const JPH::BodyID bodyID(cloth->BodyID);
        if(!cloth->Frozen)
            bodies.RemoveBody(bodyID);
        bodies.DestroyBody(bodyID);

        [[maybe_unused]] const size_t erased = std::erase(mCloths, cloth);
        SG_ASSERT(erased == 1, "[Physics] Destroying a cloth of another world");
        mClothVertices -= cloth->Shape->Geometry.GetVertexCount();
        delete cloth;
    }

    // Every vertex to its skinned position + offset at the target pose, at rest
    void Physics::PlaceCloth(ClothInstance& cloth)
    {
        const ClothGeometry& geometry = cloth.Shape->Geometry;
        const Uint vertexCount = geometry.GetVertexCount();
        cloth.Joints = cloth.TargetJoints;
        cloth.PoseChanged = false;
        SettleCloth(cloth);

        GetClothPositions(cloth, mClothPositions);
        const AABB bounds = GetBounds(mClothPositions);
        const glm::vec3 center = (bounds.Min + bounds.Max) * 0.5f;

        JPH::Body& body = GetClothBody(*mPhysicsSystem, cloth);
        mPhysicsSystem->GetBodyInterfaceNoLock().SetPosition(body.GetID(), ToJoltR(center), JPH::EActivation::DontActivate);
        if(!cloth.Detached)
            SkinCloth(cloth, body, true);

        JPH::Array<JPH::SoftBodyVertex>& vertices = GetMotion(body).GetVertices();
        for(Uint i = 0; i < vertexCount; i++)
        {
            vertices[i].mPosition = ToJolt(mClothPositions[i] - center);
            vertices[i].mPreviousPosition = vertices[i].mPosition;
            vertices[i].mVelocity = JPH::Vec3::sZero();
        }
    }

    // Hands the joints to Jolt's skin constraints, which carry the pinned vertices there over the step's iterations
    void Physics::SkinCloth(const ClothInstance& cloth, JPH::Body& body, bool hardSkin)
    {
        SG_ASSERT(!cloth.Detached, "[Physics] Skinning a detached cloth would pull its pinned vertices back");
        if(cloth.Shape->Settings->mSkinnedConstraints.empty())
            return;

        const glm::vec3 center = ToGlm(body.GetCenterOfMassPosition());
        const Uint jointCount = static_cast<Uint>(cloth.Joints.size());
        const Uint size = jointCount * static_cast<Uint>(sizeof(JPH::Mat44));
        JPH::Mat44* joints = static_cast<JPH::Mat44*>(mTempAllocator->Allocate(size));
        for(Uint i = 0; i < jointCount; i++)
        {
            const glm::mat4& m = cloth.Joints[i];
            joints[i] = JPH::Mat44(JPH::Vec4(m[0].x, m[0].y, m[0].z, 0.0f), JPH::Vec4(m[1].x, m[1].y, m[1].z, 0.0f), JPH::Vec4(m[2].x, m[2].y, m[2].z, 0.0f),
                                   JPH::Vec4(m[3].x - center.x, m[3].y - center.y, m[3].z - center.z, 1.0f));
        }
        GetMotion(body).SkinVertices(body.GetCenterOfMassTransform(), joints, jointCount, hardSkin, *mTempAllocator);
        mTempAllocator->Free(joints, size);
    }

    void Physics::ApplyClothSettings(const ClothComponent& cloth, ClothInstance& instance)
    {
        instance.PushesBodies = cloth.PushesBodies;
        instance.Wind = cloth.Wind;
        instance.Turbulence = std::max(cloth.Turbulence, 0.0f);

        const ClothInstance::LiveSettings settings = { .Damping = std::max(cloth.Damping, 0.0f), .Friction = std::max(cloth.Friction, 0.0f), .GravityScale = cloth.GravityScale,
                                                       .Thickness = std::max(cloth.Thickness, 0.0f), .Iterations = std::clamp(cloth.Iterations, 1, MAX_ITERATIONS),
                                                       .Layer = PhysicsSettings::ClampLayer(cloth.Layer) };
        if(settings == instance.Settings)
            return;
        instance.Settings = settings;

        JPH::Body& body = GetClothBody(*mPhysicsSystem, instance);
        JPH::SoftBodyMotionProperties& motion = GetMotion(body);
        motion.SetLinearDamping(settings.Damping);
        motion.SetGravityFactor(settings.GravityScale);
        motion.SetNumIterations(static_cast<uint32_t>(settings.Iterations));
        motion.SetVertexRadius(settings.Thickness);
        body.SetFriction(settings.Friction);

        mPhysicsSystem->GetBodyInterfaceNoLock().SetObjectLayer(body.GetID(), PhysicsLayers::Make(settings.Layer, false));
        WakeCloth(*mPhysicsSystem, body);
    }

    void Physics::SetClothPose(ClothInstance& cloth, const glm::mat4& world, std::span<const SkinMatrix> palette)
    {
        if(cloth.Detached)
            return; // Stays where it fell

        // One vertex shows how far the mesh went, whatever moved it (the entity, a parent, a bone)
        const ClothGeometry& geometry = cloth.Shape->Geometry;
        const glm::vec3 before = geometry.GetSkinnedPosition(cloth.TargetJoints.data(), 0);
        if(!WriteJoints(geometry, world, palette, cloth.TargetJoints))
            return;

        cloth.PoseChanged = true;
        cloth.Changed = true;
        if(glm::distance(before, geometry.GetSkinnedPosition(cloth.TargetJoints.data(), 0)) > TELEPORT_DISTANCE)
            ResetCloth(cloth);
    }

    void Physics::ResetCloth(ClothInstance& cloth)
    {
        JPH::Body& body = GetClothBody(*mPhysicsSystem, cloth);
        if(cloth.Detached)
        {
            cloth.Detached = false;
            JPH::SoftBodyMotionProperties& motion = GetMotion(body);
            motion.SetEnableSkinConstraints(true);
            const Vector<float>& freedom = cloth.Shape->Geometry.Freedom;
            for(Uint i = 0; i < freedom.size(); i++)
            {
                if(freedom[i] == 0.0f)
                    motion.GetVertex(i).mInvMass = 0.0f;
            }
        }
        std::fill(cloth.Offsets.begin(), cloth.Offsets.end(), glm::vec3(0.0f));
        PlaceCloth(cloth);
        WakeCloth(*mPhysicsSystem, body);
    }

    void Physics::DetachCloth(ClothInstance& cloth)
    {
        if(cloth.Detached)
            return;

        cloth.Detached = true;
        cloth.TargetJoints = cloth.Joints; // Falls from where the simulation has it
        cloth.PoseChanged = false;
        cloth.Changed = true;
        JPH::Body& body = GetClothBody(*mPhysicsSystem, cloth);
        JPH::SoftBodyMotionProperties& motion = GetMotion(body);
        motion.SetEnableSkinConstraints(false);
        const ClothGeometry& geometry = cloth.Shape->Geometry;
        const float inverseMass = GetInverseVertexMass(cloth.Shape->Desc, geometry);
        for(Uint i = 0; i < geometry.GetVertexCount(); i++)
            motion.GetVertex(i).mInvMass = inverseMass;
        WakeCloth(*mPhysicsSystem, body);
    }

    void Physics::AddClothImpulse(ClothInstance& cloth, const glm::vec3& point, float radius, const glm::vec3& impulse)
    {
        if(radius <= 0.0f || cloth.Frozen)
            return;

        JPH::Body& body = GetClothBody(*mPhysicsSystem, cloth);
        JPH::Array<JPH::SoftBodyVertex>& vertices = GetMotion(body).GetVertices();
        const JPH::Vec3 center = ToJolt(point - ToGlm(body.GetCenterOfMassPosition()));
        const auto getWeight = [&center, radius](const JPH::SoftBodyVertex& vertex) {
            return vertex.mInvMass > 0.0f ? std::max(1.0f - (vertex.mPosition - center).Length() / radius, 0.0f) : 0.0f;
        };

        float total = 0.0f;
        for(const JPH::SoftBodyVertex& vertex : vertices)
            total += getWeight(vertex);
        if(total <= 0.0f)
            return;

        // Shared out: the cloth as a whole gets 'impulse' however fine its mesh is
        const JPH::Vec3 share = ToJolt(impulse / total);
        for(JPH::SoftBodyVertex& vertex : vertices)
            vertex.mVelocity += share * (getWeight(vertex) * vertex.mInvMass);
        WakeCloth(*mPhysicsSystem, body);
    }

    bool Physics::IsClothSleeping(const ClothInstance& cloth) const { return cloth.Frozen || !GetClothBody(*mPhysicsSystem, cloth).IsActive(); }

    void Physics::SetClothFrozen(ClothInstance& cloth, bool frozen)
    {
        if(cloth.Frozen == frozen)
            return;

        // Out of the world instead of asleep: nothing wakes it there and it costs the broad phase nothing
        cloth.Frozen = frozen;
        JPH::BodyInterface& bodies = mPhysicsSystem->GetBodyInterfaceNoLock();
        if(frozen)
        {
            bodies.RemoveBody(JPH::BodyID(cloth.BodyID));
            SettleCloth(cloth);
        }
        else
        {
            if(cloth.PoseChanged)
                PlaceCloth(cloth); // Its mesh moved on: continues there, in the shape it was drawn with
            bodies.AddBody(JPH::BodyID(cloth.BodyID), JPH::EActivation::Activate);
        }
    }

    //////////////////////////////////////////////////////////////////////////
    // Fixed step
    //////////////////////////////////////////////////////////////////////////

    // Pushes every triangle by the air moving against it. The gusts travel along the wind, so neighbors move one after the other
    static void ApplyWind(JPH::SoftBodyMotionProperties& motion, const glm::vec3& center, const ClothInstance& cloth, float deltaTime)
    {
        const float speed = glm::length(cloth.Wind);
        const glm::vec3 direction = cloth.Wind / speed;
        const glm::vec3 side = glm::normalize(glm::cross(direction, std::abs(direction.y) < 0.9f ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(1.0f, 0.0f, 0.0f)));
        const float gust = speed * cloth.Turbulence;

        const JPH::Vec3 wind = ToJolt(cloth.Wind);
        const JPH::Vec3 gustAlong = ToJolt(direction * gust * 0.5f);
        const JPH::Vec3 gustSide = ToJolt(side * gust);
        const JPH::Vec3 waveAlong = ToJolt(direction * 1.7f);
        const JPH::Vec3 waveUp = ToJolt(glm::cross(direction, side) * 1.1f);
        const float phase = glm::dot(center, direction) * 1.7f - cloth.Time * speed * 1.7f;

        JPH::Array<JPH::SoftBodyVertex>& vertices = motion.GetVertices();
        for(const JPH::SoftBodySharedSettings::Face& face : motion.GetFaces())
        {
            JPH::SoftBodyVertex& v0 = vertices[face.mVertex[0]];
            JPH::SoftBodyVertex& v1 = vertices[face.mVertex[1]];
            JPH::SoftBodyVertex& v2 = vertices[face.mVertex[2]];
            const JPH::Vec3 cross = (v1.mPosition - v0.mPosition).Cross(v2.mPosition - v0.mPosition);
            const float doubleArea = cross.Length();
            if(doubleArea < 1e-10f)
                continue;

            const JPH::Vec3 normal = cross / doubleArea;
            const float wave = phase + v0.mPosition.Dot(waveAlong);
            const JPH::Vec3 air = wind + gustAlong * std::sin(wave) + gustSide * std::sin(wave * 1.5f + v0.mPosition.Dot(waveUp));
            const float normalSpeed = (air - (v0.mVelocity + v1.mVelocity + v2.mVelocity) / 3.0f).Dot(normal);

            // Capped (about six triangles share a vertex): light cloth never overshoots the speed of the air
            const float force = AIR_FORCE * doubleArea * 0.5f * std::abs(normalSpeed) * deltaTime / 3.0f;
            for(JPH::SoftBodyVertex* vertex : { &v0, &v1, &v2 })
                vertex->mVelocity += normal * (normalSpeed * std::min(force * vertex->mInvMass, 0.15f)); // Pinned: no inverse mass, no change
        }
    }

    void Physics::StepCloth(ClothInstance& cloth, float deltaTime)
    {
        cloth.Stepped = false;
        if(cloth.Frozen)
            return;

        JPH::Body& body = GetClothBody(*mPhysicsSystem, cloth);
        const bool windy = glm::dot(cloth.Wind, cloth.Wind) > 1e-6f;
        if(!cloth.PoseChanged && !windy && !body.IsActive())
            return;

        if(cloth.PoseChanged)
        {
            // A frame owing several steps spreads the way over them: the pins arrive with the last one
            if(mRemainingSteps > 1)
            {
                const float t = 1.0f / static_cast<float>(mRemainingSteps);
                for(size_t i = 0; i < cloth.Joints.size(); i++)
                    cloth.Joints[i] += (cloth.TargetJoints[i] - cloth.Joints[i]) * t;
            }
            else
            {
                cloth.Joints = cloth.TargetJoints;
                cloth.PoseChanged = false;
            }
            SkinCloth(cloth, body, false);
        }

        if(windy)
        {
            cloth.Time += deltaTime;
            ApplyWind(GetMotion(body), ToGlm(body.GetCenterOfMassPosition()), cloth, deltaTime);
        }
        if(body.GetAllowSleeping() == windy)
            body.SetAllowSleeping(!windy);
        if(!body.IsActive())
            WakeCloth(*mPhysicsSystem, body);
        cloth.Stepped = true;
    }

    void Physics::FinishClothStep(ClothInstance& cloth)
    {
        if(cloth.Frozen)
            return;

        const JPH::Body& body = GetClothBody(*mPhysicsSystem, cloth);
        if(!cloth.Stepped && !body.IsActive()) // Not stepped but active: something hit the sleeping cloth inside the step
        {
            if(!cloth.Settled)
                SettleCloth(cloth);
            return;
        }

        const ClothGeometry& geometry = cloth.Shape->Geometry;
        const glm::vec3 center = ToGlm(body.GetCenterOfMassPosition());
        const JPH::Array<JPH::SoftBodyVertex>& vertices = static_cast<const JPH::SoftBodyMotionProperties*>(body.GetMotionProperties())->GetVertices();
        cloth.PreviousOffsets.swap(cloth.Offsets);
        for(Uint i = 0; i < geometry.GetVertexCount(); i++)
            cloth.Offsets[i] = center + ToGlm(vertices[i].mPosition) - geometry.GetSkinnedPosition(cloth.Joints.data(), i);
        cloth.Settled = false;
    }

    //////////////////////////////////////////////////////////////////////////
    // Drawing
    //////////////////////////////////////////////////////////////////////////

    AABB Physics::GetClothCullBounds(const ClothInstance& cloth) const
    {
        // The last drawn bounds carried along with the mesh, as a sphere's box: the mesh may have turned since
        SG_ASSERT(cloth.Version != 0, "[Physics] The cloth was never drawn, it has no bounds yet");
        const glm::vec3 anchor = cloth.Shape->Geometry.GetSkinnedPosition(cloth.TargetJoints.data(), 0);
        const glm::vec3 center = (cloth.Bounds.Min + cloth.Bounds.Max) * 0.5f;
        const glm::vec3 radius(glm::distance(center, cloth.BoundsAnchor) + glm::distance(center, cloth.Bounds.Max));
        return { anchor - radius, anchor + radius };
    }

    void Physics::GetClothPositions(const ClothInstance& cloth, Vector<glm::vec3>& outPositions) const
    {
        const ClothGeometry& geometry = cloth.Shape->Geometry;
        outPositions.resize(geometry.GetVertexCount());
        for(Uint i = 0; i < geometry.GetVertexCount(); i++)
            outPositions[i] = geometry.GetSkinnedPosition(cloth.TargetJoints.data(), i) + glm::mix(cloth.PreviousOffsets[i], cloth.Offsets[i], mInterpolationAlpha);
    }

    void Physics::BuildClothVertices(ClothInstance& cloth)
    {
        if(cloth.Settled && !cloth.Changed)
            return; // At rest: last frame's vertices

        SURGE_PROFILE_FUNC("Physics::BuildClothVertices");
        const ClothGeometry& geometry = cloth.Shape->Geometry;
        GetClothPositions(cloth, mClothPositions);
        cloth.Bounds = GetBounds(mClothPositions);
        SumNormals(mClothPositions, geometry.Triangles, mClothNormals);
        for(glm::vec3& normal : mClothNormals)
        {
            const float length = glm::length(normal);
            normal = length > 1e-12f ? normal / length : glm::vec3(0.0f, 1.0f, 0.0f);
        }

        for(size_t i = 0; i < cloth.Vertices.size(); i++)
        {
            const ClothGeometry::RenderVertex& source = geometry.RenderVertices[i];
            Vertex& vertex = cloth.Vertices[i];
            vertex.Position = mClothPositions[source.Simulated];
            vertex.Normal = mClothNormals[source.Simulated] * source.NormalSign;
            vertex.Tangent = glm::vec3(0.0f);
        }
        for(const ClothGeometry::RenderTriangle& triangle : geometry.RenderTriangles)
        {
            Vertex& a = cloth.Vertices[triangle.Vertices[0]];
            Vertex& b = cloth.Vertices[triangle.Vertices[1]];
            Vertex& c = cloth.Vertices[triangle.Vertices[2]];
            const glm::vec3 tangent = (b.Position - a.Position) * triangle.TangentU + (c.Position - a.Position) * triangle.TangentV;
            a.Tangent += tangent;
            b.Tangent += tangent;
            c.Tangent += tangent;
        }
        for(size_t i = 0; i < cloth.Vertices.size(); i++)
        {
            Vertex& vertex = cloth.Vertices[i];
            glm::vec3 tangent = vertex.Tangent - vertex.Normal * glm::dot(vertex.Normal, vertex.Tangent);
            float length = glm::length(tangent);
            if(length < 1e-9f) // No UVs here: any direction along the surface
            {
                tangent = glm::cross(vertex.Normal, std::abs(vertex.Normal.y) < 0.9f ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(1.0f, 0.0f, 0.0f));
                length = glm::length(tangent);
            }
            vertex.Tangent = tangent / length;
            vertex.Bitangent = glm::cross(vertex.Normal, vertex.Tangent) * geometry.RenderVertices[i].Handedness;
        }

        cloth.Changed = false;
        cloth.BoundsAnchor = geometry.GetSkinnedPosition(cloth.TargetJoints.data(), 0);
        if(++cloth.Version == 0)
            cloth.Version = 1; // 0 = never drawn
    }

    ClothStats Physics::GetClothStats() const
    {
        return { .Count = GetClothCount(),
                 .Vertices = mClothVertices,
                 .Active = static_cast<Uint>(mPhysicsSystem->GetNumActiveBodies(JPH::EBodyType::SoftBody)),
                 .Frozen = static_cast<Uint>(std::count_if(mCloths.begin(), mCloths.end(), [](const ClothInstance* cloth) { return cloth->Frozen; })) };
    }

} // namespace Surge
