// Copyright (c) - SurgeTechnologies - All rights reserved
#include "PhysicsBindings.hpp"
#include "BindingUtils.hpp"
#include "Surge/ScriptEngine/Lua.hpp"
#include "Surge/Core/Core.hpp"
#include "Surge/Core/SceneManager.hpp"
#include "Surge/ECS/Scene.hpp"
#include "Surge/ECS/Components/Components.hpp"
#include "Surge/Physics/Physics.hpp"
#include <glm/gtc/quaternion.hpp>
#include <type_traits>

namespace Surge::ScriptBinding
{
    namespace
    {
        // A joint of an entity, addressed by its index in the JointComponent's list (fetched again on every call: entt moves components)
        struct LuaJoint
        {
            Entity Owner;
            Uint Index = 0;

            JointEntry* Get() const
            {
                if(!Owner)
                    return nullptr;
                JointComponent* joints = Owner.GetScene()->GetRegistry().try_get<JointComponent>(Owner.Raw());
                return joints && Index < joints->Joints.size() ? &joints->Joints[Index] : nullptr;
            }
        };

        // The scene scripts run in (the SceneManager's active scene): the only one with bodies
        Scene* RuntimeScene()
        {
            const SceneManager* scenes = Core::GetSceneManager();
            return scenes ? scenes->GetActiveScene() : nullptr;
        }

        Entity EntityFromUserData(Scene* scene, uint64_t userData)
        {
            if(!scene || userData == NO_PHYSICS_ENTITY)
                return {};
            const entt::entity handle = static_cast<entt::entity>(userData);
            return scene->GetRegistry().valid(handle) ? Entity(handle, scene) : Entity();
        }

        Entity EntityFromUserData(uint64_t userData) { return EntityFromUserData(RuntimeScene(), userData); }

        sol::object EntityOrNil(sol::this_state s, Entity entity)
        {
            return entity ? sol::make_object(s, entity) : sol::make_object(s, sol::lua_nil);
        }

        glm::quat FromEuler(const glm::vec3& degrees) { return glm::quat(glm::radians(degrees)); }

        // Every live setting of a rigidbody, a static body turned dynamic/kinematic is recreated by the next push pass
        void ApplyBody(RigidbodyComponent& rb)
        {
            if(rb.Type != RigidbodyType::KINEMATIC)
                rb.HasKinematicTarget = false;
            Physics* physics = Core::GetPhysics();
            if(!physics->IsInvalid(rb.RuntimeBodyID) && !physics->ApplyBodySettings(rb.RuntimeBodyID, rb))
                rb.NeedsRecreate = true;
        }

        template <typename T>
        void MarkShapeDirty(T& collider)
        {
            collider.ShapeDirty = true;
            if constexpr(std::is_same_v<T, ConvexColliderComponent>)
                collider.IsDirty = true; // Editor gizmo cache
            Core::GetPhysics()->MarkShapesDirty();
        }

        // The body a query skips for 'ignore': its rigidbody, or the inner body of its character
        RigidBodyID IgnoredBody(const sol::optional<Entity>& ignore)
        {
            if(!ignore || !*ignore)
                return INVALID_RIGIDBODY_ID;
            if(const RigidbodyComponent* rb = ignore->TryGetComponent<RigidbodyComponent>())
                return rb->RuntimeBodyID;
            if(const CharacterControllerComponent* cc = ignore->TryGetComponent<CharacterControllerComponent>())
                return Core::GetPhysics()->GetCharacterInnerBody(cc->Runtime);
            return INVALID_RIGIDBODY_ID;
        }

        QueryFilter MakeFilter(const sol::optional<lua_Integer>& layerMask, const sol::optional<Entity>& ignore)
        {
            QueryFilter filter;
            filter.LayerMask = static_cast<Uint>(layerMask.value_or(0xFFFFFFFF));
            filter.Ignore = IgnoredBody(ignore);
            return filter;
        }

        // A vector field is overwritten in place when the table has one: a reused 'out' table allocates nothing
        void SetVectorField(sol::table& table, const char* key, const glm::vec3& value)
        {
            sol::object field = table.raw_get<sol::object>(key);
            if(field.is<glm::vec3>())
                *field.as<glm::vec3*>() = value;
            else
                table.raw_set(key, value);
        }

        void FillHitTable(sol::table& table, Scene* scene, const RaycastHit& hit)
        {
            if(const Entity entity = EntityFromUserData(scene, hit.EnttID))
                table.raw_set("Entity", entity); // A new value each time: a script keeping hit.Entity must not see it change
            else
                table.raw_set("Entity", sol::lua_nil);
            SetVectorField(table, "Point", hit.Point);
            SetVectorField(table, "Normal", hit.Normal);
            table.raw_set("Distance", hit.Distance);
        }

        // nil on a miss, else the caller's table (refilled in place) or a new one
        sol::object HitOrNil(sol::this_state s, bool hasHit, const RaycastHit& hit, const sol::optional<sol::table>& out)
        {
            if(!hasHit)
                return sol::make_object(s, sol::lua_nil);
            sol::state_view lua(s);
            sol::table table = out ? *out : lua.create_table(0, 4);
            FillHitTable(table, RuntimeScene(), hit);
            return table;
        }

        // The caller's table (cleared) or a new one
        sol::table ResultTable(sol::state_view& lua, sol::optional<sol::table>& out)
        {
            if(!out)
                return lua.create_table();
            sol::table table = *out;
            table.clear();
            return table;
        }

