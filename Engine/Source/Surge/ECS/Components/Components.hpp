// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#define GLM_ENABLE_EXPERIMENTAL
#include "Surge/Core/UUID.hpp"
#include "Surge/Core/Vector.hpp"
#include "Surge/Graphics/Camera/RuntimeCamera.hpp"
#include "Surge/Graphics/Camera/CameraShake.hpp"
#include "Surge/Graphics/Camera/CameraTypes.hpp"
#include "Surge/Graphics/Camera/CameraRuntime.hpp"

#include "Surge/Graphics/Renderer/Lights.hpp"
#include "Surge/Graphics/Renderer/Text.hpp"
#include "Surge/Graphics/RenderGraph/RenderSettings.hpp"
#include "Surge/Graphics/Particles/ParticleRuntime.hpp"
#include "Surge/Graphics/Animation/AnimatorRuntime.hpp"

#include "Surge/Physics/RigidbodyID.hpp"
#include "Surge/Physics/PhysicsRuntime.hpp"
#include "Surge/Physics/ClothRuntime.hpp"
#include "Surge/Audio/AudioRuntime.hpp"
#include "Surge/Audio/AudioSettings.hpp"
#include "Surge/Asset/Asset.hpp"
#include "SurgeReflect/SurgeReflect.hpp"

#include <glm/glm.hpp>
#include <glm/gtx/quaternion.hpp>

namespace Surge
{
    struct Environnment;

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

        void MarkDirty() { mLocalDirty = true; mWorldDirty = true; }
        bool IsDirty() const { return mWorldDirty; } // Scene::UpdateTransforms recomputes the world matrix (and the children's)

        // World matrix as of the last Scene::UpdateTransforms. A root edited since then returns its new local matrix (World = Local), a child
        // keeps the last propagated one (its parent's matrix is unknown here). Reading never clears IsDirty: only UpdateTransforms does, else an
        // edit read before it (gizmos, picking) left the entity and its children at their old world matrices
        const glm::mat4& GetTransform() const
        {
            if(mWorldDirty && !mHasParent)
                WorldTransform = GetLocalTransform();

            return WorldTransform;
        }

        const glm::mat4& GetLocalTransform() const
        {
            if(mLocalDirty)
            {
                LocalTransform = glm::translate(glm::mat4(1.0f), Position) * glm::mat4_cast(glm::quat(glm::radians(Rotation))) * glm::scale(glm::mat4(1.0f), Scale);
                mLocalDirty = false;
            }
            return LocalTransform;
        }

        // Set by Scene::UpdateTransforms when propagating parent transforms down the hierarchy
        void SetWorldTransform(const glm::mat4& transform, bool hasParent)
        {
            WorldTransform = transform;
            mHasParent = hasParent;
            mWorldDirty = false;
        }

        SURGE_REFLECTION_ENABLE;
    private:
        mutable glm::mat4 LocalTransform { 1.0f };
        mutable glm::mat4 WorldTransform { 1.0f };
        mutable bool mLocalDirty = true;
        bool mWorldDirty = true;
        bool mHasParent = false; // As of the last UpdateTransforms: a reparented entity is marked dirty (Scene::SetParent), so it is set again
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
        float FirstPersonFOV = 55.0f; // Degrees, vertical: the field of view of MeshComponent::FirstPerson meshes (perspective cameras)

        // Runtime only, not reflected, a copy starts empty. Both apply to the rendered view only (Scene::GetRenderCamera): the transform,
        // scripts, physics and the audio listener keep the camera's own pose
        CameraShake Shake; // Lua CameraC:Shake
        CameraBlend Blend; // Easing in from the previous camera's pose (Lua Camera.Blend, zones, dialogue cuts)

