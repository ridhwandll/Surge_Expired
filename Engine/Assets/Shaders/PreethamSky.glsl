//SURGE:[Shader: Fragment]
#version 450
#extension GL_GOOGLE_include_directive : require

layout(location = 0) in  vec2 inUV;
layout(location = 0) out vec4 outColor;

layout(binding = 0, set = 0) uniform FrameUBO
{
    mat4 View;
    mat4 ViewProjection;
    mat4 InverseViewProjection;
    vec3 CameraPos;
    float _pad;
} frame;

layout(push_constant) uniform PC
{
    vec3  SunDirection; // Normalized world direction TOWARDS sun
    float Turbidity;
    float Exposure;
    float SunIntensity;
    int EnableSunDisk;
} pc;

#include "Include/PreethamSky.glsli"

void main()
{
    vec4 clipPos = vec4(inUV * 2.0 - 1.0, 0.0, 1.0);
    vec4 worldPos = frame.InverseViewProjection * clipPos;

    float safeW = (abs(worldPos.w) < 0.00001) ? 0.00001 : worldPos.w;
    vec3 rayDir = normalize((worldPos.xyz / safeW) - frame.CameraPos);

    vec3 skyColor = CalculateSkyLuminanceRGB(pc.SunDirection, rayDir, pc.Turbidity) * pc.Exposure;

    if (pc.EnableSunDisk == 1)
    {
        float cosGamma = clamp(dot(rayDir, pc.SunDirection), -1.0, 1.0);
        float sunDisk  = smoothstep(0.9997, 0.9999, cosGamma);
        skyColor += vec3(1.0, 0.95, 0.8) * sunDisk * pc.SunIntensity;
    }

    outColor = vec4(skyColor, 1.0);
}

//SURGE:[Shader: Vertex]
#version 450
#extension GL_KHR_vulkan_glsl: enable

layout(location = 0) out vec2 outUV;

void main()
{
    outUV = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(outUV * 2.0 - 1.0, 1.0, 1.0); //z = 1.0 (Rid) This will change probably if we reverse Z, w = 1.0
}