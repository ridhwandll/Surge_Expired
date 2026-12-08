// Copyright (c) - SurgeTechnologies - All rights reserved
#include "SurgeMath/OcclusionBuffer.hpp"
#include <algorithm>
#include <cfloat>
#include <cmath>

#if defined(__aarch64__) || defined(_M_ARM64)
    #include <arm_neon.h>
    #define SURGE_OCCLUSION_NEON 1
#elif defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64)
    #include <emmintrin.h>
    #define SURGE_OCCLUSION_SSE2 1
#endif

namespace Surge
{
    namespace
    {
        constexpr float EMPTY_DEPTH = FLT_MAX; // No occluder: behind everything
        constexpr float DEPTH_SLACK = 1e-4f;   // Relative: how much nearer a box is assumed than it is (IsVisible)

        // (Rid) The 4 wide float ops the two inner loops need, nothing more
        struct Float4
        {
#if SURGE_OCCLUSION_SSE2
            __m128 V;
            static Float4 Load(const float* p) { return { _mm_loadu_ps(p) }; }
            static Float4 Set(float a) { return { _mm_set1_ps(a) }; }
            static Float4 Set(float a, float b, float c, float d) { return { _mm_setr_ps(a, b, c, d) }; }
            void Store(float* p) const { _mm_storeu_ps(p, V); }
            friend Float4 operator+(Float4 a, Float4 b) { return { _mm_add_ps(a.V, b.V) }; }
            friend Float4 operator*(Float4 a, Float4 b) { return { _mm_mul_ps(a.V, b.V) }; }
            static Float4 Min(Float4 a, Float4 b) { return { _mm_min_ps(a.V, b.V) }; }
            // Lanes where every edge is >= 0 (inside the triangle) take min(depth, z), the others keep depth
            static Float4 SelectInside(Float4 e0, Float4 e1, Float4 e2, Float4 depth, Float4 z)
            {
                const __m128 zero = _mm_setzero_ps();
                const __m128 inside = _mm_and_ps(_mm_and_ps(_mm_cmpge_ps(e0.V, zero), _mm_cmpge_ps(e1.V, zero)), _mm_cmpge_ps(e2.V, zero));
                const __m128 nearer = _mm_min_ps(depth.V, z.V);
                return { _mm_or_ps(_mm_and_ps(inside, nearer), _mm_andnot_ps(inside, depth.V)) };
            }
            static bool AnyGreaterEqual(Float4 a, Float4 b) { return _mm_movemask_ps(_mm_cmpge_ps(a.V, b.V)) != 0; }
#elif SURGE_OCCLUSION_NEON
            float32x4_t V;
            static Float4 Load(const float* p) { return { vld1q_f32(p) }; }
            static Float4 Set(float a) { return { vdupq_n_f32(a) }; }
            static Float4 Set(float a, float b, float c, float d) { const float v[4] = { a, b, c, d }; return { vld1q_f32(v) }; }
            void Store(float* p) const { vst1q_f32(p, V); }
            friend Float4 operator+(Float4 a, Float4 b) { return { vaddq_f32(a.V, b.V) }; }
            friend Float4 operator*(Float4 a, Float4 b) { return { vmulq_f32(a.V, b.V) }; }
            static Float4 Min(Float4 a, Float4 b) { return { vminq_f32(a.V, b.V) }; }
            static Float4 SelectInside(Float4 e0, Float4 e1, Float4 e2, Float4 depth, Float4 z)
            {
                const float32x4_t zero = vdupq_n_f32(0.0f);
                const uint32x4_t inside = vandq_u32(vandq_u32(vcgeq_f32(e0.V, zero), vcgeq_f32(e1.V, zero)), vcgeq_f32(e2.V, zero));
                return { vbslq_f32(inside, vminq_f32(depth.V, z.V), depth.V) };
            }
            static bool AnyGreaterEqual(Float4 a, Float4 b) { return vmaxvq_u32(vcgeq_f32(a.V, b.V)) != 0; }
#else
            float V[4];
            static Float4 Load(const float* p) { return { { p[0], p[1], p[2], p[3] } }; }
            static Float4 Set(float a) { return { { a, a, a, a } }; }
            static Float4 Set(float a, float b, float c, float d) { return { { a, b, c, d } }; }
            void Store(float* p) const { for(int i = 0; i < 4; i++) p[i] = V[i]; }
            friend Float4 operator+(Float4 a, Float4 b) { Float4 r; for(int i = 0; i < 4; i++) r.V[i] = a.V[i] + b.V[i]; return r; }
            friend Float4 operator*(Float4 a, Float4 b) { Float4 r; for(int i = 0; i < 4; i++) r.V[i] = a.V[i] * b.V[i]; return r; }
            static Float4 Min(Float4 a, Float4 b) { Float4 r; for(int i = 0; i < 4; i++) r.V[i] = std::min(a.V[i], b.V[i]); return r; }
            static Float4 SelectInside(Float4 e0, Float4 e1, Float4 e2, Float4 depth, Float4 z)
            {
                Float4 r;
                for(int i = 0; i < 4; i++)
                    r.V[i] = (e0.V[i] >= 0.0f && e1.V[i] >= 0.0f && e2.V[i] >= 0.0f) ? std::min(depth.V[i], z.V[i]) : depth.V[i];
                return r;
            }
            static bool AnyGreaterEqual(Float4 a, Float4 b) { for(int i = 0; i < 4; i++) if(a.V[i] >= b.V[i]) return true; return false; }
#endif
        };
    } // namespace

