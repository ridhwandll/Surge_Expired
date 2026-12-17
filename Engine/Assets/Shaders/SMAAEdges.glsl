//SURGE:[Shader: Vertex]
#version 450
#extension GL_GOOGLE_include_directive : require
#include "Include/FullscreenVertex.glsli"

//SURGE:[Shader: Fragment]
#version 450
#extension GL_GOOGLE_include_directive : require

// SMAA 1/3 (SMAAPass): finds the edges. R: edge to the left neighbour, G: edge to the top one, pixels without any are discarded (the
// target is cleared to 0)

layout(location = 0) out vec2 outEdges;

layout(set = 0, binding = 0) uniform sampler2D uSceneColor; // HDR scene, point clamp

// (Rid) The reference wants display colors (gamma space, 0 - 1), the scene is HDR here: every tap goes through the exposure and an ACES
// curve + gamma 2, so the threshold means the same contrast in the dark and in the sun, and two blown out pixels are no edge
vec4 SampleDisplayColor(sampler2D tex, vec2 uv);
#define SMAASamplePoint(tex, coord) SampleDisplayColor(tex, coord)
#include "Include/SMAACommon.glsli"

vec4 SampleDisplayColor(sampler2D tex, vec2 uv)
{
    vec3 x = min(textureLod(tex, uv, 0.0).rgb, MAX_SCENE_COLOR) * uParams.Exposure;
    return vec4(sqrt(clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0)), 1.0);
}

void main()
{
    vec2 uv = gl_FragCoord.xy * uParams.Metrics.xy;
    vec4 offsets[3];
    SMAAEdgeDetectionVS(uv, offsets);
    outEdges = SMAALumaEdgeDetectionPS(uv, offsets, uSceneColor);
}
