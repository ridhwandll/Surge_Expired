// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once

namespace Surge::ScriptBinding
{
    void BindNetwork(void* luaState); // Http.*, Json.*, Network.* (session, named messages, LAN discovery); installs the Network event handler
    void ResetNetworkSession();       // ScriptEngine::ResetSession: drops every Network.On/OnConnected/OnDisconnected handler
    void ShutdownNetwork();           // ScriptEngine::Shutdown, before the Lua state closes: handlers and pending HTTP callbacks hold Lua functions
}
