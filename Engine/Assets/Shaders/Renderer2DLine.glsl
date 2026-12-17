//SURGE:[Shader: Vertex]
#version 450
#extension GL_GOOGLE_include_directive : require

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec4 inColor;

#include "Include/FrameUBO.glsli"

layout(location = 0) flat out vec4 outColor;

void main()
{
    gl_Position = uFrame.ViewProjection * vec4(inPosition, 1.0);
    outColor = inColor;
}

//SURGE:[Shader: Fragment]
#version 450

layout(location = 0) flat in vec4 inColor;

layout(location = 0) out vec4 outColor;

void main()
{
    vec4 color = inColor;
    color.rgb = pow(color.rgb, vec3(2.2));
    outColor = color;
}