        sol::table OverlapResult(sol::this_state s, const ColliderShapeDesc& shape, const glm::vec3& center, const glm::quat& rotation,
                                 const sol::optional<lua_Integer>& layerMask, const sol::optional<Entity>& ignore, sol::optional<sol::table>& out)
        {
            static Vector<uint64_t> sEntities; // Main thread scratch, keeps its capacity
            sEntities.clear();
            Core::GetPhysics()->Overlap(shape, center, rotation, sEntities, MakeFilter(layerMask, ignore));

            sol::state_view lua(s);
            sol::table result = ResultTable(lua, out);
            Scene* scene = RuntimeScene();
            int index = 1;
            for(const uint64_t userData : sEntities)
            {
                if(const Entity entity = EntityFromUserData(scene, userData))
                    result.raw_set(index++, entity);
            }
            return result;
        }

        sol::object ShapeCastResult(sol::this_state s, const ColliderShapeDesc& shape, const glm::vec3& origin, const glm::quat& rotation, const glm::vec3& direction,
                                    float maxDistance, const sol::optional<lua_Integer>& layerMask, const sol::optional<Entity>& ignore, const sol::optional<sol::table>& out)
        {
            RaycastHit hit;
            const bool hasHit = Core::GetPhysics()->ShapeCast(shape, origin, rotation, direction, maxDistance, hit, MakeFilter(layerMask, ignore));
            return HitOrNil(s, hasHit, hit, out);
        }

        ColliderShapeDesc SphereDesc(float radius) { return { ColliderShapeType::SPHERE, glm::vec3(radius), glm::vec3(0.0f), glm::vec3(0.0f), nullptr }; }
        ColliderShapeDesc BoxDesc(const glm::vec3& halfExtents) { return { ColliderShapeType::BOX, halfExtents, glm::vec3(0.0f), glm::vec3(0.0f), nullptr }; }
        ColliderShapeDesc CapsuleDesc(float radius, float height) { return { ColliderShapeType::CAPSULE, glm::vec3(radius, height, radius), glm::vec3(0.0f), glm::vec3(0.0f), nullptr }; }
    }

// A rigidbody setting written through to the live body
#define BIND_BODY_PROP(PROP)                                                                                 \
    sol::property([](RigidbodyComponent& rb) -> decltype(RigidbodyComponent::PROP) { return rb.PROP; }, \
                  [](RigidbodyComponent& rb, const decltype(RigidbodyComponent::PROP)& value) { rb.PROP = value; ApplyBody(rb); })

// A collider size/placement: the body's shape is rebuilt at the end of the frame
#define BIND_SHAPE_PROP(TYPE, PROP)                                                  \
    sol::property([](TYPE& c) -> decltype(TYPE::PROP) { return c.PROP; },            \
                  [](TYPE& c, const decltype(TYPE::PROP)& value) { c.PROP = value; MarkShapeDirty(c); })

// A character size: its capsule is rebuilt at the end of the frame (kept when the new one would overlap the world)
#define BIND_CHARACTER_SHAPE_PROP(PROP)                                                                                \
    sol::property([](CharacterControllerComponent& cc) -> decltype(CharacterControllerComponent::PROP) { return cc.PROP; }, \
                  [](CharacterControllerComponent& cc, const decltype(CharacterControllerComponent::PROP)& value) { cc.PROP = value; cc.Runtime.ShapeDirty = true; })

// A character setting written through to the live character
#define BIND_CHARACTER_PROP(PROP)                                                                                      \
    sol::property([](CharacterControllerComponent& cc) -> decltype(CharacterControllerComponent::PROP) { return cc.PROP; }, \
                  [](CharacterControllerComponent& cc, const decltype(CharacterControllerComponent::PROP)& value) { cc.PROP = value; Core::GetPhysics()->ApplyCharacterSettings(cc); })

