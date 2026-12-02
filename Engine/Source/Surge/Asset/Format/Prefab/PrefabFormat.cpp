// Copyright (c) - SurgeTechnologies - All rights reserved
#include "PrefabFormat.hpp"
#include "Surge/Asset/AssetContext.hpp"
#include "Surge/Asset/Format/BinarySerialization.hpp"
#include "Surge/Asset/Format/Scene/SceneFormat.hpp"
#include "Surge/ECS/Prefab.hpp"

namespace Surge
{
    namespace PrefabBinary
    {
        Uint GetSchemaVersion()
        {
            Uint hash = SceneBinary::GetSchemaVersion();
            for(size_t i = 0; i < sizeof(VERSION); i++)
                hash = (hash ^ static_cast<Byte>(VERSION >> (i * 8))) * 16777619u; // FNV-1a
            return hash;
        }

        void Write(Rapt0R::Writer& writer, const Prefab& prefab)
        {
            writer.Write(prefab.GetRootID());
            SceneBinary::Write(writer, &prefab.GetTemplate());
        }

        Ref<Prefab> Read(Rapt0R::Reader& reader, const SceneContext& context, const String& name)
        {
            UUID rootID = UUID::INVALID;
            if(!reader.Read(rootID))
                return nullptr;

            Ref<Scene> templateScene = Scene::Create(name, context, false);
            if(!SceneBinary::Read(reader, templateScene.Raw()))
                return nullptr;

            if(!templateScene->FindEntityByUUID(rootID))
            {
                Log<Severity::Error>("[PrefabBinary] {}: the root entity is missing!", name);
                return nullptr;
            }
            return Prefab::Create(templateScene, rootID);
        }
    } // namespace PrefabBinary

    Ref<Asset> PrefabFormat::Read(CookedFile& file, const AssetMetadata& metadata, const AssetContext& context) const
    {
        Rapt0R::Reader payload = file.GetPayload();
        Ref<Prefab> prefab = PrefabBinary::Read(payload, context.Scenes, Path(metadata.RelativePath).stem().string());
        if(!prefab)
        {
            Log<Severity::Error>("[PrefabFormat] {} is truncated, corrupted or stale!", metadata.RelativePath);
            return nullptr;
        }
        return prefab.As<Asset>();
    }

    bool PrefabFormat::Write(Rapt0R::Writer& payload, const Asset& asset) const
    {
        PrefabBinary::Write(payload, static_cast<const Prefab&>(asset));
        return !payload.HasError();
    }

} // namespace Surge
