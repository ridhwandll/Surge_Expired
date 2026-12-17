// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Surge/Graphics/Sky/SkyAtmosphere.hpp"
#include "Surge/Graphics/RenderGraph/FrameBlackboard.hpp"
#include <glm/gtc/constants.hpp>
#include <algorithm>
#include <array>
#include <cmath>

namespace Surge::Sky
{
    namespace
    {
        // Twin of Include/SkyAtmosphere.glsli
        constexpr float PLANET_RADIUS = 6360.0f;
        constexpr float ATMOSPHERE_RADIUS = 6460.0f;
        constexpr float MIE_SCATTERING = 0.003996f;
        constexpr float MIE_EXTINCTION = 0.008396f;
        const glm::vec3 RAYLEIGH_SCATTERING = { 0.005802f, 0.013558f, 0.0331f };
        const glm::vec3 OZONE_ABSORPTION = { 0.00065f, 0.001881f, 0.000085f };

        constexpr float SUN_ILLUMINANCE = 120.0f;    // Kilolux: the sky comes out in kcd/m2 (Exposure 0.02 fits a clear day)
        constexpr float MOON_ILLUMINANCE = 12.0f;    // (Rid) A real full moon is 400 000 times weaker than the sun, nobody could see the game
        constexpr float MOON_KEY_LIGHT = 0.06f;      // Moonlight on objects, fraction of the sun light's intensity
        const glm::vec3 MOON_TINT = { 0.5f, 0.72f, 1.0f };    // Night vision is blind to red, movies light nights blue
        const glm::vec3 NIGHT_GLOW = { 0.22f, 0.45f, 1.0f };
        constexpr float GROUND_ALTITUDE = 0.2f;      // Kilometers
        constexpr float CLOUD_ALTITUDE = 3.0f;       // High enough to catch the sun a few minutes before sunrise
        constexpr float CLOUD_BRIGHTNESS = 1.4f;
        constexpr float CLOUD_UV_SCALE = 0.22f;
        constexpr float CLOUD_UV_SPEED = 0.004f;     // Per second at CloudSpeed 1
        constexpr float HORIZON_COS = -0.008f;       // Lowest sun the disk and the lights take their color from
        constexpr float MIN_HAZE = 0.2f;             // Some aerosols are always there: no Mie glow around the sun without them

        // Share of the sun's disk above the planet's shadow line, seen from an altitude
        float GetPlanetShadow(float altitudeKm, float cosZenith)
        {
            const float sinHorizon = PLANET_RADIUS / (PLANET_RADIUS + altitudeKm);
            const float cosHorizon = -std::sqrt(std::max(1.0f - sinHorizon * sinHorizon, 0.0f));
            return glm::smoothstep(-0.0047f, 0.0047f, cosZenith - cosHorizon);
        }

        // Hue of the light that reached the ground, its brightest channel at 1
        glm::vec3 GetHue(const glm::vec3& transmittance, float saturation)
        {
            const float brightest = std::max({ transmittance.r, transmittance.g, transmittance.b, 1e-4f });
            return glm::pow(transmittance / brightest, glm::vec3(saturation));
        }

        // Our eyes open up as the sun sets. There is no auto exposure, so the sky's own brightness follows instead: without it a sunrise
        // is dim and the minutes before it (the best ones) are black
        float GetEyeAdaptation(const glm::vec3& sunDirection)
        {
            return 1.0f + 0.8f * (1.0f - glm::smoothstep(0.0f, 0.35f, sunDirection.y)) + 16.0f * (1.0f - glm::smoothstep(-0.14f, 0.0f, sunDirection.y));
        }

    } // namespace

    float GetHazeFromTurbidity(float turbidity)
    {
        return std::max(turbidity - 1.0f, 0.2f);
    }

