// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Prefab/PrefabEditing.hpp"
#include "Surge/Core/Core.hpp"
#include "Surge/Asset/AssetManager.hpp"
#include "Surge/ECS/Components/ScriptComponent.hpp"
#include "Surge/Utility/Filesystem.hpp"

#include "Asset/AssetDatabase.hpp"
#include "Asset/AssetExtensions.hpp"
#include "Asset/AssetFileOps.hpp"
#include "Asset/SourceIO/PrefabSourceIO.hpp"
#include "Asset/SourceIO/SceneSourceIO.hpp"
#include "History/SceneCommands.hpp"
#include "StatusBar/EditorStatusBar.hpp"
#include "Editor.hpp"

#include <json/json.hpp>
#include <algorithm>
#include <unordered_map>

namespace Surge::PrefabEditing
{
    namespace
    {
        using Json = nlohmann::json;

        // Component keys of SceneSourceIO::EntityToJson
        const String& IDKey()
        {
            static const String sKey = SurgeReflect::GetReflection<IDComponent>()->GetName();
            return sKey;
        }

        const String& InstanceKey()
        {
            static const String sKey = SurgeReflect::GetReflection<PrefabInstanceComponent>()->GetName();
            return sKey;
        }

        const String& LinkKey()
        {
            static const String sKey = SurgeReflect::GetReflection<PrefabLinkComponent>()->GetName();
            return sKey;
        }

        // Never compared or synced: an instance has its own UUIDs, its own instance data and its own links
        bool IsIgnoredKey(const String& key) { return key == IDKey() || key == InstanceKey() || key == LinkKey(); }

        // Every instance root is named and placed on its own: these fields are never overrides
        bool IsImplicit(bool isRoot, const String& path)
        {
            if(!isRoot)
                return false;
            static const String sName = SurgeReflect::GetReflection<NameComponent>()->GetName() + ".Name";
            static const String sPosition = SurgeReflect::GetReflection<TransformComponent>()->GetName() + ".Position";
            static const String sRotation = SurgeReflect::GetReflection<TransformComponent>()->GetName() + ".Rotation";
            return path == sName || path == sPosition || path == sRotation;
        }

        Json ToJson(Entity entity) { return Json::parse(SceneSourceIO::EntityToJson(entity), nullptr, false); }

        Editor* GetEditor() { return static_cast<Editor*>(Core::GetClient()); }

        bool HasOverride(const Vector<PrefabOverride>& overrides, UUID source, const String& path)
        {
            return std::any_of(overrides.begin(), overrides.end(), [&](const PrefabOverride& item) { return item.Source == source && item.Path == path; });
        }

        bool AddOverride(PrefabInstanceComponent& link, UUID source, const String& path)
        {
            if(HasOverride(link.Overrides, source, path))
                return false;
            link.Overrides.emplace_back(source, path);
            return true;
        }

        bool RemoveOverride(PrefabInstanceComponent& link, UUID source, const String& path)
        {
            return std::erase_if(link.Overrides, [&](const PrefabOverride& item) { return item.Source == source && item.Path == path; }) > 0;
        }

        // "+Key", "-Key" and "Key.<field>"
        bool IsComponentOverride(const PrefabOverride& item, UUID source, const String& componentKey)
        {
            if(item.Source != source || item.Path.empty())
                return false;
            if(item.Path[0] == '+' || item.Path[0] == '-')
                return item.Path.size() > 1 && std::string_view(item.Path).substr(1) == componentKey;
            return item.Path.size() > componentKey.size() && item.Path.starts_with(componentKey) && item.Path[componentKey.size()] == '.';
        }

        // Entity references in a component's JSON: script lists ("Scripts"[i]."Fields"), canvas fields ("Fields") and joints ("Joints"[i]."ConnectedEntity")
        template<typename MapFn>
        void RemapJsonReferences(Json& component, const MapFn& map)
        {
            auto remapFields = [&map](Json& fields) {
                if(!fields.is_array())
                    return;
                for(Json& field : fields)
                {
                    if(!field.is_object())
                        continue;
                    const auto valueIt = field.find("Value");
                    if(valueIt == field.end())
                        continue;
                    const String type = field.value("Type", String());
                    Json& value = *valueIt;
                    if(type == "ENTITY" && value.is_number())
                        value = map(value.get<uint64_t>());
                    else if(type == "ARRAY" && field.value("ElementType", String()) == "ENTITY" && value.is_array())
                    {
                        for(Json& element : value)
                        {
                            if(element.is_number())
                                element = map(element.get<uint64_t>());
                        }
                    }
                }
            };

            if(!component.is_object())
                return;
            if(const auto scripts = component.find("Scripts"); scripts != component.end() && scripts->is_array())
            {
                for(Json& script : *scripts)
                {
                    if(!script.is_object())
                        continue;
                    if(const auto fields = script.find("Fields"); fields != script.end())
                        remapFields(*fields);
                }
            }
            if(const auto fields = component.find("Fields"); fields != component.end())
                remapFields(*fields);
            if(const auto joints = component.find("Joints"); joints != component.end() && joints->is_array())
            {
                for(Json& joint : *joints)
                {
                    if(!joint.is_object())
                        continue;
                    if(const auto connected = joint.find("ConnectedEntity"); connected != joint.end() && connected->is_number() && connected->get<uint64_t>() != 0)
                        *connected = map(connected->get<uint64_t>());
                }
            }
        }

        // The prefab's entity UUIDs
        SourceSet CollectSources(const Prefab& prefab)
        {
            SourceSet sources;
            Vector<Entity> tree;
            PrefabUtils::CollectTree(prefab.GetRoot(), tree);
            sources.reserve(tree.size());
            for(const Entity& entity : tree)
                sources.insert(SceneEditUtils::GetUUID(entity).Get());
            return sources;
        }

