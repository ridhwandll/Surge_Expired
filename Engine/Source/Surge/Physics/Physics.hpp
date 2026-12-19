// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Physics/RigidbodyID.hpp"
#include "Surge/Physics/PhysicsSettings.hpp"
#include "Surge/Physics/PhysicsRuntime.hpp"
#include "Surge/Physics/ContactListener.hpp"
#include "Surge/Core/Memory.hpp"
#include "SurgeMath/AABB.hpp"

#include <Jolt/Jolt.h>
#include <Jolt/Physics/Collision/Shape/Shape.h>
#include <glm/ext/vector_float3.hpp>
#include <glm/ext/quaternion_float.hpp>
#include <glm/ext/matrix_float4x4.hpp>

#include <functional>
#include <span>

namespace JPH
{
    class Body;
    class PhysicsSystem;
    class JobSystemThreadPool;
    class TempAllocatorImpl;
    class DebugRenderer;
    class CharacterVsCharacterCollisionSimple;
}

namespace Surge
{
    class Mesh;
    class CharacterHitListener;
    class JointGroupFilter;
    class ClothContactListener;
    struct SkinMatrix;
    struct ClothShape;
    struct ClothShapeDesc;
    struct ClothRuntime;
    struct ClothInstance;
    struct ClothComponent;
    struct RigidbodyComponent;
    struct CharacterControllerComponent;
    struct JointEntry;

    enum class ColliderShapeType : uint8_t
    {
        BOX,
        SPHERE,
        CAPSULE,
        CYLINDER,
        CONVEX,
        MESH
    };

    // One collider of a body, plain data built by Scene from the collider components
    struct ColliderShapeDesc
    {
        ColliderShapeType Type = ColliderShapeType::BOX;
        glm::vec3 Size = glm::vec3(0.5f);     // BOX: half extents, SPHERE: x = radius, CAPSULE/CYLINDER: x = radius, y = total height
        glm::vec3 Offset = glm::vec3(0.0f);
        glm::vec3 Rotation = glm::vec3(0.0f); // Degrees
        const Mesh* MeshSource = nullptr;     // CONVEX/MESH, null falls back to a box
    };
    inline constexpr Uint MAX_COLLIDERS_PER_BODY = 6; // One of each collider component

    struct RaycastHit
    {
        uint64_t EnttID = NO_PHYSICS_ENTITY; // Body user data: the entt handle of the hit entity
        glm::vec3 Point { 0.0f };
        glm::vec3 Normal { 0.0f, 1.0f, 0.0f };
        float Distance = 0.0f;
    };

    struct QueryFilter
    {
        Uint LayerMask = 0xFFFFFFFF;               // Bit n: user layer n
        RigidBodyID Ignore = INVALID_RIGIDBODY_ID; // A body skipped by the query (a character's inner body included)
        bool IncludeSensors = true;
    };

    // A character touched a body or another character (once per new contact)
    struct CharacterHit
    {
        uint64_t Character = NO_PHYSICS_ENTITY; // entt handle of the character's entity
        uint64_t Other = NO_PHYSICS_ENTITY;     // What it touched
        ContactPoint Contact;                   // Normal points toward the character
    };

    // Running totals since Initialize, Diagnostics turns them into per frame numbers
    struct PhysicsStats
    {
        uint64_t Steps = 0;       // Fixed steps simulated
        double StepSeconds = 0.0; // Inside the steps (characters, snapshots, Jolt, joint checks) while step timing is on, without the scripts' OnFixedUpdate
        uint64_t Queries = 0;     // Raycasts, shape casts and overlaps
    };

    struct ClothStats
    {
        Uint Count = 0;
        Uint Vertices = 0; // Simulated, against PhysicsSettings::GetMaxClothVertices
        Uint Active = 0;   // The rest is asleep or frozen
        Uint Frozen = 0;   // Off-screen
    };

    // Run by every fixed step. FixedUpdate first (scripts, not timed: ScriptEngine times them), then PreStep, Jolt's step and PostStep
    struct PhysicsStepCallbacks
    {
        std::function<void(float)> FixedUpdate;
        std::function<void(float)> PreStep;
        std::function<void(float)> PostStep;
    };

