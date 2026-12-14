// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Defines.hpp"
#include "Surge/Core/Vector.hpp"
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

namespace Surge
{
    // Smooth curve through control points (a CameraPathComponent's children): centripetal Catmull-Rom positions (no cusps or loops between
    // unevenly spaced points), squad rotations, sampled by arc length so a dolly moves at an even speed whatever the point spacing.
    // Rebuilt by its user when the points can have moved (cheap: SAMPLES_PER_SEGMENT evaluations per segment), the vectors keep their memory
    class CameraSpline
    {
    public:
        static constexpr Uint SAMPLES_PER_SEGMENT = 16;

        void Clear();
        void AddPoint(const glm::vec3& position, const glm::quat& rotation);
        // Builds the arc length table once every point is added. Closed: the last point runs back into the first
        void Build(bool closed);

        bool IsValid() const { return mPositions.size() >= 2 && !mLengths.empty(); }
        Uint GetPointCount() const { return static_cast<Uint>(mPositions.size()); }
        Uint GetSegmentCount() const;
        float GetLength() const { return mLengths.empty() ? 0.0f : mLengths.back(); }

        // 'distance01' = share of the length (0 = first point, 1 = the end). Needs IsValid()
        void Sample(float distance01, glm::vec3& outPosition, glm::quat& outRotation) const;
        glm::vec3 SamplePosition(float distance01) const;
        // Raw curve parameter (Editor drawing): 'segment' from the point of that index, t in [0, 1]
        glm::vec3 EvaluateSegment(Uint segment, float t) const;

    private:
        glm::vec3 PointAt(int index) const; // Wraps when closed, mirrored past the ends otherwise (a natural end tangent)
        Uint WrapIndex(int index) const;    // Wraps when closed, clamped otherwise
        // Segment and its local parameter at a share of the length
        void Locate(float distance01, Uint& outSegment, float& outT) const;

    private:
        Vector<glm::vec3> mPositions;
        Vector<glm::quat> mRotations;
        Vector<glm::quat> mSquadControls; // squad's inner control quaternion per point
        Vector<float> mLengths;           // Cumulative length at every sample: GetSegmentCount() * SAMPLES_PER_SEGMENT + 1 entries
        bool mClosed = false;
    };

} // namespace Surge
