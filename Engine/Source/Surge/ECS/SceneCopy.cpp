// Copyright (c) - SurgeTechnologies - All rights reserved
// Copies of entities and whole scenes through SERIALIZABLE_COMPONENTS: Play mode's scene copy (CopyTo), duplicated trees and spawned prefabs
// (CopyTree). Copies get fresh UUIDs, references inside the copied tree (script/canvas Entity fields, prefab links) are remapped to them
#include "Surge/ECS/Scene.hpp"
#include "Surge/ECS/Components/Components.hpp"
#include "Surge/ECS/Components/ScriptComponent.hpp"
#include "Surge/ECS/Prefab.hpp"
#include "Surge/Asset/Format/Scene/SerializableComponents.hpp"
#include "Surge/Asset/AssetManager.hpp"
#include "Surge/Core/Profiler.hpp"
#include "Surge/Physics/Physics.hpp"
#include <algorithm>
#include <regex>
#include <utility>

namespace Surge
{
    namespace
    {
        // Copies keep no live state of the original: physics bodies, Lua instances, sounds and UI canvases belong to it alone
        template <typename T>
        void ResetRuntimeState([[maybe_unused]] T& component)
        {
            if constexpr(std::is_same_v<T, TransformComponent>)
                component.MarkDirty();
            else if constexpr(std::is_same_v<T, RigidbodyComponent>)
                component.ResetRuntime(); // The copy gets its own body (characters and joints: their runtime copies start empty)
            else if constexpr(std::is_same_v<T, ConvexColliderComponent>)
                component.IsDirty = true;
            else if constexpr(std::is_same_v<T, ScriptComponent>)
            {
                for(ScriptEntry& entry : component.Scripts)
                {
                    entry.Instance = ScriptInstance();
                    entry.IsInstantiated = false;
                    entry.IsEnabled = false;
                    entry.StartedThisFrame = false;
                }
            }
            else if constexpr(std::is_same_v<T, UICanvasComponent>)
            {
                component.Instance = ScriptInstance();
                component.IsInstantiated = false;
                component.RuntimeCanvasID = 0;
            }
        }

        // IDComponent and RelationshipComponent are the caller's: a copy has its own UUID and links
        template <typename T>
        void CopyComponentIfPresent([[maybe_unused]] entt::registry& dst, [[maybe_unused]] entt::entity dstEntity, [[maybe_unused]] entt::registry& src, [[maybe_unused]] entt::entity srcEntity)
        {
            if constexpr(!std::is_same_v<T, IDComponent> && !std::is_same_v<T, RelationshipComponent>)
            {
                const T* component = src.try_get<T>(srcEntity);
                if(!component)
                    return;

                T* copy = nullptr;
                if(&dst == &src)
                {
                    T value = *component; // The pool of the same registry may grow while emplacing: copied out first, then moved in
                    copy = &dst.emplace_or_replace<T>(dstEntity, std::move(value));
                }
                else
                    copy = &dst.emplace_or_replace<T>(dstEntity, *component);
                ResetRuntimeState(*copy);
            }
        }

        template <typename... Components>
        void CopyComponents(entt::registry& dst, entt::entity dstEntity, entt::registry& src, entt::entity srcEntity)
        {
            (CopyComponentIfPresent<Components>(dst, dstEntity, src, srcEntity), ...);
        }

        // Links 'child', which has no links yet, as the last child of 'parent', after 'lastChild' (null: 'parent' has no children yet).
        // O(1): SetParent walks the sibling chain to find its end, which makes filling a wide parent quadratic
        void AppendChild(entt::registry& registry, entt::entity child, entt::entity parent, entt::entity lastChild)
        {
            RelationshipComponent& childRel = registry.get<RelationshipComponent>(child);
            RelationshipComponent& parentRel = registry.get<RelationshipComponent>(parent);
            childRel.Parent = static_cast<Uint>(parent);
            if(lastChild == entt::null)
                parentRel.FirstChild = static_cast<Uint>(child);
            else
            {
                registry.get<RelationshipComponent>(lastChild).NextSibling = static_cast<Uint>(child);
                childRel.PreviousSibling = static_cast<Uint>(lastChild);
            }
            parentRel.ChildrenCount++;
        }
    } // namespace

