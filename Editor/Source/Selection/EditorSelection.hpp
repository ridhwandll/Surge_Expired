// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/ECS/Scene.hpp"
#include <span>
#include <unordered_set>

namespace Surge
{
    // The entities selected in the Hierarchy and the Scene views, all in one scene (the one the panels show). The active one, the last one
    // clicked, is what the Inspector, the transform gizmo and single entity tools work on
    class EditorSelection
    {
    public:
        EditorSelection() = default;
        ~EditorSelection() = default;
        SURGE_DISABLE_COPY_AND_MOVE(EditorSelection);

        void SetScene(Scene* scene); // Clears the selection when the scene changes
        Scene* GetScene() const { return mScene; }

        // Play's copy of the edited scene keeps the UUIDs: the selection follows it into Play and back at Stop through them
        void GetIDs(Vector<UUID>& outIDs) const;                  // Selection order, the active one last
        void SelectByID(Scene* scene, std::span<const UUID> ids); // The ones found in that scene, the last one found active

        Entity GetActive() const { return mEntities.empty() ? Entity() : Entity(mEntities.back(), mScene); }
        const Vector<entt::entity>& GetEntities() const { return mEntities; } // Selection order, the active one last
        size_t GetCount() const { return mEntities.size(); }
        bool IsEmpty() const { return mEntities.empty(); }
        bool Contains(entt::entity entity) const { return mLookup.contains(entity); }
        bool Contains(Entity entity) const { return entity && entity.GetScene() == mScene && Contains(entity.Raw()); }
        uint64_t GetRevision() const { return mRevision; } // Changes with every change of the selection

        // An entity of another scene moves the selection to that scene first
        void Select(Entity entity); // Only this one, null clears
        void Set(std::span<const Entity> entities); // These (one scene), the last one active. Empty clears
        void Add(Entity entity);    // Becomes the active one
        void Toggle(Entity entity);
        void Remove(entt::entity entity);
        void RemoveTree(Entity root); // The entity and its descendants (before they are deleted)
        void Clear();
        void RemoveDestroyed();       // Once a frame: deleted entities (and the old ones an undo recreated) leave the selection

        // The selected entities without a selected ancestor, in selection order (the active one last): what moves, copies and deletes act on
        void GetRoots(Vector<Entity>& outRoots) const;

    private:
        void MoveToScene(Scene* scene);

    private:
        Scene* mScene = nullptr;
        Vector<entt::entity> mEntities;
        std::unordered_set<entt::entity> mLookup; // The rows ask once each, every frame
        uint64_t mRevision = 1;
    };

} // namespace Surge
