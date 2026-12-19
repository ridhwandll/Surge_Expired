// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Physics/PhysicsSettings.hpp"

#include <Jolt/Jolt.h>
#include <Jolt/Physics/Collision/ObjectLayer.h>
#include <glm/ext/vector_float3.hpp>
#include <glm/ext/quaternion_float.hpp>

// Shared by the Physics module's .cpp files only (Physics.cpp, Cloth.cpp)
namespace Surge
{
    inline JPH::Vec3 ToJolt(const glm::vec3& v) { return JPH::Vec3(v.x, v.y, v.z); }
    inline JPH::Quat ToJolt(const glm::quat& q) { return JPH::Quat(q.x, q.y, q.z, q.w); }
    inline glm::vec3 ToGlm(JPH::Vec3Arg v) { return glm::vec3(v.GetX(), v.GetY(), v.GetZ()); }
    inline glm::quat ToGlm(JPH::QuatArg q) { return glm::quat(q.GetW(), q.GetX(), q.GetY(), q.GetZ()); }
#ifdef JPH_DOUBLE_PRECISION
    inline JPH::RVec3 ToJoltR(const glm::vec3& v) { return JPH::RVec3(v.x, v.y, v.z); }
    inline glm::vec3 ToGlm(JPH::RVec3Arg v) { return glm::vec3(static_cast<float>(v.GetX()), static_cast<float>(v.GetY()), static_cast<float>(v.GetZ())); }
#else
    inline JPH::RVec3 ToJoltR(const glm::vec3& v) { return JPH::RVec3(v.x, v.y, v.z); }
#endif

    /*
        (Rid) Jolt object layers
        Let, userlayer = 2

        Make(userlayer, isStatic) =  userlayer * 2 + isStatic
        isStatic = true
        userlayer * 2 + isStatic = 2 * 2 + 1 = 5; binary: 0101
        isStatic = false
        userlayer * 2 + isStatic = 2 * 2 + 0 = 4; binary: 0100
        The 1st bit (LSB) is used to determine if the object is static or dynamic, while the remaining bits represent the user-defined layer.
        This allows for a maximum of 16 user layers (0-15) and distinguishes between static and dynamic objects within those layers.

        IsStatic(objectLayer) = (objectLayer & 1) == 0
        if objectLayer is 5 (0101), IsStatic(5) = (5 & 1) == 0 => (0101 & 0001) == 0 => 0001 == 0 => false (dynamic)
        if objectLayer is 4 (0100), IsStatic(4) = (4 & 1) == 0 => (0100 & 0001) == 0 => 0000 == 0 => true (static)

        GetLayer(objectLayer) = objectLayer >> 1
        if objectLayer is 4 (0100), GetLayer(4) = 4 >> 1 => 0100 >> 1 => 0010 => 2 (userlayer)
        if objectLayer is 5 (0101), GetLayer(5) = 5 >> 1 => 0101 >> 1 => 0010 => 2 (userlayer)
    */
    namespace PhysicsLayers
    {
        inline constexpr JPH::ObjectLayer NUM_LAYERS = PhysicsSettings::MAX_LAYERS * 2;

        constexpr JPH::ObjectLayer Make(int userLayer, bool isStatic) { return static_cast<JPH::ObjectLayer>(userLayer * 2 + (isStatic ? 0 : 1)); }
        constexpr bool IsStatic(JPH::ObjectLayer objectLayer) { return (objectLayer & 1) == 0; }
        constexpr int GetLayer(JPH::ObjectLayer objectLayer) { return objectLayer >> 1; }
    }

} // namespace Surge
