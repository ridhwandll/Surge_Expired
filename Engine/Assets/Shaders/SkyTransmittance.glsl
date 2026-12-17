//SURGE:[Shader: Vertex]
#version 450
#extension GL_GOOGLE_include_directive : require
#include "Include/FullscreenVertex.glsli"

//SURGE:[Shader: Fragment]
#version 450
#extension GL_GOOGLE_include_directive : require

// SkyLut 1/3: light left after crossing the atmosphere from a height (v) toward an angle (u). Baked again only when the haze changes

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

layout(push_constant) uniform PC
{
    float Haze;
} pc;

#include "Include/SkyAtmosphere.glsli"

const int STEPS = 40;

void main()
{
    // Inverse of TransmittanceUV
    float horizon = sqrt(ATMOSPHERE_RADIUS * ATMOSPHERE_RADIUS - PLANET_RADIUS * PLANET_RADIUS);
    float rho = horizon * inUV.y;
    float radius = sqrt(rho * rho + PLANET_RADIUS * PLANET_RADIUS);
    float minDist = ATMOSPHERE_RADIUS - radius;
    float dist = minDist + inUV.x * (rho + horizon - minDist);
    float cosZenith = dist <= 0.0 ? 1.0 : clamp((horizon * horizon - rho * rho - dist * dist) / (2.0 * radius * dist), -1.0, 1.0);

    vec3 position = vec3(0.0, radius, 0.0);
    vec3 dir = vec3(sqrt(max(1.0 - cosZenith * cosZenith, 0.0)), cosZenith, 0.0);
    float stepSize = dist / float(STEPS);

    vec3 opticalDepth = vec3(0.0);
    for (int i = 0; i < STEPS; i++)
        opticalDepth += SampleMedium(length(position + dir * stepSize * (float(i) + 0.5)), pc.Haze).Extinction * stepSize;
    outColor = vec4(exp(-opticalDepth), 1.0);
}
