// Copyright (c) - SurgeTechnologies - All rights reserved
#include "SceneFormat.hpp"
#include "Surge/Asset/AssetContext.hpp"
#include "Surge/Asset/AssetManager.hpp"
#include "Surge/Asset/Format/BinarySerialization.hpp"
#include "Surge/Asset/Format/Scene/SerializableComponents.hpp"
#include "Surge/ECS/Scene.hpp"
#include <algorithm>
#include <cstring>

namespace Surge::SceneBinary
{

    template <typename... Components>
    struct ComponentCount
    {
        static constexpr size_t VALUE = sizeof...(Components);
    };
    // One bit per serializable component, in the order of SERIALIZABLE_COMPONENTS
    using ComponentMask = uint64_t;
    static_assert(ComponentCount<SERIALIZABLE_COMPONENTS>::VALUE <= 64, "SceneBinary stores one bit per serializable component in a 64 bit mask");

    // Components stored in the editor section instead of the entities: never in a mask, so the Player never creates them
    template <typename T>
    inline constexpr bool IS_EDITOR_ONLY = std::is_same_v<T, PrefabLinkComponent>;

    template <typename... Components>
    static consteval ComponentMask ComputeEditorOnlyBits()
    {
        ComponentMask bits = 0;
        Uint bit = 0;
        ((bits |= ComponentMask(IS_EDITOR_ONLY<Components> ? 1 : 0) << bit++), ...);
        return bits;
    }
    static constexpr ComponentMask EDITOR_ONLY_BITS = ComputeEditorOnlyBits<SERIALIZABLE_COMPONENTS>(); // Their mask bits, always 0 in a file

    // Relationship links are entt handles, only resolvable once every entity of the file exists
    struct PendingLinks
    {
        entt::entity Entity = entt::null;
        uint64_t Parent = 0;
        uint64_t FirstChild = 0;
        uint64_t PreviousSibling = 0;
        uint64_t NextSibling = 0;
        Uint ChildrenCount = 0;
    };
    using EntityList = Vector<std::pair<uint64_t, entt::entity>>; // (UUID, handle) of every entity read, sorted by UUID

    // UUID -> handle through the read's sorted list, entt::null when the file has no such entity
    static entt::entity FindEntity(const EntityList& entities, uint64_t id)
    {
        const auto it = std::lower_bound(entities.begin(), entities.end(), id, [](const auto& entry, uint64_t value) { return entry.first < value; });
        return it != entities.end() && it->first == id ? it->second : entt::null;
    }

    //////////////////////////////////////////////////////////////////////////
    // Schema
    //////////////////////////////////////////////////////////////////////////

    static void HashBytes(Uint& hash, const void* data, size_t size) // FNV-1a
    {
        const Byte* bytes = static_cast<const Byte*>(data);
        for(size_t i = 0; i < size; i++)
        {
            hash ^= bytes[i];
            hash *= 16777619u;
        }
    }

    // Field names + sizes of RenderSettings::VisitSavedFields: changing that list re-cooks every scene, like changing a component
    static void HashRenderSettingsLayout(Uint& hash)
    {
        const RenderSettings settings;
        RenderSettings::VisitSavedFields(settings, [&hash](const char* group, const char* name, const auto& value) {
            const Uint size = static_cast<Uint>(sizeof(value));
            HashBytes(hash, group, std::strlen(group));
            HashBytes(hash, name, std::strlen(name));
            HashBytes(hash, &size, sizeof(size));
        });
    }

    template <typename T>
    static void HashComponent(Uint& hash)
    {
        const String& name = SurgeReflect::GetReflection<T>()->GetName();
        HashBytes(hash, name.data(), name.size());
        for(const SerializedVariable& var : GetSerializedVariables<T>())
        {
            HashBytes(hash, var.Name->data(), var.Name->size());
            HashBytes(hash, &var.Kind, sizeof(var.Kind));
            if(var.Kind == SerializedFieldKind::RENDER_SETTINGS)
                HashRenderSettingsLayout(hash);
        }
    }

    template <typename... Components>
    static Uint ComputeSchemaHash()
    {
        Uint hash = 2166136261u;
        (HashComponent<Components>(hash), ...);
        return hash;
    }

    static Uint GetSchemaHash()
    {
        static const Uint sHash = ComputeSchemaHash<SERIALIZABLE_COMPONENTS>();
        return sHash;
    }