    static void BindRigidbody(sol::state_view& lua)
    {
        lua.new_usertype<RigidbodyComponent>("RigidbodyComponent", sol::no_constructor,
            "Active", sol::property([](const RigidbodyComponent& rb) { return rb.Active; },
                                    [](RigidbodyComponent& rb, bool active) {
                                        if(rb.Active != active)
                                            rb.NeedsRecreate = true; // The push pass creates or destroys the body
                                        rb.Active = active;
                                    }),
            "Type", BIND_BODY_PROP(Type),
            "Layer", sol::property([](const RigidbodyComponent& rb) { return rb.Layer; },
                                   [](RigidbodyComponent& rb, int layer) { rb.Layer = PhysicsSettings::ClampLayer(layer); ApplyBody(rb); }),
            "Mass", BIND_BODY_PROP(Mass),
            "Interpolate", BIND_PROP(RigidbodyComponent, Interpolate),
            "UseGravity", BIND_BODY_PROP(UseGravity),
            "GravityScale", BIND_BODY_PROP(GravityScale),
            "IsSensor", BIND_BODY_PROP(IsSensor),
            "ContinuousCollision", BIND_BODY_PROP(ContinuousCollision),
            "AllowSleeping", BIND_BODY_PROP(AllowSleeping),
            "FreezePositionX", BIND_BODY_PROP(FreezePositionX),
            "FreezePositionY", BIND_BODY_PROP(FreezePositionY),
            "FreezePositionZ", BIND_BODY_PROP(FreezePositionZ),
            "FreezeRotationX", BIND_BODY_PROP(FreezeRotationX),
            "FreezeRotationY", BIND_BODY_PROP(FreezeRotationY),
            "FreezeRotationZ", BIND_BODY_PROP(FreezeRotationZ),
            "LinearDamping", BIND_BODY_PROP(LinearDamping),
            "AngularDamping", BIND_BODY_PROP(AngularDamping),
            "Friction", BIND_BODY_PROP(Friction),
            "Bounciness", BIND_BODY_PROP(Bounciness),
            "MaxLinearVelocity", BIND_BODY_PROP(MaxLinearVelocity),
            "MaxAngularVelocity", BIND_BODY_PROP(MaxAngularVelocity),

            "HasBody", [](const RigidbodyComponent& rb) { return rb.RuntimeBodyID != INVALID_RIGIDBODY_ID; },
            "AddForce", [](RigidbodyComponent& rb, const glm::vec3& force) {
                if(rb.RuntimeBodyID != INVALID_RIGIDBODY_ID)
                    Core::GetPhysics()->AddForce(rb.RuntimeBodyID, force);
            },
            "AddForceAtPosition", [](RigidbodyComponent& rb, const glm::vec3& force, const glm::vec3& point) {
                if(rb.RuntimeBodyID != INVALID_RIGIDBODY_ID)
                    Core::GetPhysics()->AddForceAtPosition(rb.RuntimeBodyID, force, point);
            },
            "AddImpulse", [](RigidbodyComponent& rb, const glm::vec3& impulse) {
                if(rb.RuntimeBodyID != INVALID_RIGIDBODY_ID)
                    Core::GetPhysics()->AddImpulse(rb.RuntimeBodyID, impulse);
            },
            "AddImpulseAtPosition", [](RigidbodyComponent& rb, const glm::vec3& impulse, const glm::vec3& point) {
                if(rb.RuntimeBodyID != INVALID_RIGIDBODY_ID)
                    Core::GetPhysics()->AddImpulseAtPosition(rb.RuntimeBodyID, impulse, point);
            },
            "SetLinearVelocity", [](RigidbodyComponent& rb, const glm::vec3& velocity) {
                if(rb.RuntimeBodyID != INVALID_RIGIDBODY_ID)
                    Core::GetPhysics()->SetLinearVelocity(rb.RuntimeBodyID, velocity);
            },
            "GetLinearVelocity", sol::overload(
                [](RigidbodyComponent& rb, glm::vec3& out, sol::this_state s) {
                    out = rb.RuntimeBodyID != INVALID_RIGIDBODY_ID ? Core::GetPhysics()->GetLinearVelocity(rb.RuntimeBodyID) : glm::vec3(0.0f);
                    return sol::stack_object(s.lua_state(), 2);
                },
                [](RigidbodyComponent& rb) { return rb.RuntimeBodyID != INVALID_RIGIDBODY_ID ? Core::GetPhysics()->GetLinearVelocity(rb.RuntimeBodyID) : glm::vec3(0.0f); }),
            "GetPointVelocity", [](RigidbodyComponent& rb, const glm::vec3& point) {
                return rb.RuntimeBodyID != INVALID_RIGIDBODY_ID ? Core::GetPhysics()->GetPointVelocity(rb.RuntimeBodyID, point) : glm::vec3(0.0f);
            },
            "AddTorque", [](RigidbodyComponent& rb, const glm::vec3& torque) {
                if(rb.RuntimeBodyID != INVALID_RIGIDBODY_ID)
                    Core::GetPhysics()->AddTorque(rb.RuntimeBodyID, torque);
            },
            "AddAngularImpulse", [](RigidbodyComponent& rb, const glm::vec3& impulse) {
                if(rb.RuntimeBodyID != INVALID_RIGIDBODY_ID)
                    Core::GetPhysics()->AddAngularImpulse(rb.RuntimeBodyID, impulse);
            },
            "SetAngularVelocity", [](RigidbodyComponent& rb, const glm::vec3& velocity) {
                if(rb.RuntimeBodyID != INVALID_RIGIDBODY_ID)
                    Core::GetPhysics()->SetAngularVelocity(rb.RuntimeBodyID, velocity);
            },
            "GetAngularVelocity", sol::overload(
                [](RigidbodyComponent& rb, glm::vec3& out, sol::this_state s) {
                    out = rb.RuntimeBodyID != INVALID_RIGIDBODY_ID ? Core::GetPhysics()->GetAngularVelocity(rb.RuntimeBodyID) : glm::vec3(0.0f);
                    return sol::stack_object(s.lua_state(), 2);
                },
                [](RigidbodyComponent& rb) { return rb.RuntimeBodyID != INVALID_RIGIDBODY_ID ? Core::GetPhysics()->GetAngularVelocity(rb.RuntimeBodyID) : glm::vec3(0.0f); }),

            // Pose of the body this step (world space, rotation in degrees), not the interpolated transform
            "GetPosition", sol::overload(
                [](RigidbodyComponent& rb, glm::vec3& out, sol::this_state s) {
                    glm::quat rotation;
                    if(rb.RuntimeBodyID != INVALID_RIGIDBODY_ID)
                        Core::GetPhysics()->GetBodyPose(rb.RuntimeBodyID, out, rotation);
                    return sol::stack_object(s.lua_state(), 2);
                },
                [](RigidbodyComponent& rb) {
                    glm::vec3 position(0.0f);
                    glm::quat rotation;
                    if(rb.RuntimeBodyID != INVALID_RIGIDBODY_ID)
                        Core::GetPhysics()->GetBodyPose(rb.RuntimeBodyID, position, rotation);
                    return position;
                }),
            "GetRotation", sol::overload(
                [](RigidbodyComponent& rb, glm::vec3& out, sol::this_state s) {
                    glm::vec3 position;
                    glm::quat rotation(1.0f, 0.0f, 0.0f, 0.0f);
                    if(rb.RuntimeBodyID != INVALID_RIGIDBODY_ID)
                        Core::GetPhysics()->GetBodyPose(rb.RuntimeBodyID, position, rotation);
                    out = glm::degrees(glm::eulerAngles(rotation));
                    return sol::stack_object(s.lua_state(), 2);
                },
                [](RigidbodyComponent& rb) {
                    glm::vec3 position;
                    glm::quat rotation(1.0f, 0.0f, 0.0f, 0.0f);
                    if(rb.RuntimeBodyID != INVALID_RIGIDBODY_ID)
                        Core::GetPhysics()->GetBodyPose(rb.RuntimeBodyID, position, rotation);
                    return glm::degrees(glm::eulerAngles(rotation));
                }),

            // Moves the body and the transform there now (world space, degrees), without blending from the old place
            "Teleport", [](RigidbodyComponent& rb, const glm::vec3& position, sol::optional<glm::vec3> rotation) -> bool {
                if(rb.RuntimeBodyID == INVALID_RIGIDBODY_ID)
                    return false;
                const Entity entity = EntityFromUserData(Core::GetPhysics()->GetBodyUserData(rb.RuntimeBodyID));
                if(!entity)
                    return false;
                const glm::quat worldRotation = rotation ? FromEuler(*rotation) : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
                return entity.GetScene()->TeleportBody(entity.Raw(), position, rotation ? &worldRotation : nullptr);
            },
            // Kinematic bodies: get there in the next fixed step, pushing what is in the way (call from OnFixedUpdate for smooth motion)
            "MovePosition", [](RigidbodyComponent& rb, const glm::vec3& position) -> bool {
                if(rb.RuntimeBodyID == INVALID_RIGIDBODY_ID)
                    return false;
                const Entity entity = EntityFromUserData(Core::GetPhysics()->GetBodyUserData(rb.RuntimeBodyID));
                return entity && entity.GetScene()->MoveKinematicBody(entity.Raw(), &position, nullptr);
            },
            "MoveRotation", [](RigidbodyComponent& rb, const glm::vec3& rotation) -> bool {
                if(rb.RuntimeBodyID == INVALID_RIGIDBODY_ID)
                    return false;
                const Entity entity = EntityFromUserData(Core::GetPhysics()->GetBodyUserData(rb.RuntimeBodyID));
                const glm::quat worldRotation = FromEuler(rotation);
                return entity && entity.GetScene()->MoveKinematicBody(entity.Raw(), nullptr, &worldRotation);
            },
            "Sleep", [](RigidbodyComponent& rb) {
                if(rb.RuntimeBodyID != INVALID_RIGIDBODY_ID)
                    Core::GetPhysics()->Sleep(rb.RuntimeBodyID);
            },
            "WakeUp", [](RigidbodyComponent& rb) {
                if(rb.RuntimeBodyID != INVALID_RIGIDBODY_ID)
                    Core::GetPhysics()->WakeUp(rb.RuntimeBodyID);
            },
            "IsSleeping", [](RigidbodyComponent& rb) { return rb.RuntimeBodyID != INVALID_RIGIDBODY_ID && !Core::GetPhysics()->IsBodyActive(rb.RuntimeBodyID); },
            STRICT_READ(RigidbodyComponent));
    }

