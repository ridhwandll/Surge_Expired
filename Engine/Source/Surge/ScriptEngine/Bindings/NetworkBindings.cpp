// Copyright (c) - SurgeTechnologies - All rights reserved
#include "NetworkBindings.hpp"
#include "LuaJson.hpp"
#include "LuaValueCodec.hpp"
#include "Surge/ScriptEngine/Lua.hpp"
#include "Surge/Core/Core.hpp"
#include "Surge/Core/Logger/Logger.hpp"
#include "Surge/Network/Network.hpp"

#include <algorithm>
#include <cstring>
#include <format>
#include <iterator>
#include <unordered_map>
#include <unordered_set>

// Thin forwarding to Core::GetNetwork(). Message handlers are global (module style) and live until Network.Off or the end of the session:
// dispatching to every ScriptComponent would walk the scene for each message. A message is the FNV-1a hash of its name + one encoded value
namespace Surge::ScriptBinding
{
    struct HandlerEntry
    {
        Uint Handle = 0;
        sol::protected_function Function;
    };

    struct MessageHandlers
    {
        String Name;
        Vector<HandlerEntry> Entries;
    };

    struct NetworkLuaData
    {
        std::unordered_map<uint32_t, MessageHandlers> Messages;
        Vector<HandlerEntry> Connected;
        Vector<HandlerEntry> Disconnected;
        std::unordered_set<uint32_t> WarnedHashes; // Unknown messages are logged once each
        Uint NextHandle = 1;
        int DispatchDepth = 0;  // Off() during a dispatch only clears the entry, Compact() erases it afterwards
        bool NeedsCompact = false;
        Rapt0R::Writer SendBuffer = Rapt0R::Writer(1024); // Reused by every send
        Vector<NetPeerID> Peers;
    };

    static sol::state_view* sLua = nullptr;
    static NetworkLuaData* sData = nullptr;

    static uint32_t HashMessageName(const String& name)
    {
        uint32_t hash = 2166136261u;
        for(const char c : name)
            hash = (hash ^ static_cast<uint8_t>(c)) * 16777619u;
        return hash ? hash : 1u; // 0 is the control channel
    }

    static Network& GetNetwork()
    {
        return *Core::GetNetwork();
    }

    static sol::protected_function ToFunction(const sol::object& object)
    {
        return object.get_type() == sol::type::function ? object.as<sol::protected_function>() : sol::protected_function();
    }

    template <typename... Args>
    static void CallHandler(const sol::protected_function& handler, const char* what, Args&&... args)
    {
        sol::protected_function function = handler; // A handler may add or remove handlers, which can move the entry
        sol::protected_function_result result = function(std::forward<Args>(args)...);
        if(!result.valid())
        {
            sol::error err = result;
            Log<Severity::Error>("[Network] {}: {}", what, err.what());
        }
    }

    // Handlers ----------------------------------------------------------------------------------------
    static void Compact()
    {
        const auto isDead = [](const HandlerEntry& entry) { return entry.Handle == 0; };
        std::erase_if(sData->Connected, isDead);
        std::erase_if(sData->Disconnected, isDead);
        for(auto it = sData->Messages.begin(); it != sData->Messages.end();)
        {
            std::erase_if(it->second.Entries, isDead);
            it = it->second.Entries.empty() ? sData->Messages.erase(it) : std::next(it);
        }
        sData->NeedsCompact = false;
    }

    static bool RemoveFrom(Vector<HandlerEntry>& entries, Uint handle)
    {
        for(HandlerEntry& entry : entries)
        {
            if(entry.Handle != handle)
                continue;
            entry.Handle = 0;
            entry.Function = sol::protected_function();
            return true;
        }
        return false;
    }

    static void RemoveHandler(Uint handle)
    {
        if(handle == 0)
            return;

        bool removed = RemoveFrom(sData->Connected, handle) || RemoveFrom(sData->Disconnected, handle);
        for(auto& [hash, handlers] : sData->Messages)
        {
            if(removed)
                break;
            removed = RemoveFrom(handlers.Entries, handle);
        }

        if(sData->DispatchDepth > 0)
            sData->NeedsCompact = true;
        else
            Compact();
    }

    static Uint AddHandler(Vector<HandlerEntry>& entries, const sol::protected_function& function)
    {
        const Uint handle = sData->NextHandle++;
        entries.push_back({ handle, function });
        return handle;
    }

