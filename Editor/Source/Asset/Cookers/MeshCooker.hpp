// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "AssetCooker.hpp"

namespace Surge
{
    class MeshCooker final : public AssetCooker
    {
    public:
        virtual bool Cook(const CookContext& context) const override;
        virtual AssetType GetAssetType() const override { return AssetType::MESH; }
        virtual Uint GetCookerVersion() const override { return 15; }
    };
}

// CookerVersion CHANGELOG:
// 4: embedded (.glb) textures
// 5: skeleton, skin and clips
// 6: overrides from the import settings
// 7: ORM occlusion strength
// 8: occlusion proxy
// 9: generated tangents
// 10: surface types only solid submeshes occlude
// 11: vertex colors
// 12: GI proxy
// 13: glTF data maps marked linear
// 14: Mesh LODs
// 15: LOD error counts the normals
