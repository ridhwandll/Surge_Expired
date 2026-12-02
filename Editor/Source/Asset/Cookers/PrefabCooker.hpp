// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "AssetCooker.hpp"
#include "Surge/Asset/Format/Prefab/PrefabFormat.hpp"

namespace Surge
{
    class PrefabCooker final : public AssetCooker
    {
    public:
        virtual bool Cook(const CookContext& context) const override;
        virtual AssetType GetAssetType() const override { return AssetType::PREFAB; }
        virtual Uint GetCookerVersion() const override { return PrefabBinary::GetSchemaVersion(); }
    };
}
