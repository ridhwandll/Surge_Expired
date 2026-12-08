// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Defines.hpp"
#include "Surge/Core/Vector.hpp"
#include "Surge/Graphics/Renderer/Lights.hpp"
#include "SurgeMath/AABB.hpp"
#include <glm/glm.hpp>
#include <span>

namespace Surge
{
    /*
    * LightClusters: Clustered Forward+ light binning (Full PBR, desktop), owned by GeometryPass
    *
    * (Rid) The view frustum is cut into TILES_X * TILES_Y screen tiles and SLICES exponential depth slices. Every frame Build() bins the
    * bounding sphere of each point/spot light into the clusters it touches, on the CPU, like the rest of the light culling: no compute
    * pass, no barrier, same frame. A Full PBR pixel then finds its cluster from gl_FragCoord + its view depth and loops only that list.
    *
    * Output (uploaded by GeometryPass): Grid = (first index, count) per cluster, Indices = 16 bit light indices, each cluster's run
    * in the order the lights were handed in (nearest first). The cluster boxes are rebuilt only when the projection, the target size or
    * the slice range changes; a frame allocates nothing once the vectors reached their size
    */
    class LightClusters
    {
    public:
        static constexpr Uint TILES_X = 16;
        static constexpr Uint TILES_Y = 9;
        static constexpr Uint SLICES = 24;
        static constexpr Uint CLUSTER_COUNT = TILES_X * TILES_Y * SLICES;
        static constexpr Uint MAX_LIGHTS = 1024; // Point + spot lights per frame, LightingSettings::MaxLights is clamped to it
        static_assert(CLUSTER_COUNT <= 0xFFFF && MAX_LIGHTS <= 0xFFFF, "A binned pair packs the cluster and the light into 16 bits each");

        struct ViewDesc
        {
            glm::mat4 View;
            glm::mat4 Projection;  // Unjittered, Vulkan NDC (Y flipped), perspective or orthographic
            glm::uvec2 TargetSize; // Main pass size in pixels (render scale applied)
            float Near;
            float Far;
            float ClusterDistance; // The slices cover [Near, ClusterDistance], farther pixels use the last slice
            bool HeatMap;
        };

        void Build(const ViewDesc& view, std::span<const Light> lights);

        const Vector<glm::uvec2>& GetGrid() const { return mGrid; }
        const Vector<uint16_t>& GetIndices() const { return mIndices; } // Even sized (two per uint in the shader)
        const ClusterUBO& GetParams() const { return mParams; }
        Uint GetIndexCount() const { return mIndexCount; }
        Uint GetUsedClusters() const { return mUsedClusters; }
        Uint GetMaxLightsInCluster() const { return mMaxLightsInCluster; }
        float GetBuildMilliseconds() const { return mBuildMilliseconds; }

    private:
        void UpdateBounds(const ViewDesc& view);
        Uint SliceOf(float viewDepth) const;

    private:
        Vector<AABB> mBounds;        // View space box of every cluster, CLUSTER_COUNT
        Vector<uint32_t> mPairs;     // (cluster << 16) | light, the binning pass's output
        Vector<Uint> mCursor;        // Scatter cursor per cluster
        Vector<glm::uvec2> mGrid;    // (first index, count) per cluster
        Vector<uint16_t> mIndices;
        ClusterUBO mParams = {};

        // What mBounds were built for
        glm::mat4 mBoundsProjection = glm::mat4(0.0f);
        glm::uvec2 mBoundsSize = { 0, 0 };
        glm::vec3 mBoundsRange = { 0.0f, 0.0f, 0.0f }; // Near, far, cluster distance
        glm::vec2 mTileSize = { 1.0f, 1.0f };          // Pixels

        // Stats
        Uint mIndexCount = 0;
        Uint mUsedClusters = 0;
        Uint mMaxLightsInCluster = 0;
        float mBuildMilliseconds = 0.0f;
    };

} // namespace Surge
