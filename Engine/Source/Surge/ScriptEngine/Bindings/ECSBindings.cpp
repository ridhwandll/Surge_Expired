// Copyright (c) - SurgeTechnologies - All rights reserved
#include "ECSBindings.hpp"
#include "Surge/Core/Core.hpp"
#include "Surge/ScriptEngine/Lua.hpp"
#include "Surge/ECS/Components/Components.hpp"
#include "Surge/ECS/Components/ScriptComponent.hpp"
#include "Surge/ECS/Scene.hpp"
#include "Surge/Physics/Physics.hpp"
#include "BindingUtils.hpp"
#include "Surge/Graphics/HighLevel/Mesh.hpp"
#include "Surge/Asset/AssetManager.hpp"
#include <utility>
#include <algorithm>
#include "Surge/ScriptEngine/ScriptAsset.hpp"
#include "Surge/ScriptEngine/ScriptEngine.hpp"
#include <glm/glm.hpp>

// TODO: REMOVE following includes
#include "Surge/Graphics/Renderer/Renderer.hpp"
#include "Surge/Utility/Platform.hpp"

namespace Surge::ScriptBinding
{
    template<typename T>
    static void BindComponentToEntity(sol::usertype<Entity>& entityType, const String& componentName)
    {
        entityType["Has" + componentName] = &Entity::HasComponent<T>;
        entityType["Add" + componentName] = [](Entity& e) -> T& { return e.AddComponent<T>(); };
        entityType["Remove" + componentName] = &Entity::RemoveComponent<T>;

        // Property getter (e.g. entity.TransformC)
        entityType[componentName] = sol::property([](Entity& e) -> T* {
            if(e && e.HasComponent<T>())
                return &e.GetComponent<T>();
            return nullptr;
         });
    }

    // CameraC:Shake(strength, duration?, options?): bad values are dropped or clamped here, CameraShake::Add asserts on them
    static void ShakeCamera(CameraComponent& camera, float strength, sol::optional<float> duration, sol::optional<sol::table> options)
    {
        CameraShakeDesc desc;
        desc.Strength = strength;
        desc.Duration = duration.value_or(desc.Duration);
        if(options)
        {
            desc.Frequency = std::clamp(options->get_or("Frequency", desc.Frequency), 0.1f, 60.0f);
            desc.Angle = std::max(options->get_or("Angle", desc.Angle), 0.0f);
            desc.Offset = std::max(options->get_or("Offset", desc.Offset), 0.0f);
            desc.FadeIn = std::max(options->get_or("FadeIn", desc.FadeIn), 0.0f);
            desc.Loop = options->get_or("Loop", desc.Loop);
        }

        // Nothing to show: a zero strength, or a one-shot without a duration
        if(desc.Strength <= 0.0f || (!desc.Loop && desc.Duration <= 0.0f))
            return;

        camera.Shake.Add(desc);
    }

