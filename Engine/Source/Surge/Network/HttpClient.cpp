// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Surge/Network/HttpClient.hpp"
#include "Surge/Network/NetWorker.hpp"
#include "Surge/Network/HttpBackend.hpp"
#include "Surge/Core/Logger/Logger.hpp"

namespace Surge
{
    static bool HasHttpScheme(const String& url)
    {
        return url.starts_with("https://") || url.starts_with("http://");
    }

    HttpRequestID HttpClient::Send(HttpRequest request, Callback onDone)
    {
        HttpResponse refused;
        if(!HasHttpScheme(request.Url))
            refused.Error = "bad_url";
        else if(mPending.size() >= MAX_PENDING)
            refused.Error = "queue_full";

        if(!refused.Error.empty())
        {
            Log<Severity::Warn>("[Network] HTTP {} {} refused: {}", HttpMethodToString(request.Method), request.Url, refused.Error);
            mRefused.emplace_back(std::move(onDone), std::move(refused));
            return 0;
        }

        const HttpRequestID id = mNextID++;
        mPending.emplace(id, std::move(onDone));
        mWorker.Submit([this, id, request = std::move(request)]() -> NetWorker::Completion {
            HttpResponse response;
            HttpBackend::Perform(request, response);
            return [this, id, response = std::move(response)]() { Complete(id, response); };
        });
        return id;
    }

    void HttpClient::Cancel(HttpRequestID id)
    {
        mPending.erase(id);
    }

    void HttpClient::Reset()
    {
        mPending.clear();
        mRefused.clear();
    }

    void HttpClient::DeliverRefused()
    {
        if(mRefused.empty())
            return;

        Vector<std::pair<Callback, HttpResponse>> refused;
        refused.swap(mRefused); // A callback may send again
        for(auto& [callback, response] : refused)
        {
            if(callback)
                callback(response);
        }
    }

    void HttpClient::Complete(HttpRequestID id, const HttpResponse& response)
    {
        auto it = mPending.find(id);
        if(it == mPending.end())
            return; // Canceled or reset

        Callback callback = std::move(it->second);
        mPending.erase(it);
        if(!response.Error.empty())
            Log<Severity::Warn>("[Network] HTTP request {} failed: {} (status {})", id, response.Error, response.Status);
        if(callback)
            callback(response);
    }

} // namespace Surge
