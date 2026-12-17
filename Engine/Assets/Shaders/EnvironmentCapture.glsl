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

// One face of the environment map's source cube (EnvironmentMap.cpp): the sky (SkyLut's LUT) and its clouds fading into the
// ground color below the horizon, or the ambient colors' gradient. No sun disk: the sun's highlight is the directional light's specular,
// a disk here would add it twice

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform sampler2D uSkyView;
layout(set = 0, binding = 1) uniform sampler2D uNoise;

// Mirrors EnvironmentMap.cpp's CapturePushConstants
layout(push_constant) uniform PC
{
    vec3 CloudLightDirection;
    float CloudCoverage;
    vec3 SkyAmbient;
    float Exposure;
    vec3 HorizonAmbient;
    int Face;
    vec3 GroundAmbient;
    int Mode; // 0 = sky, 1 = ambient colors
    vec3 CloudColor;
    float CloudDensity;
    vec2 CloudWind;
    float CloudScale;
    int CloudSteps; // 0 = no clouds
} pc;

#include "Include/SkyViewLut.glsli"
#include "Include/Clouds.glsli"
#include "Include/CubeFace.glsli"

vec3 SkyRadiance(vec3 dir)
{
    return textureLod(uSkyView, SkyViewUV(dir), 0.0).rgb * pc.Exposure;
}

void main()
{
    vec3 dir = CubeFaceDirection(pc.Face, inUV);
    vec2 cloudUV = CloudUV(dir, pc.CloudScale);
    float cloudFootprint = max(length(dFdx(cloudUV)), length(dFdy(cloudUV)));

    vec3 color;
    if (pc.Mode == 0)
    {
        color = SkyRadiance(vec3(dir.x, max(dir.y, 0.001), dir.z));
        if (pc.CloudSteps > 0)
        {
            CloudParams params;
            params.LightDirection = pc.CloudLightDirection;
            params.Coverage = pc.CloudCoverage;
            params.LightColor = pc.CloudColor;
            params.Density = pc.CloudDensity;
            params.Wind = pc.CloudWind;
            params.Scale = pc.CloudScale;
            params.Steps = pc.CloudSteps;

            vec3 horizon = SkyRadiance(vec3(dir.x, max(dir.y * 0.4, 0.01), dir.z));
            vec4 clouds = Clouds(uNoise, dir, SkyRadiance(vec3(0.0, 1.0, 0.0)) * 1.4 + horizon * 0.35, horizon, cloudFootprint, params);
            color = color * (1.0 - clouds.a) + clouds.rgb;
        }
        // The sky stops at the horizon: blend it into the ground over the first ~11 degrees below
        color = mix(color, pc.GroundAmbient, smoothstep(0.0, 0.2, -dir.y));
    }
    else
    {
        // The hemisphere gradient Renderer3DFragment.glsli lights with when there is no environment map
        vec3 sky = mix(pc.HorizonAmbient, pc.SkyAmbient, max(dir.y, 0.0));
        color = mix(pc.GroundAmbient, sky, dir.y * 0.5 + 0.5);
    }

    outColor = vec4(max(color, vec3(0.0)), 1.0);
}
