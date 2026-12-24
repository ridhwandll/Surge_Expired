// Copyright (c) - SurgeTechnologies - All rights reserved
// Scene <-> Physics: bodies, characters and joints of the running scene. Physics only sees plain data (body IDs, shape descriptions,
// world poses), this file turns components into that data and writes the results back into the transforms
#include "Surge/ECS/Scene.hpp"
#include "Surge/ECS/Components/Components.hpp"
#include "Surge/ECS/Components/ScriptComponent.hpp"
#include "Surge/Core/Profiler.hpp"
#include "Surge/Graphics/HighLevel/Mesh.hpp"
#include "Surge/Physics/Physics.hpp"
#include "Surge/ScriptEngine/ScriptEngine.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <array>

namespace Surge
{
    namespace
    {
        struct WorldPose
        {
            glm::vec3 Position = glm::vec3(0.0f);
            glm::quat Rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
            glm::vec3 Scale = glm::vec3(1.0f);
        };

        // Local matrix without touching the component's cache (its dirty flag drives UpdateTransforms)
        glm::mat4 ComputeLocalMatrix(const TransformComponent& transform)
        {
            return glm::translate(glm::mat4(1.0f), transform.Position) * glm::mat4_cast(glm::quat(glm::radians(transform.Rotation))) * glm::scale(glm::mat4(1.0f), transform.Scale);
        }

        WorldPose ToPose(const glm::mat4& matrix)
        {
            WorldPose pose;
            pose.Position = glm::vec3(matrix[3]);
            glm::vec3 axes[3] = { glm::vec3(matrix[0]), glm::vec3(matrix[1]), glm::vec3(matrix[2]) };
            pose.Scale = glm::vec3(glm::length(axes[0]), glm::length(axes[1]), glm::length(axes[2]));
            if(glm::dot(glm::cross(axes[0], axes[1]), axes[2]) < 0.0f)
                pose.Scale.x = -pose.Scale.x; // Mirrored: the rotation stays a rotation
            for(int i = 0; i < 3; i++)
                axes[i] /= (std::abs(pose.Scale[i]) > 1e-6f ? pose.Scale[i] : 1.0f);
            pose.Rotation = glm::normalize(glm::quat_cast(glm::mat3(axes[0], axes[1], axes[2])));
            return pose;
        }

        const Mesh* GetColliderMesh(entt::registry& registry, entt::entity entity)
        {
            const MeshComponent* meshComp = registry.try_get<MeshComponent>(entity);
            if(!meshComp || !meshComp->MeshAsset)
                return nullptr;
            return meshComp->MeshAsset.As<Mesh>().Raw();
        }

        uint64_t ToUserData(entt::entity entity) { return static_cast<uint64_t>(entt::to_integral(entity)); }

        bool HasColliderComponent(const entt::registry& registry, entt::entity entity)
        {
            return registry.any_of<BoxColliderComponent, SphereColliderComponent, CapsuleColliderComponent, CylinderColliderComponent, ConvexColliderComponent, MeshColliderComponent>(entity);
        }

        constexpr float KINEMATIC_POSITION_EPSILON = 1e-4f;
    }

    //////////////////////////////////////////////////////////////////////////
    // Poses
    //////////////////////////////////////////////////////////////////////////

    glm::mat4 Scene::GetWorldMatrix(entt::entity entity) const
    {
        glm::mat4 matrix = ComputeLocalMatrix(mRegistry.get<TransformComponent>(entity));
        Uint parent = mRegistry.get<RelationshipComponent>(entity).Parent;
        while(parent != RELATIONSHIP_NULL)
        {
            const entt::entity parentEntity = static_cast<entt::entity>(parent);
            glm::mat4 bone;
            if(GetBoneMatrix(entity, parentEntity, bone))
                matrix = bone * matrix;
            matrix = ComputeLocalMatrix(mRegistry.get<TransformComponent>(parentEntity)) * matrix;
            entity = parentEntity;
            parent = mRegistry.get<RelationshipComponent>(parentEntity).Parent;
        }
        return matrix;
    }

    // Root entities read their transform as is, children go through the parent chain
    static WorldPose GetWorldPose(const Scene& scene, const entt::registry& registry, entt::entity entity)
    {
        const TransformComponent& transform = registry.get<TransformComponent>(entity);
        if(registry.get<RelationshipComponent>(entity).Parent == RELATIONSHIP_NULL)
            return WorldPose { transform.Position, glm::quat(glm::radians(transform.Rotation)), transform.Scale };
        return ToPose(scene.GetWorldMatrix(entity));
    }

    void Scene::SetTransformFromWorld(entt::entity entity, const glm::vec3& worldPosition, const glm::quat* worldRotation)
    {
        TransformComponent& transform = mRegistry.get<TransformComponent>(entity);
        const Uint parent = mRegistry.get<RelationshipComponent>(entity).Parent;
        if(parent == RELATIONSHIP_NULL)
        {
            transform.Position = worldPosition;
            if(worldRotation)
                transform.Rotation = glm::degrees(glm::eulerAngles(*worldRotation));
        }
        else
        {
            const glm::mat4 parentWorld = GetParentWorldMatrix(entity);
            transform.Position = glm::vec3(glm::inverse(parentWorld) * glm::vec4(worldPosition, 1.0f));
            if(worldRotation)
                transform.Rotation = glm::degrees(glm::eulerAngles(glm::inverse(ToPose(parentWorld).Rotation) * *worldRotation));
        }
        transform.MarkDirty();
    }

    //////////////////////////////////////////////////////////////////////////
    // Lifetime
    //////////////////////////////////////////////////////////////////////////

