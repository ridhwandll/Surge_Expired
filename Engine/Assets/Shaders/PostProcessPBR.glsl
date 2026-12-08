//SURGE:[Shader: Vertex]
#version 450
#extension GL_KHR_vulkan_glsl: enable
#extension GL_GOOGLE_include_directive : require
#include "Include/PostProcessVertex.glsli"

//SURGE:[Shader: Fragment]
#version 450
#extension GL_GOOGLE_include_directive : require
#define SURGE_TONEMAP_OPTIONS
#include "Include/PostProcessFragment.glsli"
