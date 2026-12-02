// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#define GLM_ENABLE_EXPERIMENTAL
#include "Surge/Core/UUID.hpp"
#include "Surge/Core/Vector.hpp"
#include "Surge/Graphics/Camera/RuntimeCamera.hpp"

#include "Surge/Graphics/Renderer/Lights.hpp"
#include "Surge/Graphics/Renderer/Text.hpp"
#include "Surge/Graphics/RenderGraph/RenderSettings.hpp"
#include "Surge/Graphics/Particles/ParticleRuntime.hpp"
#include "Surge/Graphics/Animation/AnimatorRuntime.hpp"

#include "Surge/Physics/RigidbodyID.hpp"
#include "Surge/Asset/Asset.hpp"
#include "SurgeReflect/SurgeReflect.hpp"

#include <glm/glm.hpp>
#include <glm/gtx/quaternion.hpp>
#include <Surge/Audio/AudioID.hpp>

namespace Surge
{
    struct IDComponent
    {
        IDComponent() = default;
        IDComponent(const UUID& id)
            : ID(id) {}

        UUID ID;

        SURGE_REFLECTION_ENABLE;
    };

    struct RelationshipComponent
    {
        #define RELATIONSHIP_NULL 0xFFFFFFFF

        // Uint is the underlying type of entt::entity, we use this to avoid including entt in this header
        Uint Parent = RELATIONSHIP_NULL;
        Uint FirstChild = RELATIONSHIP_NULL;
        Uint PreviousSibling = RELATIONSHIP_NULL;
        Uint NextSibling = RELATIONSHIP_NULL;

        Uint ChildrenCount = 0;
        SURGE_REFLECTION_ENABLE;
    };

    struct NameComponent
    {
        NameComponent() = default;
        NameComponent(const String& name)
            : Name(name) {}

        String Name;

        SURGE_REFLECTION_ENABLE;
    };

    struct TransformComponent
    {
        TransformComponent() = default;
        TransformComponent(const glm::vec3& position, const glm::vec3& rotation, const glm::vec3& scale)
            : Position(position), Rotation(rotation), Scale(scale) {}

        glm::vec3 Position = glm::vec3(0.0f);
        glm::vec3 Rotation = glm::vec3(0.0f); // Degrees
        glm::vec3 Scale = glm::vec3(1.0f);

        void MarkDirty() { mDirty = true; }
        bool IsDirty() const { return mDirty; }

        const glm::mat4& GetTransform() const
        {
            // For an entity with no parent, World = Local
            if(mDirty)
                WorldTransform = GetLocalTransform();

            return WorldTransform;
        }

        const glm::mat4& GetLocalTransform() const
        {
            if(mDirty)
            {
                LocalTransform = glm::translate(glm::mat4(1.0f), Position) * glm::mat4_cast(glm::quat(glm::radians(Rotation))) * glm::scale(glm::mat4(1.0f), Scale);
                mDirty = false;
            }
            return LocalTransform;
        }

        // Set by Scene.cpp when propagating parent transforms down the hierarchy
        void SetWorldTransform(const glm::mat4& transform) { WorldTransform = transform; }

        SURGE_REFLECTION_ENABLE;
    private:
        mutable glm::mat4 LocalTransform { 1.0f };
        mutable glm::mat4 WorldTransform { 1.0f };
        mutable bool mDirty = true;
    };

    struct SpriteRendererComponent
    {
        SpriteRendererComponent() = default;
        SpriteRendererComponent(const glm::vec4& color)
            : Color(color) {}
        SpriteRendererComponent(const glm::vec3& color, float alpha)
            : Color(glm::vec4(color, alpha)){}

        bool Active = true;
        glm::vec4 Color;
        bool Billboard = false;
        Ref<Asset> TextureAsset = nullptr;

        SURGE_REFLECTION_ENABLE;
    };

    struct CameraComponent
    {
        CameraComponent() = default;
        CameraComponent(const RuntimeCamera& cam, bool primary, bool fixedAspectRatio)
            : Camera(cam), Primary(primary), FixedAspectRatio(fixedAspectRatio) {}

        bool Active = true;
        RuntimeCamera Camera;
        bool Primary = true;
        bool FixedAspectRatio = false;

        SURGE_REFLECTION_ENABLE;
    };

    struct MeshComponent
    {
        bool Active = true;
        Ref<Asset> MeshAsset = nullptr;
        bool DropShadow = true;
        SURGE_REFLECTION_ENABLE;
    };

    struct LightComponent
    {
        LightComponent() = default;
        LightComponent(LightType type, const glm::vec3& color, float intensity, float radius, float falloff)
            : Color(color), Intensity(intensity), Radius(radius), Falloff(falloff), Type(type) {}

        bool Active = true;
        glm::vec3 Color = { 1.0f, 1.0f, 1.0f };
        float Intensity = 1.0f;
        float Radius = 3.0f;
        float Falloff = 1.0f;
        LightType Type = LightType::POINT;
        bool FollowSun = false; // Directional: shines from the active Environment's sun (Elevation/Azimuth) instead of the entity's rotation
        SURGE_REFLECTION_ENABLE;
    };