    void Scene::StartPhysics()
    {
        SG_ASSERT(!mPhysicsRunning, "[Scene] StartPhysics called twice");
        Physics* physics = mContext.Physics_;
        physics->ResetEvents(); // Contacts of a previous session must not reach this one
        mShapeRebuilds.clear();
        mJointBreaks.clear();
        mSeenShapeDirtyCount = physics->GetShapeDirtyCount();
        mPhysicsRunning = true;

        // Every body first, then every joint in one pass (per body, each would search all joint components), then the characters
        auto bodies = mRegistry.view<RigidbodyComponent>();
        mPhysicsScratch.assign(bodies.begin(), bodies.end());
        for(const entt::entity entity : mPhysicsScratch)
            CreateBody(entity, false);
        for(auto [owner, joints] : mRegistry.view<JointComponent>().each())
        {
            if(!joints.Active)
                continue;
            for(JointEntry& joint : joints.Joints)
                CreateJoint(owner, joint);
        }
        auto characters = mRegistry.view<CharacterControllerComponent>();
        mPhysicsScratch.assign(characters.begin(), characters.end());
        for(const entt::entity entity : mPhysicsScratch)
            CreateCharacter(entity);

        mRegistry.on_construct<RigidbodyComponent>().connect<&Scene::OnColliderAdded>(this);
        mRegistry.on_construct<BoxColliderComponent>().connect<&Scene::OnColliderAdded>(this);
        mRegistry.on_construct<SphereColliderComponent>().connect<&Scene::OnColliderAdded>(this);
        mRegistry.on_construct<CapsuleColliderComponent>().connect<&Scene::OnColliderAdded>(this);
        mRegistry.on_construct<CylinderColliderComponent>().connect<&Scene::OnColliderAdded>(this);
        mRegistry.on_construct<ConvexColliderComponent>().connect<&Scene::OnColliderAdded>(this);
        mRegistry.on_construct<MeshColliderComponent>().connect<&Scene::OnColliderAdded>(this);
        mRegistry.on_destroy<BoxColliderComponent>().connect<&Scene::OnColliderRemoved>(this);
        mRegistry.on_destroy<SphereColliderComponent>().connect<&Scene::OnColliderRemoved>(this);
        mRegistry.on_destroy<CapsuleColliderComponent>().connect<&Scene::OnColliderRemoved>(this);
        mRegistry.on_destroy<CylinderColliderComponent>().connect<&Scene::OnColliderRemoved>(this);
        mRegistry.on_destroy<ConvexColliderComponent>().connect<&Scene::OnColliderRemoved>(this);
        mRegistry.on_destroy<MeshColliderComponent>().connect<&Scene::OnColliderRemoved>(this);
        mRegistry.on_destroy<RigidbodyComponent>().connect<&Scene::OnRigidbodyDestroyed>(this);
        mRegistry.on_construct<CharacterControllerComponent>().connect<&Scene::OnCharacterAdded>(this);
        mRegistry.on_destroy<CharacterControllerComponent>().connect<&Scene::OnCharacterDestroyed>(this);
        mRegistry.on_destroy<JointComponent>().connect<&Scene::OnJointComponentDestroyed>(this);
        mRegistry.on_destroy<ClothComponent>().connect<&Scene::OnClothDestroyed>(this); // Created by the first UpdateCloth that sees it
        mRegistry.on_construct<ScriptComponent>().connect<&Scene::OnScriptAddedToBody>(this);

        physics->OptimizeBroadPhase();

        // OnFixedUpdate runs before every step, then kinematic targets, characters and the interpolation snapshot; joint breaks after it
        PhysicsStepCallbacks callbacks;
        callbacks.FixedUpdate = [this](float fixedDeltaTime) { FixedUpdateScripts(fixedDeltaTime); };
        callbacks.PreStep = [this](float fixedDeltaTime) { PhysicsPreStep(fixedDeltaTime); };
        callbacks.PostStep = [this](float fixedDeltaTime) { PhysicsPostStep(fixedDeltaTime); };
        physics->SetStepCallbacks(this, std::move(callbacks));
    }

    void Scene::StopPhysics()
    {
        if(!mPhysicsRunning)
            return;

        Physics* physics = mContext.Physics_;
        physics->ClearStepCallbacks(this);
        // Nobody reads this session's events anymore: dropped first, so no body below searches the contacts for the exits it would queue
        physics->ResetEvents();

        mRegistry.on_construct<RigidbodyComponent>().disconnect<&Scene::OnColliderAdded>(this);
        mRegistry.on_construct<BoxColliderComponent>().disconnect<&Scene::OnColliderAdded>(this);
        mRegistry.on_construct<SphereColliderComponent>().disconnect<&Scene::OnColliderAdded>(this);
        mRegistry.on_construct<CapsuleColliderComponent>().disconnect<&Scene::OnColliderAdded>(this);
        mRegistry.on_construct<CylinderColliderComponent>().disconnect<&Scene::OnColliderAdded>(this);
        mRegistry.on_construct<ConvexColliderComponent>().disconnect<&Scene::OnColliderAdded>(this);
        mRegistry.on_construct<MeshColliderComponent>().disconnect<&Scene::OnColliderAdded>(this);
        mRegistry.on_destroy<BoxColliderComponent>().disconnect<&Scene::OnColliderRemoved>(this);
        mRegistry.on_destroy<SphereColliderComponent>().disconnect<&Scene::OnColliderRemoved>(this);
        mRegistry.on_destroy<CapsuleColliderComponent>().disconnect<&Scene::OnColliderRemoved>(this);
        mRegistry.on_destroy<CylinderColliderComponent>().disconnect<&Scene::OnColliderRemoved>(this);
        mRegistry.on_destroy<ConvexColliderComponent>().disconnect<&Scene::OnColliderRemoved>(this);
        mRegistry.on_destroy<MeshColliderComponent>().disconnect<&Scene::OnColliderRemoved>(this);
        mRegistry.on_destroy<RigidbodyComponent>().disconnect<&Scene::OnRigidbodyDestroyed>(this);
        mRegistry.on_construct<CharacterControllerComponent>().disconnect<&Scene::OnCharacterAdded>(this);
        mRegistry.on_destroy<CharacterControllerComponent>().disconnect<&Scene::OnCharacterDestroyed>(this);
        mRegistry.on_destroy<JointComponent>().disconnect<&Scene::OnJointComponentDestroyed>(this);
        mRegistry.on_destroy<ClothComponent>().disconnect<&Scene::OnClothDestroyed>(this);
        ReleaseCloth();
        mRegistry.on_construct<ScriptComponent>().disconnect<&Scene::OnScriptAddedToBody>(this);

        // Joints before the bodies they hold
        for(auto [entity, joints] : mRegistry.view<JointComponent>().each())
        {
            for(JointEntry& joint : joints.Joints)
                physics->DestroyJoint(joint.Runtime);
        }
        for(auto [entity, cc] : mRegistry.view<CharacterControllerComponent>().each())
            physics->DestroyCharacter(cc.Runtime);
        for(auto [entity, rb] : mRegistry.view<RigidbodyComponent>().each())
        {
            physics->DestroyBody(rb.RuntimeBodyID);
            rb.ResetRuntime();
        }

        mShapeRebuilds.clear();
        mJointBreaks.clear();
        mDeferredBodies.clear();
        physics->ClearShapeCache(); // The next scene builds what it uses
        mPhysicsRunning = false;
    }

