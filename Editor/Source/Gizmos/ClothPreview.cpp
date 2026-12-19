// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Gizmos/ClothPreview.hpp"
#include "Surge/ECS/Components/Components.hpp"
#include "Surge/Graphics/HighLevel/Mesh.hpp"
#include <algorithm>
#include <tuple>

namespace Surge
{
    const ClothPreview& ClothPreview::Get(const ClothComponent& cloth, const Mesh& mesh)
    {
        static ClothPreview sPreview;

        // Only what the geometry depends on: dragging a stiffness doesn't rebuild it
        const ClothShapeDesc full = ClothShapeDesc::From(cloth, mesh, glm::mat4(1.0f));
        ClothShapeDesc desc;
        desc.Source = full.Source;
        desc.MeshID = full.MeshID;
        desc.MaterialSlot = full.MaterialSlot;
        desc.PinMode = full.PinMode;
        desc.PinAmount = full.PinAmount;
        if(sPreview.Desc == desc)
            return sPreview;

        sPreview.Desc = desc;
        sPreview.Valid = sPreview.Geometry.Build(desc);

        Vector<glm::uvec2>& edges = sPreview.Edges;
        const Vector<Uint>& triangles = sPreview.Geometry.Triangles;
        edges.clear();
        edges.reserve(triangles.size());
        for(size_t i = 0; i < triangles.size(); i += 3)
        {
            for(size_t corner = 0; corner < 3; corner++)
            {
                const Uint a = triangles[i + corner];
                const Uint b = triangles[i + (corner + 1) % 3];
                edges.emplace_back(std::min(a, b), std::max(a, b));
            }
        }
        std::sort(edges.begin(), edges.end(), [](const glm::uvec2& a, const glm::uvec2& b) { return std::tie(a.x, a.y) < std::tie(b.x, b.y); });
        edges.erase(std::unique(edges.begin(), edges.end()), edges.end());
        return sPreview;
    }

} // namespace Surge
