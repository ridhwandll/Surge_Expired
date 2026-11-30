// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Scripting/ScriptIndex.hpp"
#include "Asset/AssetDatabase.hpp"
#include "Surge/Core/Core.hpp"
#include "Surge/Utility/Filesystem.hpp"
#include <algorithm>
#include <unordered_map>

namespace Surge
{
    void ScriptIndex::Refresh(const BufferProvider& buffers)
    {
        std::unordered_map<AssetID, Script> previous;
        previous.reserve(mScripts.size());
        for(Script& script : mScripts)
            previous.emplace(script.ID, std::move(script));
        mScripts.clear();

        AssetManager* assetManager = Core::GetAssetManager();
        for(const auto& [id, metadata] : assetManager->GetRegistryMap())
        {
            if(metadata.Type != AssetType::SCRIPT || !metadata.IsValid())
                continue;

            Script script;
            script.ID = id;
            script.RelativePath = metadata.RelativePath;
            if(buffers && buffers(id, script.Source))
                script.FromBuffer = true;
            else
            {
                const Path path = AssetDatabase::Get().GetAbsolutePath(metadata.RelativePath);
                script.ModTime = AssetDatabase::GetFileModTime(path);
                const auto cached = previous.find(id);
                if(cached != previous.end() && !cached->second.FromBuffer && cached->second.ModTime == script.ModTime && cached->second.RelativePath == script.RelativePath)
                {
                    mScripts.push_back(std::move(cached->second)); // Unchanged on disk
                    continue;
                }
                if(script.ModTime == 0 || !Filesystem::ReadTextFile(path, script.Source)) // ReadTextFile drops the \r
                    continue;
            }
            script.Symbols = LuaSymbols::Parse(script.Source);
            mScripts.push_back(std::move(script));
        }
        std::sort(mScripts.begin(), mScripts.end(), [](const Script& a, const Script& b) { return a.RelativePath < b.RelativePath; });
    }

    const ScriptIndex::Script* ScriptIndex::Find(AssetID id) const
    {
        for(const Script& script : mScripts)
        {
            if(script.ID == id)
                return &script;
        }
        return nullptr;
    }
} // namespace Surge