        // An instance's entities by the prefab entity they come from (prefab entity UUID -> instance entity UUID), from one walk of its tree.
        // Entities added on the instance are not in it. Two entities claiming the same prefab entity (a hand edited file): the first in hierarchy order
        using InstanceMap = std::unordered_map<uint64_t, uint64_t>;

        InstanceMap MapInstance(Entity root)
        {
            Vector<Entity> tree;
            PrefabUtils::CollectTree(root, tree);
            const UUID rootID = SceneEditUtils::GetUUID(root);

            InstanceMap map;
            map.reserve(tree.size());
            for(const Entity& entity : tree)
            {
                if(const UUID source = PrefabUtils::GetSource(entity, rootID); source.IsValid())
                    map.emplace(source.Get(), SceneEditUtils::GetUUID(entity).Get());
            }
            return map;
        }

        Entity FindMapped(Scene& scene, const InstanceMap& map, UUID source)
        {
            const auto it = map.find(source.Get());
            return it != map.end() ? scene.FindEntityByUUID(UUID(it->second)) : Entity {};
        }

        // The instance entity made from the prefab entity 'source' (null when there is none), without a map: a walk of the tree that allocates
        // nothing, for code that runs every frame (override lists)
        Entity FindInstanceEntity(Entity root, UUID source)
        {
            if(!root || !source.IsValid())
                return {};

            Scene* scene = root.GetScene();
            entt::registry& registry = scene->GetRegistry();
            const UUID rootID = SceneEditUtils::GetUUID(root);
            auto visit = [&](auto&& self, entt::entity entity) -> entt::entity {
                if(PrefabUtils::GetSource(Entity(entity, scene), rootID) == source)
                    return entity;
                const RelationshipComponent& rel = registry.get<RelationshipComponent>(entity);
                for(entt::entity child = static_cast<entt::entity>(rel.FirstChild); child != entt::null;
                    child = static_cast<entt::entity>(registry.get<RelationshipComponent>(child).NextSibling))
                {
                    if(const entt::entity found = self(self, child); found != entt::null)
                        return found;
                }
                return entt::null;
            };

            const entt::entity found = visit(visit, root.Raw());
            return found != entt::null ? Entity(found, scene) : Entity {};
        }

        // "Surge::TransformComponent" -> "Transform"
        String ShortComponentName(const String& key)
        {
            String name = key.starts_with("Surge::") ? key.substr(7) : key;
            if(name.size() > 9 && name.ends_with("Component"))
                name.resize(name.size() - 9);
            return name;
        }

        // Scenes in the registry, sorted (the registry map has no stable order), copied: loading one may register assets
        Vector<AssetID> CollectScenes()
        {
            Vector<Pair<String, AssetID>> scenes;
            for(const auto& [id, metadata] : Core::GetAssetManager()->GetRegistryMap())
            {
                if(metadata.Type == AssetType::SCENE && !HasFlag(metadata.Flags, AssetFlags::MISSING) && !HasFlag(metadata.Flags, AssetFlags::MEMORY))
                    scenes.emplace_back(metadata.RelativePath, id);
            }
            std::sort(scenes.begin(), scenes.end(), [](const auto& a, const auto& b) { return a.Data1 < b.Data1; });

            Vector<AssetID> ids;
            ids.reserve(scenes.size());
            for(const auto& scene : scenes)
                ids.push_back(scene.Data2);
            return ids;
        }

        // A plain text search of the scene's source: only scenes mentioning it are loaded
        bool SourceMentions(AssetID sceneID, const String& needle)
        {
            const AssetMetadata& metadata = Core::GetAssetManager()->GetMetadata(sceneID);
            String text;
            return Filesystem::ReadTextFile(AssetDatabase::Get().GetAbsolutePath(metadata.RelativePath), text) && text.find(needle) != String::npos;
        }

        // Runs 'mutate' on an instance tree and records the whole change as one undo step (edit mode)
        template <typename Func>
        void RecordTreeChange(Entity root, const String& stepName, Func&& mutate)
        {
            Editor* editor = GetEditor();
            EditorHistory& history = editor->GetHistory();
            const bool record = !editor->IsPlaying() && root.GetScene() == editor->GetCurrentScene().Raw();

            if(record)
                history.FlushTracked();
            EntityTreeSnapshot before = record ? EntityTreeSnapshot::Capture(root) : EntityTreeSnapshot {};
            Scene* scene = root.GetScene();
            const UUID rootID = SceneEditUtils::GetUUID(root);

            mutate();

            Entity after = SceneEditUtils::FindEntity(*scene, rootID);
            if(record && after)
                history.PushApplied(CreateScope<EntityTreeChangeCommand>(stepName, std::move(before), EntityTreeSnapshot::Capture(after)));
        }

