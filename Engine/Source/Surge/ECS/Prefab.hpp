// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/ECS/Scene.hpp"
#include <span>

namespace Surge
{
    // A saved entity tree: one root and its descendants (.sprefab JSON source, cooked to PrefabBinary). The template is a Scene that never runs
    // and holds only the prefab's entities, Scene::Instantiate copies it. Instances keep a full copy of the data, scenes never read their prefabs
    class Prefab final : public Asset
    {
    public:
        Prefab(Ref<Scene> templateScene, UUID rootID);
        SURGE_ASSET_TYPE(AssetType::PREFAB);
        static Ref<Prefab> Create(Ref<Scene> templateScene, UUID rootID) { return Ref<Prefab>::Create(std::move(templateScene), rootID); }

        Scene& GetTemplate() const; // Never null
        const Ref<Scene>& GetTemplateScene() const { return mTemplate; }
        UUID GetRootID() const { return mRootID; }
        Entity GetRoot() const; // The template's root entity
        uint64_t GetContentHash() const { return mContentHash; }

        // Replaces the content (Editor: Prefab Mode save, Apply), Refs to this asset see the new one. Recomputes the content hash
        void SetTemplate(Ref<Scene> templateScene, UUID rootID);
        void UpdateContentHash(); // After the template was edited in place

    private:
        Ref<Scene> mTemplate;
        UUID mRootID;
        uint64_t mContentHash = 0;
    };

    namespace PrefabUtils
    {
        // The nearest entity with a PrefabInstanceComponent at or above 'entity', null outside an instance
        Entity FindInstanceRoot(Entity entity);

        // The prefab entity 'entity' was made from, when it is part of the instance whose root has the UUID 'instanceRoot' (its PrefabLinkComponent
        // points at that root). INVALID otherwise: added on the instance, or moved there from elsewhere
        UUID GetSource(Entity entity, UUID instanceRoot);

        // The tree under 'root' (root included), parents before their children, siblings in order
        void CollectTree(Entity root, Vector<Entity>& out);

        // One entity of a collected tree. Parent is the index of its parent's entry in the same list (always lower: parents come first),
        // so a copy can find its parent's copy by index instead of a handle lookup. The root (entry 0) has no parent, its Parent is unused
        struct TreeEntry
        {
            entt::entity Handle = entt::null;
            Uint Parent = 0;
        };
        // Same order as above, with each entity's parent index
        void CollectTree(Entity root, Vector<TreeEntry>& out);

        // Hash of a template's content in hierarchy order: stable across save/load, changes with any saved field
        uint64_t ComputeContentHash(Scene& templateScene, UUID rootID);

        // Every entity reference an entity holds (script/canvas Entity fields, arrays included), 0 = none
        void ForEachEntityReference(Entity entity, const std::function<void(uint64_t& entityID)>& visitor);
        // References found in idMap (old UUID -> new UUID) follow it, the others stay
        void RemapEntityReferences(Entity entity, const std::unordered_map<uint64_t, uint64_t>& idMap);

        // Old UUID -> new UUID of one copied entity
        struct IDRemap
        {
            uint64_t Old = 0;
            uint64_t New = 0;
        };
        // A list of IDRemaps sorted by Old (binary searched): one allocation for a whole tree instead of one per entry of a hash map
        void SortRemaps(Vector<IDRemap>& remaps);
        // The new UUID of 'id', 0 when it is not in the list
        uint64_t FindRemap(std::span<const IDRemap> sortedMap, uint64_t id);
        // Same as above with a sorted list
        void RemapEntityReferences(Entity entity, std::span<const IDRemap> sortedMap);

        // A copied entity's PrefabLinkComponent: it follows its instance root when the root was copied too (sortedMap has it), otherwise the copy is
        // not part of an instance anymore and the link goes
        void RemapPrefabLink(Entity entity, std::span<const IDRemap> sortedMap);
    } // namespace PrefabUtils

} // namespace Surge
