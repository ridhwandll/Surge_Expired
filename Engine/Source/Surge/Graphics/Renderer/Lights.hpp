// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Defines.hpp"
#include <glm/glm.hpp>

namespace Surge
{
    struct Light
    {
        glm::vec4 PositionType; // 16 bytes -> xyz = pos or dir, w = type (0 = dir, 1 = point)
        glm::vec3 Color;        // 12 bytes -> rgb=color
        float Intensity;        // 4 bytes -> light intensity
        float Radius;           // 4 bytes  -> point light falloff
        float Falloff;          // 4 bytes  -> point light falloff curve

        glm::vec2 _pad0;
    };
    static_assert(sizeof(Light) % 16 == 0, "Size of 'Light' struct must be 16 bytes aligned!");

    struct LightUBOData
    {
        // GI PARAMETERS // TODO: Remove from here
        glm::vec3 SkyAmbient;
        float EnvironmentIntensity = 0.0f;   // Scales the reflections from the environment map
        glm::vec3 HorizonAmbient;
        float EnvironmentMaxLod = -1.0f;     // Environment map mip of roughness 1, < 0 = no map: the ambient colors' gradient reflects
        glm::vec3 GroundAmbient;
        float DiffuseFromEnvironment = -1.0f; // >= 0: the irradiance map lights the diffuse, scaled by it. < 0: the ambient colors

        Light Lights[64] = {}; // GeometryPass::MAX_LIGHTS, a UBO: 3 KB, far below the 16 KB every device supports
    };
    static_assert(sizeof(LightUBOData) % 16 == 0, "Size of 'Lights' struct must be 16 bytes aligned!");

    enum class LightType : Uint
    {
        DIRECTIONAL = 0,
        POINT = 1
    };

    // Unit vector toward the sun of the Preetham sky (degrees), shared by the sky, the environment map and FollowSun lights
    inline glm::vec3 GetSunDirection(float elevationDegrees, float azimuthDegrees)
    {
        const float elevation = glm::radians(elevationDegrees);
        const float azimuth = glm::radians(azimuthDegrees);
        return { glm::cos(elevation) * glm::sin(azimuth), glm::sin(elevation), glm::cos(elevation) * glm::cos(azimuth) };
    }

} // namespace Surge
