// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/UUID.hpp"
#include "Surge/Graphics/Camera/CameraSpline.hpp"
#include <glm/glm.hpp>

// Live state of the camera tool components (CameraFollow/Dolly/Zone), advanced by Scene::UpdateCameras (ECS/SceneCamera.cpp). Never saved,
// and a copy starts empty (Play mode copies, duplicates, prefabs): a copied rig snaps to its target, a copied dolly waits for Play
namespace Surge
{
    // How the follow rig moved last frame: the damped pivot, yaw and obstacle pull-in
    struct CameraFollowRuntime
    {
        CameraFollowRuntime() = default;
        CameraFollowRuntime(const CameraFollowRuntime&) {}
        CameraFollowRuntime& operator=(const CameraFollowRuntime& other)
        {
            if(this != &other)
                *this = CameraFollowRuntime();
            return *this;
        }
        CameraFollowRuntime(CameraFollowRuntime&&) noexcept = default;
        CameraFollowRuntime& operator=(CameraFollowRuntime&&) noexcept = default;

        glm::vec3 Pivot { 0.0f };
        glm::vec3 PivotVelocity { 0.0f };
        float Yaw = 0.0f; // Degrees, the damped one
        float YawVelocity = 0.0f;
        float DistanceFraction = 1.0f; // Share of Distance left by obstacles: snaps in, eases back out
        float DistanceVelocity = 0.0f;
        bool Initialized = false; // false snaps to the target on the next update (first frame, SnapToTarget)
    };

    // Playback of a dolly: time along its path, and the path's curve rebuilt from the path's children while it is evaluated
    struct CameraDollyRuntime
    {
        CameraDollyRuntime() = default;
        CameraDollyRuntime(const CameraDollyRuntime&) {}
        CameraDollyRuntime& operator=(const CameraDollyRuntime& other)
        {
            if(this != &other)
                *this = CameraDollyRuntime();
            return *this;
        }
        CameraDollyRuntime(CameraDollyRuntime&&) noexcept = default;
        CameraDollyRuntime& operator=(CameraDollyRuntime&&) noexcept = default;

        CameraSpline Spline;
        float Time = 0.0f; // Seconds into the move
        bool Playing = false;
        bool Started = false;         // PlayOnStart handled
        bool EvaluatePending = false; // Progress was set from Lua: placed once more while stopped
    };

    // Whether a zone holds the camera, and where to go back when its activator leaves
    struct CameraZoneRuntime
    {
        CameraZoneRuntime() = default;
        CameraZoneRuntime(const CameraZoneRuntime&) {}
        CameraZoneRuntime& operator=(const CameraZoneRuntime& other)
        {
            if(this != &other)
                *this = CameraZoneRuntime();
            return *this;
        }
        CameraZoneRuntime(CameraZoneRuntime&&) noexcept = default;
        CameraZoneRuntime& operator=(CameraZoneRuntime&&) noexcept = default;

        UUID ReturnCamera = UUID(UUID::INVALID); // The camera that was primary before the first zone took over
        bool Current = false;                    // This zone's camera is the one zones switched to
        bool Inside = false;                     // Its activator is inside (as of the last update)
    };

} // namespace Surge
