// Copyright (c) - SurgeTechnologies - All rights reserved
#include "ContactListener.hpp"
#include <Jolt/Physics/Collision/Shape/SubShapeIDPair.h>
#include <algorithm>

namespace Surge
{
    uint64_t ContactListener::PairKey(uint32_t bodyA, uint32_t bodyB)
    {
        const uint64_t low = std::min(bodyA, bodyB);
        const uint64_t high = std::max(bodyA, bodyB);
        return (high << 32) | low;
    }

    JPH::ValidateResult ContactListener::OnContactValidate(const JPH::Body& /*inBody1*/, const JPH::Body& /*inBody2*/, JPH::RVec3Arg /*inBaseOffset*/, const JPH::CollideShapeResult& /*inCollisionResult*/)
    {
        // Accept all collisions by default
        return JPH::ValidateResult::AcceptAllContactsForThisBodyPair;
    }

    // Average of the manifold's points, the normal from body 2 toward body 1 and the speed body 1 and 2 approach each other with
    static ContactPoint MakeContactPoint(const JPH::Body& body1, const JPH::Body& body2, const JPH::ContactManifold& manifold)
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

    void ContactListener::OnContactAdded(const JPH::Body& inBody1, const JPH::Body& inBody2, const JPH::ContactManifold& inManifold, JPH::ContactSettings& /*ioSettings*/)
    {
        const uint64_t key = PairKey(inBody1.GetID().GetIndexAndSequenceNumber(), inBody2.GetID().GetIndexAndSequenceNumber());
        const ContactPoint point = MakeContactPoint(inBody1, inBody2, inManifold); // Outside the lock: bodies are locked by Jolt for this call

        std::lock_guard<std::mutex> lock(mMutex);
        BodyPairContact& contact = mOpenContacts[key];
        if(contact.SubShapeContacts++ > 0)
            return; // The pair already touches through another sub shape

        contact.EnttIDA = static_cast<uint64_t>(inBody1.GetUserData());
        contact.EnttIDB = static_cast<uint64_t>(inBody2.GetUserData());
        contact.IsTrigger = inBody1.IsSensor() || inBody2.IsSensor();
        contact.Contact = point;
        mCollisionQueue.push_back({ contact.EnttIDA, contact.EnttIDB, CollisionEventType::ENTER, contact.IsTrigger, point });
    }

    void ContactListener::OnContactRemoved(const JPH::SubShapeIDPair& inSubShapePair)
    {
        // Bodies may already be gone here, everything needed was stored when the contact started
        const uint64_t key = PairKey(inSubShapePair.GetBody1ID().GetIndexAndSequenceNumber(), inSubShapePair.GetBody2ID().GetIndexAndSequenceNumber());

        std::lock_guard<std::mutex> lock(mMutex);
        auto it = mOpenContacts.find(key);
        if(it == mOpenContacts.end())
            return;

        if(--it->second.SubShapeContacts == 0)
        {
            mCollisionQueue.push_back({ it->second.EnttIDA, it->second.EnttIDB, CollisionEventType::EXIT, it->second.IsTrigger, it->second.Contact });
            mOpenContacts.erase(it);
        }
    }

    void ContactListener::OnBodyRemoved(uint32_t bodyID)
    {
        std::lock_guard<std::mutex> lock(mMutex);
        for(auto it = mOpenContacts.begin(); it != mOpenContacts.end();)
        {
            const uint32_t low = static_cast<uint32_t>(it->first & 0xFFFFFFFFull);
            const uint32_t high = static_cast<uint32_t>(it->first >> 32);
            if(low == bodyID || high == bodyID)
            {
                mCollisionQueue.push_back({ it->second.EnttIDA, it->second.EnttIDB, CollisionEventType::EXIT, it->second.IsTrigger, it->second.Contact });
                it = mOpenContacts.erase(it);
            }
            else
                ++it;
        }
    }

    void ContactListener::Reset()
    {
        std::lock_guard<std::mutex> lock(mMutex);
        mCollisionQueue.clear();
        mOpenContacts.clear();
    }

    void ContactListener::FlushEvents(Vector<CollisionEvent>& out)
    {
        out.clear();
        std::lock_guard<std::mutex> lock(mMutex);
        mCollisionQueue.swap(out);
    }

}
