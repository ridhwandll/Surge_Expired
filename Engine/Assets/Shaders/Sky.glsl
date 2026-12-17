//SURGE:[Shader: Vertex]
#version 450
#extension GL_GOOGLE_include_directive : require
#include "Include/SkyUniforms.glsli"

layout(location = 0) out vec3 outRay;

void main()
{
    vec2 ndc = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2) * 2.0 - 1.0;
    outRay = sky.RayX.xyz * ndc.x + sky.RayY.xyz * ndc.y + sky.RayCenter.xyz;
    gl_Position = vec4(ndc, 1.0, 1.0); // z = 1.0 (Rid) This will change probably if we reverse Z, w = 1.0
}

//SURGE:[Shader: Fragment]
#version 450
#extension GL_GOOGLE_include_directive : require

// The visible sky: one fetch of the sky view LUT (SkyLut baked the atmosphere into it), then the sun's disk and glow,
// the stars and the moon at night, the clouds in front of all of them. Everything turned off is a skipped uniform branch

layout(location = 0) in vec3 inRay;
layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 1) uniform sampler2D uSkyView;
layout(set = 0, binding = 2) uniform sampler2D uNoise; // CloudNoise.glsl

#include "Include/SkyUniforms.glsli"
#include "Include/SkyViewLut.glsli"
#include "Include/Clouds.glsli"
#define FRAME_BINDING 3
#include "Include/FrameUBO.glsli"
#include "Include/Fog.glsli"

const float SKY_DISTANCE = 20000.0; // Meters of fog in front of the sky: opaque at the horizon, thinner the higher one looks

vec3 Hash33(vec3 p) // Dave Hoskins
{
    p = fract(p * vec3(0.1031, 0.1030, 0.0973));
    p += dot(p, p.yxz + 33.33);
    return fract((p.xxy + p.yxx) * p.zyx);
}

vec3 SkyRadiance(vec3 dir)
{
    return textureLod(uSkyView, SkyViewUV(dir), 0.0).rgb * sky.RayX.w;
}

// One possible star per cell of a 3D grid the view sphere cuts through
vec3 Stars(vec3 dir, float pixelAngle)
{
    vec3 d = vec3(dot(sky.StarRotation0.xyz, dir), dot(sky.StarRotation1.xyz, dir), dot(sky.StarRotation2.xyz, dir));
    vec3 cell = floor(d * 64.0);
    vec3 random = Hash33(cell + 128.0);
    vec3 color = vec3(0.0);
    if (random.x < 0.09)
    {
        vec3 toStar = normalize((cell + 0.25 + 0.5 * Hash33(cell + 311.0)) / 64.0);
        float size = max(0.0014, pixelAngle * 1.1);
        float falloff = max(1.0 - length(toStar - d) / size, 0.0);
        float magnitude = 0.08 + 1.6 * pow(random.y, 6.0); // Few bright ones
        float twinkle = 0.75 + 0.25 * sin(sky.RayY.w * (1.5 + 3.0 * random.z) + random.y * 40.0);
        color = mix(vec3(0.65, 0.78, 1.0), vec3(1.0, 0.86, 0.7), random.z) * (falloff * falloff * magnitude * twinkle * 2.0);
    }

    // Milky way: a band around the x axis, unrolled so the noise tiles along it
    vec2 bandUV = vec2(atan(d.y, d.z) * 0.15915494 * 3.0, d.x * 0.6);
    float dust = smoothstep(0.25, 0.8, textureLod(uNoise, bandUV * 0.5, 0.0).b) * (0.45 + 0.55 * textureLod(uNoise, bandUV * 1.7 + 0.3, 0.0).b);
    color += vec3(0.5, 0.58, 0.85) * (exp(-d.x * d.x * 14.0) * dust * 0.065);
    return color * sky.StarRotation0.w;
}

