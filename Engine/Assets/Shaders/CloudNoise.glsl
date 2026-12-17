//SURGE:[Shader: Vertex]
#version 450
#extension GL_GOOGLE_include_directive : require
#include "Include/FullscreenVertex.glsli"

//SURGE:[Shader: Fragment]
#version 450
#extension GL_GOOGLE_include_directive : require

// The tiling noise the clouds are made of, drawn once (SkyLut) and mipmapped
//   R: billowy shapes (Perlin carved by Worley), G: fine Worley wisps that erode their edges, B: smooth Perlin (milky way, moon)

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

vec2 Hash(ivec2 cell, int period)
{
    cell = ((cell % period) + period) % period; // Tiles
    uvec2 q = uvec2(cell) * uvec2(1597334673u, 3812015801u);
    uint n = (q.x ^ q.y) * 1597334673u;
    n ^= n >> 15u;
    uint m = n * 2798796415u;
    m ^= m >> 13u;
    return vec2(uvec2(n, m) & 0xFFFFFFu) / float(0xFFFFFF);
}

float Perlin(vec2 p, int period)
{
    ivec2 cell = ivec2(floor(p));
    vec2 f = p - vec2(cell);
    vec2 blend = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    float corners[4];
    for (int i = 0; i < 4; i++)
    {
        ivec2 corner = ivec2(i & 1, i >> 1);
        float angle = Hash(cell + corner, period).x * 6.28318531;
        corners[i] = dot(vec2(cos(angle), sin(angle)), f - vec2(corner));
    }
    return mix(mix(corners[0], corners[1], blend.x), mix(corners[2], corners[3], blend.x), blend.y);
}

float PerlinFbm(vec2 uv, int period, int octaves)
{
    float sum = 0.0, amplitude = 1.0, total = 0.0;
    for (int i = 0; i < octaves; i++)
    {
        sum += Perlin(uv * float(period), period) * amplitude;
        total += amplitude;
        amplitude *= 0.5;
        period *= 2;
    }
    return clamp(sum / total * 1.1 + 0.5, 0.0, 1.0);
}

// Inverted: 1 at a cell's point, so it reads as round puffs
float Worley(vec2 uv, int period)
{
    vec2 p = uv * float(period);
    ivec2 cell = ivec2(floor(p));
    float nearest = 1.0;
    for (int y = -1; y <= 1; y++)
    {
        for (int x = -1; x <= 1; x++)
        {
            ivec2 neighbor = cell + ivec2(x, y);
            vec2 toPoint = vec2(neighbor) + Hash(neighbor, period) - p;
            nearest = min(nearest, dot(toPoint, toPoint));
        }
    }
    return 1.0 - sqrt(nearest);
}

float WorleyFbm(vec2 uv, int period)
{
    return Worley(uv, period) * 0.625 + Worley(uv, period * 2) * 0.25 + Worley(uv, period * 4) * 0.125;
}

void main()
{
    float perlin = PerlinFbm(inUV, 4, 6);
    float worley = WorleyFbm(inUV, 8);
    float billows = clamp((perlin - (worley - 1.0)) / (2.0 - worley), 0.0, 1.0); // Perlin remapped from [worley - 1, 1]
    billows = clamp((billows - 0.45) / 0.45, 0.0, 1.0);                          // Spread over the whole 8 bits
    outColor = vec4(billows, WorleyFbm(inUV, 16), PerlinFbm(inUV, 4, 7), 1.0);
}
