// Copyright (c) - SurgeTechnologies - All rights reserved
// Scene <-> ScriptEngine: the Lua instances of every ScriptComponent and UICanvasComponent in a running scene (creation, the per frame
// callbacks, OnFixedUpdate from the physics step, destruction). Entries are fetched again by index after every Lua call
#include "Surge/ECS/Scene.hpp"
#include "Surge/ECS/Components/Components.hpp"
#include "Surge/ECS/Components/ScriptComponent.hpp"
#include "Surge/ECS/Prefab.hpp"
#include "Surge/Core/Profiler.hpp"
#include "Surge/Core/Time/Clock.hpp"
#include "Surge/Asset/AssetManager.hpp"
#include "Surge/Graphics/Renderer/Renderer.hpp"
#include "Surge/Graphics/UISystem/UILayout.hpp"
#include "Surge/ScriptEngine/ScriptAsset.hpp"
#include "Surge/ScriptEngine/ScriptEngine.hpp"

namespace Surge
{
    namespace
    {
        // A script entry by index, fetched again after every Lua call: a callback may remove the component or destroy the entity
        ScriptEntry* FindScriptEntry(entt::registry& registry, entt::entity entity, size_t index)
        {
            if(!registry.valid(entity))
                return nullptr;
            ScriptComponent* component = registry.try_get<ScriptComponent>(entity);
            return (component && index < component->Scripts.size()) ? &component->Scripts[index] : nullptr;
        }

        size_t ScriptCount(entt::registry& registry, entt::entity entity)
        {
            const ScriptComponent* component = registry.valid(entity) ? registry.try_get<ScriptComponent>(entity) : nullptr;
            return component ? component->Scripts.size() : 0;
        }
    } // namespace

    void Scene::LoadScriptAssets()
    {
        // Refresh the asset references from the asset manager to ensure it's loaded and valid
        for(const auto& [entity, scripts] : mRegistry.view<ScriptComponent>().each())
        {
            for(ScriptEntry& entry : scripts.Scripts)
            {
                if(entry.ScriptAsset)
                    entry.ScriptAsset = mContext.AssetManager_->Load<Script>(entry.ScriptAsset->GetID());
            }
        }
        for(const auto& [entity, canvas] : mRegistry.view<UICanvasComponent>().each())
        {
            if(canvas.ScriptAsset)
                canvas.ScriptAsset = mContext.AssetManager_->Load<Script>(canvas.ScriptAsset->GetID());
        }
    }

