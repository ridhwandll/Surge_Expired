// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Network/NetTypes.hpp"

namespace Surge
{
    /*
    * Finds hosts on the local network: a discovering client broadcasts a 16 byte probe (magic, game key) to DISCOVERY_PORT once a second,
    * an advertising host of the same game answers the sender with its name, game port and player count. Plain UDP sockets (ENet's socket API)
    */
    class LanDiscovery
    {
    public:
        static constexpr double PROBE_INTERVAL = 1.0;
        static constexpr double EXPIRE_SECONDS = 3.0;
        static constexpr Uint MAX_NAME_LENGTH = 64;
        static constexpr Uint MAX_SERVERS = 32;

        LanDiscovery() = default;
        ~LanDiscovery();
        SURGE_DISABLE_COPY_AND_MOVE(LanDiscovery);

        bool StartAdvertising(uint16_t discoveryPort, const String& name, uint16_t gamePort, uint32_t gameKey, String& outError);
        void StopAdvertising();
        void SetPlayers(Uint players, Uint maxPlayers);
        bool IsAdvertising() const { return mAdvertising; }

        bool StartDiscovery(uint16_t discoveryPort, uint32_t gameKey, String& outError);
        void StopDiscovery();
        bool IsDiscovering() const { return mDiscovering; }
        const Vector<NetServerInfo>& GetServers() const { return mServers; }

        bool IsActive() const { return mAdvertising || mDiscovering; }
        void Poll(); // Network::Poll, only while active

    private:
        void PollAdvertiser();
        void PollDiscoverer(double now);
        void SendProbe();

    private:
        uint64_t mAdvertiseSocket = 0; // ENetSocket (SOCKET on Windows, int on Android), valid while mAdvertising
        uint64_t mDiscoverSocket = 0;
        bool mAdvertising = false;
        bool mDiscovering = false;

        String mName;
        uint16_t mGamePort = 0;
        uint16_t mDiscoveryPort = 0;
        uint32_t mAdvertiseKey = 0;
        uint32_t mDiscoverKey = 0;
        Uint mPlayers = 0;
        Uint mMaxPlayers = 0;

        double mNextProbe = 0.0;
        Vector<NetServerInfo> mServers;
    };

} // namespace Surge
