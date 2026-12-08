//SURGE:[Shader: Vertex]
#version 450
#extension GL_GOOGLE_include_directive : require
// Screen motion of skinned meshes (VelocityPass): this frame's pose and transform against last frame's. gl_Position matches
// Renderer3DVertexSkinned.glsli bit for bit (same expression, both invariant), the previous position uses last frame's palette
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec3 aTangent;
layout(location = 3) in vec3 aBiTangent;
layout(location = 4) in vec2 aTexCoord;

#define SKIN_SET 0
#define SKIN_BINDING 2
#include "Include/Skinning.glsli"

invariant gl_Position;

layout(set = 0, binding = 0) uniform FrameUBO
{
    mat4 View;
    mat4 ViewProjection; // Jittered
    mat4 InverseViewProjection;
    vec3 CameraPos;
    float TextureLodBias;
} uFrame;

// Mirrors VelocityPass::SkinnedMotionInstance
struct SkinnedMotionInstance
{
    mat4 Transform;
    mat4 PreviousTransform;
    uint SkinOffset;
    uint _pad0, _pad1, _pad2;
};
layout(std430, set = 0, binding = 1) readonly buffer InstanceData
{
    SkinnedMotionInstance Instances[];
} uInstances;

// Last frame's palettes at the same offsets as uSkin (FrameBlackboard::PrevSkinMatrices)
layout(std430, set = 0, binding = 3) readonly buffer PreviousSkinMatrices
{
    vec4 Rows[];
} uPreviousSkin;

layout(push_constant) uniform VelocityParams
{
    mat4 CurrentViewProjection;
    mat4 PreviousViewProjection;
} uParams;

layout(location = 0) out vec4 vCurrentClip;
layout(location = 1) out vec4 vPreviousClip;

mat4 GetPreviousSkinMatrix(uint paletteOffset)
{
    uvec4 joints = (uvec4(aJoints) >> uvec4(0u, 8u, 16u, 24u)) & 0xFFu;
    vec4 weights = unpackUnorm4x8(aWeights);
    uvec4 base = (uvec4(paletteOffset) + joints) * 3u;

    vec4 row0 = weights.x * uPreviousSkin.Rows[base.x]      + weights.y * uPreviousSkin.Rows[base.y]      + weights.z * uPreviousSkin.Rows[base.z]      + weights.w * uPreviousSkin.Rows[base.w];
    vec4 row1 = weights.x * uPreviousSkin.Rows[base.x + 1u] + weights.y * uPreviousSkin.Rows[base.y + 1u] + weights.z * uPreviousSkin.Rows[base.z + 1u] + weights.w * uPreviousSkin.Rows[base.w + 1u];
    vec4 row2 = weights.x * uPreviousSkin.Rows[base.x + 2u] + weights.y * uPreviousSkin.Rows[base.y + 2u] + weights.z * uPreviousSkin.Rows[base.z + 2u] + weights.w * uPreviousSkin.Rows[base.w + 2u];
    return transpose(mat4(row0, row1, row2, vec4(0.0, 0.0, 0.0, 1.0)));
}

void main()
{
    SkinnedMotionInstance instance = uInstances.Instances[gl_InstanceIndex];
    mat4 model = instance.Transform * GetSkinMatrix(instance.SkinOffset);
    vec4 worldPos = model * vec4(aPosition, 1.0);
    gl_Position = uFrame.ViewProjection * worldPos;

    vCurrentClip = uParams.CurrentViewProjection * worldPos;
    vPreviousClip = uParams.PreviousViewProjection * ((instance.PreviousTransform * GetPreviousSkinMatrix(instance.SkinOffset)) * vec4(aPosition, 1.0));
}

//SURGE:[Shader: Fragment]
#version 450
layout(location = 0) in vec4 vCurrentClip;
layout(location = 1) in vec4 vPreviousClip;
layout(location = 0) out vec2 outVelocity;

void main()
{
    outVelocity = (vCurrentClip.xy / vCurrentClip.w - vPreviousClip.xy / vPreviousClip.w) * 0.5;
}