    void Scene::UpdateScripts()
    {
        SURGE_PROFILE_FUNC("Scene::UpdateScripts");

        if(!mIsRunning)
            return;

        ScriptEngine* scriptEngine = mContext.ScriptEngine_;
        const float unscaledDeltaTime = mContext.Clock_->GetSeconds();
        const float deltaTime = unscaledDeltaTime * mContext.Clock_->GetTimeScale();
        scriptEngine->AdvanceTime(deltaTime, unscaledDeltaTime);

        // Contacts of the fixed steps that already ran this frame, before OnUpdate like the steps themselves
        DispatchPhysicsEvents();
        DispatchAnimationEvents(); // Of the poses the last frame showed

        // Snapshot (reused buffer): scripts may add/remove entities while they run
        auto view = mRegistry.view<ScriptComponent>();
        mScriptEntities.assign(view.begin(), view.end());

        // Scripts added from Lua (ScriptComponent:AddScript) join now, never while a list is iterated
        for(entt::entity entityID : mScriptEntities)
        {
            ScriptComponent* component = mRegistry.try_get<ScriptComponent>(entityID);
            if(!component || component->PendingScripts.empty())
                continue;
            for(Ref<Asset>& asset : component->PendingScripts)
                component->Scripts.emplace_back().ScriptAsset = std::move(asset);
            component->PendingScripts.clear();
        }

        // Instantiate new scripts, flip enabled state, OnUpdate
        mCreatedScripts.clear();
        for(entt::entity entityID : mScriptEntities)
        {
            const size_t count = ScriptCount(mRegistry, entityID);
            for(size_t i = 0; i < count; i++)
            {
                ScriptEntry* entry = FindScriptEntry(mRegistry, entityID, i);
                if(!entry)
                    break;

                const bool shouldRun = mRegistry.get<ScriptComponent>(entityID).Active && entry->Active && entry->ScriptAsset;
                if(!entry->IsInstantiated)
                {
                    if(shouldRun)
                    {
                        // Every new script gets its environment before any OnCreate runs, so OnCreate can reach the others with entity:GetScript()
                        scriptEngine->Instantiate(*entry->ScriptAsset.As<Script>(), entry->Instance, Entity(entityID, this), entry->Fields);
                        entry->IsInstantiated = true; // Also when loading failed: the error is reported once, not every frame
                        mCreatedScripts.emplace_back(entityID, static_cast<Uint>(i));
                    }
                    continue;
                }

                if(shouldRun != entry->IsEnabled)
                {
                    entry->IsEnabled = shouldRun;
                    if(shouldRun)
                        scriptEngine->CallOnEnable(entry->Instance);
                    else
                        scriptEngine->CallOnDisable(entry->Instance);

                    entry = FindScriptEntry(mRegistry, entityID, i);
                    if(!entry)
                        break;
                }

                if(entry->IsEnabled)
                    scriptEngine->CallOnUpdate(entry->Instance, deltaTime);
            }
        }

        for(const auto& [entityID, index] : mCreatedScripts)
        {
            ScriptEntry* entry = FindScriptEntry(mRegistry, entityID, index);
            if(!entry || !entry->Instance.IsValid())
                continue;

            scriptEngine->CallOnCreate(entry->Instance);
            entry = FindScriptEntry(mRegistry, entityID, index);
            if(!entry)
                continue;
            entry->IsEnabled = true;
            entry->StartedThisFrame = true;
            scriptEngine->CallOnEnable(entry->Instance);
        }

        {
            UI::Manager& uiManager = mContext.Renderer_->GetUIManager();
            auto canvasView = mRegistry.view<UICanvasComponent>();
            mScriptEntities.assign(canvasView.begin(), canvasView.end());

            for(entt::entity entityID : mScriptEntities)
            {
                if(!mRegistry.valid(entityID) || !mRegistry.all_of<UICanvasComponent>(entityID))
                    continue;

                auto& uiComp = mRegistry.get<UICanvasComponent>(entityID);
                Entity entityObj = { entityID, this };

                // Each canvas is its own entry in the UI Manager, ShowCanvas/Active only hide this canvas (used to toggle the whole UI)
                uiComp.RuntimeCanvasID = entityObj.GetComponent<IDComponent>().ID.Get();
                const Ref<UILayout> layout = uiComp.Layout ? uiComp.Layout.As<UILayout>() : nullptr;
                uiManager.SetCanvasProperties(uiComp.RuntimeCanvasID, uiComp.SortOrder, layout ? layout->Scaler : UI::CanvasScaler(), uiComp.Active && uiComp.ShowCanvas);

                if(!uiComp.Active || !uiComp.ShowCanvas)
                    continue;

                if(!uiComp.IsInstantiated)
                {
                    // Layout first, so OnCreate can already find its widgets
                    if(layout)
                        uiManager.SetCanvasLayoutRoot(uiComp.RuntimeCanvasID, layout->Instantiate());

                    if(uiComp.ScriptAsset)
                    {
                        uiManager.BeginCanvasScript(uiComp.RuntimeCanvasID);
                        if(scriptEngine->Instantiate(*uiComp.ScriptAsset.As<Script>(), uiComp.Instance, entityObj, uiComp.Fields))
                            scriptEngine->CallOnCreate(uiComp.Instance);
                        uiManager.EndCanvasScript();
                    }
                    uiComp.IsInstantiated = true;
                }
                else if(uiComp.Instance.OnUpdate.valid())
                {
                    uiManager.BeginCanvasScript(uiComp.RuntimeCanvasID);
                    scriptEngine->CallOnUpdate(uiComp.Instance, deltaTime);
                    uiManager.EndCanvasScript();
                }
            }
        }

        // OnLateUpdate: after every OnUpdate (scripts and UI) of the frame, e.g. cameras following what moved
        auto lateView = mRegistry.view<ScriptComponent>();
        mScriptEntities.assign(lateView.begin(), lateView.end());
        for(entt::entity entityID : mScriptEntities)
        {
            const size_t count = ScriptCount(mRegistry, entityID);
            for(size_t i = 0; i < count; i++)
            {
                ScriptEntry* entry = FindScriptEntry(mRegistry, entityID, i);
                if(!entry)
                    break;
                if(entry->StartedThisFrame) // OnCreate ran instead of OnUpdate this frame
                {
                    entry->StartedThisFrame = false;
                    continue;
                }
                if(entry->IsEnabled)
                    scriptEngine->CallOnLateUpdate(entry->Instance, deltaTime);
            }
        }
    }

