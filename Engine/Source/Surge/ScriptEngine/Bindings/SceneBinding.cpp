// Copyright (c) - SurgeTechnologies - All rights reserved
#include "SceneBinding.hpp"
#include "Surge/ScriptEngine/Lua.hpp"
#include "Surge/ScriptEngine/ScriptEngine.hpp"
#include "Surge/Core/Core.hpp"
#include "Surge/Core/Client.hpp"
#include "Surge/Asset/AssetManager.hpp"
#include "Surge/ECS/Scene.hpp"
#include "Surge/ECS/Prefab.hpp"
#include "Surge/Physics/Physics.hpp"

namespace Surge::ScriptBinding
{
    static AssetID sPendingScene = AssetID(AssetID::INVALID);

    // The scene scripts run in (owned by the client)
    static Scene* RuntimeScene()
    {
        Client* client = Core::GetClient();
        if(!client)
            return nullptr;
        Ref<Scene> scene = client->GetRuntimeScene(); // The client keeps its own reference, the pointer stays valid
        return scene ? scene.Raw() : nullptr;
    }

    static sol::object EntityOrNil(sol::this_state s, Entity entity)
    {
        return entity ? sol::make_object(s, entity) : sol::make_object(s, sol::lua_nil);
    }

    void BindScene(void* luaState)
    {
        sol::state_view& lua = *static_cast<sol::state_view*>(luaState);

        // Time: scaled by Time.SetTimeScale (physics and script delta time), "Unscaled" variants follow the real clock
        sol::table time = lua.create_named_table("Time");
        time["GetDeltaTime"] = []() { return Core::GetScriptEngine()->GetDeltaTime(); };
        time["GetUnscaledDeltaTime"] = []() { return Core::GetScriptEngine()->GetUnscaledDeltaTime(); };
        time["GetTime"] = []() { return Core::GetScriptEngine()->GetTime(); };
        time["GetUnscaledTime"] = []() { return Core::GetScriptEngine()->GetUnscaledTime(); };
        time["GetFrameCount"] = []() { return static_cast<lua_Integer>(Core::GetScriptEngine()->GetFrameCount()); };
        time["GetFixedDeltaTime"] = []() { return Core::GetPhysics()->GetFixedTimestep(); };
        time["GetTimeScale"] = &Core::GetTimeScale;
        time["SetTimeScale"] = &Core::SetTimeScale;

        // Scene: the running scene
        sol::table scene = lua.create_named_table("Scene");
        scene["FindEntity"] = [](const String& name, sol::this_state s) -> sol::object {
            Scene* runtime = RuntimeScene();
            return runtime ? EntityOrNil(s, runtime->GetEntityByName(name)) : sol::make_object(s, sol::lua_nil);
        };
        scene["CreateEntity"] = [](const String& name, sol::this_state s) -> sol::object {
            Entity entity;
            if(Scene* runtime = RuntimeScene())
                runtime->CreateEntity(entity, name);
            return EntityOrNil(s, entity);
        };
        // A copy of a prefab asset in the running scene: its root entity, nil when the path is not a prefab. Its scripts ran OnCreate already
        scene["Instantiate"] = [](const String& prefabPath, sol::optional<glm::vec3> position, sol::optional<glm::vec3> rotation, sol::optional<Entity> parent,
                                  sol::this_state s) -> sol::object {
            Scene* runtime = RuntimeScene();
            if(!runtime)
                return sol::make_object(s, sol::lua_nil);

            AssetManager* am = Core::GetAssetManager();
            const AssetID id = am->GetIDFromPath(prefabPath);
            if(!id.IsValid() || am->GetMetadata(id).Type != AssetType::PREFAB)
            {
                Log<Severity::Warn>("[ScriptEngine] Scene.Instantiate: '{}' is not a prefab asset (paths are relative to the Assets folder)", prefabPath);
                return sol::make_object(s, sol::lua_nil);
            }

            // Cached after the first call: a hash lookup, the template is never copied through Lua
            Ref<Prefab> prefab = am->Load<Prefab>(id);
            if(!prefab)
                return sol::make_object(s, sol::lua_nil);

            Entity parentEntity = parent ? *parent : Entity {};
            if(parentEntity && parentEntity.GetScene() != runtime)
                parentEntity = {};
            const Entity root = runtime->Instantiate(*prefab, parentEntity, position ? &*position : nullptr, rotation ? &*rotation : nullptr);
            return EntityOrNil(s, root);
        };
        // Switches to a fresh copy of the scene asset at the end of the frame. Modules and _G survive: they are the session's
        // state, not the scene's. Several calls in one frame: the last one wins
        scene["Load"] = [](const String& scenePath) -> bool {
            AssetManager* am = Core::GetAssetManager();
            const AssetID id = am->GetIDFromPath(scenePath);
            if(!id.IsValid() || am->GetMetadata(id).Type != AssetType::SCENE)
            {
                Log<Severity::Warn>("[ScriptEngine] Scene.Load: '{}' is not a scene asset (paths are relative to the Assets folder)", scenePath);
                return false;
            }

            const bool alreadyScheduled = sPendingScene.IsValid();
            sPendingScene = id;
            if(!alreadyScheduled)
            {
                Core::AddFrameEndCallback([]() {
                    const AssetID target = sPendingScene;
                    sPendingScene = AssetID(AssetID::INVALID);
                    Core::GetClient()->ChangeRuntimeScene(target);
                });
            }
            return true;
        };
    }
}
