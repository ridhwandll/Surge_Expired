// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "SurgeMath/AABB.hpp"
#include <glm/glm.hpp>
#include <cstdint>
#include <span>
#include <vector>

namespace Surge
{
    /*
    * OcclusionBuffer
    * (Rid) A small CPU depth buffer for software occlusion culling (GeometryPass, OcclusionSettings). Each frame: Begin() with the view
    * projection, RasterizeOccluder() for the largest occluders on screen (cooked low poly proxies, Mesh::GetOccluder), then IsVisible()
    * for every submesh that passed the frustum test. A box is hidden only when every pixel of its screen rectangle holds an occluder nearer
    * than the box's nearest point, so the test is conservative: it can keep a hidden object, never drop a visible one (as long as the
    * proxies stay inside their meshes, which the cooker's simplification keeps within a small error).
    * Depth is -1 / w with a perspective camera (the same relative float precision at every distance: post projection z packs everything
    * past 50 m into the last 0.1% of [0, 1], where a prop's own front face and its box's nearest corner compared by rounding), z / w with an
    * orthographic one: smaller = nearer in both, FLT_MAX = empty. Triangles are clipped at the near plane, set up in double (clipped
    * triangles still reach far off screen) and filled 4 pixels at a time in float (SSE2 on x64, NEON on arm64, scalar otherwise), rows
    * padded to 4. No allocation after the first frame at a size
    */
    class OcclusionBuffer
    {
    public:
        void Begin(const glm::mat4& viewProjection, uint32_t width, uint32_t height); // Clears to far, width/height >= 4

        // Triangles of a mesh space proxy (positions + 3 indices per triangle), drawn with model * the view projection.
        // Triangles crossing the near plane are clipped, both faces are drawn
        void RasterizeOccluder(const glm::mat4& model, std::span<const glm::vec3> positions, std::span<const uint32_t> indices);

        // False only when the box (in the space of model) is fully behind the occluders drawn so far
        bool IsVisible(const AABB& box, const glm::mat4& model) const;

        uint32_t GetWidth() const { return mWidth; }
        uint32_t GetHeight() const { return mHeight; }
        uint32_t GetRasterizedTriangles() const { return mRasterizedTriangles; }
        float GetDebugShade(uint32_t x, uint32_t y) const; // Debug view: -1 = no occluder, else 0.15 (far) - 1 (near)

    private:
        void RasterizeTriangle(const glm::dvec3& a, const glm::dvec3& b, const glm::dvec3& c); // Screen space x, y + stored depth

    private:
        glm::mat4 mViewProjection = glm::mat4(1.0f);
        uint32_t mWidth = 0;
        uint32_t mHeight = 0;
        uint32_t mStride = 0; // Width rounded up to 4
        uint32_t mRasterizedTriangles = 0;
        bool mPerspective = true;
        std::vector<float> mDepth;
    };

} // namespace Surge