// rgb, a = covered by the moon's body (it hides the stars behind its dark side too)
vec4 Moon(vec3 dir, float pixelAngle)
{
    vec3 moonDir = sky.MoonDirection.xyz;
    float radius = sky.MoonDirection.w;
    vec3 right = normalize(cross(vec3(0.0, 1.0, 0.0), moonDir) + vec3(1e-4, 0.0, 0.0));
    vec3 up = cross(moonDir, right);
    vec2 p = vec2(dot(dir, right), dot(dir, up)) / radius;
    float dist = length(p);
    float edge = pixelAngle / radius;
    float body = dot(dir, moonDir) > 0.0 ? 1.0 - smoothstep(1.0 - edge, 1.0 + edge, dist) : 0.0;
    if (body <= 0.0)
        return vec4(0.0);

    // A sphere lit by the sun: its phase follows from where the two are
    vec3 normal = right * p.x + up * p.y - moonDir * sqrt(max(1.0 - dist * dist, 0.0));
    float lit = smoothstep(-0.02, 0.3, dot(normal, sky.SunDirection.xyz));
    float maria = smoothstep(0.42, 0.6, textureLod(uNoise, p * 0.09 + 0.31, 0.0).b);
    float craters = textureLod(uNoise, p * 0.35 + 0.1, 0.0).g;
    float albedo = mix(1.0, 0.5, maria) * mix(0.82, 1.08, craters);
    return vec4(sky.MoonColor.rgb * (lit * albedo + 0.012) * body, body);
}

void main()
{
    vec3 dir = normalize(inRay);

    // Before any branch: derivatives are only defined in uniform control flow
    float pixelAngle = length(fwidth(dir)) * 0.7;
    vec2 cloudUV = CloudUV(dir, sky.CloudLayer.z);
    float cloudFootprint = max(length(dFdx(cloudUV)), length(dFdy(cloudUV)));

    vec3 color = SkyRadiance(dir);
    float aboveHorizon = smoothstep(-0.012, 0.006, dir.y);

    if (sky.StarRotation0.w > 0.0)
        color += Stars(dir, pixelAngle) * smoothstep(0.0, 0.18, dir.y);

    vec3 glow = vec3(0.0);
    if (sky.MoonColor.w > 0.0)
    {
        vec4 moon = Moon(dir, pixelAngle);
        color = mix(color, color * 0.6 + moon.rgb, moon.a * aboveHorizon);
        float angle = length(dir - sky.MoonDirection.xyz);
        glow += sky.MoonColor.rgb * sky.MoonColor.w * (0.09 * exp(-angle * 20.0) + 0.022 * exp(-angle * 5.0));
    }

    if (sky.SunColor.w >= 0.0)
    {
        float angle = length(dir - sky.SunDirection.xyz); // Chord: the angle for anything this close
        float radius = sky.SunDirection.w;
        if (radius > 0.0)
        {
            // Limb darkening: a white hot center, the rim takes the color of the air
            float t = clamp(angle / radius, 0.0, 1.0);
            float disk = 1.0 - smoothstep(0.92, 1.0 + pixelAngle / radius, angle / radius);
            vec3 hot = mix(sky.SunColor.rgb, vec3(max(sky.SunColor.r, sky.SunColor.g)), 0.55 * (1.0 - t * t));
            color += hot * (disk * aboveHorizon * 4.0);
        }
        // Three lobes: the blinding rim, the glare around it, the warm air across half the sky
        glow += sky.SunColor.rgb * sky.SunColor.w * (0.4 * exp(-angle * 30.0) + 0.06 * exp(-angle * 9.0) + 0.006 * exp(-angle * 3.0));
    }
    glow *= mix(0.25, 1.0, smoothstep(-0.12, 0.02, dir.y));

    if (sky.CloudLayer.w > 0.0)
    {
        CloudParams params;
        params.LightDirection = sky.CloudLight.xyz;
        params.Coverage = sky.CloudLight.w;
        params.LightColor = sky.CloudColor.rgb;
        params.Density = sky.CloudColor.w;
        params.Wind = sky.CloudLayer.xy;
        params.Scale = sky.CloudLayer.z;
        params.Steps = int(sky.CloudLayer.w);

        vec3 horizon = SkyRadiance(vec3(dir.x, max(dir.y * 0.4, 0.01), dir.z));
        vec4 clouds = Clouds(uNoise, dir, SkyRadiance(vec3(0.0, 1.0, 0.0)) * 1.4 + horizon * 0.35, horizon, cloudFootprint, params);
        color = color * (1.0 - clouds.a) + clouds.rgb;
        glow *= 1.0 - clouds.a * 0.75;
    }
    color += glow;

    if (uFrame.FogColor.a > 0.0)
        color = mix(color, GetFogColor(dir), GetFogAmount(dir, SKY_DISTANCE));

    // Half an 8 bit step of noise: a smooth dark gradient would band
    float dither = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715)))) - 0.5; // Interleaved gradient noise
    color += sqrt(color) * (dither * 0.015);

    outColor = vec4(max(color, vec3(0.0)), 1.0);
}