    static void BindColliders(sol::state_view& lua)
    {
        lua.new_usertype<BoxColliderComponent>("BoxColliderComponent", sol::no_constructor,
            "Active", BIND_SHAPE_PROP(BoxColliderComponent, Active),
            "ShowCollider", BIND_PROP(BoxColliderComponent, ShowCollider),
            "HalfExtents", BIND_SHAPE_PROP(BoxColliderComponent, HalfExtents),
            "Offset", BIND_SHAPE_PROP(BoxColliderComponent, Offset),
            "Rotation", BIND_SHAPE_PROP(BoxColliderComponent, Rotation),
            STRICT_READ(BoxColliderComponent));

        lua.new_usertype<SphereColliderComponent>("SphereColliderComponent", sol::no_constructor,
            "Active", BIND_SHAPE_PROP(SphereColliderComponent, Active),
            "ShowCollider", BIND_PROP(SphereColliderComponent, ShowCollider),
            "Radius", BIND_SHAPE_PROP(SphereColliderComponent, Radius),
            "Offset", BIND_SHAPE_PROP(SphereColliderComponent, Offset),
            STRICT_READ(SphereColliderComponent));

        lua.new_usertype<CapsuleColliderComponent>("CapsuleColliderComponent", sol::no_constructor,
            "Active", BIND_SHAPE_PROP(CapsuleColliderComponent, Active),
            "ShowCollider", BIND_PROP(CapsuleColliderComponent, ShowCollider),
            "Height", BIND_SHAPE_PROP(CapsuleColliderComponent, Height),
            "Radius", BIND_SHAPE_PROP(CapsuleColliderComponent, Radius),
            "Offset", BIND_SHAPE_PROP(CapsuleColliderComponent, Offset),
            "Rotation", BIND_SHAPE_PROP(CapsuleColliderComponent, Rotation),
            STRICT_READ(CapsuleColliderComponent));

        lua.new_usertype<CylinderColliderComponent>("CylinderColliderComponent", sol::no_constructor,
            "Active", BIND_SHAPE_PROP(CylinderColliderComponent, Active),
            "ShowCollider", BIND_PROP(CylinderColliderComponent, ShowCollider),
            "Height", BIND_SHAPE_PROP(CylinderColliderComponent, Height),
            "Radius", BIND_SHAPE_PROP(CylinderColliderComponent, Radius),
            "Offset", BIND_SHAPE_PROP(CylinderColliderComponent, Offset),
            "Rotation", BIND_SHAPE_PROP(CylinderColliderComponent, Rotation),
            STRICT_READ(CylinderColliderComponent));

        lua.new_usertype<ConvexColliderComponent>("ConvexColliderComponent", sol::no_constructor,
            "Active", BIND_SHAPE_PROP(ConvexColliderComponent, Active),
            "ShowCollider", BIND_PROP(ConvexColliderComponent, ShowCollider),
            "LocalOffset", BIND_SHAPE_PROP(ConvexColliderComponent, LocalOffset),
            "LocalRotation", BIND_SHAPE_PROP(ConvexColliderComponent, LocalRotation),
            STRICT_READ(ConvexColliderComponent));

        lua.new_usertype<MeshColliderComponent>("MeshColliderComponent", sol::no_constructor,
            "Active", BIND_SHAPE_PROP(MeshColliderComponent, Active),
            "ShowCollider", BIND_PROP(MeshColliderComponent, ShowCollider),
            "LocalOffset", BIND_SHAPE_PROP(MeshColliderComponent, LocalOffset),
            "LocalRotation", BIND_SHAPE_PROP(MeshColliderComponent, LocalRotation),
            STRICT_READ(MeshColliderComponent));
    }