    void OcclusionBuffer::Begin(const glm::mat4& viewProjection, uint32_t width, uint32_t height)
    {
        mViewProjection = viewProjection;
        // (Rid) An orthographic projection leaves w at 1 (its bottom row is 0, 0, 0, 1): depth has to come from z there
        mPerspective = viewProjection[0][3] != 0.0f || viewProjection[1][3] != 0.0f || viewProjection[2][3] != 0.0f;
        mWidth = std::max(width, 4u);
        mHeight = std::max(height, 4u);
        mStride = (mWidth + 3u) & ~3u;
        mRasterizedTriangles = 0;
        mDepth.assign(static_cast<size_t>(mStride) * mHeight, EMPTY_DEPTH); // Keeps its capacity: no allocation at a constant size
    }

    float OcclusionBuffer::GetDebugShade(uint32_t x, uint32_t y) const
    {
        const float depth = mDepth[static_cast<size_t>(y) * mStride + x];
        if(depth == EMPTY_DEPTH)
            return -1.0f;
        const float nearness = mPerspective ? 1.0f - (-1.0f / depth) / 150.0f : 1.0f - depth; // Bright up close, dim at 150 m
        return std::clamp(nearness, 0.15f, 1.0f);
    }

    void OcclusionBuffer::RasterizeOccluder(const glm::mat4& model, std::span<const glm::vec3> positions, std::span<const uint32_t> indices)
    {
        const glm::mat4 mvp = mViewProjection * model;
        const double scaleX = 0.5 * static_cast<double>(mWidth);
        const double scaleY = 0.5 * static_cast<double>(mHeight);
        // Screen position in pixels + stored depth (see the header), in double: a triangle clipped at the near plane can still reach far off screen
        const auto toScreen = [&](const glm::vec4& clip)
        {
            const double invW = 1.0 / static_cast<double>(clip.w);
            const double depth = mPerspective ? -invW : static_cast<double>(clip.z) * invW;
            return glm::dvec3((static_cast<double>(clip.x) * invW + 1.0) * scaleX, (static_cast<double>(clip.y) * invW + 1.0) * scaleY, depth);
        };

        const size_t vertexCount = positions.size();
        for(size_t i = 0; i + 2 < indices.size(); i += 3)
        {
            if(indices[i] >= vertexCount || indices[i + 1] >= vertexCount || indices[i + 2] >= vertexCount)
                continue;

            const glm::vec4 clip[3] = { mvp * glm::vec4(positions[indices[i]], 1.0f), mvp * glm::vec4(positions[indices[i + 1]], 1.0f),
                                        mvp * glm::vec4(positions[indices[i + 2]], 1.0f) };
            // (Rid) Clipped against the real near plane (Vulkan clip z >= 0, so w >= the camera's near distance), not just in front of the eye:
            // cutting at a tiny w threw the clipped vertices millions of pixels off screen, and the float setup of those huge triangles (the
            // ground under a street level camera) covered random pixels with garbage depth, the flicker of small props standing on it
            const bool behind[3] = { clip[0].z < 0.0f, clip[1].z < 0.0f, clip[2].z < 0.0f };
            const int behindCount = behind[0] + behind[1] + behind[2];
            if(behindCount == 3)
                continue;
            if(behindCount == 0)
            {
                RasterizeTriangle(toScreen(clip[0]), toScreen(clip[1]), toScreen(clip[2]));
                continue;
            }

            // Crosses the near plane: one plane of Sutherland-Hodgman, a quad or a triangle remains
            glm::vec4 polygon[4];
            int count = 0;
            for(int e = 0; e < 3; e++)
            {
                const glm::vec4& a = clip[e];
                const glm::vec4& b = clip[(e + 1) % 3];
                if(!behind[e])
                    polygon[count++] = a;
                if(behind[e] != behind[(e + 1) % 3])
                    polygon[count++] = glm::mix(a, b, a.z / (a.z - b.z));
            }
            const glm::dvec3 s0 = toScreen(polygon[0]);
            for(int v = 1; v + 1 < count; v++)
                RasterizeTriangle(s0, toScreen(polygon[v]), toScreen(polygon[v + 1]));
        }
    }