    // Jolt wrapper: takes plain data (body IDs, shape descriptions, poses), the ECS side lives in Scene (ScenePhysics.cpp).
    // Main thread only. Reads go through Jolt's no-lock interface: nothing touches bodies while PhysicsSystem::Update runs
    class Physics
    {
    public:
        Physics();  // Defined where every member's type is complete (Physics.cpp)
        ~Physics();

        void Initialize();
        String GetInitSummary() const; // Core's "[Name] Initialized" log line
        // Runs the fixed steps the frame owes. A frame catches up at most MAX_CATCH_UP_SECONDS of real time (Physics.cpp), the rest is dropped
        void Update(float realDeltaTime, float timeScale);
        void Shutdown();

        void OptimizeBroadPhase();

        // Gravity applies now, the collision matrix to the next broad phase pairs, the fixed rate to the next step, MaxBodies once no body/character exists
        void ApplySettings(const PhysicsSettings& settings);
        const PhysicsSettings& GetSettings() const { return mSettings; }
        float GetFixedTimestep() const { return mFixedTimestep; }
        glm::vec3 GetGravity() const;
        void SetGravity(const glm::vec3& gravity); // Runtime only: the project keeps its value

        // Shapes. One collider: its shape placed by its offset/rotation, two or more: a compound. Sizes and offsets are scaled by 'scale'
        JPH::ShapeRefC CreateShape(std::span<const ColliderShapeDesc> colliders, const glm::vec3& scale, Uint debugID);
        // Drops the shared convex/mesh collider and cloth shapes (what uses them keeps them alive). Called when the runtime scene ends
        void ClearShapeCache();
        // Live collider edits flag their component and bump this counter: Scene walks the collider views only when it moved
        void MarkShapesDirty() { mShapeDirtyCount++; }
        Uint GetShapeDirtyCount() const { return mShapeDirtyCount; }

        // Bodies
        RigidBodyID CreateBody(const JPH::Shape* shape, const RigidbodyComponent& rb, const glm::vec3& position, const glm::quat& rotation, uint64_t userData);
        void DestroyBody(RigidBodyID rbID);
        void SetBodyShape(RigidBodyID rbID, const JPH::Shape* shape, const RigidbodyComponent& rb); // Keeps the body (ID, velocity, joints)
        // Every setting of the component on the live body. False when a static body has to become dynamic/kinematic: Jolt can't, recreate it
        bool ApplyBodySettings(RigidBodyID rbID, const RigidbodyComponent& rb);
        void SetLayer(RigidBodyID rbID, int layer); // Keeps the body's static/moving broad phase layer

        void SetBodyPose(RigidBodyID rbID, const glm::vec3& position, const glm::quat& rotation); // Teleport, wakes the body
        void MoveKinematic(RigidBodyID rbID, const glm::vec3& position, const glm::quat& rotation, float deltaTime);
        void StopBody(RigidBodyID rbID); // Zero linear and angular velocity
        void GetBodyPose(RigidBodyID rbID, glm::vec3& outPosition, glm::quat& outRotation) const;
        bool IsBodyActive(RigidBodyID rbID) const;
        void Sleep(RigidBodyID rbID);
        void WakeUp(RigidBodyID rbID);
        bool IsInvalid(RigidBodyID rbID) const { return rbID == INVALID_RIGIDBODY_ID; }
        uint64_t GetBodyUserData(RigidBodyID rbID) const; // The entt handle of its entity

        // Collision/trigger events are only produced for pairs where one body reports (Scene: bodies of entities with scripts). Off for new bodies
        void SetContactReporting(RigidBodyID rbID, bool report) { mContactListener.SetReportsContacts(rbID, report); }

        void AddForce(RigidBodyID rbID, const glm::vec3& force);
        void AddForceAtPosition(RigidBodyID rbID, const glm::vec3& force, const glm::vec3& point);
        void AddImpulse(RigidBodyID rbID, const glm::vec3& impulse);
        void AddImpulseAtPosition(RigidBodyID rbID, const glm::vec3& impulse, const glm::vec3& point);
        void SetLinearVelocity(RigidBodyID rbID, const glm::vec3& velocity);
        glm::vec3 GetLinearVelocity(RigidBodyID rbID) const;
        glm::vec3 GetPointVelocity(RigidBodyID rbID, const glm::vec3& point) const;