    static void BindCharacterController(sol::state_view& lua)
    {
        lua.new_usertype<CharacterControllerComponent>("CharacterControllerComponent", sol::no_constructor,
            "Active", BIND_PROP(CharacterControllerComponent, Active),
            "Radius", BIND_CHARACTER_SHAPE_PROP(Radius),
            "Height", BIND_CHARACTER_SHAPE_PROP(Height),
            "Center", BIND_CHARACTER_SHAPE_PROP(Center),
            "SkinWidth", BIND_CHARACTER_SHAPE_PROP(SkinWidth),
            "Layer", sol::property([](const CharacterControllerComponent& cc) { return cc.Layer; },
                                   [](CharacterControllerComponent& cc, int layer) { cc.Layer = PhysicsSettings::ClampLayer(layer); Core::GetPhysics()->ApplyCharacterSettings(cc); }),
            "MaxSlopeAngle", BIND_CHARACTER_PROP(MaxSlopeAngle),
            "Mass", BIND_CHARACTER_PROP(Mass),
            "PushStrength", BIND_CHARACTER_PROP(PushStrength),
            "StepHeight", BIND_PROP(CharacterControllerComponent, StepHeight),
            "StickToGround", BIND_PROP(CharacterControllerComponent, StickToGround),
            "GravityScale", BIND_PROP(CharacterControllerComponent, GravityScale),
            "Interpolate", BIND_PROP(CharacterControllerComponent, Interpolate),
            "InnerBody", sol::readonly_property([](const CharacterControllerComponent& cc) { return cc.InnerBody; }), // Fixed once the character exists

            "IsValid", [](const CharacterControllerComponent& cc) { return cc.Runtime.IsValid(); },
            // Horizontal velocity (m/s, y ignored) kept until the next Move: call it every frame/fixed step with the input
            "Move", [](CharacterControllerComponent& cc, const glm::vec3& velocity) { cc.Runtime.DesiredVelocity = glm::vec3(velocity.x, 0.0f, velocity.z); },
            // Jumps 'height' meters on the next fixed step, only when GROUNDED. False otherwise
            "Jump", [](CharacterControllerComponent& cc, float height) -> bool {
                if(!cc.Runtime.IsValid() || cc.Runtime.GroundState != CharacterGroundState::GROUNDED)
                    return false;
                cc.Runtime.JumpSpeed = Core::GetPhysics()->GetJumpSpeed(height, cc.GravityScale);
                return true;
            },
            "IsGrounded", [](const CharacterControllerComponent& cc) { return cc.Runtime.GroundState == CharacterGroundState::GROUNDED; },
            "GetGroundState", [](const CharacterControllerComponent& cc) { return cc.Runtime.GroundState; },
            "GetGroundNormal", sol::overload(
                [](CharacterControllerComponent& cc, glm::vec3& out, sol::this_state s) { out = cc.Runtime.GroundNormal; return sol::stack_object(s.lua_state(), 2); },
                [](CharacterControllerComponent& cc) { return cc.Runtime.GroundNormal; }),
            "GetGroundEntity", [](CharacterControllerComponent& cc, sol::this_state s) { return EntityOrNil(s, EntityFromUserData(cc.Runtime.GroundUserData)); },
            "GetVelocity", sol::overload(
                [](CharacterControllerComponent& cc, glm::vec3& out, sol::this_state s) { out = Core::GetPhysics()->GetCharacterVelocity(cc.Runtime); return sol::stack_object(s.lua_state(), 2); },
                [](CharacterControllerComponent& cc) { return Core::GetPhysics()->GetCharacterVelocity(cc.Runtime); }),
            // Replaces the whole velocity on the next step once (knockback, launch pads), gravity and Move take over after
            "SetVelocity", [](CharacterControllerComponent& cc, const glm::vec3& velocity) {
                cc.Runtime.OverrideVelocity = velocity;
                cc.Runtime.HasOverrideVelocity = true;
            },
            "Teleport", [](CharacterControllerComponent& cc, const glm::vec3& position) -> bool {
                const Entity entity = EntityFromUserData(Core::GetPhysics()->GetCharacterUserData(cc.Runtime));
                return entity && entity.GetScene()->TeleportCharacter(entity.Raw(), position);
            },
            // New capsule size now (center: keep the feet in place when crouching): false, and nothing changes, when it would overlap the world
            "SetShape", [](CharacterControllerComponent& cc, float radius, float height, sol::optional<glm::vec3> center) -> bool {
                const float oldRadius = cc.Radius;
                const float oldHeight = cc.Height;
                const glm::vec3 oldCenter = cc.Center;
                cc.Radius = radius;
                cc.Height = height;
                if(center)
                    cc.Center = *center;
                if(!cc.Runtime.IsValid() || Core::GetPhysics()->SetCharacterShape(cc, false))
                    return true;
                cc.Radius = oldRadius;
                cc.Height = oldHeight;
                cc.Center = oldCenter;
                return false;
            },
            STRICT_READ(CharacterControllerComponent));
    }

