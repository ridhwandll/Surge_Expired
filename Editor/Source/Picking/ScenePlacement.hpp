// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/ECS/Scene.hpp"
#include <glm/glm.hpp>

namespace Surge
{
    struct PickRay;

    // Editor-only placing of entity trees: how far their geometry reaches, resting them on a surface, poses written in a parent's space.
    // A tree's geometry is its Mesh components (skinned ones in the rest pose, first person meshes left out) and Character Controller capsules
    namespace ScenePlacement
    {
        // How far the tree's geometry reaches past the root's position against 'direction' (unit): the root's distance to the plane facing
        // 'direction' through the geometry's last point that way. False when the tree has no geometry
        bool GetExtent(Entity root, const glm::vec3& direction, float& outExtent);

        // World space box around the tree's geometry, false without any
        bool GetWorldBounds(Entity root, glm::vec3& outMin, glm::vec3& outMax);

        // Moves the root, rotation and scale kept, so its geometry rests on the surface at 'point' (normal: unit, away from the surface).
        // Without geometry its position goes there
        void RestOnSurface(Entity root, const glm::vec3& point, const glm::vec3& normal);

        // The grid's ground (y = 0), standing in where the ray finds no surface: where the ray reaches it within MAX_GROUND_DISTANCE around
        // its origin (aiming just below the horizon would put things hundreds of meters away). False when it doesn't
        constexpr float MAX_GROUND_DISTANCE = 100.0f;
        bool RaycastGround(const PickRay& ray, glm::vec3& outPoint);

        // Moves the entity's world position by 'offset' / to 'position', written into its local Position (its parent's space)
        void MoveBy(Entity entity, const glm::vec3& offset);
        void MoveTo(Entity entity, const glm::vec3& position);

        // A world matrix as the entity's Position and Rotation (degrees) in its parent's space, the scale is left out. Of the two angle sets
        // giving one rotation, the one without a half turn of roll (what scripts turning a camera expect). False for a degenerate matrix
        bool ToLocalPose(Entity entity, const glm::mat4& world, glm::vec3& outPosition, glm::vec3& outRotation);
    } // namespace ScenePlacement

} // namespace Surge
