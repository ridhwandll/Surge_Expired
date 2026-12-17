//SURGE:[Shader: Vertex]
#version 450
#extension GL_GOOGLE_include_directive : require
#include "Include/FullscreenVertex.glsli"

//SURGE:[Shader: Fragment]
#version 450
#extension GL_GOOGLE_include_directive : require

// SkyLut 2/3: the light that bounced around the atmosphere at least twice, at a height (v) for a sun angle (u). Hillaire's trick: bounce
// n is bounce n - 1 times the same factor, so the endless sum is a geometric series. Baked again only when the haze changes

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform sampler2D uTransmittance;

layout(push_constant) uniform PC
{
    float Haze;
} pc;

#include "Include/SkyAtmosphere.glsli"

const int DIRECTIONS = 64;
const int STEPS = 20;
const float GROUND_ALBEDO = 0.3;
const float ISOTROPIC_PHASE = 1.0 / (4.0 * SKY_PI);

void main()
{
    float cosSun = inUV.x * 2.0 - 1.0;
    float radius = clamp(mix(PLANET_RADIUS, ATMOSPHERE_RADIUS, inUV.y), PLANET_RADIUS + 0.01, ATMOSPHERE_RADIUS - 0.01);
    vec3 origin = vec3(0.0, radius, 0.0);
    vec3 sunDir = vec3(sqrt(max(1.0 - cosSun * cosSun, 0.0)), cosSun, 0.0);

    vec3 secondOrder = vec3(0.0);
    vec3 transfer = vec3(0.0);
    for (int d = 0; d < DIRECTIONS; d++)
    {
        // Fibonacci sphere
        float y = 1.0 - (2.0 * float(d) + 1.0) / float(DIRECTIONS);
        float ring = sqrt(max(1.0 - y * y, 0.0));
        float phi = 2.39996323 * float(d);
        vec3 dir = vec3(cos(phi) * ring, y, sin(phi) * ring);

        float groundDist = dir.y < 0.0 ? RaySphere(origin, dir, PLANET_RADIUS) : -1.0;
        float dist = groundDist > 0.0 ? groundDist : RaySphere(origin, dir, ATMOSPHERE_RADIUS);
        float stepSize = dist / float(STEPS);

        vec3 throughput = vec3(1.0);
        for (int i = 0; i < STEPS; i++)
        {
            vec3 position = origin + dir * stepSize * (float(i) + 0.5);
            float sampleRadius = length(position);
            Medium medium = SampleMedium(sampleRadius, pc.Haze);
            vec3 scattering = medium.Rayleigh + medium.Mie;
            vec3 stepTransmittance = exp(-medium.Extinction * stepSize);
            vec3 integral = scattering * (1.0 - stepTransmittance) / medium.Extinction;

            secondOrder += throughput * integral * SunTransmittance(uTransmittance, position, sampleRadius, sunDir) * ISOTROPIC_PHASE;
            transfer += throughput * integral;
            throughput *= stepTransmittance;
        }

        if (groundDist > 0.0)
        {
            vec3 position = origin + dir * groundDist;
            float NdotL = max(dot(position, sunDir) / PLANET_RADIUS, 0.0);
            secondOrder += throughput * SunTransmittance(uTransmittance, position, PLANET_RADIUS, sunDir) * NdotL * GROUND_ALBEDO / SKY_PI;
        }
    }

    secondOrder /= float(DIRECTIONS);
    transfer /= float(DIRECTIONS);
    outColor = vec4(secondOrder / (1.0 - transfer), 1.0);
}
