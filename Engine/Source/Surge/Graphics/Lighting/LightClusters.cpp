// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Surge/Graphics/Lighting/LightClusters.hpp"
#include "Surge/Core/Profiler.hpp"
#include <array>
#include <chrono>
#include <cmath>

namespace Surge
{
    namespace
    {
        constexpr float MIN_SLICE_NEAR = 0.05f; // Orthographic cameras may have a near plane <= 0, log2 needs a positive start

        // A line of view space points that project to one NDC position: unprojected at two depths, so perspective and orthographic
        // projections work alike (through the eye for perspective, parallel to the view axis for orthographic)
        struct ViewLine
        {
            glm::vec3 A;
            glm::vec3 B;

            glm::vec3 AtDepth(float viewDepth) const // Positive view depth, the camera looks down -Z
            {
                const float t = (-viewDepth - A.z) / (B.z - A.z);
                return A + (B - A) * t;
            }
        };

        ViewLine UnprojectLine(const glm::mat4& inverseProjection, const glm::vec2& ndc)
        {
            // Depths 0 and 0.5 are finite for every projection the cameras build (0..1 and -1..1 depth ranges alike)
            const glm::vec4 a = inverseProjection * glm::vec4(ndc, 0.0f, 1.0f);
            const glm::vec4 b = inverseProjection * glm::vec4(ndc, 0.5f, 1.0f);
            return { glm::vec3(a) / a.w, glm::vec3(b) / b.w };
        }
    } // namespace

    Uint LightClusters::SliceOf(float viewDepth) const
    {
        const float slice = std::log2(glm::max(viewDepth, 1e-4f)) * mParams.SliceScale + mParams.SliceBias;
        return static_cast<Uint>(glm::clamp(slice, 0.0f, static_cast<float>(SLICES - 1)));
    }

    void LightClusters::UpdateBounds(const ViewDesc& view)
    {
        const glm::vec3 range = { view.Near, view.Far, view.ClusterDistance };
        if(!mBounds.empty() && mBoundsSize == view.TargetSize && mBoundsRange == range && mBoundsProjection == view.Projection)
            return;

        SURGE_PROFILE_FUNC("LightClusters::UpdateBounds");
        mBoundsProjection = view.Projection;
        mBoundsSize = view.TargetSize;
        mBoundsRange = range;
        mBounds.resize(CLUSTER_COUNT);

        // (Rid) Tiles are whole pixels: the shader's floor(gl_FragCoord * InvTileSize) has to land in the tile the CPU binned for. The last
        // column/row may be narrower than the others, the shader clamps to the grid
        const glm::vec2 size = glm::vec2(view.TargetSize);
        mTileSize = glm::ceil(size / glm::vec2(static_cast<float>(TILES_X), static_cast<float>(TILES_Y)));

        // Exponential slices over [near, sliceFar]: equal ratios, so a slice is about as deep as it is wide on screen. Slice 0 also takes
        // everything closer, the last one everything farther (a far plane at 10 km doesn't spread the slices over empty distance)
        const float nearDepth = glm::max(view.Near, MIN_SLICE_NEAR);
        const float sliceFar = glm::clamp(view.ClusterDistance, nearDepth * 2.0f, glm::max(view.Far, nearDepth * 2.0f));
        const float logRange = std::log2(sliceFar / nearDepth);
        mParams.SliceScale = static_cast<float>(SLICES) / logRange;
        mParams.SliceBias = -mParams.SliceScale * std::log2(nearDepth);
        mParams.InvTileSize = 1.0f / mTileSize;
        mParams.Grid = glm::uvec4(TILES_X, TILES_Y, SLICES, mParams.Grid.w);

        constexpr Uint CORNERS_X = TILES_X + 1;
        std::array<ViewLine, CORNERS_X * (TILES_Y + 1)> corners;
        const glm::mat4 inverseProjection = glm::inverse(view.Projection);
        for(Uint y = 0; y <= TILES_Y; y++)
        {
            for(Uint x = 0; x <= TILES_X; x++)
            {
                const glm::vec2 pixel = glm::min(glm::vec2(static_cast<float>(x), static_cast<float>(y)) * mTileSize, size);
                corners[y * CORNERS_X + x] = UnprojectLine(inverseProjection, pixel / size * 2.0f - 1.0f); // Vulkan: NDC -1 is the top row
            }
        }

        for(Uint s = 0; s < SLICES; s++)
        {
            const float depth0 = s == 0 ? 0.0f : nearDepth * std::exp2(static_cast<float>(s) / static_cast<float>(SLICES) * logRange);
            const float depth1 = s == SLICES - 1 ? glm::max(view.Far, sliceFar) : nearDepth * std::exp2(static_cast<float>(s + 1) / static_cast<float>(SLICES) * logRange);
            for(Uint ty = 0; ty < TILES_Y; ty++)
            {
                for(Uint tx = 0; tx < TILES_X; tx++)
                {
                    // The box of the tile's four corner lines between the slice's two depths
                    AABB box;
                    box.Reset();
                    const std::array<Uint, 4> lineIndices = { ty * CORNERS_X + tx, ty * CORNERS_X + tx + 1, (ty + 1) * CORNERS_X + tx, (ty + 1) * CORNERS_X + tx + 1 };
                    for(const Uint line : lineIndices)
                    {
                        for(const float depth : { depth0, depth1 })
                        {
                            const glm::vec3 point = corners[line].AtDepth(depth);
                            box.Min = glm::min(box.Min, point);
                            box.Max = glm::max(box.Max, point);
                        }
                    }
                    mBounds[(s * TILES_Y + ty) * TILES_X + tx] = box;
                }
            }
        }
    }

