// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "History/EditorHistory.hpp"
#include <span>
#include <string_view>

namespace Surge
{
    // An entity and all of its descendants serialized, used to undo deletes, redo creates and for copy/paste/duplicate
    struct EntityTreeSnapshot
    {
        struct Node
        {
            UUID ID;
            UUID Parent; // INVALID for the root of the tree
            String Data; // SceneSourceIO::EntityToJson
            entt::entity Slot = entt::null; // Its handle: Restore takes the same slot back, so a root keeps its place in the Hierarchy
        };

        Vector<Node> Nodes; // Parents always come before their children, siblings keep their order
        UUID RootParent = UUID::INVALID; // Where the root lived in the hierarchy
        UUID RootPreviousSibling = UUID::INVALID;

        static EntityTreeSnapshot Capture(Entity root);

        bool IsValid() const { return !Nodes.empty(); }
        UUID GetRootID() const { return Nodes.empty() ? UUID(UUID::INVALID) : Nodes.front().ID; }

        // Recreates the very same entities (same UUIDs) at their original place in the hierarchy
        Entity Restore(Scene& scene) const;

        // Creates a copy with new UUIDs under 'parent' (root level when null), placed right after 'insertAfter' (first child when null)
        Entity Instantiate(Scene& scene, Entity parent, Entity insertAfter) const;
    };

    namespace SceneEditUtils
    {
        UUID GetUUID(Entity entity); // INVALID for a null entity
        String GetName(Entity entity);
        String GetComponentLabel(std::string_view key); // A saved component's name in plain words: "Surge::CameraFollowComponent" -> "Camera Follow"
        Entity FindEntity(Scene& scene, UUID id); // Null for INVALID ids
        Entity GetParent(Entity entity);
        Entity GetPreviousSibling(Entity entity);
        bool IsDescendantOf(Entity entity, Entity ancestor);

        // The entities without an ancestor in the list, in Hierarchy order (nulls and repeats dropped): what an operation on a list acts on.
        // The order makes a group keep its order where it goes, and a delete undone in reverse put each tree back after a sibling that stayed
        void GetRoots(std::span<const Entity> entities, Vector<Entity>& outRoots);

        // Scene::SetParent() always appends, this also restores the position among the new siblings ('insertAfter' null = first child)
        void SetParentAt(Scene& scene, Entity entity, Entity parent, Entity insertAfter);

        // Several selected: what one entity's edit changed (EntityToJson before/after) is written into the targets, field by field (a vector
        // by axis), only in components they have too; a component added or removed is added to or removed from them. Name, ID and prefab
        // links never. Returns how many targets changed
        size_t CopyChangedFields(const String& before, const String& after, std::span<const Entity> targets);
    } // namespace SceneEditUtils

    // Several commands as one undo step (an operation on several selected entities), undone in reverse order
    class CompoundCommand final : public EditorCommand
    {
    public:
        CompoundCommand(String name, Vector<Scope<EditorCommand>> commands);

        virtual void Undo(Scene& scene, Vector<UUID>& outSelection) override;
        virtual void Redo(Scene& scene, Vector<UUID>& outSelection) override;

    private:
        Vector<Scope<EditorCommand>> mCommands;
    };

    // Component/property changes of the selected entities, produced by EditorHistory's selection tracker
    class EntityChangeCommand final : public EditorCommand
    {
    public:
        struct Change
        {
            UUID ID;
            String Before;
            String After;
        };

        explicit EntityChangeCommand(Vector<Change> changes);

        virtual void Undo(Scene& scene, Vector<UUID>& outSelection) override { Apply(scene, false, outSelection); }
        virtual void Redo(Scene& scene, Vector<UUID>& outSelection) override { Apply(scene, true, outSelection); }

    private:
        void Apply(Scene& scene, bool after, Vector<UUID>& outSelection) const;

    private:
        Vector<Change> mChanges;
    };

    // An entity tree that appeared (create, duplicate, paste) or disappeared (delete)
    class EntityLifetimeCommand final : public EditorCommand
    {
    public:
        enum class Kind
        {
            CREATED,
            DELETED
        };

        EntityLifetimeCommand(String name, Kind kind, EntityTreeSnapshot snapshot)
            : EditorCommand(std::move(name)), mKind(kind), mSnapshot(std::move(snapshot)) {}

        virtual void Undo(Scene& scene, Vector<UUID>& outSelection) override
        {
            if(mKind == Kind::CREATED)
                Destroy(scene);
            else
                Create(scene, outSelection);
        }
        virtual void Redo(Scene& scene, Vector<UUID>& outSelection) override
        {
            if(mKind == Kind::CREATED)
                Create(scene, outSelection);
            else
                Destroy(scene);
        }

    private:
        void Create(Scene& scene, Vector<UUID>& outSelection) const;
        void Destroy(Scene& scene) const;

    private:
        Kind mKind;
        EntityTreeSnapshot mSnapshot;
    };

    // An entity tree changed as a whole (prefab link/revert/unpack, entities created or removed inside it): undo/redo swap the two snapshots
    class EntityTreeChangeCommand final : public EditorCommand
    {
    public:
        EntityTreeChangeCommand(String name, EntityTreeSnapshot before, EntityTreeSnapshot after)
            : EditorCommand(std::move(name)), mBefore(std::move(before)), mAfter(std::move(after)) {}

        virtual void Undo(Scene& scene, Vector<UUID>& outSelection) override { Apply(scene, mBefore, outSelection); }
        virtual void Redo(Scene& scene, Vector<UUID>& outSelection) override { Apply(scene, mAfter, outSelection); }

    private:
        void Apply(Scene& scene, const EntityTreeSnapshot& state, Vector<UUID>& outSelection) const;

    private:
        EntityTreeSnapshot mBefore;
        EntityTreeSnapshot mAfter;
    };

    class ReparentCommand final : public EditorCommand
    {
    public:
        struct Placement
        {
            UUID Parent = UUID::INVALID;
            UUID PreviousSibling = UUID::INVALID;
        };

        ReparentCommand(String name, UUID entity, const Placement& from, const Placement& to)
            : EditorCommand(std::move(name)), mEntity(entity), mFrom(from), mTo(to) {}

        virtual void Undo(Scene& scene, Vector<UUID>& outSelection) override { Apply(scene, mFrom, outSelection); }
        virtual void Redo(Scene& scene, Vector<UUID>& outSelection) override { Apply(scene, mTo, outSelection); }

    private:
        void Apply(Scene& scene, const Placement& placement, Vector<UUID>& outSelection) const;

    private:
        UUID mEntity;
        Placement mFrom;
        Placement mTo;
    };

} // namespace Surge
