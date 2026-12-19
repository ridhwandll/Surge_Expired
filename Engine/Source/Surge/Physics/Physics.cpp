// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Physics.hpp"
#include "Cloth.hpp"
#include "PhysicsInternal.hpp"
#include "Surge/Core/Core.hpp"
#include "Surge/Core/Profiler.hpp"
#include "Surge/ECS/Components/Components.hpp"

#include "Surge/Graphics/Renderer/Renderer.hpp"
#include "Surge/Graphics/HighLevel/Mesh.hpp"

#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/ScaledShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/Collision/ObjectLayer.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayer.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>
#include <Jolt/Physics/Collision/GroupFilter.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/SoftBody/SoftBodyContactListener.h>
#include <Jolt/Physics/Constraints/FixedConstraint.h>
#include <Jolt/Physics/Constraints/HingeConstraint.h>
#include <Jolt/Physics/Constraints/DistanceConstraint.h>
#include <Jolt/Physics/Constraints/PointConstraint.h>
#include <Jolt/Physics/Constraints/SliderConstraint.h>

#include <Jolt/Renderer/DebugRenderer.h>
#include <cstdarg>
#include <algorithm>
#include <chrono>
#include <cfloat>
#include <cmath>
#include <thread>

namespace Surge
{
    static void JoltTraceCallback(const char* inFMT, ...)
    {
        va_list list;
        va_start(list, inFMT);
        char buffer[1024];
        vsnprintf(buffer, sizeof(buffer), inFMT, list);
        va_end(list);
        Log<Severity::Trace>("[Jolt] {}", buffer);
    }

#ifdef JPH_ENABLE_ASSERTS
    // Asset Callback
    static bool JoltAssertFailedCallback(const char* inExpression, const char* inMessage, const char* inFile, JPH::uint inLine)
    {
        Log<Severity::Error>("[Jolt] Assert Failed: {}:{} ({}) {}", inFile, inLine, inExpression, (inMessage ? inMessage : ""));
        return true;
    }
#endif

    // Debug renderer
    class PhysicsDebugBatch : public JPH::RefTargetVirtual
    {
    public:
        virtual void AddRef() override { mRefCount++; }
        virtual void Release() override { if(--mRefCount == 0) delete this; }
        uint32_t mRefCount = 0;
        struct Triangle { JPH::Float3 v[3]; };
        Vector<Triangle> mTriangles;

        PhysicsDebugBatch(const JPH::DebugRenderer::Vertex* inVertices, int /*inVertexCount*/, const uint32_t* inIndices, int inIndexCount)
        {
            mTriangles.reserve(static_cast<size_t>(inIndexCount / 3));
            for(int i = 0; i < inIndexCount; i += 3)
                mTriangles.push_back({ { inVertices[inIndices[i]].mPosition, inVertices[inIndices[i + 1]].mPosition, inVertices[inIndices[i + 2]].mPosition } });
        }

        PhysicsDebugBatch(const JPH::DebugRenderer::Triangle* inTriangles, int inTriangleCount)
        {
            mTriangles.reserve(static_cast<size_t>(inTriangleCount));
            for(int i = 0; i < inTriangleCount; i++)
                mTriangles.push_back({ { inTriangles[i].mV[0].mPosition, inTriangles[i].mV[1].mPosition, inTriangles[i].mV[2].mPosition } });
        }
    };

    class PhysicsDebugRenderer final : public JPH::DebugRenderer
    {
    public:
        PhysicsDebugRenderer()
        {
            JPH::DebugRenderer::Initialize();
        }

        virtual void DrawLine(JPH::RVec3Arg inFrom, JPH::RVec3Arg inTo, JPH::ColorArg inColor) override
        {
            const glm::vec3 from(static_cast<float>(inFrom.GetX()), static_cast<float>(inFrom.GetY()), static_cast<float>(inFrom.GetZ()));
            const glm::vec3 to(static_cast<float>(inTo.GetX()), static_cast<float>(inTo.GetY()), static_cast<float>(inTo.GetZ()));
            Core::GetRenderer()->SubmitLine(from, to, glm::vec4(inColor.r / 255.0f, inColor.g / 255.0f, inColor.b / 255.0f, inColor.a / 255.0f));
        }

        virtual void DrawTriangle(JPH::RVec3Arg /*inV1*/, JPH::RVec3Arg /*inV2*/, JPH::RVec3Arg /*inV3*/, JPH::ColorArg /*inColor*/, ECastShadow /*inCastShadow*/) override {}
        virtual void DrawText3D(JPH::RVec3Arg /*inPosition*/, const std::string_view& /*inString*/, JPH::ColorArg /*inColor*/, float /*inHeight*/) override {}

        virtual Batch CreateTriangleBatch(const Triangle* inTriangles, int inTriangleCount) override { return new PhysicsDebugBatch(inTriangles, inTriangleCount); }
        virtual Batch CreateTriangleBatch(const Vertex* inVertices, int inVertexCount, const uint32_t* inIndices, int inIndexCount) override { return new PhysicsDebugBatch(inVertices, inVertexCount, inIndices, inIndexCount); }
        virtual void DrawGeometry(JPH::RMat44Arg inModelMatrix, const JPH::AABox& /*inWorldSpaceBounds*/, float /*inLODScaleSq*/, JPH::ColorArg inModelColor, const GeometryRef& inGeometry, ECullMode, ECastShadow, EDrawMode) override
        {
            if(inGeometry->mLODs.empty())
                return;

            const PhysicsDebugBatch* batch = static_cast<const PhysicsDebugBatch*>(inGeometry->mLODs[0].mTriangleBatch.GetPtr());
            if(!batch)
                return;

            Renderer* renderer = Core::GetRenderer();
            const glm::vec4 color(inModelColor.r / 255.0f, inModelColor.g / 255.0f, inModelColor.b / 255.0f, inModelColor.a / 255.0f);
            const auto toWorld = [&inModelMatrix](const JPH::Float3& v) {
                const JPH::RVec3 p = inModelMatrix * JPH::Vec3(v.x, v.y, v.z);
                return glm::vec3(static_cast<float>(p.GetX()), static_cast<float>(p.GetY()), static_cast<float>(p.GetZ()));
            };
            for(const PhysicsDebugBatch::Triangle& tri : batch->mTriangles)
            {
                const glm::vec3 v0 = toWorld(tri.v[0]);
                const glm::vec3 v1 = toWorld(tri.v[1]);
                const glm::vec3 v2 = toWorld(tri.v[2]);
                renderer->SubmitLine(v0, v1, color);
                renderer->SubmitLine(v1, v2, color);
                renderer->SubmitLine(v2, v0, color);
            }
        }
    };

    namespace BroadPhaseLayers
    {
        static constexpr JPH::BroadPhaseLayer STATIC(0);
        static constexpr JPH::BroadPhaseLayer DYNAMIC(1);
        static constexpr Uint NUM_LAYERS = 2;
    }