    // Dispatch (Network::Poll -> event handler) ---------------------------------------------------------
    static void CallAll(Vector<HandlerEntry>& entries, const char* what, NetPeerID peer, const char* reason)
    {
        // By index: a handler may add entries (the vector grows) or remove them (cleared, compacted after the dispatch)
        for(size_t i = 0; i < entries.size(); i++)
        {
            if(entries[i].Handle == 0)
                continue;
            if(reason)
                CallHandler(entries[i].Function, what, peer, reason);
            else
                CallHandler(entries[i].Function, what, peer);
        }
    }

    static void DispatchNetMessage(const NetEvent& event, std::span<const Byte> payload)
    {
        uint32_t hash = 0;
        std::memcpy(&hash, payload.data(), sizeof(hash)); // NetSession only delivers packets of 4 bytes or more

        auto it = sData->Messages.find(hash);
        if(it == sData->Messages.end())
        {
            if(sData->WarnedHashes.insert(hash).second)
                Log<Severity::Warn>("[Network] Message {:08x} from peer {} has no Network.On handler on this side, dropped", hash, event.Peer);
            return;
        }

        lua_State* L = sLua->lua_state();
        Rapt0R::Reader reader(payload.data() + sizeof(hash), payload.size() - sizeof(hash));
        if(!LuaValueCodec::Decode(L, reader))
        {
            Network& network = GetNetwork();
            Log<Severity::Warn>("[Network] Malformed '{}' message from peer {}{}", it->second.Name, event.Peer,
                                network.GetSession().GetRole() == NetRole::SERVER ? ", disconnecting it" : "");
            if(network.GetSession().GetRole() == NetRole::SERVER)
                network.GetSession().Disconnect(event.Peer);
            return;
        }
        const sol::object data = sol::stack::pop<sol::object>(L);
        const String what = "handler of '" + it->second.Name + "'";

        // Looked up again for every entry: a handler may register a new name, which rehashes the map
        for(size_t i = 0;; i++)
        {
            auto handlers = sData->Messages.find(hash);
            if(handlers == sData->Messages.end() || i >= handlers->second.Entries.size())
                break;
            if(handlers->second.Entries[i].Handle != 0)
                CallHandler(handlers->second.Entries[i].Function, what.c_str(), event.Peer, data);
        }
    }

    static void OnNetworkEvent(void*, const NetEvent& event, std::span<const Byte> payload)
    {
        sData->DispatchDepth++;
        switch(event.Type)
        {
            case NetEventType::CONNECTED: CallAll(sData->Connected, "OnConnected", event.Peer, nullptr); break;
            case NetEventType::DISCONNECTED: CallAll(sData->Disconnected, "OnDisconnected", event.Peer, NetDisconnectReasonToString(event.Reason)); break;
            case NetEventType::MESSAGE: DispatchNetMessage(event, payload); break;
        }
        sData->DispatchDepth--;

        if(sData->DispatchDepth == 0 && sData->NeedsCompact)
            Compact();
    }

    // Sending ------------------------------------------------------------------------------------------
    using SendResult = std::tuple<bool, sol::optional<String>>;

    static SendResult Fail(String error)
    {
        return { false, std::move(error) };
    }

    // Encodes name + value into sData->SendBuffer
    static bool EncodeMessage(lua_State* L, const String& name, const sol::stack_object& data, String& outError)
    {
        Rapt0R::Writer& writer = sData->SendBuffer;
        writer.Clear();
        const uint32_t hash = HashMessageName(name);
        writer.WritePODs(hash);
        if(!LuaValueCodec::Encode(L, data.stack_index(), writer, outError))
        {
            outError = std::format("'{}': {}", name, outError);
            return false;
        }
        if(writer.Size() > Network::MAX_MESSAGE_SIZE)
        {
            outError = std::format("'{}' is {} KB, messages are limited to {} KB", name, writer.Size() / 1024, Network::MAX_MESSAGE_SIZE / 1024);
            return false;
        }
        return true;
    }

    static SendResult SendNetMessage(NetPeerID peer, const String& name, const sol::stack_object& data, sol::optional<bool> reliable, sol::this_state s,
                                  bool broadcast, sol::optional<NetPeerID> exceptPeer)
    {
        String error;
        if(!EncodeMessage(s, name, data, error))
        {
            Log<Severity::Warn>("[Network] Send {}", error);
            return Fail(error);
        }

        NetSession& session = GetNetwork().GetSession();
        const std::span<const Byte> packet = sData->SendBuffer.WrittenSpan();
        const bool isReliable = reliable.value_or(true);
        const bool sent = broadcast ? session.Broadcast(packet, isReliable, exceptPeer.value_or(0), exceptPeer.has_value())
                                    : session.Send(peer, packet, isReliable);
        if(!sent)
            return Fail(broadcast ? "not connected" : std::format("peer {} is not connected", peer));
        return { true, sol::nullopt };
    }