    Medium SampleMedium(float altitudeKm, float haze)
    {
        const float altitude = std::max(altitudeKm, 0.0f);
        const float mieDensity = std::exp(-altitude / 1.2f) * haze;
        const float ozoneDensity = std::max(0.0f, 1.0f - std::abs(altitude - 25.0f) / 15.0f);

        Medium medium;
        medium.Rayleigh = RAYLEIGH_SCATTERING * std::exp(-altitude / 8.0f);
        medium.Mie = MIE_SCATTERING * mieDensity;
        medium.Extinction = medium.Rayleigh + glm::vec3(MIE_EXTINCTION * mieDensity) + OZONE_ABSORPTION * ozoneDensity;
        return medium;
    }

    glm::vec3 GetTransmittance(float altitudeKm, float cosZenith, float haze)
    {
        SG_ASSERT(altitudeKm >= 0.0f && altitudeKm <= ATMOSPHERE_RADIUS - PLANET_RADIUS, "[Sky] GetTransmittance: the altitude is outside of the atmosphere");
        constexpr int STEPS = 16;
        const float radius = PLANET_RADIUS + altitudeKm;
        const float distance = -radius * cosZenith + std::sqrt(std::max(radius * radius * (cosZenith * cosZenith - 1.0f) + ATMOSPHERE_RADIUS * ATMOSPHERE_RADIUS, 0.0f));

        glm::vec3 opticalDepth(0.0f);
        float previous = 0.0f;
        for(int i = 0; i < STEPS; i++)
        {
            // Short steps first, where the air is dense
            const float t = static_cast<float>(i + 1) / static_cast<float>(STEPS);
            const float end = distance * t * t;
            const float sample = (previous + end) * 0.5f;
            const float sampleRadius = std::sqrt(radius * radius + sample * sample + 2.0f * radius * sample * cosZenith);
            opticalDepth += SampleMedium(sampleRadius - PLANET_RADIUS, haze).Extinction * (end - previous);
            previous = end;
        }
        return glm::exp(-opticalDepth);
    }

    float GetNight(const glm::vec3& sunDirection)
    {
        return 1.0f - glm::smoothstep(-0.15f, 0.05f, sunDirection.y);
    }

    ViewParams GetViewParams(const Environnment& env)
    {
        ViewParams params;
        params.SunDirection = env.GetSunDirection();
        params.Haze = std::max(env.Haze, MIN_HAZE);
        params.MoonDirection = env.GetMoonDirection();

        // A light the shader sees as 0 is skipped: one light to integrate by day, one deep in the night, both only in the twilight
        const float night = GetNight(params.SunDirection);
        if(params.SunDirection.y > -0.34f) // ~20 degrees under the horizon: astronomical night
            params.SunIlluminance = glm::vec3(SUN_ILLUMINANCE * GetEyeAdaptation(params.SunDirection));
        if(params.MoonDirection.y > -0.1f)
            params.MoonIlluminance = MOON_TINT * (MOON_ILLUMINANCE * std::max(env.MoonIntensity, 0.0f) * night);
        params.NightGlow = NIGHT_GLOW * night;
        return params;
    }

    bool IsSameBake(const ViewParams& baked, const ViewParams& wanted)
    {
        constexpr float MAX_ANGLE = 0.00174533f; // 0.1 degree in radians: about the distance between two unit vectors that far apart
        constexpr float MAX_ANGLE_SQUARED = MAX_ANGLE * MAX_ANGLE;
        constexpr float MAX_LIGHT_CHANGE = 0.005f;

        const auto closeLight = [](const glm::vec3& a, const glm::vec3& b)
        {
            // Relative, so a light turning on or off (0 <-> anything) always re-bakes
            const glm::vec3 difference = glm::abs(a - b);
            return std::max({ difference.r, difference.g, difference.b }) <= MAX_LIGHT_CHANGE * std::max({ a.r, a.g, a.b, b.r, b.g, b.b });
        };
        const auto closeDirection = [](const glm::vec3& a, const glm::vec3& b)
        {
            const glm::vec3 difference = a - b;
            return glm::dot(difference, difference) <= MAX_ANGLE_SQUARED;
        };

        return baked.Haze == wanted.Haze && closeDirection(baked.SunDirection, wanted.SunDirection) && closeDirection(baked.MoonDirection, wanted.MoonDirection) &&
               closeLight(baked.SunIlluminance, wanted.SunIlluminance) && closeLight(baked.MoonIlluminance, wanted.MoonIlluminance) &&
               closeLight(baked.NightGlow, wanted.NightGlow);
    }