    static void BindCloth(sol::state_view& lua)
    {
        // Plain fields: the scene compares them with the running cloth every frame
        lua.new_usertype<ClothComponent>("ClothComponent", sol::no_constructor,
            "Active", BIND_PROP(ClothComponent, Active),
            "MaterialSlot", BIND_PROP(ClothComponent, MaterialSlot),
            "PinMode", sol::property([](const ClothComponent& c) { return c.GetPinMode(); }, [](ClothComponent& c, ClothPinMode mode) { c.PinMode = static_cast<int>(mode); }),
            "PinAmount", BIND_PROP(ClothComponent, PinAmount),
            "MaxDistance", BIND_PROP(ClothComponent, MaxDistance),
            "BackStop", BIND_PROP(ClothComponent, BackStop),
            "Stretch", BIND_PROP(ClothComponent, Stretch),
            "Shear", BIND_PROP(ClothComponent, Shear),
            "Bend", BIND_PROP(ClothComponent, Bend),
            "Mass", BIND_PROP(ClothComponent, Mass),
            "Damping", BIND_PROP(ClothComponent, Damping),
            "Friction", BIND_PROP(ClothComponent, Friction),
            "GravityScale", BIND_PROP(ClothComponent, GravityScale),
            "Wind", BIND_PROP(ClothComponent, Wind),
            "Turbulence", BIND_PROP(ClothComponent, Turbulence),
            "Iterations", BIND_PROP(ClothComponent, Iterations),
            "Thickness", BIND_PROP(ClothComponent, Thickness),
            "Layer", sol::property([](const ClothComponent& c) { return c.Layer; }, [](ClothComponent& c, int layer) { c.Layer = PhysicsSettings::ClampLayer(layer); }),
            "PushesBodies", BIND_PROP(ClothComponent, PushesBodies),

            "IsValid", [](const ClothComponent& c) { return c.Runtime.IsValid(); },
            "IsSleeping", [](const ClothComponent& c) { return c.Runtime.IsValid() && Core::GetPhysics()->IsClothSleeping(*c.Runtime.Instance); },
            "AddImpulse", [](ClothComponent& c, const glm::vec3& point, float radius, const glm::vec3& impulse) {
                if(c.Runtime.IsValid())
                    Core::GetPhysics()->AddClothImpulse(*c.Runtime.Instance, point, radius, impulse);
            },
            "Detach", [](ClothComponent& c) {
                if(c.Runtime.IsValid())
                    Core::GetPhysics()->DetachCloth(*c.Runtime.Instance);
            },
            "Reset", [](ClothComponent& c) {
                if(c.Runtime.IsValid())
                    Core::GetPhysics()->ResetCloth(*c.Runtime.Instance);
            },
            STRICT_READ(ClothComponent));
    }