    class BPLayerInterfaceImpl final : public JPH::BroadPhaseLayerInterface
    {
    public:
        virtual uint32_t GetNumBroadPhaseLayers() const override { return BroadPhaseLayers::NUM_LAYERS; }
        virtual JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer inLayer) const override
        {
            JPH_ASSERT(inLayer < PhysicsLayers::NUM_LAYERS);
            return PhysicsLayers::IsStatic(inLayer) ? BroadPhaseLayers::STATIC : BroadPhaseLayers::DYNAMIC;
        }
    };

    class ObjectVsBroadPhaseLayerFilterImpl : public JPH::ObjectVsBroadPhaseLayerFilter
    {
    public:
        virtual bool ShouldCollide(JPH::ObjectLayer inLayer1, JPH::BroadPhaseLayer inLayer2) const override
        {
            return !PhysicsLayers::IsStatic(inLayer1) || inLayer2 == BroadPhaseLayers::DYNAMIC;
        }
    };

    // Reads the live settings: collision matrix edits apply to the next broad phase pairs
    class ObjectLayerPairFilterImpl : public JPH::ObjectLayerPairFilter
    {
    public:
        explicit ObjectLayerPairFilterImpl(const PhysicsSettings* settings) : mSettings(settings) {}

        virtual bool ShouldCollide(JPH::ObjectLayer inObject1, JPH::ObjectLayer inObject2) const override
        {
            if(PhysicsLayers::IsStatic(inObject1) && PhysicsLayers::IsStatic(inObject2))
                return false;

            return mSettings->ShouldCollide(PhysicsLayers::GetLayer(inObject1), PhysicsLayers::GetLayer(inObject2));
        }
    private:
        const PhysicsSettings* mSettings;
    };

    // Query layer mask: bit n = user layer n
    class LayerMaskFilter final : public JPH::ObjectLayerFilter
    {
    public:
        explicit LayerMaskFilter(Uint mask) : mMask(mask) {}
        virtual bool ShouldCollide(JPH::ObjectLayer inLayer) const override { return (mMask >> PhysicsLayers::GetLayer(inLayer)) & 1u; }
    private:
        Uint mMask;
    };

    // Query body filter: skips cloth, one body (the caller's own) and, unless asked for, sensors
    class QueryBodyFilter final : public JPH::BodyFilter
    {
    public:
        explicit QueryBodyFilter(const QueryFilter& filter) : mIgnore(filter.Ignore), mIncludeSensors(filter.IncludeSensors) {}
        virtual bool ShouldCollide(const JPH::BodyID& inBodyID) const override { return inBodyID.GetIndexAndSequenceNumber() != mIgnore; }
        virtual bool ShouldCollideLocked(const JPH::Body& inBody) const override { return !inBody.IsSoftBody() && (mIncludeSensors || !inBody.IsSensor()); }
    private:
        RigidBodyID mIgnore;
        bool mIncludeSensors;
    };

    // Characters walk through cloth: it reacts to their inner body instead of blocking them
    class CharacterBodyFilter final : public JPH::BodyFilter
    {
    public:
        virtual bool ShouldCollideLocked(const JPH::Body& inBody) const override { return !inBody.IsSoftBody(); }
    };

    // What a cloth collides with. Jolt's workers run it: it only reads what the main thread set before the step
    class ClothContactListener final : public JPH::SoftBodyContactListener
    {
    public:
        virtual JPH::SoftBodyValidateResult OnSoftBodyContactValidate(const JPH::Body& inSoftBody, const JPH::Body& inOtherBody, JPH::SoftBodyContactSettings& ioSettings) override
        {
            const ClothInstance& cloth = *reinterpret_cast<const ClothInstance*>(inSoftBody.GetUserData());
            const uint64_t other = inOtherBody.GetUserData();
            if(inOtherBody.IsSensor() || other == cloth.Owner || other == cloth.Character)
                return JPH::SoftBodyValidateResult::RejectContact;

            if(!cloth.PushesBodies)
            {
                ioSettings.mInvMassScale2 = 0.0f;
                ioSettings.mInvInertiaScale2 = 0.0f;
            }
            return JPH::SoftBodyValidateResult::AcceptContact;
        }
    };

    // Joint pairs that must not collide (CollideConnected = false). Only set on joint bodies: their group ID is their body ID.
    // Read by Jolt's workers during the step, written on the main thread between steps
    class JointGroupFilter final : public JPH::GroupFilter
    {
    public:
        virtual bool CanCollide(const JPH::CollisionGroup& inGroup1, const JPH::CollisionGroup& inGroup2) const override
        {
            const JPH::CollisionGroup::GroupID a = inGroup1.GetGroupID();
            const JPH::CollisionGroup::GroupID b = inGroup2.GetGroupID();
            if(a == JPH::CollisionGroup::cInvalidGroup || b == JPH::CollisionGroup::cInvalidGroup)
                return true;
            return !mPairs.contains(Key(a, b));
        }

        void Add(uint32_t a, uint32_t b) { mPairs[Key(a, b)]++; }
        void Remove(uint32_t a, uint32_t b)
        {
            const auto it = mPairs.find(Key(a, b));
            if(it != mPairs.end() && --it->second == 0)
                mPairs.erase(it);
        }

    private:
        static uint64_t Key(uint32_t a, uint32_t b) { return (static_cast<uint64_t>(std::max(a, b)) << 32) | std::min(a, b); }

        std::unordered_map<uint64_t, Uint> mPairs; // Pair -> joints between them
    };

    // New contacts of characters during their update (main thread, inside StepCharacter)
    class CharacterHitListener final : public JPH::CharacterContactListener
    {
    public:
        explicit CharacterHitListener(Vector<CharacterHit>& hits) : mHits(hits) {}

        virtual void OnContactAdded(const JPH::CharacterVirtual* inCharacter, const JPH::CharacterContact& inContact, JPH::CharacterContactSettings& /*ioSettings*/) override { Record(inCharacter, inContact); }
        virtual void OnCharacterContactAdded(const JPH::CharacterVirtual* inCharacter, const JPH::CharacterContact& inContact, JPH::CharacterContactSettings& /*ioSettings*/) override { Record(inCharacter, inContact); }

    private:
        void Record(const JPH::CharacterVirtual* character, const JPH::CharacterContact& contact)
        {
            if(contact.mIsSensorB)
                return; // Sensors see the inner body through the regular contact listener (OnTriggerEnter)

            CharacterHit& hit = mHits.emplace_back();
            hit.Character = character->GetUserData();
            hit.Other = contact.mCharacterB ? contact.mCharacterB->GetUserData() : contact.mUserData;
            hit.Contact.Point = glm::vec3(static_cast<float>(contact.mPosition.GetX()), static_cast<float>(contact.mPosition.GetY()), static_cast<float>(contact.mPosition.GetZ()));
            hit.Contact.Normal = ToGlm(contact.mContactNormal);
            hit.Contact.Speed = std::max(0.0f, -(character->GetLinearVelocity() - contact.mLinearVelocity).Dot(contact.mContactNormal));
        }

        Vector<CharacterHit>& mHits;
    };

    static JPH::EMotionType ToMotionType(RigidbodyType type)
    {
        switch(type)
        {
            case RigidbodyType::STATIC: return JPH::EMotionType::Static;
            case RigidbodyType::KINEMATIC: return JPH::EMotionType::Kinematic;
            case RigidbodyType::DYNAMIC: return JPH::EMotionType::Dynamic;
        }
        return JPH::EMotionType::Dynamic;
    }

    static JPH::EAllowedDOFs GetAllowedDOFs(const RigidbodyComponent& rb)
    {
        JPH::EAllowedDOFs dofs = JPH::EAllowedDOFs::All;
        if(rb.FreezePositionX) dofs &= ~JPH::EAllowedDOFs::TranslationX;
        if(rb.FreezePositionY) dofs &= ~JPH::EAllowedDOFs::TranslationY;
        if(rb.FreezePositionZ) dofs &= ~JPH::EAllowedDOFs::TranslationZ;
        if(rb.FreezeRotationX) dofs &= ~JPH::EAllowedDOFs::RotationX;
        if(rb.FreezeRotationY) dofs &= ~JPH::EAllowedDOFs::RotationY;
        if(rb.FreezeRotationZ) dofs &= ~JPH::EAllowedDOFs::RotationZ;
        if(!SG_VERIFY(dofs != JPH::EAllowedDOFs::None, "[Physics] Every axis of a dynamic body is frozen: use a Kinematic body instead (Freezing ignored)"))
            return JPH::EAllowedDOFs::All;
        return dofs;
    }

    static float GetGravityFactor(const RigidbodyComponent& rb) { return rb.UseGravity ? rb.GravityScale : 0.0f; }

    //////////////////////////////////////////////////////////////////////////
    // Lifetime
    //////////////////////////////////////////////////////////////////////////

    // Phones: half the temp memory and at most 3 workers (little cores gain little, big ones heat up, physics steps are small)
#ifdef SURGE_PLATFORM_ANDROID
    static constexpr Uint TEMP_ALLOCATOR_SIZE = 10 * 1024 * 1024;
    static constexpr int MAX_WORKERS = 3;
#else
    static constexpr Uint TEMP_ALLOCATOR_SIZE = 20 * 1024 * 1024;
    static constexpr int MAX_WORKERS = 64;
