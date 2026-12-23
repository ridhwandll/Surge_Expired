// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Selection/EditorSelection.hpp"
#include "History/SceneCommands.hpp"
#include "Surge/ECS/Components/Components.hpp"
#include <algorithm>

namespace Surge
{
    void EditorSelection::SetScene(Scene* scene)
    {
        if(scene != mScene)
            MoveToScene(scene);
    }

    void EditorSelection::GetIDs(Vector<UUID>& outIDs) const
    {
        outIDs.clear();
        if(!mScene)
            return;

        const entt::registry& registry = mScene->GetRegistry();
        outIDs.reserve(mEntities.size());
        for(entt::entity entity : mEntities)
        {
            if(registry.valid(entity))
                outIDs.push_back(registry.get<IDComponent>(entity).ID);
        }
    }

    void EditorSelection::SelectByID(Scene* scene, std::span<const UUID> ids)
    {
        SG_ASSERT_NOMSG(scene);
        Vector<Entity> entities;
        entities.reserve(ids.size());
        for(const UUID& id : ids)
        {
            if(Entity entity = scene->FindEntityByUUID(id))
                entities.push_back(entity);
        }

        SetScene(scene);
        Set(entities);
    }

    void EditorSelection::MoveToScene(Scene* scene)
    {
        mScene = scene;
        mEntities.clear();
        mLookup.clear();
        mRevision++;
    }

    void EditorSelection::Select(Entity entity)
    {
        if(entity && entity.GetScene() != mScene)
            MoveToScene(entity.GetScene());

        if(mEntities.size() == 1 && entity && mEntities.front() == entity.Raw())
            return;

        mEntities.clear();
        mLookup.clear();
        if(entity)
        {
            mEntities.push_back(entity.Raw());
            mLookup.insert(entity.Raw());
        }
        mRevision++;
    }

    void EditorSelection::Set(std::span<const Entity> entities)
    {
        if(!entities.empty() && entities.front().GetScene() != mScene)
            MoveToScene(entities.front().GetScene());

        mEntities.clear();
        mLookup.clear();
        for(Entity entity : entities)
        {
            SG_ASSERT(!entity || entity.GetScene() == mScene, "A selection is in one scene");
            if(!entity || !mLookup.insert(entity.Raw()).second)
                continue;
            mEntities.push_back(entity.Raw());
        }
        mRevision++;
    }

    void EditorSelection::Add(Entity entity)
    {
        if(!entity)
            return;
        if(entity.GetScene() != mScene)
            MoveToScene(entity.GetScene());

        const entt::entity handle = entity.Raw();
        if(!mEntities.empty() && mEntities.back() == handle)
            return;

        if(!mLookup.insert(handle).second)
            std::erase(mEntities, handle);
        mEntities.push_back(handle);
        mRevision++;
    }

    void EditorSelection::Toggle(Entity entity)
    {
        if(Contains(entity))
            Remove(entity.Raw());
        else
            Add(entity);
    }

    void EditorSelection::Remove(entt::entity entity)
    {
        if(mLookup.erase(entity) == 0)
            return;

        std::erase(mEntities, entity);
        mRevision++;
    }

    void EditorSelection::RemoveTree(Entity root)
    {
        if(!root || root.GetScene() != mScene)
            return;

        const size_t before = mEntities.size();
        std::erase_if(mEntities, [&](entt::entity entity) {
            const Entity selected(entity, mScene);
            if(entity != root.Raw() && !SceneEditUtils::IsDescendantOf(selected, root))
                return false;
            mLookup.erase(entity);
            return true;
        });
        if(mEntities.size() != before)
            mRevision++;
    }

    void EditorSelection::Clear()
    {
        if(mEntities.empty())
            return;

        mEntities.clear();
        mLookup.clear();
        mRevision++;
    }

    void EditorSelection::RemoveDestroyed()
    {
        if(!mScene || mEntities.empty())
            return;

        const entt::registry& registry = mScene->GetRegistry();
        const size_t before = mEntities.size();
        std::erase_if(mEntities, [&](entt::entity entity) {
            if(registry.valid(entity))
                return false;
            mLookup.erase(entity);
            return true;
        });
        if(mEntities.size() != before)
            mRevision++;
    }

    void EditorSelection::GetRoots(Vector<Entity>& outRoots) const
    {
        outRoots.clear();
        if(!mScene)
            return;

        const entt::registry& registry = mScene->GetRegistry();
        outRoots.reserve(mEntities.size());
        for(entt::entity entity : mEntities)
        {
            bool underSelected = false;
            for(Uint parent = registry.get<RelationshipComponent>(entity).Parent; parent != RELATIONSHIP_NULL && !underSelected;
                parent = registry.get<RelationshipComponent>(static_cast<entt::entity>(parent)).Parent)
                underSelected = mLookup.contains(static_cast<entt::entity>(parent));

            if(!underSelected)
                outRoots.emplace_back(entity, mScene);
        }
    }

} // namespace Surge
