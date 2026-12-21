//SURGE:[Shader: Compute]
#version 450
#extension GL_GOOGLE_include_directive : require

// (Rid) Real-time GI, step 2 of 2 (GlobalIllumination.cpp): one workgroup per probe traced this frame. Its rays go to shared memory, then
// each texel of its irradiance tile (cosine weighted radiance = irradiance / PI) and distance tile (mean + mean squared hit distance,
// sharply weighted) blends the new value into the old one by the frame's hysteresis; a new probe takes it as is. Border texels are copied
// from across the octahedron's edges. Thread 0 also moves the probe out of walls (relocation) and marks it inside geometry or active, from
// the fixed rays only (DDGI_FIXED_RAYS, after the turned ones in the ray image)

layout(local_size_x = 16, local_size_y = 16, local_size_z = 1) in;

#include "Include/DDGIVolume.glsli"

layout(set = 0, binding = 0, rgba16f) uniform image2D uIrradianceAtlas;
layout(set = 0, binding = 1, rgba16f) uniform image2D uDistanceAtlas;
layout(set = 0, binding = 2, rgba16f) uniform image2D uProbeData;
layout(set = 0, binding = 3) uniform sampler2D uRays;
layout(std140, set = 0, binding = 4) uniform DDGIVolumeUBO
{
    DDGI_VOLUME_MEMBERS
} uDDGI;
layout(std140, set = 0, binding = 5) uniform DDGIUpdateUBO
{
    DDGI_UPDATE_MEMBERS
} uUpdate;

#include "Include/DDGI.glsli"

const float DISTANCE_EXPONENT = 50.0; // How sharply a distance texel weighs the rays around its direction

shared vec4 sRays[DDGI_MAX_RAYS];       // rgb: radiance, a: hit distance (negative: backface)
shared vec3 sDirections[DDGI_MAX_RAYS];
shared vec3 sIrradiance[DDGI_IRRADIANCE_INTERIOR * DDGI_IRRADIANCE_INTERIOR];
shared vec2 sDistance[DDGI_DISTANCE_INTERIOR * DDGI_DISTANCE_INTERIOR];
shared vec4 sFixed[DDGI_FIXED_RAYS];    // xyz: direction, w: hit distance (negative: backface)
shared vec3 sFixedNormals[DDGI_FIXED_RAYS]; // The hit's normal toward the probe, zero for a miss

const float HOME_DEAD_ZONE = 1.05; // A probe drifts back home only when the closest surface is this much beyond minFront: no endless tiny steps
const float MIN_STEP = 0.01;       // Of minFront: shorter steps are dropped (fp16 distances and offsets: a settled probe crept by fractions of a mm)

