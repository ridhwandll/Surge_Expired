// Copyright (c) - SurgeTechnologies - All rights reserved
#include "LightingDataFormat.hpp"
#include "Surge/Asset/Format/BinarySerialization.hpp"
#include "Surge/Asset/Format/CookedFile.hpp"
#include "Surge/Asset/AssetContext.hpp"

namespace Surge
{
    SURGE_RAPTOR_RAW(ProbeVolume, 80);
    SURGE_RAPTOR_RAW(ProbeSH, 48);

    namespace LightingDataBinary
    {
        void Write(Rapt0R::Writer& writer, const Vector<ProbeVolume>& volumes, const Vector<ProbeSH>& probes)
        {
            writer.Write(volumes, probes);
        }

        bool Read(Rapt0R::Reader& reader, Vector<ProbeVolume>& outVolumes, Vector<ProbeSH>& outProbes)
        {
            if(!reader.Read(outVolumes, outProbes))
                return false;

            // (Rid) A stale or corrupt file must never index past the probes: every grid is checked against the array once
            if(!LightingData::IsValid(outVolumes, outProbes.size()))
            {
                reader.SetError(Rapt0R::ErrorCode::CORRUPT_DATA);
                return false;
            }
            return true;
        }
    }

    Ref<Asset> LightingDataFormat::Read(CookedFile& file, const AssetMetadata& metadata, const AssetContext& context) const
    {
        Vector<ProbeVolume> volumes;
        Vector<ProbeSH> probes;
        Rapt0R::Reader payload = file.GetPayload();
        if(!LightingDataBinary::Read(payload, volumes, probes))
        {
            Log<Severity::Error>("[LightingDataFormat] {} is corrupt or from another version, bake the lighting again", metadata.RelativePath);
            return nullptr;
        }

        SG_ASSERT(context.Renderer_, "[LightingDataFormat] Probes need the Renderer for their storage buffer");
        return LightingData::Create(*context.Renderer_, std::move(volumes), std::move(probes)).As<Asset>();
    }

    bool LightingDataFormat::Write(Rapt0R::Writer& payload, const Asset& asset) const
    {
        const LightingData& data = static_cast<const LightingData&>(asset);
        LightingDataBinary::Write(payload, data.GetVolumes(), data.GetProbes());
        return !payload.HasError();
    }

} // namespace Surge
