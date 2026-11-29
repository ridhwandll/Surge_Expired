// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Surge/Network/HttpBackend.hpp"
#include <Windows.h>
#include <winhttp.h>
#include <string>

// WinHTTP, synchronous on the NetWorker thread: system TLS, certificate store and proxy settings, gzip/deflate decoded by WinHTTP
namespace Surge::HttpBackend
{
    static HINTERNET sSession = nullptr; // Worker thread only, reused so connections stay alive between requests

    static std::wstring Widen(const String& text)
    {
        if(text.empty())
            return {};
        const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
        std::wstring result(static_cast<size_t>(length), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), length);
        return result;
    }

    static const char* ErrorFromCode(DWORD code)
    {
        switch(code)
        {
            case ERROR_WINHTTP_TIMEOUT: return "timeout";
            case ERROR_WINHTTP_NAME_NOT_RESOLVED: return "dns";
            case ERROR_WINHTTP_CANNOT_CONNECT:
            case ERROR_WINHTTP_CONNECTION_ERROR: return "connect";
            case ERROR_WINHTTP_SECURE_FAILURE:
            case ERROR_WINHTTP_SECURE_INVALID_CA:
            case ERROR_WINHTTP_SECURE_CERT_DATE_INVALID:
            case ERROR_WINHTTP_SECURE_CERT_CN_INVALID: return "tls";
            case ERROR_WINHTTP_INVALID_URL:
            case ERROR_WINHTTP_UNRECOGNIZED_SCHEME: return "bad_url";
            default: return "network";
        }
    }

    struct ScopedHandle
    {
        HINTERNET Handle = nullptr;
        ~ScopedHandle()
        {
            if(Handle)
                WinHttpCloseHandle(Handle);
        }
    };

    void Perform(const HttpRequest& request, HttpResponse& response)
    {
        if(!sSession)
        {
            sSession = WinHttpOpen(L"Surge/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
            if(!sSession)
            {
                response.Error = "network";
                return;
            }
            DWORD decompression = WINHTTP_DECOMPRESSION_FLAG_ALL;
            WinHttpSetOption(sSession, WINHTTP_OPTION_DECOMPRESSION, &decompression, sizeof(decompression));
        }

        const std::wstring url = Widen(request.Url);
        URL_COMPONENTS parts = {};
        parts.dwStructSize = sizeof(parts);
        parts.dwSchemeLength = static_cast<DWORD>(-1);
        parts.dwHostNameLength = static_cast<DWORD>(-1);
        parts.dwUrlPathLength = static_cast<DWORD>(-1);
        parts.dwExtraInfoLength = static_cast<DWORD>(-1);
        if(!WinHttpCrackUrl(url.c_str(), 0, 0, &parts))
        {
            response.Error = "bad_url";
            return;
        }

        const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
        std::wstring path(parts.lpszUrlPath, parts.dwUrlPathLength);
        if(parts.lpszExtraInfo && parts.dwExtraInfoLength)
            path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength); // ?query
        if(path.empty())
            path = L"/";

        ScopedHandle connection = { WinHttpConnect(sSession, host.c_str(), parts.nPort, 0) };
        if(!connection.Handle)
        {
            response.Error = ErrorFromCode(GetLastError());
            return;
        }

        const std::wstring method = Widen(HttpMethodToString(request.Method));
        const DWORD flags = parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0;
        ScopedHandle handle = { WinHttpOpenRequest(connection.Handle, method.c_str(), path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags) };
        if(!handle.Handle)
        {
            response.Error = ErrorFromCode(GetLastError());
            return;
        }

        const int timeout = static_cast<int>(request.TimeoutMs);
        WinHttpSetTimeouts(handle.Handle, timeout, timeout, timeout, timeout);

        std::wstring headers;
        for(const auto& [name, value] : request.Headers)
            headers += Widen(name) + L": " + Widen(value) + L"\r\n";

        const DWORD bodySize = static_cast<DWORD>(request.Body.size());
        void* body = bodySize ? const_cast<char*>(request.Body.data()) : WINHTTP_NO_REQUEST_DATA;
        if(!WinHttpSendRequest(handle.Handle, headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(), static_cast<DWORD>(-1L), body, bodySize, bodySize, 0) ||
           !WinHttpReceiveResponse(handle.Handle, nullptr))
        {
            response.Error = ErrorFromCode(GetLastError());
            return;
        }

        DWORD status = 0;
        DWORD statusSize = sizeof(status);
        WinHttpQueryHeaders(handle.Handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX);
        response.Status = static_cast<int>(status);

        while(true)
        {
            DWORD available = 0;
            if(!WinHttpQueryDataAvailable(handle.Handle, &available))
            {
                response.Error = ErrorFromCode(GetLastError());
                return;
            }
            if(available == 0)
                break;

            const size_t offset = response.Body.size();
            if(offset + available > request.MaxResponseBytes)
            {
                response.Error = "too_large";
                response.Body.clear();
                return;
            }

            response.Body.resize(offset + available);
            DWORD read = 0;
            if(!WinHttpReadData(handle.Handle, response.Body.data() + offset, available, &read))
            {
                response.Error = ErrorFromCode(GetLastError());
                return;
            }
            response.Body.resize(offset + read);
        }
    }

    void OnWorkerThreadExit()
    {
        if(sSession)
        {
            WinHttpCloseHandle(sSession);
            sSession = nullptr;
        }
    }

} // namespace Surge::HttpBackend
