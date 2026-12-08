// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Defines.hpp"
#include "Surge/Core/Memory.hpp"
#include "Surge/Core/UUID.hpp"
#include "Surge/Core/Vector.hpp"
#include "Surge/Graphics/Camera/EditorCamera.hpp"
#include "Surge/Graphics/Camera/RuntimeCamera.hpp"
#include "Surge/Asset/Asset.hpp"
#include "Surge/ECS/SceneContext.hpp"

#include <entt.hpp>
#include <glm/ext/quaternion_float.hpp>
#include <functional>
#include <unordered_map>

namespace Surge
{
    class Scene;
    class Entity;
    class Prefab;
    struct IDComponent;
    struct TransformComponent;
    struct ScriptComponent;
    struct UICanvasComponent;
    struct JointEntry;
    struct ColliderShapeDesc;
    struct Frustum;

    class Scene final : public Asset
    {
    public:
        // addStartupEntities: a new scene's camera, cube, floor, light and environment (prefab templates start empty)
        Scene(const String& name, const SceneContext& context, bool addStartupEntities = true);
        ~Scene();
        SURGE_ASSET_TYPE(AssetType::SCENE);
        static Ref<Scene> Create(const String& name, const SceneContext& context, bool addStartupEntities = true) { return Ref<Scene>::Create(name, context, addStartupEntities); }

        const String& GetName() { return mName; }
        const SceneContext& GetContext() const { return mContext; } // The engine systems this scene drives
        void OnRuntimeStart();
        void Update(); // Runtime Update
        // EditorView Update, editorDraw runs after the scene was submitted and before the frame ends (editor-only debug geometry)
        void Update(EditorCamera& camera, const std::function<void(Scene&)>& editorDraw = nullptr);
        void OnRuntimeEnd();

        void CopyTo(Scene* other);
        Entity FindEntityByUUID(UUID id); // Hash lookup, rebuilt lazily after entities were created/destroyed

        // Prefabs
        // A copy of the prefab under 'parent' (root level when null), position/rotation (degrees) replace the root's when given. In a running scene
        // the copy's bodies start at the final pose and its scripts start right away: OnCreate + OnEnable ran when this returns
        Entity Instantiate(const Prefab& prefab, Entity parent, const glm::vec3* position = nullptr, const glm::vec3* rotation = nullptr);
        // Copies 'root' and its descendants (from any scene, this one included) under 'parent' with new UUIDs. Entity references inside the tree
        // follow the copy, prefab instance links stay intact. A running scene starts its bodies and scripts like Instantiate
        Entity CopyEntityTree(Entity root, Entity parent);
        // Gives an entity another UUID, references to the old one are not updated (Editor: building a prefab template)
        void SetEntityID(Entity entity, UUID id);

        // Entity manipulation
        void CreateEntity(Entity& outEntity, const String& name = "New Entity");
        void CreateEntityWithID(Entity& outEntity, const UUID& id, const String& name = "New Entity");
        void DestroyEntity(Entity entity);
        void DestroyEntityImmediate(Entity entity);
        void SetParent(Entity entity, Entity newParent);
        Entity DuplicateEntity(Entity entity); // Children included, appended to the same parent, "Name (1)"

        void OnResize(float width, float height);

        void SetRunning(bool isRunning) { mIsRunning = isRunning; }
        bool IsRunning() const { return mIsRunning; }

        // A paused scene keeps rendering but skips audio/physics sync/scripts, Step() simulates that many frames while paused (Editor)
        void SetPaused(bool paused) { mIsPaused = paused; mStepFrames = 0; }
        bool IsPaused() const { return mIsPaused; }
        void Step(Uint frames = 1) { mStepFrames = frames; }

        Entity GetEntityByName(const String& name);

        entt::registry& GetRegistry() { return mRegistry; }
        const entt::registry& GetRegistry() const { return mRegistry; }

        Pair<RuntimeCamera*, glm::mat4> GetMainCameraEntity(); // Camera - CameraTransform(view = glm::inverse(CameraTransform))