    //////////////////////////////////////////////////////////////////////////
    // Bodies
    //////////////////////////////////////////////////////////////////////////

    Uint Scene::BuildColliderDescs(entt::entity entity, ColliderShapeDesc* outDescs, bool clearDirty)
    {
        SG_ASSERT(outDescs, "[Scene] BuildColliderDescs needs room for MAX_COLLIDERS_PER_BODY descriptions");
        Uint count = 0;
        if(BoxColliderComponent* box = mRegistry.try_get<BoxColliderComponent>(entity))
        {
            if(box->Active)
                outDescs[count++] = { ColliderShapeType::BOX, box->HalfExtents, box->Offset, box->Rotation, nullptr };
            box->ShapeDirty = box->ShapeDirty && !clearDirty;
        }
        if(SphereColliderComponent* sphere = mRegistry.try_get<SphereColliderComponent>(entity))
        {
            if(sphere->Active)
                outDescs[count++] = { ColliderShapeType::SPHERE, glm::vec3(sphere->Radius), sphere->Offset, glm::vec3(0.0f), nullptr };
            sphere->ShapeDirty = sphere->ShapeDirty && !clearDirty;
        }
        if(CapsuleColliderComponent* capsule = mRegistry.try_get<CapsuleColliderComponent>(entity))
        {
            if(capsule->Active)
                outDescs[count++] = { ColliderShapeType::CAPSULE, glm::vec3(capsule->Radius, capsule->Height, capsule->Radius), capsule->Offset, capsule->Rotation, nullptr };
            capsule->ShapeDirty = capsule->ShapeDirty && !clearDirty;
        }
        if(CylinderColliderComponent* cylinder = mRegistry.try_get<CylinderColliderComponent>(entity))
        {
            if(cylinder->Active)
                outDescs[count++] = { ColliderShapeType::CYLINDER, glm::vec3(cylinder->Radius, cylinder->Height, cylinder->Radius), cylinder->Offset, cylinder->Rotation, nullptr };
            cylinder->ShapeDirty = cylinder->ShapeDirty && !clearDirty;
        }
        if(ConvexColliderComponent* convex = mRegistry.try_get<ConvexColliderComponent>(entity))
        {
            if(convex->Active)
                outDescs[count++] = { ColliderShapeType::CONVEX, glm::vec3(0.0f), convex->LocalOffset, convex->LocalRotation, GetColliderMesh(mRegistry, entity) };
            convex->ShapeDirty = convex->ShapeDirty && !clearDirty;
        }
        if(MeshColliderComponent* meshCollider = mRegistry.try_get<MeshColliderComponent>(entity))
        {
            if(meshCollider->Active)
                outDescs[count++] = { ColliderShapeType::MESH, glm::vec3(0.0f), meshCollider->LocalOffset, meshCollider->LocalRotation, GetColliderMesh(mRegistry, entity) };
            meshCollider->ShapeDirty = meshCollider->ShapeDirty && !clearDirty;
        }
        SG_ASSERT(count <= MAX_COLLIDERS_PER_BODY, "[Scene] More colliders than MAX_COLLIDERS_PER_BODY");
        return count;
    }

    bool Scene::CreateBody(entt::entity entity, bool createJoints)
    {
        RigidbodyComponent& rb = mRegistry.get<RigidbodyComponent>(entity);
        SG_ASSERT(rb.RuntimeBodyID == INVALID_RIGIDBODY_ID, "[Scene] CreateBody on an entity that has a body");
        if(!rb.Active)
            return false;

        std::array<ColliderShapeDesc, MAX_COLLIDERS_PER_BODY> descs;
        const Uint count = BuildColliderDescs(entity, descs.data(), true);
        if(count == 0)
            return false; // A collider added later creates it

        Physics* physics = mContext.Physics_;
        const WorldPose pose = GetWorldPose(*this, mRegistry, entity);
        const Uint debugID = static_cast<Uint>(entt::to_integral(entity));
        const JPH::ShapeRefC shape = physics->CreateShape(std::span<const ColliderShapeDesc>(descs.data(), count), pose.Scale, debugID);
        rb.RuntimeBodyID = physics->CreateBody(shape.GetPtr(), rb, pose.Position, pose.Rotation, ToUserData(entity));
        if(rb.RuntimeBodyID == INVALID_RIGIDBODY_ID)
            return false;

        const TransformComponent& transform = mRegistry.get<TransformComponent>(entity);
        rb.PreviousPosition = pose.Position;
        rb.PreviousRotation = pose.Rotation;
        rb.SyncedPosition = transform.Position;
        rb.SyncedRotation = transform.Rotation;
        rb.SyncedScale = transform.Scale;
        rb.HasKinematicTarget = false;
        rb.NeedsRecreate = false;

        // Collision/trigger events are only built for pairs a script can receive
        if(mRegistry.all_of<ScriptComponent>(entity))
            physics->SetContactReporting(rb.RuntimeBodyID, true);

        if(createJoints)
            CreateJoints(entity);

        return true;
    }