        // Writes the instance's values of 'items' into the prefab, then saves it and updates every instance
        void ApplyOverrides(Entity root, const Vector<PrefabOverride>& items)
        {
            Editor* editor = GetEditor();
            if(!root || items.empty() || editor->IsPlaying() || !root.HasComponent<PrefabInstanceComponent>())
                return;

            const AssetID prefabID = root.GetComponent<PrefabInstanceComponent>().Prefab;
            Ref<Prefab> prefab = GetPrefab(prefabID);
            if(!prefab)
                return;

            editor->GetHistory().FlushTracked();
            Scene& scene = *root.GetScene();
            Scene& templateScene = prefab->GetTemplate();
            const UUID instanceRoot = SceneEditUtils::GetUUID(root);
            const UUID prefabRoot = prefab->GetRootID();
            const SourceSet sources = CollectSources(*prefab);
            const InstanceMap instanceOf = MapInstance(root);

            // Entity fields of the instance -> the prefab's UUIDs (references outside the instance can't live in a prefab)
            auto toPrefab = [&](uint64_t id) -> uint64_t {
                if(id == 0)
                    return 0;
                const UUID source = PrefabUtils::GetSource(scene.FindEntityByUUID(UUID(id)), instanceRoot);
                return sources.contains(source.Get()) ? source.Get() : 0;
            };

            SourceSet removed;
            Vector<PrefabOverride> applied;
            for(int pass = 0; pass < 2; pass++) // Deleted entities last, other overrides may target their descendants
            {
                for(const PrefabOverride& item : items)
                {
                    const bool deletesEntity = item.Path == "-";
                    if(deletesEntity != (pass == 1))
                        continue;

                    Entity prefabEntity = templateScene.FindEntityByUUID(item.Source);
                    if(!prefabEntity)
                        continue;

                    if(deletesEntity)
                    {
                        if(item.Source == prefabRoot)
                            continue;
                        Vector<Entity> tree;
                        PrefabUtils::CollectTree(prefabEntity, tree);
                        for(const Entity& entity : tree)
                            removed.insert(SceneEditUtils::GetUUID(entity).Get());
                        templateScene.DestroyEntityImmediate(prefabEntity);
                        applied.push_back(item);
                        continue;
                    }

                    Entity instance = FindMapped(scene, instanceOf, item.Source);
                    if(!instance || item.Path.size() < 2)
                        continue;

                    Json prefabJson = ToJson(prefabEntity);
                    const Json instanceJson = ToJson(instance);
                    if(prefabJson.is_discarded() || instanceJson.is_discarded())
                        continue;

                    if(item.Path[0] == '+' || item.Path[0] == '-')
                    {
                        const String key = item.Path.substr(1);
                        if(item.Path[0] == '-')
                            prefabJson.erase(key);
                        else if(const auto value = instanceJson.find(key); value != instanceJson.end())
                        {
                            Json& component = prefabJson[key];
                            component = *value;
                            RemapJsonReferences(component, toPrefab);
                        }
                    }
                    else
                    {
                        const size_t dot = item.Path.find('.');
                        if(dot == String::npos)
                            continue;
                        const String key = item.Path.substr(0, dot);
                        const String field = item.Path.substr(dot + 1);
                        const auto prefabComponent = prefabJson.find(key);
                        const auto instanceComponent = instanceJson.find(key);
                        if(prefabComponent == prefabJson.end() || instanceComponent == instanceJson.end())
                            continue;
                        const auto value = instanceComponent->find(field);
                        if(value == instanceComponent->end())
                            continue;
                        (*prefabComponent)[field] = *value;
                        RemapJsonReferences(*prefabComponent, toPrefab);
                    }

                    SceneSourceIO::EntityFromJson(prefabJson.dump(), prefabEntity);
                    applied.push_back(item);
                }
            }

            if(applied.empty())
                return;

            PrefabInstanceComponent& link = root.GetComponent<PrefabInstanceComponent>();
            for(const PrefabOverride& item : applied)
                RemoveOverride(link, item.Source, item.Path);

            prefab->UpdateContentHash();
            if(!AssetDatabase::Get().Save(prefabID))
            {
                EditorStatusBar::Get().Notify(Severity::Error, "Could not save the prefab, see the Console");
                return;
            }
            PropagateToScenes(prefabID, removed);
            EditorStatusBar::Get().Notify(Severity::Info, std::format("Applied {} override{} to {}", applied.size(), applied.size() == 1 ? "" : "s",
                                                                      Filesystem::GetFilenameWithExt(Core::GetAssetManager()->GetMetadata(prefabID).RelativePath)));
        }
    } // namespace

    //////////////////////////////////////////////////////////////////////////
    // Queries
    //////////////////////////////////////////////////////////////////////////

    Ref<Prefab> GetPrefab(AssetID id)
    {
        AssetManager* assetManager = Core::GetAssetManager();
        if(!id.IsValid() || !assetManager->IsRegistered(id) || assetManager->GetMetadata(id).Type != AssetType::PREFAB)
            return nullptr;
        if(Ref<Prefab> loaded = assetManager->GetLoaded<Prefab>(id))
            return loaded;
        return assetManager->Load<Prefab>(id);
    }

    InstanceInfo Describe(Entity entity)
    {
        InstanceInfo info;
        info.Root = PrefabUtils::FindInstanceRoot(entity);
        if(!info.Root)
            return info;

        info.IsRoot = info.Root == entity;
        info.Asset = GetPrefab(info.Root.GetComponent<PrefabInstanceComponent>().Prefab);
        if(!info.Asset)
            return info;

        // Linked to this instance and the prefab still has that entity, otherwise it is the instance's own
        const UUID source = PrefabUtils::GetSource(entity, SceneEditUtils::GetUUID(info.Root));
        if(source.IsValid() && info.Asset->GetTemplate().FindEntityByUUID(source))
            info.Source = source;
        return info;
    }

    const Vector<PrefabOverride>& GetOverrides(Entity root)
    {
        static const Vector<PrefabOverride> sNone;
        const PrefabInstanceComponent* link = root ? root.TryGetComponent<PrefabInstanceComponent>() : nullptr;
        return link ? link->Overrides : sNone;
    }

    bool HasComponentOverrides(Entity root, UUID source, const String& componentKey)
    {
        const Vector<PrefabOverride>& overrides = GetOverrides(root);
        return std::any_of(overrides.begin(), overrides.end(), [&](const PrefabOverride& item) { return IsComponentOverride(item, source, componentKey); });
    }