        // Physics (ScenePhysics.cpp)
        // World matrix from the local transforms up the parent chain, without touching their caches (valid before UpdateTransforms ran)
        glm::mat4 GetWorldMatrix(entt::entity entity) const;
        glm::vec3 GetWorldPosition(entt::entity entity) const; // Roots read their transform, children walk the parent chain
        // The entity's active colliders as shape descriptions (outDescs: room for MAX_COLLIDERS_PER_BODY), clearDirty resets their ShapeDirty flags
        Uint BuildColliderDescs(entt::entity entity, ColliderShapeDesc* outDescs, bool clearDirty = false);
        // Running scene: moves the body (and the transform) there now, no interpolation from the old place. False without a body
        bool TeleportBody(entt::entity entity, const glm::vec3& worldPosition, const glm::quat* worldRotation);
        // Kinematic bodies: reaches the pose in the next fixed step pushing what is in the way (null keeps that part). False if not kinematic
        bool MoveKinematicBody(entt::entity entity, const glm::vec3* worldPosition, const glm::quat* worldRotation);
        bool TeleportCharacter(entt::entity entity, const glm::vec3& worldPosition);
        // Destroys the joint for this session and queues OnJointBreak (next frame's event dispatch)
        void BreakJoint(entt::entity entity, size_t index);

    private:
        void CreateEntityEmpty(Entity& outEntity, const String& name); // Without TransformComponent

        void UpdateTransforms();
        float UpdateSimulation(); // Audio, physics sync and scripts, honors the pause/step state. Returns the time it advanced (particles)
        void UpdateScripts();
        void FixedUpdateScripts(float fixedDeltaTime); // Physics fixed step callback while running
        void DispatchPhysicsEvents();                  // OnCollision*/OnTrigger*, OnControllerHit, OnJointBreak
        void UpdatePhysics();                          // Bodies/characters -> transforms (before the scripts)
        void PushPhysicsChanges();                     // Transforms and edited components -> bodies (after the scripts)
        // Audio (SceneAudio.cpp)
        void UpdateAudio();  // Listener + every AudioSourceComponent's sound (after the scripts)
        void ReleaseAudio(); // Every source's sound (runtime end)
        void UpdateRendering(const glm::mat4& viewMatrix, const glm::mat4& projectionMatrix, const glm::vec2& cameraNearFar, float scaledDeltaTime,
                             bool cull, const std::function<void(Scene&)>* editorDraw = nullptr);
        // Simulates every ParticleSystemComponent, submits the visible ones (right after Renderer::BeginFrame). frustum = null: no culling
        void UpdateParticles(float deltaTime, const Frustum* frustum, bool submit);
        // Advances + evaluates every AnimatorComponent, the mesh loop submits their poses. frustum = null: no culling
        void UpdateAnimation(float deltaTime, const Frustum* frustum);
        void ProcessPendingEntityDestructions();

        Entity CopyTree(Entity sourceRoot, Entity parent, const Prefab* prefab); // prefab: sourceRoot is its template root, the copy becomes an instance
        void FlushDeferredBodies();

        // Physics (ScenePhysics.cpp)
        void StartPhysics(); // Bodies, characters and joints of every component, hooks, step callbacks
        void StopPhysics();  // Releases all of them (idempotent)
        void PhysicsPreStep(float fixedDeltaTime);  // Kinematic targets, characters, interpolation snapshot
        void PhysicsPostStep(float fixedDeltaTime); // Overloaded joints break
        bool CreateBody(entt::entity entity);
        void DestroyBody(entt::entity entity); // Its joints too (recreated with the body)
        void RebuildShape(entt::entity entity);
        void RecreateBody(entt::entity entity);
        void QueueShapeRebuild(entt::entity entity);
        bool CreateCharacter(entt::entity entity);
        bool CreateJoint(entt::entity owner, JointEntry& joint);
        void CreateJoints(entt::entity entity); // Its own + others' joints waiting for its body
        void DestroyJointsOfBody(Uint bodyID);
        void SetTransformFromWorld(entt::entity entity, const glm::vec3& worldPosition, const glm::quat* worldRotation);
        void StartScripts(Entity root); // Instantiates the tree's new scripts, then OnCreate + OnEnable (running scene)
        void RebuildEntityMap();