    void Scene::DestroyBody(entt::entity entity)
    {
        RigidbodyComponent& rb = mRegistry.get<RigidbodyComponent>(entity);
        if(rb.RuntimeBodyID == INVALID_RIGIDBODY_ID)
            return;

        DestroyJointsOfBody(rb.RuntimeBodyID); // Recreated with the body (not broken)
        mContext.Physics_->DestroyBody(rb.RuntimeBodyID);
        rb.ResetRuntime();
    }

    void Scene::RebuildShape(entt::entity entity)
    {
        RigidbodyComponent* rb = mRegistry.try_get<RigidbodyComponent>(entity);
        if(!rb)
            return;
        if(rb->RuntimeBodyID == INVALID_RIGIDBODY_ID)
        {
            CreateBody(entity); // Its first collider arrived, or it was turned active
            return;
        }

        std::array<ColliderShapeDesc, MAX_COLLIDERS_PER_BODY> descs;
        const Uint count = BuildColliderDescs(entity, descs.data(), true);
        if(count == 0)
        {
            DestroyBody(entity); // Its last collider went
            return;
        }

        Physics* physics = mContext.Physics_;
        const WorldPose pose = GetWorldPose(*this, mRegistry, entity);
        const JPH::ShapeRefC shape = physics->CreateShape(std::span<const ColliderShapeDesc>(descs.data(), count), pose.Scale, static_cast<Uint>(entt::to_integral(entity)));
        physics->SetBodyShape(rb->RuntimeBodyID, shape.GetPtr(), *rb);
        rb->SyncedScale = mRegistry.get<TransformComponent>(entity).Scale;
    }

    void Scene::RecreateBody(entt::entity entity)
    {
        DestroyBody(entity);
        CreateBody(entity);
    }

    void Scene::OnColliderAdded(entt::registry& registry, entt::entity entity)
    {
        if(mDeferBodies)
        {
            // An entity's components arrive one after another: skipping a repeat of the last one keeps the list short, the flush removes the rest
            if(mDeferredBodies.empty() || mDeferredBodies.back() != entity)
                mDeferredBodies.push_back(entity);
            return;
        }

        RigidbodyComponent* rb = registry.try_get<RigidbodyComponent>(entity);
        if(!rb || !HasColliderComponent(registry, entity))
            return;

        if(rb->RuntimeBodyID != INVALID_RIGIDBODY_ID)
            QueueShapeRebuild(entity); // Another collider joins the body: its shape becomes a compound
        else
            CreateBody(entity);
    }

    void Scene::OnColliderRemoved(entt::registry& registry, entt::entity entity)
    {
        // The component is still there while this runs: the body is rebuilt in the push pass, without it (or destroyed with the entity)
        const RigidbodyComponent* rb = registry.try_get<RigidbodyComponent>(entity);
        if(rb && rb->RuntimeBodyID != INVALID_RIGIDBODY_ID)
            QueueShapeRebuild(entity);
    }

    void Scene::OnRigidbodyDestroyed(entt::registry&, entt::entity entity)
    {
        DestroyBody(entity);
    }

    void Scene::QueueShapeRebuild(entt::entity entity)
    {
        if(std::find(mShapeRebuilds.begin(), mShapeRebuilds.end(), entity) == mShapeRebuilds.end())
            mShapeRebuilds.push_back(entity);
    }

    void Scene::FlushDeferredBodies()
    {
        // In place: mDeferBodies is off here, so the hooks create directly and never append. clear() keeps the capacity
        SG_ASSERT(!mDeferBodies, "[Scene] FlushDeferredBodies called while bodies are deferred: the hooks would append to the list being iterated");

        // Once per entity (the hooks only skip consecutive repeats): a whole scene appended at once would make a search per hook quadratic
        std::sort(mDeferredBodies.begin(), mDeferredBodies.end());
        mDeferredBodies.erase(std::unique(mDeferredBodies.begin(), mDeferredBodies.end()), mDeferredBodies.end());
        for(const entt::entity entity : mDeferredBodies)
        {
            if(!mRegistry.valid(entity))
                continue;
            const RigidbodyComponent* rb = mRegistry.try_get<RigidbodyComponent>(entity);
            if(rb && rb->RuntimeBodyID == INVALID_RIGIDBODY_ID)
                CreateBody(entity, false);
            CreateCharacter(entity);
        }
        CreateJointsOfBatch(mDeferredBodies);
        mDeferredBodies.clear();
    }

