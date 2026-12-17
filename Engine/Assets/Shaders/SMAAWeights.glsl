//SURGE:[Shader: Vertex]
#version 450
#extension GL_GOOGLE_include_directive : require
#include "Include/FullscreenVertex.glsli"

//SURGE:[Shader: Fragment]
#version 450
#extension GL_GOOGLE_include_directive : require

// SMAA 2/3 (SMAAPass): how much each edge pixel blends with its neighbours. Follows the edge both ways to its ends, the shape it finds
// there picks the covered area from a precomputed table. Pixels without an edge leave after one fetch

layout(location = 0) out vec4 outWeights;

layout(set = 0, binding = 0) uniform sampler2D uEdges;         // RG8, linear clamp: the searches read 4 edges per fetch
layout(set = 0, binding = 1) uniform sampler2D uAreaTexture;   // RG8, linear clamp
layout(set = 0, binding = 2) uniform sampler2D uSearchTexture; // R8, point clamp

#include "Include/SMAACommon.glsli"

void main()
{
    vec2 uv = gl_FragCoord.xy * uParams.Metrics.xy;
    vec2 pixel;
    vec4 offsets[3];
    SMAABlendingWeightCalculationVS(uv, pixel, offsets);
    outWeights = SMAABlendingWeightCalculationPS(uv, pixel, offsets, uEdges, uAreaTexture, uSearchTexture, vec4(0.0)); // 0: SMAA 1x
}
