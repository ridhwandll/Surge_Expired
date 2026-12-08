// Copyright (c) - SurgeTechnologies - All rights reserved
#include "ContactListener.hpp"
#include <Jolt/Physics/Collision/Shape/SubShapeIDPair.h>
#include <algorithm>

namespace Surge
{
    namespace
    {
        FORCEINLINE uint32_t BodyIndex(uint32_t bodyID) { return JPH::BodyID(bodyID).GetIndex(); }
        FORCEINLINE uint32_t LowBody(uint64_t key) { return static_cast<uint32_t>(key & 0xFFFFFFFFull); }
        FORCEINLINE uint32_t HighBody(uint64_t key) { return static_cast<uint32_t>(key >> 32); }

        // Average of the manifold's points, the normal from body 2 toward body 1 and the speed body 1 and 2 approach each other with
        ContactPoint MakeContactPoint(const JPH::Body& body1, const JPH::Body& body2, const JPH::ContactManifold& manifold)
        {
            ContactPoint contact;
            const Uint count = static_cast<Uint>(manifold.mRelativeContactPointsOn1.size());
            JPH::RVec3 point = manifold.mBaseOffset;
            if(count > 0)
            {
                JPH::Vec3 sum = JPH::Vec3::sZero();
                for(Uint i = 0; i < count; i++)
                    sum += manifold.mRelativeContactPointsOn1[i];
                point += sum / static_cast<float>(count);
            }

            const JPH::Vec3 normal = -manifold.mWorldSpaceNormal; // Jolt's normal moves body 2 out of body 1
            const JPH::Vec3 relativeVelocity = body1.GetPointVelocity(point) - body2.GetPointVelocity(point);
            contact.Point = glm::vec3(static_cast<float>(point.GetX()), static_cast<float>(point.GetY()), static_cast<float>(point.GetZ()));
            contact.Normal = glm::vec3(normal.GetX(), normal.GetY(), normal.GetZ());
            contact.Speed = std::max(0.0f, -relativeVelocity.Dot(normal)); // Body 1 moving against the normal = into body 2
            return contact;
        }

    } // namespace

    uint64_t ContactListener::PairKey(uint32_t bodyA, uint32_t bodyB)
    {
        const uint64_t low = std::min(bodyA, bodyB);
        const uint64_t high = std::max(bodyA, bodyB);
        return (high << 32) | low;
    }

    JPH::ValidateResult ContactListener::OnContactValidate(const JPH::Body& /*inBody1*/, const JPH::Body& /*inBody2*/, JPH::RVec3Arg /*inBaseOffset*/, const JPH::CollideShapeResult& /*inCollisionResult*/)
    {
        return JPH::ValidateResult::AcceptAllContactsForThisBodyPair; // Accept all collisions by default
    }

    void ContactListener::OnContactAdded(const JPH::Body& inBody1, const JPH::Body& inBody2, const JPH::ContactManifold& inManifold, JPH::ContactSettings& /*ioSettings*/)
    {
        // Pairs no script listens to end here, before the lock
        if(!mReportsContacts[inBody1.GetID().GetIndex()] && !mReportsContacts[inBody2.GetID().GetIndex()])
            return;

        const uint64_t key = PairKey(inBody1.GetID().GetIndexAndSequenceNumber(), inBody2.GetID().GetIndexAndSequenceNumber());
        std::lock_guard<std::mutex> lock(mMutex);
        bool added = false;
        BodyPairContact& contact = FindOrAddPair(key, added);
        contact.SubShapeContacts++;
        if(!added)
            return; // The pair already touches through another sub shape

        // Built once per pair, not per sub shape contact (Jolt locks both bodies for this call)
        contact.EnttIDA = static_cast<uint64_t>(inBody1.GetUserData());
        contact.EnttIDB = static_cast<uint64_t>(inBody2.GetUserData());
        contact.IsTrigger = inBody1.IsSensor() || inBody2.IsSensor();
        contact.Contact = MakeContactPoint(inBody1, inBody2, inManifold);
        mCollisionQueue.push_back({ contact.EnttIDA, contact.EnttIDB, CollisionEventType::ENTER, contact.IsTrigger, contact.Contact });
    }

    void ContactListener::OnContactRemoved(const JPH::SubShapeIDPair& inSubShapePair)
    {
        // Bodies may already be gone here, everything needed was stored when the contact started
        const uint64_t key = PairKey(inSubShapePair.GetBody1ID().GetIndexAndSequenceNumber(), inSubShapePair.GetBody2ID().GetIndexAndSequenceNumber());

        std::lock_guard<std::mutex> lock(mMutex);
        const size_t slot = FindPair(key);
        if(slot == NO_SLOT)
            return; // Never reported (no script on either body), or ended by OnBodyRemoved

        BodyPairContact& contact = mPairs[slot];
        if(--contact.SubShapeContacts == 0)
        {
            mCollisionQueue.push_back({ contact.EnttIDA, contact.EnttIDB, CollisionEventType::EXIT, contact.IsTrigger, contact.Contact });
            ErasePairAt(slot);
        }
    }

    void ContactListener::SetMaxBodies(uint32_t maxBodies)
    {
        {
            std::lock_guard<std::mutex> lock(mMutex);
            mOpenPairsPerBody.assign(maxBodies, 0u);
            mReportsContacts.assign(maxBodies, 0);
            if(mPairs.empty())
                ResizePairs(INITIAL_PAIR_SLOTS_LOG2);
        }
        Reset();
    }

