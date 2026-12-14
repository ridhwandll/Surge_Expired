// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Network/NetTypes.hpp"
#include "Surge/Network/NetWorker.hpp"
#include "Surge/Network/HttpClient.hpp"
#include "Surge/Network/NetSession.hpp"
#include "Surge/Network/LanDiscovery.hpp"
#include <span>

namespace Surge
{
    /*
    * The engine's networking: async HTTP (HttpClient), one ENet session as a server or a client (NetSession) and LAN discovery (LanDiscovery).
    * Core::Run calls Poll() before physics (finished HTTP requests, ENet events, discovery, then the event handler: the Lua bindings) and
    * Flush() at the very end of the frame, so every send of a frame leaves in one datagram per peer. Unused, both are a few branches:
    * no thread until the first HTTP request or DNS lookup, no socket until a session or discovery starts
    */
    class Network
    {
    public:
        static constexpr uint16_t DEFAULT_PORT = 47777;
        static constexpr uint16_t DISCOVERY_PORT = 47778;
        static constexpr Uint MAX_MESSAGE_SIZE = 64 * 1024;
        static constexpr uint32_t PROTOCOL_VERSION = 1; // Bump when the packet layout changes: older builds are refused as WRONG_GAME
#ifdef SURGE_PLATFORM_ANDROID
        static constexpr Uint DEFAULT_MAX_PEERS = 8;
#else
        static constexpr Uint DEFAULT_MAX_PEERS = 32;
#endif

        // Called for every session event from Poll (MESSAGE: payload = name hash + encoded value), may call back into the Network
        using EventHandler = void (*)(void* userData, const NetEvent& event, std::span<const Byte> payload);

        Network() = default;
        SURGE_DISABLE_COPY_AND_MOVE(Network);

        void Initialize();
        String GetInitSummary() const; // Core's "[Name] Initialized" log line
        void Shutdown();
        void Poll();
        void Flush();
        void Reset(); // Editor Play stop: closes the session and discovery, drops pending HTTP callbacks and queued events

        // Session. Connect accepts an IPv4 address or a host name (resolved on the worker), the result arrives as CONNECTED or DISCONNECTED(FAILED)
        bool Host(uint16_t port, Uint maxPeers, String& outError);
        bool Connect(const String& address, uint16_t port, String& outError);
        void Stop(); // Closes the session and stops advertising, no events
        bool IsConnecting() const;

        bool StartAdvertising(const String& serverName, String& outError); // Hosts only: answers discovery probes with the session's port and players
        void StopAdvertising() { mDiscovery.StopAdvertising(); }
        bool StartDiscovery(String& outError);
        void StopDiscovery() { mDiscovery.StopDiscovery(); }

        NetSession& GetSession() { return mSession; }
        LanDiscovery& GetDiscovery() { return mDiscovery; }
        HttpClient& GetHttp() { return mHttp; }
        const NetStats& GetStats() const { return mStats; }

        void SetEventHandler(EventHandler handler, void* userData);
        static uint32_t GetGameKey(); // FNV-1a of the project name, mixed with PROTOCOL_VERSION

    private:
        bool EnsureENet(String& outError);
        void UpdateStats();

    private:
        NetWorker mWorker; // Before mHttp, which holds it
        HttpClient mHttp{ mWorker };
        NetSession mSession;
        LanDiscovery mDiscovery;

        EventHandler mEventHandler = nullptr;
        void* mEventUserData = nullptr;

        NetStats mStats;
        double mStatsTime = 0.0;
        uint16_t mPort = 0; // Hosted port, advertised by discovery
        Uint mConnectGeneration = 0; // A DNS result for an older Connect (or after Stop) is dropped
        bool mResolving = false;
        bool mENetInitialized = false;
    };

} // namespace Surge