    void BindEntity(void* luaState)
    {
        sol::state_view& lua = *static_cast<sol::state_view*>(luaState);

        auto entityType = lua.new_usertype<Entity>("Entity", sol::no_constructor,
                                                   sol::meta_function::to_string, [](Entity& e) {
                                                       if(!static_cast<bool>(e)) return String("Entity (Invalid/Null)");
                                                       if(e.HasComponent<NameComponent>()) return String("Entity (") + e.GetComponent<NameComponent>().Name + ")";
                                                       return String("Entity (Unnamed)");
                                                   },
                                                   sol::meta_function::equal_to, [](Entity& a, Entity& b) { return a == b; });

        entityType["IsValid"] = [](const Entity& e) { return static_cast<bool>(e); };
        entityType["Destroy"] = [](Entity& e) { if(e) e.GetScene()->DestroyEntity(e); };
        entityType["DestroyImmediate"] = [](Entity& e) { if(e) e.GetScene()->DestroyEntityImmediate(e); };
        entityType["FindEntityByName"] = [](Entity& e, const String& targetName) -> Entity { return e.GetScene()->GetEntityByName(targetName); };
        // Scene.Load keeps the entity's tree (roots only, like Unity): DontDestroyOnLoadComponent
        entityType["DontDestroyOnLoad"] = [](Entity& e) {
            if(!e)
                return;
            if(e.GetComponent<RelationshipComponent>().Parent != RELATIONSHIP_NULL)
                Log<Severity::Warn>("[Script] DontDestroyOnLoad() on '{}': only root entities carry over, unparent it first OR add DontDestroyOnLoad Component to Root entity!", e.GetComponent<NameComponent>().Name);

            e.GetScene()->GetRegistry().emplace_or_replace<DontDestroyOnLoadComponent>(e.Raw()).Active = true;
        };
        entityType["RemoveDontDestroyOnLoad"] = [](Entity& e) { if(e) e.GetScene()->GetRegistry().remove<DontDestroyOnLoadComponent>(e.Raw()); };
        entityType["IsDontDestroyOnLoad"] = [](Entity& e) { return e && e.GetScene()->IsPersistent(e.Raw()); }; // Children of a carried root too

        // Asset path of the prefab this entity is an instance root of (placed in the Editor or Scene.Instantiate), nil otherwise
        entityType["GetPrefab"] = [](Entity& e, sol::this_state s) -> sol::object {
            const PrefabInstanceComponent* link = e ? e.TryGetComponent<PrefabInstanceComponent>() : nullptr;
            AssetManager* am = Core::GetAssetManager();
            if(!link || !link->Prefab.IsValid() || !am->IsRegistered(link->Prefab))
                return sol::make_object(s, sol::lua_nil);
            return sol::make_object(s, am->GetMetadata(link->Prefab).RelativePath);
        };
        entityType["CreateEntity"] = [](Entity& e, const String& name) -> Entity {

            Entity outEntity = {};
            if(Scene* scene = e.GetScene())
                scene->CreateEntity(outEntity, name);

            if (!outEntity)
                Log<Severity::Warn>("ECSBindings: Cannot create entity. Parent entity has no valid Scene reference!");

            return outEntity;
        };
        // The environment of one of the entity's scripts: its globals, functions and Properties. With a name ("Player", the script's
        // file name) that script, without one the first script (or the UI canvas script). nil until the script was instantiated;
        // every script starting in a frame is instantiated before any OnCreate runs
        entityType["GetScript"] = [](Entity& e, sol::optional<String> name) -> sol::object {
            if(!e)
                return sol::object();
            if(const ScriptComponent* scripts = e.TryGetComponent<ScriptComponent>())
            {
                for(const ScriptEntry& entry : scripts->Scripts)
                {
                    if(entry.Instance.IsValid() && (!name || ScriptEngine::GetScriptName(entry.ScriptAsset) == *name))
                        return entry.Instance.Env;
                }
            }
            if(const UICanvasComponent* canvas = e.TryGetComponent<UICanvasComponent>(); canvas && canvas->Instance.IsValid())
            {
                if(!name || ScriptEngine::GetScriptName(canvas->ScriptAsset) == *name)
                    return canvas->Instance.Env;
            }
            return sol::object();
        };
        // Every instantiated script of the entity, in order
        entityType["GetScripts"] = [](Entity& e, sol::this_state s) -> sol::table {
            sol::state_view lua(s);
            sol::table result = lua.create_table();
            if(const ScriptComponent* scripts = e ? e.TryGetComponent<ScriptComponent>() : nullptr)
            {
                int index = 1;
                for(const ScriptEntry& entry : scripts->Scripts)
                {
                    if(entry.Instance.IsValid())
                        result[index++] = entry.Instance.Env;
                }
            }
            return result;
        };
        // World position and rotation (degrees), parents and the bone it is held to included. nil for a destroyed entity
        entityType["GetWorldTransform"] = [](Entity& e, sol::this_state s) -> std::tuple<sol::object, sol::object> {
            if(!e)
                return { sol::make_object(s, sol::lua_nil), sol::make_object(s, sol::lua_nil) };
            const glm::mat4 world = e.GetScene()->GetWorldMatrix(e.Raw());
            return { sol::make_object(s, glm::vec3(world[3])), sol::make_object(s, GetRotationDegrees(world)) };
        };
        // nil moves the entity to the root level. A destroyed parent or one from another scene is refused, not taken as nil
        entityType["SetParent"] = [](Entity& child, sol::optional<Entity> parent) {
            if(!child)
            {
                Log<Severity::Warn>("[Lua] Entity:SetParent: the entity is not valid (destroyed?)");
                return;
            }
            if(!parent)
            {
                child.GetScene()->SetParent(child, Entity {});
                return;
            }
            if(!*parent || parent->GetScene() != child.GetScene())
            {
                Log<Severity::Warn>("[Lua] Entity:SetParent: the parent is not valid (destroyed or from another scene)");
                return;
            }
            child.GetScene()->SetParent(child, *parent);
        };

        //BindComponentToEntity<IDComponent>(entityType, "IDC");
        BindComponentToEntity<NameComponent>(entityType, "NameC");
        BindComponentToEntity<TransformComponent>(entityType, "TransformC");
        BindComponentToEntity<SpriteRendererComponent>(entityType, "SpriteRendererC");
        BindComponentToEntity<CameraComponent>(entityType, "CameraC");
        BindComponentToEntity<MeshComponent>(entityType, "MeshC");
        BindComponentToEntity<LightComponent>(entityType, "LightC");
        BindComponentToEntity<EnvironmentComponent>(entityType, "EnvironmentC");
        BindComponentToEntity<RendererSettingsComponent>(entityType, "RendererSettingsC");
        BindComponentToEntity<RigidbodyComponent>(entityType, "RigidbodyC");
        BindComponentToEntity<BoxColliderComponent>(entityType, "BoxColliderC");
        BindComponentToEntity<SphereColliderComponent>(entityType, "SphereColliderC");
        BindComponentToEntity<CapsuleColliderComponent>(entityType, "CapsuleColliderC");
        BindComponentToEntity<CylinderColliderComponent>(entityType, "CylinderColliderC");
        BindComponentToEntity<ConvexColliderComponent>(entityType, "ConvexColliderC");
        BindComponentToEntity<MeshColliderComponent>(entityType, "MeshColliderC");
        BindComponentToEntity<ScriptComponent>(entityType, "ScriptC");
        BindComponentToEntity<TextComponent>(entityType, "TextC");
        BindComponentToEntity<UICanvasComponent>(entityType, "UICanvasC");
        BindComponentToEntity<AudioSourceComponent>(entityType, "AudioSourceC");
        BindComponentToEntity<ParticleSystemComponent>(entityType, "ParticleSystemC");
        BindComponentToEntity<AnimatorComponent>(entityType, "AnimatorC");
        BindComponentToEntity<BoneAttachmentComponent>(entityType, "BoneAttachmentC");
        BindComponentToEntity<CharacterControllerComponent>(entityType, "CharacterControllerC");
        BindComponentToEntity<JointComponent>(entityType, "JointC");
        BindComponentToEntity<ClothComponent>(entityType, "ClothC");
        BindComponentToEntity<CameraFollowComponent>(entityType, "CameraFollowC");
        BindComponentToEntity<CameraPathComponent>(entityType, "CameraPathC");
        BindComponentToEntity<CameraDollyComponent>(entityType, "CameraDollyC");
        BindComponentToEntity<CameraZoneComponent>(entityType, "CameraZoneC");
        BindComponentToEntity<GIVolumeComponent>(entityType, "GIVolumeC");

        // Collision callbacks, FindEntity, GetParent... push a new Entity each time: a handle, nothing to destroy
        RemoveTrivialFinalizer<Entity>(lua.lua_state());
    }

