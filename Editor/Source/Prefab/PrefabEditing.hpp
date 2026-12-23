// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Path.hpp"
#include "Surge/ECS/Prefab.hpp"
#include "Surge/ECS/Components/Components.hpp"
#include <unordered_set>

namespace Surge
{
    // The Editor side of prefabs: creating and placing them, override bookkeeping, Apply/Revert/Unpack and keeping instances in sync with
    // their prefab (instance <- prefab, overrides kept). Work on the edited scene goes through the undo history, except Apply: it writes the prefab
    // and every scene using it
    namespace PrefabEditing
    {
        using SourceSet = std::unordered_set<uint64_t>; // Prefab entity UUIDs

        // The prefab instance an entity is part of
        struct InstanceInfo
        {
            Entity Root;                 // Instance root, null outside an instance
            Ref<Prefab> Asset;           // Null when the prefab is missing
            UUID Source = UUID::INVALID; // The prefab entity it was made from, INVALID for entities added on the instance
            bool IsRoot = false;
        };
        InstanceInfo Describe(Entity entity);

        // Cached after the first load (no cook check per call), null when id is not a loadable prefab
        Ref<Prefab> GetPrefab(AssetID id);

        // Writes the entity's tree as a new prefab at relativePath (".sprefab" added when missing); the entity becomes its first instance (undoable).
        // Entity fields pointing outside the tree are cleared in the prefab and kept as overrides on the instance
        AssetID CreateFromEntity(Entity entity, const String& relativePath);
        AssetID CreateFromEntityInFolder(Entity entity, const Path& absoluteFolder); // "<Name>.sprefab", made unique
        // An instance in the scene under parent (root level when null), the caller records it (Editor::OnEntityCreated)
        Entity Place(Scene& scene, AssetID prefabID, Entity parent);

        // EditorHistory calls it for every committed edit: changed fields of a prefab entity become overrides of its instance.
        // True when 'edited' itself changed (it is the instance root, which holds them)
        bool RecordEdit(Entity edited, const String& before, const String& after);

        // Overrides of an instance root. The root's implicit ones (Name, Position, Rotation) are never listed
        const Vector<PrefabOverride>& GetOverrides(Entity root);
        bool HasComponentOverrides(Entity root, UUID source, const String& componentKey);
        String DescribeOverride(Entity root, const PrefabOverride& item); // "Body: Transform.Scale"

        // Instance root actions, edit mode only. Revert*/Unpack are undo steps; Apply* write the prefab and update its other instances (not undoable)
        void Revert(Entity root, const PrefabOverride& item);
        void RevertComponent(Entity root, UUID source, const String& componentKey);
        void RevertAll(Entity root); // Entities added on the instance go too
        void Apply(Entity root, const PrefabOverride& item);
        void ApplyComponent(Entity root, UUID source, const String& componentKey);
        void ApplyAll(Entity root);
        void Unpack(Entity root); // Plain entities from now on
        // Deletes a prefab entity of an instance (not its root) and records it as a "-" override, one undo step with the override.
        // False when 'entity' is not such an entity (the caller deletes it the usual way)
        bool DeleteFromInstance(Entity entity);

        // instance <- prefab. removedSources: prefab entities deleted since the instance was synced (known to a Prefab Mode save), their copies go.
        // True when the instance changed
        bool SyncInstance(Entity root, const Prefab& prefab, const SourceSet* removedSources = nullptr);
        // Every instance of 'prefab' (INVALID: of any prefab) in the scene, onlyStale skips those synced with the prefab's current content. Returns
        // how many were synced
        Uint SyncScene(Scene& scene, AssetID prefab, const SourceSet* removedSources, bool onlyStale);

        // After a prefab changed: the open scene in memory (saved as well when it has no unsaved edits of its own), every other scene using it on disk
        void PropagateToScenes(AssetID prefab, const SourceSet& removedSources);
        // Before an export: scenes whose instances are older than their prefab (changed outside the Editor) are synced and saved
        void SyncScenesOnDisk();

        // Prefab Mode save: the prefab root's tree in the working scene becomes the prefab (excluded: preview helpers), then PropagateToScenes
        bool SaveFromWorkingScene(AssetID prefab, Scene& working, const Vector<UUID>& excluded);
        // What that save would write into the prefab's source file, nothing changes. Empty when the prefab's root was deleted
        String WorkingSceneToSource(AssetID prefab, Scene& working, const Vector<UUID>& excluded);
    } // namespace PrefabEditing

} // namespace Surge