    void ContactListener::SetReportsContacts(uint32_t bodyID, bool reports)
    {
        const uint32_t index = BodyIndex(bodyID);
        SG_ASSERT(index < mReportsContacts.size(), "[Physics] Body index beyond the world's body slots (SetMaxBodies)");
        mReportsContacts[index] = reports ? 1 : 0;
    }

    void ContactListener::OnBodyRemoved(uint32_t bodyID)
    {
        const uint32_t index = BodyIndex(bodyID);
        SG_ASSERT(index < mOpenPairsPerBody.size(), "[Physics] Body index beyond the world's body slots (SetMaxBodies)");
        mReportsContacts[index] = 0; // The next body in this slot starts silent

        // Most bodies leave without open pairs (bullets, debris, every body of an ending scene after Reset): no search at all
        std::lock_guard<std::mutex> lock(mMutex);
        for(size_t slot = 0; mOpenPairsPerBody[index] > 0 && slot < mPairs.size();)
        {
            const BodyPairContact& contact = mPairs[slot];
            if(contact.Key != EMPTY_KEY && (LowBody(contact.Key) == bodyID || HighBody(contact.Key) == bodyID))
            {
                mCollisionQueue.push_back({ contact.EnttIDA, contact.EnttIDB, CollisionEventType::EXIT, contact.IsTrigger, contact.Contact });
                ErasePairAt(slot); // A later entry of the cluster may shift into this slot: look at it again
                continue;
            }
            slot++;
        }
    }

    void ContactListener::Reset()
    {
        std::lock_guard<std::mutex> lock(mMutex);
        mCollisionQueue.clear();
        for(BodyPairContact& contact : mPairs)
            contact.Key = EMPTY_KEY;
        mPairCount = 0;
        std::fill(mOpenPairsPerBody.begin(), mOpenPairsPerBody.end(), 0u);
    }

    void ContactListener::FlushEvents(Vector<CollisionEvent>& out)
    {
        out.clear();
        std::lock_guard<std::mutex> lock(mMutex);
        mCollisionQueue.swap(out);
    }

    size_t ContactListener::FindPair(uint64_t key) const
    {
        SG_ASSERT(!mPairs.empty(), "[Physics] SetMaxBodies sizes the contact table before any body exists");
        const size_t mask = mPairs.size() - 1;
        for(size_t slot = HomeSlot(key);; slot = (slot + 1) & mask)
        {
            if(mPairs[slot].Key == key)
                return slot;
            if(mPairs[slot].Key == EMPTY_KEY)
                return NO_SLOT;
        }
    }

    ContactListener::BodyPairContact& ContactListener::FindOrAddPair(uint64_t key, bool& outAdded)
    {
        SG_ASSERT(!mPairs.empty(), "[Physics] SetMaxBodies sizes the contact table before any body exists");
        SG_ASSERT(key != EMPTY_KEY, "[Physics] A body pair never has the empty key");

        // At most half full: probes stay short and an empty slot always ends them
        if((mPairCount + 1) * 2 > mPairs.size())
            ResizePairs(64 - mPairShift + 1);

        const size_t mask = mPairs.size() - 1;
        size_t slot = HomeSlot(key);
        for(; mPairs[slot].Key != EMPTY_KEY; slot = (slot + 1) & mask)
        {
            if(mPairs[slot].Key == key)
            {
                outAdded = false;
                return mPairs[slot];
            }
        }

        BodyPairContact& contact = mPairs[slot];
        contact = BodyPairContact();
        contact.Key = key;
        mPairCount++;
        mOpenPairsPerBody[BodyIndex(LowBody(key))]++;
        mOpenPairsPerBody[BodyIndex(HighBody(key))]++;
        outAdded = true;
        return contact;
    }

    void ContactListener::ErasePairAt(size_t slot)
    {
        const uint64_t key = mPairs[slot].Key;
        SG_ASSERT(key != EMPTY_KEY, "[Physics] ErasePairAt takes an occupied slot");
        SG_ASSERT(mOpenPairsPerBody[BodyIndex(LowBody(key))] > 0 && mOpenPairsPerBody[BodyIndex(HighBody(key))] > 0, "[Physics] Open pair counts out of sync with the table");
        mOpenPairsPerBody[BodyIndex(LowBody(key))]--;
        mOpenPairsPerBody[BodyIndex(HighBody(key))]--;
        mPairCount--;

        // Backward shift: the following entries of the cluster that may live in the hole move into it, so lookups never meet tombstones
        const size_t mask = mPairs.size() - 1;
        size_t hole = slot;
        for(size_t next = (hole + 1) & mask; mPairs[next].Key != EMPTY_KEY; next = (next + 1) & mask)
        {
            // Movable when the hole lies between its home slot and where it sits (cyclically)
            const size_t home = HomeSlot(mPairs[next].Key);
            if(((next - home) & mask) >= ((next - hole) & mask))
            {
                mPairs[hole] = mPairs[next];
                hole = next;
            }
        }
        mPairs[hole].Key = EMPTY_KEY;
    }

    void ContactListener::ResizePairs(uint32_t slotsLog2)
    {
        // Rehash into a bigger table: only when the open pairs reach a new high, the capacity then stays for the session(s)
        Vector<BodyPairContact> old = std::move(mPairs);
        mPairs.assign(size_t(1) << slotsLog2, BodyPairContact());
        mPairShift = 64 - slotsLog2;
        mPairCount = 0;
        const size_t mask = mPairs.size() - 1;
        for(const BodyPairContact& contact : old)
        {
            if(contact.Key == EMPTY_KEY)
                continue;
            size_t slot = HomeSlot(contact.Key);
            while(mPairs[slot].Key != EMPTY_KEY)
                slot = (slot + 1) & mask;
            mPairs[slot] = contact;
            mPairCount++;
        }
    }

}