    bool Scene::TeleportBody(entt::entity entity, const glm::vec3& worldPosition, const glm::quat* worldRotation)
    {
        RigidbodyComponent* rb = mRegistry.try_get<RigidbodyComponent>(entity);
        if(!rb || rb->RuntimeBodyID == INVALID_RIGIDBODY_ID)
            return false;

        Physics* physics = mContext.Physics_;
        glm::vec3 position;
        glm::quat rotation;
        physics->GetBodyPose(rb->RuntimeBodyID, position, rotation);
        if(worldRotation)
            rotation = glm::normalize(*worldRotation);
        physics->SetBodyPose(rb->RuntimeBodyID, worldPosition, rotation);
        if(rb->Type == RigidbodyType::KINEMATIC)
            physics->StopBody(rb->RuntimeBodyID);

        SetTransformFromWorld(entity, worldPosition, &rotation);
        const TransformComponent& transform = mRegistry.get<TransformComponent>(entity);
        rb->PreviousPosition = worldPosition;
        rb->PreviousRotation = rotation;
        rb->SyncedPosition = transform.Position;
        rb->SyncedRotation = transform.Rotation;
        rb->HasKinematicTarget = false;
        return true;
    }

    bool Scene::MoveKinematicBody(entt::entity entity, const glm::vec3* worldPosition, const glm::quat* worldRotation)
    {
        RigidbodyComponent* rb = mRegistry.try_get<RigidbodyComponent>(entity);
        if(!rb || rb->RuntimeBodyID == INVALID_RIGIDBODY_ID || rb->Type != RigidbodyType::KINEMATIC)
            return false;

        if(!rb->HasKinematicTarget)
            mContext.Physics_->GetBodyPose(rb->RuntimeBodyID, rb->KinematicTargetPosition, rb->KinematicTargetRotation);
        if(worldPosition)
            rb->KinematicTargetPosition = *worldPosition;
        if(worldRotation)
            rb->KinematicTargetRotation = glm::normalize(*worldRotation);
        rb->HasKinematicTarget = true;

        // The transform shows the target right away, the body gets there in the next step
        SetTransformFromWorld(entity, rb->KinematicTargetPosition, &rb->KinematicTargetRotation);
        const TransformComponent& transform = mRegistry.get<TransformComponent>(entity);
        rb->SyncedPosition = transform.Position;
        rb->SyncedRotation = transform.Rotation;
        return true;
    }

    //////////////////////////////////////////////////////////////////////////
    // Characters
    //////////////////////////////////////////////////////////////////////////

    bool Scene::CreateCharacter(entt::entity entity)
    {
        CharacterControllerComponent* cc = mRegistry.try_get<CharacterControllerComponent>(entity);
        if(!cc || cc->Runtime.IsValid())
            return false;
        if(mRegistry.any_of<RigidbodyComponent>(entity))
        {
            Log<Severity::Warn>("[Physics] Entity '{}' has a Rigidbody and a Character Controller: the character is not created (use one of them)",
                                mRegistry.get<NameComponent>(entity).Name);
            return false;
        }

        Physics* physics = mContext.Physics_;
        const WorldPose pose = GetWorldPose(*this, mRegistry, entity);
        if(!physics->CreateCharacter(*cc, pose.Position, ToUserData(entity)))
            return false;
        cc->Runtime.SyncedPosition = mRegistry.get<TransformComponent>(entity).Position;

        // Its inner body's trigger contacts reach the character's scripts
        const RigidBodyID innerBody = physics->GetCharacterInnerBody(cc->Runtime);
        if(innerBody != INVALID_RIGIDBODY_ID && mRegistry.all_of<ScriptComponent>(entity))
            physics->SetContactReporting(innerBody, true);
        return true;
    }

    void Scene::OnCharacterAdded(entt::registry&, entt::entity entity)
    {
        if(mDeferBodies)
        {
            if(mDeferredBodies.empty() || mDeferredBodies.back() != entity)
                mDeferredBodies.push_back(entity);
            return;
        }
        CreateCharacter(entity);
    }

    void Scene::OnCharacterDestroyed(entt::registry& registry, entt::entity entity)
    {
        mContext.Physics_->DestroyCharacter(registry.get<CharacterControllerComponent>(entity).Runtime);
    }

    bool Scene::TeleportCharacter(entt::entity entity, const glm::vec3& worldPosition)
    {
        CharacterControllerComponent* cc = mRegistry.try_get<CharacterControllerComponent>(entity);
        if(!cc || !cc->Runtime.IsValid())
            return false;

        mContext.Physics_->SetCharacterPosition(cc->Runtime, worldPosition);
        SetTransformFromWorld(entity, worldPosition, nullptr);
        cc->Runtime.SyncedPosition = mRegistry.get<TransformComponent>(entity).Position;
        return true;
    }

    //////////////////////////////////////////////////////////////////////////
    // Joints
    //////////////////////////////////////////////////////////////////////////

    bool Scene::CreateJoint(entt::entity owner, JointEntry& joint)
    {
        if(joint.Runtime.IsValid() || joint.Runtime.Broken)
            return false;

        const RigidbodyComponent* ownerBody = mRegistry.try_get<RigidbodyComponent>(owner);
        if(!ownerBody || ownerBody->RuntimeBodyID == INVALID_RIGIDBODY_ID)
            return false;

        RigidBodyID connectedBody = INVALID_RIGIDBODY_ID;
        entt::entity connected = entt::null;
        if(joint.ConnectedEntity.Get() != 0)
        {
            const Entity target = FindEntityByUUID(joint.ConnectedEntity);
            if(!target)
                return false; // Not in the scene (yet): a spawn may bring it
            connected = target.Raw();
            if(connected == owner)
            {
                Log<Severity::Warn>("[Physics] Joint '{}' of '{}' connects the entity to itself", joint.Name, mRegistry.get<NameComponent>(owner).Name);
                return false;
            }
            const RigidbodyComponent* body = mRegistry.try_get<RigidbodyComponent>(connected);
            if(!body || body->RuntimeBodyID == INVALID_RIGIDBODY_ID)
                return false; // Created with that body
            connectedBody = body->RuntimeBodyID;
        }

        const glm::mat4 ownerWorld = GetWorldMatrix(owner);
        const glm::vec3 anchor = glm::vec3(ownerWorld * glm::vec4(joint.Anchor, 1.0f));
        const glm::vec3 axis = glm::mat3(ownerWorld) * joint.Axis;
        glm::vec3 connectedAnchor = anchor;
        if(joint.Type == JointType::DISTANCE)
            connectedAnchor = connected != entt::null ? glm::vec3(GetWorldMatrix(connected) * glm::vec4(joint.ConnectedAnchor, 1.0f)) : joint.ConnectedAnchor;

        return mContext.Physics_->CreateJoint(joint, ownerBody->RuntimeBodyID, connectedBody, anchor, connectedAnchor, axis);
    }

