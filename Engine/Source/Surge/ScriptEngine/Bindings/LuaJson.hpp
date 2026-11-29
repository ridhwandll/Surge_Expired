// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/ScriptEngine/Lua.hpp"
#include "Surge/Core/String.hpp"
#include <json/json.hpp>

// Lua values <-> JSON, shared by Storage.* (save files) and Json.Encode/Decode. Sequences 1..n become arrays, other tables objects with
// string keys, Math.Vec2/Vec3/Vec4 {"$vec3": [x, y, z]}. Functions, other userdata and cycles fail with a message naming the path
namespace Surge::LuaJson
{
    bool ToJson(const sol::object& object, nlohmann::json& out, const String& rootName, String& outError);
    sol::object ToLua(const nlohmann::json& json, sol::state_view lua);
}