    Uint GetSchemaVersion()
    {
        Uint hash = GetSchemaHash();
        HashBytes(hash, &VERSION, sizeof(VERSION));
        return hash;
    }

    //////////////////////////////////////////////////////////////////////////
    // Fields
    //////////////////////////////////////////////////////////////////////////

    template <typename T>
    static void WriteAs(Rapt0R::Writer& writer, const Byte* src)
    {
        writer.Write(*reinterpret_cast<const T*>(src));
    }

    template <typename T>
    static void ReadAs(Rapt0R::Reader& reader, Byte* dest)
    {
        reader.Read(*reinterpret_cast<T*>(dest));
    }

    static void WriteField(Rapt0R::Writer& writer, SerializedFieldKind kind, const Byte* src)
    {
        switch(kind)
        {
            case SerializedFieldKind::BOOL: WriteAs<bool>(writer, src); break;
            case SerializedFieldKind::FLOAT: WriteAs<float>(writer, src); break;
            case SerializedFieldKind::INT: WriteAs<int>(writer, src); break;
            case SerializedFieldKind::UUID: WriteAs<UUID>(writer, src); break;
            case SerializedFieldKind::STRING: WriteAs<String>(writer, src); break;
            case SerializedFieldKind::VEC2: WriteAs<glm::vec2>(writer, src); break;
            case SerializedFieldKind::VEC3: WriteAs<glm::vec3>(writer, src); break;
            case SerializedFieldKind::VEC4: WriteAs<glm::vec4>(writer, src); break;
            case SerializedFieldKind::RUNTIME_CAMERA:
            {
                const RuntimeCamera* cam = reinterpret_cast<const RuntimeCamera*>(src);
                writer.Write(cam->GetPerspectiveVerticalFOV(), cam->GetPerspectiveNearClip(), cam->GetPerspectiveFarClip(), cam->GetOrthographicNearClip(),
                             cam->GetOrthographicFarClip(), cam->GetOrthographicSize(), cam->GetProjectionType());
                break;
            }
            case SerializedFieldKind::LIGHT_TYPE: WriteAs<LightType>(writer, src); break;
            case SerializedFieldKind::ATTENUATION_MODEL: WriteAs<AttenuationModel>(writer, src); break;
            case SerializedFieldKind::RIGIDBODY_TYPE: WriteAs<RigidbodyType>(writer, src); break;
            case SerializedFieldKind::TEXT_ALIGNMENT: WriteAs<TextAlignment>(writer, src); break;
            case SerializedFieldKind::TEXT_VERTICAL_ALIGNMENT: WriteAs<TextVerticalAlignment>(writer, src); break;
            case SerializedFieldKind::PARTICLE_CULLING_MODE: WriteAs<ParticleCullingMode>(writer, src); break;
            case SerializedFieldKind::ASSET_REF:
            {
                const Ref<Asset>& asset = *reinterpret_cast<const Ref<Asset>*>(src);
                writer.Write(asset ? asset->GetID().Get() : static_cast<uint64_t>(AssetID::INVALID));
                break;
            }
            case SerializedFieldKind::RENDER_SETTINGS:
                RenderSettings::VisitSavedFields(*reinterpret_cast<const RenderSettings*>(src), [&writer](const char*, const char*, const auto& value) { writer.Write(value); });
                break;
            case SerializedFieldKind::UNKNOWN: break; // Not saved, the JSON format skips it too
        }
    }

