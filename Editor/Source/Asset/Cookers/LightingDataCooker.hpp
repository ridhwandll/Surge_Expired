// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "AssetCooker.hpp"

namespace Surge
{
    // (Rid) .slighting (the LightBaker's output) -> .rLIGHTING_DATA. The source already is the payload: validated, then copied
    class LightingDataCooker final : public AssetCooker
    {
    public:
        virtual bool Cook(const CookContext& context) const override;
        virtual AssetType GetAssetType() const override { return AssetType::LIGHTING_DATA; }
        virtual Uint GetCookerVersion() const override { return 1; }
    };
}
