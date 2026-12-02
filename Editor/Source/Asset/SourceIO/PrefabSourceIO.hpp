// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Memory.hpp"
#include "Surge/Core/Path.hpp"
#include "Surge/Core/String.hpp"

namespace Surge
{
    class Prefab;
    struct SceneContext;

    // JSON prefab source (.sprefab), the Editor's authoring format: { "Version", "PrefabRoot": <UUID>, "Scene": <the template in SceneSourceIO's
    // entity format> }. Every build loads the cooked prefab (PrefabFormat) instead
    namespace PrefabSourceIO
    {
        String ToJson(Prefab& prefab);
        Ref<Prefab> FromJson(const String& json, const String& name, const SceneContext& context); // Null when corrupt or rootless

        bool Write(Prefab& prefab, const Path& path);
        Ref<Prefab> Read(const Path& path, const SceneContext& context);
    }
}
