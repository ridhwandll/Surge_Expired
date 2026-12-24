// Copyright (c) - SurgeTechnologies - All rights reserved
#include "History/SceneCommands.hpp"
#include "Surge/ECS/Components/Components.hpp"
#include "Asset/SourceIO/SceneSourceIO.hpp"
#include "Surge/ECS/Prefab.hpp"

#include <json/json.hpp>
#include <algorithm>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace Surge
{
    ///////////////////////
    // SceneEditUtils    //
    ///////////////////////

    UUID SceneEditUtils::GetUUID(Entity entity)
    {
        return entity ? entity.GetComponent<IDComponent>().ID : UUID(UUID::INVALID);
    }

    String SceneEditUtils::GetName(Entity entity)
    {
        return entity && entity.HasComponent<NameComponent>() ? entity.GetComponent<NameComponent>().Name : String("Entity");
    }

    String SceneEditUtils::GetComponentLabel(std::string_view key)
    {
        constexpr std::string_view prefix = "Surge::";
        constexpr std::string_view suffix = "Component";
        if(key.starts_with(prefix))
            key.remove_prefix(prefix.size());
        if(key.size() > suffix.size() && key.ends_with(suffix))
            key.remove_suffix(suffix.size());

        // A space where a word starts: "SpriteRenderer" -> "Sprite Renderer", "GIVolume" -> "GI Volume"
        const auto isUpper = [](char c) { return c >= 'A' && c <= 'Z'; };
        const auto isLowerOrDigit = [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); };
        String label;
        label.reserve(key.size() + 4);
        for(size_t i = 0; i < key.size(); i++)
        {
            if(i > 0 && isUpper(key[i]) && (isLowerOrDigit(key[i - 1]) || (isUpper(key[i - 1]) && i + 1 < key.size() && isLowerOrDigit(key[i + 1]))))
                label += ' ';
            label += key[i];
        }
        return label;
    }

    Entity SceneEditUtils::FindEntity(Scene& scene, UUID id)
    {
        return id ? scene.FindEntityByUUID(id) : Entity {};
    }

    Entity SceneEditUtils::GetParent(Entity entity)
    {
        const Uint parent = entity.GetComponent<RelationshipComponent>().Parent;
        return parent != RELATIONSHIP_NULL ? Entity(static_cast<entt::entity>(parent), entity.GetScene()) : Entity {};
    }

    Entity SceneEditUtils::GetPreviousSibling(Entity entity)
    {
        const Uint previous = entity.GetComponent<RelationshipComponent>().PreviousSibling;
        return previous != RELATIONSHIP_NULL ? Entity(static_cast<entt::entity>(previous), entity.GetScene()) : Entity {};
    }

    bool SceneEditUtils::IsDescendantOf(Entity entity, Entity ancestor)
    {
        Entity current = GetParent(entity);

        while(current)
        {
            if(current == ancestor)
                return true;

            current = GetParent(current);
        }

        return false;
    }

    void SceneEditUtils::GetRoots(std::span<const Entity> entities, Vector<Entity>& outRoots)
    {
        outRoots.clear();
        std::unordered_set<entt::entity> listed;
        listed.reserve(entities.size());
        for(Entity entity : entities)
        {
            if(entity)
                listed.insert(entity.Raw());
        }

        outRoots.reserve(listed.size());
        for(Entity entity : entities)
        {
            if(!entity || !listed.erase(entity.Raw())) // Erased: a repeat finds it gone
                continue;

            bool underListed = false;
            for(Entity parent = GetParent(entity); parent && !underListed; parent = GetParent(parent))
                underListed = std::any_of(entities.begin(), entities.end(), [&parent](const Entity& other) { return other == parent; });
            if(!underListed)
                outRoots.push_back(entity);
        }
        if(outRoots.size() < 2)
            return;

        // Hierarchy order: the sibling positions from the root down. Roots have no order of their own, the Hierarchy lists them in reverse
        // handle order (registry.each)
        Vector<std::pair<Vector<Uint>, Entity>> keyed;
        keyed.reserve(outRoots.size());
        for(Entity root : outRoots)
        {
            Vector<Uint> key;
            Entity entity = root;
            for(Entity parent = GetParent(entity); parent; entity = parent, parent = GetParent(parent))
            {
                Uint index = 0;
                for(Entity previous = GetPreviousSibling(entity); previous; previous = GetPreviousSibling(previous))
                    index++;
                key.push_back(index);
            }
            key.push_back(UINT32_MAX - static_cast<Uint>(entt::to_entity(entity.Raw())));
            std::reverse(key.begin(), key.end());
            keyed.emplace_back(std::move(key), root);
        }
        std::sort(keyed.begin(), keyed.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        for(size_t i = 0; i < keyed.size(); i++)
            outRoots[i] = keyed[i].second;
    }

    void SceneEditUtils::SetParentAt(Scene& scene, Entity entity, Entity parent, Entity insertAfter)
    {
        scene.SetParent(entity, parent);
        entity.GetComponent<TransformComponent>().MarkDirty(); // World transform depends on the parent

        // Root order is the registry order, only children have a sibling chain
        if(!parent)
            return;

        // An anchor that is not our sibling is meaningless, keep the appended position then
        if(insertAfter && (insertAfter == entity || insertAfter.GetComponent<RelationshipComponent>().Parent != static_cast<Uint>(parent.Raw())))
            return;

        entt::registry& registry = scene.GetRegistry();
        const Uint self = static_cast<Uint>(entity.Raw());
        RelationshipComponent& rel = entity.GetComponent<RelationshipComponent>();
        RelationshipComponent& parentRel = parent.GetComponent<RelationshipComponent>();

        // Unlink (SetParent appended us as the last child)
        if(rel.PreviousSibling != RELATIONSHIP_NULL)
            registry.get<RelationshipComponent>(static_cast<entt::entity>(rel.PreviousSibling)).NextSibling = rel.NextSibling;
        else
            parentRel.FirstChild = rel.NextSibling;
        if(rel.NextSibling != RELATIONSHIP_NULL)
            registry.get<RelationshipComponent>(static_cast<entt::entity>(rel.NextSibling)).PreviousSibling = rel.PreviousSibling;

        // Relink at the requested position
        if(insertAfter)
        {
            RelationshipComponent& previousRel = insertAfter.GetComponent<RelationshipComponent>();
            rel.PreviousSibling = static_cast<Uint>(insertAfter.Raw());
            rel.NextSibling = previousRel.NextSibling;
            if(previousRel.NextSibling != RELATIONSHIP_NULL)
                registry.get<RelationshipComponent>(static_cast<entt::entity>(previousRel.NextSibling)).PreviousSibling = self;
            previousRel.NextSibling = self;
        }
        else
        {
            rel.PreviousSibling = RELATIONSHIP_NULL;
            rel.NextSibling = parentRel.FirstChild;
            if(parentRel.FirstChild != RELATIONSHIP_NULL)
                registry.get<RelationshipComponent>(static_cast<entt::entity>(parentRel.FirstChild)).PreviousSibling = self;
            parentRel.FirstChild = self;
        }
    }

    ////////////////////////
    // EntityTreeSnapshot //
    ////////////////////////

    EntityTreeSnapshot EntityTreeSnapshot::Capture(Entity root)
    {
        EntityTreeSnapshot snapshot;
        if(!root)
            return snapshot;

        snapshot.RootParent = SceneEditUtils::GetUUID(SceneEditUtils::GetParent(root));
        snapshot.RootPreviousSibling = SceneEditUtils::GetUUID(SceneEditUtils::GetPreviousSibling(root));

        Scene* scene = root.GetScene();
        auto visit = [&](auto&& self, Entity entity, UUID parent) -> void {
            const UUID id = SceneEditUtils::GetUUID(entity);
            snapshot.Nodes.push_back({ id, parent, SceneSourceIO::EntityToJson(entity), entity.Raw() });

            Uint child = entity.GetComponent<RelationshipComponent>().FirstChild;
            while(child != RELATIONSHIP_NULL)
            {
                Entity childEntity(static_cast<entt::entity>(child), scene);
                self(self, childEntity, id);
                child = childEntity.GetComponent<RelationshipComponent>().NextSibling;
            }
        };
        visit(visit, root, UUID::INVALID);

        return snapshot;
    }

    Entity EntityTreeSnapshot::Restore(Scene& scene) const
    {
        std::unordered_map<UUID, Entity> created;
        created.reserve(Nodes.size());

        Entity root;
        for(const Node& node : Nodes)
        {
            Entity entity;
            scene.CreateEntityWithID(entity, node.ID, "", node.Slot);
            SceneSourceIO::EntityFromJson(node.Data, entity);

            if(!root)
            {
                root = entity;
                SceneEditUtils::SetParentAt(scene, entity, SceneEditUtils::FindEntity(scene, RootParent), SceneEditUtils::FindEntity(scene, RootPreviousSibling));
            }
            else
                scene.SetParent(entity, created.at(node.Parent)); // Appending keeps the sibling order, Nodes are stored in that order

            created[node.ID] = entity;
        }

        return root;
    }

    Entity EntityTreeSnapshot::Instantiate(Scene& scene, Entity parent, Entity insertAfter) const
    {
        std::unordered_map<UUID, Entity> created; // Old UUID -> new entity
        created.reserve(Nodes.size());
        Vector<PrefabUtils::IDRemap> idMap;       // Old UUID -> new UUID, for the references inside the tree
        idMap.reserve(Nodes.size());

        Entity root;
        for(const Node& node : Nodes)
        {
            const UUID newID = UUID();
            idMap.emplace_back(node.ID.Get(), newID.Get());

            Entity entity;
            scene.CreateEntityWithID(entity, newID, ""); // EntityFromJson keeps the entity's UUID
            SceneSourceIO::EntityFromJson(node.Data, entity);

            if(!root)
            {
                root = entity;
                SceneEditUtils::SetParentAt(scene, entity, parent, insertAfter);
            }
            else
                scene.SetParent(entity, created.at(node.Parent));

            created[node.ID] = entity;
        }

        // A pasted turret's Target still pointed at the original's child, and its prefab links at the original instance root (like Scene::CopyTree:
        // links of a copied instance follow its root, a copy of part of an instance is plain entities)
        PrefabUtils::SortRemaps(idMap);
        for(const auto& entry : created)
        {
            PrefabUtils::RemapEntityReferences(entry.second, idMap);
            PrefabUtils::RemapPrefabLink(entry.second, idMap);
        }

        return root;
    }

    ///////////////////////
    // Multi-edit        //
    ///////////////////////

    namespace
    {
        // Animation events belong to a clip: "Hit" of one clip is not "Hit" of another. Entries without a "Clip" go by their name alone
        String GetEntryKey(const nlohmann::json& entry) { return entry["Name"].get<String>() + '\n' + entry.value("Clip", String()); }

        bool HasName(const nlohmann::json& entry) { return entry.is_object() && entry.contains("Name") && entry["Name"].is_string(); }

        // A list whose entries are objects with unique "Name"s (script field overrides, joints, animation events): entries are matched by it
        bool IsNamedList(const nlohmann::json& list)
        {
            std::unordered_set<String> keys;
            return std::all_of(list.begin(), list.end(), [&keys](const nlohmann::json& entry) { return HasName(entry) && keys.insert(GetEntryKey(entry)).second; });
        }

        // The list's entry with the same key, null without one
        template <typename T>
        T* FindNamed(T& list, const nlohmann::json& named)
        {
            const String key = GetEntryKey(named);
            const auto it = std::find_if(list.begin(), list.end(), [&key](const nlohmann::json& entry) { return GetEntryKey(entry) == key; });
            return it != list.end() ? &*it : nullptr;
        }

        bool MergeChanges(const nlohmann::json& before, const nlohmann::json& after, nlohmann::json& target);

        // Entries added, changed or removed by name. One the target lacks is added (a script field set on one script)
        bool MergeNamedList(const nlohmann::json& before, const nlohmann::json& after, nlohmann::json& target)
        {
            bool changed = false;
            for(const nlohmann::json& entry : after)
            {
                const nlohmann::json* previous = FindNamed(before, entry);
                if(previous && *previous == entry)
                    continue;

                nlohmann::json* own = FindNamed(target, entry);
                if(own && previous)
                    changed |= MergeChanges(*previous, entry, *own);
                else if(own && *own != entry)
                {
                    *own = entry;
                    changed = true;
                }
                else if(!own)
                {
                    target.push_back(entry);
                    changed = true;
                }
            }

            for(const nlohmann::json& entry : before)
            {
                if(FindNamed(after, entry))
                    continue;
                const size_t size = target.size();
                target.erase(std::remove_if(target.begin(), target.end(), [key = GetEntryKey(entry)](const nlohmann::json& own) { return GetEntryKey(own) == key; }), target.end());
                changed |= target.size() != size;
            }
            return changed;
        }

        // Writes into 'target' what changed from 'before' to 'after' wherever 'target' has the same field. Objects go key by key (a vector
        // by axis), lists of objects entry by entry when nothing was added or removed (a script only into the same script), other values whole
        bool MergeChanges(const nlohmann::json& before, const nlohmann::json& after, nlohmann::json& target)
        {
            if(before == after)
                return false;

            if(before.is_object() && after.is_object())
            {
                if(!target.is_object())
                    return false;

                bool changed = false;
                for(auto it = after.begin(); it != after.end(); ++it)
                {
                    const auto previous = before.find(it.key());
                    const auto own = target.find(it.key());
                    if(previous != before.end() && own != target.end())
                        changed |= MergeChanges(*previous, it.value(), *own);
                }
                return changed;
            }

            const auto isObjectList = [](const nlohmann::json& list) { return list.is_array() && !list.empty() && list.front().is_object(); };
            if(before.is_array() && after.is_array() && (isObjectList(before) || isObjectList(after)))
            {
                if(!target.is_array())
                    return false;
                if(IsNamedList(before) && IsNamedList(after) && IsNamedList(target))
                    return MergeNamedList(before, after, target);
                if(before.size() != after.size() || target.size() != after.size())
                    return false; // An entry added or removed (a script, a joint) stays on the edited entity

                bool changed = false;
                for(size_t i = 0; i < after.size(); i++)
                {
                    const auto script = after[i].is_object() ? after[i].find("ScriptAsset") : after[i].end();
                    if(script != after[i].end() && (!target[i].is_object() || !target[i].contains("ScriptAsset") || target[i]["ScriptAsset"] != *script))
                        continue;
                    // Two events of a clip may share a name (a walk's two steps), the list goes by position then: only into the same event
                    if(HasName(before[i]) && before[i].contains("Clip") && (!HasName(target[i]) || GetEntryKey(target[i]) != GetEntryKey(before[i])))
                        continue;
                    changed |= MergeChanges(before[i], after[i], target[i]);
                }
                return changed;
            }

            // Never a value of another kind (an object over a number). Numbers parse as signed or unsigned by their sign: any number fits
            const bool sameKind = target.is_number() ? after.is_number() : target.type() == after.type();
            if(target == after || !sameKind)
                return false;
            target = after;
            return true;
        }
    } // namespace

    size_t SceneEditUtils::CopyChangedFields(const String& before, const String& after, std::span<const Entity> targets)
    {
        const nlohmann::json beforeJson = nlohmann::json::parse(before, nullptr, false);
        const nlohmann::json afterJson = nlohmann::json::parse(after, nullptr, false);
        if(beforeJson.is_discarded() || afterJson.is_discarded() || !beforeJson.is_object() || !afterJson.is_object())
            return 0;

        // Every entity keeps its own name, ID and prefab links
        const String skipped[] = { SurgeReflect::GetReflection<NameComponent>()->GetName(), SurgeReflect::GetReflection<IDComponent>()->GetName(),
                                   SurgeReflect::GetReflection<PrefabInstanceComponent>()->GetName(), SurgeReflect::GetReflection<PrefabLinkComponent>()->GetName() };

        size_t changedCount = 0;
        for(Entity target : targets)
        {
            if(!target)
                continue;

            nlohmann::json targetJson = nlohmann::json::parse(SceneSourceIO::EntityToJson(target), nullptr, false);
            if(!targetJson.is_object())
                continue;

            // A component added to the edited entity is added to the targets without one, a removed one removed from them
            const auto isSkipped = [&skipped](const String& key) { return std::find(std::begin(skipped), std::end(skipped), key) != std::end(skipped); };
            bool changed = false;
            for(auto it = afterJson.begin(); it != afterJson.end(); ++it)
            {
                if(isSkipped(it.key()))
                    continue;
                const auto previous = beforeJson.find(it.key());
                const auto own = targetJson.find(it.key());
                if(previous == beforeJson.end())
                {
                    if(own == targetJson.end())
                    {
                        targetJson[it.key()] = it.value();
                        changed = true;
                    }
                }
                else if(own != targetJson.end())
                    changed |= MergeChanges(*previous, it.value(), *own);
            }
            for(auto it = beforeJson.begin(); it != beforeJson.end(); ++it)
            {
                if(!isSkipped(it.key()) && !afterJson.contains(it.key()))
                    changed |= targetJson.erase(it.key()) > 0;
            }

            if(changed && SceneSourceIO::EntityFromJson(targetJson.dump(), target))
                changedCount++;
        }
        return changedCount;
    }

    ///////////////////////
    // Commands          //
    ///////////////////////

    CompoundCommand::CompoundCommand(String name, Vector<Scope<EditorCommand>> commands)
        : EditorCommand(std::move(name)), mCommands(std::move(commands))
    {
        SG_ASSERT(!mCommands.empty(), "A compound step needs commands");
    }

    void CompoundCommand::Undo(Scene& scene, Vector<UUID>& outSelection)
    {
        for(auto it = mCommands.rbegin(); it != mCommands.rend(); ++it)
            (*it)->Undo(scene, outSelection);
    }

    void CompoundCommand::Redo(Scene& scene, Vector<UUID>& outSelection)
    {
        for(const Scope<EditorCommand>& command : mCommands)
            command->Redo(scene, outSelection);
    }

    // Names the step after what actually changed, so the History panel reads "Edit Transform of 'Cube'" instead of "Edit". Several entities
    // changed the way the first one did (the gizmo moved them all, or the first one's edit was copied to them)
    static String DescribeEntityChanges(const Vector<EntityChangeCommand::Change>& changes)
    {
        SG_ASSERT(!changes.empty(), "A change step without changes");
        const nlohmann::json beforeJson = nlohmann::json::parse(changes.front().Before, nullptr, false);
        const nlohmann::json afterJson = nlohmann::json::parse(changes.front().After, nullptr, false);
        if(beforeJson.is_discarded() || afterJson.is_discarded())
            return changes.size() == 1 ? String("Edit Entity") : std::format("Edit {} entities", changes.size());

        const String nameKey = SurgeReflect::GetReflection<NameComponent>()->GetName();
        auto entityName = [&nameKey](const nlohmann::json& j) -> String {
            return j.contains(nameKey) ? j[nameKey].value("Name", String("Entity")) : String("Entity");
        };

        Vector<String> added, removed, changed;
        for(auto it = afterJson.begin(); it != afterJson.end(); ++it)
        {
            if(!beforeJson.contains(it.key())) // If not in Before JSON then it is added
                added.push_back(it.key());
            else if(beforeJson[it.key()] != it.value()) // If value doesnt match then it is changed
                changed.push_back(it.key());
        }
        for(auto it = beforeJson.begin(); it != beforeJson.end(); ++it)
        {
            if(!afterJson.contains(it.key())) // If not in After JSON then it is removed
                removed.push_back(it.key());
        }

        const size_t total = added.size() + removed.size() + changed.size();
        if(changes.size() > 1)
        {
            const size_t count = changes.size();
            if(total != 1)
                return std::format("Edit {} entities", count);
            if(!added.empty())
                return std::format("Add {} to {} entities", SceneEditUtils::GetComponentLabel(added[0]), count);
            if(!removed.empty())
                return std::format("Remove {} from {} entities", SceneEditUtils::GetComponentLabel(removed[0]), count);
            return std::format("Edit {} of {} entities", SceneEditUtils::GetComponentLabel(changed[0]), count);
        }

        const String name = entityName(afterJson);
        if(total == 1)
        {
            if(!added.empty())
                return std::format("Add {} to '{}'", SceneEditUtils::GetComponentLabel(added[0]), name);
            if(!removed.empty())
                return std::format("Remove {} from '{}'", SceneEditUtils::GetComponentLabel(removed[0]), name);
            if(changed[0] == nameKey)
                return std::format("Rename '{}' to '{}'", entityName(beforeJson), name);

            return std::format("Edit {} of '{}'", SceneEditUtils::GetComponentLabel(changed[0]), name);
        }
        return std::format("Edit '{}'", name);
    }

    EntityChangeCommand::EntityChangeCommand(Vector<Change> changes)
        : EditorCommand(DescribeEntityChanges(changes)), mChanges(std::move(changes)) {}

    void EntityChangeCommand::Apply(Scene& scene, bool after, Vector<UUID>& outSelection) const
    {
        for(const Change& change : mChanges)
        {
            Entity entity = SceneEditUtils::FindEntity(scene, change.ID);
            if(!entity)
            {
                Log<Severity::Warn>("[EditorHistory] '{}': entity {} no longer exists", mName, change.ID.Get());
                continue;
            }

            SceneSourceIO::EntityFromJson(after ? change.After : change.Before, entity);
            outSelection.push_back(change.ID);
        }
    }

    void EntityLifetimeCommand::Create(Scene& scene, Vector<UUID>& outSelection) const
    {
        if(Entity root = mSnapshot.Restore(scene))
            outSelection.push_back(SceneEditUtils::GetUUID(root));
    }

    void EntityLifetimeCommand::Destroy(Scene& scene) const
    {
        Entity root = SceneEditUtils::FindEntity(scene, mSnapshot.GetRootID());
        if(root)
            scene.DestroyEntityImmediate(root); // Removes children too
    }

    void EntityTreeChangeCommand::Apply(Scene& scene, const EntityTreeSnapshot& state, Vector<UUID>& outSelection) const
    {
        Entity current = SceneEditUtils::FindEntity(scene, state.GetRootID());
        if(current)
            scene.DestroyEntityImmediate(current); // Children too
        if(Entity root = state.Restore(scene))
            outSelection.push_back(SceneEditUtils::GetUUID(root));
    }

    void ReparentCommand::Apply(Scene& scene, const Placement& placement, Vector<UUID>& outSelection) const
    {
        Entity entity = SceneEditUtils::FindEntity(scene, mEntity);
        Entity parent = SceneEditUtils::FindEntity(scene, placement.Parent);
        if(!entity || (placement.Parent && !parent))
        {
            Log<Severity::Warn>("[EditorHistory] '{}': entity or parent no longer exists", mName);
            return;
        }

        SceneEditUtils::SetParentAt(scene, entity, parent, SceneEditUtils::FindEntity(scene, placement.PreviousSibling));
        outSelection.push_back(mEntity);
    }

} // namespace Surge
