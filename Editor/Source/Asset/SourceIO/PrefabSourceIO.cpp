// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Asset/SourceIO/PrefabSourceIO.hpp"
#include "Asset/SourceIO/SceneSourceIO.hpp"
#include "Surge/ECS/Prefab.hpp"
#include "Surge/Utility/Filesystem.hpp"
#include <json/json.hpp>

namespace Surge
{
    static constexpr int PREFAB_VERSION = 1;

    String PrefabSourceIO::ToJson(Prefab& prefab)
    {
        nlohmann::json json = nlohmann::json::parse(SceneSourceIO::ToJson(prefab.GetTemplate()), nullptr, false);
        if(json.is_discarded())
            json = nlohmann::json::object();

        json["Version"] = PREFAB_VERSION;
        json["PrefabRoot"] = prefab.GetRootID().Get();
        return json.dump(4);
    }

    Ref<Prefab> PrefabSourceIO::FromJson(const String& json, const String& name, const SceneContext& context)
    {
        const nlohmann::json parsed = nlohmann::json::parse(json, nullptr, false);
        if(parsed.is_discarded() || !parsed.contains("Scene") || !parsed.contains("PrefabRoot"))
        {
            Log<Severity::Error>("[PrefabSourceIO] {}: corrupt or invalid prefab JSON", name);
            return nullptr;
        }

        const UUID rootID(parsed.value("PrefabRoot", 0ULL));
        Ref<Scene> templateScene = Scene::Create(name, context, false);
        if(!SceneSourceIO::FromJson(json, *templateScene))
            return nullptr;

        if(!rootID.IsValid() || !templateScene->FindEntityByUUID(rootID))
        {
            Log<Severity::Error>("[PrefabSourceIO] {}: the root entity is missing", name);
            return nullptr;
        }
        return Prefab::Create(templateScene, rootID);
    }

    bool PrefabSourceIO::Write(Prefab& prefab, const Path& path)
    {
        if(!Filesystem::WriteTextFile(path, ToJson(prefab)))
        {
            Log<Severity::Error>("[PrefabSourceIO] Failed to write {}", path.string());
            return false;
        }
        return true;
    }

    Ref<Prefab> PrefabSourceIO::Read(const Path& path, const SceneContext& context)
    {
        String json;
        if(!Filesystem::ReadTextFile(path, json))
            return nullptr;
        return FromJson(json, path.stem().string(), context);
    }
}
