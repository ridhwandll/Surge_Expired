// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Physics/Cloth.hpp"

namespace Surge
{
    // What a cloth simulates, without simulating it: the Inspector's vertex count and the selected cloth's gizmo
    struct ClothPreview
    {
        ClothShapeDesc Desc;
        ClothGeometry Geometry;
        Vector<glm::uvec2> Edges; // Simulated vertices, every edge once
        bool Valid = false;       // Has something to simulate

        // Kept for the last cloth asked for, rebuilt when its mesh, slot or pins change. Valid until the next call
        static const ClothPreview& Get(const ClothComponent& cloth, const Mesh& mesh);
    };

} // namespace Surge