    static void ReadField(Rapt0R::Reader& reader, AssetManager& assetManager, SerializedFieldKind kind, Byte* dest)
    {
        switch(kind)
        {
            case SerializedFieldKind::BOOL: ReadAs<bool>(reader, dest); break;
            case SerializedFieldKind::FLOAT: ReadAs<float>(reader, dest); break;
            case SerializedFieldKind::INT: ReadAs<int>(reader, dest); break;
            case SerializedFieldKind::UUID: ReadAs<UUID>(reader, dest); break;
            case SerializedFieldKind::STRING: ReadAs<String>(reader, dest); break;
            case SerializedFieldKind::VEC2: ReadAs<glm::vec2>(reader, dest); break;
            case SerializedFieldKind::VEC3: ReadAs<glm::vec3>(reader, dest); break;
            case SerializedFieldKind::VEC4: ReadAs<glm::vec4>(reader, dest); break;
            case SerializedFieldKind::RUNTIME_CAMERA:
            {
                float fov = 0.0f, nearClip = 0.0f, farClip = 0.0f, orthoNear = 0.0f, orthoFar = 0.0f, orthoSize = 0.0f;
                RuntimeCamera::ProjectionType projection = RuntimeCamera::ProjectionType::Perspective;
                if(!reader.Read(fov, nearClip, farClip, orthoNear, orthoFar, orthoSize, projection))
                    break;

                RuntimeCamera* cam = reinterpret_cast<RuntimeCamera*>(dest);
                cam->SetPerspectiveVerticalFOV(fov);
                cam->SetPerspectiveNearClip(nearClip);
                cam->SetPerspectiveFarClip(farClip);
                cam->SetOrthographicNearClip(orthoNear);
                cam->SetOrthographicFarClip(orthoFar);
                cam->SetOrthographicSize(orthoSize);
                cam->SetProjectionType(projection);
                break;
            }
            case SerializedFieldKind::LIGHT_TYPE: ReadAs<LightType>(reader, dest); break;
            case SerializedFieldKind::ATTENUATION_MODEL: ReadAs<AttenuationModel>(reader, dest); break;
            case SerializedFieldKind::RIGIDBODY_TYPE: ReadAs<RigidbodyType>(reader, dest); break;
            case SerializedFieldKind::TEXT_ALIGNMENT: ReadAs<TextAlignment>(reader, dest); break;
            case SerializedFieldKind::TEXT_VERTICAL_ALIGNMENT: ReadAs<TextVerticalAlignment>(reader, dest); break;
            case SerializedFieldKind::PARTICLE_CULLING_MODE: ReadAs<ParticleCullingMode>(reader, dest); break;
            case SerializedFieldKind::ASSET_REF:
            {
                uint64_t rawID = 0;
                const bool read = reader.Read(rawID);
                *reinterpret_cast<Ref<Asset>*>(dest) = read ? LoadSerializedAsset(assetManager, AssetID(rawID)) : nullptr;
                break;
            }
            case SerializedFieldKind::RENDER_SETTINGS:
                RenderSettings::VisitSavedFields(*reinterpret_cast<RenderSettings*>(dest), [&reader](const char*, const char*, auto& value) { reader.Read(value); });
                break;
            case SerializedFieldKind::UNKNOWN: break;
        }
    }

    //////////////////////////////////////////////////////////////////////////
    // Script fields
    //////////////////////////////////////////////////////////////////////////

    static void WriteFieldValue(Rapt0R::Writer& writer, ScriptFieldType type, ScriptFieldType elementType, const ScriptFieldValue& value)
    {
        switch(type)
        {
            case ScriptFieldType::FLOAT:
            case ScriptFieldType::INT: writer.Write(value.Number); break;
            case ScriptFieldType::BOOL: writer.Write(value.Bool); break;
            case ScriptFieldType::STRING:
            case ScriptFieldType::ENUM: writer.Write(value.Text); break;
            case ScriptFieldType::VEC2:
            case ScriptFieldType::VEC3:
            case ScriptFieldType::VEC4:
            case ScriptFieldType::COLOR: writer.Write(value.Vector); break;
            case ScriptFieldType::ENTITY: writer.Write(value.EntityID); break;
            case ScriptFieldType::ASSET: writer.Write(value.AssetID); break;
            case ScriptFieldType::ARRAY:
            {
                writer.Write(static_cast<Uint>(value.Elements.size()));
                for(const ScriptFieldValue& element : value.Elements)
                    WriteFieldValue(writer, elementType, ScriptFieldType::FLOAT, element);
                break;
            }
            default: break;
        }
    }