        void AddTorque(RigidBodyID rbID, const glm::vec3& torque);
        void AddAngularImpulse(RigidBodyID rbID, const glm::vec3& impulse);
        void SetAngularVelocity(RigidBodyID rbID, const glm::vec3& velocity);
        glm::vec3 GetAngularVelocity(RigidBodyID rbID) const;

        // Queries. direction does not need to be normalized. Shapes are SPHERE/BOX/CAPSULE descriptions (Offset/Rotation unused: 'rotation' places them)
        bool Raycast(const glm::vec3& origin, const glm::vec3& direction, float maxDistance, RaycastHit& outHit, const QueryFilter& filter = {}) const;
        // Every body along the ray (closest hit per body), sorted by distance. Appends to outHits, returns how many
        Uint RaycastAll(const glm::vec3& origin, const glm::vec3& direction, float maxDistance, Vector<RaycastHit>& outHits, const QueryFilter& filter = {}) const;
        bool ShapeCast(const ColliderShapeDesc& shape, const glm::vec3& origin, const glm::quat& rotation, const glm::vec3& direction, float maxDistance,
                       RaycastHit& outHit, const QueryFilter& filter = {}) const;
        // Entities (body user data) overlapping the shape, each once. Appends to outEntities, returns how many
        Uint Overlap(const ColliderShapeDesc& shape, const glm::vec3& center, const glm::quat& rotation, Vector<uint64_t>& outEntities, const QueryFilter& filter = {}) const;

        // Characters (CharacterVirtual): the runtime lives in the component, position = the entity's origin (cc.Center offsets the capsule)
        bool CreateCharacter(CharacterControllerComponent& cc, const glm::vec3& position, uint64_t userData);
        void DestroyCharacter(CharacterRuntime& runtime);
        void StepCharacter(CharacterControllerComponent& cc, float deltaTime); // Velocity from Move/Jump/gravity/ground, then ExtendedUpdate
        bool SetCharacterShape(CharacterControllerComponent& cc, bool allowOverlap); // After Radius/Height/Center changed. False: it would overlap
        void ApplyCharacterSettings(CharacterControllerComponent& cc);         // Slope, mass, strength, layer on the live character
        void SetCharacterPosition(CharacterRuntime& runtime, const glm::vec3& position);
        glm::vec3 GetCharacterPosition(const CharacterRuntime& runtime) const;
        glm::vec3 GetCharacterVelocity(const CharacterRuntime& runtime) const;
        RigidBodyID GetCharacterInnerBody(const CharacterRuntime& runtime) const;
        uint64_t GetCharacterUserData(const CharacterRuntime& runtime) const; // The entt handle of its entity
        float GetJumpSpeed(float height, float gravityScale) const; // Vertical speed reaching 'height' under the current gravity
        Uint GetCharacterCount() const { return mCharacterCount; }

        // Joints: anchors and axis in world space (from both bodies' poses), b invalid = fixed to the world
        bool CreateJoint(JointEntry& joint, RigidBodyID a, RigidBodyID b, const glm::vec3& worldAnchorA, const glm::vec3& worldAnchorB, const glm::vec3& worldAxis);
        void DestroyJoint(JointRuntime& runtime);
        void ApplyJointSettings(const JointEntry& joint); // Enabled, limits, spring and motor on the live constraint
        bool IsJointOverloaded(const JointEntry& joint, float deltaTime) const; // Force/torque of the last step above BreakForce/BreakTorque
        float GetJointValue(const JointEntry& joint) const; // HINGE angle (degrees), SLIDER position, DISTANCE length (m), 0 otherwise
        Uint GetJointCount() const { return mJointCount; }
        Uint GetBodyJointCount(RigidBodyID rbID) const; // Live joints holding this body: 0 lets Scene skip the joint search when it goes