#endif

    Physics::Physics() = default;
    Physics::~Physics() = default;

    void Physics::Initialize()
    {
        JPH::RegisterDefaultAllocator();

        JPH::Trace = JoltTraceCallback;
#ifdef JPH_ENABLE_ASSERTS
        JPH::AssertFailed = JoltAssertFailedCallback;
#endif

        JPH::Factory::sInstance = new JPH::Factory();
        JPH::RegisterTypes();

        const int cores = static_cast<int>(std::thread::hardware_concurrency());
        const int workers = std::clamp(cores - 1, 0, MAX_WORKERS);
        mTempAllocator = new JPH::TempAllocatorImpl(TEMP_ALLOCATOR_SIZE);
        mJobSystem = new JPH::JobSystemThreadPool(JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, workers);

        mBPLayerInterface = new BPLayerInterfaceImpl();
        mObjVsBPLayerFilter = new ObjectVsBroadPhaseLayerFilterImpl();
        mObjVsObjLayerFilter = new ObjectLayerPairFilterImpl(&mSettings);

        mCharacterVsCharacter = new JPH::CharacterVsCharacterCollisionSimple();
        mCharacterListener = new CharacterHitListener(mCharacterHits);
        mClothListener = new ClothContactListener();
        mJointGroupFilter = new JointGroupFilter();
        mJointGroupFilter->AddRef();

        CreateSystem();
        ApplySettings(mSettings);
    }

    String Physics::GetInitSummary() const
    {
        SG_ASSERT_NOMSG(mJobSystem);
        return std::format("Jolt, {} worker thread(s), {} MB temp memory", mJobSystem->GetMaxConcurrency() - 1, TEMP_ALLOCATOR_SIZE / (1024 * 1024));
    }

    void Physics::CreateSystem()
    {
        SG_ASSERT(!mPhysicsSystem || (mPhysicsSystem->GetNumBodies() == 0 && mCharacterCount == 0 && mJointCount == 0), "[Physics] Recreating the physics system while bodies exist");
        delete mPhysicsSystem;

        // Jolt preallocates its pair and contact caches: smaller worlds get smaller ones (16 pairs, 2.5 contact constraints per body), capped at
        // the sizes of a 4096 body world. Never above: every step allocates MAX_CONTACT_CONSTRAINTS * ~240 bytes from the temp allocator
        // (PrepareConstraintBuffer), 2.4 MB at the cap, so a bigger buffer would outgrow it (10 MB on Android) and Jolt aborts. A full cache is logged by Simulate
        constexpr Uint MAX_BODY_PAIRS = 65536;
        constexpr Uint MAX_CONTACT_CONSTRAINTS = 10240;
        mSystemMaxBodies = std::clamp(mSettings.MaxBodies, PhysicsSettings::MIN_BODIES, PhysicsSettings::MAX_BODIES);
        const Uint maxBodyPairs = std::clamp(static_cast<Uint>(mSystemMaxBodies) * 16u, 4096u, MAX_BODY_PAIRS);
        const Uint maxContactConstraints = std::clamp(static_cast<Uint>(mSystemMaxBodies) * 5u / 2u, 1024u, MAX_CONTACT_CONSTRAINTS);
        mReportedUpdateErrors = 0;
        mBodyJointCounts.assign(static_cast<size_t>(mSystemMaxBodies), 0u);
        mContactListener.SetMaxBodies(static_cast<uint32_t>(mSystemMaxBodies));
        mPhysicsSystem = new JPH::PhysicsSystem();
        mPhysicsSystem->Init(
            static_cast<JPH::uint>(mSystemMaxBodies), 0, maxBodyPairs, maxContactConstraints,
            *static_cast<BPLayerInterfaceImpl*>(mBPLayerInterface),
            *static_cast<ObjectVsBroadPhaseLayerFilterImpl*>(mObjVsBPLayerFilter),
            *static_cast<ObjectLayerPairFilterImpl*>(mObjVsObjLayerFilter)
        );
        mPhysicsSystem->SetContactListener(&mContactListener);
        mPhysicsSystem->SetSoftBodyContactListener(mClothListener);
        mPhysicsSystem->SetGravity(ToJolt(mSettings.Gravity));
    }

    void Physics::ApplySettings(const PhysicsSettings& settings)
    {
        mSettings = settings;
        mSettings.FixedRate = std::clamp(mSettings.FixedRate, PhysicsSettings::MIN_FIXED_RATE, PhysicsSettings::MAX_FIXED_RATE);
        mSettings.CollisionSubsteps = std::clamp(mSettings.CollisionSubsteps, 1, PhysicsSettings::MAX_SUBSTEPS);
        mSettings.MaxBodies = std::clamp(mSettings.MaxBodies, PhysicsSettings::MIN_BODIES, PhysicsSettings::MAX_BODIES);
        mSettings.MobileClothVertices = std::clamp(mSettings.MobileClothVertices, 0, PhysicsSettings::MAX_CLOTH_VERTICES);
        mSettings.DesktopClothVertices = std::clamp(mSettings.DesktopClothVertices, 0, PhysicsSettings::MAX_CLOTH_VERTICES);
        mFixedTimestep = mSettings.GetFixedTimestep();

        // Jolt allocates its body slots up front: only an empty world can be resized (project open, export start, Editor out of Play)
        if(mSettings.MaxBodies != mSystemMaxBodies && mPhysicsSystem->GetNumBodies() == 0 && mCharacterCount == 0 && mJointCount == 0)
            CreateSystem();
        mPhysicsSystem->SetGravity(ToJolt(mSettings.Gravity));
    }

    glm::vec3 Physics::GetGravity() const { return ToGlm(mPhysicsSystem->GetGravity()); }
    void Physics::SetGravity(const glm::vec3& gravity) { mPhysicsSystem->SetGravity(ToJolt(gravity)); }

    void Physics::Update(float realDeltaTime, float timeScale)
    {
        if(mPaused)
        {
            if(mStepRequested)
            {
                mRemainingSteps = 1;
                Simulate();
                mStepRequested = false;
                mAccumulatedTime = 0.0f;
                mInterpolationAlpha = 1.0f; // Show the state that was just simulated, not the blend towards it
            }
            return;
        }

        // Prevents the "spiral of death": a frame catches up at most MAX_CATCH_UP_SECONDS of real time, and runs at most the steps that fit in it.
        // A hitch (loading, the OS pausing the app) or a device too slow for the fixed rate drops time instead of running a burst of steps that
        // makes the next frame slow too. The step cap ignores the time scale: a time scale above 1 fast-forwards only as far as the budget allows
        constexpr float MAX_CATCH_UP_SECONDS = 0.1f;
        mAccumulatedTime += std::min(realDeltaTime, MAX_CATCH_UP_SECONDS) * timeScale;
        const Uint maxSteps = std::max(1u, static_cast<Uint>(MAX_CATCH_UP_SECONDS / mFixedTimestep + 0.5f)); // 6 at 60 Hz, 24 at 240 Hz

        // Known up front: cloth spreads the way its pins go this frame over the steps
        for(mRemainingSteps = std::min(maxSteps, static_cast<Uint>(mAccumulatedTime / mFixedTimestep)); mRemainingSteps > 0; mRemainingSteps--)
        {
            Simulate();
            mAccumulatedTime -= mFixedTimestep;
        }
        if(mAccumulatedTime >= mFixedTimestep)
            mAccumulatedTime = std::fmod(mAccumulatedTime, mFixedTimestep); // Whole steps over the cap are dropped, the phase is kept
        mAccumulatedTime = std::max(mAccumulatedTime, 0.0f);                // The division may round up to a step that was a hair short

        mInterpolationAlpha = mAccumulatedTime / mFixedTimestep;
    }

    void Physics::Simulate()
    {
        if(mStepCallbacks.FixedUpdate)
            mStepCallbacks.FixedUpdate(mFixedTimestep); // Scripts first: forces they add apply to this step

        // Timed after the scripts: their time is ScriptEngine's
        const bool timed = mStepTiming;
        const std::chrono::steady_clock::time_point start = timed ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point();

        if(mStepCallbacks.PreStep)
            mStepCallbacks.PreStep(mFixedTimestep); // Kinematic targets, characters, interpolation snapshot
        for(ClothInstance* cloth : mCloths)
            StepCloth(*cloth, mFixedTimestep);

        const JPH::EPhysicsUpdateError errors = mPhysicsSystem->Update(mFixedTimestep, mSettings.CollisionSubsteps, mTempAllocator, mJobSystem);
        const uint32_t newErrors = static_cast<uint32_t>(errors) & ~mReportedUpdateErrors;
        if(newErrors != 0) [[unlikely]]
        {
            // Once per world and kind: contacts were dropped (bodies may fall through each other), the caches follow MaxBodies up to 4096 (CreateSystem)
            mReportedUpdateErrors |= newErrors;
            const char* kind = (newErrors & static_cast<uint32_t>(JPH::EPhysicsUpdateError::BodyPairCacheFull)) ? "body pair cache" :
                               (newErrors & static_cast<uint32_t>(JPH::EPhysicsUpdateError::ManifoldCacheFull)) ? "contact manifold cache" : "contact constraint buffer";
            if(mSystemMaxBodies < 4096)
                Log<Severity::Error>("[Physics] Jolt's {} is full, contacts were dropped this step: raise Max Bodies in Project Settings > Physics (now {}, the caches grow with it up to 4096)", kind, mSystemMaxBodies);
            else
                Log<Severity::Error>("[Physics] Jolt's {} is full, contacts were dropped this step: too many bodies touching at once", kind);
        }

        for(ClothInstance* cloth : mCloths)
            FinishClothStep(*cloth);
        if(mStepCallbacks.PostStep)
            mStepCallbacks.PostStep(mFixedTimestep); // Joint break checks

        mStats.Steps++;
        if(timed)
            mStats.StepSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    }

    void Physics::Shutdown()
    {
        SG_ASSERT(mCharacterCount == 0 && mJointCount == 0 && mCloths.empty(), "[Physics] Characters, joints or cloth are still alive at shutdown: their scene was not destroyed first");
        ClearShapeCache(); // Shapes are Jolt objects: released before Jolt goes away
        delete mPhysicsSystem;
        mPhysicsSystem = nullptr;
        mJointGroupFilter->Release();
        delete mClothListener;
        delete mCharacterListener;
        delete mCharacterVsCharacter;
        delete mDebugRenderer;
        mDebugRenderer = nullptr;
        delete mJobSystem;
        delete mTempAllocator;

        delete static_cast<ObjectLayerPairFilterImpl*>(mObjVsObjLayerFilter);
        delete static_cast<ObjectVsBroadPhaseLayerFilterImpl*>(mObjVsBPLayerFilter);
        delete static_cast<BPLayerInterfaceImpl*>(mBPLayerInterface);

        JPH::UnregisterTypes();
        delete JPH::Factory::sInstance;
        JPH::Factory::sInstance = nullptr;
    }

    JPH::DebugRenderer* Physics::GetDebugRenderer()
    {
        // Jolt builds its debug geometry (spheres, capsules, ...) when the renderer is created: only tools that draw colliders pay for it
        if(!mDebugRenderer)
            mDebugRenderer = new PhysicsDebugRenderer();
        return mDebugRenderer;
    }

    void Physics::OptimizeBroadPhase()
    {
        mPhysicsSystem->OptimizeBroadPhase();
    }

    const Vector<CollisionEvent>& Physics::FlushCollisionEvents()
    {
        mContactListener.FlushEvents(mCollisionEvents);
        return mCollisionEvents;
    }

    const Vector<CharacterHit>& Physics::FlushCharacterHits()
    {
        mFlushedCharacterHits.clear();
        mFlushedCharacterHits.swap(mCharacterHits); // The listener keeps writing into mCharacterHits (the member, not its storage)
        return mFlushedCharacterHits;
    }

    void Physics::ResetEvents()
    {
        mContactListener.Reset();
        mCharacterHits.clear();
        mFlushedCharacterHits.clear();
    }

    void Physics::ClearShapeCache()
    {
        mMeshShapes.clear();
        mClothShapes.clear();
    }

    void Physics::GetDebugStats(int& outActiveBodies, int& outTotalBodies)
    {
        outTotalBodies = static_cast<int>(mPhysicsSystem->GetNumBodies());
        outActiveBodies = static_cast<int>(mPhysicsSystem->GetNumActiveBodies(JPH::EBodyType::RigidBody));
    }

    //////////////////////////////////////////////////////////////////////////
    // Shapes
    //////////////////////////////////////////////////////////////////////////

    // Where a convex/mesh collider sits relative to its mesh: local rotation, then offset, then the entity's scale (offset included)
    struct ColliderPlacement
    {
        glm::quat Rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
        glm::vec3 Offset = glm::vec3(0.0f);
        glm::vec3 Scale = glm::vec3(1.0f);

        glm::vec3 Apply(const glm::vec3& point) const { return (Rotation * point + Offset) * Scale; }
    };

    static JPH::ShapeRefC BuildConvexHull(const Mesh& mesh, const ColliderPlacement& placement, Uint debugID)
    {
        const Vector<Vertex>& meshVertices = mesh.GetVertices();
        if(meshVertices.empty())
        {
            Log<Severity::Warn>("[Physics] Entity {} mesh has 0 CPU vertices!", debugID);
            return nullptr;
        }

        // (Rid) Same space as the rendered mesh (node transform, like the MeshCollider), then the placement.
        // Points stay where the mesh is: the hull's center of mass is handled by Jolt, recentering here would move the collider off the mesh
        Vector<JPH::Vec3> joltVertices;
        joltVertices.reserve(meshVertices.size());
        for(const Submesh& submesh : mesh.GetSubmeshes())
        {
            const Uint lastVertex = std::min(submesh.BaseVertex + submesh.VertexCount, static_cast<Uint>(meshVertices.size()));
            for(Uint vIndex = submesh.BaseVertex; vIndex < lastVertex; ++vIndex)
                joltVertices.push_back(ToJolt(placement.Apply(mesh.GetRestPosition(submesh, vIndex)))); // Skinned meshes: their rest pose
        }

        if(joltVertices.empty())
        {
            Log<Severity::Warn>("[Physics] Entity {} mesh has no submesh vertices!", debugID);
            return nullptr;
        }

        // Compute hull bounds for adaptive convex radius
        JPH::Vec3 bboxMin = joltVertices[0], bboxMax = joltVertices[0];
        for(const JPH::Vec3& v : joltVertices)
        {
            bboxMin = JPH::Vec3::sMin(bboxMin, v);
            bboxMax = JPH::Vec3::sMax(bboxMax, v);
        }
        const float hullDiagonal = (bboxMax - bboxMin).Length();
        if(hullDiagonal < 1e-4f)
        {
            Log<Severity::Warn>("[Physics] Entity {} hull too small ({:.5f}m), fallback!", debugID, hullDiagonal);
            return nullptr;
        }
        const float convexRadius = std::clamp(hullDiagonal * 0.01f, 0.0001f, 0.05f);

        JPH::ConvexHullShapeSettings settings(joltVertices.data(), static_cast<int>(joltVertices.size()), convexRadius);
        JPH::ShapeSettings::ShapeResult result = settings.Create();
        if(result.HasError())
        {
            Log<Severity::Error>("[Physics] Convex Hull failed: {}", result.GetError().c_str());
            return nullptr;
        }
        return result.Get();
    }

    static JPH::ShapeRefC BuildTriangleMesh(const Mesh& mesh, const ColliderPlacement& placement, Uint debugID)
    {
        const Vector<Vertex>& meshVertices = mesh.GetVertices();
        const Vector<Index>& meshIndices = mesh.GetIndices();
        const Vector<Submesh>& submeshes = mesh.GetSubmeshes();
        if(meshVertices.empty() || meshIndices.empty())
        {
            Log<Severity::Warn>("[Physics] Entity {} mesh missing CPU data!", debugID);
            return nullptr;
        }

        JPH::VertexList joltVertices;
        joltVertices.resize(meshVertices.size());
        for(const Submesh& submesh : submeshes)
        {
            for(Uint i = 0; i < submesh.VertexCount; ++i)
            {
                const Uint vIndex = submesh.BaseVertex + i;
                const glm::vec3 p = placement.Apply(mesh.GetRestPosition(submesh, vIndex)); // Submesh node transform (skinned meshes: their rest pose)
                joltVertices[vIndex] = JPH::Float3(p.x, p.y, p.z);
            }
        }

        JPH::IndexedTriangleList joltTriangles;
        joltTriangles.reserve(meshIndices.size());
        for(const Submesh& submesh : submeshes)
        {
            const Uint startTriangle = submesh.BaseIndex / 3;
            const Uint triangleCount = submesh.IndexCount / 3;
            for(Uint i = 0; i < triangleCount; ++i)
            {
                const Index& idx = meshIndices[startTriangle + i];
                joltTriangles.emplace_back(idx.V1 + submesh.BaseVertex, idx.V2 + submesh.BaseVertex, idx.V3 + submesh.BaseVertex, 0);
            }
        }

        JPH::MeshShapeSettings settings(joltVertices, joltTriangles);
        JPH::ShapeSettings::ShapeResult result = settings.Create();
        if(result.HasError())
        {
            Log<Severity::Error>("[Physics] MeshShape failed: {}", result.GetError().c_str());
            return nullptr;
        }
        return result.Get();
    }

    JPH::ShapeRefC Physics::CreateMeshColliderShape(const Mesh& mesh, MeshShapeType type, const glm::vec3& offset, const glm::vec3& rotationDegrees, const glm::vec3& scale, Uint debugID)
    {
        const auto build = [&mesh, type, debugID](const ColliderPlacement& placement) -> JPH::ShapeRefC
        {
            return type == MeshShapeType::CONVEX_HULL ? BuildConvexHull(mesh, placement, debugID) : BuildTriangleMesh(mesh, placement, debugID);
        };

        // Shared shape: the mesh as it is, built once per mesh
        JPH::ShapeRefC shape;
        const AssetID meshID = mesh.GetID();
        if(meshID.IsValid())
        {
            CachedMeshShapes& cached = mMeshShapes[meshID.Get()];
            if(cached.Source != &mesh)
                cached = CachedMeshShapes { .Source = &mesh, .ConvexHull = nullptr, .TriangleMesh = nullptr };

            JPH::ShapeRefC& slot = (type == MeshShapeType::CONVEX_HULL) ? cached.ConvexHull : cached.TriangleMesh;
            if(!slot)
                slot = build(ColliderPlacement());

            shape = slot;
        }
        else
            shape = build(ColliderPlacement()); // Not an asset (built in code): nothing to share it by

        if(!shape)
            return nullptr;

        // Collider's placement around it
        const glm::quat rotation = glm::quat(glm::radians(rotationDegrees));
        if(rotationDegrees != glm::vec3(0.0f) || offset != glm::vec3(0.0f))
            shape = new JPH::RotatedTranslatedShape(ToJolt(offset), ToJolt(rotation), shape);

        if(scale != glm::vec3(1.0f))
        {
            const JPH::Vec3 joltScale = ToJolt(scale);
            if(!shape->IsValidScale(joltScale))
                return build({ .Rotation = rotation, .Offset = offset, .Scale = scale }); // Non-uniform scale on a rotated collider would shear it (or a zero scale)

            shape = new JPH::ScaledShape(shape, joltScale);
        }
        return shape;
    }

    static constexpr float MIN_SHAPE_SIZE = 0.001f;

    JPH::ShapeRefC Physics::CreateColliderShape(const ColliderShapeDesc& collider, const glm::vec3& scale, Uint debugID)
    {
        const glm::vec3 absScale = glm::abs(scale);
        JPH::ShapeRefC shape;
        switch(collider.Type)
        {
            case ColliderShapeType::BOX:
            {
                const glm::vec3 halfExtents = glm::max(collider.Size * absScale, glm::vec3(MIN_SHAPE_SIZE));
                const float convexRadius = std::min(JPH::cDefaultConvexRadius, std::min({ halfExtents.x, halfExtents.y, halfExtents.z }));
                shape = new JPH::BoxShape(ToJolt(halfExtents), convexRadius);
                break;
            }
            case ColliderShapeType::SPHERE:
                shape = new JPH::SphereShape(std::max(collider.Size.x * std::max({ absScale.x, absScale.y, absScale.z }), MIN_SHAPE_SIZE));
                break;
            case ColliderShapeType::CAPSULE:
            {
                // Radius scales along the X/Z plane, the height along Y. Shorter than its caps: nearly a sphere (never a longer capsule)
                const float radius = std::max(collider.Size.x * std::max(absScale.x, absScale.z), MIN_SHAPE_SIZE);
                const float halfCylinder = std::max(collider.Size.y * absScale.y * 0.5f - radius, MIN_SHAPE_SIZE);
                shape = new JPH::CapsuleShape(halfCylinder, radius);
                break;
            }
            case ColliderShapeType::CYLINDER:
            {
                const float radius = std::max(collider.Size.x * std::max(absScale.x, absScale.z), MIN_SHAPE_SIZE);
                const float halfHeight = std::max(collider.Size.y * absScale.y * 0.5f, MIN_SHAPE_SIZE);
                shape = new JPH::CylinderShape(halfHeight, radius, std::min({ JPH::cDefaultConvexRadius, halfHeight, radius }));
                break;
            }
            case ColliderShapeType::CONVEX:
            case ColliderShapeType::MESH:
            {
                const MeshShapeType type = collider.Type == ColliderShapeType::CONVEX ? MeshShapeType::CONVEX_HULL : MeshShapeType::TRIANGLE_MESH;
                if(!collider.MeshSource)
                {
                    Log<Severity::Warn>("[Physics] Entity {} has a {} collider but no mesh, using a box", debugID, type == MeshShapeType::CONVEX_HULL ? "Convex" : "Mesh");
                    return new JPH::BoxShape(JPH::Vec3::sReplicate(0.5f));
                }
                JPH::ShapeRefC meshShape = CreateMeshColliderShape(*collider.MeshSource, type, collider.Offset, collider.Rotation, absScale, debugID);
                if(!meshShape)
                    return new JPH::BoxShape(JPH::Vec3::sReplicate(0.5f));
                return meshShape; // Placed and scaled already
            }
        }

        // Primitive placement: the offset follows the entity's scale, the rotation turns the scaled shape
        if(collider.Offset != glm::vec3(0.0f) || collider.Rotation != glm::vec3(0.0f))
            shape = new JPH::RotatedTranslatedShape(ToJolt(collider.Offset * absScale), ToJolt(glm::quat(glm::radians(collider.Rotation))).Normalized(), shape);
        return shape;
    }

    JPH::ShapeRefC Physics::CreateShape(std::span<const ColliderShapeDesc> colliders, const glm::vec3& scale, Uint debugID)
    {
        SURGE_PROFILE_FUNC("Physics::CreateShape");
        if(colliders.empty())
            return new JPH::BoxShape(JPH::Vec3::sReplicate(0.5f));
        if(colliders.size() == 1)
            return CreateColliderShape(colliders[0], scale, debugID);

        JPH::StaticCompoundShapeSettings compound;
        for(const ColliderShapeDesc& collider : colliders)
            compound.AddShape(JPH::Vec3::sZero(), JPH::Quat::sIdentity(), CreateColliderShape(collider, scale, debugID).GetPtr());

        JPH::ShapeSettings::ShapeResult result = compound.Create(*mTempAllocator);
        if(result.HasError())
        {
            Log<Severity::Error>("[Physics] Entity {}: compound collider failed ({}), using its first collider", debugID, result.GetError().c_str());
            return CreateColliderShape(colliders[0], scale, debugID);
        }
        return result.Get();
    }

    //////////////////////////////////////////////////////////////////////////
    // Bodies
    //////////////////////////////////////////////////////////////////////////

    RigidBodyID Physics::CreateBody(const JPH::Shape* shape, const RigidbodyComponent& rb, const glm::vec3& position, const glm::quat& rotation, uint64_t userData)
    {
        SG_ASSERT(shape, "[Physics] CreateBody needs a shape");
        const JPH::EMotionType motionType = ToMotionType(rb.Type);
        const bool isStatic = motionType == JPH::EMotionType::Static;

        // Jolt's body position is the shape's origin (= the entity's), it places the center of mass itself (Body::GetPosition() = COM - R * GetCenterOfMass())
        JPH::BodyCreationSettings settings(shape, ToJoltR(position), ToJolt(rotation).Normalized(), motionType, PhysicsLayers::Make(PhysicsSettings::ClampLayer(rb.Layer), isStatic));
        settings.mUserData = userData;
        settings.mAllowDynamicOrKinematic = !isStatic; // Static bodies skip the motion properties: turning one into a moving body recreates it
        settings.mIsSensor = rb.IsSensor;
        settings.mGravityFactor = GetGravityFactor(rb);
        settings.mMotionQuality = rb.ContinuousCollision ? JPH::EMotionQuality::LinearCast : JPH::EMotionQuality::Discrete;
        settings.mLinearDamping = std::max(rb.LinearDamping, 0.0f);
        settings.mAngularDamping = std::max(rb.AngularDamping, 0.0f);
        settings.mMaxLinearVelocity = std::max(rb.MaxLinearVelocity, 0.0f);
        settings.mMaxAngularVelocity = std::max(rb.MaxAngularVelocity, 0.0f);
        settings.mAllowSleeping = rb.AllowSleeping;
        settings.mFriction = rb.Friction;
        settings.mRestitution = rb.Bounciness;
        if(motionType == JPH::EMotionType::Dynamic)
        {
            settings.mAllowedDOFs = GetAllowedDOFs(rb);
            settings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
            settings.mMassPropertiesOverride.mMass = std::max(rb.Mass, 0.001f);
        }

        JPH::BodyInterface& bodyInterface = mPhysicsSystem->GetBodyInterfaceNoLock();
        JPH::Body* body = bodyInterface.CreateBody(settings);
        if(!body)
        {
            Log<Severity::Error>("[Physics] Out of bodies ({} in use, MaxBodies {}): raise Max Bodies in Project Settings > Physics", mPhysicsSystem->GetNumBodies(), mSystemMaxBodies);
            return INVALID_RIGIDBODY_ID;
        }

        bodyInterface.AddBody(body->GetID(), isStatic ? JPH::EActivation::DontActivate : JPH::EActivation::Activate);
        return body->GetID().GetIndexAndSequenceNumber();
    }

    void Physics::DestroyBody(RigidBodyID rbID)
    {
        if(rbID == INVALID_RIGIDBODY_ID)
            return;

        mContactListener.OnBodyRemoved(rbID); // Its open contacts end now: OnCollisionExit / OnTriggerExit
        JPH::BodyInterface& bodyInterface = mPhysicsSystem->GetBodyInterfaceNoLock();
        bodyInterface.RemoveBody(JPH::BodyID(rbID));
        bodyInterface.DestroyBody(JPH::BodyID(rbID));
    }

    void Physics::SetBodyShape(RigidBodyID rbID, const JPH::Shape* shape, const RigidbodyComponent& rb)
    {
        SG_ASSERT(shape, "[Physics] SetBodyShape needs a shape");
        JPH::BodyInterface& bodyInterface = mPhysicsSystem->GetBodyInterfaceNoLock();
        bodyInterface.SetShape(JPH::BodyID(rbID), shape, true, rb.Type == RigidbodyType::STATIC ? JPH::EActivation::DontActivate : JPH::EActivation::Activate);
        ApplyBodySettings(rbID, rb); // The shape's mass replaced the component's
    }

    bool Physics::ApplyBodySettings(RigidBodyID rbID, const RigidbodyComponent& rb)
    {
        const JPH::BodyID bodyID(rbID);
        const JPH::EMotionType motionType = ToMotionType(rb.Type);
        const bool isStatic = motionType == JPH::EMotionType::Static;
        {
            JPH::BodyLockWrite lock(mPhysicsSystem->GetBodyLockInterfaceNoLock(), bodyID);
            if(!lock.Succeeded())
                return true;

            JPH::Body& body = lock.GetBody();
            if(!isStatic && !body.CanBeKinematicOrDynamic())
                return false;

            body.SetIsSensor(rb.IsSensor);
            body.SetFriction(rb.Friction);
            body.SetRestitution(rb.Bounciness);
            if(JPH::MotionProperties* motion = body.GetMotionPropertiesUnchecked())
            {
                motion->SetLinearDamping(std::max(rb.LinearDamping, 0.0f));
                motion->SetAngularDamping(std::max(rb.AngularDamping, 0.0f));
                motion->SetGravityFactor(GetGravityFactor(rb));
                motion->SetMaxLinearVelocity(std::max(rb.MaxLinearVelocity, 0.0f));
                motion->SetMaxAngularVelocity(std::max(rb.MaxAngularVelocity, 0.0f));
                if(motionType == JPH::EMotionType::Dynamic)
                {
                    JPH::MassProperties mass = body.GetShape()->GetMassProperties();
                    mass.ScaleToMass(std::max(rb.Mass, 0.001f));
                    motion->SetMassProperties(GetAllowedDOFs(rb), mass);
                }
            }
            if(!isStatic)
                body.SetAllowSleeping(rb.AllowSleeping);
        }

        JPH::BodyInterface& bodyInterface = mPhysicsSystem->GetBodyInterfaceNoLock();
        bodyInterface.SetObjectLayer(bodyID, PhysicsLayers::Make(PhysicsSettings::ClampLayer(rb.Layer), isStatic));
        if(bodyInterface.GetMotionType(bodyID) != motionType)
            bodyInterface.SetMotionType(bodyID, motionType, isStatic ? JPH::EActivation::DontActivate : JPH::EActivation::Activate);
        if(!isStatic)
        {
            bodyInterface.SetMotionQuality(bodyID, rb.ContinuousCollision ? JPH::EMotionQuality::LinearCast : JPH::EMotionQuality::Discrete);
            bodyInterface.ActivateBody(bodyID);
        }
        return true;
    }

    void Physics::SetLayer(RigidBodyID rbID, int layer)
    {
        JPH::BodyInterface& bodyInterface = mPhysicsSystem->GetBodyInterfaceNoLock();
        const JPH::BodyID bodyID(rbID);
        const bool isStatic = PhysicsLayers::IsStatic(bodyInterface.GetObjectLayer(bodyID));
        bodyInterface.SetObjectLayer(bodyID, PhysicsLayers::Make(PhysicsSettings::ClampLayer(layer), isStatic));
    }

    void Physics::SetBodyPose(RigidBodyID rbID, const glm::vec3& position, const glm::quat& rotation)
    {
        JPH::BodyInterface& bodyInterface = mPhysicsSystem->GetBodyInterfaceNoLock();
        const JPH::BodyID bodyID(rbID);
        const bool isStatic = bodyInterface.GetMotionType(bodyID) == JPH::EMotionType::Static;
        bodyInterface.SetPositionAndRotation(bodyID, ToJoltR(position), ToJolt(rotation).Normalized(), isStatic ? JPH::EActivation::DontActivate : JPH::EActivation::Activate);
    }

    void Physics::MoveKinematic(RigidBodyID rbID, const glm::vec3& position, const glm::quat& rotation, float deltaTime)
    {
        mPhysicsSystem->GetBodyInterfaceNoLock().MoveKinematic(JPH::BodyID(rbID), ToJoltR(position), ToJolt(rotation).Normalized(), deltaTime);
    }

    void Physics::StopBody(RigidBodyID rbID)
    {
        mPhysicsSystem->GetBodyInterfaceNoLock().SetLinearAndAngularVelocity(JPH::BodyID(rbID), JPH::Vec3::sZero(), JPH::Vec3::sZero());
    }

    void Physics::GetBodyPose(RigidBodyID rbID, glm::vec3& outPosition, glm::quat& outRotation) const
    {
        JPH::RVec3 position;
        JPH::Quat rotation;
        mPhysicsSystem->GetBodyInterfaceNoLock().GetPositionAndRotation(JPH::BodyID(rbID), position, rotation);
        outPosition = ToGlm(position);
        outRotation = ToGlm(rotation);
    }

    bool Physics::IsBodyActive(RigidBodyID rbID) const
    {
        return mPhysicsSystem->GetBodyInterfaceNoLock().IsActive(JPH::BodyID(rbID));
    }

    uint64_t Physics::GetBodyUserData(RigidBodyID rbID) const
    {
        return mPhysicsSystem->GetBodyInterfaceNoLock().GetUserData(JPH::BodyID(rbID));
    }

    void Physics::Sleep(RigidBodyID rbID) { mPhysicsSystem->GetBodyInterfaceNoLock().DeactivateBody(JPH::BodyID(rbID)); }
    void Physics::WakeUp(RigidBodyID rbID) { mPhysicsSystem->GetBodyInterfaceNoLock().ActivateBody(JPH::BodyID(rbID)); }

    void Physics::AddForce(RigidBodyID rbID, const glm::vec3& force)
    {
        mPhysicsSystem->GetBodyInterfaceNoLock().AddForce(JPH::BodyID(rbID), ToJolt(force), JPH::EActivation::Activate);
    }

    void Physics::AddForceAtPosition(RigidBodyID rbID, const glm::vec3& force, const glm::vec3& point)
    {
        mPhysicsSystem->GetBodyInterfaceNoLock().AddForce(JPH::BodyID(rbID), ToJolt(force), ToJoltR(point), JPH::EActivation::Activate);
    }

    void Physics::AddImpulse(RigidBodyID rbID, const glm::vec3& impulse)
    {
        mPhysicsSystem->GetBodyInterfaceNoLock().AddImpulse(JPH::BodyID(rbID), ToJolt(impulse));
    }

    void Physics::AddImpulseAtPosition(RigidBodyID rbID, const glm::vec3& impulse, const glm::vec3& point)
    {
        mPhysicsSystem->GetBodyInterfaceNoLock().AddImpulse(JPH::BodyID(rbID), ToJolt(impulse), ToJoltR(point));
    }

    void Physics::SetLinearVelocity(RigidBodyID rbID, const glm::vec3& velocity)
    {
        mPhysicsSystem->GetBodyInterfaceNoLock().SetLinearVelocity(JPH::BodyID(rbID), ToJolt(velocity));
    }

    glm::vec3 Physics::GetLinearVelocity(RigidBodyID rbID) const
    {
        return ToGlm(mPhysicsSystem->GetBodyInterfaceNoLock().GetLinearVelocity(JPH::BodyID(rbID)));
    }

    glm::vec3 Physics::GetPointVelocity(RigidBodyID rbID, const glm::vec3& point) const
    {
        return ToGlm(mPhysicsSystem->GetBodyInterfaceNoLock().GetPointVelocity(JPH::BodyID(rbID), ToJoltR(point)));
    }

    void Physics::AddTorque(RigidBodyID rbID, const glm::vec3& torque)
    {
        mPhysicsSystem->GetBodyInterfaceNoLock().AddTorque(JPH::BodyID(rbID), ToJolt(torque), JPH::EActivation::Activate);
    }

    void Physics::AddAngularImpulse(RigidBodyID rbID, const glm::vec3& impulse)
    {
        mPhysicsSystem->GetBodyInterfaceNoLock().AddAngularImpulse(JPH::BodyID(rbID), ToJolt(impulse));
    }

    void Physics::SetAngularVelocity(RigidBodyID rbID, const glm::vec3& velocity)
    {
        mPhysicsSystem->GetBodyInterfaceNoLock().SetAngularVelocity(JPH::BodyID(rbID), ToJolt(velocity));
    }

    glm::vec3 Physics::GetAngularVelocity(RigidBodyID rbID) const
    {
        return ToGlm(mPhysicsSystem->GetBodyInterfaceNoLock().GetAngularVelocity(JPH::BodyID(rbID)));
    }

    //////////////////////////////////////////////////////////////////////////
    // Queries
    //////////////////////////////////////////////////////////////////////////

    // Query shapes live on the stack (SetEmbedded: no allocation, no ref counting). Offset/Rotation of the description are not used
    template <typename Fn>
    static auto WithQueryShape(const ColliderShapeDesc& desc, Fn&& fn)
    {
        switch(desc.Type)
        {
            case ColliderShapeType::BOX:
            {
                const glm::vec3 halfExtents = glm::max(desc.Size, glm::vec3(MIN_SHAPE_SIZE));
                JPH::BoxShape box(ToJolt(halfExtents), std::min(JPH::cDefaultConvexRadius, std::min({ halfExtents.x, halfExtents.y, halfExtents.z })));
                box.SetEmbedded();
                return fn(static_cast<const JPH::Shape&>(box));
            }
            case ColliderShapeType::CAPSULE:
            {
                const float radius = std::max(desc.Size.x, MIN_SHAPE_SIZE);
                JPH::CapsuleShape capsule(std::max(desc.Size.y * 0.5f - radius, MIN_SHAPE_SIZE), radius);
                capsule.SetEmbedded();
                return fn(static_cast<const JPH::Shape&>(capsule));
            }
            default:
            {
                JPH::SphereShape sphere(std::max(desc.Size.x, MIN_SHAPE_SIZE));
                sphere.SetEmbedded();
                return fn(static_cast<const JPH::Shape&>(sphere));
            }
        }
    }

    // The closest hit of each body: once a body was hit, the rest of its shape only looks for closer hits (early out), the next body starts
    // from the full ray again. Jolt reports each body once per query, so the hits need no deduplication
    class ClosestRayHitPerBodyCollector final : public JPH::CastRayCollector
    {
    public:
        explicit ClosestRayHitPerBodyCollector(Vector<JPH::RayCastResult>& hits) : mHits(hits) {}
        virtual void OnBody(const JPH::Body& /*inBody*/) override { mBodyEarlyOut = GetEarlyOutFraction(); }
        virtual void AddHit(const JPH::RayCastResult& inResult) override
        {
            if(!mHadHit)
                mHits.push_back(inResult);
            else
                mHits.back() = inResult; // Jolt only passes hits closer than the early out: closer than the body's previous one
            mHadHit = true;
            UpdateEarlyOutFraction(inResult.mFraction);
        }
        virtual void OnBodyEnd() override
        {
            if(mHadHit)
                ResetEarlyOutFraction(mBodyEarlyOut);
            mHadHit = false;
        }
    private:
        Vector<JPH::RayCastResult>& mHits;
        float mBodyEarlyOut = 0.0f; // Set by OnBody
        bool mHadHit = false;
    };

    // Each overlapping body once: its first hit ends the test of its shape (early out), the next body is tested in full again
    class FirstHitPerBodyCollector final : public JPH::CollideShapeCollector
    {
    public:
        explicit FirstHitPerBodyCollector(Vector<uint64_t>& bodies) : mBodies(bodies) {}
        virtual void AddHit(const JPH::CollideShapeResult& inResult) override
        {
            if(mHadHit)
                return; // A shape still finishing its current batch after the early out
            mBodies.push_back(inResult.mBodyID2.GetIndexAndSequenceNumber());
            mHadHit = true;
            ForceEarlyOut(); // The rest of this body's sub shapes are skipped
        }
        virtual void OnBodyEnd() override
        {
            if(mHadHit)
                ResetEarlyOutFraction();
            mHadHit = false;
        }
    private:
        Vector<uint64_t>& mBodies;
        bool mHadHit = false;
    };

    // Entity and surface normal of a ray hit
    static bool FillRayHit(const JPH::PhysicsSystem& system, const JPH::RRayCast& ray, const JPH::RayCastResult& result, float maxDistance, RaycastHit& outHit)
    {
        const JPH::RVec3 point = ray.GetPointOnRay(result.mFraction);
        JPH::BodyLockRead lock(system.GetBodyLockInterfaceNoLock(), result.mBodyID);
        if(!lock.Succeeded())
            return false;

        const JPH::Body& body = lock.GetBody();
        outHit.EnttID = body.GetUserData();
        outHit.Point = glm::vec3(static_cast<float>(point.GetX()), static_cast<float>(point.GetY()), static_cast<float>(point.GetZ()));
        outHit.Normal = ToGlm(body.GetWorldSpaceSurfaceNormal(result.mSubShapeID2, point));
        outHit.Distance = result.mFraction * maxDistance;
        return true;
    }

    bool Physics::Raycast(const glm::vec3& origin, const glm::vec3& direction, float maxDistance, RaycastHit& outHit, const QueryFilter& filter) const
    {
        SURGE_PROFILE_FUNC("Physics::Raycast");
        mStats.Queries++;
        const float length = glm::length(direction);
        if(length <= 0.0f || maxDistance <= 0.0f)
            return false;

        const glm::vec3 ray = direction / length * maxDistance;
        const JPH::RRayCast rayCast(ToJoltR(origin), ToJolt(ray));
        JPH::RayCastResult result;
        const LayerMaskFilter layerFilter(filter.LayerMask);
        const QueryBodyFilter bodyFilter(filter);
        if(!mPhysicsSystem->GetNarrowPhaseQuery().CastRay(rayCast, result, {}, layerFilter, bodyFilter))
            return false;

        return FillRayHit(*mPhysicsSystem, rayCast, result, maxDistance, outHit);
    }

    Uint Physics::RaycastAll(const glm::vec3& origin, const glm::vec3& direction, float maxDistance, Vector<RaycastHit>& outHits, const QueryFilter& filter) const
    {
        SURGE_PROFILE_FUNC("Physics::RaycastAll");
        mStats.Queries++;
        const float length = glm::length(direction);
        if(length <= 0.0f || maxDistance <= 0.0f)
            return 0;

        static Vector<JPH::RayCastResult> sResults; // Main thread scratch, keeps its capacity
        sResults.clear();

        const glm::vec3 ray = direction / length * maxDistance;
        const JPH::RRayCast rayCast(ToJoltR(origin), ToJolt(ray));
        const LayerMaskFilter layerFilter(filter.LayerMask);
        const QueryBodyFilter bodyFilter(filter);
        ClosestRayHitPerBodyCollector collector(sResults);
        mPhysicsSystem->GetNarrowPhaseQuery().CastRay(rayCast, JPH::RayCastSettings(), collector, {}, layerFilter, bodyFilter, {});

        std::sort(sResults.begin(), sResults.end(), [](const JPH::RayCastResult& a, const JPH::RayCastResult& b) { return a.mFraction < b.mFraction; });
        outHits.reserve(outHits.size() + sResults.size());
        Uint added = 0;
        for(const JPH::RayCastResult& result : sResults)
        {
            RaycastHit& hit = outHits.emplace_back();
            if(FillRayHit(*mPhysicsSystem, rayCast, result, maxDistance, hit))
                added++;
            else
                outHits.pop_back();
        }
        return added;
    }

    bool Physics::ShapeCast(const ColliderShapeDesc& shape, const glm::vec3& origin, const glm::quat& rotation, const glm::vec3& direction, float maxDistance, RaycastHit& outHit, const QueryFilter& filter) const
    {
        SURGE_PROFILE_FUNC("Physics::ShapeCast");
        mStats.Queries++;
        const float length = glm::length(direction);
        if(length <= 0.0f || maxDistance <= 0.0f)
            return false;

        const JPH::Vec3 displacement = ToJolt(direction / length * maxDistance);
        const LayerMaskFilter layerFilter(filter.LayerMask);
        const QueryBodyFilter bodyFilter(filter);
        return WithQueryShape(shape, [&](const JPH::Shape& queryShape) {
            const JPH::RShapeCast cast = JPH::RShapeCast::sFromWorldTransform(&queryShape, JPH::Vec3::sReplicate(1.0f),
                                                                               JPH::RMat44::sRotationTranslation(ToJolt(rotation).Normalized(), ToJoltR(origin)), displacement);
            JPH::ShapeCastSettings settings;
            settings.mReturnDeepestPoint = true; // Starting inside something: the deepest point instead of any
            JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector> collector;
            mPhysicsSystem->GetNarrowPhaseQuery().CastShape(cast, settings, JPH::RVec3::sZero(), collector, {}, layerFilter, bodyFilter, {});
            if(!collector.HadHit())
                return false;

            const JPH::ShapeCastResult& hit = collector.mHit;
            outHit.EnttID = mPhysicsSystem->GetBodyInterfaceNoLock().GetUserData(hit.mBodyID2);
            outHit.Point = ToGlm(hit.mContactPointOn2);
            outHit.Normal = ToGlm(-hit.mPenetrationAxis.NormalizedOr(JPH::Vec3::sAxisY()));
            outHit.Distance = hit.mFraction * maxDistance;
            return true;
        });
    }

    Uint Physics::Overlap(const ColliderShapeDesc& shape, const glm::vec3& center, const glm::quat& rotation, Vector<uint64_t>& outEntities, const QueryFilter& filter) const
    {
        SURGE_PROFILE_FUNC("Physics::Overlap");
        mStats.Queries++;
        const LayerMaskFilter layerFilter(filter.LayerMask);
        const QueryBodyFilter bodyFilter(filter);
        mQueryBodies.clear();
        WithQueryShape(shape, [&](const JPH::Shape& queryShape) {
            FirstHitPerBodyCollector collector(mQueryBodies);
            mPhysicsSystem->GetNarrowPhaseQuery().CollideShape(&queryShape, JPH::Vec3::sReplicate(1.0f), JPH::RMat44::sRotationTranslation(ToJolt(rotation).Normalized(), ToJoltR(center)),
                                                               JPH::CollideShapeSettings(), JPH::RVec3::sZero(), collector, {}, layerFilter, bodyFilter, {});
            return 0;
        });

        const JPH::BodyInterface& bodyInterface = mPhysicsSystem->GetBodyInterfaceNoLock();
        for(const uint64_t bodyID : mQueryBodies)
            outEntities.push_back(bodyInterface.GetUserData(JPH::BodyID(static_cast<JPH::uint32>(bodyID))));
        return static_cast<Uint>(mQueryBodies.size());
    }

    //////////////////////////////////////////////////////////////////////////
    // Characters
    //////////////////////////////////////////////////////////////////////////

    // Supporting contacts are those below the center of the capsule's bottom sphere
    static JPH::Plane GetSupportingVolume(const CharacterControllerComponent& cc)
    {
        const float radius = std::max(cc.Radius, 0.01f);
        const float bottomSphereCenter = cc.Center.y - std::max(cc.Height * 0.5f - radius, 0.01f);
        return JPH::Plane(JPH::Vec3::sAxisY(), -bottomSphereCenter);
    }

    JPH::ShapeRefC Physics::CreateCharacterShape(const CharacterControllerComponent& cc) const
    {
        const float radius = std::max(cc.Radius, 0.01f);
        const float halfCylinder = std::max(cc.Height * 0.5f - radius, 0.01f);
        return new JPH::RotatedTranslatedShape(ToJolt(cc.Center), JPH::Quat::sIdentity(), new JPH::CapsuleShape(halfCylinder, radius));
    }

    bool Physics::CreateCharacter(CharacterControllerComponent& cc, const glm::vec3& position, uint64_t userData)
    {
        CharacterRuntime& runtime = cc.Runtime;
        SG_ASSERT(!runtime.Character, "[Physics] CreateCharacter on a component that has a character already");

        JPH::Ref<JPH::CharacterVirtualSettings> settings = new JPH::CharacterVirtualSettings();
        settings->mShape = CreateCharacterShape(cc);
        settings->mMaxSlopeAngle = glm::radians(std::clamp(cc.MaxSlopeAngle, 0.0f, 89.0f));
        settings->mMass = std::max(cc.Mass, 0.01f);
        settings->mMaxStrength = std::max(cc.PushStrength, 0.0f);
        settings->mCharacterPadding = std::max(cc.SkinWidth, 0.001f);
        settings->mSupportingVolume = GetSupportingVolume(cc);
        if(cc.InnerBody)
        {
            settings->mInnerBodyShape = settings->mShape;
            settings->mInnerBodyLayer = PhysicsLayers::Make(PhysicsSettings::ClampLayer(cc.Layer), false);
        }

        JPH::CharacterVirtual* character = new JPH::CharacterVirtual(settings, ToJoltR(position), JPH::Quat::sIdentity(), userData, mPhysicsSystem);
        character->AddRef();
        character->SetListener(mCharacterListener);
        character->SetCharacterVsCharacterCollision(mCharacterVsCharacter);
        if(!cc.InnerBody)
            mCharacterVsCharacter->Add(character); // Others find characters with an inner body through that body

        runtime.Character = character;
        runtime.PreviousPosition = position;
        runtime.GroundState = CharacterGroundState::AIR;
        runtime.GroundUserData = NO_PHYSICS_ENTITY;
        runtime.ShapeDirty = false;
        mCharacterCount++;
        return true;
    }

    void Physics::DestroyCharacter(CharacterRuntime& runtime)
    {
        if(!runtime.Character)
            return;

        const JPH::BodyID innerBody = runtime.Character->GetInnerBodyID();
        if(!innerBody.IsInvalid())
            mContactListener.OnBodyRemoved(innerBody.GetIndexAndSequenceNumber()); // Its trigger contacts end now
        mCharacterVsCharacter->Remove(runtime.Character);
        runtime.Character->Release(); // Last reference: removes the inner body
        runtime.Character = nullptr;
        mCharacterCount--;
    }

    void Physics::StepCharacter(CharacterControllerComponent& cc, float deltaTime)
    {
        CharacterRuntime& runtime = cc.Runtime;
        JPH::CharacterVirtual* character = runtime.Character;
        if(!character)
            return;

        // Velocity as in Jolt's CharacterVirtual sample: on the ground it moves with the ground (platforms) plus the jump, in the air it keeps
        // its vertical speed; gravity always pulls, the scripts' horizontal velocity comes on top
        runtime.PreviousPosition = ToGlm(character->GetPosition());
        const JPH::Vec3 up = JPH::Vec3::sAxisY();
        const JPH::Vec3 gravity = mPhysicsSystem->GetGravity() * cc.GravityScale;
        character->UpdateGroundVelocity();
        const JPH::Vec3 currentVertical = up * character->GetLinearVelocity().Dot(up);
        const JPH::Vec3 groundVelocity = character->GetGroundVelocity();
        const bool onGround = character->GetGroundState() == JPH::CharacterBase::EGroundState::OnGround;

        JPH::Vec3 velocity;
        if(onGround && (currentVertical.GetY() - groundVelocity.GetY()) < 0.1f)
        {
            velocity = groundVelocity;
            if(runtime.JumpSpeed > 0.0f)
                velocity += up * runtime.JumpSpeed;
        }
        else
            velocity = currentVertical;
        runtime.JumpSpeed = 0.0f;

        velocity += gravity * deltaTime;
        velocity += character->CancelVelocityTowardsSteepSlopes(JPH::Vec3(runtime.DesiredVelocity.x, 0.0f, runtime.DesiredVelocity.z));
        if(runtime.HasOverrideVelocity)
        {
            velocity = ToJolt(runtime.OverrideVelocity);
            runtime.HasOverrideVelocity = false;
        }
        character->SetLinearVelocity(velocity);

        JPH::CharacterVirtual::ExtendedUpdateSettings update;
        update.mStickToFloorStepDown = JPH::Vec3(0.0f, -std::max(cc.StickToGround, 0.0f), 0.0f);
        update.mWalkStairsStepUp = JPH::Vec3(0.0f, std::max(cc.StepHeight, 0.0f), 0.0f);
        const JPH::ObjectLayer layer = PhysicsLayers::Make(PhysicsSettings::ClampLayer(cc.Layer), false);
        character->ExtendedUpdate(deltaTime, gravity, update, mPhysicsSystem->GetDefaultBroadPhaseLayerFilter(layer), mPhysicsSystem->GetDefaultLayerFilter(layer), CharacterBodyFilter(), {}, *mTempAllocator);

        switch(character->GetGroundState())
        {
            case JPH::CharacterBase::EGroundState::OnGround: runtime.GroundState = CharacterGroundState::GROUNDED; break;
            case JPH::CharacterBase::EGroundState::OnSteepGround: runtime.GroundState = CharacterGroundState::STEEP; break;
            default: runtime.GroundState = CharacterGroundState::AIR; break;
        }
        const bool supported = runtime.GroundState != CharacterGroundState::AIR;
        runtime.GroundNormal = supported ? ToGlm(character->GetGroundNormal()) : glm::vec3(0.0f, 1.0f, 0.0f);
        runtime.GroundUserData = supported ? character->GetGroundUserData() : NO_PHYSICS_ENTITY;
    }

    bool Physics::SetCharacterShape(CharacterControllerComponent& cc, bool allowOverlap)
    {
        JPH::CharacterVirtual* character = cc.Runtime.Character;
        if(!character)
            return false;

        const JPH::ShapeRefC shape = CreateCharacterShape(cc);
        const JPH::ObjectLayer layer = PhysicsLayers::Make(PhysicsSettings::ClampLayer(cc.Layer), false);
        const float maxPenetration = allowOverlap ? FLT_MAX : 1.5f * std::max(cc.SkinWidth, 0.001f);
        if(!character->SetShape(shape, maxPenetration, mPhysicsSystem->GetDefaultBroadPhaseLayerFilter(layer), mPhysicsSystem->GetDefaultLayerFilter(layer), CharacterBodyFilter(), {}, *mTempAllocator))
            return false;

        if(!character->GetInnerBodyID().IsInvalid())
            character->SetInnerBodyShape(shape);
        character->SetSupportingVolume(GetSupportingVolume(cc));
        cc.Runtime.ShapeDirty = false;
        return true;
    }

    void Physics::ApplyCharacterSettings(CharacterControllerComponent& cc)
    {
        JPH::CharacterVirtual* character = cc.Runtime.Character;
        if(!character)
            return;

        character->SetMaxSlopeAngle(glm::radians(std::clamp(cc.MaxSlopeAngle, 0.0f, 89.0f)));
        character->SetMass(std::max(cc.Mass, 0.01f));
        character->SetMaxStrength(std::max(cc.PushStrength, 0.0f));
        const JPH::BodyID innerBody = character->GetInnerBodyID();
        if(!innerBody.IsInvalid())
            mPhysicsSystem->GetBodyInterfaceNoLock().SetObjectLayer(innerBody, PhysicsLayers::Make(PhysicsSettings::ClampLayer(cc.Layer), false));
    }

    void Physics::SetCharacterPosition(CharacterRuntime& runtime, const glm::vec3& position)
    {
        if(!runtime.Character)
            return;
        runtime.Character->SetPosition(ToJoltR(position));
        runtime.PreviousPosition = position; // No blend from the old place
    }

    glm::vec3 Physics::GetCharacterPosition(const CharacterRuntime& runtime) const
    {
        return runtime.Character ? ToGlm(runtime.Character->GetPosition()) : glm::vec3(0.0f);
    }

    glm::vec3 Physics::GetCharacterVelocity(const CharacterRuntime& runtime) const
    {
        return runtime.Character ? ToGlm(runtime.Character->GetLinearVelocity()) : glm::vec3(0.0f);
    }

    RigidBodyID Physics::GetCharacterInnerBody(const CharacterRuntime& runtime) const
    {
        return runtime.Character ? runtime.Character->GetInnerBodyID().GetIndexAndSequenceNumber() : INVALID_RIGIDBODY_ID;
    }

    uint64_t Physics::GetCharacterUserData(const CharacterRuntime& runtime) const
    {
        return runtime.Character ? runtime.Character->GetUserData() : NO_PHYSICS_ENTITY;
    }

    float Physics::GetJumpSpeed(float height, float gravityScale) const
    {
        const float gravity = mPhysicsSystem->GetGravity().Length() * std::abs(gravityScale);
        return std::sqrt(2.0f * gravity * std::max(height, 0.0f));
    }

    //////////////////////////////////////////////////////////////////////////
    // Joints
    //////////////////////////////////////////////////////////////////////////

    static JPH::SpringSettings GetSpring(const JointEntry& joint)
    {
        return JPH::SpringSettings(JPH::ESpringMode::FrequencyAndDamping, std::max(joint.SpringFrequency, 0.0f), std::max(joint.SpringDamping, 0.0f));
    }

    static JPH::MotorSettings GetMotor(const JointEntry& joint)
    {
        const float limit = std::max(joint.MaxMotorForce, 0.0f);
        return JPH::MotorSettings(std::max(joint.SpringFrequency, 0.0f), std::max(joint.SpringDamping, 0.0f), limit, limit);
    }

    // Jolt wants hinge limits around the current angle: min in [-180, 0], max in [0, 180] degrees
    static void GetHingeLimits(const JointEntry& joint, float& outMin, float& outMax)
    {
        if(!joint.LimitsEnabled)
        {
            outMin = -JPH::JPH_PI;
            outMax = JPH::JPH_PI;
            return;
        }
        outMin = glm::radians(std::clamp(joint.LimitMin, -180.0f, 0.0f));
        outMax = glm::radians(std::clamp(joint.LimitMax, 0.0f, 180.0f));
    }

    static void GetSliderLimits(const JointEntry& joint, float& outMin, float& outMax)
    {
        outMin = joint.LimitsEnabled ? std::min(joint.LimitMin, 0.0f) : -FLT_MAX;
        outMax = joint.LimitsEnabled ? std::max(joint.LimitMax, 0.0f) : FLT_MAX;
    }

    // Motor state + target of a hinge/slider (other types have no motor)
    static void ApplyMotor(JPH::TwoBodyConstraint& constraint, const JointEntry& joint)
    {
        const JPH::EMotorState state = joint.Motor == JointMotorMode::VELOCITY ? JPH::EMotorState::Velocity :
                                       (joint.Motor == JointMotorMode::POSITION ? JPH::EMotorState::Position : JPH::EMotorState::Off);
        if(constraint.GetSubType() == JPH::EConstraintSubType::Hinge)
        {
            JPH::HingeConstraint& hinge = static_cast<JPH::HingeConstraint&>(constraint);
            hinge.GetMotorSettings() = GetMotor(joint);
            hinge.SetMotorState(state);
            hinge.SetTargetAngularVelocity(glm::radians(joint.MotorTarget));
            hinge.SetTargetAngle(glm::radians(joint.MotorTarget));
        }
        else if(constraint.GetSubType() == JPH::EConstraintSubType::Slider)
        {
            JPH::SliderConstraint& slider = static_cast<JPH::SliderConstraint&>(constraint);
            slider.GetMotorSettings() = GetMotor(joint);
            slider.SetMotorState(state);
            slider.SetTargetVelocity(joint.MotorTarget);
            slider.SetTargetPosition(joint.MotorTarget);
        }
    }

    bool Physics::CreateJoint(JointEntry& joint, RigidBodyID a, RigidBodyID b, const glm::vec3& worldAnchorA, const glm::vec3& worldAnchorB, const glm::vec3& worldAxis)
    {
        JointRuntime& runtime = joint.Runtime;
        SG_ASSERT(!runtime.Constraint, "[Physics] CreateJoint on a joint that has a constraint already");

        const JPH::BodyLockInterfaceNoLock& locks = mPhysicsSystem->GetBodyLockInterfaceNoLock();
        JPH::Body* bodyA = locks.TryGetBody(JPH::BodyID(a));
        JPH::Body* bodyB = b == INVALID_RIGIDBODY_ID ? &JPH::Body::sFixedToWorld : locks.TryGetBody(JPH::BodyID(b));
        if(!bodyA || !bodyB)
            return false;
        if(bodyA->IsStatic() && bodyB->IsStatic())
        {
            Log<Severity::Warn>("[Physics] Joint '{}' connects two static bodies (or a static body to the world): it does nothing", joint.Name);
            return false;
        }

        const JPH::RVec3 anchorA = ToJoltR(worldAnchorA);
        const JPH::Vec3 axis = ToJolt(worldAxis).NormalizedOr(JPH::Vec3::sAxisY());
        const JPH::Vec3 normal = axis.GetNormalizedPerpendicular();
        JPH::TwoBodyConstraint* constraint = nullptr;
        switch(joint.Type)
        {
            case JointType::FIXED:
            {
                JPH::FixedConstraintSettings settings; // World axes on both sides: keeps the current relative orientation
                settings.mSpace = JPH::EConstraintSpace::WorldSpace;
                settings.mPoint1 = settings.mPoint2 = anchorA;
                constraint = settings.Create(*bodyA, *bodyB);
                break;
            }
            case JointType::HINGE:
            {
                JPH::HingeConstraintSettings settings;
                settings.mSpace = JPH::EConstraintSpace::WorldSpace;
                settings.mPoint1 = settings.mPoint2 = anchorA;
                settings.mHingeAxis1 = settings.mHingeAxis2 = axis;
                settings.mNormalAxis1 = settings.mNormalAxis2 = normal;
                GetHingeLimits(joint, settings.mLimitsMin, settings.mLimitsMax);
                settings.mLimitsSpringSettings = GetSpring(joint);
                settings.mMotorSettings = GetMotor(joint);
                constraint = settings.Create(*bodyB, *bodyA); // Jolt measures body 2 against body 1: the owner turning around +Axis reads positive
                break;
            }
            case JointType::DISTANCE:
            {
                JPH::DistanceConstraintSettings settings; // Without limits: a rod of the current length
                settings.mSpace = JPH::EConstraintSpace::WorldSpace;
                settings.mPoint1 = anchorA;
                settings.mPoint2 = ToJoltR(worldAnchorB);
                if(joint.LimitsEnabled)
                {
                    settings.mMinDistance = std::max(joint.LimitMin, 0.0f);
                    settings.mMaxDistance = std::max(joint.LimitMax, settings.mMinDistance);
                }
                settings.mLimitsSpringSettings = GetSpring(joint);
                constraint = settings.Create(*bodyA, *bodyB);
                break;
            }
            case JointType::POINT:
            {
                JPH::PointConstraintSettings settings;
                settings.mSpace = JPH::EConstraintSpace::WorldSpace;
                settings.mPoint1 = settings.mPoint2 = anchorA;
                constraint = settings.Create(*bodyA, *bodyB);
                break;
            }
            case JointType::SLIDER:
            {
                JPH::SliderConstraintSettings settings;
                settings.mSpace = JPH::EConstraintSpace::WorldSpace;
                settings.mAutoDetectPoint = false;
                settings.mPoint1 = settings.mPoint2 = anchorA;
                settings.SetSliderAxis(axis);
                GetSliderLimits(joint, settings.mLimitsMin, settings.mLimitsMax);
                settings.mLimitsSpringSettings = GetSpring(joint);
                settings.mMotorSettings = GetMotor(joint);
                constraint = settings.Create(*bodyB, *bodyA); // The owner moving along +Axis reads positive (Jolt: body 2 relative to body 1)
                break;
            }
            case JointType::COUNT: break;
        }
        if(!constraint)
            return false;

        constraint->AddRef();
        constraint->SetEnabled(joint.Enabled);
        ApplyMotor(*constraint, joint);
        mPhysicsSystem->AddConstraint(constraint);

        runtime.Constraint = constraint;
        runtime.BodyA = a;
        runtime.BodyB = b;
        runtime.FiltersPair = !joint.CollideConnected && b != INVALID_RIGIDBODY_ID;
        if(runtime.FiltersPair)
        {
            JPH::BodyInterface& bodyInterface = mPhysicsSystem->GetBodyInterfaceNoLock();
            bodyInterface.SetCollisionGroup(JPH::BodyID(a), JPH::CollisionGroup(mJointGroupFilter, a, 0));
            bodyInterface.SetCollisionGroup(JPH::BodyID(b), JPH::CollisionGroup(mJointGroupFilter, b, 0));
            mJointGroupFilter->Add(a, b);
        }

        JPH::BodyInterface& bodyInterface = mPhysicsSystem->GetBodyInterfaceNoLock();
        if(!bodyA->IsStatic())
            bodyInterface.ActivateBody(bodyA->GetID());
        if(!bodyB->IsStatic())
            bodyInterface.ActivateBody(bodyB->GetID());
        mBodyJointCounts[JPH::BodyID(a).GetIndex()]++;
        if(b != INVALID_RIGIDBODY_ID)
            mBodyJointCounts[JPH::BodyID(b).GetIndex()]++;
        mJointCount++;
        return true;
    }

    void Physics::DestroyJoint(JointRuntime& runtime)
    {
        JPH::TwoBodyConstraint* constraint = runtime.Constraint;
        if(!constraint)
            return;

        if(runtime.FiltersPair)
            mJointGroupFilter->Remove(runtime.BodyA, runtime.BodyB);

        // Bodies resting against the joint must not keep sleeping in mid air
        JPH::BodyInterface& bodyInterface = mPhysicsSystem->GetBodyInterfaceNoLock();
        for(const JPH::Body* body : { constraint->GetBody1(), constraint->GetBody2() })
        {
            if(body && !body->IsStatic())
                bodyInterface.ActivateBody(body->GetID());
        }

        mPhysicsSystem->RemoveConstraint(constraint);
        constraint->Release();
        runtime.Constraint = nullptr;
        runtime.FiltersPair = false;
        for(const RigidBodyID bodyID : { runtime.BodyA, runtime.BodyB })
        {
            if(bodyID == INVALID_RIGIDBODY_ID)
                continue;
            uint32_t& count = mBodyJointCounts[JPH::BodyID(bodyID).GetIndex()];
            SG_ASSERT(count > 0, "[Physics] Per body joint counts out of sync");
            count--;
        }
        mJointCount--;
    }

    Uint Physics::GetBodyJointCount(RigidBodyID rbID) const
    {
        if(rbID == INVALID_RIGIDBODY_ID)
            return 0;
        const uint32_t index = JPH::BodyID(rbID).GetIndex();
        SG_ASSERT(index < mBodyJointCounts.size(), "[Physics] Body index beyond the world's body slots");
        return mBodyJointCounts[index];
    }

    void Physics::ApplyJointSettings(const JointEntry& joint)
    {
        JPH::TwoBodyConstraint* constraint = joint.Runtime.Constraint;
        if(!constraint)
            return;

        constraint->SetEnabled(joint.Enabled);
        switch(constraint->GetSubType())
        {
            case JPH::EConstraintSubType::Hinge:
            {
                JPH::HingeConstraint& hinge = static_cast<JPH::HingeConstraint&>(*constraint);
                float limitMin = 0.0f, limitMax = 0.0f;
                GetHingeLimits(joint, limitMin, limitMax);
                hinge.SetLimits(limitMin, limitMax);
                hinge.SetLimitsSpringSettings(GetSpring(joint));
                break;
            }
            case JPH::EConstraintSubType::Slider:
            {
                JPH::SliderConstraint& slider = static_cast<JPH::SliderConstraint&>(*constraint);
                float limitMin = 0.0f, limitMax = 0.0f;
                GetSliderLimits(joint, limitMin, limitMax);
                slider.SetLimits(limitMin, limitMax);
                slider.SetLimitsSpringSettings(GetSpring(joint));
                break;
            }
            case JPH::EConstraintSubType::Distance:
            {
                JPH::DistanceConstraint& distance = static_cast<JPH::DistanceConstraint&>(*constraint);
                if(joint.LimitsEnabled)
                {
                    const float minDistance = std::max(joint.LimitMin, 0.0f);
                    distance.SetDistance(minDistance, std::max(joint.LimitMax, minDistance));
                }
                distance.SetLimitsSpringSettings(GetSpring(joint));
                break;
            }
            default: break;
        }
        ApplyMotor(*constraint, joint);

        JPH::BodyInterface& bodyInterface = mPhysicsSystem->GetBodyInterfaceNoLock();
        for(const JPH::Body* body : { constraint->GetBody1(), constraint->GetBody2() })
        {
            if(body && !body->IsStatic())
                bodyInterface.ActivateBody(body->GetID());
        }
    }

    static float Length2(const JPH::Vector<2>& v) { return std::sqrt(v[0] * v[0] + v[1] * v[1]); }

    bool Physics::IsJointOverloaded(const JointEntry& joint, float deltaTime) const
    {
        const JPH::TwoBodyConstraint* constraint = joint.Runtime.Constraint;
        if(!constraint || !constraint->GetEnabled() || deltaTime <= 0.0f || (joint.BreakForce <= 0.0f && joint.BreakTorque <= 0.0f))
            return false;

        // Lambdas are the impulses of the last step: divided by its length they are the force/torque the joint held
        float positionLambda = 0.0f;
        float rotationLambda = 0.0f;
        switch(constraint->GetSubType())
        {
            case JPH::EConstraintSubType::Fixed:
            {
                const JPH::FixedConstraint& fixed = static_cast<const JPH::FixedConstraint&>(*constraint);
                positionLambda = fixed.GetTotalLambdaPosition().Length();
                rotationLambda = fixed.GetTotalLambdaRotation().Length();
                break;
            }
            case JPH::EConstraintSubType::Hinge:
            {
                const JPH::HingeConstraint& hinge = static_cast<const JPH::HingeConstraint&>(*constraint);
                positionLambda = hinge.GetTotalLambdaPosition().Length();
                rotationLambda = Length2(hinge.GetTotalLambdaRotation());
                break;
            }
            case JPH::EConstraintSubType::Point:
                positionLambda = static_cast<const JPH::PointConstraint&>(*constraint).GetTotalLambdaPosition().Length();
                break;
            case JPH::EConstraintSubType::Distance:
                positionLambda = std::abs(static_cast<const JPH::DistanceConstraint&>(*constraint).GetTotalLambdaPosition());
                break;
            case JPH::EConstraintSubType::Slider:
            {
                const JPH::SliderConstraint& slider = static_cast<const JPH::SliderConstraint&>(*constraint);
                positionLambda = Length2(slider.GetTotalLambdaPosition());
                rotationLambda = slider.GetTotalLambdaRotation().Length();
                break;
            }
            default: break;
        }

        return (joint.BreakForce > 0.0f && positionLambda / deltaTime > joint.BreakForce) || (joint.BreakTorque > 0.0f && rotationLambda / deltaTime > joint.BreakTorque);
    }

    float Physics::GetJointValue(const JointEntry& joint) const
    {
        const JPH::TwoBodyConstraint* constraint = joint.Runtime.Constraint;
        if(!constraint)
            return 0.0f;

        switch(constraint->GetSubType())
        {
            case JPH::EConstraintSubType::Hinge: return glm::degrees(static_cast<const JPH::HingeConstraint&>(*constraint).GetCurrentAngle());
            case JPH::EConstraintSubType::Slider: return static_cast<const JPH::SliderConstraint&>(*constraint).GetCurrentPosition();
            case JPH::EConstraintSubType::Distance:
            {
                const JPH::RVec3 pointA = constraint->GetBody1()->GetCenterOfMassTransform() * constraint->GetConstraintToBody1Matrix().GetTranslation();
                const JPH::RVec3 pointB = constraint->GetBody2()->GetCenterOfMassTransform() * constraint->GetConstraintToBody2Matrix().GetTranslation();
                return static_cast<float>((pointB - pointA).Length());
            }
            default: return 0.0f;
        }
    }

}  // namespace Surge
