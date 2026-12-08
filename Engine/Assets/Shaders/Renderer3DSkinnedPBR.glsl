//SURGE:[Shader: Fragment]
#version 450
#extension GL_GOOGLE_include_directive : require
#include "Include/Renderer3DFragmentPBR.glsli"

//SURGE:[Shader: Vertex]
#version 450
#extension GL_GOOGLE_include_directive : require
#define SURGE_INVARIANT_POSITION
#include "Include/Renderer3DVertexSkinned.glsli"
