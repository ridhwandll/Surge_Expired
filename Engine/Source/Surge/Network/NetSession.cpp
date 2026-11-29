// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Surge/Network/NetSession.hpp"
#include "Surge/Core/Logger/Logger.hpp"
#include <enet/enet.h>
#include <cstring>
#include <format>

namespace Surge
{
    static constexpr uint32_t CONTROL_HASH = 0;
    static constexpr Byte CONTROL_WELCOME = 1;
    static constexpr Uint MIN_TIMEOUT_MS = 5000;
    static void* const ACCEPTED = reinterpret_cast<void*>(static_cast<uintptr_t>(1)); // ENetPeer::data of a peer that passed the handshake

    static bool IsAccepted(const ENetPeer* peer)
    {
        return peer->data != nullptr;
    }

    bool NetSession::Host(uint16_t port, Uint maxPeers, uint32_t gameKey, Uint maxMessageSize, String& outError)
    {
        Stop();

        ENetAddress address = {};
        address.host = ENET_HOST_ANY;
        address.port = port;

        // One spare slot: a client past maxPeers still gets through, to be told FULL instead of timing out
        mHost = enet_host_create(&address, maxPeers + 1, CHANNEL_COUNT, 0, 0);
        if(!mHost)
        {
            outError = std::format("cannot open UDP port {} (already in use?)", port);
            return false;
        }

        mHost->maximumPacketSize = maxMessageSize;
        mRole = NetRole::SERVER;
        mGameKey = gameKey;
        mMaxPeers = maxPeers;
        mAcceptedPeers = 0;
        Log<Severity::Info>("[Network] Hosting on UDP port {} ({} players max)", port, maxPeers);
        return true;
    }

    bool NetSession::Connect(uint32_t hostIPv4, uint16_t port, uint32_t gameKey, Uint maxMessageSize, String& outError)
    {
        Stop();

        mHost = enet_host_create(nullptr, 1, CHANNEL_COUNT, 0, 0);
        if(!mHost)
        {
            outError = "cannot create a UDP socket";
            return false;
        }
        mHost->maximumPacketSize = maxMessageSize;

        ENetAddress address = {};
        address.host = hostIPv4;
        address.port = port;
        mServerPeer = enet_host_connect(mHost, &address, CHANNEL_COUNT, gameKey);
        if(!mServerPeer)
        {
            DestroyHost();
            outError = "cannot start the connection";
            return false;
        }

        enet_peer_timeout(mServerPeer, 0, MIN_TIMEOUT_MS, TIMEOUT_MS);
        mRole = NetRole::CLIENT;
        mGameKey = gameKey;
        mMaxPeers = 1;
        return true;
    }

    void NetSession::Stop()
    {
        if(!mHost)
            return;

        for(size_t i = 0; i < mHost->peerCount; i++)
        {
            ENetPeer& peer = mHost->peers[i];
            if(peer.state != ENET_PEER_STATE_DISCONNECTED)
                enet_peer_disconnect_now(&peer, static_cast<uint32_t>(NetDisconnectReason::CLOSED));
        }
        DestroyHost();
    }

    void NetSession::DestroyHost()
    {
        if(mHost)
            enet_host_destroy(mHost);

        mHost = nullptr;
        mServerPeer = nullptr;
        mRole = NetRole::NONE;
        mMaxPeers = 0;
        mAcceptedPeers = 0;
        mWelcomed = false;
        mClientFinished = false;
    }

    void NetSession::Poll()
    {
        ENetEvent event;
        while(mHost && enet_host_service(mHost, &event, 0) > 0)
        {
            switch(event.type)
            {
                case ENET_EVENT_TYPE_CONNECT: OnConnect(event.peer, event.data); break;
                case ENET_EVENT_TYPE_DISCONNECT: OnDisconnect(event.peer, event.data); break;
                case ENET_EVENT_TYPE_RECEIVE:
                    OnReceive(event.peer, event.packet->data, event.packet->dataLength);
                    enet_packet_destroy(event.packet);
                    break;
                case ENET_EVENT_TYPE_NONE: break;
            }
        }

        if(mClientFinished)
            DestroyHost();
    }

    void NetSession::Flush()
    {
        if(mHost)
            enet_host_flush(mHost);
    }