    glm::vec3 GetRadiance(const ViewParams& params, const glm::vec3& direction)
    {
        constexpr float ATMOSPHERE_HEIGHT = ATMOSPHERE_RADIUS - PLANET_RADIUS;
        constexpr float OBSERVER_RADIUS = PLANET_RADIUS + GROUND_ALTITUDE;
        constexpr int STEPS = 20;
        constexpr float MIE_G = 0.8f;
        constexpr float MULTIPLE_SCATTERING = 0.35f; // Extra in-scattered light, as a fraction of an isotropic single bounce
        constexpr float PI = 3.14159265f;

        const auto rayleighPhase = [](float c) { return 3.0f / (16.0f * PI) * (1.0f + c * c); };
        const auto miePhase = [](float c)
        {
            constexpr float G2 = MIE_G * MIE_G;
            return 3.0f / (8.0f * PI) * (1.0f - G2) * (1.0f + c * c) / ((2.0f + G2) * std::pow(1.0f + G2 - 2.0f * MIE_G * c, 1.5f));
        };

        const float b = OBSERVER_RADIUS * direction.y;
        const float distance = -b + std::sqrt(b * b - OBSERVER_RADIUS * OBSERVER_RADIUS + ATMOSPHERE_RADIUS * ATMOSPHERE_RADIUS);
        glm::vec3 radiance(0.0f), throughput(1.0f);
        float previous = 0.0f;
        for(int i = 0; i < STEPS; i++)
        {
            const float t = static_cast<float>(i + 1) / static_cast<float>(STEPS);
            const float end = distance * t * t;
            const float stepSize = end - previous;
            const glm::vec3 position = glm::vec3(0.0f, OBSERVER_RADIUS, 0.0f) + direction * (previous + stepSize * 0.5f);
            previous = end;

            const float radius = glm::length(position);
            const float altitude = glm::clamp(radius - PLANET_RADIUS, 0.0f, ATMOSPHERE_HEIGHT);
            const Medium medium = SampleMedium(altitude, params.Haze);
            const auto scatter = [&](const glm::vec3& lightDirection, const glm::vec3& illuminance)
            {
                const float cosZenith = glm::dot(position, lightDirection) / radius;
                const float sinHorizon = PLANET_RADIUS / (PLANET_RADIUS + altitude);
                if(cosZenith < -std::sqrt(std::max(1.0f - sinHorizon * sinHorizon, 0.0f)))
                    return glm::vec3(0.0f); // In the planet's shadow
                const float c = glm::dot(direction, lightDirection);
                const glm::vec3 direct = medium.Rayleigh * rayleighPhase(c) + glm::vec3(medium.Mie * miePhase(c));
                const glm::vec3 multiple = (medium.Rayleigh + medium.Mie) * (MULTIPLE_SCATTERING / (4.0f * PI));
                return illuminance * GetTransmittance(altitude, cosZenith, params.Haze) * (direct + multiple);
            };

            glm::vec3 light(0.0f);
            if(params.SunIlluminance.g > 0.0f)
                light += scatter(params.SunDirection, params.SunIlluminance);
            if(params.MoonIlluminance.g > 0.0f)
                light += scatter(params.MoonDirection, params.MoonIlluminance);

            const glm::vec3 stepTransmittance = glm::exp(-medium.Extinction * stepSize);
            radiance += throughput * light * (1.0f - stepTransmittance) / glm::max(medium.Extinction, glm::vec3(1e-9f));
            throughput *= stepTransmittance;
        }
        return radiance + params.NightGlow * (0.55f + 0.45f * std::exp(-direction.y * 4.0f));
    }

