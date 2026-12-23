// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Surge/Graphics/GI/BVH.hpp"
#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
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

        struct SplitCandidate
        {
            float Waste;
            Uint Box;
            bool operator<(const SplitCandidate& other) const { return Waste < other.Waste; }
        };

        // Half the area of a triangle's own box
        float GetFullBoxArea(const Triangle& triangle)
        {
            Bounds bounds;
            for(const glm::vec3& corner : triangle)
                bounds.Grow(corner);
            return bounds.HalfArea();
        }

        // How much of the box (all or a part of the triangle's own) is there for nothing: its area minus what the triangle covers seen along the
        // axes, which is as small as boxes around ever finer pieces of it get
        float GetWaste(const Triangle& triangle, const Bounds& box)
        {
            const float area = box.HalfArea();
            const float fullArea = GetFullBoxArea(triangle);
            if(fullArea <= 0.0f)
                return 0.0f;
            const glm::vec3 covered = glm::abs(glm::cross(triangle[1] - triangle[0], triangle[2] - triangle[0])) * 0.5f;
            return area - (covered.x + covered.y + covered.z) * (area / fullArea);
        }

        // Where to cut a box: on the coarsest of the scene's halving planes that passes through it, so neighbours are cut in the same place and
        // the build can separate them cleanly. Its middle when they only graze it
        float GetCutPosition(float boxMin, float boxMax, float sceneMin, float sceneSize)
        {
            constexpr float MIN_SHARE = 0.1f; // Thinner slices aren't worth an entry
            const float size = boxMax - boxMin;
            for(float cell = sceneSize * 0.5f; cell > size * 0.25f; cell *= 0.5f)
            {
                const float plane = sceneMin + std::ceil((boxMin - sceneMin) / cell) * cell;
                if(plane > boxMin + size * MIN_SHARE && plane < boxMax - size * MIN_SHARE)
                    return plane;
            }
            return (boxMin + boxMax) * 0.5f;
        }

        // The boxes around the triangle's parts on either side of the plane, inside 'box'. False when one side holds nothing of it
        bool CutBox(const Triangle& triangle, const Bounds& box, int axis, float plane, Bounds& outLeft, Bounds& outRight)
        {
            outLeft = Bounds {};
            outRight = Bounds {};
            for(size_t i = 0; i < triangle.size(); i++)
            {
                const glm::vec3& from = triangle[i];
                const glm::vec3& to = triangle[(i + 1) % triangle.size()];
                if(from[axis] <= plane)
                    outLeft.Grow(from);
                if(from[axis] >= plane)
                    outRight.Grow(from);
                if((from[axis] < plane && to[axis] > plane) || (from[axis] > plane && to[axis] < plane))
                {
                    glm::vec3 crossing = glm::mix(from, to, glm::clamp((plane - from[axis]) / (to[axis] - from[axis]), 0.0f, 1.0f));
                    crossing[axis] = plane;
                    outLeft.Grow(crossing);
                    outRight.Grow(crossing);
                }
            }
            for(Bounds* side : { &outLeft, &outRight })
            {
                side->Min = glm::max(side->Min, box.Min);
                side->Max = glm::min(side->Max, box.Max);
                if(glm::any(glm::greaterThan(side->Min, side->Max)))
                    return false;
            }
            return true;
        }

        // boxes holds one box per triangle and gets the new ones appended. Returns the triangle of every box
        Vector<Uint> CutWastefulBoxes(std::span<const Triangle> triangles, float splitShare, Vector<AABB>& boxes)
        {
            const size_t budget = triangles.size() + static_cast<size_t>(static_cast<float>(triangles.size()) * splitShare);
            boxes.reserve(budget);
            Vector<Uint> owners(triangles.size());
            std::iota(owners.begin(), owners.end(), 0u);
            owners.reserve(budget);

            Bounds scene;
            for(const AABB& box : boxes)
                scene.Grow(Bounds { box.Min, box.Max });

            Vector<SplitCandidate> heap; // The most wasteful box on top
            heap.reserve(budget);
            for(Uint i = 0; i < static_cast<Uint>(triangles.size()); i++)
                heap.push_back({ GetWaste(triangles[i], { boxes[i].Min, boxes[i].Max }), i });
            std::make_heap(heap.begin(), heap.end());

            const glm::vec3 sceneSize = scene.Max - scene.Min;
            const float largestSize = std::max({ sceneSize.x, sceneSize.y, sceneSize.z });
            while(boxes.size() < budget && !heap.empty())
            {
                std::pop_heap(heap.begin(), heap.end());
                const SplitCandidate candidate = heap.back();
                heap.pop_back();
                if(candidate.Waste <= 0.0f)
                    break; // The rest fit tightly

                const Uint owner = owners[candidate.Box];
                const Triangle& triangle = triangles[owner];
                const Bounds box = { boxes[candidate.Box].Min, boxes[candidate.Box].Max };
                const glm::vec3 size = box.Max - box.Min;
                const int axis = size.x > size.y ? (size.x > size.z ? 0 : 2) : (size.y > size.z ? 1 : 2);
                Bounds left;
                Bounds right;
                if(!CutBox(triangle, box, axis, GetCutPosition(box.Min[axis], box.Max[axis], scene.Min[axis], largestSize), left, right))
                    continue;

                const Uint rightBox = static_cast<Uint>(boxes.size());
                boxes[candidate.Box] = AABB(left.Min, left.Max);
                boxes.emplace_back(right.Min, right.Max);
                owners.push_back(owner);
                heap.push_back({ GetWaste(triangle, left), candidate.Box });
                std::push_heap(heap.begin(), heap.end());
                heap.push_back({ GetWaste(triangle, right), rightBox });
                std::push_heap(heap.begin(), heap.end());
            }
            return owners;
        }

        // SAH cost of a ray through the root: a node costs 1, a primitive 1, each as often as a ray through the root hits its box
        float GetCost(const Vector<Node>& nodes)
        {
            float cost = 0.0f;
            for(const Node& node : nodes)
                cost += Bounds { node.Min, node.Max }.HalfArea() * static_cast<float>(std::max(node.Count, 1u));
            const float rootArea = Bounds { nodes[0].Min, nodes[0].Max }.HalfArea();
            return rootArea > 0.0f ? cost / rootArea : 0.0f;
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

    void BuildTriangles(std::span<const Triangle> triangles, Uint maxLeafSize, float splitShare, Vector<Node>& outNodes, Vector<Uint>& outOrder)
    {
        SG_ASSERT(splitShare >= 0.0f, "[BVH] A negative split budget");
        Vector<AABB> boxes;
        boxes.reserve(triangles.size());
        for(const Triangle& triangle : triangles)
        {
            Bounds box;
            for(const glm::vec3& corner : triangle)
                box.Grow(corner);
            boxes.emplace_back(box.Min, box.Max);
        }
        Build(boxes, maxLeafSize, outNodes, outOrder);

        const Vector<Uint> owners = CutWastefulBoxes(triangles, splitShare, boxes);
        SG_ASSERT(owners.size() == boxes.size(), "[BVH] Every box needs its triangle");
        if(boxes.size() == triangles.size())
            return; // Nothing worth a cut

        Vector<Node> cutNodes;
        Vector<Uint> cutOrder;
        Build(boxes, maxLeafSize, cutNodes, cutOrder);
        if(GetCost(cutNodes) >= GetCost(outNodes))
            return;

        outNodes = std::move(cutNodes);
        outOrder.resize(cutOrder.size());
        for(size_t i = 0; i < cutOrder.size(); i++)
            outOrder[i] = owners[cutOrder[i]];
    }
}