    void NetSession::OnConnect(ENetPeer* peer, uint32_t data)
    {
        if(mRole != NetRole::SERVER)
            return; // Client: connected on the wire, CONNECTED waits for the server's welcome

        if(data != mGameKey)
        {
            enet_peer_disconnect(peer, static_cast<uint32_t>(NetDisconnectReason::WRONG_GAME));
            Log<Severity::Warn>("[Network] Refused a client of another game or build");
            return;
        }
        if(mAcceptedPeers >= mMaxPeers)
        {
            enet_peer_disconnect(peer, static_cast<uint32_t>(NetDisconnectReason::FULL));
            return;
        }

        enet_peer_timeout(peer, 0, MIN_TIMEOUT_MS, TIMEOUT_MS);
        peer->data = ACCEPTED;
        mAcceptedPeers++;

        const Byte welcome[5] = { 0, 0, 0, 0, CONTROL_WELCOME };
        ENetPacket* packet = enet_packet_create(welcome, sizeof(welcome), ENET_PACKET_FLAG_RELIABLE);
        if(packet && enet_peer_send(peer, 0, packet) < 0 && packet->referenceCount == 0)
            enet_packet_destroy(packet);

        PushEvent(NetEventType::CONNECTED, GetPeerID(peer));
    }

    void NetSession::OnDisconnect(ENetPeer* peer, uint32_t data)
    {
        const NetDisconnectReason reason = data <= static_cast<uint32_t>(NetDisconnectReason::FAILED) ? static_cast<NetDisconnectReason>(data) : NetDisconnectReason::CLOSED;
        if(mRole == NetRole::SERVER)
        {
            if(!IsAccepted(peer))
                return; // Refused or kicked: already reported
            const NetPeerID id = GetPeerID(peer);
            peer->data = nullptr;
            mAcceptedPeers--;
            PushEvent(NetEventType::DISCONNECTED, id, reason);
            return;
        }

        // A connect that timed out never reached the server
        PushEvent(NetEventType::DISCONNECTED, NET_SERVER_PEER, !mWelcomed && reason == NetDisconnectReason::TIMEOUT ? NetDisconnectReason::FAILED : reason);
        mServerPeer = nullptr;
        mClientFinished = true;
    }

    void NetSession::OnReceive(ENetPeer* peer, const Byte* data, size_t size)
    {
        if(size < sizeof(uint32_t))
            return;

        uint32_t hash = 0;
        std::memcpy(&hash, data, sizeof(hash));
        if(hash == CONTROL_HASH)
        {
            if(mRole == NetRole::CLIENT && !mWelcomed && size > sizeof(uint32_t) && data[4] == CONTROL_WELCOME)
            {
                mWelcomed = true;
                PushEvent(NetEventType::CONNECTED, NET_SERVER_PEER);
            }
            return;
        }

        if(mRole == NetRole::SERVER ? !IsAccepted(peer) : !mWelcomed)
            return;

        NetEvent event;
        event.Type = NetEventType::MESSAGE;
        event.Peer = GetPeerID(peer);
        event.Offset = static_cast<Uint>(mPayload.size());
        event.Size = static_cast<Uint>(size);
        mPayload.insert(mPayload.end(), data, data + size);
        mEvents.push_back(event);
    }

    bool NetSession::Send(NetPeerID peer, std::span<const Byte> packet, bool reliable)
    {
        ENetPeer* target = FindPeer(peer);
        if(!target)
            return false;

        ENetPacket* enetPacket = enet_packet_create(packet.data(), packet.size(), reliable ? ENET_PACKET_FLAG_RELIABLE : 0);
        if(!enetPacket)
            return false;
        if(enet_peer_send(target, reliable ? 0 : 1, enetPacket) < 0)
        {
            if(enetPacket->referenceCount == 0)
                enet_packet_destroy(enetPacket);
            return false;
        }
        return true;
    }

    bool NetSession::Broadcast(std::span<const Byte> packet, bool reliable, NetPeerID exceptPeer, bool hasExcept)
    {
        if(mRole == NetRole::CLIENT)
            return Send(NET_SERVER_PEER, packet, reliable);
        if(mRole != NetRole::SERVER)
            return false;

        // One packet shared by every peer, ENet counts the references
        ENetPacket* enetPacket = enet_packet_create(packet.data(), packet.size(), reliable ? ENET_PACKET_FLAG_RELIABLE : 0);
        if(!enetPacket)
            return false;

        for(size_t i = 0; i < mHost->peerCount; i++)
        {
            ENetPeer& peer = mHost->peers[i];
            if(!IsAccepted(&peer) || peer.state != ENET_PEER_STATE_CONNECTED)
                continue;
            if(hasExcept && GetPeerID(&peer) == exceptPeer)
                continue;
            enet_peer_send(&peer, reliable ? 0 : 1, enetPacket);
        }

        if(enetPacket->referenceCount == 0)
            enet_packet_destroy(enetPacket);
        return true;
    }