    static void ReadFieldValue(Rapt0R::Reader& reader, ScriptFieldType type, ScriptFieldType elementType, ScriptFieldValue& out)
    {
        switch(type)
        {
            case ScriptFieldType::FLOAT:
            case ScriptFieldType::INT: reader.Read(out.Number); break;
            case ScriptFieldType::BOOL: reader.Read(out.Bool); break;
            case ScriptFieldType::STRING:
            case ScriptFieldType::ENUM: reader.Read(out.Text); break;
            case ScriptFieldType::VEC2:
            case ScriptFieldType::VEC3:
            case ScriptFieldType::VEC4:
            case ScriptFieldType::COLOR: reader.Read(out.Vector); break;
            case ScriptFieldType::ENTITY: reader.Read(out.EntityID); break;
            case ScriptFieldType::ASSET: reader.Read(out.AssetID); break;
            case ScriptFieldType::ARRAY:
            {
                Uint count = 0;
                if(!reader.Read(count) || !reader.EnsureElements(count))
                    break;

                out.Elements.resize(count);
                for(Uint i = 0; i < count && !reader.HasError(); i++)
                    ReadFieldValue(reader, elementType, ScriptFieldType::FLOAT, out.Elements[i]);
                break;
            }
            default: break;
        }
    }
}

namespace Surge
{
    // Found by Rapt0R through ADL: the script lists below write/read their Vector<ScriptFieldOverride> with a plain Write/Read
    static void Rapt0RSerialize(Rapt0R::Writer& writer, const ScriptFieldOverride& field)
    {
        writer.Write(field.Name, field.Type, field.ElementType);
        SceneBinary::WriteFieldValue(writer, field.Type, field.ElementType, field.Value);
    }

    static void Rapt0RDeserialize(Rapt0R::Reader& reader, ScriptFieldOverride& field)
    {
        if(!reader.Read(field.Name, field.Type, field.ElementType))
            return;

        if(field.Type >= ScriptFieldType::COUNT || field.ElementType >= ScriptFieldType::COUNT)
        {
            reader.SetError(Rapt0R::ErrorCode::CORRUPT_DATA);
            return;
        }
        SceneBinary::ReadFieldValue(reader, field.Type, field.ElementType, field.Value);
    }

    SURGE_RAPTOR_FIELDS(PrefabOverride, v.Source, v.Path)
    SURGE_RAPTOR_FIELDS(AnimationEvent, v.Clip, v.Name, v.Time)

    static void Rapt0RSerialize(Rapt0R::Writer& writer, const JointEntry& joint)
    {
        writer.Write(joint.Name, joint.Type, joint.ConnectedEntity, joint.Enabled, joint.Anchor, joint.ConnectedAnchor, joint.Axis,
                     joint.LimitsEnabled, joint.LimitMin, joint.LimitMax, joint.SpringFrequency, joint.SpringDamping,
                     joint.Motor, joint.MotorTarget, joint.MaxMotorForce, joint.BreakForce, joint.BreakTorque, joint.CollideConnected);
    }

    static void Rapt0RDeserialize(Rapt0R::Reader& reader, JointEntry& joint)
    {
        if(!reader.Read(joint.Name, joint.Type, joint.ConnectedEntity, joint.Enabled, joint.Anchor, joint.ConnectedAnchor, joint.Axis,
                        joint.LimitsEnabled, joint.LimitMin, joint.LimitMax, joint.SpringFrequency, joint.SpringDamping,
                        joint.Motor, joint.MotorTarget, joint.MaxMotorForce, joint.BreakForce, joint.BreakTorque, joint.CollideConnected))
            return;

        if(!IsEnumInRange(joint.Type, JointType::SLIDER) || !IsEnumInRange(joint.Motor, JointMotorMode::POSITION))
            reader.SetError(Rapt0R::ErrorCode::CORRUPT_DATA);
    }
}

namespace Surge::SceneBinary
{
    //////////////////////////////////////////////////////////////////////////
    // Components
    //////////////////////////////////////////////////////////////////////////