    // HTTP ---------------------------------------------------------------------------------------------
    static void ReadHeaders(const sol::object& headers, HttpRequest& request)
    {
        if(headers.get_type() != sol::type::table)
            return;
        for(const auto& [key, value] : headers.as<sol::table>())
        {
            if(key.get_type() == sol::type::string && (value.get_type() == sol::type::string || value.get_type() == sol::type::number))
                request.Headers.emplace_back(key.as<String>(), value.get_type() == sol::type::string ? value.as<String>() : std::format("{}", value.as<double>()));
        }
    }

    static HttpRequestID SendHttp(HttpRequest request, const sol::object& callback)
    {
        sol::protected_function function = ToFunction(callback);
        return GetNetwork().GetHttp().Send(std::move(request), [function](const HttpResponse& response) {
            if(!function.valid())
                return;
            sol::table result = sLua->create_table(0, 4);
            result.raw_set("Ok", response.Ok(), "Status", response.Status, "Body", response.Body);
            if(!response.Error.empty())
                result.raw_set("Error", response.Error);
            CallHandler(function, "Http callback", result);
        });
    }

    static bool ParseMethod(const String& text, HttpMethod& outMethod)
    {
        if(text == "GET") outMethod = HttpMethod::GET;
        else if(text == "POST") outMethod = HttpMethod::POST;
        else if(text == "PUT") outMethod = HttpMethod::PUT;
        else if(text == "DELETE") outMethod = HttpMethod::DELETE_;
        else return false;
        return true;
    }

    static void BindHttp(sol::state_view& lua)
    {
        sol::table http = lua.create_named_table("Http");

        // Http.Get(url, function(res) end, headers?) -> request id (0 when refused, the callback still runs with res.Error)
        http["Get"] = [](const String& url, sol::object callback, sol::object headers) -> HttpRequestID {
            HttpRequest request;
            request.Url = url;
            ReadHeaders(headers, request);
            return SendHttp(std::move(request), callback);
        };

        http["Post"] = [](const String& url, const String& body, sol::object callback, sol::object headers) -> HttpRequestID {
            HttpRequest request;
            request.Method = HttpMethod::POST;
            request.Url = url;
            request.Body = body;
            ReadHeaders(headers, request);
            return SendHttp(std::move(request), callback);
        };

        // Http.Request({ Method = "PUT", Url = ..., Headers = {...}, Body = "...", Timeout = 10 (seconds), MaxBytes = ... }, callback)
        http["Request"] = [](sol::table options, sol::object callback) -> HttpRequestID {
            HttpRequest request;
            request.Url = options.get_or<String>("Url", "");
            request.Body = options.get_or<String>("Body", "");
            if(!ParseMethod(options.get_or<String>("Method", "GET"), request.Method))
                Log<Severity::Warn>("[Network] Http.Request: unknown Method '{}', using GET (GET, POST, PUT, DELETE)", options.get_or<String>("Method", ""));
            ReadHeaders(options.get<sol::object>("Headers"), request);
            const double timeout = options.get_or("Timeout", 15.0);
            request.TimeoutMs = static_cast<Uint>(std::clamp(timeout, 1.0, 120.0) * 1000.0);
            request.MaxResponseBytes = static_cast<Uint>(std::clamp(options.get_or("MaxBytes", 4.0 * 1024 * 1024), 1024.0, 64.0 * 1024 * 1024));
            return SendHttp(std::move(request), callback);
        };

        http["Cancel"] = [](HttpRequestID id) { GetNetwork().GetHttp().Cancel(id); };

        sol::table json = lua.create_named_table("Json");

        // Json.Encode(value, pretty?) -> text | nil, error
        json["Encode"] = [](sol::object value, sol::optional<bool> pretty) -> std::tuple<sol::optional<String>, sol::optional<String>> {
            nlohmann::json out;
            String error;
            if(!LuaJson::ToJson(value, out, "value", error))
                return { sol::nullopt, error };
            return { out.dump(pretty.value_or(false) ? 2 : -1, ' ', false, nlohmann::json::error_handler_t::replace), sol::nullopt };
        };

        // Json.Decode(text) -> value | nil, error
        json["Decode"] = [](const String& text, sol::this_state s) -> std::tuple<sol::object, sol::optional<String>> {
            const nlohmann::json parsed = nlohmann::json::parse(text, nullptr, false);
            if(parsed.is_discarded())
                return { sol::make_object(s, sol::lua_nil), String("invalid JSON") };
            return { LuaJson::ToLua(parsed, sol::state_view(s)), sol::nullopt };
        };
    }

