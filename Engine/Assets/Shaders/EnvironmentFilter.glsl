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

// One face of one mip of the environment maps (EnvironmentMap.cpp), from the captured source cube and its mip chain:
//   Mode 0: GGX prefiltered specular, the mip's roughness (Karis' split sum, N = V = R)
//   Mode 1: cosine convolved diffuse, stored as the mean radiance (E / PI): the fragment shader multiplies it by the albedo
// Filtered importance sampling (GPU Gems 3, ch. 20): each sample reads the source mip whose texels match its solid angle, so a few dozen
// samples come out smooth. Runs only when the environment changes, not per frame

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform samplerCube uSource;

// Mirrors EnvironmentMap.cpp's FilterPushConstants
layout(push_constant) uniform PC
{
    int Face;
    int Mode;
    float Roughness;    // Perceptual, GGX alpha = Roughness^2 (Renderer3DFragment.glsli's convention)
    float SourceSize;   // Face size of the source's mip 0
    float SourceMaxLod;
    int SampleCount;
} pc;

#include "Include/CubeFace.glsli"

const float PI = 3.14159265359;

vec2 Hammersley(uint i, uint count)
{
    uint bits = i;
    bits = (bits << 16u) | (bits >> 16u);
    bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
    bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
    bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
    bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
    return vec2(float(i) / float(count), float(bits) * 2.3283064365386963e-10);
}

mat3 TangentBasis(vec3 N)
{
    vec3 up = abs(N.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    vec3 T = normalize(cross(up, N));
    return mat3(T, cross(N, T), N);
}

// Source mip whose texel covers the solid angle one sample of this pdf stands for
float SourceLod(float pdf, uint count)
{
    float texelSolidAngle = 4.0 * PI / (6.0 * pc.SourceSize * pc.SourceSize);
    float sampleSolidAngle = 1.0 / (float(count) * pdf + 0.0001);
    return clamp(0.5 * log2(sampleSolidAngle / texelSolidAngle) + 1.0, 0.0, pc.SourceMaxLod);
}

vec3 PrefilterSpecular(vec3 N)
{
    if (pc.Roughness <= 0.0)
        return textureLod(uSource, N, 0.0).rgb; // Mirror: mip 0 is the source

    float alpha = pc.Roughness * pc.Roughness;
    float alpha2 = alpha * alpha;
    mat3 basis = TangentBasis(N);
    uint count = uint(pc.SampleCount);

    vec3 sum = vec3(0.0);
    float weight = 0.0;
    for (uint i = 0u; i < count; i++)
    {
        vec2 xi = Hammersley(i, count);
        float phi = 2.0 * PI * xi.x;
        float cosTheta = sqrt((1.0 - xi.y) / (1.0 + (alpha2 - 1.0) * xi.y));
        float sinTheta = sqrt(1.0 - cosTheta * cosTheta);
        vec3 H = basis * vec3(cos(phi) * sinTheta, sin(phi) * sinTheta, cosTheta);
        vec3 L = 2.0 * dot(N, H) * H - N;
        float NdotL = dot(N, L);
        if (NdotL <= 0.0)
            continue;

        // pdf(L) = D(H) * NdotH / (4 * VdotH), V = N makes it D / 4
        float d = cosTheta * cosTheta * (alpha2 - 1.0) + 1.0;
        float pdf = alpha2 / (PI * d * d) * 0.25;
        sum += textureLod(uSource, L, SourceLod(pdf, count)).rgb * NdotL;
        weight += NdotL;
    }
    return sum / max(weight, 0.0001);
}

vec3 ConvolveDiffuse(vec3 N)
{
    mat3 basis = TangentBasis(N);
    uint count = uint(pc.SampleCount);

    // Cosine distributed samples: their plain mean is the cosine weighted mean radiance
    vec3 sum = vec3(0.0);
    for (uint i = 0u; i < count; i++)
    {
        vec2 xi = Hammersley(i, count);
        float phi = 2.0 * PI * xi.x;
        float cosTheta = sqrt(1.0 - xi.y);
        float sinTheta = sqrt(xi.y);
        vec3 L = basis * vec3(cos(phi) * sinTheta, sin(phi) * sinTheta, cosTheta);
        sum += textureLod(uSource, L, SourceLod(cosTheta / PI, count)).rgb;
    }
    return sum / float(count);
}

void main()
{
    vec3 N = CubeFaceDirection(pc.Face, inUV);
    outColor = vec4(pc.Mode == 0 ? PrefilterSpecular(N) : ConvolveDiffuse(N), 1.0);
}
