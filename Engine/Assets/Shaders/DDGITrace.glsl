//SURGE:[Shader: Compute]
#version 450
#extension GL_GOOGLE_include_directive : require

// (Rid) Real-time GI, step 1 of 2 (GlobalIllumination.cpp): every ray of this frame's probes, one thread each. A hit gives off its
// material's emission and is lit by the sun (one shadow ray), by one of the point/spot lights (one shadow ray) and by last frame's probes
// (the next bounce, so bounces add up over frames); a miss brings the sky. Writes radiance + hit distance per ray (backfaces: a negative
// distance, for relocation). After a probe's turned rays come DDGI_FIXED_RAYS that are never turned: distance only, for relocation

layout(local_size_x = 32, local_size_y = 1, local_size_z = 1) in;

#include "Include/DDGIVolume.glsli"

layout(set = 0, binding = 0, rgba16f) uniform writeonly image2D oRays; // x: ray, y: probe slot of this frame
layout(set = 0, binding = 1, rgba16f) uniform readonly image2D uProbeData;
layout(set = 0, binding = 2) uniform sampler2D uDDGIIrradiance;
layout(set = 0, binding = 3) uniform sampler2D uDDGIDistance;
layout(std140, set = 0, binding = 4) uniform DDGIVolumeUBO
{
    DDGI_VOLUME_MEMBERS
} uDDGI;
layout(std140, set = 0, binding = 5) uniform DDGIUpdateUBO
{
    DDGI_UPDATE_MEMBERS
} uUpdate;
layout(set = 0, binding = 11) uniform samplerCube uEnvironmentMap;
layout(set = 0, binding = 12) uniform samplerCube uIrradianceMap;

// Light in Lights.hpp (64 bytes, the same in std430): the point + spot lights reaching the volume, uUpdate.Params.z of them
struct GILight
{
    vec4 PositionType;   // xyz: position, w: 1 = point, 2 = spot
    vec3 Color;
    float Intensity;
    float Radius;
    float Falloff;
    float ConeOffset;
    int ShadowIndex;     // Unused here
    vec4 DirectionScale; // Spot: xyz = travel direction, w = cone scale
};
layout(std430, set = 0, binding = 13) readonly buffer GILightBuffer
{
    GILight Lights[];
} uGILights;

#define DDGI_SAMPLE_PROBES
#define DDGI_LOAD_PROBE(texel) imageLoad(uProbeData, texel)
#include "Include/DDGI.glsli"
#include "Include/BVH.glsli"

const float PI = 3.14159265;
const float SURFACE_BIAS = 0.02;     // Shadow rays leave the hit this far along its normal (the proxy is simplified)
const float SHADOW_DISTANCE = 1e4;  // The sun is far away: anything in the scene can shadow
const float LIGHT_CLEARANCE = 0.05;  // Lamp shadow rays stop this short of the light
const float MAX_RADIANCE = 60000.0;  // The ray image is half float

// The ambient colors' gradient, the same as HemisphereAmbient in Renderer3DCommon.glsli
vec3 AmbientGradient(vec3 direction)
{
    vec3 sky = mix(uUpdate.HorizonAmbient.rgb, uUpdate.SkyAmbient.rgb, max(direction.y, 0.0));
    return mix(uUpdate.GroundAmbient.rgb, sky, direction.y * 0.5 + 0.5);
}

// What a ray that hits nothing brings back: the sky (without the sun's disk, the sun is direct light) or the ambient colors
vec3 SkyRadiance(vec3 direction)
{
    if (uUpdate.SkyAmbient.w >= 0.0)
        return textureLod(uEnvironmentMap, direction, uUpdate.SunColor.w).rgb * uUpdate.SkyAmbient.w;
    return AmbientGradient(direction);
}