    void Scene::CopyTo(Scene* other)
    {
        SG_ASSERT(other && other != this, "[Scene] CopyTo needs another scene");
        other->mRegistry.clear();
        other->mName = mName;
        AppendTo(other);
    }

    void Scene::AppendTo(Scene* other)
    {
        SURGE_PROFILE_FUNC("Scene::AppendTo");
        SG_ASSERT(other && other != this, "[Scene] AppendTo needs another scene");

        // Source entity -> copy, indexed by the source handle's entity index (dense, below mRegistry.size()): one flat table instead of a UUID
        // hash map with a node per entity
        Vector<entt::entity> copies(mRegistry.size(), entt::entity { entt::null }); // Typed: a bare entt::null converts to the allocator too
        auto idComponents = mRegistry.view<IDComponent>();
        for(entt::entity entity : idComponents)
        {
            Entity e;
            other->CreateEntityWithID(e, idComponents.get<IDComponent>(entity).ID, "");
            copies[entt::to_entity(entity)] = e.Raw();
        }

        // Links are entt handles of this registry
        auto mapEntity = [&copies](Uint oldEntity) -> Uint {
            if(oldEntity == RELATIONSHIP_NULL)
                return RELATIONSHIP_NULL;
            const size_t index = entt::to_entity(static_cast<entt::entity>(oldEntity));
            SG_ASSERT(index < copies.size() && copies[index] != entt::null, "[Scene] AppendTo: a relationship link names an entity the scene doesn't have");
            return static_cast<Uint>(copies[index]);
        };

        for(entt::entity entity : idComponents)
        {
            const entt::entity destEntity = copies[entt::to_entity(entity)];
            CopyComponents<SERIALIZABLE_COMPONENTS>(other->mRegistry, destEntity, mRegistry, entity);

            if(const RelationshipComponent* rel = mRegistry.try_get<RelationshipComponent>(entity))
            {
                RelationshipComponent destRel;
                destRel.Parent = mapEntity(rel->Parent);
                destRel.FirstChild = mapEntity(rel->FirstChild);
                destRel.PreviousSibling = mapEntity(rel->PreviousSibling);
                destRel.NextSibling = mapEntity(rel->NextSibling);
                destRel.ChildrenCount = rel->ChildrenCount;
                other->mRegistry.emplace_or_replace<RelationshipComponent>(destEntity, destRel);
            }
        }
    }

    void Scene::BeginAppend()
    {
        SG_ASSERT(mIsRunning && !mAppending && !mDeferBodies, "[Scene] BeginAppend() needs a running scene, outside another append or a tree copy");

        // Few entities are left at this point (the DontDestroyOnLoad trees): their UUIDs, to recognize them when their scene comes back
        auto ids = mRegistry.view<IDComponent>();
        mAppendExisting.clear();
        mAppendExisting.reserve(ids.size());
        for(const auto [entity, id] : ids.each())
            mAppendExisting.emplace_back(id.ID.Get(), entity);
        std::sort(mAppendExisting.begin(), mAppendExisting.end(), [](const auto& a, const auto& b) { return a.first < b.first; });

        mAppending = true;
        mDeferBodies = true; // Bodies wait for EndAppend: the hierarchy and transforms are final there, and they are created in one batch
    }