    void Scene::DispatchAnimationEvents()
    {
        if(mAnimationEvents.empty())
            return;

        ScriptEngine* scriptEngine = mContext.ScriptEngine_;
        mDispatchedAnimationEvents.clear();
        mDispatchedAnimationEvents.swap(mAnimationEvents);
        for(const AnimationEventCall& event : mDispatchedAnimationEvents)
        {
            // The model with the animator is often a child of the character with the script: up to the first entity that listens
            entt::entity entity = event.Owner;
            bool called = false;
            while(!called && mRegistry.valid(entity))
            {
                const entt::entity parent = static_cast<entt::entity>(mRegistry.get<RelationshipComponent>(entity).Parent); // Before Lua may destroy it
                for(size_t i = 0;; i++)
                {
                    ScriptEntry* entry = FindScriptEntry(mRegistry, entity, i);
                    if(!entry)
                        break;
                    if(!entry->IsEnabled || !entry->Instance.OnAnimationEvent.valid())
                        continue;
                    called = true;
                    scriptEngine->CallOnAnimationEvent(entry->Instance, event.Name, event.Clip);
                }
                entity = parent;
            }
        }
    }

    void Scene::StartScripts(Entity root)
    {
        ScriptEngine* scriptEngine = mContext.ScriptEngine_;
        Vector<Entity> tree;
        PrefabUtils::CollectTree(root, tree);

        // Like UpdateScripts: every new script of the tree gets its environment before any OnCreate runs (GetScript works in OnCreate)
        Vector<std::pair<entt::entity, Uint>> started;
        for(const Entity& entity : tree)
        {
            ScriptComponent* component = mRegistry.try_get<ScriptComponent>(entity.Raw());
            if(!component || !component->Active)
                continue;

            for(size_t i = 0; i < component->Scripts.size(); i++)
            {
                ScriptEntry& entry = component->Scripts[i];
                if(entry.IsInstantiated || !entry.Active || !entry.ScriptAsset)
                    continue;

                scriptEngine->Instantiate(*entry.ScriptAsset.As<Script>(), entry.Instance, entity, entry.Fields);
                entry.IsInstantiated = true;
                started.emplace_back(entity.Raw(), static_cast<Uint>(i));
            }
        }

        for(const auto& [entityID, index] : started)
        {
            ScriptEntry* entry = FindScriptEntry(mRegistry, entityID, index);
            if(!entry || !entry->Instance.IsValid())
                continue;

            scriptEngine->CallOnCreate(entry->Instance);
            entry = FindScriptEntry(mRegistry, entityID, index);
            if(!entry)
                continue;
            entry->IsEnabled = true;
            scriptEngine->CallOnEnable(entry->Instance);
        }
    }