    Horizon GetHorizon(const ViewParams& params)
    {
        // Haze scatters the light of the whole lower sky: the last degrees above the horizon alone are too dim, and olive while the sun is low
        constexpr std::array<float, 3> HEIGHTS = { 0.05f, 0.15f, 0.35f }; // Sines of the elevation

        // Toward the sun's heading and at right angles to it, straight up a heading doesn't matter
        const glm::vec2 heading = glm::vec2(params.SunDirection.x, params.SunDirection.z);
        const float length = glm::length(heading);
        const glm::vec2 toSun = length > 1e-4f ? heading / length : glm::vec2(0.0f, 1.0f);

        glm::vec3 side(0.0f), underSun(0.0f);
        for(const float height : HEIGHTS)
        {
            const float flat = std::sqrt(1.0f - height * height);
            side += GetRadiance(params, { -toSun.y * flat, height, toSun.x * flat });
            underSun += GetRadiance(params, { toSun.x * flat, height, toSun.y * flat });
        }
        constexpr float WEIGHT = 1.0f / static_cast<float>(HEIGHTS.size());
        return { side * WEIGHT, glm::max(underSun - side, glm::vec3(0.0f)) * WEIGHT };
    }

    FogParams GetFog(const Environnment& env, const Horizon& horizon, const glm::vec3& cameraPosition)
    {
        FogParams fog;
        if(!env.HasFog())
            return fog;

        const glm::vec3 sunDirection = env.GetSunDirection();
        glm::vec3 color = env.FogColor;
        glm::vec3 glow = color * (1.0f - GetNight(sunDirection));
        if(env.FogColorFromSky)
        {
            const float exposure = std::max(env.Exposure, 0.0f);
            color = env.ShowSky ? horizon.Color * exposure : env.HorizonAmbient;
            glow = env.ShowSky ? horizon.SunGlow * exposure : glm::vec3(0.0f);
        }

        // Exponential in the height: the shader starts from the density around the camera. Clamped, deep below FogHeight it would overflow
        const float falloff = std::max(env.FogHeightFalloff, 0.0f);
        const float density = env.FogDensity * std::exp(glm::clamp(falloff * (env.FogHeight - cameraPosition.y), -60.0f, 20.0f));
        fog.Color = glm::vec4(color, glm::clamp(env.FogMaxOpacity, 0.0f, 1.0f));
        fog.Glow = glm::vec4(glow * std::max(env.FogSunGlow, 0.0f), density);
        fog.Sun = glm::vec4(sunDirection, std::max(env.FogStart, 0.0f));
        fog.HeightFalloff = falloff;
        return fog;
    }

    KeyLight GetKeyLight(const Environnment& env)
    {
        const glm::vec3 sunDirection = env.GetSunDirection();
        if(!env.SunLightFromSky)
            return { sunDirection, glm::vec3(1.0f) };

        const float haze = std::max(env.Haze, MIN_HAZE);
        const float sunHeight = std::max(sunDirection.y, HORIZON_COS);
        const glm::vec3 sun = glm::pow(GetTransmittance(GROUND_ALTITUDE, sunHeight, haze), glm::vec3(0.7f)) * GetPlanetShadow(GROUND_ALTITUDE, sunDirection.y);

        const glm::vec3 moonDirection = env.GetMoonDirection();
        const float moonHeight = std::max(moonDirection.y, HORIZON_COS);
        const glm::vec3 moon = MOON_TINT * glm::pow(GetTransmittance(GROUND_ALTITUDE, moonHeight, haze), glm::vec3(0.4f)) *
                               (MOON_KEY_LIGHT * std::max(env.MoonIntensity, 0.0f) * GetNight(sunDirection) * GetPlanetShadow(GROUND_ALTITUDE, moonDirection.y));

        // One directional light (one shadow map): the brighter of the two, they swap while both are next to nothing
        const glm::vec3 luma = { 0.2126f, 0.7152f, 0.0722f };
        return glm::dot(sun, luma) >= glm::dot(moon, luma) ? KeyLight { sunDirection, sun } : KeyLight { moonDirection, moon };
    }