        // Cloth (Cloth.cpp): the live state is the component's Runtime. world = the entity's matrix, palette = the skinned pose (empty for a rigid mesh)
        // Every frame: creates or rebuilds it when needed, applies its settings and tells the next steps where its mesh went. False: not simulated
        bool UpdateCloth(ClothComponent& cloth, const Mesh& mesh, const glm::mat4& world, std::span<const SkinMatrix> palette, uint64_t owner, const String& name);
        void DestroyCloth(ClothRuntime& runtime);
        void ResetCloth(ClothInstance& cloth);  // Back onto its mesh, at rest (attached again)
        void DetachCloth(ClothInstance& cloth); // Lets go of every pin
        void AddClothImpulse(ClothInstance& cloth, const glm::vec3& point, float radius, const glm::vec3& impulse); // World space, fades out toward 'radius'
        bool IsClothSleeping(const ClothInstance& cloth) const;
        void SetClothFrozen(ClothInstance& cloth, bool frozen); // Off-screen: leaves the physics world, continues in the same shape
        AABB GetClothCullBounds(const ClothInstance& cloth) const; // Conservative, without building the vertices. Valid once drawn
        void BuildClothVertices(ClothInstance& cloth);             // The frame's Vertices and Bounds, kept while the cloth rests
        void GetClothPositions(const ClothInstance& cloth, Vector<glm::vec3>& outPositions) const; // Simulated vertices as drawn (Editor gizmos)
        ClothStats GetClothStats() const;
        Uint GetClothCount() const { return static_cast<Uint>(mCloths.size()); }

        // One owner at a time, Clear only removes the callbacks when they still belong to that owner
        void SetStepCallbacks(const void* owner, PhysicsStepCallbacks callbacks) { mStepOwner = owner; mStepCallbacks = std::move(callbacks); }
        void ClearStepCallbacks(const void* owner)
        {
            if(mStepOwner == owner)
            {
                mStepOwner = nullptr;
                mStepCallbacks = {};
            }
        }

        // Events of the steps since the last call (main thread). The returned list stays valid until the next call
        const Vector<CollisionEvent>& FlushCollisionEvents();
        const Vector<CharacterHit>& FlushCharacterHits();
        void ResetEvents(); // A new play session starts: pending events and open contacts of the previous one are dropped

        float GetInterpolationAlpha() const { return mInterpolationAlpha; }
        void GetDebugStats(int& outActiveBodies, int& outTotalBodies);
        const PhysicsStats& GetStats() const { return mStats; }
        void SetStepTiming(bool enabled) { mStepTiming = enabled; } // Diagnostics, only while it measures
        Uint GetShapeCacheSize() const { return static_cast<Uint>(mMeshShapes.size()); }
        Uint GetMaxBodies() const { return static_cast<Uint>(mSystemMaxBodies); } // Slots of the live world (MaxBodies applies once it is empty)

        // Paused: Update() no longer simulates, RequestStep() runs exactly one fixed tick on the next Update() (Editor pause/step)
        void SetPaused(bool paused) { mPaused = paused; mStepRequested = false; }
        bool IsPaused() const { return mPaused; }
        void RequestStep() { mStepRequested = true; }

        JPH::DebugRenderer* GetDebugRenderer(); // Created on first use (Editor gizmos): the Player never builds Jolt's debug geometry
    private:
        enum class MeshShapeType : uint8_t
        {
            CONVEX_HULL,
            TRIANGLE_MESH
        };

        // Convex hulls and triangle meshes are built once per mesh (at its origin, unscaled) and shared by every collider using it:
        // each collider wraps the shared shape in its own offset/rotation and scale
        struct CachedMeshShapes
        {
            const Mesh* Source = nullptr; // A reloaded mesh (Editor re-cook) is a new object: its shapes are rebuilt
            JPH::ShapeRefC ConvexHull;
            JPH::ShapeRefC TriangleMesh;
        };

        void CreateSystem(); // (Re)creates the PhysicsSystem with mSettings.MaxBodies
        void Simulate();     // One fixed timestep

