// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Network/NetTypes.hpp"
#include <span>

struct _ENetHost;
struct _ENetPeer;

namespace Surge
{
    /*
    * One ENet host, as a server or a client. Channel 0 is reliable and ordered, channel 1 unreliable and sequenced (a newer packet drops older ones).
    * Handshake: the client's connect data is the game key (project name + protocol version), the server answers a match with a welcome control
    * message and a mismatch with a WRONG_GAME disconnect, so CONNECTED only fires for peers of the same game.
    * A packet is a 4 byte name hash + payload, hash 0 carries control messages. Poll() is non-blocking, Flush() sends what the frame queued
    */
    class NetSession
    {
    public:
        static constexpr Uint CHANNEL_COUNT = 2;
        static constexpr Uint TIMEOUT_MS = 10000;

        NetSession() = default;
        ~NetSession() { Stop(); }
        SURGE_DISABLE_COPY_AND_MOVE(NetSession);

        bool Host(uint16_t port, Uint maxPeers, uint32_t gameKey, Uint maxMessageSize, String& outError);
        bool Connect(uint32_t hostIPv4, uint16_t port, uint32_t gameKey, Uint maxMessageSize, String& outError); // Network byte order address
        void Stop(); // Immediate, no events (already queued ones stay until ClearEvents)

        void Poll();  // Appends to the events, see GetEvents
        void Flush();

        bool Send(NetPeerID peer, std::span<const Byte> packet, bool reliable);
        bool Broadcast(std::span<const Byte> packet, bool reliable, NetPeerID exceptPeer, bool hasExcept);
        void Disconnect(NetPeerID peer); // Server: kicks the peer, client: leaves (peer ignored). Emits DISCONNECTED now

        // A connect waiting for its DNS lookup (Network::Connect) that failed: reported like any other failed connect
        void PushFailedConnect();

        NetRole GetRole() const { return mRole; }
        bool IsActive() const { return mHost != nullptr; }
        bool IsConnected() const; // Client: welcomed by the server, server: hosting
        Uint GetPeerCount() const { return mAcceptedPeers; }
        Uint GetMaxPeers() const { return mMaxPeers; }
        void GetPeers(Vector<NetPeerID>& outPeers) const;
        Uint GetPingMs(NetPeerID peer) const;
        float GetAveragePingMs() const;
        void SampleTraffic(uint32_t& outSent, uint32_t& outReceived); // Bytes since the last call

        Vector<NetEvent>& GetEvents() { return mEvents; }
        std::span<const Byte> GetPayload(const NetEvent& event) const { return { mPayload.data() + event.Offset, event.Size }; }
        void ClearEvents();

    private:
        _ENetPeer* FindPeer(NetPeerID peer) const;
        NetPeerID GetPeerID(const _ENetPeer* peer) const;
        void PushEvent(NetEventType type, NetPeerID peer, NetDisconnectReason reason = NetDisconnectReason::CLOSED);
        void OnConnect(_ENetPeer* peer, uint32_t data);
        void OnDisconnect(_ENetPeer* peer, uint32_t data);
        void OnReceive(_ENetPeer* peer, const Byte* data, size_t size);
        void DestroyHost();

    private:
        _ENetHost* mHost = nullptr;
        _ENetPeer* mServerPeer = nullptr; // Client only
        NetRole mRole = NetRole::NONE;
        uint32_t mGameKey = 0;
        Uint mMaxPeers = 0;
        Uint mAcceptedPeers = 0;
        bool mWelcomed = false;        // Client: the server accepted us
        bool mClientFinished = false;  // Client: the connection ended, the host goes after this Poll

        Vector<NetEvent> mEvents;
        Vector<Byte> mPayload; // Message bytes of mEvents, reused every frame
    };

} // namespace Surge
