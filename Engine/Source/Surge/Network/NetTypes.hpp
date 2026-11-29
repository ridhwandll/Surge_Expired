// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Defines.hpp"
#include "Surge/Core/String.hpp"
#include "Surge/Core/Vector.hpp"
#include <utility>

namespace Surge
{
    // A peer as scripts see it: a client always sees the server as NET_SERVER_PEER, a server numbers its clients 1..N
    using NetPeerID = Uint;
    inline constexpr NetPeerID NET_SERVER_PEER = 0;

    enum class NetRole : uint8_t
    {
        NONE,
        SERVER,
        CLIENT
    };

    // Travels as the ENet disconnect data. 0 is what ENet reports when a peer stopped answering
    enum class NetDisconnectReason : uint8_t
    {
        TIMEOUT = 0,
        CLOSED,
        KICKED,
        WRONG_GAME, // Another project or protocol version (NetSession handshake)
        FULL,
        FAILED      // A connect that never got through (no answer, DNS)
    };

    enum class NetEventType : uint8_t
    {
        CONNECTED,
        DISCONNECTED,
        MESSAGE
    };

    struct NetEvent
    {
        NetEventType Type = NetEventType::MESSAGE;
        NetDisconnectReason Reason = NetDisconnectReason::CLOSED; // DISCONNECTED only
        NetPeerID Peer = NET_SERVER_PEER;
        Uint Offset = 0; // MESSAGE: the packet (name hash + value) in the session's payload arena
        Uint Size = 0;
    };

    struct NetStats
    {
        NetRole Role = NetRole::NONE;
        Uint Peers = 0;
        float PingMs = 0.0f;    // Client: to the server, server: average over its clients
        float KBInPerSec = 0.0f;  // ENet's wire bytes, over the last second
        float KBOutPerSec = 0.0f;
    };

    // A host answering LAN discovery probes (LanDiscovery)
    struct NetServerInfo
    {
        String Name;
        String Address;
        uint16_t Port = 0;
        Uint Players = 0;
        Uint MaxPlayers = 0;
        double LastSeen = 0.0; // LanDiscovery clock seconds, entries expire after LanDiscovery::EXPIRE_SECONDS
    };

    using HttpRequestID = Uint; // 0 = refused

    enum class HttpMethod : uint8_t
    {
        GET,
        POST,
        PUT,
        DELETE_ // DELETE is a winnt.h macro
    };

    struct HttpRequest
    {
        HttpMethod Method = HttpMethod::GET;
        String Url;
        Vector<std::pair<String, String>> Headers;
        String Body;
        Uint TimeoutMs = 15000;
        Uint MaxResponseBytes = 4 * 1024 * 1024;
    };

    struct HttpResponse
    {
        int Status = 0; // 0 when no response arrived
        String Body;
        String Error;   // "" or "timeout", "dns", "connect", "tls", "cleartext", "too_large", "bad_url", "canceled", "queue_full", "network"

        bool Ok() const { return Error.empty() && Status >= 200 && Status < 300; }
    };

    inline const char* HttpMethodToString(HttpMethod method)
    {
        switch(method)
        {
            case HttpMethod::GET: return "GET";
            case HttpMethod::POST: return "POST";
            case HttpMethod::PUT: return "PUT";
            case HttpMethod::DELETE_: return "DELETE";
        }
        return "GET";
    }

    inline const char* NetDisconnectReasonToString(NetDisconnectReason reason)
    {
        switch(reason)
        {
            case NetDisconnectReason::TIMEOUT: return "timeout";
            case NetDisconnectReason::CLOSED: return "closed";
            case NetDisconnectReason::KICKED: return "kicked";
            case NetDisconnectReason::WRONG_GAME: return "wrong_game";
            case NetDisconnectReason::FULL: return "full";
            case NetDisconnectReason::FAILED: return "failed";
        }
        return "closed";
    }

} // namespace Surge