    String DescribeOverride(Entity root, const PrefabOverride& item)
    {
        String entityName = "Entity";
        if(Ref<Prefab> prefab = GetPrefab(root.GetComponent<PrefabInstanceComponent>().Prefab))
        {
            Entity instance = FindInstanceEntity(root, item.Source);
            Entity prefabEntity = prefab->GetTemplate().FindEntityByUUID(item.Source);
            entityName = SceneEditUtils::GetName(instance ? instance : prefabEntity);
        }

        if(item.Path == "-")
            return std::format("{}: deleted", entityName);
        if(item.Path.size() > 1 && item.Path[0] == '+')
            return std::format("{}: added {}", entityName, ShortComponentName(item.Path.substr(1)));
        if(item.Path.size() > 1 && item.Path[0] == '-')
            return std::format("{}: removed {}", entityName, ShortComponentName(item.Path.substr(1)));

        const size_t dot = item.Path.find('.');
        if(dot == String::npos)
            return std::format("{}: {}", entityName, item.Path);
        return std::format("{}: {}.{}", entityName, ShortComponentName(item.Path.substr(0, dot)), item.Path.substr(dot + 1));
    }

    //////////////////////////////////////////////////////////////////////////
    // Create & place
    //////////////////////////////////////////////////////////////////////////

    AssetID CreateFromEntity(Entity entity, const String& requestedPath)
    {
        Editor* editor = GetEditor();
        if(!entity || editor->IsPlaying())
            return AssetID(AssetID::INVALID);

        AssetManager* assetManager = Core::GetAssetManager();
        String relativePath = Path(requestedPath).generic_string();
        const char* extension = GetExtensionFromAssetType(AssetType::PREFAB);
        if(Path(relativePath).extension() != extension)
            relativePath += extension;
        const Path absolutePath = Path(assetManager->GetAssetsDirectory()) / relativePath;
        if(assetManager->GetIDFromPath(relativePath).IsValid() || Filesystem::Exists(absolutePath))
        {
            EditorStatusBar::Get().Notify(Severity::Warn, std::format("'{}' already exists, pick another name", relativePath));
            return AssetID(AssetID::INVALID);
        }
        Filesystem::CreateOrEnsureDirectories(absolutePath.parent_path());

        const String name = Path(relativePath).stem().string();
        editor->GetHistory().FlushTracked();

        // The template: a copy of the tree. Its fresh UUIDs become the prefab entities' UUIDs, the entity's own tree links to them below.
        // CopyEntityTree already pointed Entity fields inside the tree at the copies
        Ref<Scene> templateScene = Scene::Create(name, Core::GetSceneContext(), false);
        Entity copyRoot = templateScene->CopyEntityTree(entity, {});
        Vector<Entity> originals, copies;
        PrefabUtils::CollectTree(entity, originals);
        PrefabUtils::CollectTree(copyRoot, copies);

        Vector<UUID> sources; // Prefab entity UUIDs, same order as 'originals' (both trees are walked the same way)
        sources.reserve(copies.size());
        SourceSet sourceSet;
        sourceSet.reserve(copies.size());
        for(const Entity& copy : copies)
        {
            sources.push_back(SceneEditUtils::GetUUID(copy));
            sourceSet.insert(sources.back().Get());
        }

        // Entity fields pointing outside the tree can't be in a prefab: cleared, the instance keeps its value as an override.
        // Instances inside the tree are stored unpacked (no nested prefabs yet): their roots and links go
        Vector<PrefabOverride> overrides;
        entt::registry& templateRegistry = templateScene->GetRegistry();
        const Uint nested = static_cast<Uint>(templateRegistry.view<PrefabInstanceComponent>().size());
        templateRegistry.clear<PrefabInstanceComponent, PrefabLinkComponent>();
        for(size_t i = 0; i < copies.size(); i++)
        {
            bool external = false;
            PrefabUtils::ForEachEntityReference(copies[i], [&](uint64_t& id) {
                if(id != 0 && !sourceSet.contains(id))
                {
                    id = 0;
                    external = true;
                }
            });
            if(external)
            {
                if(copies[i].HasComponent<ScriptComponent>())
                    overrides.emplace_back(sources[i], SurgeReflect::GetReflection<ScriptComponent>()->GetName() + ".Scripts");
                if(copies[i].HasComponent<UICanvasComponent>())
                    overrides.emplace_back(sources[i], SurgeReflect::GetReflection<UICanvasComponent>()->GetName() + ".Fields");
                if(copies[i].HasComponent<JointComponent>())
                    overrides.emplace_back(sources[i], SurgeReflect::GetReflection<JointComponent>()->GetName() + ".Joints");
            }
        }
        if(nested > 0)
            Log<Severity::Warn>("[Prefab] '{}': {} prefab instance{} inside it {} stored unpacked (nested prefabs are not supported)", name, nested, nested == 1 ? "" : "s", nested == 1 ? "is" : "are");

        // Spawned without a position, an instance starts at the origin
        TransformComponent& rootTransform = copyRoot.GetComponent<TransformComponent>();
        rootTransform.Position = glm::vec3(0.0f);
        rootTransform.MarkDirty();

        Ref<Prefab> prefab = AssetDatabase::Get().Create<Prefab>(relativePath, templateScene, sources.front());
        if(!prefab)
            return AssetID(AssetID::INVALID);

        // The entity's tree becomes the first instance: every entity links to its template copy, instances that were inside it are unpacked
        // like in the prefab
        RecordTreeChange(entity, std::format("Create Prefab '{}'", name), [&]() {
            entt::registry& registry = entity.GetScene()->GetRegistry();
            const UUID instanceRoot = SceneEditUtils::GetUUID(entity);
            for(size_t i = 0; i < originals.size() && i < sources.size(); i++)
            {
                registry.remove<PrefabInstanceComponent>(originals[i].Raw());
                registry.emplace_or_replace<PrefabLinkComponent>(originals[i].Raw(), instanceRoot, sources[i]);
            }

            PrefabInstanceComponent& instance = registry.emplace<PrefabInstanceComponent>(entity.Raw());
            instance.Prefab = prefab->GetID();
            instance.ContentHash = prefab->GetContentHash();
            instance.Overrides = std::move(overrides);
        });

        EditorStatusBar::Get().Notify(Severity::Info, std::format("Created prefab {}", relativePath));
        return prefab->GetID();
    }