    private:
        void AddStartupEntities();
        void OnEntityIDChanged(entt::registry& registry, entt::entity entity);
        void OnColliderAdded(entt::registry& registry, entt::entity entity);
        void OnColliderRemoved(entt::registry& registry, entt::entity entity);
        void OnRigidbodyDestroyed(entt::registry& registry, entt::entity entity);
        void OnCharacterAdded(entt::registry& registry, entt::entity entity);
        void OnCharacterDestroyed(entt::registry& registry, entt::entity entity);
        void OnJointComponentDestroyed(entt::registry& registry, entt::entity entity);
        void OnScriptDestroyed(entt::registry& registry, entt::entity entity);
        void OnUICanvasDestroyed(entt::registry& registry, entt::entity entity);
        void OnAudioSourceDestroyed(entt::registry& registry, entt::entity entity);

    private:
        String mName;
        SceneContext mContext;
        bool mIsRunning = false;
        bool mIsPaused = false;
        Uint mStepFrames = 0;
        entt::registry mRegistry;
        Vector<entt::entity> mEntitiesToDestroy;
        Vector<entt::entity> mScriptEntities;      // UpdateScripts() scratch, reused every frame
        Vector<entt::entity> mFixedScriptEntities; // FixedUpdateScripts() scratch
        Vector<std::pair<entt::entity, Uint>> mCreatedScripts; // (entity, script index) instantiated this frame

        std::unordered_map<UUID, entt::entity> mEntityMap; // FindEntityByUUID, valid while !mEntityMapDirty (hits are checked against the IDComponent)
        bool mEntityMapDirty = true;

        // (Rid) While a tree is copied aka Prefab instantiated: Physibodies are created once its transforms are final
        bool mDeferBodies = false;
        Vector<entt::entity> mDeferredBodies;

        // Physics (ScenePhysics.cpp)
        struct JointBreakEvent
        {
            entt::entity Owner;
            String Name;
            UUID Connected;
        };
        bool mPhysicsRunning = false;
        Uint mSeenShapeDirtyCount = 0;               // Physics::GetShapeDirtyCount() at the last collider walk
        Vector<entt::entity> mShapeRebuilds;         // Bodies whose shape changes in the next push pass
        Vector<entt::entity> mPhysicsScratch;        // StartPhysics() snapshot
        Vector<JointBreakEvent> mJointBreaks;        // Waiting for the next event dispatch
        Vector<JointBreakEvent> mDispatchedJointBreaks;
    };

    //
    // Entity
    //

    class Entity
    {
    public:
        Entity() = default;
        Entity(const entt::entity& handle, Scene* scene)
            : mEnttHandle(handle), mScene(scene) {}

        template <typename T>
        const T* TryGetComponent() const
        {
            const auto* component = mScene->GetRegistry().try_get<T>(mEnttHandle);
            return component;
        }

        template <typename T>
        const T& GetComponent() const
        {
            T& component = mScene->GetRegistry().get<T>(mEnttHandle);
            return component;
        }

        template <typename T>
        T& GetComponent()
        {
             T& component = mScene->GetRegistry().get<T>(mEnttHandle);
            return component;
        }

        template <typename T, typename... Args>
        T& AddComponent(Args&&... args)
        {
            T& component = mScene->GetRegistry().emplace<T>(mEnttHandle, std::forward<Args>(args)...);
            return component;
        }

        template <typename T>
        void RemoveComponent()
        {
            mScene->GetRegistry().remove<T>(mEnttHandle);
        }

        template <typename T>
        bool HasComponent() const
        {
            return mScene->GetRegistry().any_of<T>(mEnttHandle);
        }

        entt::entity Raw() const
        {
            return mEnttHandle;
        }

        Scene* GetScene() const
        {
            return mScene;
        }

        operator bool() const
        {
            return mEnttHandle != entt::null && mScene != nullptr && mScene->GetRegistry().valid(mEnttHandle);
        }
        operator entt::entity() const { return mEnttHandle; }
        bool operator==(const Entity& other) const { return mEnttHandle == other.mEnttHandle && mScene == other.mScene; }
        bool operator!=(const Entity& other) const { return !(*this == other); }

    private:
        entt::entity mEnttHandle = entt::null;
        Scene* mScene = nullptr;
    };

} // namespace Surge
