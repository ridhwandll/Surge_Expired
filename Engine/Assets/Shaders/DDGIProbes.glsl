//SURGE:[Shader: Vertex]
#version 450
#extension GL_GOOGLE_include_directive : require

// (Rid) GIProbeViewPass: the real-time GI's probes as spheres (debug view). One camera facing quad per probe (gl_InstanceIndex), sized to
// cover the sphere's outline in perspective; the fragment stage ray traces the sphere inside it

#include "Include/FrameUBO.glsli"
#include "Include/DDGIVolume.glsli"
layout(std140, set = 0, binding = 1) uniform DDGIVolumeUBO
{
    DDGI_VOLUME_MEMBERS
} uDDGI;
layout(set = 0, binding = 3) uniform sampler2D uDDGIProbeData;
#include "Include/DDGI.glsli"

layout(location = 0) out vec3 vWorldPos;
layout(location = 1) flat out vec4 vSphere; // xyz: center, w: radius
layout(location = 2) flat out uint vProbe;
layout(location = 3) flat out float vState; // The probe data's w: 0 new, 1 active, -1 inside geometry (x 2 at its cell's limit)

const float PROBE_RADIUS = 0.12; // In units of the smallest spacing

void main()
{
    uint probe = uint(gl_InstanceIndex);
    vec4 data = texelFetch(uDDGIProbeData, DDGIProbeTexel(probe), 0);
    vec3 center = DDGIProbePosition(DDGIProbeCoords(probe), data);
    float radius = min(uDDGI.Spacing.x, min(uDDGI.Spacing.y, uDDGI.Spacing.z)) * PROBE_RADIUS;

    vec3 toCamera = uFrame.CameraPos - center;
    float distance = length(toCamera);
    vProbe = probe;
    vState = data.w;
    vSphere = vec4(center, radius);
    if (distance <= radius * 1.01)
    {
        // The camera is inside the sphere: nothing to see of it
        vWorldPos = center;
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
        return;
    }

    // The outline is a cone from the eye: through the center's plane it is r * d / sqrt(d^2 - r^2) wide, a little more than r
    vec3 forward = toCamera / distance;
    vec3 helper = abs(forward.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    vec3 right = normalize(cross(helper, forward));
    vec3 up = cross(forward, right);
    float extent = radius * distance / sqrt(distance * distance - radius * radius);

    const vec2 CORNERS[6] = vec2[](vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(1.0, 1.0), vec2(-1.0, -1.0), vec2(1.0, 1.0), vec2(-1.0, 1.0));
    vec2 corner = CORNERS[gl_VertexIndex % 6];
    vWorldPos = center + (right * corner.x + up * corner.y) * extent;
    gl_Position = uFrame.ViewProjection * vec4(vWorldPos, 1.0);
}

//SURGE:[Shader: Fragment]
#version 450
#extension GL_GOOGLE_include_directive : require

// A white ball at the probe: each point shows what the probe learned arrives from the direction it faces (irradiance / PI x the volume's
// Intensity, what a white surface facing that way would get), so a probe by a red wall is red on that side. Inside geometry: pink, they
// are skipped by the shading. New (never traced yet): black

#include "Include/FrameUBO.glsli"
#include "Include/DDGIVolume.glsli"
layout(std140, set = 0, binding = 1) uniform DDGIVolumeUBO
{
    DDGI_VOLUME_MEMBERS
} uDDGI;
layout(set = 0, binding = 2) uniform sampler2D uDDGIIrradiance;
#include "Include/DDGI.glsli"

layout(location = 0) in vec3 vWorldPos;
layout(location = 1) flat in vec4 vSphere;
layout(location = 2) flat in uint vProbe;
layout(location = 3) flat in float vState;

layout(location = 0) out vec4 oColor;

const vec3 INSIDE_COLOR = vec3(1.0, 0.18, 0.5) * 2.0; // Survives the tonemapper, like the light cluster heat map
const vec3 NEW_COLOR = vec3(0.0);

void main()
{
    // The view ray against the sphere: its near side, with a real depth
    vec3 ray = normalize(vWorldPos - uFrame.CameraPos);
    vec3 offset = uFrame.CameraPos - vSphere.xyz;
    float b = dot(offset, ray);
    float c = dot(offset, offset) - vSphere.w * vSphere.w;
    float h = b * b - c;
    if (h < 0.0)
        discard;
    vec3 hit = uFrame.CameraPos + ray * (-b - sqrt(h));
    vec3 N = (hit - vSphere.xyz) / vSphere.w;
    vec4 clip = uFrame.ViewProjection * vec4(hit, 1.0);
    gl_FragDepth = clip.z / clip.w;

    vec3 color;
    if (vState < -0.5)
        color = INSIDE_COLOR * (0.35 + 0.65 * max(dot(N, -ray), 0.0));
    else if (vState < 0.5)
        color = NEW_COLOR;
    else
        color = textureLod(uDDGIIrradiance, DDGIAtlasUV(vProbe, normalize(N), DDGI_IRRADIANCE_TILE, DDGI_IRRADIANCE_INTERIOR, uDDGI.Atlas.xy), 0.0).rgb * uDDGI.Origin.w;
    oColor = vec4(color, 1.0);
}