    void Scene::CreateJoints(entt::entity entity)
    {
        // Its own joints
        if(JointComponent* joints = mRegistry.try_get<JointComponent>(entity); joints && joints->Active)
        {
            for(JointEntry& joint : joints->Joints)
                CreateJoint(entity, joint);
        }

        // Joints of others waiting for this entity's body
        auto view = mRegistry.view<JointComponent>();
        if(view.size() == 0)
            return;
        const UUID id = mRegistry.get<IDComponent>(entity).ID;
        for(auto [owner, joints] : view.each())
        {
            if(owner == entity || !joints.Active)
                continue;
            for(JointEntry& joint : joints.Joints)
            {
                if(joint.ConnectedEntity == id)
                    CreateJoint(owner, joint);
            }
        }
    }

    void Scene::CreateJointsOfBatch(const Vector<entt::entity>& created)
    {
        // One pass over the joint components for a batch of new bodies (a spawned tree): the batch's own joints + others' joints waiting for them
        auto view = mRegistry.view<JointComponent>();
        if(created.empty() || view.size() == 0)
            return;

        mJointBatchIDs.clear();
        for(const entt::entity entity : created)
        {
            if(mRegistry.valid(entity))
                mJointBatchIDs.push_back(mRegistry.get<IDComponent>(entity).ID.Get());
        }
        std::sort(mJointBatchIDs.begin(), mJointBatchIDs.end());
        const auto inBatch = [this](uint64_t id) { return std::binary_search(mJointBatchIDs.begin(), mJointBatchIDs.end(), id); };

        for(auto [owner, joints] : view.each())
        {
            if(!joints.Active)
                continue;
            const bool ownerInBatch = inBatch(mRegistry.get<IDComponent>(owner).ID.Get());
            for(JointEntry& joint : joints.Joints)
            {
                if(ownerInBatch || (joint.ConnectedEntity.Get() != 0 && inBatch(joint.ConnectedEntity.Get())))
                    CreateJoint(owner, joint);
            }
        }
    }

    void Scene::DestroyJointsOfBody(RigidBodyID bodyID)
    {
        // Physics counts the joints per body: most bodies have none and skip the search
        Physics* physics = mContext.Physics_;
        if(physics->GetBodyJointCount(bodyID) == 0)
            return;
        for(auto [owner, joints] : mRegistry.view<JointComponent>().each())
        {
            for(JointEntry& joint : joints.Joints)
            {
                if(joint.Runtime.IsValid() && (joint.Runtime.BodyA == bodyID || joint.Runtime.BodyB == bodyID))
                    physics->DestroyJoint(joint.Runtime);
            }
            if(physics->GetBodyJointCount(bodyID) == 0)
                return;
        }
    }

    void Scene::OnScriptAddedToBody(entt::registry& registry, entt::entity entity)
    {
        // A script added at runtime receives its body's next contacts (one already touching reports no Enter). Removing scripts leaves
        // reporting on: the dispatch skips entities without scripts, it only costs the events
        Physics* physics = mContext.Physics_;
        if(const RigidbodyComponent* rb = registry.try_get<RigidbodyComponent>(entity); rb && rb->RuntimeBodyID != INVALID_RIGIDBODY_ID)
            physics->SetContactReporting(rb->RuntimeBodyID, true);
        if(const CharacterControllerComponent* cc = registry.try_get<CharacterControllerComponent>(entity))
        {
            const RigidBodyID innerBody = physics->GetCharacterInnerBody(cc->Runtime);
            if(innerBody != INVALID_RIGIDBODY_ID)
                physics->SetContactReporting(innerBody, true);
        }
    }

    void Scene::OnJointComponentDestroyed(entt::registry& registry, entt::entity entity)
    {
        Physics* physics = mContext.Physics_;
        for(JointEntry& joint : registry.get<JointComponent>(entity).Joints)
            physics->DestroyJoint(joint.Runtime);
    }

    void Scene::BreakJoint(entt::entity entity, size_t index)
    {
        JointComponent* joints = mRegistry.try_get<JointComponent>(entity);
        if(!joints || index >= joints->Joints.size())
            return;

        JointEntry& joint = joints->Joints[index];
        if(joint.Runtime.Broken)
            return;

        mContext.Physics_->DestroyJoint(joint.Runtime);
        joint.Runtime.Broken = true;
        mJointBreaks.push_back({ entity, joint.Name, joint.ConnectedEntity });
    }

    //////////////////////////////////////////////////////////////////////////
    // Fixed step
    //////////////////////////////////////////////////////////////////////////