    CloudLayer GetCloudLayer(const Environnment& env)
    {
        const glm::vec3 sunDirection = env.GetSunDirection();
        const glm::vec3 moonDirection = env.GetMoonDirection();
        const float haze = std::max(env.Haze, MIN_HAZE);
        const float brightness = CLOUD_BRIGHTNESS * glm::one_over_pi<float>() * std::max(env.Exposure, 0.0f);

        const float sunShadow = GetPlanetShadow(CLOUD_ALTITUDE, sunDirection.y);
        const glm::vec3 sun = sunShadow > 0.0f ? GetTransmittance(CLOUD_ALTITUDE, sunDirection.y, haze) * (sunShadow * SUN_ILLUMINANCE * GetEyeAdaptation(sunDirection) * brightness) : glm::vec3(0.0f);
        const float moonShadow = GetPlanetShadow(CLOUD_ALTITUDE, moonDirection.y);
        const glm::vec3 moon = moonShadow > 0.0f ? MOON_TINT * GetTransmittance(CLOUD_ALTITUDE, moonDirection.y, haze) *
                                                   (moonShadow * MOON_ILLUMINANCE * std::max(env.MoonIntensity, 0.0f) * GetNight(sunDirection) * brightness) : glm::vec3(0.0f);

        const bool bySun = sun.r + sun.g + sun.b >= moon.r + moon.g + moon.b;
        const float windAngle = glm::radians(env.CloudDirection);
        const float windDistance = env.Time * env.CloudSpeed * CLOUD_UV_SPEED;

        CloudLayer layer;
        layer.LightDirection = bySun ? sunDirection : moonDirection;
        layer.Coverage = glm::clamp(env.CloudCoverage, 0.0f, 1.0f);
        layer.LightColor = bySun ? sun : moon;
        layer.Density = std::max(env.CloudDensity, 0.0f);
        layer.Wind = glm::fract(glm::vec2(std::sin(windAngle), std::cos(windAngle)) * -windDistance); // The noise tiles: the offset wraps unseen
        layer.Scale = CLOUD_UV_SCALE / std::max(env.CloudSize, 0.1f);
        return layer;
    }

    glm::vec3 GetSunDiskColor(const Environnment& env)
    {
        const glm::vec3 direction = env.GetSunDirection();
        const float visible = glm::smoothstep(-0.06f, 0.012f, direction.y);
        return GetHue(GetTransmittance(GROUND_ALTITUDE, std::max(direction.y, HORIZON_COS), std::max(env.Haze, MIN_HAZE)), 0.55f) * (visible * env.SunIntensity);
    }

    glm::vec3 GetMoonDiskColor(const Environnment& env)
    {
        const glm::vec3 direction = env.GetMoonDirection();
        const float visible = GetNight(env.GetSunDirection()) * glm::smoothstep(-0.03f, 0.05f, direction.y);
        const glm::vec3 hue = GetHue(GetTransmittance(GROUND_ALTITUDE, std::max(direction.y, HORIZON_COS), std::max(env.Haze, MIN_HAZE)), 0.4f);
        return hue * glm::vec3(1.0f, 0.97f, 0.9f) * (1.4f * std::max(env.MoonIntensity, 0.0f) * visible);
    }

    float GetStarBrightness(const Environnment& env)
    {
        return std::max(env.StarIntensity, 0.0f) * (1.0f - glm::smoothstep(-0.2f, -0.02f, env.GetSunDirection().y));
    }

    glm::vec3 GetGroundColor(const Environnment& env)
    {
        return env.GroundAmbient * glm::mix(1.0f, 0.06f, GetNight(env.GetSunDirection()));
    }

} // namespace Surge::Sky
