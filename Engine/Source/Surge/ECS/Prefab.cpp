// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Surge/ECS/Prefab.hpp"
#include "Surge/ECS/Components/Components.hpp"
#include "Surge/ECS/Components/ScriptComponent.hpp"
#include "Surge/Asset/Format/BinarySerialization.hpp"
#include "Surge/Asset/Format/Scene/SceneFormat.hpp"
#include <algorithm>

namespace Surge
{
    Prefab::Prefab(Ref<Scene> templateScene, UUID rootID)
        : mTemplate(std::move(templateScene)), mRootID(rootID)
    {
        UpdateContentHash();
    }

    Scene& Prefab::GetTemplate() const
    {
        // Spawning reads it through a const Prefab, the lookup cache of the Scene is the only thing that changes
        return *const_cast<Scene*>(mTemplate.Raw());
    }

    Entity Prefab::GetRoot() const
    {
        return mTemplate ? GetTemplate().FindEntityByUUID(mRootID) : Entity {};
    }

    void Prefab::SetTemplate(Ref<Scene> templateScene, UUID rootID)
    {
        mTemplate = std::move(templateScene);
        mRootID = rootID;
        UpdateContentHash();
    }

    void Prefab::UpdateContentHash()
    {
        mContentHash = mTemplate ? PrefabUtils::ComputeContentHash(*mTemplate.Raw(), mRootID) : 0;
    }

    namespace PrefabUtils
    {
        Entity FindInstanceRoot(Entity entity)
        {
            if(!entity)
                return {};

            Scene* scene = entity.GetScene();
            entt::registry& registry = scene->GetRegistry();
            entt::entity current = entity.Raw();
            while(current != entt::null && registry.valid(current))
            {
                if(registry.all_of<PrefabInstanceComponent>(current))
                    return Entity(current, scene);

                const RelationshipComponent* rel = registry.try_get<RelationshipComponent>(current);
                current = rel ? static_cast<entt::entity>(rel->Parent) : entt::null;
            }
            return {};
        }

        UUID GetSource(Entity entity, UUID instanceRoot)
        {
            const PrefabLinkComponent* link = entity ? entity.GetScene()->GetRegistry().try_get<PrefabLinkComponent>(entity.Raw()) : nullptr;
            return link && link->Instance == instanceRoot ? link->Source : UUID(UUID::INVALID);
        }

        void CollectTree(Entity root, Vector<Entity>& out)
        {
            if(!root)
                return;

            Scene* scene = root.GetScene();
            entt::registry& registry = scene->GetRegistry();
            out.push_back(root);

            auto visit = [&](auto&& self, entt::entity entity) -> void {
                const RelationshipComponent& rel = registry.get<RelationshipComponent>(entity);
                for(entt::entity child = static_cast<entt::entity>(rel.FirstChild); child != entt::null;
                    child = static_cast<entt::entity>(registry.get<RelationshipComponent>(child).NextSibling))
                {
                    out.emplace_back(child, scene);
                    self(self, child);
                }
            };
            visit(visit, root.Raw());
        }

        void CollectTree(Entity root, Vector<TreeEntry>& out)
        {
            if(!root)
                return;

            entt::registry& registry = root.GetScene()->GetRegistry();
            out.emplace_back(root.Raw(), 0u);

            // 'index' is the entry of 'entity' in out: its children store it as their parent
            auto visit = [&](auto&& self, entt::entity entity, Uint index) -> void {
                const RelationshipComponent& rel = registry.get<RelationshipComponent>(entity);
                for(entt::entity child = static_cast<entt::entity>(rel.FirstChild); child != entt::null;
                    child = static_cast<entt::entity>(registry.get<RelationshipComponent>(child).NextSibling))
                {
                    const Uint childIndex = static_cast<Uint>(out.size());
                    out.emplace_back(child, index);
                    self(self, child, childIndex);
                }
            };
            visit(visit, root.Raw(), 0u);
        }

        uint64_t ComputeContentHash(Scene& templateScene, UUID rootID)
        {
            Entity root = templateScene.FindEntityByUUID(rootID);
            if(!root)
                return 0;

            Vector<Entity> tree;
            CollectTree(root, tree);

            Rapt0R::Writer writer(16 * 1024);
            for(const Entity& entity : tree)
                SceneBinary::WriteEntity(writer, entity);

            uint64_t hash = 14695981039346656037ull; // FNV-1a
            for(const Byte byte : writer.WrittenSpan())
                hash = (hash ^ byte) * 1099511628211ull;
            return hash != 0 ? hash : 1; // 0 means "never synced" on instances
        }

