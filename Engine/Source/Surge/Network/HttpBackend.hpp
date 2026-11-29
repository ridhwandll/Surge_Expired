// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Network/NetTypes.hpp"

// The platform's own HTTP stack, so no TLS library ships with the engine: WinHTTP on Windows (Platform/Windows/WindowsHttp.cpp),
// Java's HttpsURLConnection through JNI on Android (Platform/Android/AndroidHttp.cpp + SurgeHttp.java)
namespace Surge::HttpBackend
{
    // Blocking, NetWorker thread only. Fills Status/Body, or Error when no complete response arrived
    void Perform(const HttpRequest& request, HttpResponse& response);

    // Called by the NetWorker thread before it exits (Android: DetachCurrentThread)
    void OnWorkerThreadExit();
}
