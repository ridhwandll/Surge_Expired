// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Asset/Format/AssetFormat.hpp"

namespace Rapt0R
{
    class Reader;
}

namespace Surge
{
    class Scene;
    class Entity;

    // SceneBinary (.rSCENE) payload, cooked from (or saved next to) the Editor's .srg JSON source
    // SchemaHash, EntityCount, RuntimeSize (bytes from SchemaHash to the end of the last entity)
    // Per entity    ComponentMask (bit i = i-th entry of SERIALIZABLE_COMPONENTS), then every present component in list order:
    //               its reflected variables in declaration order + the special parts (relationship links as UUIDs, script lists, script fields)
    // Editor section, Editor only (Player builds stop reading before it, an export cuts it off):
    //               LinkCount, per PrefabLinkComponent (EntityUUID, Instance, Source)
    //               InstanceCount, per PrefabInstanceComponent (EntityUUID, ContentHash, Overrides)
    namespace SceneBinary
    {
        inline constexpr uint16_t VERSION = 5; // 3: joint lists, 4: 64 bit component masks (camera tool components), 5: animation events

        // VERSION mixed with the hash of the serializable component layout, the SceneCooker version: a component change re-cooks every scene
        Uint GetSchemaVersion();

        enum class ReadMode : uint8_t
        {
            REPLACE, // outScene is cleared first
            APPEND   // The entities join what outScene has (Scene.Load next to DontDestroyOnLoad trees): links only resolve inside the file
        };

        void Write(Rapt0R::Writer& writer, Scene* scene);
        // Fails on a payload written with another component layout. Reads the editor section only when the AssetManager has editor data enabled.
        // On failure outScene is left without any of the file's entities
        bool Read(Rapt0R::Reader& reader, Scene* outScene, ReadMode mode = ReadMode::REPLACE);

        // RuntimeSize of a scene payload (export: the payload cut to this size has no editor data). False on another layout or a bad size
        bool ReadRuntimeSize(Rapt0R::Reader reader, Uint& outSize);

        // One entity's mask + components, as Write stores it (prefab content hashes)
        void WriteEntity(Rapt0R::Writer& writer, Entity entity);
    }

    class SceneFormat final : public AssetFormat
    {
    public:
        virtual AssetType GetType() const override { return AssetType::SCENE; }
        virtual uint16_t GetFormatVersion() const override { return SceneBinary::VERSION; }
        virtual Ref<Asset> Read(CookedFile& file, const AssetMetadata& metadata, const AssetContext& context) const override;
        virtual bool Write(Rapt0R::Writer& payload, const Asset& asset) const override;
    };

} // namespace Surge