    static void BindJoints(sol::state_view& lua)
    {
        lua.new_usertype<JointComponent>("JointComponent", sol::no_constructor,
            "Active", sol::readonly_property([](const JointComponent& c) { return c.Active; }),
            "GetJointCount", [](const JointComponent& c) { return static_cast<lua_Integer>(c.Joints.size()); },
            // A handle by name or 1-based index, nil when there is none. Cache it in OnCreate
            "GetJoint", [](JointComponent& c, sol::object key, sol::this_state s) -> sol::object {
                int index = -1;
                if(key.is<String>())
                    index = c.FindJoint(key.as<String>());
                else if(key.is<lua_Integer>())
                    index = static_cast<int>(key.as<lua_Integer>()) - 1;
                if(index < 0 || index >= static_cast<int>(c.Joints.size()))
                    return sol::make_object(s, sol::lua_nil);

                Scene* scene = RuntimeScene();
                if(!scene)
                    return sol::make_object(s, sol::lua_nil);
                for(auto [entity, joints] : scene->GetRegistry().view<JointComponent>().each())
                {
                    if(&joints == &c)
                        return sol::make_object(s, LuaJoint { Entity(entity, scene), static_cast<Uint>(index) });
                }
                return sol::make_object(s, sol::lua_nil);
            },
            STRICT_READ(JointComponent));

        lua.new_usertype<LuaJoint>("Joint", sol::no_constructor,
            "IsValid", [](const LuaJoint& j) { const JointEntry* joint = j.Get(); return joint && joint->Runtime.IsValid(); },
            "IsBroken", [](const LuaJoint& j) { const JointEntry* joint = j.Get(); return joint && joint->Runtime.Broken; },
            "GetName", [](const LuaJoint& j) { const JointEntry* joint = j.Get(); return joint ? joint->Name : String(); },
            "GetType", [](const LuaJoint& j) { const JointEntry* joint = j.Get(); return joint ? joint->Type : JointType::FIXED; },
            "GetOwner", [](const LuaJoint& j, sol::this_state s) { return EntityOrNil(s, j.Owner); },
            "GetConnected", [](const LuaJoint& j, sol::this_state s) -> sol::object {
                const JointEntry* joint = j.Get();
                if(!joint || joint->ConnectedEntity.Get() == 0)
                    return sol::make_object(s, sol::lua_nil);
                return EntityOrNil(s, j.Owner.GetScene()->FindEntityByUUID(joint->ConnectedEntity));
            },
            "IsEnabled", [](const LuaJoint& j) { const JointEntry* joint = j.Get(); return joint && joint->Enabled; },
            "SetEnabled", [](const LuaJoint& j, bool enabled) {
                if(JointEntry* joint = j.Get())
                {
                    joint->Enabled = enabled;
                    Core::GetPhysics()->ApplyJointSettings(*joint);
                }
            },
            // HINGE: degrees, SLIDER/DISTANCE: meters. Hinge limits are clamped to [-180, 0] / [0, 180], slider limits around 0 (where it was created)
            "SetLimits", [](const LuaJoint& j, float min, float max) {
                if(JointEntry* joint = j.Get())
                {
                    joint->LimitsEnabled = true;
                    joint->LimitMin = min;
                    joint->LimitMax = max;
                    Core::GetPhysics()->ApplyJointSettings(*joint);
                }
            },
            "DisableLimits", [](const LuaJoint& j) {
                if(JointEntry* joint = j.Get())
                {
                    joint->LimitsEnabled = false;
                    Core::GetPhysics()->ApplyJointSettings(*joint);
                }
            },
            "SetSpring", [](const LuaJoint& j, float frequency, float damping) {
                if(JointEntry* joint = j.Get())
                {
                    joint->SpringFrequency = frequency;
                    joint->SpringDamping = damping;
                    Core::GetPhysics()->ApplyJointSettings(*joint);
                }
            },
            // HINGE/SLIDER: VELOCITY target in deg/s or m/s, POSITION target in degrees or meters
            "SetMotor", [](const LuaJoint& j, JointMotorMode mode, sol::optional<float> target) {
                if(JointEntry* joint = j.Get())
                {
                    joint->Motor = mode;
                    if(target)
                        joint->MotorTarget = *target;
                    Core::GetPhysics()->ApplyJointSettings(*joint);
                }
            },
            "SetMotorTarget", [](const LuaJoint& j, float target) {
                if(JointEntry* joint = j.Get())
                {
                    joint->MotorTarget = target;
                    Core::GetPhysics()->ApplyJointSettings(*joint);
                }
            },
            "SetMaxMotorForce", [](const LuaJoint& j, float force) {
                if(JointEntry* joint = j.Get())
                {
                    joint->MaxMotorForce = force;
                    Core::GetPhysics()->ApplyJointSettings(*joint);
                }
            },
            // HINGE angle (degrees), SLIDER position or DISTANCE length (meters) right now
            "GetValue", [](const LuaJoint& j) { const JointEntry* joint = j.Get(); return joint ? Core::GetPhysics()->GetJointValue(*joint) : 0.0f; },
            // Gone for this session, OnJointBreak runs next frame
            "Break", [](const LuaJoint& j) {
                if(j.Get())
                    j.Owner.GetScene()->BreakJoint(j.Owner.Raw(), j.Index);
            },
            sol::meta_function::equal_to, [](const LuaJoint& a, const LuaJoint& b) { return a.Owner == b.Owner && a.Index == b.Index; });
        RemoveTrivialFinalizer<LuaJoint>(lua.lua_state());
    }

