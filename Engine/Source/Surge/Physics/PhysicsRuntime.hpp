// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Defines.hpp"
#include "Surge/Physics/RigidbodyID.hpp"
#include <glm/ext/vector_float3.hpp>
#include <utility>

// Live physics state owned by components (CharacterControllerComponent, JointComponent entries). Jolt stays out of this header:
// the objects are forward declared and only Physics.cpp touches them. A copy starts empty (Play mode copies, duplicates and
// prefab spawns get their own character/constraint), a move transfers ownership (entt moves components around in its pools)
namespace JPH
{
    class CharacterVirtual;
    class TwoBodyConstraint;
}

namespace Surge
{
    inline constexpr uint64_t NO_PHYSICS_ENTITY = ~0ull; // Body user data of nothing (entt handles fit in 32 bits)

    // Where two bodies touch (the contact callbacks' 'hit' table)
    struct ContactPoint
    {
        glm::vec3 Point = glm::vec3(0.0f);
        glm::vec3 Normal = glm::vec3(0.0f, 1.0f, 0.0f);  // Toward the receiving side: pushes it out of the other
        float Speed = 0.0f;                              // Approach speed along the normal (m/s), for hit sounds and sparks
    };

    enum class CharacterGroundState : uint8_t
    {
        GROUNDED, // Standing on walkable ground
        STEEP,    // Touching ground steeper than MaxSlopeAngle: slides down
        AIR       // Not supported
    };

    struct CharacterRuntime
    {
        CharacterRuntime() = default;
        CharacterRuntime(const CharacterRuntime&) {}
        CharacterRuntime& operator=(const CharacterRuntime&) { return *this; } // Keeps its own character
        CharacterRuntime(CharacterRuntime&& other) noexcept { MoveFrom(other); }
        CharacterRuntime& operator=(CharacterRuntime&& other) noexcept
        {
            if(this != &other)
                MoveFrom(other);
            return *this;
        }
        ~CharacterRuntime() { SG_ASSERT(!Character, "[Physics] A character was never released: Scene::OnCharacterDestroyed must run before its component goes"); }

        bool IsValid() const { return Character != nullptr; }

        JPH::CharacterVirtual* Character = nullptr; // AddRef'd by Physics::CreateCharacter, released by Physics::DestroyCharacter

        // Input from scripts, consumed by the next fixed step
        glm::vec3 DesiredVelocity = glm::vec3(0.0f); // Move(): horizontal velocity, kept until the next Move
        glm::vec3 OverrideVelocity = glm::vec3(0.0f); // SetVelocity(): replaces the whole velocity once (knockback)
        bool HasOverrideVelocity = false;
        float JumpSpeed = 0.0f;                      // Jump(): vertical speed applied on the next grounded step

        // Results of the last step
        glm::vec3 PreviousPosition = glm::vec3(0.0f); // World position before the last step, interpolation blends from it
        glm::vec3 SyncedPosition = glm::vec3(0.0f);   // The transform's (local) Position last written/applied: a difference = moved by scripts/Editor
        CharacterGroundState GroundState = CharacterGroundState::AIR;
        glm::vec3 GroundNormal = glm::vec3(0.0f, 1.0f, 0.0f);
        uint64_t GroundUserData = NO_PHYSICS_ENTITY; // entt handle of what it stands on

        bool ShapeDirty = false; // Radius/Height/Center changed: the next sync rebuilds the shape

    private:
        void MoveFrom(CharacterRuntime& other)
        {
            SG_ASSERT(!Character, "[Physics] Moving a character runtime over a live one would leak it");
            Character = std::exchange(other.Character, nullptr);
            DesiredVelocity = other.DesiredVelocity;
            OverrideVelocity = other.OverrideVelocity;
            HasOverrideVelocity = other.HasOverrideVelocity;
            JumpSpeed = other.JumpSpeed;
            PreviousPosition = other.PreviousPosition;
            SyncedPosition = other.SyncedPosition;
            GroundState = other.GroundState;
            GroundNormal = other.GroundNormal;
            GroundUserData = other.GroundUserData;
            ShapeDirty = other.ShapeDirty;
        }
    };

    struct JointRuntime
    {
        JointRuntime() = default;
        JointRuntime(const JointRuntime&) {}
        JointRuntime& operator=(const JointRuntime&) { return *this; } // Keeps its own constraint
        JointRuntime(JointRuntime&& other) noexcept { MoveFrom(other); }
        JointRuntime& operator=(JointRuntime&& other) noexcept
        {
            if(this != &other)
                MoveFrom(other);
            return *this;
        }
        ~JointRuntime() { SG_ASSERT(!Constraint, "[Physics] A joint was never released: Scene::DestroyJoints must run before its component goes"); }

        bool IsValid() const { return Constraint != nullptr; }

        JPH::TwoBodyConstraint* Constraint = nullptr; // AddRef'd by Physics::CreateJoint, released by Physics::DestroyJoint
        RigidBodyID BodyA = INVALID_RIGIDBODY_ID;
        RigidBodyID BodyB = INVALID_RIGIDBODY_ID; // Invalid: fixed to the world
        bool Broken = false;      // Broke (BreakForce/BreakTorque or Break()): never recreated in this session
        bool FiltersPair = false; // CollideConnected was off: the pair is in Physics' joint group filter

    private:
        void MoveFrom(JointRuntime& other)
        {
            SG_ASSERT(!Constraint, "[Physics] Moving a joint runtime over a live one would leak it");
            Constraint = std::exchange(other.Constraint, nullptr);
            BodyA = other.BodyA;
            BodyB = other.BodyB;
            Broken = other.Broken;
            FiltersPair = other.FiltersPair;
        }
    };

} // namespace Surge
