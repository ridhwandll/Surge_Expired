//SURGE:[Shader: Vertex]
#version 450
// (Rid) Screen motion of static meshes that moved this frame (VelocityPass, desktop TAA). Drawn after the main pass against its depth
// (no depth writes), so gl_Position must come out bit for bit like Renderer3DVertex.glsli's: same expression, both invariant
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec3 aTangent;
layout(location = 3) in vec3 aBiTangent;
layout(location = 4) in vec2 aTexCoord;

invariant gl_Position;

layout(set = 0, binding = 0) uniform FrameUBO
{
    mat4 View;
    mat4 ViewProjection; // Jittered
    mat4 InverseViewProjection;
    vec3 CameraPos;
    float TextureLodBias;
} uFrame;

// Mirrors VelocityPass::MotionInstance
struct MotionInstance
{
    mat4 Transform;
    mat4 PreviousTransform;
};
layout(std430, set = 0, binding = 1) readonly buffer InstanceData
{
    MotionInstance Instances[];
} uInstances;

layout(push_constant) uniform VelocityParams
{
    mat4 CurrentViewProjection;  // Unjittered: the jitter is not motion
    mat4 PreviousViewProjection;
} uParams;

layout(location = 0) out vec4 vCurrentClip;
layout(location = 1) out vec4 vPreviousClip;

void main()
{
    MotionInstance instance = uInstances.Instances[gl_InstanceIndex];
    vec4 worldPos = instance.Transform * vec4(aPosition, 1.0);
    gl_Position = uFrame.ViewProjection * worldPos;

    vCurrentClip = uParams.CurrentViewProjection * worldPos;
    vPreviousClip = uParams.PreviousViewProjection * (instance.PreviousTransform * vec4(aPosition, 1.0));
}

//SURGE:[Shader: Fragment]
#version 450
layout(location = 0) in vec4 vCurrentClip;
layout(location = 1) in vec4 vPreviousClip;
layout(location = 0) out vec2 outVelocity;

void main()
{
    // Per pixel divide: interpolating the NDC itself would be wrong under perspective. UV units, what TAA.glsl subtracts
    outVelocity = (vCurrentClip.xy / vCurrentClip.w - vPreviousClip.xy / vPreviousClip.w) * 0.5;
}