    static void BindQueries(sol::state_view& lua)
    {
        sol::table physics = lua.create_named_table("Physics");
        physics["Raycast"] = [](const glm::vec3& origin, const glm::vec3& direction, float maxDistance, sol::optional<lua_Integer> layerMask, sol::optional<Entity> ignore,
                                sol::optional<sol::table> out, sol::this_state s) -> sol::object {
            RaycastHit hit;
            const bool hasHit = Core::GetPhysics()->Raycast(origin, direction, maxDistance, hit, MakeFilter(layerMask, ignore));
            return HitOrNil(s, hasHit, hit, out);
        };
        physics["RaycastAll"] = [](const glm::vec3& origin, const glm::vec3& direction, float maxDistance, sol::optional<lua_Integer> layerMask, sol::optional<Entity> ignore,
                                   sol::optional<sol::table> out, sol::this_state s) -> sol::table {
            static Vector<RaycastHit> sHits; // Main thread scratch, keeps its capacity
            sHits.clear();
            Core::GetPhysics()->RaycastAll(origin, direction, maxDistance, sHits, MakeFilter(layerMask, ignore));

            // A reused 'out' keeps its hit tables (and their vectors): refilled in place, the entries past this query's hits are removed
            sol::state_view lua(s);
            sol::table result = out ? *out : lua.create_table(static_cast<int>(sHits.size()), 0);
            const size_t previousCount = out ? result.size() : 0;
            Scene* scene = RuntimeScene();
            size_t index = 1;
            for(const RaycastHit& hit : sHits)
            {
                if(sol::optional<sol::table> existing = result.raw_get<sol::optional<sol::table>>(index))
                    FillHitTable(*existing, scene, hit);
                else
                {
                    sol::table entry = lua.create_table(0, 4);
                    FillHitTable(entry, scene, hit);
                    result.raw_set(index, entry);
                }
                index++;
            }
            for(; index <= previousCount; index++)
                result.raw_set(index, sol::lua_nil);
            return result;
        };
        physics["SphereCast"] = [](const glm::vec3& origin, float radius, const glm::vec3& direction, float maxDistance, sol::optional<lua_Integer> layerMask,
                                   sol::optional<Entity> ignore, sol::optional<sol::table> out, sol::this_state s) {
            return ShapeCastResult(s, SphereDesc(radius), origin, glm::quat(1.0f, 0.0f, 0.0f, 0.0f), direction, maxDistance, layerMask, ignore, out);
        };
        physics["BoxCast"] = [](const glm::vec3& origin, const glm::vec3& halfExtents, const glm::vec3& rotation, const glm::vec3& direction, float maxDistance,
                                sol::optional<lua_Integer> layerMask, sol::optional<Entity> ignore, sol::optional<sol::table> out, sol::this_state s) {
            return ShapeCastResult(s, BoxDesc(halfExtents), origin, FromEuler(rotation), direction, maxDistance, layerMask, ignore, out);
        };
        physics["CapsuleCast"] = [](const glm::vec3& origin, float radius, float height, const glm::vec3& rotation, const glm::vec3& direction, float maxDistance,
                                    sol::optional<lua_Integer> layerMask, sol::optional<Entity> ignore, sol::optional<sol::table> out, sol::this_state s) {
            return ShapeCastResult(s, CapsuleDesc(radius, height), origin, FromEuler(rotation), direction, maxDistance, layerMask, ignore, out);
        };
        physics["OverlapSphere"] = [](const glm::vec3& center, float radius, sol::optional<lua_Integer> layerMask, sol::optional<Entity> ignore, sol::optional<sol::table> out,
                                      sol::this_state s) {
            return OverlapResult(s, SphereDesc(radius), center, glm::quat(1.0f, 0.0f, 0.0f, 0.0f), layerMask, ignore, out);
        };
        physics["OverlapBox"] = [](const glm::vec3& center, const glm::vec3& halfExtents, const glm::vec3& rotation, sol::optional<lua_Integer> layerMask,
                                   sol::optional<Entity> ignore, sol::optional<sol::table> out, sol::this_state s) {
            return OverlapResult(s, BoxDesc(halfExtents), center, FromEuler(rotation), layerMask, ignore, out);
        };
        physics["OverlapCapsule"] = [](const glm::vec3& center, float radius, float height, const glm::vec3& rotation, sol::optional<lua_Integer> layerMask,
                                       sol::optional<Entity> ignore, sol::optional<sol::table> out, sol::this_state s) {
            return OverlapResult(s, CapsuleDesc(radius, height), center, FromEuler(rotation), layerMask, ignore, out);
        };

        // Runtime gravity (m/s^2), the project's value comes back with the next session
        physics["GetGravity"] = []() { return Core::GetPhysics()->GetGravity(); };
        physics["SetGravity"] = [](const glm::vec3& gravity) { Core::GetPhysics()->SetGravity(gravity); };

        physics["GetLayer"] = [](const String& name) -> lua_Integer { return Core::GetPhysics()->GetSettings().FindLayer(name); };
        physics["GetLayerName"] = [](int layer) -> String {
            return layer >= 0 && layer < PhysicsSettings::MAX_LAYERS ? Core::GetPhysics()->GetSettings().LayerNames[layer] : String();
        };
        physics["GetLayerMask"] = [](sol::variadic_args names) -> lua_Integer {
            const PhysicsSettings& settings = Core::GetPhysics()->GetSettings();
            lua_Integer mask = 0;
            for(const sol::stack_proxy name : names)
            {
                const int layer = name.is<String>() ? settings.FindLayer(name.as<String>()) : -1;
                if(layer < 0)
                    Log<Severity::Warn>("[Physics] GetLayerMask: unknown layer '{}'", name.is<String>() ? name.as<String>() : String("?"));
                else
                    mask |= lua_Integer(1) << layer;
            }
            return mask;
        };
        physics["ShouldCollide"] = [](int layerA, int layerB) {
            return Core::GetPhysics()->GetSettings().ShouldCollide(PhysicsSettings::ClampLayer(layerA), PhysicsSettings::ClampLayer(layerB));
        };
    }

    void BindPhysics(void* luaState)
    {
        sol::state_view& lua = *static_cast<sol::state_view*>(luaState);

        lua.new_enum("JointType",
                     "FIXED", JointType::FIXED,
                     "HINGE", JointType::HINGE,
                     "DISTANCE", JointType::DISTANCE,
                     "POINT", JointType::POINT,
                     "SLIDER", JointType::SLIDER);
        lua.new_enum("JointMotorMode",
                     "OFF", JointMotorMode::OFF,
                     "VELOCITY", JointMotorMode::VELOCITY,
                     "POSITION", JointMotorMode::POSITION);
        lua.new_enum("ClothPinMode",
                     "TOP_EDGE", ClothPinMode::TOP_EDGE,
                     "BOTTOM_EDGE", ClothPinMode::BOTTOM_EDGE,
                     "LEFT_EDGE", ClothPinMode::LEFT_EDGE,
                     "RIGHT_EDGE", ClothPinMode::RIGHT_EDGE,
                     "VERTEX_COLOR", ClothPinMode::VERTEX_COLOR,
                     "NONE", ClothPinMode::NONE);
        lua.new_enum("CharacterGroundState",
                     "GROUNDED", CharacterGroundState::GROUNDED,
                     "STEEP", CharacterGroundState::STEEP,
                     "AIR", CharacterGroundState::AIR);

        BindRigidbody(lua);
        BindColliders(lua);
        BindCharacterController(lua);
        BindCloth(lua);
        BindJoints(lua);
        BindQueries(lua);
    }

#undef BIND_BODY_PROP
#undef BIND_SHAPE_PROP
#undef BIND_CHARACTER_SHAPE_PROP
#undef BIND_CHARACTER_PROP
}
