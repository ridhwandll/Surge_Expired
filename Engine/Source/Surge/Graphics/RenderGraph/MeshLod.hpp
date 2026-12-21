// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Graphics/RenderGraph/FrameBlackboard.hpp"
#include <algorithm>
#include <cmath>

namespace Surge
{
    // (Rid) Picks a submesh's level of detail (SubmeshLod, LodSettings): the simplest copy whose Error, seen from the frame's camera, covers
    // at most MaxPixelError pixels. Made once per pass and frame; a pick is a few multiplies and one square root, only for submeshes with copies
    class MeshLodPicker
    {
    public:
        explicit MeshLodPicker(const FrameBlackboard& blackBoard)
        {
            const LodSettings& settings = blackBoard.Settings.Lod;
            const FrameCamera& camera = blackBoard.Camera;
            mEnabled = settings.Enable;
            mForcedLod = settings.ForceLod;
            mEye = camera.Position;
            mPerspective = camera.Projection[3][3] == 0.0f; // Orthographic projections keep w = 1

            // Pixels one world unit covers at distance 1 (perspective: Projection[1][1] = 1 / tan(fov / 2)) or anywhere (orthographic: 2 / height).
            // The output's height, not the scene's: below full render scale a copy shows up a little later than it could
            const float pixelsPerUnit = std::max(camera.ScreenHeight * std::abs(camera.Projection[1][1]) * 0.5f, 1e-6f);
            mAllowedError = settings.MaxPixelError / pixelsPerUnit;
            mMinSize = settings.Enable && settings.MinPixelSize > 0.0f ? settings.MinPixelSize / pixelsPerUnit : 0.0f;
        }

        // Whether its bounding sphere is narrower on screen than MinPixelSize: then neither it nor its shadow is drawn. Off with LODs or at 0.
        // The sphere is never smaller than what it holds, so a thin pole keeps its length and stays
        bool IsTooSmall(const AABB& bounds, const glm::mat4& transform) const
        {
            if(!(mMinSize > 0.0f))
                return false;

            const float diameter = glm::length(bounds.Max - bounds.Min) * GetLargestScale(transform);
            if(!mPerspective)
                return diameter < mMinSize;
            const glm::vec3 center = glm::vec3(transform * glm::vec4((bounds.Min + bounds.Max) * 0.5f, 1.0f));
            return diameter < mMinSize * glm::length(center - mEye);
        }

        // bounds/transform: what culled the submesh (its own box and world matrix, or a skinned mesh's pose box and entity matrix)
        Uint Pick(const Submesh& submesh, const AABB& bounds, const glm::mat4& transform) const
        {
            const SubmeshLods& lods = submesh.Lods;
            if(lods.Count == 0 || !mEnabled)
                return 0;
            if(mForcedLod >= 0)
                return std::min(static_cast<Uint>(mForcedLod), lods.Count);

            // The longest axis: the error grows with the largest scale
            const float scale = GetLargestScale(transform);
            if(!(scale > 0.0f))
                return 0;

            float allowed = mAllowedError / scale; // In the submesh's vertex units
            if(mPerspective)
            {
                // To the nearest point the bounding sphere allows: never closer than the submesh can be. Inside it = full detail
                const glm::vec3 center = glm::vec3(transform * glm::vec4((bounds.Min + bounds.Max) * 0.5f, 1.0f));
                const float radius = glm::length(bounds.Max - bounds.Min) * 0.5f * scale;
                const float distance = glm::length(center - mEye) - radius;
                if(!(distance > 0.0f))
                    return 0;
                allowed *= distance;
            }

            for(Uint lod = lods.Count; lod > 0; lod--)
            {
                if(lods.Levels[lod - 1].Error <= allowed)
                    return lod;
            }
            return 0;
        }

    private:
        static float GetLargestScale(const glm::mat4& transform)
        {
            const glm::mat3 basis(transform);
            return std::sqrt(std::max({ glm::dot(basis[0], basis[0]), glm::dot(basis[1], basis[1]), glm::dot(basis[2], basis[2]) }));
        }

        glm::vec3 mEye = {};
        float mAllowedError = 0.0f; // World units at distance 1
        float mMinSize = 0.0f;      // Smallest bounding sphere diameter drawn, world units at distance 1 (0 = all)
        int mForcedLod = -1;
        bool mEnabled = false;
        bool mPerspective = true;
    };

} // namespace Surge