        JPH::ShapeRefC CreateColliderShape(const ColliderShapeDesc& collider, const glm::vec3& scale, Uint debugID);
        // Null when the mesh can't be turned into that shape (the caller falls back to a box)
        JPH::ShapeRefC CreateMeshColliderShape(const Mesh& mesh, MeshShapeType type, const glm::vec3& offset, const glm::vec3& rotationDegrees, const glm::vec3& scale, Uint debugID);
        JPH::ShapeRefC CreateCharacterShape(const CharacterControllerComponent& cc) const;

        Ref<ClothShape> GetClothShape(const ClothShapeDesc& desc, const String& name); // Shared, null when there is nothing to simulate
        bool CreateCloth(ClothComponent& cloth, const ClothShapeDesc& desc, const glm::mat4& world, std::span<const SkinMatrix> palette, uint64_t owner, const String& name);
        void ApplyClothSettings(const ClothComponent& component, ClothInstance& cloth); // What doesn't need a rebuild, cheap without a change
        void SetClothPose(ClothInstance& cloth, const glm::mat4& world, std::span<const SkinMatrix> palette);
        void StepCloth(ClothInstance& cloth, float deltaTime); // Before Jolt's step: pins and wind
        void FinishClothStep(ClothInstance& cloth);            // After it: reads the result back
        void PlaceCloth(ClothInstance& cloth);
        void SkinCloth(const ClothInstance& cloth, JPH::Body& body, bool hardSkin);

        JPH::PhysicsSystem* mPhysicsSystem = nullptr;
        JPH::JobSystemThreadPool* mJobSystem = nullptr;
        JPH::TempAllocatorImpl* mTempAllocator = nullptr;
        JPH::DebugRenderer* mDebugRenderer = nullptr;
        JPH::CharacterVsCharacterCollisionSimple* mCharacterVsCharacter = nullptr; // Characters without an inner body (others find those through it)
        CharacterHitListener* mCharacterListener = nullptr;
        ClothContactListener* mClothListener = nullptr;
        JointGroupFilter* mJointGroupFilter = nullptr; // CollideConnected = false pairs, AddRef'd
        ContactListener mContactListener;
        PhysicsStepCallbacks mStepCallbacks;
        const void* mStepOwner = nullptr;

        std::unordered_map<uint64_t /*Mesh AssetID*/, CachedMeshShapes> mMeshShapes;
        Vector<Ref<ClothShape>> mClothShapes;    // A handful: searched linearly when a cloth is created
        Vector<ClothInstance*> mCloths;          // Every live one, owned by its component's runtime
        Uint mClothVertices = 0;                 // Simulated by all of them, against the budget
        Vector<glm::vec3> mClothPositions;       // Scratch of the cloth being placed or drawn
        Vector<glm::vec3> mClothNormals;
        Vector<CollisionEvent> mCollisionEvents; // FlushCollisionEvents swaps the listener's queue in here
        Vector<CharacterHit> mCharacterHits;     // Filled by the character listener during the steps
        Vector<CharacterHit> mFlushedCharacterHits;
        mutable Vector<uint64_t> mQueryBodies;   // Query scratch (no allocation once warm)
        Vector<uint32_t> mBodyJointCounts;       // By body index (sized with the world): joints holding each body

        PhysicsSettings mSettings;
        int mSystemMaxBodies = 0;
        float mFixedTimestep = 1.0f / 60.0f;
        float mInterpolationAlpha = 0.0f;
        float mAccumulatedTime = 0.0f;
        Uint mShapeDirtyCount = 0;
        Uint mCharacterCount = 0;
        Uint mJointCount = 0;
        Uint mRemainingSteps = 1; // Of this frame, the running one included
        bool mPaused = false;
        bool mStepRequested = false;
        bool mStepTiming = false;
        uint32_t mReportedUpdateErrors = 0; // JPH::EPhysicsUpdateError bits already logged (once per world)
        mutable PhysicsStats mStats; // Queries are counted from const query functions

        void* mBPLayerInterface = nullptr;
        void* mObjVsBPLayerFilter = nullptr;
        void* mObjVsObjLayerFilter = nullptr;
    };

} // namespace Surge