    struct EnvironmentComponent
    {
        bool Active = true;
        float Elevation = 30.0f; // In degrees
        float Azimuth = 0.0f;   // In degrees
        float Turbidity = 2.0f;
        float Exposure = 0.02f;
        float SunIntensity = 5.0f;
        bool EnableSunDisk = true;

        bool AmbientFromSky = true; // Diffuse ambient from the sky (environment map) instead of Sky/Horizon, Ground still lights below the horizon
        float SkyLightIntensity = 1.0f; // Scales the sky's diffuse light: the visible sky (Exposure) and the light it casts are tuned apart
        glm::vec3 SkyAmbient { 0.35f, 0.55f, 0.90f };
        glm::vec3 HorizonAmbient { 0.45f, 0.52f, 0.60f };
        glm::vec3 GroundAmbient { 0.12f, 0.11f, 0.10f };

        glm::vec3 GetSunDirection() const { return Surge::GetSunDirection(Elevation, Azimuth); } // Toward the sun

        SURGE_REFLECTION_ENABLE;
    };

    struct RendererSettingsComponent
    {
        bool Active = true;
        RenderSettings Desktop = RenderSettings::Default(RenderProfile::DESKTOP);
        RenderSettings Mobile = RenderSettings::Default(RenderProfile::MOBILE);

        RenderSettings& GetProfileSettings(RenderProfile profile) { return profile == RenderProfile::MOBILE ? Mobile : Desktop; }
        const RenderSettings& GetProfileSettings(RenderProfile profile) const { return profile == RenderProfile::MOBILE ? Mobile : Desktop; }

        SURGE_REFLECTION_ENABLE;
    };

    //Physics
    enum class RigidbodyType { STATIC, DYNAMIC, KINEMATIC };

    struct RigidbodyComponent
    {
        bool Active = true;
        RigidBodyID RuntimeBodyID; // Jolt's internal handle under the hood
        RigidbodyType Type = RigidbodyType::DYNAMIC;
        int Layer = 0; // PhysicsSettings layer, the collision matrix decides what it hits
        float Mass = 1.0f;

        bool Interpolate = true;
        bool UseGravity = true;
        bool IsSensor = false;
        bool ContinuousCollision = false;

        bool FreezeRotationX = false;
        bool FreezeRotationY = false;
        bool FreezeRotationZ = false;

        float LinearDamping = 0.05f;
        float AngularDamping = 0.05f;
        float Friction = 0.2f;
        float Bounciness = 0.0f;

        //NotSerialized (For interpolation in runtime)
        glm::vec3 PreviousPosition = { 0.0f, 0.0f, 0.0f };
        glm::vec3 PreviousRotation = { 0.0f, 0.0f, 0.0f };

        SURGE_REFLECTION_ENABLE;
    };

    struct BoxColliderComponent
    {
        bool Active = true;
        bool ShowCollider = true;
        glm::vec3 HalfExtents = { 0.5f, 0.5f, 0.5f }; // A 1x1x1 meter cube
        SURGE_REFLECTION_ENABLE;
    };

    struct SphereColliderComponent
    {
        bool Active = true;
        bool ShowCollider = true;
        float Radius = 0.5f;
        SURGE_REFLECTION_ENABLE;
    };

    struct CapsuleColliderComponent
    {
        bool Active = true;
        bool ShowCollider = true;
        float Height = 1.0f;
        float Radius = 0.25f;
        SURGE_REFLECTION_ENABLE;
    };

    struct CylinderColliderComponent
    {
        bool Active = true;
        bool ShowCollider = true;
        float Height = 1.0f;
        float Radius = 0.5f;
        SURGE_REFLECTION_ENABLE;
    };

    struct ConvexColliderComponent
    {
        bool Active = true;
        glm::vec3 LocalOffset = { 0.0f, 0.0f, 0.0f };
        glm::vec3 LocalRotation = { 0.0f, 0.0f, 0.0f }; // In degrees
        // Uses the entity's MeshComponent to generate the hull

        // Internal usage, not serialized
        bool ShowCollider = false;
        bool IsDirty = true;

        SURGE_REFLECTION_ENABLE;
    };

    struct MeshColliderComponent
    {
        bool Active = true;
        glm::vec3 LocalOffset = { 0.0f, 0.0f, 0.0f };
        glm::vec3 LocalRotation = { 0.0f, 0.0f, 0.0f };

        // Internal usage, not serialized
        bool ShowCollider = false;

        SURGE_REFLECTION_ENABLE;
    };

    // ScriptComponent is moved to ScriptComponent.hpp

    struct TextComponent
    {
        bool Active = true;
        String Text;
        glm::vec4 Color = { 1.0f, 1.0f, 1.0f, 1.0f };

        float MaxWidth = 0.0f;
        float LetterSpacing = 0.0f;
        float LineSpacing = 0.0f;
        TextAlignment Alignment = TextAlignment::LEFT;
        TextVerticalAlignment VerticalAlignment = TextVerticalAlignment::BASELINE;

