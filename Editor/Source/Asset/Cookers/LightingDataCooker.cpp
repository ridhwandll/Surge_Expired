// Copyright (c) - SurgeTechnologies - All rights reserved
#include "LightingDataCooker.hpp"
#include "Surge/Asset/Format/BinarySerialization.hpp"
#include "Surge/Asset/Format/LightingData/LightingDataFormat.hpp"
#include "Surge/Utility/Filesystem.hpp"

namespace Surge
{
    bool LightingDataCooker::Cook(const CookContext& context) const
    {
        Vector<Byte> source;
        if(!Filesystem::ReadBinaryFile(context.SourcePath, source) || source.empty())
        {
            Log<Severity::Error>("[LightingDataCooker] Failed to read {}", context.SourcePath.string());
            return false;
        }

        // A source from an older baker or a broken file must not reach the engine: read it fully before writing anything
        Vector<ProbeVolume> volumes;
        Vector<ProbeSH> probes;
        Rapt0R::Reader reader(std::span<const Byte>(source.data(), source.size()));
        if(!LightingDataBinary::Read(reader, volumes, probes))
        {
            Log<Severity::Error>("[LightingDataCooker] {} is corrupt or from another version, bake the lighting again", context.SourcePath.string());
            return false;
        }

        Rapt0R::Writer payload(source.size());
        LightingDataBinary::Write(payload, volumes, probes);
        return context.Write(LightingDataBinary::VERSION, payload);
    }
}
