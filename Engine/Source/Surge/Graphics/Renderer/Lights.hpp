// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Defines.hpp"
#include <glm/glm.hpp>

namespace Surge
{
    // Mirrored in Renderer3DCommon.glsli (std140, 64 bytes)
    struct Light
    {
        glm::vec4 PositionType;   // xyz = position (point, spot) or travel direction (directional), w = LightType
        glm::vec3 Color;
        float Intensity;
        float Radius;             // Point + spot: range, the light is 0 past it
        float Falloff;            // Point + spot: falloff curve exponent
        float ConeOffset = 1.0f;  // Spot: -cos(outer) * ConeScale. Point: 1 (scale 0), so the cone factor is 1 without a branch
        int ShadowIndex = -1;     // Slot in LocalShadowUBO (LocalShadowPass, Full PBR only), -1 = unshadowed
        glm::vec4 DirectionScale = { 0.0f, 0.0f, 1.0f, 0.0f }; // Spot: xyz = travel direction (unit), w = ConeScale = 1 / (cos(inner) - cos(outer))
    };
    static_assert(sizeof(Light) == 64, "'Light' is mirrored by Renderer3DCommon.glsli (std140)");

    struct LightUBOData
    {
        // GI PARAMETERS // TODO: Remove from here
        glm::vec3 SkyAmbient;
        float EnvironmentIntensity = 0.0f;   // Scales the reflections from the environment map
        glm::vec3 HorizonAmbient;
        float EnvironmentMaxLod = -1.0f;     // Environment map mip of roughness 1, < 0 = no map: the ambient colors' gradient reflects
        glm::vec3 GroundAmbient;
        float DiffuseFromEnvironment = -1.0f; // >= 0: the irradiance map lights the diffuse, scaled by it. < 0: the ambient colors

        Light Lights[64] = {}; // GeometryPass::MAX_LIGHTS, a UBO: 4 KB, far below the 16 KB every device supports
    };
    static_assert(sizeof(LightUBOData) % 16 == 0, "Size of 'Lights' struct must be 16 bytes aligned!");

    // (Rid) Clustered Forward+ (LightClusters, Full PBR set 2 binding 12): how a pixel finds its cluster. Mirrored in Renderer3DFragmentPBR.glsli (std140)
    struct ClusterUBO
    {
        glm::vec2 InvTileSize = { 1.0f, 1.0f }; // 1 / tile size in render target pixels
        float SliceScale = 0.0f;                // slice = log2(viewDepth) * SliceScale + SliceBias
        float SliceBias = 0.0f;
        glm::uvec4 Grid = { 1, 1, 1, 0 };       // xyz: tiles x, tiles y, depth slices. w: 1 = lights per cluster heat map
    };
    static_assert(sizeof(ClusterUBO) == 32, "'ClusterUBO' is mirrored by Renderer3DFragmentPBR.glsli (std140)");

    enum class LightType : Uint
    {
        DIRECTIONAL = 0,
        POINT = 1,
        SPOT = 2
    };

    // Filament's smooth cone: factor = saturate(dot(-L, direction) * scale + offset)^2, full inside the inner angle, 0 past the outer one
    // Angles are half angles in degrees, inner is kept a hair inside outer so the scale stays finite
    inline glm::vec2 ComputeSpotCone(float innerAngleDegrees, float outerAngleDegrees)
    {
        const float outer = glm::radians(glm::clamp(outerAngleDegrees, 0.5f, 89.0f));
        const float inner = glm::min(glm::radians(glm::max(innerAngleDegrees, 0.0f)), outer - 0.001f);
        const float cosOuter = glm::cos(outer);
        const float scale = 1.0f / glm::max(glm::cos(inner) - cosOuter, 1e-4f);
        return { scale, -cosOuter * scale };
    }

    // Smallest sphere around a point light, or around a spot light's cone (tighter than its range): culls it against frustums and casters
    inline glm::vec4 GetLightBoundingSphere(const Light& light)
    {
        const glm::vec3 apex = glm::vec3(light.PositionType);
        const float range = light.Radius;
        if(light.PositionType.w != static_cast<float>(LightType::SPOT) || light.DirectionScale.w <= 0.0f)
            return glm::vec4(apex, range);

        const glm::vec3 direction = glm::vec3(light.DirectionScale);
        const float cosAngle = glm::clamp(-light.ConeOffset / light.DirectionScale.w, 0.0f, 1.0f); // ConeOffset = -cos(outer) * scale
        if(cosAngle >= 0.70710678f) // Narrow cone (<= 45 degrees): the sphere through the apex and the cap's rim
        {
            const float radius = range / (2.0f * cosAngle);
            return glm::vec4(apex + direction * radius, radius);
        }
        return glm::vec4(apex + direction * (range * cosAngle), range * glm::sqrt(1.0f - cosAngle * cosAngle)); // Wide cone: the cap's circle
    }

    // Unit vector toward the sun of the Preetham sky (degrees), shared by the sky, the environment map and FollowSun lights
    inline glm::vec3 GetSunDirection(float elevationDegrees, float azimuthDegrees)
    {
        const float elevation = glm::radians(elevationDegrees);
        const float azimuth = glm::radians(azimuthDegrees);
        return { glm::cos(elevation) * glm::sin(azimuth), glm::sin(elevation), glm::cos(elevation) * glm::cos(azimuth) };
    }

} // namespace Surge