// Relocation from the fixed rays: the same directions at every refresh, so a probe that got where it should stays there. State: 0 new,
// 1 active, -1 inside geometry; x 2 at the limit of its cell (every reader tests against +-0.5)
void Relocate(ivec2 probeTexel, vec4 data)
{
    uint backfaces = 0u;
    int closestBack = -1;
    int closestFront = -1;
    float closestBackDistance = 1e30;
    float closestFrontDistance = 1e30;
    for (uint i = 0u; i < DDGI_FIXED_RAYS; i++)
    {
        float d = sFixed[i].w;
        if (d < 0.0)
        {
            backfaces++;
            if (-d < closestBackDistance)
            {
                closestBackDistance = -d;
                closestBack = int(i);
            }
        }
        else if (d < closestFrontDistance)
        {
            closestFrontDistance = d;
            closestFront = int(i);
        }
    }

    // Inside geometry -> step through the closest backface to minFront beyond it; closer than minFront to a surface -> step away from it by
    // what is missing; else drift back home. (RTXGI's rules stepped out only half of minFront and then jumped up to 1 m toward the
    // farthest surface, which leaves the cell and was thrown away whole: probes stayed glued a few cm to a wall or an object, saw nothing
    // but that surface and blackened the corner beside it)
    vec3 spacing = uDDGI.Spacing.xyz;
    vec3 offset = data.xyz * spacing;
    float minFront = uUpdate.Relocation.x;
    bool inside = float(backfaces) > uUpdate.Relocation.y * float(DDGI_FIXED_RAYS);
    vec3 move = vec3(0.0);
    if (inside && closestBack >= 0)
    {
        move = sFixed[closestBack].xyz * (closestBackDistance + minFront);
    }
    else if (closestFrontDistance < minFront && closestFront >= 0)
    {
        // At most to where a surface ahead that faces the way out (the other side of a gap narrower than 2 x minFront: a doorway at Low)
        // would be as close as this one: pushed against it, the probe went back and forth between the two at every refresh. A surface
        // beside the way (the other wall of a corner) doesn't stop it
        vec3 away = -sFixed[closestFront].xyz;
        float step = minFront - closestFrontDistance;
        for (uint i = 0u; i < DDGI_FIXED_RAYS; i++)
        {
            float closing = -dot(sFixedNormals[i], away); // How fast the step comes closer to the plane of hit i
            if (sFixed[i].w > 0.0 && closing > 0.5 && dot(sFixed[i].xyz, away) > 0.5)
            {
                float planeDistance = sFixed[i].w * -dot(sFixed[i].xyz, sFixedNormals[i]);
                step = min(step, max((planeDistance - closestFrontDistance) / (1.0 + closing), 0.0));
            }
        }
        move = away * step;
    }
    else if (closestFrontDistance > minFront * HOME_DEAD_ZONE && dot(offset, offset) > 0.0)
    {
        move = -normalize(offset) * min(closestFrontDistance - minFront, length(offset));
    }
    if (dot(move, move) < minFront * minFront * MIN_STEP * MIN_STEP)
        move = vec3(0.0);

    // Probes stay inside their cell (the 0.45 spacing ellipsoid), or the grid would fold over itself. A step that would leave it stops on
    // its edge and marks the probe at its limit (state x 2); a probe at its limit takes only a step that fits again. (Scaled back into the
    // cell from another side at every refresh, probes inside thick walls or that can't get minFront away wandered along its edge for good)
    const float MAX_OFFSET = 0.45 - 1e-3;
    vec3 step = move / spacing;
    float a = dot(step, step);
    float b = dot(data.xyz, step);
    float c = dot(data.xyz, data.xyz) - MAX_OFFSET * MAX_OFFSET;
    float fits = a > 0.0 ? max((-b + sqrt(max(b * b - a * c, 0.0))) / a, 0.0) : 1.0; // The share of the step inside the cell
    bool limited = fits < 1.0;
    bool wasLimited = abs(data.w) > 1.5;
    vec4 result;
    result.xyz = limited && wasLimited ? data.xyz : data.xyz + step * min(fits, 1.0);
    result.w = (inside ? -1.0 : 1.0) * (limited ? 2.0 : 1.0);
    imageStore(uProbeData, probeTexel, result);
}

