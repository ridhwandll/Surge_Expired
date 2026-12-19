// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Memory.hpp"
#include "Surge/Core/Vector.hpp"
#include "Surge/Graphics/HighLevel/DefaultMeshes.hpp"
#include "Surge/Physics/ClothRuntime.hpp"
#include "Surge/Physics/PhysicsRuntime.hpp"
#include "Surge/Physics/RigidbodyID.hpp"
#include "SurgeMath/AABB.hpp"

#include <Jolt/Jolt.h>
#include <Jolt/Physics/SoftBody/SoftBodySharedSettings.h>
#include <glm/glm.hpp>

// Cloth = a Jolt soft body made from a mesh (or one material slot of it). It is simulated in world space, and every vertex also has the place the
// mesh puts it at: its skinned position (the entity's matrix for a rigid mesh, the animator's palette for a skinned one). What is drawn is this
// frame's skinned position + the simulated offset from it, so a cape never trails its character by the physics' frame of delay
namespace Surge
{
    // The simulated mesh: render vertices at the same position (UV and normal seams) are one simulated vertex, so seams never tear
    struct ClothGeometry
    {
        struct SkinWeights
        {
            uint8_t Joints[4] = {}; // Into ClothGeometry::Joints
            float Weights[4] = {};  // Add up to 1, the first zero ends the list
        };

        struct RenderVertex
        {
            Uint Simulated;
            float NormalSign; // -1: the back side of a model with both sides modelled
            float Handedness; // Bitangent = cross(Normal, Tangent) * Handedness
            glm::vec2 TexCoord;
        };

        struct RenderTriangle // Into RenderVertices. Tangent = first edge * TangentU + second edge * TangentV
        {
            Uint Vertices[3];
            float TangentU;
            float TangentV;
        };

        Vector<glm::vec3> BindPositions;     // What the joint matrices transform
        Vector<glm::vec3> RestPositions;     // Entity space, without the entity's scale
        Vector<SkinWeights> Skin;            // Empty for a rigid mesh: one joint, the entity
        Vector<Uint> Joints;                 // Palette indices the cloth uses (empty for a rigid mesh)
        Vector<float> Freedom;               // 0 = pinned, otherwise scales MaxDistance
        Vector<Uint> Triangles;              // Simulated vertices, 3 each. The two sides of a triangle are in here once
        Vector<RenderVertex> RenderVertices; // The vertices of every cloth submesh, in submesh order
        Vector<RenderTriangle> RenderTriangles;
        Uint PinnedCount = 0;

        bool Build(const ClothShapeDesc& desc); // False: nothing to simulate (no such slot, no triangles)
        Uint GetVertexCount() const { return static_cast<Uint>(BindPositions.size()); }
        Uint GetJointCount() const { return Skin.empty() ? 1u : static_cast<Uint>(Joints.size()); }
        glm::vec3 GetSkinnedPosition(const glm::mat4* joints, Uint vertex) const;
    };

    struct ClothShape : public RefCounted
    {
        ClothShapeDesc Desc;
        ClothGeometry Geometry;
        JPH::Ref<JPH::SoftBodySharedSettings> Settings;
    };

    struct ClothInstance
    {
        struct LiveSettings // Applied to the running body
        {
            float Damping = -1.0f; // Impossible: the first ApplyClothSettings always writes
            float Friction = 0.0f;
            float GravityScale = 0.0f;
            float Thickness = 0.0f;
            int Iterations = 0;
            int Layer = 0;
            bool operator==(const LiveSettings&) const = default;
        };

        Ref<ClothShape> Shape;
        RigidBodyID BodyID = INVALID_RIGIDBODY_ID;
        LiveSettings Settings;

        // Read by Jolt's workers during the step
        uint64_t Owner = NO_PHYSICS_ENTITY;     // entt handle of its entity: its own colliders are ignored
        uint64_t Character = NO_PHYSICS_ENTITY; // The character wearing it, its capsule is ignored (BackStop keeps a cape off the body)
        bool PushesBodies = false;

        glm::vec3 Wind = glm::vec3(0.0f); // The component's, read by the steps
        float Turbulence = 0.0f;

        Vector<glm::mat4> Joints;       // World matrices the simulation was last moved to
        Vector<glm::mat4> TargetJoints; // This frame's: the next steps move there, and what is drawn
        Vector<glm::vec3> Offsets;      // Simulated - skinned position after the last step, world space
        Vector<glm::vec3> PreviousOffsets;
        float Time = 0.0f;              // Drives the gusts
        float OffscreenTime = 0.0f;

        bool PoseChanged = false; // TargetJoints differ from Joints
        bool Stepped = false;     // Took part in the running step
        bool Settled = true;      // Offsets == PreviousOffsets: nothing left to interpolate
        bool Changed = true;      // The pose or the offsets moved since Vertices were built
        bool Detached = false;
        bool Frozen = false;      // Off-screen: out of the physics world

        // What is drawn, world space. Kept while neither the simulation nor the pose moves
        Vector<Vertex> Vertices;
        AABB Bounds;
        glm::vec3 BoundsAnchor = glm::vec3(0.0f); // Where the mesh was when Bounds was made
        Uint Version = 0;                         // Bumped when Vertices change (cached shadows compare it), 0 = never drawn
        bool Drawn = false; // Submitted this frame
    };

} // namespace Surge
