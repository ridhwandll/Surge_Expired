// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Defines.hpp"
#include "Surge/Core/Vector.hpp"
#include "Surge/Physics/PhysicsRuntime.hpp"
#include <Jolt/Jolt.h>
#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <glm/ext/vector_float3.hpp>
#include <mutex>
#include <unordered_map>

namespace Surge
{
    enum class CollisionEventType : uint8_t
    {
        ENTER,
        EXIT
    };

    struct CollisionEvent
    {
        uint64_t EnttIDA;
        uint64_t EnttIDB;
        CollisionEventType Type = CollisionEventType::ENTER;
        bool IsTrigger = false; // One of the bodies is a sensor
        ContactPoint Contact; // From the first contact of the pair (EXIT carries the ENTER's), normal from B toward A
    };

    class ContactListener : public JPH::ContactListener
    {
    public:
        virtual JPH::ValidateResult OnContactValidate(const JPH::Body& inBody1, const JPH::Body& inBody2, JPH::RVec3Arg inBaseOffset, const JPH::CollideShapeResult& inCollisionResult) override;
        virtual void OnContactAdded(const JPH::Body& inBody1, const JPH::Body& inBody2, const JPH::ContactManifold& inManifold, JPH::ContactSettings& ioSettings) override;
        virtual void OnContactRemoved(const JPH::SubShapeIDPair& inSubShapePair) override;

        // Main thread: a body is being destroyed, its open contacts end now (Jolt may not report them anymore)
        void OnBodyRemoved(uint32_t bodyID);

        // Main thread: drops every pending event and open contact (a new play session starts)
        void Reset();

        // Main thread: swaps the queued events into 'out' (cleared first, capacities are kept on both sides: no allocation once warm)
        void FlushEvents(Vector<CollisionEvent>& out);

    private:
        // Jolt reports contacts per sub shape pair, counted per body pair: ENTER on the first, EXIT when the last one ends
        struct BodyPairContact
        {
            uint64_t EnttIDA;
            uint64_t EnttIDB;
            Uint SubShapeContacts = 0;
            bool IsTrigger = false;
            ContactPoint Contact;
        };

        static uint64_t PairKey(uint32_t bodyA, uint32_t bodyB);

    private:
        std::mutex mMutex; // Jolt calls Added/Removed from its worker threads
        Vector<CollisionEvent> mCollisionQueue;
        std::unordered_map<uint64_t, BodyPairContact> mOpenContacts;
    };
}