    void Scene::PhysicsPreStep(float fixedDeltaTime)
    {
        SURGE_PROFILE_FUNC("Scene::PhysicsPreStep");
        Physics* physics = mContext.Physics_;

        // Kinematic targets first: characters standing on them read their velocity
        for(auto [entity, rb] : mRegistry.view<RigidbodyComponent>().each())
        {
            if(rb.RuntimeBodyID == INVALID_RIGIDBODY_ID || !rb.Active || rb.Type == RigidbodyType::STATIC)
                continue;

            if(rb.HasKinematicTarget)
            {
                glm::vec3 position;
                glm::quat rotation;
                physics->GetBodyPose(rb.RuntimeBodyID, position, rotation);
                if(glm::distance(position, rb.KinematicTargetPosition) < KINEMATIC_POSITION_EPSILON && std::abs(glm::dot(rotation, rb.KinematicTargetRotation)) > 0.999999f)
                {
                    physics->StopBody(rb.RuntimeBodyID); // Arrived: no velocity left to carry it further
                    rb.HasKinematicTarget = false;
                }
                else
                    physics->MoveKinematic(rb.RuntimeBodyID, rb.KinematicTargetPosition, rb.KinematicTargetRotation, fixedDeltaTime);
            }

            // Interpolation blends from the pose before this step
            if(rb.Interpolate && physics->IsBodyActive(rb.RuntimeBodyID))
                physics->GetBodyPose(rb.RuntimeBodyID, rb.PreviousPosition, rb.PreviousRotation);
        }

        for(auto [entity, cc] : mRegistry.view<CharacterControllerComponent>().each())
        {
            if(cc.Active && cc.Runtime.IsValid())
                physics->StepCharacter(cc, fixedDeltaTime);
        }
    }

    void Scene::PhysicsPostStep(float fixedDeltaTime)
    {
        Physics* physics = mContext.Physics_;
        if(physics->GetJointCount() == 0)
            return;

        for(auto [entity, joints] : mRegistry.view<JointComponent>().each())
        {
            for(size_t i = 0; i < joints.Joints.size(); i++)
            {
                const JointEntry& joint = joints.Joints[i];
                if(joint.Runtime.IsValid() && physics->IsJointOverloaded(joint, fixedDeltaTime))
                    BreakJoint(entity, i); // Only queues the event: no script runs inside the step
            }
        }
    }

    //////////////////////////////////////////////////////////////////////////
    // Frame sync
    //////////////////////////////////////////////////////////////////////////

    // Bodies -> transforms, before the scripts' OnUpdate
    void Scene::UpdatePhysics()
    {
        SURGE_PROFILE_FUNC("Scene::UpdatePhysics");
        if(!mPhysicsRunning)
            return;

        Physics* physics = mContext.Physics_;
        const float alpha = physics->GetInterpolationAlpha();
        for(auto [entity, transform, rb] : mRegistry.view<TransformComponent, RigidbodyComponent>().each())
        {
            // Static bodies never move, kinematic ones on their way to a target already show it, sleeping ones were written when they fell asleep
            if(rb.RuntimeBodyID == INVALID_RIGIDBODY_ID || !rb.Active || rb.Type == RigidbodyType::STATIC || rb.HasKinematicTarget || !physics->IsBodyActive(rb.RuntimeBodyID))
                continue;

            glm::vec3 position;
            glm::quat rotation;
            physics->GetBodyPose(rb.RuntimeBodyID, position, rotation);
            if(rb.Interpolate)
            {
                position = glm::mix(rb.PreviousPosition, position, alpha);
                rotation = glm::slerp(rb.PreviousRotation, rotation, alpha);
            }

            SetTransformFromWorld(entity, position, &rotation);
            rb.SyncedPosition = transform.Position;
            rb.SyncedRotation = transform.Rotation;
        }

        for(auto [entity, transform, cc] : mRegistry.view<TransformComponent, CharacterControllerComponent>().each())
        {
            if(!cc.Active || !cc.Runtime.IsValid())
                continue;

            glm::vec3 position = physics->GetCharacterPosition(cc.Runtime);
            if(cc.Interpolate)
                position = glm::mix(cc.Runtime.PreviousPosition, position, alpha);
            SetTransformFromWorld(entity, position, nullptr);
            cc.Runtime.SyncedPosition = transform.Position;
        }
    }

    // Transforms/components -> bodies, after the scripts: what scripts, the Inspector, gizmos, undo or prefab syncs changed this frame
    void Scene::PushPhysicsChanges()
    {
        SURGE_PROFILE_FUNC("Scene::PushPhysicsChanges");
        if(!mPhysicsRunning)
            return;

        Physics* physics = mContext.Physics_;
        for(auto [entity, transform, rb] : mRegistry.view<TransformComponent, RigidbodyComponent>().each())
        {
            if(rb.NeedsRecreate)
            {
                QueueShapeRebuild(entity); // Recreated below, outside the view loop
                continue;
            }
            if(rb.RuntimeBodyID == INVALID_RIGIDBODY_ID)
                continue;

            if(transform.Scale != rb.SyncedScale)
                QueueShapeRebuild(entity);

            if(transform.Position != rb.SyncedPosition || transform.Rotation != rb.SyncedRotation)
            {
                const WorldPose pose = GetWorldPose(*this, mRegistry, entity);
                if(rb.Type == RigidbodyType::KINEMATIC)
                {
                    rb.KinematicTargetPosition = pose.Position;
                    rb.KinematicTargetRotation = pose.Rotation;
                    rb.HasKinematicTarget = true;
                }
                else
                {
                    physics->SetBodyPose(rb.RuntimeBodyID, pose.Position, pose.Rotation);
                    rb.PreviousPosition = pose.Position;
                    rb.PreviousRotation = pose.Rotation;
                }
                rb.SyncedPosition = transform.Position;
                rb.SyncedRotation = transform.Rotation;
            }
        }

        // Live collider edits: the views are walked only when some setter flagged one
        if(physics->GetShapeDirtyCount() != mSeenShapeDirtyCount)
        {
            mSeenShapeDirtyCount = physics->GetShapeDirtyCount();
            const auto collect = [this](auto view) {
                for(auto [entity, collider] : view.each())
                {
                    if(collider.ShapeDirty)
                        QueueShapeRebuild(entity);
                }
            };
            collect(mRegistry.view<BoxColliderComponent>());
            collect(mRegistry.view<SphereColliderComponent>());
            collect(mRegistry.view<CapsuleColliderComponent>());
            collect(mRegistry.view<CylinderColliderComponent>());
            collect(mRegistry.view<ConvexColliderComponent>());
            collect(mRegistry.view<MeshColliderComponent>());
        }

        // Index loop: a rebuild never queues, but stay safe if it ever does
        for(size_t i = 0; i < mShapeRebuilds.size(); i++)
        {
            const entt::entity entity = mShapeRebuilds[i];
            if(!mRegistry.valid(entity))
                continue;
            RigidbodyComponent* rb = mRegistry.try_get<RigidbodyComponent>(entity);
            if(!rb)
                continue;
            if(rb->NeedsRecreate || !rb->Active)
            {
                rb->NeedsRecreate = false;
                DestroyBody(entity);
                if(rb->Active)
                    CreateBody(entity);
            }
            else
                RebuildShape(entity);
        }
        mShapeRebuilds.clear();

        for(auto [entity, transform, cc] : mRegistry.view<TransformComponent, CharacterControllerComponent>().each())
        {
            if(!cc.Runtime.IsValid())
                continue;
            if(cc.Runtime.ShapeDirty && !physics->SetCharacterShape(cc, false))
            {
                Log<Severity::Warn>("[Physics] Character '{}': the new shape would overlap the world, kept the old one", mRegistry.get<NameComponent>(entity).Name);
                cc.Runtime.ShapeDirty = false;
            }
            if(transform.Position != cc.Runtime.SyncedPosition)
            {
                physics->SetCharacterPosition(cc.Runtime, GetWorldPose(*this, mRegistry, entity).Position);
                cc.Runtime.SyncedPosition = transform.Position;
            }
        }
    }