    void Scene::FixedUpdateScripts(float fixedDeltaTime)
    {
        SURGE_PROFILE_FUNC("Scene::FixedUpdateScripts");
        if(!mIsRunning)
            return;

        ScriptEngine* scriptEngine = mContext.ScriptEngine_;
        auto view = mRegistry.view<ScriptComponent>();
        mFixedScriptEntities.assign(view.begin(), view.end());
        for(entt::entity entityID : mFixedScriptEntities)
        {
            const size_t count = ScriptCount(mRegistry, entityID);
            for(size_t i = 0; i < count; i++)
            {
                ScriptEntry* entry = FindScriptEntry(mRegistry, entityID, i);
                if(!entry)
                    break;
                if(entry->IsEnabled)
                    scriptEngine->CallOnFixedUpdate(entry->Instance, fixedDeltaTime);
            }
        }
    }

    void Scene::ReleaseScripts()
    {
        SURGE_PROFILE_FUNC("Scene::ReleaseScripts");

        // Snapshots: an OnDestroy may destroy or create entities. The entries become uninstantiated, so destroying the scene later
        // (registry.clear() fires the same hooks) calls nothing twice
        auto scriptView = mRegistry.view<ScriptComponent>();
        mScriptEntities.assign(scriptView.begin(), scriptView.end());
        for(entt::entity entityID : mScriptEntities)
        {
            if(mRegistry.valid(entityID) && mRegistry.all_of<ScriptComponent>(entityID))
                OnScriptDestroyed(mRegistry, entityID);
        }

        auto canvasView = mRegistry.view<UICanvasComponent>();
        mScriptEntities.assign(canvasView.begin(), canvasView.end());
        for(entt::entity entityID : mScriptEntities)
        {
            if(mRegistry.valid(entityID) && mRegistry.all_of<UICanvasComponent>(entityID))
                OnUICanvasDestroyed(mRegistry, entityID);
        }
        mScriptEntities.clear();
    }

    void Scene::OnScriptDestroyed(entt::registry&, entt::entity entity)
    {
        ScriptEngine* scriptEngine = mContext.ScriptEngine_;
        const size_t count = ScriptCount(mRegistry, entity);
        for(size_t i = 0; i < count; i++)
        {
            ScriptEntry* entry = FindScriptEntry(mRegistry, entity, i);
            if(!entry)
                break;
            if(!entry->IsInstantiated)
                continue;

            if(entry->IsEnabled)
            {
                entry->IsEnabled = false;
                scriptEngine->CallOnDisable(entry->Instance);
                if(!(entry = FindScriptEntry(mRegistry, entity, i)))
                    break;
            }
            scriptEngine->CallOnDestroy(entry->Instance);
            if(!(entry = FindScriptEntry(mRegistry, entity, i)))
                break;
            entry->Instance = ScriptInstance();
            entry->IsInstantiated = false;
        }
    }

    void Scene::OnUICanvasDestroyed(entt::registry&, entt::entity entity)
    {
        Entity e(entity, this);
        UICanvasComponent& comp = e.GetComponent<UICanvasComponent>();
        UI::Manager& uiManager = mContext.Renderer_->GetUIManager();
        if(comp.IsInstantiated)
        {
            if(comp.Instance.OnDestroy.valid())
            {
                uiManager.BeginCanvasScript(comp.RuntimeCanvasID); // SetUIRoot(nil) in OnDestroy must target this canvas
                mContext.ScriptEngine_->CallOnDestroy(comp.Instance);
                uiManager.EndCanvasScript();
            }
            comp.Instance = ScriptInstance();
            comp.IsInstantiated = false;
        }

        // Without this the UI of a stopped scene stayed on screen (and its Lua callbacks stayed clickable)
        if(comp.RuntimeCanvasID != 0)
        {
            uiManager.RemoveCanvas(comp.RuntimeCanvasID);
            comp.RuntimeCanvasID = 0;
        }
    }

} // namespace Surge
