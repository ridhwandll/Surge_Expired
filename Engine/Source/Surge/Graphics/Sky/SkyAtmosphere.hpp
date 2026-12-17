// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Defines.hpp"
#include <glm/glm.hpp>

namespace Surge
{
    struct Environnment;

    // CPU side of the sky, pure functions of the environment: everything the GPU bakes (SkyLut), the sky pass, the environment map and the
    // scene's lights need to agree on (where the sun and the moon are, how bright and which color). A handful of exps per call, once a frame
    namespace Sky
    {
        struct Medium // Air at an altitude, per kilometer. Twin of Include/SkyAtmosphere.glsli
        {
            glm::vec3 Rayleigh;
            float Mie;
            glm::vec3 Extinction;
        };

        struct ViewParams // Push constants of SkyView.glsl, hashed by EnvironmentMap: no hidden padding
        {
            glm::vec3 SunDirection = { 0.0f, 1.0f, 0.0f };
            float Haze = 1.0f;
            glm::vec3 SunIlluminance = { 0.0f, 0.0f, 0.0f };
            float _pad0 = 0.0f;
            glm::vec3 MoonDirection = { 0.0f, -1.0f, 0.0f };
            float _pad1 = 0.0f;
            glm::vec3 MoonIlluminance = { 0.0f, 0.0f, 0.0f };
            float _pad2 = 0.0f;
            glm::vec3 NightGlow = { 0.0f, 0.0f, 0.0f };
            float _pad3 = 0.0f;

            bool operator==(const ViewParams&) const = default;
        };
        static_assert(sizeof(ViewParams) == 80, "'ViewParams' is mirrored by SkyView.glsl's push constants");

        struct KeyLight // What a FollowSun directional light shines with
        {
            glm::vec3 Direction; // Toward the sun, or the moon at night
            glm::vec3 Color;     // Multiplies the light's own
        };

        struct CloudLayer
        {
            glm::vec3 LightDirection;
            float Coverage;
            glm::vec3 LightColor; // Radiance of a lit cloud, Exposure included
            float Density;
            glm::vec2 Wind;       // UV offset
            float Scale;          // UV per unit of the layer plane
        };

        struct Horizon // Radiance of the air at the end of the world, without Exposure
        {
            glm::vec3 Color = { 0.0f, 0.0f, 0.0f };   // Away from the sun
            glm::vec3 SunGlow = { 0.0f, 0.0f, 0.0f }; // How much brighter it is under the sun
        };

        struct FogParams // Tail of FrameUBO, see Include/FrameUBO.glsli
        {
            glm::vec4 Color = { 0.0f, 0.0f, 0.0f, 0.0f }; // w 0: no fog
            glm::vec4 Glow = { 0.0f, 0.0f, 0.0f, 0.0f };
            glm::vec4 Sun = { 0.0f, 1.0f, 0.0f, 0.0f };
            float HeightFalloff = 0.0f;
        };

        float GetHazeFromTurbidity(float turbidity); // Scenes saved with Preetham's Turbidity (2 = a clear day = Haze 1)
        Medium SampleMedium(float altitudeKm, float haze);
        // Light left after crossing the atmosphere from an altitude. Ignores the planet: a ray below the horizon reads like the horizon
        glm::vec3 GetTransmittance(float altitudeKm, float cosZenith, float haze);

        float GetNight(const glm::vec3& sunDirection); // 0 = day, 1 = night, a smooth twilight in between
        ViewParams GetViewParams(const Environnment& env);
        // A baked sky that close to the wanted one is kept: the sun and the moon within 0.1 degree (a tenth of a sky LUT texel), light within
        // 0.5%. A slow day cycle then re-bakes the sky (and rebuilds the environment map) every few frames instead of every frame
        bool IsSameBake(const ViewParams& baked, const ViewParams& wanted);
        // The sky's color in a direction at or above the horizon, without Exposure, disks, stars or clouds: SkyView.glsl on the CPU, with a guess
        // for the multiple scattering instead of a LUT. 20 march steps, for a few directions now and then (the light baker, the fog)
        glm::vec3 GetRadiance(const ViewParams& params, const glm::vec3& direction);
        Horizon GetHorizon(const ViewParams& params);
        FogParams GetFog(const Environnment& env, const Horizon& horizon, const glm::vec3& cameraPosition);

        KeyLight GetKeyLight(const Environnment& env);
        CloudLayer GetCloudLayer(const Environnment& env);
        glm::vec3 GetSunDiskColor(const Environnment& env);  // Black once the sun is down
        glm::vec3 GetMoonDiskColor(const Environnment& env); // Black by day
        float GetStarBrightness(const Environnment& env);    // 0 by day
        glm::vec3 GetGroundColor(const Environnment& env);   // GroundAmbient, dimmed at night so the ground doesn't glow

    } // namespace Sky
} // namespace Surge
