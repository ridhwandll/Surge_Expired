// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/String.hpp"
#include "Surge/Core/Raptor/Raptor.hpp"

struct lua_State;

// Lua values <-> compact binary for network messages: a tag byte, then zigzag varint integers, f64 numbers, varint length strings,
// varint counted arrays (sequences 1..n) and maps, f32 Math.Vec2/Vec3/Vec4/Quat. Received bytes are untrusted: Decode is bounds checked,
// limited to MAX_DEPTH and rejects every malformed input (unknown tags, nil or NaN keys, trailing bytes) without raising a Lua error
namespace Surge::LuaValueCodec
{
    inline constexpr int MAX_DEPTH = 16;

    // Appends the value at the stack index. False with outError for functions, threads, other userdata and tables nested deeper than MAX_DEPTH
    bool Encode(lua_State* L, int index, Rapt0R::Writer& writer, String& outError);

    // Pushes the decoded value (the whole input must be one value). False and nothing pushed when the bytes are malformed
    bool Decode(lua_State* L, Rapt0R::Reader& reader);
}