    // Network ------------------------------------------------------------------------------------------
    static const char* RoleToString(NetRole role)
    {
        switch(role)
        {
            case NetRole::NONE: return "none";
            case NetRole::SERVER: return "server";
            case NetRole::CLIENT: return "client";
        }
        return "none";
    }

    static uint16_t ToPort(sol::optional<int> port)
    {
        return static_cast<uint16_t>(std::clamp(port.value_or(Network::DEFAULT_PORT), 1, 65535));
    }

    static void BindSession(sol::state_view& lua)
    {
        sol::table network = lua.create_named_table("Network");
        network["DEFAULT_PORT"] = Network::DEFAULT_PORT;
        network["SERVER"] = NET_SERVER_PEER;

        // Network.Host(port?, maxPeers?) -> ok, error
        network["Host"] = [](sol::optional<int> port, sol::optional<int> maxPeers) -> SendResult {
            String error;
            const Uint peers = static_cast<Uint>(std::clamp(maxPeers.value_or(static_cast<int>(Network::DEFAULT_MAX_PEERS)), 1, 255));
            if(!GetNetwork().Host(ToPort(port), peers, error))
            {
                Log<Severity::Warn>("[Network] Host failed: {}", error);
                return Fail(error);
            }
            return { true, sol::nullopt };
        };

        // Network.Connect(address, port?) -> ok, error. The result arrives through OnConnected / OnDisconnected(peer, "failed")
        network["Connect"] = [](const String& address, sol::optional<int> port) -> SendResult {
            String error;
            if(!GetNetwork().Connect(address, ToPort(port), error))
            {
                Log<Severity::Warn>("[Network] Connect failed: {}", error);
                return Fail(error);
            }
            return { true, sol::nullopt };
        };

        network["Disconnect"] = [](sol::optional<NetPeerID> peer) { GetNetwork().GetSession().Disconnect(peer.value_or(NET_SERVER_PEER)); };
        network["Stop"] = []() { GetNetwork().Stop(); };

        network["GetRole"] = []() { return RoleToString(GetNetwork().GetSession().GetRole()); };
        network["IsServer"] = []() { return GetNetwork().GetSession().GetRole() == NetRole::SERVER; };
        network["IsClient"] = []() { return GetNetwork().GetSession().GetRole() == NetRole::CLIENT; };
        network["IsConnected"] = []() { return GetNetwork().GetSession().IsConnected(); };
        network["IsConnecting"] = []() { return GetNetwork().IsConnecting(); };
        network["GetPeerCount"] = []() { return GetNetwork().GetSession().GetPeerCount(); };
        network["GetPing"] = [](sol::optional<NetPeerID> peer) { return GetNetwork().GetSession().GetPingMs(peer.value_or(NET_SERVER_PEER)); };

        network["GetPeers"] = [](sol::this_state s) {
            GetNetwork().GetSession().GetPeers(sData->Peers);
            sol::table peers = sol::state_view(s).create_table(static_cast<int>(sData->Peers.size()), 0);
            for(size_t i = 0; i < sData->Peers.size(); i++)
                peers.raw_set(static_cast<int64_t>(i + 1), sData->Peers[i]);
            return peers;
        };

        // Network.GetStats(t?) -> { Role, Peers, PingMs, KBIn, KBOut }, fills the caller's table when given
        network["GetStats"] = [](sol::optional<sol::table> target, sol::this_state s) {
            sol::table stats = target ? *target : sol::state_view(s).create_table(0, 5);
            const NetStats& netStats = GetNetwork().GetStats();
            stats.raw_set("Role", RoleToString(netStats.Role), "Peers", netStats.Peers, "PingMs", netStats.PingMs, "KBIn", netStats.KBInPerSec, "KBOut", netStats.KBOutPerSec);
            return stats;
        };

        // Handlers: Network.On(name, function(peer, data) end) -> handle, Network.Off(handle)
        network["On"] = [](const String& name, sol::protected_function function) -> Uint {
            const uint32_t hash = HashMessageName(name);
            MessageHandlers& handlers = sData->Messages[hash];
            if(handlers.Name.empty())
                handlers.Name = name;
            else if(handlers.Name != name)
            {
                Log<Severity::Error>("[Network] Network.On: '{}' and '{}' share a hash, rename one of them", name, handlers.Name);
                return 0;
            }
            return AddHandler(handlers.Entries, function);
        };
        network["Off"] = [](Uint handle) { RemoveHandler(handle); };
        network["OnConnected"] = [](sol::protected_function function) { return AddHandler(sData->Connected, function); };
        network["OnDisconnected"] = [](sol::protected_function function) { return AddHandler(sData->Disconnected, function); };

        // Network.Send(peer, name, data, reliable?) -> ok, error. reliable defaults to true
        network["Send"] = [](NetPeerID peer, const String& name, sol::stack_object data, sol::optional<bool> reliable, sol::this_state s) {
            return SendNetMessage(peer, name, data, reliable, s, false, sol::nullopt);
        };
        network["SendToServer"] = [](const String& name, sol::stack_object data, sol::optional<bool> reliable, sol::this_state s) {
            return SendNetMessage(NET_SERVER_PEER, name, data, reliable, s, false, sol::nullopt);
        };
        // Network.Broadcast(name, data, reliable?, exceptPeer?): server -> every client, client -> the server
        network["Broadcast"] = [](const String& name, sol::stack_object data, sol::optional<bool> reliable, sol::optional<NetPeerID> exceptPeer, sol::this_state s) {
            return SendNetMessage(NET_SERVER_PEER, name, data, reliable, s, true, exceptPeer);
        };

        // LAN discovery
        network["Advertise"] = [](const String& serverName) -> SendResult {
            String error;
            if(!GetNetwork().StartAdvertising(serverName, error))
            {
                Log<Severity::Warn>("[Network] Advertise failed: {}", error);
                return Fail(error);
            }
            return { true, sol::nullopt };
        };
        network["StopAdvertising"] = []() { GetNetwork().StopAdvertising(); };
        network["StartDiscovery"] = []() -> SendResult {
            String error;
            if(!GetNetwork().StartDiscovery(error))
            {
                Log<Severity::Warn>("[Network] StartDiscovery failed: {}", error);
                return Fail(error);
            }
            return { true, sol::nullopt };
        };
        network["StopDiscovery"] = []() { GetNetwork().StopDiscovery(); };
        network["IsDiscovering"] = []() { return GetNetwork().GetDiscovery().IsDiscovering(); };

        // -> { { Name, Address, Port, Players, MaxPlayers }, ... } (a new table: call it when the list is shown, not every frame)
        network["GetDiscoveredServers"] = [](sol::this_state s) {
            sol::state_view state(s);
            const Vector<NetServerInfo>& servers = GetNetwork().GetDiscovery().GetServers();
            sol::table list = state.create_table(static_cast<int>(servers.size()), 0);
            for(size_t i = 0; i < servers.size(); i++)
            {
                const NetServerInfo& server = servers[i];
                sol::table entry = state.create_table(0, 5);
                entry.raw_set("Name", server.Name, "Address", server.Address, "Port", server.Port, "Players", server.Players, "MaxPlayers", server.MaxPlayers);
                list.raw_set(static_cast<int64_t>(i + 1), entry);
            }
            return list;
        };
    }

    void BindNetwork(void* luaState)
    {
        sol::state_view& lua = *static_cast<sol::state_view*>(luaState);
        sLua = &lua;
        sData = new NetworkLuaData();

        BindHttp(lua);
        BindSession(lua);
        Core::GetNetwork()->SetEventHandler(OnNetworkEvent, nullptr);
    }

    void ResetNetworkSession()
    {
        if(!sData)
            return;
        sData->Messages.clear();
        sData->Connected.clear();
        sData->Disconnected.clear();
        sData->WarnedHashes.clear();
        sData->NeedsCompact = false;
    }

    void ShutdownNetwork()
    {
        if(Network* network = Core::GetNetwork())
        {
            network->SetEventHandler(nullptr, nullptr);
            network->Reset(); // Pending HTTP callbacks hold Lua functions
        }
        delete sData;
        sData = nullptr;
        sLua = nullptr;
    }

} // namespace Surge::ScriptBinding
