// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Defines.hpp"
#include "SurgeMath/AABB.hpp"
#include "Surge/Core/Vector.hpp"
#include <glm/glm.hpp>
#include <array>
#include <span>

namespace Surge::BVH
{
    // (Rid) A node of a bounding volume hierarchy as the GI tracer reads it (BVH.glsli, std430, 32 bytes). Count 0 = an inner node, its
    // children are LeftFirst and LeftFirst + 1. A leaf holds Count primitives from LeftFirst on, in the builder's order (outOrder)
    struct Node
    {
        glm::vec3 Min;
        Uint LeftFirst;
        glm::vec3 Max;
        Uint Count;
    };
    static_assert(sizeof(Node) == 32, "'BVH::Node' is mirrored by BVH.glsli (std430)");

    inline constexpr Uint MAX_DEPTH = 30; // Deeper nodes become leaves: BVH.glsli's traversal stack holds 32

    // Binned SAH build over the primitives' bounds, node 0 is the root (none for no primitives). outOrder[i]: the primitive in leaf slot i
    void Build(std::span<const AABB> primitives, Uint maxLeafSize, Vector<Node>& outNodes, Vector<Uint>& outOrder);

    // Build over triangles. The box of a large or slanted triangle is mostly empty and every ray through it pays for nothing, so the most
    // wasteful boxes are cut in two, both halves around their part of the triangle, for up to 'splitShare' (0.25 = a quarter) more leaf slots:
    // outOrder then names a cut triangle more than once. Only kept where the tree is cheaper by its SAH cost: buildings and streets gain up to
    // a third less work per ray, small props made of even triangles would only get deeper
    using Triangle = std::array<glm::vec3, 3>;
    void BuildTriangles(std::span<const Triangle> triangles, Uint maxLeafSize, float splitShare, Vector<Node>& outNodes, Vector<Uint>& outOrder);
}
