// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Surge/Graphics/Camera/CameraFraming.hpp"
#include "Surge/Graphics/Camera/CameraTypes.hpp"
#include <algorithm>

namespace Surge::CameraFraming
{
    namespace
    {
        const glm::vec3 UP = { 0.0f, 1.0f, 0.0f };

        // Horizontal unit vector from 'from' to 'to', -Z when they stand on top of each other
        glm::vec3 HorizontalDirection(const glm::vec3& from, const glm::vec3& to)
        {
            glm::vec3 direction = to - from;
            direction.y = 0.0f;
            const float length = glm::length(direction);
            return length > 1e-4f ? direction / length : glm::vec3(0.0f, 0.0f, -1.0f);
        }
    } // namespace

    glm::vec3 GetLineSide(const glm::vec3& a, const glm::vec3& b, float side)
    {
        return glm::cross(HorizontalDirection(a, b), UP) * (side < 0.0f ? -1.0f : 1.0f);
    }

    void FrameDialogue(const glm::vec3& speakerFeet, const glm::vec3& listenerFeet, const glm::vec3& lineSide, const DialogueFramingDesc& desc,
                       glm::vec3& outPosition, glm::quat& outRotation)
    {
        const glm::vec3 speakerEyes = speakerFeet + UP * desc.EyeHeight;
        const glm::vec3 listenerEyes = listenerFeet + UP * desc.EyeHeight;
        const glm::vec3 towardSpeaker = HorizontalDirection(listenerEyes, speakerEyes);

        glm::vec3 lookAt = speakerEyes;
        switch(desc.Shot)
        {
            case DialogueShot::OVER_SHOULDER:
            {
                // Just behind and beside the listener's head, a touch higher: the listener's shoulder frames one side of the shot
                const float distance = desc.Distance > 0.0f ? desc.Distance : 0.8f;
                outPosition = listenerEyes - towardSpeaker * distance + lineSide * desc.ShoulderOffset + UP * 0.12f;
                break;
            }
            case DialogueShot::CLOSE_UP:
            {
                // In front of the speaker on the listener's side, slightly off the line: the speaker looks just past the lens
                const float distance = desc.Distance > 0.0f ? desc.Distance : 1.3f;
                outPosition = speakerEyes - towardSpeaker * distance + lineSide * 0.35f;
                break;
            }
            case DialogueShot::TWO_SHOT:
            {
                // Side on, far enough to hold both: the distance grows with how far apart they stand
                const glm::vec3 middle = (speakerEyes + listenerEyes) * 0.5f;
                const float separation = glm::length(glm::vec2(speakerEyes.x - listenerEyes.x, speakerEyes.z - listenerEyes.z));
                const float distance = desc.Distance > 0.0f ? desc.Distance : std::max(separation * 1.25f, 1.6f);
                outPosition = middle + lineSide * distance + UP * 0.1f;
                lookAt = middle - UP * 0.1f;
                break;
            }
            case DialogueShot::COUNT:
                SG_ASSERT_INTERNAL("[CameraFraming] Unknown dialogue shot (the Lua binding sanitizes it)");
                outPosition = listenerEyes;
                break;
        }

        outRotation = CameraMath::LookRotation(lookAt - outPosition);
    }

} // namespace Surge::CameraFraming