        template <typename Visitor>
        static void VisitFieldReferences(Vector<ScriptFieldOverride>& fields, Visitor&& visitor)
        {
            for(ScriptFieldOverride& field : fields)
            {
                if(field.Type == ScriptFieldType::ENTITY)
                    visitor(field.Value.EntityID);
                else if(field.Type == ScriptFieldType::ARRAY && field.ElementType == ScriptFieldType::ENTITY)
                {
                    for(ScriptFieldValue& element : field.Value.Elements)
                        visitor(element.EntityID);
                }
            }
        }

        template <typename Visitor>
        static void VisitEntityReferences(Entity entity, Visitor&& visitor)
        {
            entt::registry& registry = entity.GetScene()->GetRegistry();
            if(ScriptComponent* scripts = registry.try_get<ScriptComponent>(entity.Raw()))
            {
                for(ScriptEntry& entry : scripts->Scripts)
                    VisitFieldReferences(entry.Fields, visitor);
            }
            if(UICanvasComponent* canvas = registry.try_get<UICanvasComponent>(entity.Raw()))
                VisitFieldReferences(canvas->Fields, visitor);
            if(JointComponent* joints = registry.try_get<JointComponent>(entity.Raw()))
            {
                for(JointEntry& joint : joints->Joints)
                {
                    uint64_t id = joint.ConnectedEntity.Get();
                    visitor(id);
                    joint.ConnectedEntity = UUID(id);
                }
            }

            // Camera tools: a rig, dolly or zone inside a copied tree points at the copies (a prefab's own camera path, its player)
            const auto visitUUID = [&visitor](UUID& reference) {
                uint64_t id = reference.Get();
                visitor(id);
                reference = UUID(id);
            };
            if(CameraFollowComponent* follow = registry.try_get<CameraFollowComponent>(entity.Raw()))
                visitUUID(follow->Target);
            if(CameraDollyComponent* dolly = registry.try_get<CameraDollyComponent>(entity.Raw()))
            {
                visitUUID(dolly->Path);
                visitUUID(dolly->LookAt);
            }
            if(CameraZoneComponent* zone = registry.try_get<CameraZoneComponent>(entity.Raw()))
            {
                visitUUID(zone->Camera);
                visitUUID(zone->Activator);
            }
        }

        void ForEachEntityReference(Entity entity, const std::function<void(uint64_t& entityID)>& visitor)
        {
            if(entity)
                VisitEntityReferences(entity, visitor);
        }

        void RemapEntityReferences(Entity entity, const std::unordered_map<uint64_t, uint64_t>& idMap)
        {
            if(!entity)
                return;
            VisitEntityReferences(entity, [&idMap](uint64_t& id) {
                const auto it = idMap.find(id);
                if(it != idMap.end())
                    id = it->second;
            });
        }

        void SortRemaps(Vector<IDRemap>& remaps)
        {
            // (Rid) Sort in ascending order of Old ids
            std::sort(remaps.begin(), remaps.end(), [](const IDRemap& a, const IDRemap& b) { return a.Old < b.Old; });
        }

        uint64_t FindRemap(std::span<const IDRemap> sortedMap, uint64_t id)
        {
            const auto it = std::lower_bound(sortedMap.begin(), sortedMap.end(), id, [](const IDRemap& item, uint64_t value) { return item.Old < value; });
            return it != sortedMap.end() && it->Old == id ? it->New : 0;
        }

        void RemapEntityReferences(Entity entity, std::span<const IDRemap> sortedMap)
        {
            if(!entity)
                return;
            VisitEntityReferences(entity, [sortedMap](uint64_t& id) {
                if(const uint64_t mapped = id != 0 ? FindRemap(sortedMap, id) : 0)
                    id = mapped;
            });
        }

        void RemapPrefabLink(Entity entity, std::span<const IDRemap> sortedMap)
        {
            entt::registry& registry = entity.GetScene()->GetRegistry();
            PrefabLinkComponent* link = registry.try_get<PrefabLinkComponent>(entity.Raw());
            if(!link)
                return;

            if(const uint64_t newRoot = FindRemap(sortedMap, link->Instance.Get()))
                link->Instance = UUID(newRoot);
            else
                registry.remove<PrefabLinkComponent>(entity.Raw());
        }
    } // namespace PrefabUtils

} // namespace Surge
