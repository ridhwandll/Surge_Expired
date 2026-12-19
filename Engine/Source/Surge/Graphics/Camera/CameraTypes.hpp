// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Defines.hpp"
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

namespace Surge
{
    class RuntimeCamera;

    // Where a camera looks from and its lens: what camera blends interpolate
    struct CameraPose
    {
        glm::vec3 Position { 0.0f };
        glm::quat Rotation { 1.0f, 0.0f, 0.0f, 0.0f };
        float FieldOfView = 45.0f;      // Degrees (Perspective)
        float OrthographicSize = 10.0f; // Orthographic

        glm::mat4 ToMatrix() const;
    };

    // How the game's camera draws first person meshes (MeshComponent::FirstPerson): through their own field of view and near plane, and
    // from the camera without its shake, so the player's hands keep still on a shaking screen. Not Enabled (the Editor's Scene views,
    // orthographic cameras): they draw like any other mesh
    struct FirstPersonCamera
    {
        static constexpr float NEAR_CLIP = 0.01f; // The world's near plane would cut arms that reach past the eye

        bool Enabled = false;
        glm::mat4 View { 1.0f };
        glm::mat4 Projection { 1.0f };
    };

    // Easing curves of camera blends, dolly moves and dialogue cuts, the shapes of Lua's Math.Easing. Saved as an int: append only
    enum class CameraEasing : int
    {
        LINEAR = 0,
        SINE_IN_OUT,
        QUAD_IN_OUT,
        CUBIC_IN_OUT,
        CUBIC_IN,
        CUBIC_OUT,
        EXPO_OUT,
        COUNT
    };

    namespace CameraMath
    {
        float ApplyEasing(CameraEasing easing, float t); // t is clamped to [0, 1]
        CameraEasing ToEasing(int value);                // Out of range values (a hand edited scene, Lua) fall back to SINE_IN_OUT

        // The pose of a world matrix (scale dropped) with the camera's lens
        CameraPose MakePose(const glm::mat4& world, const RuntimeCamera& camera);
        // Writes the pose's lens into 'camera' (only what differs: each setter rebuilds the projection)
        void ApplyPerspectiveFOVAndOrthoSize(RuntimeCamera& camera, const CameraPose& pose);
        // Rotation of a world matrix, scale removed
        glm::quat ExtractRotation(const glm::mat4& world);

        // Critically damped spring toward 'target' (Unity's SmoothDamp): 'velocity' is the caller's state, smoothTime 0 snaps
        float SmoothDamp(float current, float target, float& velocity, float smoothTime, float deltaTime);
        glm::vec3 SmoothDamp(const glm::vec3& current, const glm::vec3& target, glm::vec3& velocity, float smoothTime, float deltaTime);
        float SmoothDampAngle(float current, float target, float& velocity, float smoothTime, float deltaTime); // Degrees, the shortest way round

        // Camera rotation looking along 'direction' (the engine's forward is -Z), world up unless the direction is vertical
        glm::quat LookRotation(const glm::vec3& direction);
    } // namespace CameraMath

    // Live blend of a CameraComponent into its own pose (Lua Camera.Blend, zones, dialogue cuts). Starts from a frozen pose (what was on
    // screen when the blend began) and eases into the camera's live pose, so a moving camera (a follow rig) is caught up with. A copy starts empty
    class CameraBlend
    {
    public:
        CameraBlend() = default;
        ~CameraBlend() = default;
        CameraBlend(const CameraBlend&) {}
        CameraBlend& operator=(const CameraBlend& other)
        {
            if(this != &other)
                *this = CameraBlend();
            return *this;
        }
        CameraBlend(CameraBlend&&) noexcept = default;
        CameraBlend& operator=(CameraBlend&&) noexcept = default;

        void Start(const CameraPose& from, float duration, CameraEasing easing);
        void Cancel() { mActive = false; }
        void Update(float deltaTime);

        bool IsActive() const { return mActive; }
        // 'target' (the camera's own pose) with the blend applied
        CameraPose Apply(const CameraPose& target) const;

    private:
        CameraPose mFrom;
        float mDuration = 0.0f;
        float mTime = 0.0f;
        CameraEasing mEasing = CameraEasing::SINE_IN_OUT;
        bool mActive = false;
    };

} // namespace Surge
