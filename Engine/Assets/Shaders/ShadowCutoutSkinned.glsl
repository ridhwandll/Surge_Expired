//SURGE:[Shader: Vertex]
#version 450
#extension GL_GOOGLE_include_directive : require
#define SHADOW_CUTOUT
#include "Include/ShadowVertexSkinned.glsli"

//SURGE:[Shader: Fragment]
#version 450
#extension GL_GOOGLE_include_directive : require
#include "Include/ShadowCutoutFragment.glsli"