    //////////////////////////////////////////////////////////////////////////
    // Events
    //////////////////////////////////////////////////////////////////////////

    // A script entry by index, fetched again after every Lua call: a callback may remove the component or destroy the entity
    static ScriptEntry* FindScriptAt(entt::registry& registry, entt::entity entity, size_t index)
    {
        if(!registry.valid(entity))
            return nullptr;
        ScriptComponent* component = registry.try_get<ScriptComponent>(entity);
        return (component && index < component->Scripts.size()) ? &component->Scripts[index] : nullptr;
    }

    void Scene::DispatchPhysicsEvents()
    {
        Physics* physics = mContext.Physics_;
        const Vector<CollisionEvent>& events = physics->FlushCollisionEvents();
        const Vector<CharacterHit>& hits = physics->FlushCharacterHits();
        if(events.empty() && hits.empty() && mJointBreaks.empty())
            return;

        ScriptEngine* scriptEngine = mContext.ScriptEngine_;

        // Runs fn(instance) on every enabled script of 'self', re-fetching each entry after the previous call
        const auto forEachScript = [this](entt::entity self, auto&& fn) {
            for(size_t i = 0;; i++)
            {
                ScriptEntry* entry = FindScriptAt(mRegistry, self, i);
                if(!entry)
                    break;
                if(entry->IsEnabled)
                    fn(entry->Instance);
            }
        };

        for(const CollisionEvent& event : events)
        {
            const entt::entity a = static_cast<entt::entity>(event.EnttIDA);
            const entt::entity b = static_cast<entt::entity>(event.EnttIDB);
            const bool enter = event.Type == CollisionEventType::ENTER;
            ContactPoint contact = event.Contact; // Normal toward A
            for(int side = 0; side < 2; side++)
            {
                const entt::entity self = side == 0 ? a : b;
                const entt::entity other = side == 0 ? b : a;
                if(side == 1)
                    contact.Normal = -contact.Normal;
                if(enter && !mRegistry.valid(other))
                    continue; // Exits still arrive when the other entity was destroyed (an invalid Entity in Lua)

                const Entity otherEntity(other, this);
                forEachScript(self, [&](ScriptInstance& instance) {
                    if(event.IsTrigger)
                        enter ? scriptEngine->CallOnTriggerEnter(instance, otherEntity, contact) : scriptEngine->CallOnTriggerExit(instance, otherEntity, contact);
                    else
                        enter ? scriptEngine->CallOnCollisionEnter(instance, otherEntity, contact) : scriptEngine->CallOnCollisionExit(instance, otherEntity, contact);
                });
            }
        }

        // Both sides hear about a character's new contact: the character (normal toward it) and what it touched (normal toward that)
        for(const CharacterHit& hit : hits)
        {
            if(hit.Other == NO_PHYSICS_ENTITY)
                continue;
            const entt::entity character = static_cast<entt::entity>(hit.Character);
            const entt::entity other = static_cast<entt::entity>(hit.Other);
            if(!mRegistry.valid(character) || !mRegistry.valid(other))
                continue;

            ContactPoint contact = hit.Contact;
            forEachScript(character, [&](ScriptInstance& instance) { scriptEngine->CallOnControllerHit(instance, Entity(other, this), contact); });
            contact.Normal = -contact.Normal;
            forEachScript(other, [&](ScriptInstance& instance) { scriptEngine->CallOnControllerHit(instance, Entity(character, this), contact); });
        }

        // Swapped out first: a callback may break more joints (they arrive next frame)
        mDispatchedJointBreaks.clear();
        mDispatchedJointBreaks.swap(mJointBreaks);
        for(const JointBreakEvent& jointBreak : mDispatchedJointBreaks)
        {
            const Entity other = jointBreak.Connected.Get() != 0 ? FindEntityByUUID(jointBreak.Connected) : Entity();
            forEachScript(jointBreak.Owner, [&](ScriptInstance& instance) { scriptEngine->CallOnJointBreak(instance, jointBreak.Name, other); });
        }
    }

} // namespace Surge
