// Copyright (c) - SurgeTechnologies - All rights reserved
#ifndef GLM_ENABLE_EXPERIMENTAL
#define GLM_ENABLE_EXPERIMENTAL
#endif
#include "Surge/Graphics/Camera/CameraSpline.hpp"
#include <glm/gtx/quaternion.hpp>
#include <algorithm>
#include <cmath>

namespace Surge
{
    namespace
    {
        // Knot spacing of centripetal Catmull-Rom: sqrt of the chord length (alpha 0.5). Kept above 0 so repeated points don't divide by zero
        FORCEINLINE float KnotStep(const glm::vec3& a, const glm::vec3& b)
        {
            return std::max(std::sqrt(glm::length(b - a)), 1e-4f);
        }
    } // namespace

    void CameraSpline::Clear()
    {
        mPositions.clear();
        mRotations.clear();
        mSquadControls.clear();
        mLengths.clear();
    }

    void CameraSpline::AddPoint(const glm::vec3& position, const glm::quat& rotation)
    {
        // Every rotation in the hemisphere of the previous one: squad and slerp then turn the short way between neighbors
        glm::quat q = glm::normalize(rotation);
        if(!mRotations.empty() && glm::dot(mRotations.back(), q) < 0.0f)
            q = -q;

        mPositions.emplace_back(position);
        mRotations.emplace_back(q);
    }

    Uint CameraSpline::GetSegmentCount() const
    {
        const Uint count = GetPointCount();
        if(count < 2)
            return 0;
        return mClosed ? count : count - 1;
    }

    Uint CameraSpline::WrapIndex(int index) const
    {
        const int count = static_cast<int>(mPositions.size());
        SG_ASSERT(count > 0, "[CameraSpline] No points");

        if(mClosed)
            return static_cast<Uint>(((index % count) + count) % count);

        return static_cast<Uint>(std::clamp(index, 0, count - 1));
    }

    glm::vec3 CameraSpline::PointAt(int index) const
    {
        const int count = static_cast<int>(mPositions.size());
        if(mClosed || (index >= 0 && index < count))
            return mPositions[WrapIndex(index)];

        // Past an open end: the neighbor mirrored, so the curve leaves the end point heading straight at its neighbor
        if(index < 0)
            return 2.0f * mPositions[0] - mPositions[1];

        return 2.0f * mPositions[count - 1] - mPositions[count - 2];
    }

    void CameraSpline::Build(bool closed)
    {
        // A closed loop needs 3 points, 2 make the same straight line both ways
        mClosed = closed && mPositions.size() >= 3;
        mLengths.clear();
        mSquadControls.clear();
        if(mPositions.size() < 2)
            return;

        // squad's control quaternion per point, from its neighbors (the ends of an open path use themselves)
        const int count = static_cast<int>(mPositions.size());
        mSquadControls.reserve(mPositions.size());
        for(int i = 0; i < count; i++)
        {
            const glm::quat& current = mRotations[i];
            glm::quat previous = mRotations[WrapIndex(i - 1)];
            glm::quat next = mRotations[WrapIndex(i + 1)];
            if(glm::dot(previous, current) < 0.0f)
                previous = -previous;
            if(glm::dot(next, current) < 0.0f)
                next = -next;
            mSquadControls.emplace_back(glm::intermediate(previous, current, next));
        }

        // Cumulative length at every sample, Sample() inverts it to move at an even speed
        const Uint segments = GetSegmentCount();
        mLengths.reserve(segments * SAMPLES_PER_SEGMENT + 1);
        mLengths.emplace_back(0.0f);
        glm::vec3 previous = mPositions[0];
        for(Uint segment = 0; segment < segments; segment++)
        {
            for(Uint i = 1; i <= SAMPLES_PER_SEGMENT; i++)
            {
                const glm::vec3 point = EvaluateSegment(segment, static_cast<float>(i) / static_cast<float>(SAMPLES_PER_SEGMENT));
                mLengths.emplace_back(mLengths.back() + glm::length(point - previous));
                previous = point;
            }
        }
    }

