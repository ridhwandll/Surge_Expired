// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Surge/Graphics/GI/BVH.hpp"
#include <algorithm>
#include <array>
#include <cfloat>
#include <numeric>

namespace Surge::BVH
{
    namespace
    {
        constexpr Uint BIN_COUNT = 12;
        constexpr Uint FORCED_SPLIT_SIZE = 16; // Bigger nodes are split even where SAH prefers a leaf (many primitives in one box)

        struct Bounds
        {
            glm::vec3 Min = glm::vec3(FLT_MAX);
            glm::vec3 Max = glm::vec3(-FLT_MAX);

            void Grow(const glm::vec3& point)
            {
                Min = glm::min(Min, point);
                Max = glm::max(Max, point);
            }
            void Grow(const Bounds& other)
            {
                Min = glm::min(Min, other.Min);
                Max = glm::max(Max, other.Max);
            }
            float HalfArea() const
            {
                const glm::vec3 extent = glm::max(Max - Min, glm::vec3(0.0f));
                return extent.x * extent.y + extent.y * extent.z + extent.z * extent.x;
            }
        };

        struct Work
        {
            Uint NodeIndex;
            Uint Depth;
        };

        // The same expression sorts the primitives into bins and partitions them: both sides of the chosen split are never empty
        Uint GetBin(float centroid, float minCentroid, float scale)
        {
            return std::min(BIN_COUNT - 1, static_cast<Uint>((centroid - minCentroid) * scale));
        }
    }

    void Build(std::span<const AABB> primitives, Uint maxLeafSize, Vector<Node>& outNodes, Vector<Uint>& outOrder)
    {
        SG_ASSERT(maxLeafSize > 0, "[BVH] A leaf needs room for a primitive");
        outNodes.clear();
        const Uint count = static_cast<Uint>(primitives.size());
        outOrder.resize(count);
        std::iota(outOrder.begin(), outOrder.end(), 0u);
        if(count == 0)
            return;

        Vector<glm::vec3> centroids(count);
        for(Uint i = 0; i < count; i++)
            centroids[i] = (primitives[i].Min + primitives[i].Max) * 0.5f;

        outNodes.reserve(static_cast<size_t>(count) * 2);
        outNodes.push_back(Node { glm::vec3(0.0f), 0, glm::vec3(0.0f), count });
        Vector<Work> work;
        work.push_back({ 0, 0 });
        while(!work.empty())
        {
            const Work item = work.back();
            work.pop_back();
            const Uint first = outNodes[item.NodeIndex].LeftFirst;
            const Uint primitiveCount = outNodes[item.NodeIndex].Count;

            Bounds bounds;
            Bounds centroidBounds;
            for(Uint i = first; i < first + primitiveCount; i++)
            {
                const AABB& box = primitives[outOrder[i]];
                bounds.Grow(box.Min);
                bounds.Grow(box.Max);
                centroidBounds.Grow(centroids[outOrder[i]]);
            }
            outNodes[item.NodeIndex].Min = bounds.Min;
            outNodes[item.NodeIndex].Max = bounds.Max;
            if(primitiveCount <= maxLeafSize || item.Depth >= MAX_DEPTH)
                continue;

            // Cheapest binned split over the three axes: area * primitives on each side
            int bestAxis = -1;
            Uint bestSplit = 0;
            float bestCost = FLT_MAX;
            const glm::vec3 extent = centroidBounds.Max - centroidBounds.Min;
            for(int axis = 0; axis < 3; axis++)
            {
                if(extent[axis] <= 1e-9f)
                    continue;

                std::array<Bounds, BIN_COUNT> bins;
                std::array<Uint, BIN_COUNT> binCounts = {};
                const float scale = static_cast<float>(BIN_COUNT) / extent[axis];
                for(Uint i = first; i < first + primitiveCount; i++)
                {
                    const Uint bin = GetBin(centroids[outOrder[i]][axis], centroidBounds.Min[axis], scale);
                    binCounts[bin]++;
                    bins[bin].Grow(primitives[outOrder[i]].Min);
                    bins[bin].Grow(primitives[outOrder[i]].Max);
                }

                // Split i puts bins 0..i on the left
                std::array<float, BIN_COUNT - 1> leftCost = {};
                std::array<float, BIN_COUNT - 1> rightCost = {};
                std::array<Uint, BIN_COUNT - 1> leftCount = {};
                std::array<Uint, BIN_COUNT - 1> rightCount = {};
                Bounds left;
                Bounds right;
                Uint leftSum = 0;
                Uint rightSum = 0;
                for(Uint i = 0; i < BIN_COUNT - 1; i++)
                {
                    leftSum += binCounts[i];
                    left.Grow(bins[i]);
                    leftCount[i] = leftSum;
                    leftCost[i] = leftSum > 0 ? left.HalfArea() * static_cast<float>(leftSum) : 0.0f;

                    const Uint j = BIN_COUNT - 1 - i;
                    rightSum += binCounts[j];
                    right.Grow(bins[j]);
                    rightCount[j - 1] = rightSum;
                    rightCost[j - 1] = rightSum > 0 ? right.HalfArea() * static_cast<float>(rightSum) : 0.0f;
                }
                for(Uint i = 0; i < BIN_COUNT - 1; i++)
                {
                    if(leftCount[i] == 0 || rightCount[i] == 0)
                        continue;
                    const float cost = leftCost[i] + rightCost[i];
                    if(cost < bestCost)
                    {
                        bestCost = cost;
                        bestAxis = axis;
                        bestSplit = i;
                    }
                }
            }

            // A leaf when splitting doesn't pay (a traversal step costs about one primitive test), unless it is too big
            const float parentArea = bounds.HalfArea();
            const float splitCost = bestAxis >= 0 && parentArea > 0.0f ? 1.0f + bestCost / parentArea : FLT_MAX;
            if(primitiveCount <= FORCED_SPLIT_SIZE && splitCost >= static_cast<float>(primitiveCount))
                continue;

            Uint middle = first + primitiveCount / 2; // Every centroid in one point: halve the list
            if(bestAxis >= 0)
            {
                const float scale = static_cast<float>(BIN_COUNT) / extent[bestAxis];
                const float minCentroid = centroidBounds.Min[bestAxis];
                const auto split = std::partition(outOrder.begin() + first, outOrder.begin() + first + primitiveCount, [&](Uint primitive) {
                    return GetBin(centroids[primitive][bestAxis], minCentroid, scale) <= bestSplit;
                });
                middle = static_cast<Uint>(split - outOrder.begin());
            }
            SG_ASSERT(middle > first && middle < first + primitiveCount, "[BVH] A split left one side empty");

            const Uint leftIndex = static_cast<Uint>(outNodes.size());
            outNodes.push_back(Node { glm::vec3(0.0f), first, glm::vec3(0.0f), middle - first });
            outNodes.push_back(Node { glm::vec3(0.0f), middle, glm::vec3(0.0f), first + primitiveCount - middle });
            outNodes[item.NodeIndex].LeftFirst = leftIndex;
            outNodes[item.NodeIndex].Count = 0;
            work.push_back({ leftIndex, item.Depth + 1 });
            work.push_back({ leftIndex + 1, item.Depth + 1 });
        }
    }
}