    void BindComponents(void* luaState)
    {
        sol::state_view& lua = *static_cast<sol::state_view*>(luaState);

        // ENUMS
        lua.new_enum("RigidbodyType",
                     "STATIC", RigidbodyType::STATIC,
                     "DYNAMIC", RigidbodyType::DYNAMIC,
                     "KINEMATIC", RigidbodyType::KINEMATIC
        );

        lua.new_enum("LightType",
                     "DIRECTIONAL", LightType::DIRECTIONAL,
                     "POINT", LightType::POINT,
                     "SPOT", LightType::SPOT
        );

        lua.new_enum("RenderProfile",
                     "DESKTOP", RenderProfile::DESKTOP,
                     "MOBILE", RenderProfile::MOBILE
        );

        lua.new_enum("ShadowQuality",
                     "LOW", ShadowQuality::LOW,
                     "MEDIUM", ShadowQuality::MEDIUM,
                     "HIGH", ShadowQuality::HIGH,
                     "ULTRA", ShadowQuality::ULTRA
        );

        lua.new_enum("AOQuality",
                     "LOW", AOQuality::LOW,
                     "MEDIUM", AOQuality::MEDIUM,
                     "HIGH", AOQuality::HIGH,
                     "ULTRA", AOQuality::ULTRA
        );

        lua.new_enum("BloomQuality",
                     "LOW", BloomQuality::LOW,
                     "MEDIUM", BloomQuality::MEDIUM,
                     "HIGH", BloomQuality::HIGH,
                     "ULTRA", BloomQuality::ULTRA
        );

        lua.new_enum("GIQuality",
                     "OFF", GIQuality::OFF,
                     "LOW", GIQuality::LOW,
                     "MEDIUM", GIQuality::MEDIUM,
                     "HIGH", GIQuality::HIGH,
                     "ULTRA", GIQuality::ULTRA
        );

        lua.new_enum("ShadingModel",
                     "MOBILE", ShadingModel::MOBILE,
                     "FULL_PBR", ShadingModel::FULL_PBR
        );

        lua.new_enum("AntiAliasingMode",
                     "OFF", AntiAliasingMode::OFF,
                     "SMAA", AntiAliasingMode::SMAA
        );

        lua.new_enum("SurfaceType",
                     "SOLID", SurfaceType::SOLID,
                     "CUTOUT", SurfaceType::CUTOUT,
                     "TRANSLUCENT", SurfaceType::TRANSLUCENT
        );

        lua.new_enum("Tonemapper",
                     "ACES", Tonemapper::ACES,
                     "PBR_NEUTRAL", Tonemapper::PBR_NEUTRAL,
                     "AGX", Tonemapper::AGX
        );

        lua.new_enum("TextAlignment",
                     "LEFT", TextAlignment::LEFT,
                     "CENTER", TextAlignment::CENTER,
                     "RIGHT", TextAlignment::RIGHT
        );

        lua.new_enum("TextVerticalAlignment",
                     "TOP", TextVerticalAlignment::TOP,
                     "CENTER", TextVerticalAlignment::CENTER,
                     "BOTTOM", TextVerticalAlignment::BOTTOM
        );

        // COMPONENTS
        // Fkass lua doesnt have any concept for unsigned 64 bit int
        //lua.new_usertype<IDComponent>("IDComponent", sol::no_constructor,
        //                              "Get", [](IDComponent& id) -> uint64_t { return id.ID.Get(); },
        //                               STRICT_READ(IDComponent)
        //);

        lua.new_usertype<NameComponent>("NameComponent", sol::no_constructor,
                                        "Name", BIND_PROP(NameComponent, Name),
                                        STRICT_READ(NameComponent)
        );

        lua.new_usertype<TransformComponent>("TransformComponent", sol::no_constructor,
                                             "Position", sol::property(
                                                 [](TransformComponent& t) -> glm::vec3 { return t.Position; },
                                                 [](TransformComponent& t, const glm::vec3& val) { t.Position = val; t.MarkDirty(); }
                                             ),
                                             "Rotation", sol::property(
                                                 [](TransformComponent& t) -> glm::vec3 { return t.Rotation; },
                                                 [](TransformComponent& t, const glm::vec3& val) { t.Rotation = val; t.MarkDirty(); }
                                             ),
                                             "Scale", sol::property(
                                                 [](TransformComponent& t) -> glm::vec3 { return t.Scale; },
                                                 [](TransformComponent& t, const glm::vec3& val) { t.Scale = val; t.MarkDirty(); }
                                             ),

                                             // The properties return a new Vec3 per read: Get*(out) copies into the caller's vector and returns it (no allocation)
                                             "GetPosition", sol::overload(
                                                 [](TransformComponent& t, glm::vec3& out, sol::this_state s) { out = t.Position; return sol::stack_object(s.lua_state(), 2); },
                                                 [](TransformComponent& t) -> glm::vec3 { return t.Position; }
                                             ),
                                             "GetRotation", sol::overload(
                                                 [](TransformComponent& t, glm::vec3& out, sol::this_state s) { out = t.Rotation; return sol::stack_object(s.lua_state(), 2); },
                                                 [](TransformComponent& t) -> glm::vec3 { return t.Rotation; }
                                             ),
                                             "GetScale", sol::overload(
                                                 [](TransformComponent& t, glm::vec3& out, sol::this_state s) { out = t.Scale; return sol::stack_object(s.lua_state(), 2); },
                                                 [](TransformComponent& t) -> glm::vec3 { return t.Scale; }
                                             ),

                                             "Translate", [](TransformComponent& t, const glm::vec3& offset) { t.Position += offset; t.MarkDirty(); },
                                             "TranslateScaled", [](TransformComponent& t, const glm::vec3& direction, float amount) { t.Position += direction * amount; t.MarkDirty(); },
                                             "Rotate", [](TransformComponent& t, const glm::vec3& offset) { t.Rotation += offset; t.MarkDirty(); },
                                             "ScaleBy", [](TransformComponent& t, const glm::vec3& multi) { t.Scale *= multi; t.MarkDirty(); },
                                             "MarkDirty", &TransformComponent::MarkDirty,
                                             "IsDirty", &TransformComponent::IsDirty,
                                             STRICT_READ(TransformComponent)
        );

        // RENDERER
        lua.new_usertype<SpriteRendererComponent>("SpriteRendererComponent", sol::no_constructor, 
                                                  "Active", BIND_PROP(SpriteRendererComponent, Active),
                                                  "Color", BIND_PROP(SpriteRendererComponent, Color),
                                                  STRICT_READ(SpriteRendererComponent));

        lua.new_usertype<CameraComponent>("CameraComponent", sol::no_constructor,
                                          "Active", BIND_PROP(CameraComponent, Active),
                                          "Primary", BIND_PROP(CameraComponent, Primary),
                                          "FixedAspectRatio", BIND_PROP(CameraComponent, FixedAspectRatio),
                                          "FieldOfView", sol::property(
                                              [](CameraComponent& c) { return c.Camera.GetPerspectiveVerticalFOV(); },
                                              [](CameraComponent& c, float degrees) { c.Camera.SetPerspectiveVerticalFOV(glm::clamp(degrees, 1.0f, 170.0f)); }
                                          ),
                                          "FirstPersonFieldOfView", sol::property(
                                              [](CameraComponent& c) { return c.FirstPersonFOV; },
                                              [](CameraComponent& c, float degrees) { c.FirstPersonFOV = glm::clamp(degrees, 1.0f, 170.0f); }
                                          ),
                                          // Render-only shake on top of the transform (CameraShake), advanced with scaled time in running scenes
                                          "Shake", &ShakeCamera,
                                          "StopShake", [](CameraComponent& c, sol::optional<float> fadeOut) { c.Shake.Stop(fadeOut.value_or(0.0f)); },
                                          "IsShaking", [](const CameraComponent& c) { return c.Shake.IsShaking(); },
                                          STRICT_READ(CameraComponent));

        // Material Asset
        auto materialType = lua.new_usertype<Material>("Material", sol::no_constructor,
                                                       "MarkDirty", &Material::MarkDirty,
                                                       "Surface", sol::property(&Material::GetSurface, &Material::SetSurface),
                                                       "DoubleSided", sol::property(&Material::IsDoubleSided, &Material::SetDoubleSided),

                                                       // TODO: Texture Binding
                                                       "SetFloat", [](Material& m, const String& name, float val) { m.Set<float>(name, val); },
                                                       "GetFloat", [](Material& m, const String& name) -> float { return m.Get<float>(name); },
                                                       "SetInt", [](Material& m, const String& name, int val) { m.Set<int>(name, val); },
                                                       "GetInt", [](Material& m, const String& name) -> int { return m.Get<int>(name); },
                                                       "SetVec2", [](Material& m, const String& name, const glm::vec2& val) { m.Set<glm::vec2>(name, val); },
                                                       "GetVec2", [](Material& m, const String& name) -> glm::vec2 { return m.Get<glm::vec2>(name); },
                                                       "SetVec3", [](Material& m, const String& name, const glm::vec3& val) { m.Set<glm::vec3>(name, val); },
                                                       "GetVec3", [](Material& m, const String& name) -> glm::vec3 { return m.Get<glm::vec3>(name); },
                                                       "SetVec4", [](Material& m, const String& name, const glm::vec4& val) { m.Set<glm::vec4>(name, val); },
                                                       "GetVec4", [](Material& m, const String& name) -> glm::vec4 { return m.Get<glm::vec4>(name); }
        );
        lua.new_usertype<MeshComponent>("MeshComponent", sol::no_constructor,
                                        "Active", BIND_PROP(MeshComponent, Active),
                                        "DropShadow", BIND_PROP(MeshComponent, DropShadow),
                                        "FirstPerson", BIND_PROP(MeshComponent, FirstPerson),
                                        "AffectsGI", BIND_PROP(MeshComponent, AffectsGI),
                                        "SetMesh", [](MeshComponent& mc, const String& meshAssetPath)
                                        {
                                            AssetManager* am = Core::GetAssetManager();
                                            AssetID id = am->GetIDFromPath(meshAssetPath);
                                            if(id)
                                            {
                                                Ref<Mesh> mesh = am->Load<Mesh>(id);
                                                if(mesh)
                                                    mc.MeshAsset = mesh;
                                                else
                                                    Log<Severity::Warn>("[ECSBindings.cpp] Lua: MeshComponent: Failed to load mesh at path {}", meshAssetPath);
                                            }
                                            else
                                                Log<Severity::Warn>("[ECSBindings.cpp] Lua: MeshComponent: Failed to load mesh at path {}", meshAssetPath);
                                        },
                                        // A Ref: scripts may keep the material after its mesh is unloaded (AssetManager::UnloadUnreferenced on scene change)
                                        "GetMaterial", [](MeshComponent& mc, Uint index) -> Ref<Material> {
                                            if(mc.MeshAsset)
                                            {
                                                Ref<Mesh> mesh = mc.MeshAsset.As<Mesh>();
                                                if(mesh)
                                                    return mesh->GetMaterialAtIndex(index);
                                            }
                                            Log<Severity::Warn>("[ECSBindings.cpp] Lua: Tried to get material on a MeshComponent that has no valid MeshAsset!");
                                            return nullptr;
                                        },

                                        "SetMaterialOverride", sol::overload(
                                            // Overload 1: Load from a file path string
                                            [](MeshComponent& mc, Uint index, const String& materialPath) {
                                                if(mc.MeshAsset)
                                                {
                                                    Ref<Mesh> mesh = mc.MeshAsset.As<Mesh>();
                                                    if(mesh)
                                                    {
                                                        AssetManager* am = Core::GetAssetManager();
                                                        AssetID id = am->GetIDFromPath(materialPath);
                                                        if(id)
                                                        {
                                                            Ref<Material> mat = am->Load<Material>(id);
                                                            if(mat)
                                                            {
                                                                mesh->SetMaterialOverride(index, mat);
                                                                return;
                                                            }
                                                        }
                                                        Log<Severity::Warn>("[ECSBindings.cpp] Lua: Failed to load material override at path {}", materialPath);
                                                    }
                                                }
                                            },
                                            // Overload 2: Pass an existing Material pointer directly
                                            [](MeshComponent& mc, Uint index, Material* mat) {
                                                if(mc.MeshAsset && mat)
                                                {
                                                    Ref<Mesh> mesh = mc.MeshAsset.As<Mesh>();
                                                    if(mesh)
                                                        mesh->SetMaterialOverride(index, Ref<Material>(mat));
                                                }
                                            }
                                        ),
                                        "ClearMaterialOverride", [](MeshComponent& mc, Uint index) {
                                            if(mc.MeshAsset)
                                            {
                                                Ref<Mesh> mesh = mc.MeshAsset.As<Mesh>();
                                                if(mesh)
                                                    mesh->ClearMaterialOverride(index);
                                            }
                                        },
                                        "HasOverride", [](MeshComponent& mc, Uint index) -> bool {
                                            if(mc.MeshAsset)
                                            {
                                                Ref<Mesh> mesh = mc.MeshAsset.As<Mesh>();
                                                if(mesh)
                                                    return mesh->HasOverride(index);
                                            }
                                            return false;
                                        },
                                        STRICT_READ(MeshComponent));

        lua.new_usertype<LightComponent>("LightComponent", sol::no_constructor,
                                         "Active", BIND_PROP(LightComponent, Active),
                                         "Color", BIND_PROP(LightComponent, Color),
                                         "Intensity", BIND_PROP(LightComponent, Intensity),
                                         "Radius", BIND_PROP(LightComponent, Radius),
                                         "Falloff", BIND_PROP(LightComponent, Falloff),
                                         "Type", BIND_PROP(LightComponent, Type),
                                         "FollowSun", BIND_PROP(LightComponent, FollowSun),
                                         "InnerAngle", BIND_PROP(LightComponent, InnerAngle),
                                         "OuterAngle", BIND_PROP(LightComponent, OuterAngle),
                                         "CastShadows", BIND_PROP(LightComponent, CastShadows),
                                         "ShadowBias", BIND_PROP(LightComponent, ShadowBias),
                                         "AffectsGI", BIND_PROP(LightComponent, AffectsGI),
                                         STRICT_READ(LightComponent));

        lua.new_usertype<EnvironmentComponent>("EnvironmentComponent", sol::no_constructor,
                                               "Active", BIND_PROP(EnvironmentComponent, Active),
                                               "Elevation", BIND_PROP(EnvironmentComponent, Elevation),
                                               "Azimuth", BIND_PROP(EnvironmentComponent, Azimuth),
                                               "Haze", BIND_PROP(EnvironmentComponent, Haze),
                                               "Exposure", BIND_PROP(EnvironmentComponent, Exposure),
                                               "SunIntensity", BIND_PROP(EnvironmentComponent, SunIntensity),
                                               "EnableSunDisk", BIND_PROP(EnvironmentComponent, EnableSunDisk),
                                               "SunSize", BIND_PROP(EnvironmentComponent, SunSize),
                                               "SunGlow", BIND_PROP(EnvironmentComponent, SunGlow),
                                               "SunLightFromSky", BIND_PROP(EnvironmentComponent, SunLightFromSky),
                                               "StarIntensity", BIND_PROP(EnvironmentComponent, StarIntensity),
                                               "MoonIntensity", BIND_PROP(EnvironmentComponent, MoonIntensity),
                                               "MoonSize", BIND_PROP(EnvironmentComponent, MoonSize),
                                               "MoonOppositeSun", BIND_PROP(EnvironmentComponent, MoonOppositeSun),
                                               "MoonElevation", BIND_PROP(EnvironmentComponent, MoonElevation),
                                               "MoonAzimuth", BIND_PROP(EnvironmentComponent, MoonAzimuth),
                                               "Clouds", BIND_PROP(EnvironmentComponent, Clouds),
                                               "CloudCoverage", BIND_PROP(EnvironmentComponent, CloudCoverage),
                                               "CloudDensity", BIND_PROP(EnvironmentComponent, CloudDensity),
                                               "CloudSize", BIND_PROP(EnvironmentComponent, CloudSize),
                                               "CloudSpeed", BIND_PROP(EnvironmentComponent, CloudSpeed),
                                               "CloudDirection", BIND_PROP(EnvironmentComponent, CloudDirection),
                                               "Fog", BIND_PROP(EnvironmentComponent, Fog),
                                               "FogDensity", BIND_PROP(EnvironmentComponent, FogDensity),
                                               "FogHeight", BIND_PROP(EnvironmentComponent, FogHeight),
                                               "FogHeightFalloff", BIND_PROP(EnvironmentComponent, FogHeightFalloff),
                                               "FogStart", BIND_PROP(EnvironmentComponent, FogStart),
                                               "FogMaxOpacity", BIND_PROP(EnvironmentComponent, FogMaxOpacity),
                                               "FogColorFromSky", BIND_PROP(EnvironmentComponent, FogColorFromSky),
                                               "FogColor", BIND_PROP(EnvironmentComponent, FogColor),
                                               "FogSunGlow", BIND_PROP(EnvironmentComponent, FogSunGlow),
                                               "AmbientFromSky", BIND_PROP(EnvironmentComponent, AmbientFromSky),
                                               "SkyLightIntensity", BIND_PROP(EnvironmentComponent, SkyLightIntensity),
                                               "SkyAmbient", BIND_PROP(EnvironmentComponent, SkyAmbient),
                                               "HorizonAmbient", BIND_PROP(EnvironmentComponent, HorizonAmbient),
                                               "GroundAmbient", BIND_PROP(EnvironmentComponent, GroundAmbient),
                                               STRICT_READ(EnvironmentComponent));

        // RENDER SETTINGS
        // Nested settings are handed out by pointer, so entity.RendererSettingsC.Desktop.Bloom.Intensity = 2 writes into the component.
        // Quality is read only: ApplyQualityPreset() sets it together with the knobs it drives
        lua.new_usertype<ShadowSettings>("ShadowSettings", sol::no_constructor,
                                         "Enable", BIND_PROP(ShadowSettings, Enable),
                                         "Quality", sol::readonly_property([](ShadowSettings& s) { return s.Quality; }),
                                         "ApplyQualityPreset", &ShadowSettings::ApplyQualityPreset,
                                         "CascadeCount", BIND_PROP(ShadowSettings, CascadeCount),
                                         "Resolution", BIND_PROP(ShadowSettings, Resolution),
                                         "FilterSize", BIND_PROP(ShadowSettings, FilterSize),
                                         "DitheredBlend", BIND_PROP(ShadowSettings, DitheredBlend),
                                         "Distance", BIND_PROP(ShadowSettings, Distance),
                                         "FadeRange", BIND_PROP(ShadowSettings, FadeRange),
                                         "CascadeSplitLambda", BIND_PROP(ShadowSettings, CascadeSplitLambda),
                                         "CascadeBlend", BIND_PROP(ShadowSettings, CascadeBlend),
                                         "ShowCascades", BIND_PROP(ShadowSettings, ShowCascades),
                                         "NormalBias", BIND_PROP(ShadowSettings, NormalBias),
                                         "DepthBiasConstant", BIND_PROP(ShadowSettings, DepthBiasConstant),
                                         "DepthBiasClamp", BIND_PROP(ShadowSettings, DepthBiasClamp),
                                         "DepthBiasSlope", BIND_PROP(ShadowSettings, DepthBiasSlope),
                                         STRICT_READ(ShadowSettings));

        lua.new_usertype<AmbientOcclusionSettings>("AmbientOcclusionSettings", sol::no_constructor,
                                                   "Enable", BIND_PROP(AmbientOcclusionSettings, Enable),
                                                   "Quality", sol::readonly_property([](AmbientOcclusionSettings& s) { return s.Quality; }),
                                                   "ApplyQualityPreset", &AmbientOcclusionSettings::ApplyQualityPreset,
                                                   "ResolutionScale", BIND_PROP(AmbientOcclusionSettings, ResolutionScale),
                                                   "SliceCount", BIND_PROP(AmbientOcclusionSettings, SliceCount),
                                                   "StepsPerSlice", BIND_PROP(AmbientOcclusionSettings, StepsPerSlice),
                                                   "BlurRadius", BIND_PROP(AmbientOcclusionSettings, BlurRadius),
                                                   "AccurateNormals", BIND_PROP(AmbientOcclusionSettings, AccurateNormals),
                                                   "Radius", BIND_PROP(AmbientOcclusionSettings, Radius),
                                                   "Intensity", BIND_PROP(AmbientOcclusionSettings, Intensity),
                                                   "FalloffRange", BIND_PROP(AmbientOcclusionSettings, FalloffRange),
                                                   "MaxDistance", BIND_PROP(AmbientOcclusionSettings, MaxDistance),
                                                   "BlurSharpness", BIND_PROP(AmbientOcclusionSettings, BlurSharpness),
                                                   STRICT_READ(AmbientOcclusionSettings));

        lua.new_usertype<BloomSettings>("BloomSettings", sol::no_constructor,
                                        "Enable", BIND_PROP(BloomSettings, Enable),
                                        "Quality", sol::readonly_property([](BloomSettings& s) { return s.Quality; }),
                                        "ApplyQualityPreset", &BloomSettings::ApplyQualityPreset,
                                        "UseCompute", BIND_PROP(BloomSettings, UseCompute),
                                        "MipCount", BIND_PROP(BloomSettings, MipCount),
                                        "HighQualityFilter", BIND_PROP(BloomSettings, HighQualityFilter),
                                        "AntiFlicker", BIND_PROP(BloomSettings, AntiFlicker),
                                        "HighQualityComposite", BIND_PROP(BloomSettings, HighQualityComposite),
                                        "Threshold", BIND_PROP(BloomSettings, Threshold),
                                        "Knee", BIND_PROP(BloomSettings, Knee),
                                        "Intensity", BIND_PROP(BloomSettings, Intensity),
                                        "Scatter", BIND_PROP(BloomSettings, Scatter),
                                        "ClampValue", BIND_PROP(BloomSettings, ClampValue),
                                        "Tint", BIND_PROP(BloomSettings, Tint),
                                        STRICT_READ(BloomSettings));

        lua.new_usertype<PostProcessSettings>("PostProcessSettings", sol::no_constructor,
                                              "VignetteIntensity", BIND_PROP(PostProcessSettings, VignetteIntensity),
                                              "VignetteSoftness", BIND_PROP(PostProcessSettings, VignetteSoftness),
                                              "Grain", BIND_PROP(PostProcessSettings, Grain),
                                              "Tonemapper", BIND_PROP(PostProcessSettings, Tonemap),
                                              "Exposure", BIND_PROP(PostProcessSettings, Exposure),
                                              "ShowAOOnly", BIND_PROP(PostProcessSettings, ShowAOOnly),
                                              STRICT_READ(PostProcessSettings));

        lua.new_usertype<ColorGradingSettings>("ColorGradingSettings", sol::no_constructor,
                                               "Enable", BIND_PROP(ColorGradingSettings, Enable),
                                               "Temperature", BIND_PROP(ColorGradingSettings, Temperature),
                                               "Tint", BIND_PROP(ColorGradingSettings, Tint),
                                               "Filter", BIND_PROP(ColorGradingSettings, Filter),
                                               "Saturation", BIND_PROP(ColorGradingSettings, Saturation),
                                               "Contrast", BIND_PROP(ColorGradingSettings, Contrast),
                                               "Lift", BIND_PROP(ColorGradingSettings, Lift),
                                               "Gamma", BIND_PROP(ColorGradingSettings, Gamma),
                                               "Gain", BIND_PROP(ColorGradingSettings, Gain),
                                               STRICT_READ(ColorGradingSettings));

        lua.new_usertype<ReflectionSettings>("ReflectionSettings", sol::no_constructor,
                                             "Enable", BIND_PROP(ReflectionSettings, Enable),
                                             "Resolution", BIND_PROP(ReflectionSettings, Resolution),
                                             "Intensity", BIND_PROP(ReflectionSettings, Intensity),
                                             "TimeSliced", BIND_PROP(ReflectionSettings, TimeSliced),
                                             STRICT_READ(ReflectionSettings));

        lua.new_usertype<AntiAliasingSettings>("AntiAliasingSettings", sol::no_constructor,
                                               "Mode", BIND_PROP(AntiAliasingSettings, Mode),
                                               "EdgeThreshold", BIND_PROP(AntiAliasingSettings, EdgeThreshold),
                                               STRICT_READ(AntiAliasingSettings));

        lua.new_usertype<LocalShadowSettings>("LocalShadowSettings", sol::no_constructor,
                                              "MaxShadowedLights", BIND_PROP(LocalShadowSettings, MaxShadowedLights),
                                              "AtlasResolution", BIND_PROP(LocalShadowSettings, AtlasResolution),
                                              "UpdatesPerFrame", BIND_PROP(LocalShadowSettings, UpdatesPerFrame),
                                              "FilterSize", BIND_PROP(LocalShadowSettings, FilterSize),
                                              "NormalBias", BIND_PROP(LocalShadowSettings, NormalBias),
                                              "DepthBiasConstant", BIND_PROP(LocalShadowSettings, DepthBiasConstant),
                                              "DepthBiasSlope", BIND_PROP(LocalShadowSettings, DepthBiasSlope),
                                              STRICT_READ(LocalShadowSettings));

        lua.new_usertype<OcclusionSettings>("OcclusionSettings", sol::no_constructor,
                                            "Enable", BIND_PROP(OcclusionSettings, Enable),
                                            "BufferWidth", BIND_PROP(OcclusionSettings, BufferWidth),
                                            "MaxOccluders", BIND_PROP(OcclusionSettings, MaxOccluders),
                                            "ShowBuffer", BIND_PROP(OcclusionSettings, ShowBuffer),
                                            STRICT_READ(OcclusionSettings));

        lua.new_usertype<LodSettings>("LodSettings", sol::no_constructor,
                                      "Enable", BIND_PROP(LodSettings, Enable),
                                      "MaxPixelError", sol::property([](LodSettings& s) { return s.MaxPixelError; },
                                                                     [](LodSettings& s, float v) { s.MaxPixelError = std::clamp(v, LodSettings::MIN_PIXEL_ERROR, LodSettings::MAX_PIXEL_ERROR); }),
                                      "MinPixelSize", sol::property([](LodSettings& s) { return s.MinPixelSize; },
                                                                    [](LodSettings& s, float v) { s.MinPixelSize = std::clamp(v, 0.0f, LodSettings::MAX_MIN_PIXEL_SIZE); }),
                                      "ForceLod", sol::property([](LodSettings& s) { return s.ForceLod; }, [](LodSettings& s, int v) { s.ForceLod = std::clamp(v, -1, static_cast<int>(SubmeshLods::MAX)); }),
                                      STRICT_READ(LodSettings));

        lua.new_usertype<GISettings>("GISettings", sol::no_constructor,
                                     "Enable", BIND_PROP(GISettings, Enable),
                                     "ShowIrradiance", BIND_PROP(GISettings, ShowIrradiance),
                                     "ShowProbes", BIND_PROP(GISettings, ShowProbes),
                                     STRICT_READ(GISettings));

        lua.new_usertype<RenderSettings>("RenderSettings", sol::no_constructor,
                                         "RenderScale", BIND_PROP(RenderSettings, RenderScale),
                                         "MaxLights", sol::property([](RenderSettings& s) { return s.Lighting.MaxLights; }, [](RenderSettings& s, Uint v) { s.Lighting.MaxLights = v; }),
                                         "Shading", sol::property([](RenderSettings& s) { return s.Lighting.Shading; }, [](RenderSettings& s, ShadingModel v) { s.Lighting.Shading = v; }),
                                         "ClusterDistance", sol::property([](RenderSettings& s) { return s.Lighting.ClusterDistance; }, [](RenderSettings& s, float v) { s.Lighting.ClusterDistance = v; }),
                                         "ShowClusters", sol::property([](RenderSettings& s) { return s.Lighting.ShowClusters; }, [](RenderSettings& s, bool v) { s.Lighting.ShowClusters = v; }),
                                         "MaxParticles", sol::property([](RenderSettings& s) { return s.Particles.MaxParticles; }, [](RenderSettings& s, Uint v) { s.Particles.MaxParticles = v; }),
                                         "EmissionQuality", sol::property([](RenderSettings& s) { return s.Particles.EmissionQuality; }, [](RenderSettings& s, float v) { s.Particles.EmissionQuality = v; }),
                                         "MaxSkinMatrices", sol::property([](RenderSettings& s) { return s.Animation.MaxSkinMatrices; }, [](RenderSettings& s, Uint v) { s.Animation.MaxSkinMatrices = v; }),
                                         "Shadows", sol::readonly_property([](RenderSettings& s) -> ShadowSettings* { return &s.Shadows; }),
                                         "AO", sol::readonly_property([](RenderSettings& s) -> AmbientOcclusionSettings* { return &s.AO; }),
                                         "Bloom", sol::readonly_property([](RenderSettings& s) -> BloomSettings* { return &s.Bloom; }),
                                         "PostProcess", sol::readonly_property([](RenderSettings& s) -> PostProcessSettings* { return &s.PostProcess; }),
                                         "Reflections", sol::readonly_property([](RenderSettings& s) -> ReflectionSettings* { return &s.Reflections; }),
                                         "ColorGrading", sol::readonly_property([](RenderSettings& s) -> ColorGradingSettings* { return &s.ColorGrading; }),
                                         "AntiAliasing", sol::readonly_property([](RenderSettings& s) -> AntiAliasingSettings* { return &s.AntiAliasing; }),
                                         "LocalShadows", sol::readonly_property([](RenderSettings& s) -> LocalShadowSettings* { return &s.LocalShadows; }),
                                         "Occlusion", sol::readonly_property([](RenderSettings& s) -> OcclusionSettings* { return &s.Occlusion; }),
                                         "GI", sol::readonly_property([](RenderSettings& s) -> GISettings* { return &s.GI; }),
                                         "Lod", sol::readonly_property([](RenderSettings& s) -> LodSettings* { return &s.Lod; }),
                                         STRICT_READ(RenderSettings));

        lua.new_usertype<RendererSettingsComponent>("RendererSettingsComponent", sol::no_constructor,
                                                    "Active", BIND_PROP(RendererSettingsComponent, Active),
                                                    "Desktop", sol::readonly_property([](RendererSettingsComponent& c) -> RenderSettings* { return &c.Desktop; }),
                                                    "Mobile", sol::readonly_property([](RendererSettingsComponent& c) -> RenderSettings* { return &c.Mobile; }),
                                                    // The profile this platform renders with (in the Editor: the previewed one)
                                                    "GetCurrentProfile", [](RendererSettingsComponent& c) -> RenderSettings* { return &c.GetProfileSettings(Core::GetRenderer()->GetRenderProfile()); },
                                                    "ResetProfile", [](RendererSettingsComponent& c, RenderProfile profile) { c.GetProfileSettings(profile) = RenderSettings::Default(profile); },
                                                    STRICT_READ(RendererSettingsComponent));

        lua.new_usertype<GIVolumeComponent>("GIVolumeComponent", sol::no_constructor,
                                            "Active", BIND_PROP(GIVolumeComponent, Active),
                                            "Size", BIND_PROP(GIVolumeComponent, Size),
                                            "Intensity", BIND_PROP(GIVolumeComponent, Intensity),
                                            STRICT_READ(GIVolumeComponent));

        // Adds a script asset to the entity. It is instantiated at the start of the next frame (OnCreate, OnEnable)
        auto addScript = [](ScriptComponent& sc, const String& scriptAssetPath) -> bool {
            AssetManager* am = Core::GetAssetManager();
            const AssetID id = am->GetIDFromPath(scriptAssetPath);
            Ref<Script> script = id ? am->Load<Script>(id) : nullptr;
            if(!script)
            {
                Log<Severity::Warn>("[ECSBindings.cpp] Lua: ScriptComponent:AddScript: no script asset at path {}", scriptAssetPath);
                return false;
            }
            sc.PendingScripts.push_back(script);
            return true;
        };
        auto findEntry = [](ScriptComponent& sc, const String& name) -> ScriptEntry* {
            for(ScriptEntry& entry : sc.Scripts)
            {
                if(ScriptEngine::GetScriptName(entry.ScriptAsset) == name)
                    return &entry;
            }
            return nullptr;
        };

        lua.new_usertype<ScriptComponent>("ScriptComponent", sol::no_constructor,
                                          "Active", BIND_PROP(ScriptComponent, Active),
                                          "Count", sol::readonly_property([](ScriptComponent& sc) { return static_cast<lua_Integer>(sc.Scripts.size()); }),
                                          "AddScript", addScript,
                                          "SetScript", addScript, // Kept for older scripts: there is no single script to replace anymore
                                          "HasScript", [findEntry](ScriptComponent& sc, const String& name) { return findEntry(sc, name) != nullptr; },
                                          "IsScriptActive", [findEntry](ScriptComponent& sc, const String& name) {
                                              const ScriptEntry* entry = findEntry(sc, name);
                                              return entry && entry->Active;
                                          },
                                          // OnDisable / OnEnable run when the scene loop reaches that script: this frame if it comes after the caller, else the next
                                          "SetScriptActive", [findEntry](ScriptComponent& sc, const String& name, bool active) {
                                              ScriptEntry* entry = findEntry(sc, name);
                                              if(entry)
                                                  entry->Active = active;
                                              return entry != nullptr;
                                          },
                                          STRICT_READ(ScriptComponent));

        lua.new_usertype<TextComponent>("TextComponent", sol::no_constructor,
                                        "Active", BIND_PROP(TextComponent, Active),
                                        "Text", BIND_PROP(TextComponent, Text),
                                        "Color", BIND_PROP(TextComponent, Color),
                                        "MaxWidth", BIND_PROP(TextComponent, MaxWidth),
                                        "LetterSpacing", BIND_PROP(TextComponent, LetterSpacing),
                                        "Alignment", BIND_PROP(TextComponent, Alignment),
                                        "VerticalAlignment", BIND_PROP(TextComponent, VerticalAlignment),
                                        "LineSpacing", BIND_PROP(TextComponent, LineSpacing),
                                        "ShadowEnabled", BIND_PROP(TextComponent, ShadowEnabled),
                                        "ShadowColor", BIND_PROP(TextComponent, ShadowColor),
                                        "ShadowOffset", BIND_PROP(TextComponent, ShadowOffset),
                                        STRICT_READ(TextComponent));

        lua.new_usertype<UICanvasComponent>("UICanvasComponent", sol::no_constructor,
                                        "Active", BIND_PROP(UICanvasComponent, Active),
                                        "ShowCanvas", BIND_PROP(UICanvasComponent, ShowCanvas),
                                        "SortOrder", BIND_PROP(UICanvasComponent, SortOrder),
                                        "ScriptAsset", BIND_PROP(UICanvasComponent, ScriptAsset),
                                        STRICT_READ(UICanvasComponent));

        //TODO: MOVE to Renderer Binding
        sol::table renderer = lua["Renderer"].get_or_create<sol::table>();
        renderer.set_function("DrawLine", [](const glm::vec3& point0, const glm::vec3& point1, const glm::vec4& color) { Core::GetRenderer()->SubmitLine(point0, point1, color); });
        renderer.set_function("DrawQuad", [](const glm::vec3& pos, const glm::vec3& rot, const glm::vec3& scale, const glm::vec4& color)
                              {
                                  glm::mat4 transform = glm::translate(glm::mat4(1.0f), pos) * glm::mat4_cast(glm::quat(glm::radians(rot))) * glm::scale(glm::mat4(1.0f), scale);
                                  Core::GetRenderer()->SubmitQuad(transform, color);
                              });

        // Device settings for a game's options menu, never saved in a scene. GI: picked from the GPU at startup, OFF on phones whatever is set
        renderer.set_function("SetGIQuality", [](GIQuality quality)
                              {
                                  if(static_cast<uint8_t>(quality) <= static_cast<uint8_t>(GIQuality::ULTRA))
                                      Core::GetRenderer()->SetGIQuality(quality);
                              });
        renderer.set_function("GetGIQuality", []() { return Core::GetRenderer()->GetGIQuality(); });
        renderer.set_function("GetDefaultGIQuality", []() { return Core::GetRenderer()->GetDefaultGIQuality(); });
        renderer.set_function("IsIntegratedGPU", []() { return Core::GetRenderer()->GetRHI()->GetStats().IntegratedGPU; });
        // Which of the scene's RendererSettings profiles renders: a Windows game on an integrated GPU can switch to MOBILE. Phones stay MOBILE
        renderer.set_function("SetRenderProfile", [](RenderProfile profile)
                              {
                                  if(profile == RenderProfile::MOBILE || (profile == RenderProfile::DESKTOP && FULL_PBR_AVAILABLE))
                                      Core::GetRenderer()->SetRenderProfile(profile);
                              });
        renderer.set_function("GetRenderProfile", []() { return Core::GetRenderer()->GetRenderProfile(); });

        // TODO: MOVE to Application Binding
        sol::table application = lua["Application"].get_or_create<sol::table>();
        application.set_function("RequestExit", []() { return Platform::RequestExit(); });

        // The Editor's window is the Editor itself: Play only keeps the request, so a settings menu still reads back what it set
        static bool sEditorFullscreen = false;
        application.set_function("SetFullscreen", [](bool fullscreen)
                                 {
                                     if(Core::GetClient()->GetClientOptions().EnableImGui)
                                         sEditorFullscreen = fullscreen;
                                     else
                                         Core::GetWindow()->SetFullscreen(fullscreen);
                                 });
        application.set_function("IsFullscreen", []()
                                 { return Core::GetClient()->GetClientOptions().EnableImGui ? sEditorFullscreen : Core::GetWindow()->IsFullscreen(); });
    }
}