    AssetID CreateFromEntityInFolder(Entity entity, const Path& absoluteFolder)
    {
        if(!entity)
            return AssetID(AssetID::INVALID);

        String name = SceneEditUtils::GetName(entity);
        String error;
        if(!AssetFileOps::IsValidName(name, error))
            name = "Prefab";
        const Path path = AssetFileOps::MakeUnique(absoluteFolder / (name + GetExtensionFromAssetType(AssetType::PREFAB)));
        return CreateFromEntity(entity, AssetFileOps::ToRelative(path));
    }

    Entity Place(Scene& scene, AssetID prefabID, Entity parent)
    {
        Ref<Prefab> prefab = GetPrefab(prefabID);
        if(!prefab)
        {
            EditorStatusBar::Get().Notify(Severity::Error, "The prefab could not be loaded, see the Console");
            return {};
        }
        Entity root = scene.Instantiate(*prefab, parent);
        if(root)
            root.GetComponent<NameComponent>().Name = Path(Core::GetAssetManager()->GetMetadata(prefabID).RelativePath).stem().string();
        return root;
    }

    //////////////////////////////////////////////////////////////////////////
    // Overrides
    //////////////////////////////////////////////////////////////////////////

    bool RecordEdit(Entity edited, const String& beforeText, const String& afterText)
    {
        InstanceInfo info = Describe(edited); // Not const: its root's overrides change below
        if(!info.Root || !info.Asset || !info.Source.IsValid())
            return false; // Not in an instance, the prefab is missing, or the entity was added on the instance (all of it is the instance's)

        const Json before = Json::parse(beforeText, nullptr, false);
        const Json after = Json::parse(afterText, nullptr, false);
        const Json prefabJson = ToJson(info.Asset->GetTemplate().FindEntityByUUID(info.Source));
        if(before.is_discarded() || after.is_discarded() || prefabJson.is_discarded())
            return false;

        PrefabInstanceComponent& link = info.Root.GetComponent<PrefabInstanceComponent>();
        const UUID source = info.Source;
        bool changed = false;

        for(auto it = after.begin(); it != after.end(); ++it)
        {
            const String& key = it.key();
            if(IsIgnoredKey(key) || !it.value().is_object())
                continue;

            const auto previousIt = before.find(key);
            if(previousIt == before.end()) // Added
            {
                const auto prefabIt = prefabJson.find(key);
                if(prefabIt == prefabJson.end())
                {
                    changed |= AddOverride(link, source, "+" + key);
                    continue;
                }

                // A prefab component added back: no longer removed, its values that differ from the prefab's are overrides
                changed |= RemoveOverride(link, source, "-" + key);
                const Json& prefabComponent = *prefabIt;
                for(auto field = it.value().begin(); field != it.value().end(); ++field)
                {
                    const String path = key + "." + field.key();
                    if(IsImplicit(info.IsRoot, path))
                        continue;
                    const auto prefabField = prefabComponent.find(field.key());
                    if(prefabField == prefabComponent.end() || *prefabField != field.value())
                        changed |= AddOverride(link, source, path);
                }
                continue;
            }

            const Json& previous = *previousIt;
            if(previous == it.value() || HasOverride(link.Overrides, source, "+" + key))
                continue; // Unchanged, or a component of the instance's own

            for(auto field = it.value().begin(); field != it.value().end(); ++field)
            {
                const String path = key + "." + field.key();
                if(IsImplicit(info.IsRoot, path))
                    continue;
                const auto previousField = previous.find(field.key());
                if(previousField == previous.end() || *previousField != field.value())
                    changed |= AddOverride(link, source, path);
            }
        }

        for(auto it = before.begin(); it != before.end(); ++it) // Removed
        {
            const String& key = it.key();
            if(IsIgnoredKey(key) || after.contains(key))
                continue;

            if(prefabJson.contains(key))
            {
                changed |= std::erase_if(link.Overrides, [&](const PrefabOverride& item) { return IsComponentOverride(item, source, key); }) > 0;
                changed |= AddOverride(link, source, "-" + key);
            }
            else
                changed |= RemoveOverride(link, source, "+" + key);
        }

        return changed && info.IsRoot;
    }

    void Revert(Entity root, const PrefabOverride& item)
    {
        const PrefabOverride target = item; // 'item' lives in the list this changes
        Ref<Prefab> prefab = root ? GetPrefab(root.GetComponent<PrefabInstanceComponent>().Prefab) : nullptr;
        if(!prefab)
            return;

        RecordTreeChange(root, std::format("Revert {}", DescribeOverride(root, target)), [&]() {
            RemoveOverride(root.GetComponent<PrefabInstanceComponent>(), target.Source, target.Path);
            SyncInstance(root, *prefab);
        });
    }

    void RevertComponent(Entity root, UUID source, const String& componentKey)
    {
        Ref<Prefab> prefab = root ? GetPrefab(root.GetComponent<PrefabInstanceComponent>().Prefab) : nullptr;
        if(!prefab)
            return;

        RecordTreeChange(root, std::format("Revert {} to the prefab", ShortComponentName(componentKey)), [&]() {
            std::erase_if(root.GetComponent<PrefabInstanceComponent>().Overrides, [&](const PrefabOverride& item) { return IsComponentOverride(item, source, componentKey); });
            SyncInstance(root, *prefab);
        });
    }