// A point or spot light on a surface without its shadow: ShadeLocalLight's falloff and cone (Renderer3DFragmentPBR.glsli), Lambert.
// Irradiance / PI like the sun below (times the albedo = radiance); L + the distance for the shadow ray.
// Lit as if the light stood at least minHeight above the hit's plane: right beside a lamp (a wall light's wall, the inside of its shade)
// the light is a small spot, many times brighter than around it, that few of a probe's rays hit, and the probes near lamps boiled. The
// probes hold nothing finer than their spacing, and a point light gives a flat surface the same light whatever its height: the spot
// spreads out, the light a large surface bounces stays (a small one beside the lamp, like the inside of a shade, loses most of it)
vec3 LocalLightIrradiance(GILight light, vec3 P, vec3 N, float minHeight, out vec3 L, out float lightDistance)
{
    vec3 toLight = light.PositionType.xyz - P;
    float distanceSquare = dot(toLight, toLight);
    lightDistance = sqrt(distanceSquare);
    L = toLight / max(lightDistance, 0.0001);
    float height = dot(N, toLight);
    float radiusSquare = light.Radius * light.Radius;
    if (distanceSquare >= radiusSquare || height <= 0.0)
        return vec3(0.0);

    float factor2 = distanceSquare / radiusSquare;
    float window = clamp(1.0 - factor2 * factor2, 0.0, 1.0);
    window *= window;
    float spreadHeight = max(height, minHeight);
    float spreadSquare = distanceSquare + spreadHeight * spreadHeight - height * height;
    float attenuation = pow(window / max(spreadSquare, 0.0001), light.Falloff);
    if (light.PositionType.w == 2.0)
    {
        float cone = clamp(dot(-L, light.DirectionScale.xyz) * light.DirectionScale.w + light.ConeOffset, 0.0, 1.0);
        attenuation *= cone * cone;
    }
    return light.Color * (light.Intensity * attenuation * spreadHeight * inversesqrt(max(spreadSquare, 0.0001)) / PI);
}

// The sky's light on a surface outside the probes (irradiance / PI, like the probes hold)
vec3 SkyIrradiance(vec3 normal)
{
    if (uUpdate.SkyAmbient.w >= 0.0)
        return textureLod(uIrradianceMap, normal, 0.0).rgb * uUpdate.SkyAmbient.w;
    return AmbientGradient(normal);
}