    void Scene::EndAppend()
    {
        SURGE_PROFILE_FUNC("Scene::EndAppend");
        SG_ASSERT(mAppending, "[Scene] EndAppend() without BeginAppend()");
        mAppending = false;
        mDeferBodies = false;

        // An appended entity with a carried entity's UUID is that entity coming back with its scene: the carried one stays, the copy goes with
        // its tree (no body or script of it started yet)
        if(!mAppendExisting.empty())
        {
            mDestroyScratch.clear();
            for(const auto [entity, id] : mRegistry.view<IDComponent>().each())
            {
                const uint64_t value = id.ID.Get();
                const auto it = std::lower_bound(mAppendExisting.begin(), mAppendExisting.end(), value, [](const auto& entry, uint64_t v) { return entry.first < v; });
                if(it != mAppendExisting.end() && it->first == value && it->second != entity)
                    mDestroyScratch.push_back(entity);
            }
            for(const entt::entity entity : mDestroyScratch)
            {
                if(mRegistry.valid(entity)) // Gone already when an earlier one was its ancestor
                    DestroyEntityImmediate(Entity(entity, this));
            }
            mDestroyScratch.clear();
            mAppendExisting.clear();
            mEntityMapDirty = true; // Two entities had one UUID for a moment: the map may name the copy that went, the next miss rebuilds it
        }

        LoadScriptAssets(); // Like a runtime start: a copied scene (Editor) may reference scripts re-cooked since
        FlushDeferredBodies();
        mContext.Physics_->OptimizeBroadPhase(); // Many bodies were added at once
    }

    // (Rid) Holyfkn brainfog, read these very useful comments for future undertanding of the prefab system
    // sourceRoot: the root of the tree to copy. A prefab's template root (Instantiate), or an entity of this scene (CopyEntityTree)
    // parent: an entity of this scene the copied root goes under, null for the scene root
    // prefab: set when sourceRoot is that prefab's template root, the copy then becomes an instance of it
    Entity Scene::CopyTree(Entity sourceRoot, Entity parent, const Prefab* prefab)
    {
        if(!sourceRoot)
            return {};

        // The prefab's template registry, or this scene's own one when duplicating
        entt::registry& sourceRegistry = sourceRoot.GetScene()->GetRegistry();

        // The tree in pre-order (root first, every parent before its children), each entry with its parent's index in the list.
        // Entry i is copied at step i, so a child always finds its parent's copy already made, at nodes[tree[i].Parent]
        Vector<PrefabUtils::TreeEntry> tree;
        PrefabUtils::CollectTree(sourceRoot, tree);

        // What the loop remembers per source entity (same index as 'tree')
        struct Node
        {
            entt::entity Copy = entt::null;      // Its copy in this scene
            entt::entity LastChild = entt::null; // The copy's last child so far: the next one is appended after it
        };
        Vector<Node> nodes(tree.size());

        // Old UUID -> new UUID of every copy, for the remap pass after the loop (sorted there, then binary searched)
        Vector<PrefabUtils::IDRemap> idMap;
        idMap.reserve(tree.size());

        // Prefab links are Editor data (PrefabLinkComponent): the Player's copies and spawns never get or remap any
        const bool editorData = mContext.AssetManager_ && mContext.AssetManager_->IsEditorDataEnabled();
        const UUID sourceRootID = sourceRegistry.get<IDComponent>(tree.front().Handle).ID;
        for(size_t i = 0; i < tree.size(); i++)
        {
            const entt::entity source = tree[i].Handle;
            const UUID oldID = sourceRegistry.get<IDComponent>(source).ID;
            const UUID newID = UUID(); // Every copy is a new entity, prefab links are data (PrefabLinkComponent)
            Node& node = nodes[i];

            // The entity and its components. ID and Relationship are not copied: the copy has its own UUID and links
            Entity copy;
            CreateEntityWithID(copy, newID, "");
            CopyComponents<SERIALIZABLE_COMPONENTS>(mRegistry, copy.Raw(), sourceRegistry, source);
            node.Copy = copy.Raw();
            idMap.emplace_back(oldID.Get(), newID.Get());

            // A spawned prefab: every copy links to the template entity it comes from. Instance is written in the template's terms (its root),
            // the remap pass below turns it into the new root like the link of any copied instance
            if(prefab && editorData)
                mRegistry.emplace_or_replace<PrefabLinkComponent>(node.Copy, sourceRootID, oldID);

            // The hierarchy: appended in pre-order, so siblings keep their order. The root joins 'parent' (an existing chain) if given
            if(i > 0)
            {
                Node& parentNode = nodes[tree[i].Parent];
                AppendChild(mRegistry, node.Copy, parentNode.Copy, parentNode.LastChild);
                parentNode.LastChild = node.Copy;
            }
            else if(parent)
                SetParent(copy, parent);
        }

        // UUID references must point at the copies when their target was copied, the others stay: Entity fields of scripts and UI canvases,
        // and prefab links (a copy stays part of an instance only when its instance root was copied too). A separate pass because a reference
        // may point at an entity copied after the one holding it
        PrefabUtils::SortRemaps(idMap);
        for(const Node& node : nodes)
        {
            const Entity copy(node.Copy, this);
            PrefabUtils::RemapEntityReferences(copy, idMap);
            if(editorData)
                PrefabUtils::RemapPrefabLink(copy, idMap);
        }

        // A spawned prefab: the root carries the instance's data. A fresh instance has no overrides
        Entity root(nodes.front().Copy, this);
        if(prefab)
        {
            PrefabInstanceComponent& instance = mRegistry.emplace_or_replace<PrefabInstanceComponent>(root.Raw());
            instance.Prefab = prefab->GetID();
            instance.ContentHash = prefab->GetContentHash();
            instance.Overrides.clear();
        }
        return root;
    }

