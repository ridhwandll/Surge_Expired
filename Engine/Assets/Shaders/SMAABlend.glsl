//SURGE:[Shader: Vertex]
#version 450
#extension GL_GOOGLE_include_directive : require
#include "Include/FullscreenVertex.glsli"

//SURGE:[Shader: Fragment]
#version 450
#extension GL_GOOGLE_include_directive : require

// SMAA 3/3 (SMAAPass): mixes the pixels along the edges, every other pixel is copied as is

layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform sampler2D uSceneColor; // HDR scene, point clamp
layout(set = 0, binding = 1) uniform sampler2D uWeights;    // RGBA8, point clamp

#include "Include/SMAACommon.glsli"

// Karis' weighting: an edge against the sun or a lamp mixes as the display shows it. In linear HDR the bright side wins every mix and
// the edge comes out jagged again
vec3 Compress(vec3 color)
{
    color = min(color, MAX_SCENE_COLOR) * uParams.Exposure;
    return color / (1.0 + max(color.r, max(color.g, color.b)));
}

vec3 Expand(vec3 color)
{
    return min(color / (max(1.0 - max(color.r, max(color.g, color.b)), 1e-5) * uParams.Exposure), MAX_SCENE_COLOR);
}

// (Rid) SMAANeighborhoodBlendingPS with its bilinear fetches written out, Compress has to run on each pixel before the mix
void main()
{
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    ivec2 lastPixel = ivec2(uParams.Metrics.zw) - 1;
    vec3 color = texelFetch(uSceneColor, pixel, 0).rgb;

    // This pixel's own weights are for its left and top edges, the other two belong to the neighbours
    vec2 own = texelFetch(uWeights, pixel, 0).xz;
    float right = texelFetch(uWeights, min(pixel + ivec2(1, 0), lastPixel), 0).a;
    float bottom = texelFetch(uWeights, min(pixel + ivec2(0, 1), lastPixel), 0).g;
    float top = own.x;
    float left = own.y;
    if (right + bottom + top + left < 1e-5)
    {
        outColor = vec4(color, 1.0);
        return;
    }

    // Across the stronger direction only, each neighbour by how far the edge reaches into this pixel
    bool horizontal = max(right, left) > max(bottom, top);
    vec2 reach = horizontal ? vec2(right, left) : vec2(bottom, top);
    ivec2 axis = horizontal ? ivec2(1, 0) : ivec2(0, 1);
    vec2 share = reach * reach / (reach.x + reach.y);

    vec3 mixed = Compress(color) * (1.0 - share.x - share.y);
    mixed += Compress(texelFetch(uSceneColor, min(pixel + axis, lastPixel), 0).rgb) * share.x;
    mixed += Compress(texelFetch(uSceneColor, max(pixel - axis, ivec2(0)), 0).rgb) * share.y;
    outColor = vec4(Expand(mixed), 1.0);
}