void main()
{
    uint ray = gl_GlobalInvocationID.x;
    uint slot = gl_GlobalInvocationID.y;
    uint rayCount = uUpdate.Rays.x;
    if (ray >= rayCount + DDGI_FIXED_RAYS || slot >= uUpdate.Rays.z)
        return;

    uint probe = (uUpdate.Rays.y + slot) % uUpdate.Rays.w;
    vec4 data = imageLoad(uProbeData, DDGIProbeTexel(probe));
    vec3 origin = DDGIProbePosition(DDGIProbeCoords(probe), data);
    ivec2 target = ivec2(ray, slot);

    // Fixed ray: the same direction and seed (partly covered surfaces) every frame, so a probe that stays put measures the same walls
    // and relocation leaves it there. Decided by the turned rays, probes by a wall moved a little at every refresh (RTXGI's rule)
    if (ray >= rayCount)
    {
        uint fixedRay = ray - rayCount;
        vec3 fixedDirection = DDGIFibonacciDirection(fixedRay, DDGI_FIXED_RAYS);
        uint fixedSeed = GIHash(probe * DDGI_FIXED_RAYS + fixedRay);
        GIHit fixedHit;
        vec4 result = vec4(0.0, 0.0, 0.0, DDGI_MISS_DISTANCE); // rgb: the hit's normal toward the probe, a: distance
        if (GITraceRay(origin, fixedDirection, uUpdate.Sun.w, false, fixedSeed, uUpdate.Params.y, fixedHit))
        {
            vec3 normal = normalize(fixedHit.Normal);
            result = vec4(dot(normal, fixedDirection) > 0.0 ? -normal : normal, fixedHit.FrontFace ? fixedHit.T : -0.2 * fixedHit.T);
        }
        imageStore(oRays, target, result);
        return;
    }

    vec3 direction = DDGIRayDirection(ray, rayCount, uUpdate.RayRotation0.xyz, uUpdate.RayRotation1.xyz, uUpdate.RayRotation2.xyz);
    uint seed = GIHash(probe * DDGI_MAX_RAYS + ray) ^ GIHash(uUpdate.Params.x);

    GIHit hit;
    if (!GITraceRay(origin, direction, uUpdate.Sun.w, false, seed, uUpdate.Params.y, hit))
    {
        imageStore(oRays, target, vec4(SkyRadiance(direction), DDGI_MISS_DISTANCE));
        return;
    }

    // The back of a single sided surface: the probe is probably inside geometry. No light, a negative distance tells the blend
    if (!hit.FrontFace)
    {
        imageStore(oRays, target, vec4(0.0, 0.0, 0.0, -0.2 * hit.T));
        return;
    }

    vec3 N = normalize(hit.Normal);
    if (dot(N, direction) > 0.0)
        N = -N;
    vec3 P = origin + direction * hit.T;
    vec3 albedo = hit.Color.rgb;

    // Emission: a glowing surface's own light, seen by the probe and through it by everything around (it bounces on from there).
    // Small, very bright emitters are seen by few rays and flicker: give a lamp a Point Light, keep emission for screens, signs, lava
    vec3 radiance = uMaterials.Materials[hit.Material].Emission.rgb;

    // Sun: Lambert, the same light units as the Full PBR shading (radiance = albedo / PI * E)
    float NdotL = dot(N, uUpdate.Sun.xyz);
    if (NdotL > 0.0 && any(greaterThan(uUpdate.SunColor.rgb, vec3(0.0))))
    {
        GIHit shadow;
        if (!GITraceRay(P + N * SURFACE_BIAS, uUpdate.Sun.xyz, SHADOW_DISTANCE, true, seed ^ 0x9E3779B9u, uUpdate.Params.y, shadow))
            radiance += albedo * (NdotL / PI) * uUpdate.SunColor.rgb;
    }

    // Point + spot lights: one per hit, picked in proportion to its unshadowed light (weighted reservoir sampling), shadowed by one ray and
    // divided by its chance. The probe's many rays average the picks out, so a hit costs one shadow ray however many lamps reach it
    uint lightCount = uUpdate.Params.z;
    if (lightCount > 0u)
    {
        // A quarter of the spacing (Bistro, Medium): the lamps' bounce is a third darker than with the spots' fireflies, which made the
        // room pump by ~2% a frame after a lamp switch; still, the noise is 3.5x lower. Half a spacing calmed little more and lost more light
        float minHeight = 0.25 * min(uDDGI.Spacing.x, min(uDDGI.Spacing.y, uDDGI.Spacing.z));
        uint random = seed ^ 0x85EBCA6Bu;
        float total = 0.0;
        float pickedWeight = 0.0;
        vec3 picked = vec3(0.0);
        vec3 pickedL = vec3(0.0, 1.0, 0.0);
        float pickedDistance = 0.0;
        for (uint i = 0u; i < lightCount; i++)
        {
            vec3 L;
            float lightDistance;
            vec3 light = LocalLightIrradiance(uGILights.Lights[i], P, N, minHeight, L, lightDistance);
            float weight = dot(light, vec3(0.2126, 0.7152, 0.0722));
            if (weight <= 0.0)
                continue;
            total += weight;
            random = GIHash(random);
            if (float(random >> 8u) * (1.0 / 16777216.0) * total < weight)
            {
                picked = light;
                pickedWeight = weight;
                pickedL = L;
                pickedDistance = lightDistance;
            }
        }
        if (pickedWeight > 0.0)
        {
            GIHit shadow;
            float shadowDistance = max(pickedDistance - SURFACE_BIAS - LIGHT_CLEARANCE, 0.0);
            if (!GITraceRay(P + N * SURFACE_BIAS, pickedL, shadowDistance, true, seed ^ 0x27D4EB2Fu, uUpdate.Params.y, shadow))
                radiance += albedo * picked * (total / pickedWeight);
        }
    }

    // Next bounce: what last frame's probes say reaches the hit, the sky's light outside the volume
    vec3 indirect = SkyIrradiance(N);
    float volumeWeight = DDGIVolumeWeight(P);
    if (volumeWeight > 0.0)
    {
        float weightSum;
        vec3 probes = DDGIGetIrradiance(P, N, N, -direction, weightSum);
        if (weightSum > 0.0)
            indirect = mix(indirect, probes, volumeWeight);
    }
    radiance += albedo * indirect * uUpdate.GroundAmbient.w;

    imageStore(oRays, target, vec4(min(radiance, vec3(MAX_RADIANCE)), hit.T));
}