    void OcclusionBuffer::RasterizeTriangle(const glm::dvec3& a, const glm::dvec3& b, const glm::dvec3& c)
    {
        // Both windings: flip to counter clockwise so the edge functions are positive inside
        double area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
        if(std::abs(area) < 1e-9)
            return;
        const glm::dvec3& v0 = a;
        const glm::dvec3& v1 = area > 0.0 ? b : c;
        const glm::dvec3& v2 = area > 0.0 ? c : b;
        area = std::abs(area);

        // Clamped as doubles first: the casts below must never see values past int range
        const double width = static_cast<double>(mWidth), height = static_cast<double>(mHeight);
        const int minX = static_cast<int>(std::clamp(std::floor(std::min({ v0.x, v1.x, v2.x })), 0.0, width));
        const int maxX = static_cast<int>(std::clamp(std::ceil(std::max({ v0.x, v1.x, v2.x })), -1.0, width - 1.0));
        const int minY = static_cast<int>(std::clamp(std::floor(std::min({ v0.y, v1.y, v2.y })), 0.0, height));
        const int maxY = static_cast<int>(std::clamp(std::ceil(std::max({ v0.y, v1.y, v2.y })), -1.0, height - 1.0));
        if(minX > maxX || minY > maxY)
            return;
        mRasterizedTriangles++;

        // Edge function of edge (p, q) at pixel center (x, y): (q.x - p.x)(y - p.y) - (q.y - p.y)(x - p.x) = A * x + B * y + C
        struct Edge { double A, B, C; };
        const auto makeEdge = [](const glm::dvec3& p, const glm::dvec3& q) { return Edge { p.y - q.y, q.x - p.x, p.x * q.y - p.y * q.x }; };
        Edge edges[3] = { makeEdge(v1, v2), makeEdge(v2, v0), makeEdge(v0, v1) };

        // Depth is affine in screen space (z / w and 1 / w both are): its plane from the barycentrics, before the edges are rescaled
        const double invArea = 1.0 / area;
        const double zA = (edges[0].A * v0.z + edges[1].A * v1.z + edges[2].A * v2.z) * invArea;
        const double zB = (edges[0].B * v0.z + edges[1].B * v1.z + edges[2].B * v2.z) * invArea;
        const double zC = (edges[0].C * v0.z + edges[1].C * v1.z + edges[2].C * v2.z) * invArea;

        // (Rid) Each edge rescaled to a signed distance in pixels: same sign, but the float lanes now hold small numbers (precise near the
        // edge, where the sign matters) instead of products of coordinates that can be millions of pixels large
        for(Edge& e : edges)
        {
            const double length = std::max(std::abs(e.A), std::abs(e.B));
            e.A /= length;
            e.B /= length;
            e.C /= length;
        }

        // (Rid) 4 pixels a step: the row starts on a multiple of 4 (rows are padded). Each row's base is evaluated in double, the pixels
        // from it in float (base + A * x, never accumulated across the row: small after the rescale, so precise where the sign matters).
        // Lanes outside the triangle keep their depth, and the padding past the last column is forced outside: it must stay empty for IsVisible
        const int startX = minX & ~3;
        const int lastGroupX = static_cast<int>(mWidth - 1u) & ~3;
        const Float4 laneOffsets = Float4::Set(0.5f, 1.5f, 2.5f, 3.5f);
        const auto tailLane = [&](int lane) { return lastGroupX + lane < static_cast<int>(mWidth) ? 0.0f : -FLT_MAX; };
        const Float4 tailMask = Float4::Set(tailLane(0), tailLane(1), tailLane(2), tailLane(3));
        const Float4 e0A = Float4::Set(static_cast<float>(edges[0].A)), e1A = Float4::Set(static_cast<float>(edges[1].A));
        const Float4 e2A = Float4::Set(static_cast<float>(edges[2].A)), zAf = Float4::Set(static_cast<float>(zA));
        for(int y = minY; y <= maxY; y++)
        {
            const double py = static_cast<double>(y) + 0.5;
            const Float4 row0 = Float4::Set(static_cast<float>(edges[0].B * py + edges[0].C)), row1 = Float4::Set(static_cast<float>(edges[1].B * py + edges[1].C));
            const Float4 row2 = Float4::Set(static_cast<float>(edges[2].B * py + edges[2].C)), rowZ = Float4::Set(static_cast<float>(zB * py + zC));

            float* row = mDepth.data() + static_cast<size_t>(y) * mStride;
            for(int x = startX; x <= maxX; x += 4)
            {
                const Float4 px = Float4::Set(static_cast<float>(x)) + laneOffsets;
                Float4 w0 = row0 + e0A * px;
                const Float4 w1 = row1 + e1A * px;
                const Float4 w2 = row2 + e2A * px;
                const Float4 z = rowZ + zAf * px;
                if(x == lastGroupX)
                    w0 = w0 + tailMask;
                Float4::SelectInside(w0, w1, w2, Float4::Load(row + x), z).Store(row + x);
            }
        }
    }

