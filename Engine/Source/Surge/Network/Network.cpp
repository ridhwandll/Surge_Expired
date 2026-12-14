// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Surge/Network/Network.hpp"
#include "Surge/Core/Core.hpp"
#include "Surge/Core/Client.hpp"
#include "Surge/Core/Logger/Logger.hpp"
#include "Surge/Core/Profiler.hpp"
#include <enet/enet.h>
#include <algorithm>
#include <chrono>

namespace Surge
{
    static double Now()
    {
        return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    void Network::Initialize()
    {
        // Idle until used: no thread or socket before the first request/session
    }

    String Network::GetInitSummary() const
    {
        return std::format("ENet {}.{}.{}, protocol {}", ENET_VERSION_MAJOR, ENET_VERSION_MINOR, ENET_VERSION_PATCH, PROTOCOL_VERSION);
    }

    void Network::Shutdown()
    {
        Stop();
        mDiscovery.StopDiscovery();
        mWorker.Shutdown();
        mHttp.Reset();
        mSession.ClearEvents();
        mEventHandler = nullptr;

        if(mENetInitialized)
        {
            enet_deinitialize();
            mENetInitialized = false;
        }
    }

    void Network::Poll()
    {
        mWorker.RunCompletions();
        mHttp.DeliverRefused();

        if(mSession.IsActive())
        {
            SURGE_PROFILE_FUNC("Network::Poll");
            mSession.Poll();
        }

        if(mDiscovery.IsActive())
        {
            mDiscovery.SetPlayers(mSession.GetPeerCount(), mSession.GetMaxPeers());
            mDiscovery.Poll();
        }

        if(mSession.IsActive())
            UpdateStats();
        else if(mStats.Role != NetRole::NONE)
            mStats = {};

        Vector<NetEvent>& events = mSession.GetEvents();
        if(events.empty())
            return;

        // By index and copied: a handler may stop the session or disconnect a peer, which queues more events
        if(mEventHandler)
        {
            for(size_t i = 0; i < events.size(); i++)
            {
                const NetEvent event = events[i];
                const std::span<const Byte> payload = event.Type == NetEventType::MESSAGE ? mSession.GetPayload(event) : std::span<const Byte>();
                mEventHandler(mEventUserData, event, payload);
            }
        }
        mSession.ClearEvents();
    }

    void Network::Flush()
    {
        if(mSession.IsActive())
            mSession.Flush();
    }

    void Network::Reset()
    {
        Stop();
        mDiscovery.StopDiscovery();
        mHttp.Reset();
        mSession.ClearEvents();
    }

    bool Network::EnsureENet(String& outError)
    {
        if(mENetInitialized)
            return true;
        if(enet_initialize() != 0)
        {
            outError = "the socket library failed to initialize";
            return false;
        }
        mENetInitialized = true;
        return true;
    }

    bool Network::Host(uint16_t port, Uint maxPeers, String& outError)
    {
        if(!EnsureENet(outError))
            return false;

        Stop();
        if(!mSession.Host(port, std::max(maxPeers, 1u), GetGameKey(), MAX_MESSAGE_SIZE, outError))
            return false;
        mPort = port;
        mStatsTime = Now();
        return true;
    }

    bool Network::Connect(const String& address, uint16_t port, String& outError)
    {
        if(!EnsureENet(outError))
            return false;

        Stop();
        mStatsTime = Now();

        ENetAddress literal = {};
        if(enet_address_set_host_ip(&literal, address.c_str()) == 0)
            return mSession.Connect(literal.host, port, GetGameKey(), MAX_MESSAGE_SIZE, outError);

        // A host name: getaddrinfo blocks, so it runs on the worker
        const Uint generation = mConnectGeneration;
        mResolving = true;
        mWorker.Submit([this, generation, address, port]() -> NetWorker::Completion {
            ENetAddress resolved = {};
            const bool found = enet_address_set_host(&resolved, address.c_str()) == 0;
            const uint32_t host = resolved.host;
            return [this, generation, found, host, address, port]() {
                if(generation != mConnectGeneration)
                    return; // Stopped or reconnected meanwhile
                mResolving = false;

                String error = "cannot resolve the host name";
                if(!found || !mSession.Connect(host, port, GetGameKey(), MAX_MESSAGE_SIZE, error))
                {
                    Log<Severity::Warn>("[Network] Connect to {}:{} failed: {}", address, port, error);
                    mSession.PushFailedConnect();
                }
            };
        });
        return true;
    }

    void Network::Stop()
    {
        mConnectGeneration++;
        mResolving = false;
        mDiscovery.StopAdvertising();
        mSession.Stop();
        mPort = 0;
    }

    bool Network::IsConnecting() const
    {
        return mResolving || (mSession.GetRole() == NetRole::CLIENT && !mSession.IsConnected());
    }

    bool Network::StartAdvertising(const String& serverName, String& outError)
    {
        if(mSession.GetRole() != NetRole::SERVER)
        {
            outError = "only a host can advertise, call Network.Host first";
            return false;
        }
        return EnsureENet(outError) && mDiscovery.StartAdvertising(DISCOVERY_PORT, serverName, mPort, GetGameKey(), outError);
    }

    bool Network::StartDiscovery(String& outError)
    {
        return EnsureENet(outError) && mDiscovery.StartDiscovery(DISCOVERY_PORT, GetGameKey(), outError);
    }

    void Network::SetEventHandler(EventHandler handler, void* userData)
    {
        mEventHandler = handler;
        mEventUserData = userData;
    }

    uint32_t Network::GetGameKey()
    {
        uint32_t hash = 2166136261u;
        const Client* client = Core::GetClient();
        if(client)
        {
            for(const char c : client->GetProject().Name)
                hash = (hash ^ static_cast<uint8_t>(c)) * 16777619u;
        }
        hash = (hash ^ PROTOCOL_VERSION) * 16777619u;
        return hash ? hash : 1u; // 0 is never a valid key
    }

    void Network::UpdateStats()
    {
        mStats.Role = mSession.GetRole();
        mStats.Peers = mSession.GetPeerCount();
        mStats.PingMs = mSession.GetAveragePingMs();

        const double now = Now();
        const double elapsed = now - mStatsTime;
        if(elapsed < 1.0)
            return;

        uint32_t sent = 0;
        uint32_t received = 0;
        mSession.SampleTraffic(sent, received);
        mStats.KBOutPerSec = static_cast<float>(sent / 1024.0 / elapsed);
        mStats.KBInPerSec = static_cast<float>(received / 1024.0 / elapsed);
        mStatsTime = now;
    }

} // namespace Surge