    void LightClusters::Build(const ViewDesc& view, std::span<const Light> lights)
    {
        SURGE_PROFILE_FUNC("LightClusters::Build");
        SG_ASSERT(lights.size() <= MAX_LIGHTS, "[LightClusters] More lights than a 16 bit index list holds: the caller caps them at MAX_LIGHTS");
        const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();

        mGrid.assign(CLUSTER_COUNT, glm::uvec2(0)); // No allocation after the first frame
        mCursor.resize(CLUSTER_COUNT);
        mPairs.clear();
        mIndexCount = 0;
        mUsedClusters = 0;
        mMaxLightsInCluster = 0;
        mParams.Grid.w = view.HeatMap ? 1u : 0u;

        if(view.TargetSize.x == 0 || view.TargetSize.y == 0)
        {
            mIndices.clear();
            mBuildMilliseconds = 0.0f;
            return;
        }
        UpdateBounds(view);

        const glm::vec2 size = glm::vec2(view.TargetSize);
        const glm::uvec2 lastTile = { TILES_X - 1, TILES_Y - 1 };
        const auto tileOf = [&](const glm::vec2& ndc) { return glm::min(glm::uvec2((glm::clamp(ndc, -1.0f, 1.0f) * 0.5f + 0.5f) * size / mTileSize), lastTile); };

        const Uint lightCount = static_cast<Uint>(lights.size());
        for(Uint i = 0; i < lightCount; i++)
        {
            // Spots use the sphere around their cone, tighter than the one of their range
            const glm::vec4 sphere = GetLightBoundingSphere(lights[i]);
            const glm::vec3 center = glm::vec3(view.View * glm::vec4(glm::vec3(sphere), 1.0f));
            const float radius = sphere.w;
            const float depth = -center.z;
            if(radius <= 0.0f || depth + radius <= 0.0f)
                continue; // Behind the camera

            // (Rid) Screen rectangle of the view space box around the sphere: the box holds the sphere, so its projection holds the sphere's
            // (conservative). A corner at or behind the eye plane would project mirrored, the light then covers the whole screen
            glm::vec2 ndcMin = glm::vec2(1.0f), ndcMax = glm::vec2(-1.0f);
            bool fullScreen = false;
            for(Uint c = 0; c < 8 && !fullScreen; c++)
            {
                const glm::vec3 corner = center + glm::vec3((c & 1u) ? radius : -radius, (c & 2u) ? radius : -radius, (c & 4u) ? radius : -radius);
                const glm::vec4 clip = view.Projection * glm::vec4(corner, 1.0f);
                if(clip.w <= 1e-4f)
                {
                    fullScreen = true;
                    break;
                }
                const glm::vec2 ndc = glm::vec2(clip) / clip.w;
                ndcMin = glm::min(ndcMin, ndc);
                ndcMax = glm::max(ndcMax, ndc);
            }
            if(fullScreen)
            {
                ndcMin = glm::vec2(-1.0f);
                ndcMax = glm::vec2(1.0f);
            }
            else if(ndcMax.x < -1.0f || ndcMax.y < -1.0f || ndcMin.x > 1.0f || ndcMin.y > 1.0f)
                continue; // Off screen

            // Only the clusters in the light's block of tiles and slices are tested against the sphere
            const glm::uvec2 tileMin = tileOf(ndcMin), tileMax = tileOf(ndcMax);
            const Uint sliceMin = SliceOf(depth - radius), sliceMax = SliceOf(depth + radius);
            const float radiusSquare = radius * radius;
            for(Uint s = sliceMin; s <= sliceMax; s++)
            {
                for(Uint ty = tileMin.y; ty <= tileMax.y; ty++)
                {
                    for(Uint tx = tileMin.x; tx <= tileMax.x; tx++)
                    {
                        const Uint cluster = (s * TILES_Y + ty) * TILES_X + tx;
                        const AABB& box = mBounds[cluster];
                        const glm::vec3 offset = glm::clamp(center, box.Min, box.Max) - center;
                        if(glm::dot(offset, offset) > radiusSquare)
                            continue;
                        mPairs.push_back((cluster << 16) | i);
                        mGrid[cluster].y++;
                    }
                }
            }
        }

        // Counting sort: offsets from the counts, then the pairs scatter in light order (each cluster's run stays nearest first)
        Uint offset = 0;
        for(Uint c = 0; c < CLUSTER_COUNT; c++)
        {
            const Uint count = mGrid[c].y;
            mGrid[c].x = offset;
            mCursor[c] = offset;
            offset += count;
            if(count > 0)
            {
                mUsedClusters++;
                mMaxLightsInCluster = std::max(mMaxLightsInCluster, count);
            }
        }
        mIndexCount = offset;
        mIndices.resize((offset + 1u) & ~1u); // The shader reads two indices per uint
        if(offset & 1u)
            mIndices.back() = 0;
        for(const uint32_t pair : mPairs)
            mIndices[mCursor[pair >> 16]++] = static_cast<uint16_t>(pair & 0xFFFFu);

        mBuildMilliseconds = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start).count();
    }

} // namespace Surge
