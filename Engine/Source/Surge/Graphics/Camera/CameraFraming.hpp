// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Defines.hpp"
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

namespace Surge
{
    // Shots of Lua's Camera.FrameDialogue
    enum class DialogueShot : int
    {
        OVER_SHOULDER = 0, // Behind the listener's shoulder, looking at the speaker's face
        CLOSE_UP,          // The speaker alone, from the listener's side
        TWO_SHOT,          // Both, side on
        COUNT
    };

    struct DialogueFramingDesc
    {
        DialogueShot Shot = DialogueShot::OVER_SHOULDER;
        float Side = 1.0f;           // Which side of the line between the two the camera stays on (1 or -1): keep it for a whole conversation
        float EyeHeight = 1.6f;      // Eyes above each character's origin (feet)
        float Distance = 0.0f;       // From the framed face (two shot: from the pair's middle), 0 = the shot's default
        float ShoulderOffset = 0.45f; // OVER_SHOULDER: how far beside the listener's head
    };

    namespace CameraFraming
    {
        // Camera pose for a dialogue shot. 'lineSide' is the unit vector across the line of action toward the side the camera may use
        // (the caller derives it from the two characters in a fixed order, so reverse shots keep the 180 degree rule)
        void FrameDialogue(const glm::vec3& speakerFeet, const glm::vec3& listenerFeet, const glm::vec3& lineSide, const DialogueFramingDesc& desc, glm::vec3& outPosition, glm::quat& outRotation);

        // Unit vector across the line between 'a' and 'b' (horizontal), on side +1 or -1. Same result for (a, b) and (b, a) when the caller
        // orders them the same way every time (Scene::FrameDialogue orders by UUID)
        glm::vec3 GetLineSide(const glm::vec3& a, const glm::vec3& b, float side);

    } // namespace CameraFraming

} // namespace Surge