    void RevertAll(Entity root)
    {
        Ref<Prefab> prefab = root ? GetPrefab(root.GetComponent<PrefabInstanceComponent>().Prefab) : nullptr;
        if(!prefab)
            return;

        RecordTreeChange(root, std::format("Revert '{}' to its prefab", SceneEditUtils::GetName(root)), [&]() {
            root.GetComponent<PrefabInstanceComponent>().Overrides.clear();

            // Entities added on the instance go too (not linked to one of the prefab's entities)
            const SourceSet sources = CollectSources(*prefab);
            const UUID instanceRoot = SceneEditUtils::GetUUID(root);
            Vector<Entity> tree;
            PrefabUtils::CollectTree(root, tree);
            Vector<UUID> added;
            for(const Entity& entity : tree)
            {
                if(entity != root && !sources.contains(PrefabUtils::GetSource(entity, instanceRoot).Get()))
                    added.push_back(SceneEditUtils::GetUUID(entity));
            }
            for(const UUID id : added)
            {
                if(Entity entity = root.GetScene()->FindEntityByUUID(id))
                    root.GetScene()->DestroyEntityImmediate(entity); // An added entity under another added one is gone already
            }

            SyncInstance(root, *prefab);
        });
    }

    void Apply(Entity root, const PrefabOverride& item)
    {
        const Vector<PrefabOverride> items = { item };
        ApplyOverrides(root, items);
    }

    void ApplyComponent(Entity root, UUID source, const String& componentKey)
    {
        Vector<PrefabOverride> items;
        for(const PrefabOverride& item : GetOverrides(root))
        {
            if(IsComponentOverride(item, source, componentKey))
                items.push_back(item);
        }
        ApplyOverrides(root, items);
    }

    void ApplyAll(Entity root)
    {
        const Vector<PrefabOverride> items = GetOverrides(root);
        ApplyOverrides(root, items);
    }

    void Unpack(Entity root)
    {
        if(!root || !root.HasComponent<PrefabInstanceComponent>())
            return;

        // The instance data and its entities' links: plain entities from now on
        RecordTreeChange(root, std::format("Unpack '{}'", SceneEditUtils::GetName(root)), [&]() {
            const UUID instanceRoot = SceneEditUtils::GetUUID(root);
            entt::registry& registry = root.GetScene()->GetRegistry();
            Vector<Entity> tree;
            PrefabUtils::CollectTree(root, tree);
            for(const Entity& entity : tree)
            {
                if(PrefabUtils::GetSource(entity, instanceRoot).IsValid())
                    registry.remove<PrefabLinkComponent>(entity.Raw());
            }
            registry.remove<PrefabInstanceComponent>(root.Raw());
        });
    }

    bool DeleteFromInstance(Entity entity)
    {
        const InstanceInfo info = Describe(entity);
        if(!info.Root || !info.Asset || info.IsRoot || !info.Source.IsValid() || GetEditor()->IsPlaying())
            return false;

        // Immediate, inside the recorded change: the "after" snapshot must not have the entity anymore
        Entity root = info.Root;
        const UUID source = info.Source;
        RecordTreeChange(root, std::format("Delete '{}'", SceneEditUtils::GetName(entity)), [&]() {
            PrefabInstanceComponent& link = root.GetComponent<PrefabInstanceComponent>();
            AddOverride(link, source, "-"); // Its descendants go with it: the sync skips the subtree of a deleted entity
            root.GetScene()->DestroyEntityImmediate(entity);
        });
        return true;
    }

    //////////////////////////////////////////////////////////////////////////
    // Sync
    //////////////////////////////////////////////////////////////////////////

