// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Surge/Graphics/Camera/CameraTypes.hpp"
#include "Surge/Graphics/Camera/RuntimeCamera.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/constants.hpp>
#include <cmath>

namespace Surge
{
    glm::mat4 CameraPose::ToMatrix() const
    {
        return glm::translate(glm::mat4(1.0f), Position) * glm::mat4_cast(Rotation);
    }

    namespace CameraMath
    {
        float ApplyEasing(CameraEasing easing, float t)
        {
            t = glm::clamp(t, 0.0f, 1.0f);
            switch(easing)
            {
                case CameraEasing::LINEAR: return t;
                case CameraEasing::SINE_IN_OUT: return 0.5f - 0.5f * std::cos(t * glm::pi<float>());
                case CameraEasing::QUAD_IN_OUT: return t < 0.5f ? 2.0f * t * t : -1.0f + (4.0f - 2.0f * t) * t;
                case CameraEasing::CUBIC_IN_OUT:
                {
                    const float u = 2.0f - 2.0f * t;
                    return t < 0.5f ? 4.0f * t * t * t : 1.0f - u * u * u * 0.5f;
                }
                case CameraEasing::CUBIC_IN: return t * t * t;
                case CameraEasing::CUBIC_OUT:
                {
                    const float u = 1.0f - t;
                    return 1.0f - u * u * u;
                }
                case CameraEasing::EXPO_OUT: return t >= 1.0f ? 1.0f : 1.0f - std::exp2(-10.0f * t);
                case CameraEasing::COUNT: break;
            }
            SG_ASSERT_INTERNAL("[CameraMath] Unknown easing (ToEasing sanitizes saved/Lua values)");
            return t;
        }

        CameraEasing ToEasing(int value)
        {
            return value >= 0 && value < static_cast<int>(CameraEasing::COUNT) ? static_cast<CameraEasing>(value) : CameraEasing::SINE_IN_OUT;
        }

        glm::quat ExtractRotation(const glm::mat4& world)
        {
            glm::vec3 x(world[0]), y(world[1]), z(world[2]);

            const float lx = glm::length(x), ly = glm::length(y), lz = glm::length(z);

            if(lx < 1e-6f || ly < 1e-6f || lz < 1e-6f)
                return glm::quat(1.0f, 0.0f, 0.0f, 0.0f); // A zero scale has no orientation

            return glm::normalize(glm::quat_cast(glm::mat3(x / lx, y / ly, z / lz)));
        }

        CameraPose MakePose(const glm::mat4& world, const RuntimeCamera& camera)
        {
            CameraPose pose;
            pose.Position = glm::vec3(world[3]);
            pose.Rotation = ExtractRotation(world);
            pose.FieldOfView = camera.GetPerspectiveVerticalFOV();
            pose.OrthographicSize = camera.GetOrthographicSize();
            return pose;
        }

        void ApplyPerspectiveFOVAndOrthoSize(RuntimeCamera& camera, const CameraPose& pose)
        {
            if(camera.GetProjectionType() == RuntimeCamera::ProjectionType::Perspective)
            {
                if(camera.GetPerspectiveVerticalFOV() != pose.FieldOfView)
                    camera.SetPerspectiveVerticalFOV(pose.FieldOfView);
            }
            else if(camera.GetOrthographicSize() != pose.OrthographicSize)
                camera.SetOrthographicSize(pose.OrthographicSize);
        }

        float SmoothDamp(float current, float target, float& velocity, float smoothTime, float deltaTime)
        {
            if(smoothTime <= 0.0f)
            {
                velocity = 0.0f;
                return target;
            }
            if(deltaTime <= 0.0f)
                return current;

            // Unity's critically damped spring (Game Programming Gems 4, 1.10), same as Lua's Math.SmoothDamp
            const float omega = 2.0f / smoothTime;
            const float x = omega * deltaTime;
            const float decay = 1.0f / (1.0f + x + 0.48f * x * x + 0.235f * x * x * x);
            const float change = current - target;
            const float temp = (velocity + omega * change) * deltaTime;
            velocity = (velocity - omega * temp) * decay;
            float output = target + (change + temp) * decay;
            if((target - current > 0.0f) == (output > target)) // Overshot
            {
                output = target;
                velocity = 0.0f;
            }
            return output;
        }

        glm::vec3 SmoothDamp(const glm::vec3& current, const glm::vec3& target, glm::vec3& velocity, float smoothTime, float deltaTime)
        {
            return { SmoothDamp(current.x, target.x, velocity.x, smoothTime, deltaTime),
                     SmoothDamp(current.y, target.y, velocity.y, smoothTime, deltaTime),
                     SmoothDamp(current.z, target.z, velocity.z, smoothTime, deltaTime) };
        }

        float SmoothDampAngle(float current, float target, float& velocity, float smoothTime, float deltaTime)
        {
            // Target moved next to 'current' (-180..180 away): the spring never takes the long way round
            const float delta = std::remainder(target - current, 360.0f);
            const float result = SmoothDamp(current, current + delta, velocity, smoothTime, deltaTime);
            return std::remainder(result, 360.0f); // Kept in -180..180, a long session never grows it
        }

        glm::quat LookRotation(const glm::vec3& direction)
        {
            const float length = glm::length(direction);
            if(length < 1e-6f)
                return glm::quat(1.0f, 0.0f, 0.0f, 0.0f);

            const glm::vec3 forward = direction / length;
            const glm::vec3 up = std::abs(forward.y) > 0.999f ? glm::vec3(0.0f, 0.0f, -1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
            return glm::quatLookAt(forward, up);
        }
    } // namespace CameraMath

    void CameraBlend::Start(const CameraPose& from, float duration, CameraEasing easing)
    {
        SG_ASSERT(duration > 0.0f, "[CameraBlend] A blend needs a positive duration (0 is a cut, handled by the caller)");
        mFrom = from;
        mDuration = duration;
        mTime = 0.0f;
        mEasing = easing;
        mActive = true;
    }

    void CameraBlend::Update(float deltaTime)
    {
        if(!mActive)
            return;

        mTime += deltaTime;
        if(mTime >= mDuration)
            mActive = false;
    }

    CameraPose CameraBlend::Apply(const CameraPose& target) const
    {
        if(!mActive)
            return target;

        const float k = CameraMath::ApplyEasing(mEasing, mTime / mDuration);
        CameraPose pose;
        pose.Position = glm::mix(mFrom.Position, target.Position, k);
        pose.Rotation = glm::slerp(mFrom.Rotation, target.Rotation, k); // glm's slerp takes the short arc
        pose.FieldOfView = glm::mix(mFrom.FieldOfView, target.FieldOfView, k);
        pose.OrthographicSize = glm::mix(mFrom.OrthographicSize, target.OrthographicSize, k);
        return pose;
    }

} // namespace Surge