void main()
{
    uint slot = gl_WorkGroupID.x;
    uint probe = (uUpdate.Rays.y + slot) % uUpdate.Rays.w;
    uint thread = gl_LocalInvocationIndex;
    uint rayCount = uUpdate.Rays.x;
    if (thread < rayCount)
    {
        sRays[thread] = texelFetch(uRays, ivec2(thread, slot), 0);
        sDirections[thread] = DDGIRayDirection(thread, rayCount, uUpdate.RayRotation0.xyz, uUpdate.RayRotation1.xyz, uUpdate.RayRotation2.xyz);
    }
    if (thread < DDGI_FIXED_RAYS)
    {
        vec4 fixedRay = texelFetch(uRays, ivec2(rayCount + thread, slot), 0);
        float d = fixedRay.a;
        sFixed[thread] = vec4(DDGIFibonacciDirection(thread, DDGI_FIXED_RAYS), d < 0.0 ? d * 5.0 : min(d, uUpdate.Sun.w)); // Backfaces: -0.2 * t
        sFixedNormals[thread] = fixedRay.rgb;
    }
    barrier();

    ivec2 probeTexel = DDGIProbeTexel(probe);
    vec4 data = imageLoad(uProbeData, probeTexel);
    bool isNew = abs(data.w) < 0.25;
    float hysteresis = isNew ? 0.0 : uUpdate.HorizonAmbient.w;
    float maxDistance = uUpdate.Sun.w;
    uvec2 texel = gl_LocalInvocationID.xy;
    ivec2 distanceCorner = probeTexel * int(DDGI_DISTANCE_TILE);
    ivec2 irradianceCorner = probeTexel * int(DDGI_IRRADIANCE_TILE);

    // Distance: interior texels 1..14 of the 16x16 tile, one thread each
    if (all(greaterThanEqual(texel, uvec2(1u))) && all(lessThanEqual(texel, uvec2(DDGI_DISTANCE_INTERIOR))))
    {
        vec3 direction = DDGITexelDirection(texel - 1u, DDGI_DISTANCE_INTERIOR);
        vec2 sum = vec2(0.0);
        float weightSum = 0.0;
        for (uint i = 0u; i < rayCount; i++)
        {
            float weight = pow(max(dot(direction, sDirections[i]), 0.0), DISTANCE_EXPONENT);
            float d = min(abs(sRays[i].a), maxDistance);
            sum += vec2(d, d * d) * weight;
            weightSum += weight;
        }
        vec2 result = weightSum > 1e-6 ? sum / weightSum : vec2(maxDistance, maxDistance * maxDistance);
        if (hysteresis > 0.0)
            result = mix(result, imageLoad(uDistanceAtlas, distanceCorner + ivec2(texel)).rg, hysteresis);
        sDistance[(texel.y - 1u) * DDGI_DISTANCE_INTERIOR + texel.x - 1u] = result;
    }

    // Irradiance: interior texels 1..6 of the 8x8 tile. Backface hits carry no light and don't count
    if (all(greaterThanEqual(texel, uvec2(1u))) && all(lessThanEqual(texel, uvec2(DDGI_IRRADIANCE_INTERIOR))))
    {
        vec3 direction = DDGITexelDirection(texel - 1u, DDGI_IRRADIANCE_INTERIOR);
        vec3 sum = vec3(0.0);
        float weightSum = 0.0;
        for (uint i = 0u; i < rayCount; i++)
        {
            if (sRays[i].a < 0.0)
                continue;
            float weight = max(dot(direction, sDirections[i]), 0.0);
            sum += sRays[i].rgb * weight;
            weightSum += weight;
        }
        vec3 result = weightSum > 1e-6 ? sum / weightSum : vec3(0.0);
        if (hysteresis > 0.0)
            result = mix(result, imageLoad(uIrradianceAtlas, irradianceCorner + ivec2(texel)).rgb, hysteresis);
        sIrradiance[(texel.y - 1u) * DDGI_IRRADIANCE_INTERIOR + texel.x - 1u] = result;
    }
    barrier();

    // Every texel of both tiles, borders included, from the interior just computed
    uvec2 source = DDGIBorderSource(texel, DDGI_DISTANCE_TILE) - 1u;
    imageStore(uDistanceAtlas, distanceCorner + ivec2(texel), vec4(sDistance[source.y * DDGI_DISTANCE_INTERIOR + source.x], 0.0, 1.0));
    if (all(lessThan(texel, uvec2(DDGI_IRRADIANCE_TILE))))
    {
        source = DDGIBorderSource(texel, DDGI_IRRADIANCE_TILE) - 1u;
        imageStore(uIrradianceAtlas, irradianceCorner + ivec2(texel), vec4(sIrradiance[source.y * DDGI_IRRADIANCE_INTERIOR + source.x], 1.0));
    }

    if (thread == 0u)
        Relocate(probeTexel, data);
}