    template <typename T>
    static void WriteComponent(Rapt0R::Writer& writer, Entity& entity)
    {
        if(IS_EDITOR_ONLY<T> || !entity.HasComponent<T>())
            return; // Editor-only components go to WriteEditorSection

        const T& comp = entity.GetComponent<T>();
        if constexpr(std::is_same_v<T, RelationshipComponent>)
        {
            Scene* scene = entity.GetScene();
            auto GetUUID = [scene](Uint handle) -> uint64_t
            {
                const entt::entity e = static_cast<entt::entity>(handle);
                if(e == entt::null || !scene->GetRegistry().valid(e))
                    return UUID::INVALID;
                return Entity(e, scene).GetComponent<IDComponent>().ID.Get();
            };

            writer.Write(GetUUID(comp.Parent), GetUUID(comp.FirstChild), GetUUID(comp.PreviousSibling), GetUUID(comp.NextSibling), comp.ChildrenCount);
        }
        else
        {
            const Byte* base = reinterpret_cast<const Byte*>(&comp);
            for(const SerializedVariable& var : GetSerializedVariables<T>())
                WriteField(writer, var.Kind, base + var.Offset);

            if constexpr(std::is_same_v<T, ScriptComponent>)
            {
                writer.Write(static_cast<Uint>(comp.Scripts.size()));
                for(const ScriptEntry& entry : comp.Scripts)
                    writer.Write(entry.Active, entry.ScriptAsset ? entry.ScriptAsset->GetID().Get() : static_cast<uint64_t>(AssetID::INVALID), entry.Fields);
            }
            else if constexpr(std::is_same_v<T, UICanvasComponent>)
                writer.Write(comp.Fields); // PrefabInstanceComponent: only its reflected Prefab ID, the rest is in the editor section
            else if constexpr(std::is_same_v<T, JointComponent>)
                writer.Write(comp.Joints);
            else if constexpr(std::is_same_v<T, AnimatorComponent>)
                writer.Write(comp.Events);
        }
    }

    template <typename T>
    static void ReadComponent(Rapt0R::Reader& reader, Entity& entity, Vector<PendingLinks>& links)
    {
        if(!entity.HasComponent<T>())
            entity.AddComponent<T>();

        T& comp = entity.GetComponent<T>();
        if constexpr(std::is_same_v<T, RelationshipComponent>)
        {
            PendingLinks& pending = links.emplace_back();
            pending.Entity = entity.Raw();
            reader.Read(pending.Parent, pending.FirstChild, pending.PreviousSibling, pending.NextSibling, pending.ChildrenCount);
        }
        else
        {
            AssetManager& assetManager = *entity.GetScene()->GetContext().AssetManager_;
            Byte* base = reinterpret_cast<Byte*>(&comp);
            for(const SerializedVariable& var : GetSerializedVariables<T>())
                ReadField(reader, assetManager, var.Kind, base + var.Offset);

            if constexpr(std::is_same_v<T, ScriptComponent>)
            {
                Uint count = 0;
                if(!reader.Read(count) || !reader.EnsureElements(count))
                    return;

                comp.Scripts.clear();
                for(Uint i = 0; i < count && !reader.HasError(); i++)
                {
                    ScriptEntry& entry = comp.Scripts.emplace_back();
                    uint64_t rawID = 0;
                    if(reader.Read(entry.Active, rawID, entry.Fields))
                        entry.ScriptAsset = LoadSerializedAsset(assetManager, AssetID(rawID), AssetType::SCRIPT);
                }
            }
            else if constexpr(std::is_same_v<T, UICanvasComponent>)
                reader.Read(comp.Fields);
            else if constexpr(std::is_same_v<T, JointComponent>)
            {
                Uint count = 0;
                if(!reader.Read(count) || !reader.EnsureElements(count))
                    return;
                comp.Joints.clear();
                comp.Joints.resize(count);
                for(Uint i = 0; i < count && !reader.HasError(); i++)
                    reader.Read(comp.Joints[i]);
            }
            else if constexpr(std::is_same_v<T, AnimatorComponent>)
                reader.Read(comp.Events);
        }
    }

    template <typename... Components>
    static ComponentMask BuildMask(Entity& entity)
    {
        ComponentMask mask = 0;
        Uint bit = 0;
        ((mask |= ComponentMask(entity.HasComponent<Components>() ? 1 : 0) << bit++), ...);
        return mask & ~EDITOR_ONLY_BITS;
    }

    template <typename... Components>
    static void WriteComponents(Rapt0R::Writer& writer, Entity& entity)
    {
        (WriteComponent<Components>(writer, entity), ...);
    }

    template <typename... Components>
    static void ReadComponents(Rapt0R::Reader& reader, Entity& entity, ComponentMask mask, Vector<PendingLinks>& links)
    {
        Uint bit = 0;
        ((((mask >> bit++) & 1u) != 0 && !reader.HasError() ? ReadComponent<Components>(reader, entity, links) : void()), ...);
    }

    //////////////////////////////////////////////////////////////////////////
    // Editor section
    //////////////////////////////////////////////////////////////////////////