    bool SyncInstance(Entity root, const Prefab& prefab, const SourceSet* removedSources)
    {
        Entity prefabRootEntity = prefab.GetRoot();
        if(!root || !prefabRootEntity || !root.HasComponent<PrefabInstanceComponent>())
            return false;

        Scene& scene = *root.GetScene();
        const UUID instanceRoot = SceneEditUtils::GetUUID(root);
        const UUID prefabRoot = prefab.GetRootID();

        Vector<Entity> prefabTree;
        PrefabUtils::CollectTree(prefabRootEntity, prefabTree);
        const SourceSet sources = CollectSources(prefab);

        // A copy: EntityFromJson rewrites the root's components below
        const Vector<PrefabOverride> overrides = root.GetComponent<PrefabInstanceComponent>().Overrides;
        auto has = [&overrides](UUID source, const String& path) { return HasOverride(overrides, source, path); };

        bool changed = false;
        entt::registry& registry = scene.GetRegistry();
        if(!PrefabUtils::GetSource(root, instanceRoot).IsValid())
        {
            registry.emplace_or_replace<PrefabLinkComponent>(root.Raw(), instanceRoot, prefabRoot); // The root is always its prefab root's copy
            changed = true;
        }

        // Plan, parents first: the prefab entities to skip (deleted on the instance, with their descendants) and a UUID for every copy to create
        // (added to the prefab since). Known before anything is merged, so an Entity field can point at a copy that is created later
        InstanceMap instanceOf = MapInstance(root);
        SourceSet skipped;
        for(const Entity& prefabEntity : prefabTree)
        {
            const UUID source = SceneEditUtils::GetUUID(prefabEntity);
            const bool isRoot = source == prefabRoot;
            const UUID parentSource = isRoot ? UUID(UUID::INVALID) : SceneEditUtils::GetUUID(SceneEditUtils::GetParent(prefabEntity));
            if((!isRoot && skipped.contains(parentSource.Get())) || has(source, "-"))
                skipped.insert(source.Get());
            else if(!instanceOf.contains(source.Get()))
                instanceOf.emplace(source.Get(), UUID().Get()); // Its parent is mapped: the root always is, and parents come first
        }
        auto toInstance = [&instanceOf](uint64_t id) -> uint64_t {
            const auto it = instanceOf.find(id);
            return it != instanceOf.end() ? it->second : 0;
        };

        // Merge prefab -> instance, overrides kept
        for(const Entity& prefabEntity : prefabTree)
        {
            const UUID source = SceneEditUtils::GetUUID(prefabEntity);
            if(skipped.contains(source.Get()))
                continue;
            const bool isRoot = source == prefabRoot;

            Json prefabJson = ToJson(prefabEntity);
            if(prefabJson.is_discarded())
                continue;
            prefabJson.erase(IDKey());
            prefabJson.erase(InstanceKey());
            prefabJson.erase(LinkKey());
            for(auto it = prefabJson.begin(); it != prefabJson.end(); ++it)
                RemapJsonReferences(it.value(), toInstance);

            const UUID instanceID = UUID(instanceOf.at(source.Get()));
            Entity instance = scene.FindEntityByUUID(instanceID);
            if(!instance)
            {
                // Added to the prefab since: created under its parent's copy (made earlier in this loop or already there), with its planned UUID
                Entity parentInstance = FindMapped(scene, instanceOf, SceneEditUtils::GetUUID(SceneEditUtils::GetParent(prefabEntity)));
                scene.CreateEntityWithID(instance, instanceID, "");
                SceneSourceIO::EntityFromJson(prefabJson.dump(), instance);
                scene.SetParent(instance, parentInstance);
                registry.emplace_or_replace<PrefabLinkComponent>(instance.Raw(), instanceRoot, source);
                changed = true;
                continue;
            }

            const Json instanceJson = ToJson(instance);
            if(instanceJson.is_discarded())
                continue;

            Json merged = instanceJson;
            for(auto it = prefabJson.begin(); it != prefabJson.end(); ++it)
            {
                const String& key = it.key();
                const auto target = merged.find(key);
                if(target == merged.end())
                {
                    if(!has(source, "-" + key))
                        merged[key] = it.value(); // Added to the prefab
                    continue;
                }
                if(has(source, "+" + key) || !it.value().is_object())
                    continue;

                for(auto field = it.value().begin(); field != it.value().end(); ++field)
                {
                    const String path = key + "." + field.key();
                    if(!IsImplicit(isRoot, path) && !has(source, path))
                        (*target)[field.key()] = field.value();
                }
            }
            for(auto it = instanceJson.begin(); it != instanceJson.end(); ++it)
            {
                const String& key = it.key();
                if(!IsIgnoredKey(key) && !prefabJson.contains(key) && !has(source, "+" + key))
                    merged.erase(key); // Removed from the prefab
            }

            if(merged != instanceJson)
            {
                SceneSourceIO::EntityFromJson(merged.dump(), instance);
                changed = true;
            }
        }

        // Prefab entities deleted from the prefab: their copies go (entities added on the instance below them too)
        if(removedSources)
        {
            for(const uint64_t removed : *removedSources)
            {
                if(removed == prefabRoot.Get() || sources.contains(removed))
                    continue;
                if(Entity instance = FindMapped(scene, instanceOf, UUID(removed))) // A descendant already went with its parent
                {
                    scene.DestroyEntityImmediate(instance);
                    changed = true;
                }
            }
        }

        // Overrides of entities the prefab no longer has are dropped
        PrefabInstanceComponent& link = root.GetComponent<PrefabInstanceComponent>();
        changed |= std::erase_if(link.Overrides, [&sources](const PrefabOverride& item) { return !sources.contains(item.Source.Get()); }) > 0;
        link.ContentHash = prefab.GetContentHash();
        return changed;
    }

    Uint SyncScene(Scene& scene, AssetID prefabID, const SourceSet* removedSources, bool onlyStale)
    {
        // UUIDs first: syncing creates and destroys entities
        Vector<UUID> roots;
        entt::registry& registry = scene.GetRegistry();
        for(const auto& [entity, link] : registry.view<PrefabInstanceComponent>().each())
        {
            if(!prefabID.IsValid() || link.Prefab == prefabID)
                roots.push_back(registry.get<IDComponent>(entity).ID);
        }

        Uint synced = 0;
        for(const UUID id : roots)
        {
            Entity root = scene.FindEntityByUUID(id);
            if(!root || !root.HasComponent<PrefabInstanceComponent>())
                continue;

            Ref<Prefab> prefab = GetPrefab(root.GetComponent<PrefabInstanceComponent>().Prefab);
            if(!prefab || (onlyStale && root.GetComponent<PrefabInstanceComponent>().ContentHash == prefab->GetContentHash()))
                continue;

            SyncInstance(root, *prefab, removedSources);
            synced++;
        }
        return synced;
    }

    void PropagateToScenes(AssetID prefabID, const SourceSet& removedSources)
    {
        Editor* editor = GetEditor();
        AssetManager* assetManager = Core::GetAssetManager();
        Uint updated = 0;

        // The edited scene: in memory, written now when it has no unsaved edits of its own (Prefab Mode: the scene waiting behind it is on disk)
        Scene* active = editor->IsEditingPrefab() || editor->IsPlaying() ? nullptr : editor->GetCurrentScene().Raw();
        const AssetID activeID = active ? active->GetID() : AssetID(AssetID::INVALID);
        if(active && SyncScene(*active, prefabID, &removedSources, false) > 0)
        {
            if(activeID.IsValid() && assetManager->IsRegistered(activeID) && !editor->GetHistory().IsDirty())
            {
                AssetDatabase::Get().Save(activeID);
                editor->GetHistory().MarkSaved();
            }
            updated++;
        }

        const String needle = std::to_string(prefabID.Get());
        for(const AssetID sceneID : CollectScenes())
        {
            if(sceneID == activeID || !SourceMentions(sceneID, needle))
                continue;

            const bool wasLoaded = assetManager->IsLoaded(sceneID);
            bool saved = false;
            {
                Ref<Scene> scene = assetManager->Load<Scene>(sceneID);
                if(scene && SyncScene(*scene, prefabID, &removedSources, false) > 0)
                    saved = AssetDatabase::Get().Save(sceneID);
            }
            if(!wasLoaded)
                assetManager->Unload(sceneID);
            if(saved)
                updated++;
        }

        if(updated > 0)
            Log<Severity::Info>("[Prefab] {} updated in {} scene{}", assetManager->GetMetadata(prefabID).RelativePath, updated, updated == 1 ? "" : "s");
    }