    glm::vec3 CameraSpline::EvaluateSegment(Uint segment, float t) const
    {
        SG_ASSERT(segment < GetSegmentCount(), "[CameraSpline] Segment out of range");
        const int i = static_cast<int>(segment);
        const glm::vec3 p0 = PointAt(i - 1);
        const glm::vec3 p1 = PointAt(i);
        const glm::vec3 p2 = PointAt(i + 1);
        const glm::vec3 p3 = PointAt(i + 2);

        // Barry-Goldman pyramid of centripetal Catmull-Rom between p1 (t1) and p2 (t2)
        const float t0 = 0.0f;
        const float t1 = t0 + KnotStep(p0, p1);
        const float t2 = t1 + KnotStep(p1, p2);
        const float t3 = t2 + KnotStep(p2, p3);
        const float u = glm::mix(t1, t2, glm::clamp(t, 0.0f, 1.0f));

        const glm::vec3 a1 = ((t1 - u) * p0 + (u - t0) * p1) / (t1 - t0);
        const glm::vec3 a2 = ((t2 - u) * p1 + (u - t1) * p2) / (t2 - t1);
        const glm::vec3 a3 = ((t3 - u) * p2 + (u - t2) * p3) / (t3 - t2);
        const glm::vec3 b1 = ((t2 - u) * a1 + (u - t0) * a2) / (t2 - t0);
        const glm::vec3 b2 = ((t3 - u) * a2 + (u - t1) * a3) / (t3 - t1);
        return ((t2 - u) * b1 + (u - t1) * b2) / (t2 - t1);
    }

    void CameraSpline::Locate(float distance01, Uint& outSegment, float& outT) const
    {
        SG_ASSERT(IsValid(), "[CameraSpline] Locate needs a built spline of 2+ points");
        const float distance = glm::clamp(distance01, 0.0f, 1.0f) * mLengths.back();

        // Last sample at or before 'distance' (binary search: the table is sorted, lengths never decrease)
        const auto it = std::upper_bound(mLengths.begin(), mLengths.end(), distance);
        const size_t sample = std::min(static_cast<size_t>(std::max<ptrdiff_t>(it - mLengths.begin() - 1, 0)), mLengths.size() - 2);
        const float span = mLengths[sample + 1] - mLengths[sample];
        const float fraction = span > 1e-6f ? (distance - mLengths[sample]) / span : 0.0f;

        const float parameter = (static_cast<float>(sample) + fraction) / static_cast<float>(SAMPLES_PER_SEGMENT);
        outSegment = std::min(static_cast<Uint>(parameter), GetSegmentCount() - 1);
        outT = glm::clamp(parameter - static_cast<float>(outSegment), 0.0f, 1.0f);
    }

    glm::vec3 CameraSpline::SamplePosition(float distance01) const
    {
        Uint segment = 0;
        float t = 0.0f;
        Locate(distance01, segment, t);
        return EvaluateSegment(segment, t);
    }

    void CameraSpline::Sample(float distance01, glm::vec3& outPosition, glm::quat& outRotation) const
    {
        Uint segment = 0;
        float t = 0.0f;
        Locate(distance01, segment, t);
        outPosition = EvaluateSegment(segment, t);

        const Uint from = segment;
        const Uint to = WrapIndex(static_cast<int>(segment) + 1);
        glm::quat q2 = mRotations[to];
        glm::quat s2 = mSquadControls[to];
        if(glm::dot(mRotations[from], q2) < 0.0f) // The closing segment of a loop: the last point and the first may sit in opposite hemispheres
        {
            q2 = -q2;
            s2 = -s2;
        }
        outRotation = glm::normalize(glm::squad(mRotations[from], q2, mSquadControls[from], s2, t));
    }

} // namespace Surge
