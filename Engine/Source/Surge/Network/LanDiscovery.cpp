// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Surge/Network/LanDiscovery.hpp"
#include "Surge/Core/Logger/Logger.hpp"
#include <enet/enet.h>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <format>

namespace Surge
{
    // Probe: magic + game key + 8 reserved bytes. Reply: magic, game key, game port, players, max players, name length, name (UTF-8)
    static constexpr Byte PROBE_MAGIC[4] = { 'S', 'R', 'G', '?' };
    static constexpr Byte REPLY_MAGIC[4] = { 'S', 'R', 'G', '!' };
    static constexpr size_t PROBE_SIZE = 16;
    static constexpr size_t REPLY_HEADER_SIZE = 4 + 4 + 2 + 2 + 2 + 1;
    static constexpr size_t MAX_DATAGRAM = 128;
    static constexpr int MAX_DATAGRAMS_PER_POLL = 32;
    static_assert(REPLY_HEADER_SIZE + LanDiscovery::MAX_NAME_LENGTH <= MAX_DATAGRAM);

    static double Now()
    {
        return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    static ENetSocket ToSocket(uint64_t socket)
    {
        return static_cast<ENetSocket>(socket);
    }

    static bool OpenSocket(uint16_t port, bool reuseAddress, uint64_t& outSocket)
    {
        const ENetSocket socket = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
        if(socket == ENET_SOCKET_NULL)
            return false;

        enet_socket_set_option(socket, ENET_SOCKOPT_NONBLOCK, 1);
        enet_socket_set_option(socket, ENET_SOCKOPT_BROADCAST, 1);
        if(reuseAddress)
            enet_socket_set_option(socket, ENET_SOCKOPT_REUSEADDR, 1);

        ENetAddress address = {};
        address.host = ENET_HOST_ANY;
        address.port = port;
        if(enet_socket_bind(socket, &address) < 0)
        {
            enet_socket_destroy(socket);
            return false;
        }

        outSocket = static_cast<uint64_t>(socket);
        return true;
    }

    // 0 when nothing is waiting, -1 when the read failed for good, otherwise the datagram size (a truncated one is skipped)
    static int Receive(uint64_t socket, ENetAddress& outFrom, Byte* buffer, size_t capacity)
    {
        ENetBuffer view;
        view.data = buffer;
        view.dataLength = capacity;
        const int received = enet_socket_receive(ToSocket(socket), &outFrom, &view, 1);
        return received == -2 ? static_cast<int>(MAX_DATAGRAM) + 1 : received; // -2: larger than the buffer
    }

    static void WriteU16(Byte* destination, Uint value)
    {
        const uint16_t clamped = static_cast<uint16_t>(std::min(value, 0xFFFFu));
        std::memcpy(destination, &clamped, sizeof(clamped));
    }

    LanDiscovery::~LanDiscovery()
    {
        StopAdvertising();
        StopDiscovery();
    }

    bool LanDiscovery::StartAdvertising(uint16_t discoveryPort, const String& name, uint16_t gamePort, uint32_t gameKey, String& outError)
    {
        StopAdvertising();
        if(!OpenSocket(discoveryPort, true, mAdvertiseSocket))
        {
            outError = std::format("cannot open UDP port {} for discovery", discoveryPort);
            return false;
        }

        mAdvertising = true;
        mName = name.substr(0, MAX_NAME_LENGTH);
        mGamePort = gamePort;
        mAdvertiseKey = gameKey;
        return true;
    }

    void LanDiscovery::StopAdvertising()
    {
        if(!mAdvertising)
            return;
        enet_socket_destroy(ToSocket(mAdvertiseSocket));
        mAdvertising = false;
    }

    void LanDiscovery::SetPlayers(Uint players, Uint maxPlayers)
    {
        mPlayers = players;
        mMaxPlayers = maxPlayers;
    }

    bool LanDiscovery::StartDiscovery(uint16_t discoveryPort, uint32_t gameKey, String& outError)
    {
        StopDiscovery();
        if(!OpenSocket(0, false, mDiscoverSocket))
        {
            outError = "cannot open a UDP socket for discovery";
            return false;
        }

        mDiscovering = true;
        mDiscoveryPort = discoveryPort;
        mDiscoverKey = gameKey;
        mNextProbe = 0.0; // First probe on the next Poll
        mServers.clear();
        return true;
    }

    void LanDiscovery::StopDiscovery()
    {
        if(!mDiscovering)
            return;
        enet_socket_destroy(ToSocket(mDiscoverSocket));
        mDiscovering = false;
        mServers.clear();
    }

    void LanDiscovery::Poll()
    {
        if(mAdvertising)
            PollAdvertiser();
        if(mDiscovering)
            PollDiscoverer(Now());
    }

    void LanDiscovery::PollAdvertiser()
    {
        Byte buffer[MAX_DATAGRAM];
        for(int i = 0; i < MAX_DATAGRAMS_PER_POLL; i++)
        {
            ENetAddress from = {};
            const int received = Receive(mAdvertiseSocket, from, buffer, sizeof(buffer));
            if(received <= 0)
                break;

            uint32_t key = 0;
            if(static_cast<size_t>(received) != PROBE_SIZE || std::memcmp(buffer, PROBE_MAGIC, sizeof(PROBE_MAGIC)) != 0)
                continue;
            std::memcpy(&key, buffer + 4, sizeof(key));
            if(key != mAdvertiseKey)
                continue;

            Byte reply[MAX_DATAGRAM];
            std::memcpy(reply, REPLY_MAGIC, sizeof(REPLY_MAGIC));
            std::memcpy(reply + 4, &mAdvertiseKey, sizeof(mAdvertiseKey));
            WriteU16(reply + 8, mGamePort);
            WriteU16(reply + 10, mPlayers);
            WriteU16(reply + 12, mMaxPlayers);
            reply[14] = static_cast<Byte>(mName.size());
            std::memcpy(reply + REPLY_HEADER_SIZE, mName.data(), mName.size());

            ENetBuffer view;
            view.data = reply;
            view.dataLength = REPLY_HEADER_SIZE + mName.size();
            enet_socket_send(ToSocket(mAdvertiseSocket), &from, &view, 1);
        }
    }

    void LanDiscovery::PollDiscoverer(double now)
    {
        if(now >= mNextProbe)
        {
            SendProbe();
            mNextProbe = now + PROBE_INTERVAL;
        }

        Byte buffer[MAX_DATAGRAM];
        for(int i = 0; i < MAX_DATAGRAMS_PER_POLL; i++)
        {
            ENetAddress from = {};
            const int received = Receive(mDiscoverSocket, from, buffer, sizeof(buffer));
            if(received <= 0)
                break;

            const size_t size = static_cast<size_t>(received);
            if(size < REPLY_HEADER_SIZE || size > MAX_DATAGRAM || std::memcmp(buffer, REPLY_MAGIC, sizeof(REPLY_MAGIC)) != 0)
                continue;

            uint32_t key = 0;
            uint16_t port = 0, players = 0, maxPlayers = 0;
            std::memcpy(&key, buffer + 4, sizeof(key));
            std::memcpy(&port, buffer + 8, sizeof(port));
            std::memcpy(&players, buffer + 10, sizeof(players));
            std::memcpy(&maxPlayers, buffer + 12, sizeof(maxPlayers));
            const size_t nameLength = buffer[14];
            if(key != mDiscoverKey || nameLength > MAX_NAME_LENGTH || size < REPLY_HEADER_SIZE + nameLength)
                continue;

            char ip[64] = {};
            if(enet_address_get_host_ip(&from, ip, sizeof(ip)) < 0)
                continue;

            auto it = std::find_if(mServers.begin(), mServers.end(), [&](const NetServerInfo& server) { return server.Address == ip && server.Port == port; });
            if(it == mServers.end())
            {
                if(mServers.size() >= MAX_SERVERS)
                    continue;
                it = mServers.emplace(mServers.end());
                it->Address = ip;
                it->Port = port;
            }
            it->Name.assign(reinterpret_cast<const char*>(buffer + REPLY_HEADER_SIZE), nameLength);
            it->Players = players;
            it->MaxPlayers = maxPlayers;
            it->LastSeen = now;
        }

        std::erase_if(mServers, [now](const NetServerInfo& server) { return now - server.LastSeen > EXPIRE_SECONDS; });
    }

    void LanDiscovery::SendProbe()
    {
        Byte probe[PROBE_SIZE] = {};
        std::memcpy(probe, PROBE_MAGIC, sizeof(PROBE_MAGIC));
        std::memcpy(probe + 4, &mDiscoverKey, sizeof(mDiscoverKey));

        ENetAddress broadcast = {};
        broadcast.host = ENET_HOST_BROADCAST;
        broadcast.port = mDiscoveryPort;

        ENetBuffer view;
        view.data = probe;
        view.dataLength = sizeof(probe);
        enet_socket_send(ToSocket(mDiscoverSocket), &broadcast, &view, 1);
    }

} // namespace Surge