        SURGE_REFLECTION_ENABLE;
    };

    // Third person / orbit rig on a camera entity: follows Target with damping, orbits it by Yaw/Pitch (scripts feed player input into
    // them) and pulls in front of walls. Driven by Scene::UpdateCameras in running scenes, it writes the camera's transform (a playing
    // CameraDollyComponent on the same camera wins). Target is an entity UUID, invalid = off
    struct CameraFollowComponent
    {
        bool Active = true;
        UUID Target = UUID(UUID::INVALID);
        float Distance = 4.5f;
        float Yaw = 0.0f;    // Degrees around world up. FollowTargetYaw: added to the target's heading (0 = behind it)
        float Pitch = 15.0f; // Degrees, positive looks down. Clamped to MinPitch..MaxPitch
        float MinPitch = -35.0f;
        float MaxPitch = 70.0f;
        glm::vec3 PivotOffset = { 0.0f, 1.6f, 0.0f };   // From the target's origin (world space): the point orbited, roughly the head
        glm::vec3 FramingOffset = { 0.0f, 0.0f, 0.0f }; // Camera space shift of the orbit (x 0.6 = over the right shoulder), the view stays parallel
        bool FollowTargetYaw = false;                   // Swings behind the target as it turns
        float PositionSmoothTime = 0.12f;               // Seconds the pivot lags behind the target, 0 = rigid
        float RotationSmoothTime = 0.3f;                // Seconds the yaw lags behind the target's heading (FollowTargetYaw)
        bool AvoidObstacles = true;                     // Sphere cast from the pivot: pulls in front of walls instead of clipping through
        float CollisionRadius = 0.25f;
        int CollisionLayers = -1;                       // Physics layer bit mask the cast hits, -1 = all
        float MinDistance = 0.5f;                       // Closest pull-in
        CameraFollowRuntime Runtime;

        SURGE_REFLECTION_ENABLE;
    };

    // A camera track: its children are the control points (hierarchy order, their rotations are the shot directions), a smooth curve runs
    // through them (CameraSpline). Moved along by a CameraDollyComponent on a camera
    struct CameraPathComponent
    {
        bool Active = true;
        bool Closed = false;  // The last point runs back into the first
        bool ShowPath = true; // Editor: drawn when not selected too

        SURGE_REFLECTION_ENABLE;
    };

    // Where a dolly camera looks (CameraDollyComponent::LookMode). Saved as an int: append only
    enum class CameraLookMode : int
    {
        PATH = 0,   // The control points' rotations, blended along the curve
        TARGET,     // At the LookAt entity (+ LookAtOffset)
        ALONG_PATH, // Down the curve, like a ride
        COUNT
    };

    // Moves its camera along a CameraPathComponent's curve over Duration seconds (Lua CameraDollyC:Play). Driven by Scene::UpdateCameras in
    // running scenes after the follow rigs, so a playing dolly overrides a rig on the same camera
    struct CameraDollyComponent
    {
        bool Active = true;
        UUID Path = UUID(UUID::INVALID);
        float Duration = 6.0f;
        int Easing = static_cast<int>(CameraEasing::SINE_IN_OUT); // CameraEasing
        bool PlayOnStart = false;
        bool Loop = false;
        int LookMode = static_cast<int>(CameraLookMode::PATH); // CameraLookMode
        UUID LookAt = UUID(UUID::INVALID);
        glm::vec3 LookAtOffset = { 0.0f, 1.5f, 0.0f }; // Added to LookAt's origin (aim at a face, not the feet)
        CameraDollyRuntime Runtime;

        SURGE_REFLECTION_ENABLE;
    };

    // A box (Size, in the entity's local space) that switches the game to its Camera while the activator is inside, and back when it leaves.
    // Overlapping zones: the highest Priority wins. Activator invalid = the first entity with a CharacterControllerComponent
    struct CameraZoneComponent
    {
        bool Active = true;
        UUID Camera = UUID(UUID::INVALID);
        glm::vec3 Size = { 6.0f, 4.0f, 6.0f };
        float BlendTime = 1.0f;                                   // Seconds, 0 = cut
        int Easing = static_cast<int>(CameraEasing::SINE_IN_OUT); // CameraEasing
        int Priority = 0;
        UUID Activator = UUID(UUID::INVALID);
        CameraZoneRuntime Runtime;

        SURGE_REFLECTION_ENABLE;
    };

    struct MeshComponent
    {
        bool Active = true;
        Ref<Asset> MeshAsset = nullptr;
        bool DropShadow = true;
        bool FirstPerson = false; // The player's own hands/weapon: in front of the world in the game's view (FirstPersonCamera), never culled, no shadow
        bool AffectsGI = true;    // Blocks and bounces the real-time GI's light (static meshes only: skinned ones never do). Off for clutter
        SURGE_REFLECTION_ENABLE;
    };

    // (Rid) The box real-time global illumination fills with light probes (Graphics/GI): axis aligned around the entity's world position, its
    // rotation and scale are ignored. The first active one of the scene is used. Desktop + Full PBR only, the probes' density is the device's GIQuality
    struct GIVolumeComponent
    {
        bool Active = true;
        glm::vec3 Size = { 24.0f, 8.0f, 24.0f }; // Meters
        float Intensity = 1.0f;                  // Scales the bounced and sky light the probes give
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
        float InnerAngle = 25.0f; // Spot: half angle (degrees) of the full intensity core
        float OuterAngle = 35.0f; // Spot: half angle where the light reaches 0, shines along the entity's +Z like a directional light
        bool CastShadows = false; // Point + spot, desktop Full PBR: a local shadow (LocalShadowSettings::MaxShadowedLights, the largest on screen first)
        float ShadowBias = 1.0f;  // Scales LocalShadowSettings::NormalBias for this light (acne: raise, peter panning: lower)
        bool AffectsGI = true;    // Point + spot: the real-time GI bounces its light. Off for short lived lights (muzzle flashes)
        SURGE_REFLECTION_ENABLE;
    };

    struct EnvironmentComponent
    {
        bool Active = true;
        float Elevation = 30.0f; // In degrees
        float Azimuth = 0.0f;   // In degrees
        float Haze = 1.0f;      // 1 = a clear day, higher = hazier: a wider glow around the sun, a more orange low sun
        float Exposure = 0.02f;
        float SunIntensity = 5.0f;
        bool EnableSunDisk = true;
        float SunSize = 0.9f;        // Radius of the disk in degrees
        float SunGlow = 1.0f;
        bool SunLightFromSky = true; // FollowSun lights take the sky's sunlight color, and shine from the moon at night

        // Come out as the sun sets (Elevation below 0)
        float StarIntensity = 1.0f;
        float MoonIntensity = 1.0f;
        float MoonSize = 1.6f;       // Radius in degrees
        bool MoonOppositeSun = true; // Off: placed by MoonElevation/MoonAzimuth, its phase follows
        float MoonElevation = 35.0f;
        float MoonAzimuth = 180.0f;

        bool Clouds = false;
        float CloudCoverage = 0.5f; // 0 = clear, 1 = overcast
        float CloudDensity = 1.0f;
        float CloudSize = 1.0f;
        float CloudSpeed = 1.0f;
        float CloudDirection = 45.0f; // Where the wind blows to, degrees like Azimuth

        float Time = 0.0f; // Runtime, not saved: seconds the clouds have drifted (game time)

        bool Fog = false;
        float FogDensity = 0.02f;       // Per meter at FogHeight: half of what is 35 meters away is gone
        float FogHeight = 0.0f;         // World height FogDensity is measured at
        float FogHeightFalloff = 0.15f; // Per meter: how fast it thins out above FogHeight, 0 = the same everywhere
        float FogStart = 0.0f;          // Meters around the camera without fog
        float FogMaxOpacity = 1.0f;
        bool FogColorFromSky = true;    // The color of the horizon, through the day and the night
        glm::vec3 FogColor { 0.5f, 0.55f, 0.6f };
        float FogSunGlow = 1.0f;        // Brighter toward the sun

        bool AmbientFromSky = true; // Diffuse ambient from the sky (environment map) instead of Sky/Horizon, Ground still lights below the horizon
        float SkyLightIntensity = 1.0f; // Scales the sky's diffuse light: the visible sky (Exposure) and the light it casts are tuned apart
        glm::vec3 SkyAmbient { 0.35f, 0.55f, 0.90f };
        glm::vec3 HorizonAmbient { 0.45f, 0.52f, 0.60f };
        glm::vec3 GroundAmbient { 0.12f, 0.11f, 0.10f };

        glm::vec3 GetSunDirection() const { return Surge::GetSunDirection(Elevation, Azimuth); } // Toward the sun
        Environnment ToEnvironment() const; // What the Renderer takes (RenderGraph/FrameBlackboard.hpp)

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

        float GravityScale = 1.0f; // Multiplied with UseGravity
        bool FreezePositionX = false;
        bool FreezePositionY = false;
        bool FreezePositionZ = false;
        bool AllowSleeping = true;
        float MaxLinearVelocity = 500.0f;       // m/s
        float MaxAngularVelocity = 47.1238898f; // rad/s, Jolt's default (0.25 * PI * 60)

        // Runtime, not saved (ResetRuntime: a copy gets its own body)
        RigidBodyID RuntimeBodyID = INVALID_RIGIDBODY_ID;
        glm::vec3 PreviousPosition = glm::vec3(0.0f); // World pose before the last fixed step, interpolation blends from it
        glm::quat PreviousRotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
        glm::vec3 SyncedPosition = glm::vec3(0.0f); // The transform's (local) values the body was last synced with: a difference means
        glm::vec3 SyncedRotation = glm::vec3(0.0f); // scripts or the Editor moved the entity (the push pass sends it to the body)
        glm::vec3 SyncedScale = glm::vec3(1.0f);
        glm::vec3 KinematicTargetPosition = glm::vec3(0.0f); // World pose a kinematic body moves to with MoveKinematic, one step at a time
        glm::quat KinematicTargetRotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
        bool HasKinematicTarget = false;
        bool NeedsRecreate = false; // Turned from static to moving: Jolt can't convert a static body, the push pass rebuilds it

        void ResetRuntime()
        {
            RuntimeBodyID = INVALID_RIGIDBODY_ID;
            HasKinematicTarget = false;
            NeedsRecreate = false;
        }

        SURGE_REFLECTION_ENABLE;
    };

    // Collider sizes are scaled by the entity's world scale. Every collider of an entity forms one body (two or more: a compound shape).
    // ShapeDirty (runtime): set by a live edit with Physics::MarkShapesDirty, the push pass rebuilds the body's shape
    struct BoxColliderComponent
    {
        bool Active = true;
        bool ShowCollider = true;
        glm::vec3 HalfExtents = { 0.5f, 0.5f, 0.5f }; // A 1x1x1 meter cube
        glm::vec3 Offset = { 0.0f, 0.0f, 0.0f };
        glm::vec3 Rotation = { 0.0f, 0.0f, 0.0f }; // Degrees
        bool ShapeDirty = false;
        SURGE_REFLECTION_ENABLE;
    };

    struct SphereColliderComponent
    {
        bool Active = true;
        bool ShowCollider = true;
        float Radius = 0.5f;
        glm::vec3 Offset = { 0.0f, 0.0f, 0.0f };
        bool ShapeDirty = false;
        SURGE_REFLECTION_ENABLE;
    };

    struct CapsuleColliderComponent
    {
        bool Active = true;
        bool ShowCollider = true;
        float Height = 1.0f; // Total, caps included
        float Radius = 0.25f;
        glm::vec3 Offset = { 0.0f, 0.0f, 0.0f };
        glm::vec3 Rotation = { 0.0f, 0.0f, 0.0f }; // Degrees, the capsule stands along Y
        bool ShapeDirty = false;
        SURGE_REFLECTION_ENABLE;
    };

    struct CylinderColliderComponent
    {
        bool Active = true;
        bool ShowCollider = true;
        float Height = 1.0f;
        float Radius = 0.5f;
        glm::vec3 Offset = { 0.0f, 0.0f, 0.0f };
        glm::vec3 Rotation = { 0.0f, 0.0f, 0.0f }; // Degrees, the cylinder stands along Y
        bool ShapeDirty = false;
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
        bool IsDirty = true; // Editor gizmo cache
        bool ShapeDirty = false;

        SURGE_REFLECTION_ENABLE;
    };

    struct MeshColliderComponent
    {
        bool Active = true;
        glm::vec3 LocalOffset = { 0.0f, 0.0f, 0.0f };
        glm::vec3 LocalRotation = { 0.0f, 0.0f, 0.0f };

        // Internal usage, not serialized
        bool ShowCollider = false;
        bool ShapeDirty = false;

        SURGE_REFLECTION_ENABLE;
    };

    // A capsule moved by Jolt's CharacterVirtual: walks slopes and stairs, sticks to the ground, rides moving platforms and pushes bodies.
    // Scripts drive it with Move/Jump (CharacterControllerC). Can't share an entity with a RigidbodyComponent
    struct CharacterControllerComponent
    {
        bool Active = true;
        float Radius = 0.3f;
        float Height = 1.8f;                     // Total, caps included
        glm::vec3 Center = { 0.0f, 0.9f, 0.0f }; // Capsule center from the entity origin: the default puts the origin at the feet
        int Layer = 0;
        float MaxSlopeAngle = 45.0f;             // Degrees, steeper ground is STEEP: the character slides down
        float StepHeight = 0.3f;                 // Stairs up to this height are walked up
        float StickToGround = 0.5f;              // Snaps down this far when walking off a slope or a step
        float SkinWidth = 0.02f;                 // Distance kept from geometry (Jolt's character padding)
        float Mass = 70.0f;                      // kg, pushes down on what it stands on
        float PushStrength = 100.0f;             // Max force (N) it pushes dynamic bodies with
        float GravityScale = 1.0f;
        bool Interpolate = true;
        bool InnerBody = true;                   // A kinematic body follows it: raycasts, triggers and other characters see it

        // Runtime, not saved
        bool ShowCollider = true;
        CharacterRuntime Runtime; // A copy starts empty

        SURGE_REFLECTION_ENABLE;
    };

    enum class JointType : uint8_t { FIXED, HINGE, DISTANCE, POINT, SLIDER, COUNT };
    enum class JointMotorMode : uint8_t { OFF, VELOCITY, POSITION, COUNT };

    // One constraint between the owning entity's body and ConnectedEntity's (0 = the world). Anchor/Axis are in the owning entity's local space,
    // turned into world space from both bodies' poses when the joint is created: place the parts, the joint holds them there
    struct JointEntry
    {
        String Name = "Joint";
        JointType Type = JointType::HINGE;
        UUID ConnectedEntity = UUID(0); // 0: fixed to the world
        bool Enabled = true;
        glm::vec3 Anchor = { 0.0f, 0.0f, 0.0f };
        glm::vec3 ConnectedAnchor = { 0.0f, 0.0f, 0.0f }; // DISTANCE: the other end, in the connected entity's local space (world space without one)
        glm::vec3 Axis = { 0.0f, 1.0f, 0.0f };            // HINGE: rotation axis, SLIDER: sliding axis

        bool LimitsEnabled = false;
        float LimitMin = -45.0f; // HINGE: degrees, SLIDER/DISTANCE: meters
        float LimitMax = 45.0f;
        float SpringFrequency = 0.0f; // Hz, 0 = rigid (DISTANCE/SLIDER limits, motors)
        float SpringDamping = 0.5f;   // Damping ratio

        JointMotorMode Motor = JointMotorMode::OFF;
        float MotorTarget = 0.0f;      // VELOCITY: deg/s (HINGE) or m/s (SLIDER), POSITION: degrees or meters
        float MaxMotorForce = 1000.0f; // N, N*m for a hinge

        float BreakForce = 0.0f;  // N, 0 = never breaks
        float BreakTorque = 0.0f; // N*m, 0 = never breaks
        bool CollideConnected = false;

        // Runtime, not saved
        JointRuntime Runtime; // A copy starts empty
    };

    struct JointComponent
    {
        bool Active = true;
        Vector<JointEntry> Joints; // Saved by hand (SceneSourceIO "Joints", SceneBinary), like ScriptComponent's list

        int FindJoint(std::string_view name) const
        {
            for(size_t i = 0; i < Joints.size(); i++)
            {
                if(Joints[i].Name == name)
                    return static_cast<int>(i);
            }
            return -1;
        }

        SURGE_REFLECTION_ENABLE;
    };

    // Simulates the entity's mesh (or one material slot of it: a character's cape) as cloth while the scene runs: pinned vertices follow the mesh
    // and its animation, the rest hangs, swings and collides. It reacts to bodies and characters, raycasts and characters pass through it
    struct ClothComponent
    {
        bool Active = true;
        int MaterialSlot = -1; // The submeshes using this slot of the mesh, -1 = all of them
        int PinMode = static_cast<int>(ClothPinMode::TOP_EDGE); // ClothPinMode
        float PinAmount = 0.02f;  // Edge modes: the part of the mesh that is held, from the edge (0..1)
        float MaxDistance = 0.0f; // Meters a vertex may move away from the mesh, 0 = no limit
        float BackStop = 0.0f;    // Meters it may move against the mesh's normals (keeps a cape out of the back), 0 = off

        float Stretch = 1.0f; // Stiffness, 0..1
        float Shear = 1.0f;
        float Bend = 0.2f;
        float Mass = 1.0f;    // kg, the whole cloth
        float Damping = 0.1f;
        float Friction = 0.2f;
        float GravityScale = 1.0f;
        glm::vec3 Wind = { 0.0f, 0.0f, 0.0f }; // m/s, world space
        float Turbulence = 0.3f;               // Gusts, relative to the wind's speed

        int Iterations = 5;       // Solver iterations per step: more is stiffer and costs more
        float Thickness = 0.01f;  // Meters kept from what it touches
        int Layer = 0;
        bool PushesBodies = false;

        ClothPinMode GetPinMode() const { return PinMode >= 0 && PinMode < static_cast<int>(ClothPinMode::COUNT) ? static_cast<ClothPinMode>(PinMode) : ClothPinMode::TOP_EDGE; }

        // Runtime, not saved
        ClothRuntime Runtime; // A copy starts empty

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

    // (Rid) The ears of the scene: the first active one (its world position + orientation) is the listener, the primary camera otherwise
    struct AudioListenerComponent
    {
        bool Active = true;
        SURGE_REFLECTION_ENABLE;
    };

    // Scene.Load keeps the entity: on a root, its whole tree carries over to the next scene untouched, with everything it runs (scripts and
    // their Lua state, bodies, joints, sounds, canvas). Ignored on a child. Removing it (or Active off) makes the tree part of the current scene
    struct DontDestroyOnLoadComponent
    {
        bool Active = true;
        SURGE_REFLECTION_ENABLE;
    };

    // Plays an Audio clip, driven by Scene::UpdateAudio (ECS/SceneAudio.cpp) in running scenes
    struct AudioSourceComponent
    {
        bool Active = true;
        Ref<Asset> AudioClip = nullptr;

        float Volume = 1.0f;
        float Pitch = 1.0f;
        bool Loop = false;
        bool PlayOnAwake = false;
        bool IsSpatialized = false;
        bool IsStreaming = false; // Decodes while playing (music, long ambience): no decoded copy of the clip in memory
        float MinDistance = 1.0f;
        float MaxDistance = 100.0f;
        AttenuationModel Attenuation = AttenuationModel::INVERSE_DISTANCE;
        int Bus = AudioSettings::SFX; // Mixer bus ID (AudioSettings::Buses), stable across renames
        int Priority = 128;           // 0-255: at the voice limit, higher priorities keep playing
        float FadeInSeconds = 0.0f;   // PlayOnAwake / Play() without a fade argument
        float Pan = 0.0f;             // 2D sources: -1 left, 1 right

        AudioSourceRuntime Runtime; // Not saved, a copy starts empty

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

    // A named moment of a clip ("Hit" at 0.35 s of Attack). When the running clip passes it, OnAnimationEvent(entity, name, clip) runs before
    // the next frame's OnUpdate, on the animator's entity or the closest one above it with a script that has the callback
    struct AnimationEvent
    {
        String Clip;
        String Name;
        float Time = 0.0f; // Seconds into the clip
    };

    // Plays the clips of the entity's MeshComponent mesh (a glTF with a skin or animated nodes) and those of up to 4 clip sources: other
    // animated meshes whose joint names match (Mixamo style animation files). Updated right after Renderer::BeginFrame (Scene::UpdateAnimation)
    struct AnimatorComponent
    {
        bool Active = true;
        String Clip;                   // Played when the scene starts (and shown in edit mode), empty = the rest pose until Play()
        bool PlayOnAwake = true;
        bool Loop = true;
        float Speed = 1.0f;
        bool AnimateOffscreen = false; // Player: an animator outside the camera only advances its time (its last pose still casts shadows), unless something hangs from its bones or an event fires
        Ref<Asset> ClipSource1 = nullptr;
        Ref<Asset> ClipSource2 = nullptr;
        Ref<Asset> ClipSource3 = nullptr;
        Ref<Asset> ClipSource4 = nullptr;
        Vector<AnimationEvent> Events; // Of any clip. Saved by hand (SceneSourceIO "Events", SceneBinary), like JointComponent's list

        AnimatorRuntime Runtime; // Live pose, never serialized, a copy starts empty

        SURGE_REFLECTION_ENABLE;
    };

    // Holds the entity to a bone (skeleton node) of its parent's animated mesh: a sword in a hand, a lantern on a belt. The entity's own
    // transform is its offset from the bone. The bone moves and turns it, a scale of the bone is ignored (rigs often carry a 0.01 one).
    // World matrix = parent * bone * local, everywhere (Scene::GetParentWorldMatrix). Needs an AnimatorComponent on the parent
    struct BoneAttachmentComponent
    {
        bool Active = true;
        String Bone;

        mutable int BoneIndex = -1; // Where the last lookup found it, checked by name before it is used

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

    // The Editor's hidden entities (Hierarchy eye, Isolate): Scene::UpdateRendering skips their sprites, text, meshes and particles. Not in SERIALIZABLE_COMPONENTS: never saved or copied, so Play mode and games never have one
    struct EditorHiddenComponent {};

} // namespace Surge
