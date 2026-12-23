// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Selection/SceneVisibility.hpp"
#include "Settings/EditorSettings.hpp"
#include "Surge/ECS/Components/Components.hpp"
#include <algorithm>

namespace Surge
{
    void SceneVisibility::SetScene(Scene* scene, UUID key, const SceneVisibilitySettings* saved)
    {
        mScene = scene;
        mKey = key;
        mHidden.clear();
        mLocked.clear();
        mIsolateHidden.clear();
        mIsolating = false;
        mDirty = true;
        mSaveRequested = false;
        if(!scene || !saved)
            return;

        // Entities deleted since then are dropped (written back with the next change)
        for(UUID id : saved->Hidden)
        {
            if(scene->FindEntityByUUID(id))
                mHidden.insert(id);
        }
        for(UUID id : saved->Locked)
        {
            if(scene->FindEntityByUUID(id))
                mLocked.insert(id);
        }
    }

    void SceneVisibility::Store(SceneVisibilitySettings& out) const
    {
        // Sorted: the same state writes the same file
        auto store = [](const std::unordered_set<UUID>& ids, Vector<UUID>& outIds) {
            outIds.assign(ids.begin(), ids.end());
            std::sort(outIds.begin(), outIds.end(), [](UUID a, UUID b) { return a.Get() < b.Get(); });
        };
        store(mHidden, out.Hidden);
        store(mLocked, out.Locked);
    }

    void SceneVisibility::Update(uint64_t historyRevision)
    {
        if(!mScene)
            return;

        // An undo recreates entities without the tag, a paste or a prefab adds new ones under hidden parents
        const size_t entityCount = mScene->GetRegistry().alive();
        if(!mDirty && historyRevision == mHistoryRevision && entityCount == mEntityCount)
            return;

        mDirty = false;
        mHistoryRevision = historyRevision;
        mEntityCount = entityCount;
        ApplyTags();
    }

    void SceneVisibility::ApplyTags()
    {
        entt::registry& registry = mScene->GetRegistry();
        registry.clear<EditorHiddenComponent>();
        if(mHidden.empty() && mIsolateHidden.empty())
            return;

        // A hidden entity hides its whole tree, Isolate hides entities one by one (an isolated child shows under a parent it hides)
        mStack.clear();
        for(const auto& [entity, relationship] : registry.view<RelationshipComponent>().each())
        {
            if(relationship.Parent == RELATIONSHIP_NULL)
                mStack.emplace_back(entity, false);
        }

        while(!mStack.empty())
        {
            const auto [entity, hiddenByParent] = mStack.back();
            mStack.pop_back();

            const UUID id = registry.get<IDComponent>(entity).ID;
            const bool hidden = hiddenByParent || mHidden.contains(id);
            if(hidden || mIsolateHidden.contains(id))
                registry.emplace<EditorHiddenComponent>(entity);

            for(Uint child = registry.get<RelationshipComponent>(entity).FirstChild; child != RELATIONSHIP_NULL;
                child = registry.get<RelationshipComponent>(static_cast<entt::entity>(child)).NextSibling)
                mStack.emplace_back(static_cast<entt::entity>(child), hidden);
        }
    }

    bool SceneVisibility::IsHidden(Entity entity) const
    {
        return IsEnabled(entity) && mHidden.contains(entity.GetComponent<IDComponent>().ID);
    }

    bool SceneVisibility::IsLocked(Entity entity) const
    {
        return IsEnabled(entity) && mLocked.contains(entity.GetComponent<IDComponent>().ID);
    }

    bool SceneVisibility::IsHiddenInScene(Entity entity) const
    {
        return IsEnabled(entity) && entity.HasComponent<EditorHiddenComponent>();
    }

    bool SceneVisibility::IsLockedInScene(Entity entity) const
    {
        if(mLocked.empty() || !IsEnabled(entity))
            return false;

        const entt::registry& registry = mScene->GetRegistry();
        for(entt::entity current = entity.Raw(); current != entt::null;)
        {
            if(mLocked.contains(registry.get<IDComponent>(current).ID))
                return true;
            const Uint parent = registry.get<RelationshipComponent>(current).Parent;
            current = parent != RELATIONSHIP_NULL ? static_cast<entt::entity>(parent) : entt::null;
        }
        return false;
    }

    bool SceneVisibility::IsPickable(Entity entity) const
    {
        return !IsHiddenInScene(entity) && !IsLockedInScene(entity);
    }

    void SceneVisibility::SetHidden(std::span<const Entity> entities, bool hidden)
    {
        bool changed = false;
        for(Entity entity : entities)
        {
            if(!IsEnabled(entity))
                continue;
            const UUID id = entity.GetComponent<IDComponent>().ID;
            changed |= hidden ? mHidden.insert(id).second : mHidden.erase(id) > 0;
        }

        mDirty |= changed;
        mSaveRequested |= changed;
    }

    void SceneVisibility::SetLocked(Entity entity, bool locked)
    {
        if(!IsEnabled(entity))
            return;

        const UUID id = entity.GetComponent<IDComponent>().ID;
        const bool changed = locked ? mLocked.insert(id).second : mLocked.erase(id) > 0;
        mSaveRequested |= changed;
    }

    void SceneVisibility::ShowAll()
    {
        const bool changed = !mHidden.empty();
        mHidden.clear();
        mDirty |= changed;
        mSaveRequested |= changed;
        EndIsolate();
    }

    void SceneVisibility::UnlockAll()
    {
        mSaveRequested |= !mLocked.empty();
        mLocked.clear();
    }

    void SceneVisibility::Isolate(std::span<const Entity> entities)
    {
        if(!mScene)
            return;

        // The isolated trees show, everything else that exists now hides
        std::unordered_set<entt::entity> shown;
        Vector<entt::entity> stack;
        for(Entity entity : entities)
        {
            if(IsEnabled(entity))
                stack.push_back(entity.Raw());
        }
        if(stack.empty())
            return;

        entt::registry& registry = mScene->GetRegistry();
        while(!stack.empty())
        {
            const entt::entity entity = stack.back();
            stack.pop_back();
            if(!shown.insert(entity).second)
                continue;
            for(Uint child = registry.get<RelationshipComponent>(entity).FirstChild; child != RELATIONSHIP_NULL;
                child = registry.get<RelationshipComponent>(static_cast<entt::entity>(child)).NextSibling)
                stack.push_back(static_cast<entt::entity>(child));
        }

        mIsolateHidden.clear();
        for(const auto& [entity, id] : registry.view<IDComponent>().each())
        {
            if(!shown.contains(entity))
                mIsolateHidden.insert(id.ID);
        }
        mIsolating = true;
        mDirty = true;
    }

    void SceneVisibility::EndIsolate()
    {
        if(!mIsolating)
            return;

        mIsolateHidden.clear();
        mIsolating = false;
        mDirty = true;
    }

} // namespace Surge