    // Prefab links, then the Editor's part of every instance root (content hash + overrides). Entities are referenced by UUID
    static void WriteEditorSection(Rapt0R::Writer& writer, Scene* scene)
    {
        entt::registry& registry = scene->GetRegistry();

        const auto links = registry.view<PrefabLinkComponent>();
        writer.Write(static_cast<Uint>(links.size()));
        for(const auto [entity, link] : links.each())
            writer.Write(registry.get<IDComponent>(entity).ID, link.Instance, link.Source);

        const auto instances = registry.view<PrefabInstanceComponent>();
        writer.Write(static_cast<Uint>(instances.size()));
        for(const auto [entity, instance] : instances.each())
            writer.Write(registry.get<IDComponent>(entity).ID, instance.ContentHash, instance.Overrides);
    }

    static void ReadEditorSection(Rapt0R::Reader& reader, entt::registry& registry, const EntityList& entities)
    {
        auto find = [&entities](uint64_t id) -> entt::entity { return FindEntity(entities, id); };

        Uint linkCount = 0;
        if(!reader.Read(linkCount) || !reader.EnsureElements(linkCount, 3 * sizeof(uint64_t)))
            return;
        for(Uint i = 0; i < linkCount && !reader.HasError(); i++)
        {
            uint64_t id = 0;
            PrefabLinkComponent link;
            if(reader.Read(id, link.Instance, link.Source))
            {
                if(const entt::entity entity = find(id); entity != entt::null)
                    registry.emplace_or_replace<PrefabLinkComponent>(entity, link);
            }
        }

        Uint instanceCount = 0;
        if(!reader.Read(instanceCount) || !reader.EnsureElements(instanceCount, 2 * sizeof(uint64_t) + sizeof(Uint)))
            return;
        Vector<PrefabOverride> unused; // Data of an entity the file doesn't have (corrupt file): read past it
        for(Uint i = 0; i < instanceCount && !reader.HasError(); i++)
        {
            uint64_t id = 0;
            uint64_t contentHash = 0;
            if(!reader.Read(id, contentHash))
                break;

            const entt::entity entity = find(id);
            PrefabInstanceComponent* instance = entity != entt::null ? registry.try_get<PrefabInstanceComponent>(entity) : nullptr;
            if(instance)
            {
                instance->ContentHash = contentHash;
                reader.Read(instance->Overrides);
            }
            else
                reader.Read(unused);
        }
    }

    //////////////////////////////////////////////////////////////////////////
    // SceneBinary
    //////////////////////////////////////////////////////////////////////////

    void Write(Rapt0R::Writer& writer, Scene* scene)
    {
        SG_ASSERT_NOMSG(scene);

        // Same entity order as the JSON format
        Vector<entt::entity> entities;
        scene->GetRegistry().each([&entities](entt::entity e) { entities.push_back(e); });

        // RuntimeSize is only known once the entities are written: a placeholder, patched below (raw little-endian Uint, see Rapt0R)
        const size_t start = writer.Size();
        writer.Write(GetSchemaHash(), static_cast<Uint>(entities.size()));
        const size_t runtimeSizeOffset = writer.Size();
        writer.Write(Uint(0));

        for(entt::entity e : entities)
            WriteEntity(writer, Entity(e, scene));

        if(!writer.HasError())
        {
            const Uint runtimeSize = static_cast<Uint>(writer.Size() - start);
            std::memcpy(writer.Data() + runtimeSizeOffset, &runtimeSize, sizeof(runtimeSize));
        }
        WriteEditorSection(writer, scene);
    }

    bool ReadRuntimeSize(Rapt0R::Reader reader, Uint& outSize)
    {
        Uint schemaHash = 0;
        Uint entityCount = 0;
        constexpr size_t HEADER_SIZE = 3 * sizeof(Uint); // SchemaHash, EntityCount, RuntimeSize
        return reader.Read(schemaHash, entityCount, outSize) && schemaHash == GetSchemaHash() && outSize >= HEADER_SIZE && outSize <= reader.RemainingBytes() + HEADER_SIZE;
    }

    void WriteEntity(Rapt0R::Writer& writer, Entity entity)
    {
        writer.Write(BuildMask<SERIALIZABLE_COMPONENTS>(entity));
        WriteComponents<SERIALIZABLE_COMPONENTS>(writer, entity);
    }