    Entity Scene::CopyEntityTree(Entity root, Entity parent)
    {
        SURGE_PROFILE_FUNC("Scene::CopyEntityTree");

        const bool wasDeferring = std::exchange(mDeferBodies, true);
        Entity copy = CopyTree(root, parent, nullptr);
        mDeferBodies = wasDeferring;
        if(!mDeferBodies)
            FlushDeferredBodies();

        if(copy && mIsRunning)
            StartScripts(copy);
        return copy;
    }

    Entity Scene::Instantiate(const Prefab& prefab, Entity parent, const glm::vec3* position, const glm::vec3* rotation)
    {
        SURGE_PROFILE_FUNC("Scene::Instantiate");

        Entity templateRoot = prefab.GetRoot();
        if(!templateRoot)
        {
            Log<Severity::Error>("[Scene] Instantiate: the prefab {} has no root entity", prefab.GetID().Get());
            return {};
        }

        const bool wasDeferring = std::exchange(mDeferBodies, true);
        Entity root = CopyTree(templateRoot, parent, &prefab);
        TransformComponent& transform = root.GetComponent<TransformComponent>();
        if(position)
            transform.Position = *position;
        if(rotation)
            transform.Rotation = *rotation;
        transform.MarkDirty();

        mDeferBodies = wasDeferring;
        if(!mDeferBodies)
            FlushDeferredBodies();

        if(mIsRunning)
            StartScripts(root);
        return root;
    }

    Entity Scene::DuplicateEntity(Entity entity)
    {
        if(!entity)
            return {};

        const Uint parentHandle = entity.GetComponent<RelationshipComponent>().Parent;
        const Entity parent = parentHandle != RELATIONSHIP_NULL ? Entity(static_cast<entt::entity>(parentHandle), this) : Entity {};
        const String originalName = entity.GetComponent<NameComponent>().Name;

        Entity clone = CopyEntityTree(entity, parent);
        if(!clone)
            return clone;

        // "Cube" -> "Cube (1)", "Cube (1)" -> "Cube (2)"
        String newName = std::format("{} (1)", originalName);
        std::regex re("(.*) \\(([0-9]+)\\)$");
        std::smatch match;
        if(std::regex_match(originalName, match, re) && match[2].str().size() < 9)
            newName = std::format("{} ({})", match[1].str(), std::stoi(match[2].str()) + 1);
        clone.GetComponent<NameComponent>().Name = newName;
        return clone;
    }

} // namespace Surge