    bool OcclusionBuffer::IsVisible(const AABB& box, const glm::mat4& model) const
    {
        const glm::mat4 mvp = mViewProjection * model;
        glm::vec2 rectMin(FLT_MAX), rectMax(-FLT_MAX);
        float nearestDepth = FLT_MAX;
        for(int i = 0; i < 8; i++)
        {
            const glm::vec3 corner = { (i & 1) ? box.Max.x : box.Min.x, (i & 2) ? box.Max.y : box.Min.y, (i & 4) ? box.Max.z : box.Min.z };
            const glm::vec4 clip = mvp * glm::vec4(corner, 1.0f);
            if(clip.z < 0.0f)
                return true; // Reaches past the near plane: it surrounds the eye or crosses the plane, never hidden
            const float invW = 1.0f / clip.w;
            const glm::vec2 ndc = glm::vec2(clip) * invW;
            rectMin = glm::min(rectMin, ndc);
            rectMax = glm::max(rectMax, ndc);
            nearestDepth = std::min(nearestDepth, mPerspective ? -invW : clip.z * invW);
        }

        // One pixel of margin on every side: the rasterizer samples pixel centers, a sliver could slip between them
        const float scaleX = 0.5f * static_cast<float>(mWidth), scaleY = 0.5f * static_cast<float>(mHeight);
        const float width = static_cast<float>(mWidth), height = static_cast<float>(mHeight);
        const int minX = static_cast<int>(std::clamp(std::floor((rectMin.x + 1.0f) * scaleX) - 1.0f, 0.0f, width));
        const int maxX = static_cast<int>(std::clamp(std::ceil((rectMax.x + 1.0f) * scaleX) + 1.0f, -1.0f, width - 1.0f));
        const int minY = static_cast<int>(std::clamp(std::floor((rectMin.y + 1.0f) * scaleY) - 1.0f, 0.0f, height));
        const int maxY = static_cast<int>(std::clamp(std::ceil((rectMax.y + 1.0f) * scaleY) + 1.0f, -1.0f, height - 1.0f));
        if(minX > maxX || minY > maxY)
            return false; // Off screen (the frustum test normally removed it already)

        // (Rid) Visible as soon as one pixel's occluder is at or behind the box's nearest point. The box is pulled a little nearer first
        // (relative: ~1 cm at 100 m), so an occluder lying on the box's face (a prop's own proxy, the ground under it) can't win by a rounding.
        // The padding lanes past maxX are tested too: they only make the answer "visible" more often, never less (the rasterizer keeps
        // the stride padding empty)
        const float boxDepth = nearestDepth - (std::abs(nearestDepth) * DEPTH_SLACK + 1e-7f);
        const Float4 boxDepth4 = Float4::Set(boxDepth);
        const int startX = minX & ~3;
        for(int y = minY; y <= maxY; y++)
        {
            const float* row = mDepth.data() + static_cast<size_t>(y) * mStride;
            for(int x = startX; x <= maxX; x += 4)
            {
                if(Float4::AnyGreaterEqual(Float4::Load(row + x), boxDepth4))
                    return true;
            }
        }
        return false;
    }

} // namespace Surge