    void NetSession::Disconnect(NetPeerID peer)
    {
        if(mRole == NetRole::CLIENT)
        {
            if(mServerPeer)
                enet_peer_disconnect_now(mServerPeer, static_cast<uint32_t>(NetDisconnectReason::CLOSED));
            PushEvent(NetEventType::DISCONNECTED, NET_SERVER_PEER, NetDisconnectReason::CLOSED);
            DestroyHost();
            return;
        }

        ENetPeer* target = FindPeer(peer);
        if(!target)
            return;
        target->data = nullptr;
        mAcceptedPeers--;
        enet_peer_disconnect(target, static_cast<uint32_t>(NetDisconnectReason::KICKED));
        PushEvent(NetEventType::DISCONNECTED, peer, NetDisconnectReason::KICKED);
    }

    void NetSession::PushFailedConnect()
    {
        PushEvent(NetEventType::DISCONNECTED, NET_SERVER_PEER, NetDisconnectReason::FAILED);
    }

    bool NetSession::IsConnected() const
    {
        if(mRole == NetRole::CLIENT)
            return mWelcomed;
        return mRole == NetRole::SERVER;
    }

    void NetSession::GetPeers(Vector<NetPeerID>& outPeers) const
    {
        outPeers.clear();
        if(mRole == NetRole::CLIENT)
        {
            if(mWelcomed)
                outPeers.push_back(NET_SERVER_PEER);
            return;
        }
        if(mRole != NetRole::SERVER)
            return;

        for(size_t i = 0; i < mHost->peerCount; i++)
        {
            const ENetPeer& peer = mHost->peers[i];
            if(IsAccepted(&peer) && peer.state == ENET_PEER_STATE_CONNECTED)
                outPeers.push_back(GetPeerID(&peer));
        }
    }

    static Uint GetPingOf(const ENetPeer* peer)
    {
        return peer ? static_cast<Uint>(peer->roundTripTime) : 0;
    }

    Uint NetSession::GetPingMs(NetPeerID peer) const
    {
        return GetPingOf(FindPeer(peer));
    }

    float NetSession::GetAveragePingMs() const
    {
        if(mRole == NetRole::CLIENT)
            return static_cast<float>(GetPingOf(FindPeer(NET_SERVER_PEER)));
        if(mRole != NetRole::SERVER)
            return 0.0f;

        Uint sum = 0;
        Uint count = 0;
        for(size_t i = 0; i < mHost->peerCount; i++)
        {
            const ENetPeer& peer = mHost->peers[i];
            if(IsAccepted(&peer) && peer.state == ENET_PEER_STATE_CONNECTED)
            {
                sum += peer.roundTripTime;
                count++;
            }
        }
        return count ? static_cast<float>(sum) / static_cast<float>(count) : 0.0f;
    }

    void NetSession::SampleTraffic(uint32_t& outSent, uint32_t& outReceived)
    {
        outSent = 0;
        outReceived = 0;
        if(!mHost)
            return;
        outSent = mHost->totalSentData;
        outReceived = mHost->totalReceivedData;
        mHost->totalSentData = 0;
        mHost->totalReceivedData = 0;
    }

    void NetSession::ClearEvents()
    {
        mEvents.clear();
        mPayload.clear();
    }

    ENetPeer* NetSession::FindPeer(NetPeerID peer) const
    {
        if(mRole == NetRole::CLIENT)
            return mWelcomed && peer == NET_SERVER_PEER ? mServerPeer : nullptr;
        if(mRole != NetRole::SERVER || peer == NET_SERVER_PEER || peer > mHost->peerCount)
            return nullptr;

        ENetPeer* target = &mHost->peers[peer - 1];
        return IsAccepted(target) && target->state == ENET_PEER_STATE_CONNECTED ? target : nullptr;
    }

    NetPeerID NetSession::GetPeerID(const ENetPeer* peer) const
    {
        if(mRole != NetRole::SERVER)
            return NET_SERVER_PEER;
        return static_cast<NetPeerID>(peer - mHost->peers) + 1;
    }

    void NetSession::PushEvent(NetEventType type, NetPeerID peer, NetDisconnectReason reason)
    {
        NetEvent event;
        event.Type = type;
        event.Peer = peer;
        event.Reason = reason;
        mEvents.push_back(event);
    }

} // namespace Surge
