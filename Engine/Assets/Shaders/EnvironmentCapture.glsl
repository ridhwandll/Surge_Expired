//SURGE:[Shader: Vertex]
#version 450

layout(location = 0) out vec2 outUV;

void main()
{
    outUV = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(outUV * 2.0 - 1.0, 0.0, 1.0);
}

//SURGE:[Shader: Fragment]
#version 450
#extension GL_GOOGLE_include_directive : require

// One face of the environment map's source cube (EnvironmentMap.cpp): the Preetham sky fading into the ground color below the horizon,
// or the ambient colors' gradient. No sun disk: the sun's highlight is the directional light's specular, a disk here would add it twice

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

// Mirrors EnvironmentMap.cpp's CapturePushConstants
layout(push_constant) uniform PC
{
    vec3 SunDirection; // Toward the sun
    float Turbidity;
    vec3 SkyAmbient;
    float Exposure;
    vec3 HorizonAmbient;
    int Face;
    vec3 GroundAmbient;
    int Mode; // 0 = sky, 1 = ambient colors
} pc;

#include "Include/PreethamSky.glsli"
#include "Include/CubeFace.glsli"

void main()
{
    vec3 dir = CubeFaceDirection(pc.Face, inUV);

    vec3 color;
    if (pc.Mode == 0)
    {
        // The model only repeats the horizon below it: blend that into the ground over the first ~11 degrees
        vec3 skyDir = dir.y > 0.0 ? dir : normalize(vec3(dir.x, 0.001, dir.z));
        vec3 sky = CalculateSkyLuminanceRGB(pc.SunDirection, skyDir, pc.Turbidity) * pc.Exposure;
        color = mix(sky, pc.GroundAmbient, smoothstep(0.0, 0.2, -dir.y));
    }
    else
    {
        // The hemisphere gradient Renderer3DFragment.glsli lights with when there is no environment map
        vec3 sky = mix(pc.HorizonAmbient, pc.SkyAmbient, max(dir.y, 0.0));
        color = mix(pc.GroundAmbient, sky, dir.y * 0.5 + 0.5);
    }

    outColor = vec4(max(color, vec3(0.0)), 1.0);
}
