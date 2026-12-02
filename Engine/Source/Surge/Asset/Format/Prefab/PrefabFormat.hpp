// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Asset/Format/AssetFormat.hpp"

namespace Rapt0R
{
    class Reader;
}

namespace Surge
{
    class Prefab;
    struct SceneContext;

    // PrefabBinary (.rPREFAB) payload, cooked from (or saved next to) the Editor's .sprefab JSON source
    // RootID, then a SceneBinary payload of the template (schema hash, entity count, entities)
    namespace PrefabBinary
    {
        inline constexpr uint16_t VERSION = 1;

        // VERSION mixed with SceneBinary's schema: a component change re-cooks every prefab, like every scene
        Uint GetSchemaVersion();

        void Write(Rapt0R::Writer& writer, const Prefab& prefab);
        Ref<Prefab> Read(Rapt0R::Reader& reader, const SceneContext& context, const String& name); // Null on a corrupt/stale payload
    }

    class PrefabFormat final : public AssetFormat
    {
    public:
        virtual AssetType GetType() const override { return AssetType::PREFAB; }
        virtual uint16_t GetFormatVersion() const override { return PrefabBinary::VERSION; }
        virtual Ref<Asset> Read(CookedFile& file, const AssetMetadata& metadata, const AssetContext& context) const override;
        virtual bool Write(Rapt0R::Writer& payload, const Asset& asset) const override;
    };

} // namespace Surge
