// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Network/NetTypes.hpp"
#include <functional>
#include <unordered_map>

namespace Surge
{
    class NetWorker;

    // Async HTTP(S): requests run one at a time on the NetWorker, callbacks run on the main thread from Network::Poll (never inside Send)
    class HttpClient
    {
    public:
        using Callback = std::function<void(const HttpResponse&)>;
        static constexpr Uint MAX_PENDING = 32;

        explicit HttpClient(NetWorker& worker) : mWorker(worker) {}
        SURGE_DISABLE_COPY_AND_MOVE(HttpClient);

        // The callback always runs once, from a later Poll: with the response, or with Error = "queue_full"/"bad_url" (returns 0 then).
        // Never after Cancel/Reset
        HttpRequestID Send(HttpRequest request, Callback onDone);
        void Cancel(HttpRequestID id); // The request may still run, its result is dropped
        void Reset();                  // Drops every pending callback (Editor Play stop, ScriptEngine shutdown: they hold Lua functions)

        void DeliverRefused(); // Network::Poll
        Uint GetPendingCount() const { return static_cast<Uint>(mPending.size()); }

    private:
        void Complete(HttpRequestID id, const HttpResponse& response);

    private:
        NetWorker& mWorker;
        std::unordered_map<HttpRequestID, Callback> mPending;
        Vector<std::pair<Callback, HttpResponse>> mRefused;
        HttpRequestID mNextID = 1;
    };

} // namespace Surge
