// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "AssetCooker.hpp"

namespace Surge
{
    class AudioCooker final : public AssetCooker
    {
    public:
        virtual bool Cook(const CookContext& context) const override;
        virtual AssetType GetAssetType() const override { return AssetType::AUDIO; }
        virtual Uint GetCookerVersion() const override { return 1; }
        virtual bool RunsOnWorker() const override { return true; } // File reads only: a long music file never holds the frame
    };
}
