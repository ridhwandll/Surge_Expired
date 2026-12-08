// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Asset/Format/AssetFormat.hpp"
#include "Surge/Graphics/Lighting/LightingData.hpp"

namespace Rapt0R
{
    class Reader;
}

namespace Surge
{
    // LightingDataBinary (.rLIGHTING_DATA, and the .slighting source the LightBaker writes: the same payload) : volume count, volumes,
    // probe count, probes. The reader validates every count and grid before anything is created
    namespace LightingDataBinary
    {
        inline constexpr uint16_t VERSION = 1;

        void Write(Rapt0R::Writer& writer, const Vector<ProbeVolume>& volumes, const Vector<ProbeSH>& probes);
        bool Read(Rapt0R::Reader& reader, Vector<ProbeVolume>& outVolumes, Vector<ProbeSH>& outProbes);
    }

    class LightingDataFormat final : public AssetFormat
    {
    public:
        virtual AssetType GetType() const override { return AssetType::LIGHTING_DATA; }
        virtual uint16_t GetFormatVersion() const override { return LightingDataBinary::VERSION; }
        virtual Ref<Asset> Read(CookedFile& file, const AssetMetadata& metadata, const AssetContext& context) const override;
        virtual bool Write(Rapt0R::Writer& payload, const Asset& asset) const override;
    };

} // namespace Surge