    bool Read(Rapt0R::Reader& reader, Scene* outScene, ReadMode mode)
    {
        SG_ASSERT_NOMSG(outScene);

        Uint schemaHash = 0;
        Uint entityCount = 0;
        Uint runtimeSize = 0; // Only an export reads it (ReadRuntimeSize)
        if(!reader.Read(schemaHash, entityCount, runtimeSize))
            return false;
        if(schemaHash != GetSchemaHash())
        {
            Log<Severity::Error>("[SceneBinary] The scene was cooked with another component layout. Re-cook it in the Editor (or export the game again)");
            return false;
        }
        if(!reader.EnsureElements(entityCount, sizeof(ComponentMask)))
            return false;

        entt::registry& registry = outScene->GetRegistry();
        if(mode == ReadMode::REPLACE)
            registry.clear();

        Vector<PendingLinks> links;
        links.reserve(entityCount);
        EntityList entities;
        entities.reserve(entityCount);

        for(Uint i = 0; i < entityCount && !reader.HasError(); i++)
        {
            ComponentMask mask = 0;
            reader.Read(mask);
            if((mask & EDITOR_ONLY_BITS) != 0)
            {
                reader.SetError(Rapt0R::ErrorCode::CORRUPT_DATA); // Never in a mask, WriteEditorSection stores them
                break;
            }

            // Listed before its components are read: a failed read finds every entity it created
            Entity entity;
            outScene->CreateEntity(entity, "");
            auto& entry = entities.emplace_back(0, entity.Raw());
            ReadComponents<SERIALIZABLE_COMPONENTS>(reader, entity, mask, links);
            entry.first = entity.GetComponent<IDComponent>().ID.Get();
        }

        if(reader.HasError())
        {
            if(mode == ReadMode::REPLACE)
                registry.clear();
            else
            {
                // Links are unresolved: no hierarchy to unhook, each one goes on its own (registry hooks included)
                for(const auto& created : entities)
                    registry.destroy(created.second);
            }
            return false;
        }

        // One sort, then every link is a binary search (a hash map would allocate a node per entity)
        std::sort(entities.begin(), entities.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        auto GetHandle = [&entities](uint64_t id) -> entt::entity { return id == UUID::INVALID ? entt::null : FindEntity(entities, id); };

        for(const PendingLinks& pending : links)
        {
            RelationshipComponent& rel = registry.get<RelationshipComponent>(pending.Entity);
            rel.Parent = static_cast<Uint>(GetHandle(pending.Parent));
            rel.FirstChild = static_cast<Uint>(GetHandle(pending.FirstChild));
            rel.PreviousSibling = static_cast<Uint>(GetHandle(pending.PreviousSibling));
            rel.NextSibling = static_cast<Uint>(GetHandle(pending.NextSibling));
            rel.ChildrenCount = pending.ChildrenCount;
        }

        // The Player stops here and never reads the editor section; an exported file doesn't even have one
        if(!outScene->GetContext().AssetManager_->IsEditorDataEnabled() || reader.RemainingBytes() == 0)
            return true;

        ReadEditorSection(reader, registry, entities);
        if(reader.HasError())
            Log<Severity::Warn>("[SceneBinary] '{}': its editor data (prefab links and overrides) is corrupt, re-save the scene", outScene->GetName());
        return true; // The scene itself is complete
    }
}

namespace Surge
{
    Ref<Asset> SceneFormat::Read(CookedFile& file, const AssetMetadata& metadata, const AssetContext& context) const
    {
        Ref<Scene> scene = Scene::Create(Path(metadata.RelativePath).stem().string(), context.Scenes);
        Rapt0R::Reader payload = file.GetPayload();
        if(!SceneBinary::Read(payload, scene.Raw()))
        {
            Log<Severity::Error>("[SceneFormat] {} is truncated, corrupted or stale!", metadata.RelativePath);
            return nullptr;
        }
        return scene.As<Asset>();
    }

    bool SceneFormat::Write(Rapt0R::Writer& payload, const Asset& asset) const
    {
        SceneBinary::Write(payload, const_cast<Scene*>(&static_cast<const Scene&>(asset))); // Entity access is non-const, nothing is modified
        return !payload.HasError();
    }
}
