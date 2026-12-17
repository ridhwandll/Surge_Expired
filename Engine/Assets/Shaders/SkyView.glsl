//SURGE:[Shader: Vertex]
#version 450
#extension GL_GOOGLE_include_directive : require
#include "Include/FullscreenVertex.glsli"

//SURGE:[Shader: Fragment]
#version 450
#extension GL_GOOGLE_include_directive : require

// SkyLut 3/3: the sky in every direction (Include/SkyViewLut.glsli's layout), Hillaire 2020 (Unreal's Sky Atmosphere). Baked again only when
// the sun, the moon or the haze moved past Sky::IsSameBake's tolerance: the sky pass pays one fetch per pixel

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform sampler2D uTransmittance;
layout(set = 0, binding = 1) uniform sampler2D uMultiScattering;

// Mirrors Sky::ViewParams (SkyAtmosphere.hpp)
layout(push_constant) uniform PC
{
    vec3 SunDirection; // Toward the sun
    float Haze;
    vec3 SunIlluminance; // 0 at night: skipped
    float _pad0;
    vec3 MoonDirection;
    float _pad1;
    vec3 MoonIlluminance; // 0 by day: skipped
    float _pad2;
    vec3 NightGlow; // Light of the moonless night sky
    float _pad3;
} pc;

#include "Include/SkyAtmosphere.glsli"
#include "Include/SkyViewLut.glsli"

const int STEPS = 30;
const float OBSERVER_RADIUS = PLANET_RADIUS + 0.2;
const float GROUND_ALBEDO = 0.3;

vec3 ScatteredLight(vec3 position, float radius, Medium medium, vec3 lightDir, float rayleighPhase, float miePhase)
{
    vec3 direct = SunTransmittance(uTransmittance, position, radius, lightDir) * (medium.Rayleigh * rayleighPhase + medium.Mie * miePhase);
    vec3 multiple = textureLod(uMultiScattering, MultiScatteringUV(radius, dot(position, lightDir) / radius), 0.0).rgb * (medium.Rayleigh + medium.Mie);
    return direct + multiple;
}

vec3 Atmosphere(vec3 dir)
{
    vec3 origin = vec3(0.0, OBSERVER_RADIUS, 0.0);
    float groundDist = dir.y < 0.0 ? RaySphere(origin, dir, PLANET_RADIUS) : -1.0;
    float dist = groundDist > 0.0 ? groundDist : RaySphere(origin, dir, ATMOSPHERE_RADIUS);

    float cosSun = dot(dir, pc.SunDirection);
    float cosMoon = dot(dir, pc.MoonDirection);
    float sunRayleigh = RayleighPhase(cosSun), sunMie = MiePhase(cosSun);
    float moonRayleigh = RayleighPhase(cosMoon), moonMie = MiePhase(cosMoon);
    bool hasSun = pc.SunIlluminance.g > 0.0;
    bool hasMoon = pc.MoonIlluminance.g > 0.0;

    vec3 radiance = vec3(0.0);
    vec3 throughput = vec3(1.0);
    float previous = 0.0;
    for (int i = 0; i < STEPS; i++)
    {
        // Short steps near the observer, where the air is dense
        float t = float(i + 1) / float(STEPS);
        float end = dist * t * t;
        float stepSize = end - previous;
        vec3 position = origin + dir * (previous + stepSize * 0.3);
        previous = end;

        float radius = length(position);
        Medium medium = SampleMedium(radius, pc.Haze);
        vec3 light = vec3(0.0);
        if (hasSun)
            light += pc.SunIlluminance * ScatteredLight(position, radius, medium, pc.SunDirection, sunRayleigh, sunMie);
        if (hasMoon)
            light += pc.MoonIlluminance * ScatteredLight(position, radius, medium, pc.MoonDirection, moonRayleigh, moonMie);

        vec3 stepTransmittance = exp(-medium.Extinction * stepSize);
        radiance += throughput * light * (1.0 - stepTransmittance) / medium.Extinction;
        throughput *= stepTransmittance;
    }

    if (groundDist > 0.0)
    {
        vec3 position = origin + dir * groundDist;
        vec3 up = position / PLANET_RADIUS;
        vec3 ground = pc.SunIlluminance * SunTransmittance(uTransmittance, position, PLANET_RADIUS, pc.SunDirection) * max(dot(up, pc.SunDirection), 0.0);
        ground += pc.MoonIlluminance * SunTransmittance(uTransmittance, position, PLANET_RADIUS, pc.MoonDirection) * max(dot(up, pc.MoonDirection), 0.0);
        radiance += throughput * ground * GROUND_ALBEDO / SKY_PI;
    }
    return radiance;
}

void main()
{
    vec3 dir = SkyViewDirection(inUV);
    vec3 color = Atmosphere(dir);

    // Airglow and starlight: a little brighter toward the horizon, through more air
    color += pc.NightGlow * (0.55 + 0.45 * exp(-abs(dir.y) * 4.0));
    outColor = vec4(max(color, vec3(0.0)), 1.0);
}