        bool Italic = false;
        bool Underline = false;
        bool Billboard = false;

        // Shadows
        bool ShadowEnabled = false;
        glm::vec2 ShadowOffset = { 0.05, -0.05 };
        glm::vec4 ShadowColor = { 0.0f, 0.0f, 0.0f, 0.0f };

        Ref<Asset> FontAsset = nullptr;

        SURGE_REFLECTION_ENABLE;
    };

    struct AudioListenerComponent
    {
        bool Active = true;
        SURGE_REFLECTION_ENABLE;
    };

    struct AudioSourceComponent
    {
        bool Active = true;
        Ref<Asset> AudioClip = nullptr;

        float Volume = 1.0f;
        float Pitch = 1.0f;
        bool Loop = false;
        bool PlayOnAwake = false;
        bool IsSpatialized = false;
        bool IsStreaming = false;
        float MinDistance = 1.0f;
        float MaxDistance = 100.0f;
        AttenuationModel Attenuation = AttenuationModel::INVERSE_DISTANCE;

        // Runtime State
        AudioID RuntimeID = nullptr;
        bool IsInitialized = false;
        bool IsPlaying = false;

        SURGE_REFLECTION_ENABLE;
    };

    // Plays a ParticleEffect asset (.spfx). The scene updates it right after Renderer::BeginFrame (Scene::UpdateParticles)
    struct ParticleSystemComponent
    {
        bool Active = true;
        Ref<Asset> Effect = nullptr;
        bool AutoPlay = true;     // Starts on its own (the Editor previews it in edit mode too)
        bool AutoDestroy = false; // Destroys the entity (deferred) once the effect finished, one-shot effects
        float SimulationSpeed = 1.0f;
        float EmissionMultiplier = 1.0f;
        int Seed = 0; // 0 = a different random sequence every time
        ParticleCullingMode Culling = ParticleCullingMode::PAUSE_OFFSCREEN;

        ParticleRuntime Runtime; // Live particles, never serialized, a copy starts empty

        SURGE_REFLECTION_ENABLE;
    };

    // Plays the clips of the entity's MeshComponent mesh (a glTF with a skin or animated nodes) and those of up to 4 clip sources: other
    // animated meshes whose joint names match (Mixamo style animation files). Updated right after the particles (Scene::UpdateAnimation)
    struct AnimatorComponent
    {
        bool Active = true;
        String Clip;                   // Played when the scene starts (and shown in edit mode), empty = the rest pose until Play()
        bool PlayOnAwake = true;
        bool Loop = true;
        float Speed = 1.0f;
        bool AnimateOffscreen = false; // Player: an animator outside the camera only advances its time (its last pose still casts shadows)
        Ref<Asset> ClipSource1 = nullptr;
        Ref<Asset> ClipSource2 = nullptr;
        Ref<Asset> ClipSource3 = nullptr;
        Ref<Asset> ClipSource4 = nullptr;

        AnimatorRuntime Runtime; // Live pose, never serialized, a copy starts empty

        SURGE_REFLECTION_ENABLE;
    };

    // One part of a prefab instance that differs from its prefab on purpose (recorded by the Editor when it is edited).
    // Source: the prefab entity it belongs to (its UUID in the prefab). Path: "Surge::TransformComponent.Scale" a field,
    // "+Surge::MeshComponent" a component the instance added, "-Surge::MeshComponent" one it removed, "-" the prefab entity was deleted
    struct PrefabOverride
    {
        UUID Source = UUID::INVALID;
        String Path;
    };

    // Root of a prefab instance, placed in the Editor or spawned by Scene::Instantiate. Instances hold a full copy of the prefab's data, nothing
    // reads the prefab when a scene loads. Prefab is runtime data (Lua entity:GetPrefab()); ContentHash and Overrides are Editor only: cooked
    // scenes keep them in their editor section, which the Player never reads (SceneBinary)
    struct PrefabInstanceComponent
    {
        AssetID Prefab = AssetID(AssetID::INVALID); // An ID, not a Ref: loading a scene never loads its prefabs
        uint64_t ContentHash = 0;                   // Editor: the prefab content this instance was last synced with
        Vector<PrefabOverride> Overrides;           // Editor: sparse

        SURGE_REFLECTION_ENABLE;
    };

    // Every entity of a prefab instance, its root included: the instance it belongs to and the prefab entity it was made from. Entities added on
    // the instance have none. The link only counts while Instance is the UUID of the nearest PrefabInstanceComponent above (or on) the entity:
    // an entity moved out of its instance is no longer part of it. Copies keep the link only when their instance root is copied too.
    // Editor only: cooked scenes keep it in their editor section, the Player never creates it (SceneBinary)
    struct PrefabLinkComponent
    {
        UUID Instance = UUID::INVALID; // UUID of its instance root
        UUID Source = UUID::INVALID;   // UUID of the prefab entity in the prefab

        SURGE_REFLECTION_ENABLE;
    };

} // namespace Surge
