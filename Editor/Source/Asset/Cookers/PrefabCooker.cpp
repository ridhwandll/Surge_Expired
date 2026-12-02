// Copyright (c) - SurgeTechnologies - All rights reserved
#include "PrefabCooker.hpp"
#include "Surge/Core/Core.hpp"
#include "Surge/ECS/Prefab.hpp"
#include "Surge/Asset/Format/BinarySerialization.hpp"
#include "Asset/SourceIO/PrefabSourceIO.hpp"

namespace Surge
{
    bool PrefabCooker::Cook(const CookContext& context) const
    {
        // Built like opening it does, which loads the assets it references
        Ref<Prefab> prefab = PrefabSourceIO::Read(context.SourcePath, Core::GetSceneContext());
        if(!prefab)
        {
            Log<Severity::Error>("[PrefabCooker] Failed to read prefab: {}", context.SourcePath.string());
            return false;
        }

        Rapt0R::Writer payload(16 * 1024);
        PrefabBinary::Write(payload, *prefab);
        return context.Write(PrefabBinary::VERSION, payload);
    }
}
