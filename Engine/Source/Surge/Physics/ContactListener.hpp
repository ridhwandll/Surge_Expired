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
        ContactPoint Contact;   // From the first contact of the pair (EXIT carries the ENTER's), normal from B toward A
    };

    // Turns Jolt's contact callbacks into the per entity pair Enter/Exit events scripts receive (OnCollision*/OnTrigger*).
    //
    // Jolt reports contacts per sub shape pair (one collider of each body) from its worker threads, in the middle of a step: OnContactAdded when two colliders start
    // touching, OnContactRemoved (IDs only, the bodies may be gone) when they stop. A body with several colliders touching another gives several of them, so they are
    // counted per body pair: the first one queues ENTER, the last one to end queues EXIT and forgets the pair.
    //
    // - Pair key: both bodies' index + sequence numbers, the smaller one in the low half (order independent; a recycled body slot has a new sequence number, so it never matches an old pair)
    // - Open pairs: a flat open addressing table (linear probing, backward shift deletion, at most half full) behind one mutex.
    //   It only grows when the open pairs reach a new high and keeps its capacity across Reset: no allocation per contact.
    //   Each pair keeps the entity handles, whether a sensor is involved (OnTrigger* instead of OnCollision*) and the contact
    //   point of its first manifold, which its EXIT carries too.
    // - Reporting (mReportsContacts, a byte per body index): only bodies of entities with a ScriptComponent report (Scene's CreateBody, CreateCharacter and an
    //   on_construct<ScriptComponent> hook). A pair where neither body reports is dropped before the lock, nobody would read its events.
    // - Removal (mOpenPairsPerBody): Jolt may not report the contacts of a destroyed body, so Physics calls OnBodyRemoved first.
    //   It queues the EXITs itself, and a body without open pairs (most of them) leaves without searching the table.
    //
    // Events are queued under the lock and swapped out by Scene::DispatchPhysicsEvents (FlushEvents) at the start of the same frame's
    // script update, right after the steps; EXITs queued later (a body destroyed at frame end) wait for the next frame.
    // Both entities hear about it, the normal flipped for B. Character controllers are not Jolt bodies: their hits come from Physics'
    // CharacterHitListener (OnControllerHit); only a character's inner body goes through here.
    class ContactListener : public JPH::ContactListener
    {
    public:
        virtual JPH::ValidateResult OnContactValidate(const JPH::Body& inBody1, const JPH::Body& inBody2, JPH::RVec3Arg inBaseOffset, const JPH::CollideShapeResult& inCollisionResult) override;
        virtual void OnContactAdded(const JPH::Body& inBody1, const JPH::Body& inBody2, const JPH::ContactManifold& inManifold, JPH::ContactSettings& ioSettings) override;
        virtual void OnContactRemoved(const JPH::SubShapeIDPair& inSubShapePair) override;

        // (Rid) Everything below is on Main thread -----------------------------------------------------------------------------------------------------

        // The world is empty: sizes the per body state for the world's body slots and drops everything
        void SetMaxBodies(uint32_t maxBodies);

        // Between steps: only pairs where one of the bodies reports produce events (bodies of entities with scripts).
        // Nobody else reads them, so the other pairs cost one flag check in Jolt's workers
        void SetReportsContacts(uint32_t bodyID, bool reports);

        // A body is being destroyed, its open contacts end now (Jolt may not report them anymore)
        void OnBodyRemoved(uint32_t bodyID);

        // Drops every pending event and open contact (a new play session starts, a scene ends)
        void Reset();

        // Swaps the queued events into 'out' (cleared first, capacities are kept on both sides: no allocation once warm)
        void FlushEvents(Vector<CollisionEvent>& out);

    private:
        // Jolt reports contacts per sub shape pair, counted per body pair: ENTER on the first, EXIT when the last one ends
        struct BodyPairContact
        {
            uint64_t Key = 0; // PairKey, EMPTY_KEY = free slot
            uint64_t EnttIDA = 0;
            uint64_t EnttIDB = 0;
            Uint SubShapeContacts = 0;
            bool IsTrigger = false;
            ContactPoint Contact;
        };

        // Open addressing (linear probing, backward shift deletion, at most half full): a contact starting or ending never allocates,
        // the table only grows when the open pairs reach a new high, and Reset keeps its capacity
        static constexpr uint64_t EMPTY_KEY = 0; // Never a pair: the higher body ID of two different bodies is at least 1
        static constexpr size_t NO_SLOT = ~size_t(0);
        static constexpr uint32_t INITIAL_PAIR_SLOTS_LOG2 = 10;

        static uint64_t PairKey(uint32_t bodyA, uint32_t bodyB);
        size_t HomeSlot(uint64_t key) const { return static_cast<size_t>((key * 0x9E3779B97F4A7C15ull) >> mPairShift); } // Fibonacci hashing
        size_t FindPair(uint64_t key) const;
        BodyPairContact& FindOrAddPair(uint64_t key, bool& outAdded);
        void ErasePairAt(size_t slot);
        void ResizePairs(uint32_t slotsLog2);

    private:
        std::mutex mMutex;
        Vector<CollisionEvent> mCollisionQueue; // ENTER/EXIT events of this step, swapped out by FlushEvents (capacity kept on both sides)
        Vector<BodyPairContact> mPairs;         // The open pair table: power of two slots, Key == EMPTY_KEY marks a free one
        size_t mPairCount = 0;                  // Occupied slots in mPairs: the table doubles before it gets more than half full
        uint32_t mPairShift = 64;               // 64 - log2(mPairs.size()): HomeSlot keeps the top bits of the hash (64 = no table yet)
        Vector<uint32_t> mOpenPairsPerBody;     // By body index: a body without open pairs is removed without searching the table
        Vector<uint8_t> mReportsContacts;       // By body index, 1 = its pairs produce events; written between steps only (read without the lock)
    };
}
