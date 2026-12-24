// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Defines.hpp"
#include "Surge/Core/Memory.hpp"
#include "Surge/Core/UUID.hpp"
#include "Surge/Core/Vector.hpp"
#include "Surge/Graphics/Camera/EditorCamera.hpp"
#include "Surge/Graphics/Camera/RuntimeCamera.hpp"
#include "Surge/Graphics/Camera/CameraTypes.hpp"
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
    struct BoneAttachmentComponent;
    struct ColliderShapeDesc;
    struct Frustum;
    struct DialogueFramingDesc;
    class CameraSpline;

    // The view a frame renders (Scene::GetRenderCamera): the primary camera with its blend and shake
    struct SceneRenderCamera
    {
        entt::entity CameraEntity = entt::null; // null: the Editor's own camera
        glm::mat4 View { 1.0f };
        glm::mat4 Projection { 1.0f };
        glm::vec2 NearFar { 0.1f, 1000.0f };
        CameraPose Pose; // Blend applied, without the shake: what a new blend starts from
        FirstPersonCamera FirstPerson;
    };

    class Scene final : public Asset
    {
    public:
        Scene(const String& name, const SceneContext& context, bool addStartupEntities = true);
        ~Scene();
        SURGE_ASSET_TYPE(AssetType::SCENE);
        static Ref<Scene> Create(const String& name, const SceneContext& context, bool addStartupEntities = true) { return Ref<Scene>::Create(name, context, addStartupEntities); }

        const String& GetName() { return mName; }
        void SetName(const String& name) { mName = name; }
        const SceneContext& GetContext() const { return mContext; } // The engine systems this scene drives

        // Empties the scene for reuse (the SceneManager's runtime scenes) and frees its memory: every entity goes like in the destructor. The registry
        // object stays (its hooks too) and clear() bumps every entity's version: a handle kept from the old scene (Lua modules survive Scene.Load)
        // stops being valid instead of naming a new entity, which a fresh registry would do. Never while it is running or updating
        void Reset();
        entt::registry& GetRegistry() { return mRegistry; }
        const entt::registry& GetRegistry() const { return mRegistry; }

        // ---- Frame update ---------------------------------------------------------------------------------------------------
        void OnRuntimeStart();
        void OnRuntimeEnd();
        void SetRunning(bool isRunning) { mIsRunning = isRunning; }
        bool IsRunning() const { return mIsRunning; }

        void SetPaused(bool paused) { mIsPaused = paused; mStepFrames = 0; }
        bool IsPaused() const { return mIsPaused; }
        void Step(Uint frames = 1) { mStepFrames = frames; }

        void Update(); // Runtime Update
        void Update(EditorCamera& camera, const std::function<void(Scene&)>& editorDraw = nullptr);
        void OnResize(float width, float height);

        // ---- Entities -------------------------------------------------------------------------------------------------------------------
        void CreateEntity(Entity& outEntity, const String& name = "New Entity");
        // 'slot': the handle whose slot to take back while it is free (a fresh version), else any (the Editor's undo puts a deleted entity back
        // where it was: root entities are listed in handle order)
        void CreateEntityWithID(Entity& outEntity, const UUID& id, const String& name = "New Entity", entt::entity slot = entt::null);
        void DestroyEntity(Entity entity);
        void DestroyEntityImmediate(Entity entity);

        Entity FindEntityByUUID(UUID id); // Hash lookup kept up to date on create/destroy, rebuilt on a miss after entities were created
        Entity GetEntityByName(const String& name);
        // Gives an entity another UUID, references to the old one are not updated (Editor: building a prefab template)
        void SetEntityID(Entity entity, UUID id);

        // ---- Cameras (SceneCamera.cpp) --------------------------------------------------------------------------------------------------
        // The camera the game renders from: the first active Primary one (the loaded scene's before a carried one), null when there is none
        Entity GetPrimaryCameraEntity();
        // The primary camera and its steady world matrix, without blend or shake (audio listener)
        Pair<RuntimeCamera*, glm::mat4> GetMainCameraObj();
        // The view the frame renders: the primary camera's pose with its blend and shake. viewportSize replaces the camera's aspect unless it
        // has FixedAspectRatio (the Editor's Game view, screen conversions). False without a camera
        bool GetRenderCamera(SceneRenderCamera& out, const glm::vec2* viewportSize = nullptr);
        // Makes 'camera' the only primary camera (Active too). blendSeconds > 0 eases from 'from' (null: the pose on screen now) into it,
        // 0 cuts
        void SetPrimaryCamera(Entity camera, float blendSeconds = 0.0f, CameraEasing easing = CameraEasing::SINE_IN_OUT, const CameraPose* from = nullptr);
        // Places 'camera' for a dialogue shot of 'speaker' talking to 'listener' and makes it primary (blendSeconds as SetPrimaryCamera).
        // fieldOfView > 0 sets the lens. The side of the line comes from the pair in UUID order: reverse shots keep the 180 degree rule
        bool FrameDialogue(Entity camera, Entity speaker, Entity listener, const DialogueFramingDesc& desc, float fieldOfView, float blendSeconds, CameraEasing easing);
        // The curve through a CameraPathComponent's children (world poses, hierarchy order). False when it has fewer than 2 points
        bool BuildCameraPath(entt::entity pathEntity, CameraSpline& out) const;

        // ---- DontDestroyOnLoad (Scene.Load keeps these trees, SceneManager) ----------------------------------------------------------
        bool HasPersistentEntities();                 // Any DontDestroyOnLoadComponent at all: false skips every check below
        bool IsPersistent(entt::entity entity) const; // In a tree whose root has an active DontDestroyOnLoadComponent

        // Scene-wide roles (primary camera, listener, environment, renderer settings, etc.): the first entity of 'view' that 'accept' takes, the loaded scene's before a carried
        // one, so a DontDestroyOnLoad camera only shows when the new scene has none
        template <typename EnTTView, typename Accept>
        entt::entity FindSceneWide(const EnTTView& view, Accept&& accept)
        {
            const bool checkCarried = HasPersistentEntities();
            entt::entity carried = entt::null;

            for(const entt::entity entity : view)
            {
                if(!accept(entity))
                    continue;
                if(!checkCarried || !IsPersistent(entity))
                    return entity;
                if(carried == entt::null)
                    carried = entity;
            }
            return carried;
        }
        // Scene.Load on a running scene: every root without an active DontDestroyOnLoadComponent goes with its tree (OnDisable/OnDestroy,
        // bodies, joints, sounds, canvases), the carried trees keep running
        void DestroyNonPersistent();
        // Entities created between these come from another scene (SceneBinary::Read in APPEND mode, AppendTo) into this running one. EndAppend
        // drops each one whose UUID a carried entity already has (a DontDestroyOnLoad tree whose scene is loaded again: the carried one is
        // that entity), then creates the new bodies, characters and joints in one batch. Their scripts start in the next UpdateScripts
        void BeginAppend();
        void EndAppend();

        // ---- Hierarchy and transforms ---------------------------------------------------------------------------------------------------
        // Appends 'entity' as the last child of 'newParent' (null: root level) and marks its transform dirty. Refused (warning) under its own descendant
        void SetParent(Entity entity, Entity newParent);
        // World matrix from the local transforms up the parent chain, without touching their caches (valid before UpdateTransforms ran).
        // Defined in ScenePhysics.cpp
        glm::mat4 GetWorldMatrix(entt::entity entity) const;
        glm::vec3 GetWorldPosition(entt::entity entity) const; // Roots read their transform, children walk the parent chain
        // What the entity's local transform is relative to: its parent's world matrix, at the bone it is held to with a BoneAttachmentComponent
        // (this frame's pose from UpdateAnimation on, the last one before). Identity for roots
        glm::mat4 GetParentWorldMatrix(entt::entity entity) const;

        // ---- Copies and prefabs (SceneCopy.cpp) -----------------------------------------------------------------------------------------
        void CopyTo(Scene* other);   // Replaces other's entities with copies of these, UUIDs kept
        void AppendTo(Scene* other); // The same without clearing 'other' (Scene.Load of the Editor's open scene into the running one)
        // A copy of the prefab under 'parent' (root level when null), position/rotation (degrees) replace the root's when given. In a running scene
        // the copy's bodies start at the final pose and its scripts start right away: OnCreate + OnEnable ran when this returns
        Entity Instantiate(const Prefab& prefab, Entity parent, const glm::vec3* position = nullptr, const glm::vec3* rotation = nullptr);
        // Copies 'root' and its descendants (from any scene, this one included) under 'parent' with new UUIDs. Entity references inside the tree
        // follow the copy, prefab instance links stay intact. A running scene starts its bodies and scripts like Instantiate
        Entity CopyEntityTree(Entity root, Entity parent);
        Entity DuplicateEntity(Entity entity); // Children included, appended to the same parent, "Name (1)"

        // ---- ScenePhysics.cpp -------------------------------------------------------------------------------------------------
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
        // ---- Scene.cpp ------------------------------------------------------------------------------------------------------------------
        void AddStartupEntities();
        void ProcessPendingEntityDestructions();
        void RebuildEntityMap();
        void UpdateTransforms();
        void PropagateTransform(entt::entity entity, const glm::mat4& parentWorld, bool parentDirty, bool hasAttachments);
        // Model space matrix of the bone of 'parent' the entity is held to, without its scale. False: not held to one
        bool GetBoneMatrix(entt::entity entity, entt::entity parent, glm::mat4& outBone) const;
        bool IsHeldToBone(entt::entity entity) const; // Itself or through a parent
        void OnBoneAttachmentDestroyed(entt::registry& registry, entt::entity entity);
        float UpdateSimulation(); // Audio, physics sync and scripts, honors the pause/step state. Returns the time it advanced (particles)
        void OnEntityIDCreated(entt::registry& registry, entt::entity entity);
        void OnEntityIDDestroyed(entt::registry& registry, entt::entity entity);

        // ---- SceneScripts.cpp -------------------------------------------------------------------------------------------------
        void LoadScriptAssets(); // Reloads every script and canvas script asset (runtime start)
        void UpdateScripts();
        void DispatchAnimationEvents(); // OnAnimationEvent of the last UpdateAnimation's events
        void FixedUpdateScripts(float fixedDeltaTime); // Physics fixed step callback while running
        void StartScripts(Entity root);                // Instantiates the tree's new scripts, then OnCreate + OnEnable (running scene)
        void ReleaseScripts();                         // OnDisable + OnDestroy of every script and canvas (runtime end, before physics/audio go)
        void OnScriptDestroyed(entt::registry& registry, entt::entity entity);
        void OnUICanvasDestroyed(entt::registry& registry, entt::entity entity);

        // ---- SceneRendering.cpp ---------------------------------------------------------------------------------------------
        // animate = false: UpdateAnimation ran already this frame
        void UpdateRendering(const SceneRenderCamera& camera, float scaledDeltaTime, bool cull, const std::function<void(Scene&)>* editorDraw = nullptr, bool animate = true);
        // Simulates every ParticleSystemComponent, submits the visible ones (right after Renderer::BeginFrame). frustum = null: no culling
        void UpdateParticles(float deltaTime, const Frustum* frustum, bool submit);
        // Advances + evaluates every AnimatorComponent, the mesh loop submits their poses, then moves what is held to their bones: before
        // anything reads those world matrices (particles, cloth, submissions). frustum = null: no culling
        void UpdateAnimation(float deltaTime, const Frustum* frustum);
        void UpdateBoneAttachments();

        // ---- SceneCloth.cpp -------------------------------------------------------------------------------------------------------------
        // Creates, rebuilds and drops every ClothComponent's cloth, hands it this frame's pose and builds what is drawn. After UpdateAnimation.
        // frustum = null: no culling, otherwise cloth out of view for a moment freezes
        void UpdateCloth(float deltaTime, const Frustum* frustum);
        void ReleaseCloth(); // Every cloth (StopPhysics)
        void OnClothDestroyed(entt::registry& registry, entt::entity entity);

        // ---- SceneCamera.cpp -------------------------------------------------------------------------------------------------------------
        // Zones, follow rigs, dollies, then blends and shakes (running scenes, after the scripts: targets moved, a Shake/Blend called this
        // frame shows this frame; before the audio: the listener hears from the moved camera)
        void UpdateCameras(float deltaTime);
        void UpdateCameraZones();
        void UpdateFollowRigs(float deltaTime);
        void UpdateDollies(float deltaTime);

        // ---- SceneAudio.cpp -----------------------------------------------------------------------------------------------------
        void UpdateAudio();  // Listener + every AudioSourceComponent's sound (after the scripts)
        void ReleaseAudio(); // Every source's sound (runtime end)
        void OnAudioSourceDestroyed(entt::registry& registry, entt::entity entity);

        // ---- SceneCopy.cpp -----------------------------------------------------------------------------------------------------
        Entity CopyTree(Entity sourceRoot, Entity parent, const Prefab* prefab); // prefab: sourceRoot is its template scenes root

        // ---- ScenePhysics.cpp -------------------------------------------------------------------------------------------------
        void StartPhysics(); // Bodies, characters and joints of every component, hooks, step callbacks
        void StopPhysics();  // Releases all of them (idempotent)
        void PhysicsPreStep(float fixedDeltaTime);  // Kinematic targets, characters, interpolation snapshot
        void PhysicsPostStep(float fixedDeltaTime); // Overloaded joints break
        void UpdatePhysics();         // Bodies/characters -> transforms (before the scripts)
        void PushPhysicsChanges();    // Transforms and edited components -> bodies (after the scripts)
        void DispatchPhysicsEvents(); // OnCollision*/OnTrigger*, OnControllerHit, OnJointBreak
        void SetTransformFromWorld(entt::entity entity, const glm::vec3& worldPosition, const glm::quat* worldRotation);
        // Bodies
        bool CreateBody(entt::entity entity, bool createJoints = true); // false: the caller creates the batch's joints in one pass
        void DestroyBody(entt::entity entity); // Its joints too (recreated with the body)
        void RecreateBody(entt::entity entity);
        void RebuildShape(entt::entity entity);
        void QueueShapeRebuild(entt::entity entity);
        void FlushDeferredBodies();
        // Characters and joints
        bool CreateCharacter(entt::entity entity);
        bool CreateJoint(entt::entity owner, JointEntry& joint);
        void CreateJoints(entt::entity entity); // Its own + others' joints waiting for its body
        void CreateJointsOfBatch(const Vector<entt::entity>& created); // CreateJoints of many bodies in one pass
        void DestroyJointsOfBody(Uint bodyID);
        // Registry hooks (connected by StartPhysics)
        void OnColliderAdded(entt::registry& registry, entt::entity entity);
        void OnColliderRemoved(entt::registry& registry, entt::entity entity);
        void OnRigidbodyDestroyed(entt::registry& registry, entt::entity entity);
        void OnCharacterAdded(entt::registry& registry, entt::entity entity);
        void OnCharacterDestroyed(entt::registry& registry, entt::entity entity);
        void OnJointComponentDestroyed(entt::registry& registry, entt::entity entity);
        void OnScriptAddedToBody(entt::registry& registry, entt::entity entity); // Turns on its body's contact reporting

    private:
        String mName;
        SceneContext mContext;
        bool mIsRunning = false;
        bool mIsPaused = false;
        Uint mStepFrames = 0;
        entt::registry mRegistry;

        // Entities
        Vector<entt::entity> mDestroyScratch; // ProcessPendingEntityDestructions() snapshot of the tagged entities, reused every frame
        std::unordered_map<UUID, entt::entity> mEntityMap; // FindEntityByUUID: kept by the IDComponent hooks, hits are checked against the IDComponent
        bool mEntityMapDirty = true; // An entity was created since the last rebuild (its ID may have been rewritten in place): a miss rebuilds
        Vector<std::pair<uint64_t, entt::entity>> mAppendExisting; // BeginAppend(): (UUID, handle) of the entities already there, sorted by UUID
        bool mAppending = false;

        // Scripts (SceneScripts.cpp)
        Vector<entt::entity> mScriptEntities;      // UpdateScripts() scratch, reused every frame
        Vector<entt::entity> mFixedScriptEntities; // FixedUpdateScripts() scratch
        Vector<std::pair<entt::entity, Uint>> mCreatedScripts; // (entity, script index) instantiated this frame

        // Animation
        struct AnimationEventCall
        {
            entt::entity Owner; // The animator's entity
            String Name;
            String Clip;
        };
        Vector<AnimationEventCall> mAnimationEvents; // UpdateAnimation() runs while rendering, scripts hear of them in the next UpdateScripts()
        Vector<AnimationEventCall> mDispatchedAnimationEvents;

        // Physics (ScenePhysics.cpp)
        struct JointBreakEvent
        {
            entt::entity Owner;
            String Name;
            UUID Connected;
        };
        // (Rid) While a tree is copied aka Prefab instantiated: Physibodies are created once its transforms are final
        bool mDeferBodies = false;
        Vector<entt::entity> mDeferredBodies;
        bool mPhysicsRunning = false;
        Uint mSeenShapeDirtyCount = 0;               // Physics::GetShapeDirtyCount() at the last collider walk
        Vector<entt::entity> mShapeRebuilds;         // Bodies whose shape changes in the next push pass
        Vector<entt::entity> mPhysicsScratch;        // StartPhysics() snapshot
        Vector<uint64_t> mJointBatchIDs;             // CreateJointsOfBatch() scratch: the batch's UUIDs, sorted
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