    void SyncScenesOnDisk()
    {
        Editor* editor = GetEditor();
        AssetManager* assetManager = Core::GetAssetManager();
        const AssetID activeID = editor->IsEditingPrefab() ? AssetID(AssetID::INVALID) : editor->GetCurrentScene()->GetID();

        Uint updated = 0;
        for(const AssetID sceneID : CollectScenes())
        {
            if(!SourceMentions(sceneID, InstanceKey()))
                continue;

            if(sceneID == activeID && editor->GetHistory().IsDirty())
            {
                Ref<Scene> scene = assetManager->GetLoaded<Scene>(sceneID);
                if(scene && SyncScene(*scene, AssetID(AssetID::INVALID), nullptr, true) > 0)
                    Log<Severity::Warn>("[Prefab] {}: its prefab instances were updated, save the scene to export them", assetManager->GetMetadata(sceneID).RelativePath);
                continue;
            }

            const bool wasLoaded = assetManager->IsLoaded(sceneID);
            bool saved = false;
            {
                Ref<Scene> scene = assetManager->Load<Scene>(sceneID);
                if(scene && SyncScene(*scene, AssetID(AssetID::INVALID), nullptr, true) > 0)
                    saved = AssetDatabase::Get().Save(sceneID);
            }
            if(!wasLoaded)
                assetManager->Unload(sceneID);
            if(saved)
                updated++;
        }

        if(updated > 0)
            Log<Severity::Info>("[Prefab] Updated the prefab instances of {} scene{}", updated, updated == 1 ? "" : "s");
    }

    //////////////////////////////////////////////////////////////////////////
    // Prefab Mode
    //////////////////////////////////////////////////////////////////////////

    struct WorkingTemplate
    {
        Ref<Scene> Template;
        Uint Dropped = 0; // Entities outside the root's tree that aren't preview helpers
        Uint Nested = 0;  // Prefab instances stored unpacked
    };

    // Only the root's tree is the prefab: the preview helpers and anything else at the root level stay out
    static WorkingTemplate BuildTemplate(Scene& working, UUID prefabRoot, const Vector<UUID>& excluded)
    {
        SG_ASSERT(working.FindEntityByUUID(prefabRoot), "[Prefab] The working scene has no prefab root");

        WorkingTemplate result;
        result.Template = Scene::Create(working.GetName(), Core::GetSceneContext(), false);
        working.CopyTo(result.Template.Raw());

        Vector<UUID> strays;
        entt::registry& registry = result.Template->GetRegistry();
        for(const auto& [entity, rel] : registry.view<RelationshipComponent>().each())
        {
            const UUID id = registry.get<IDComponent>(entity).ID;
            if(rel.Parent == RELATIONSHIP_NULL && id != prefabRoot)
                strays.push_back(id);
        }
        for(const UUID id : strays)
        {
            if(std::find(excluded.begin(), excluded.end(), id) == excluded.end())
                result.Dropped++;
            if(Entity entity = result.Template->FindEntityByUUID(id))
                result.Template->DestroyEntityImmediate(entity);
        }

        // Instances placed inside the prefab are stored unpacked (no nested prefabs yet): their roots and links go
        result.Nested = static_cast<Uint>(registry.view<PrefabInstanceComponent>().size());
        registry.clear<PrefabInstanceComponent, PrefabLinkComponent>();
        return result;
    }

    String WorkingSceneToSource(AssetID prefabID, Scene& working, const Vector<UUID>& excluded)
    {
        const Ref<Prefab> prefab = GetPrefab(prefabID);
        if(!prefab || !working.FindEntityByUUID(prefab->GetRootID()))
            return {};

        Ref<Prefab> edited = Prefab::Create(BuildTemplate(working, prefab->GetRootID(), excluded).Template, prefab->GetRootID());
        return PrefabSourceIO::ToJson(*edited);
    }

    bool SaveFromWorkingScene(AssetID prefabID, Scene& working, const Vector<UUID>& excluded)
    {
        Ref<Prefab> prefab = GetPrefab(prefabID);
        if(!prefab)
            return false;

        const UUID prefabRoot = prefab->GetRootID();
        if(!working.FindEntityByUUID(prefabRoot))
        {
            EditorStatusBar::Get().Notify(Severity::Error, "The prefab's root entity was deleted: undo that (Ctrl+Z) before saving");
            return false;
        }

        const auto [templateScene, dropped, nested] = BuildTemplate(working, prefabRoot, excluded);
        if(dropped > 0)
            EditorStatusBar::Get().Notify(Severity::Warn, std::format("{} entit{} outside the prefab's root {} not saved: parent them under the root", dropped, dropped == 1 ? "y" : "ies",
                                                                      dropped == 1 ? "was" : "were"));
        if(nested > 0)
            Log<Severity::Warn>("[Prefab] {} prefab instance{} inside the prefab {} stored unpacked (nested prefabs are not supported)", nested, nested == 1 ? "" : "s", nested == 1 ? "is" : "are");

        // Entities the prefab lost: their copies in the instances are deleted
        const SourceSet oldSources = CollectSources(*prefab);
        prefab->SetTemplate(templateScene, prefabRoot);
        const SourceSet newSources = CollectSources(*prefab);
        SourceSet removed;
        for(const uint64_t id : oldSources)
        {
            if(!newSources.contains(id))
                removed.insert(id);
        }

        if(!AssetDatabase::Get().Save(prefabID))
            return false;
        PropagateToScenes(prefabID, removed);
        return true;
    }

} // namespace Surge::PrefabEditing
