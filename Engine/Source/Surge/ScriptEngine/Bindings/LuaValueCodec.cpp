// Copyright (c) - SurgeTechnologies - All rights reserved
#include "LuaValueCodec.hpp"
#include "Surge/ScriptEngine/Lua.hpp"
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <cstring>
#include <format>

namespace Surge::LuaValueCodec
{
    enum class Tag : uint8_t
    {
        NIL,
        BOOL_FALSE,
        BOOL_TRUE,
        INTEGER, // Zigzag varint
        NUMBER,  // f64: Lua numbers round-trip exactly
        STRING,  // Varint length + bytes
        ARRAY,   // Varint count + values (keys 1..n)
        MAP,     // Varint count + key/value pairs
        VEC2,
        VEC3,
        VEC4,
        QUAT,    // x, y, z, w
        COUNT
    };

    static void WriteTag(Rapt0R::Writer& writer, Tag tag)
    {
        const uint8_t value = static_cast<uint8_t>(tag);
        writer.WritePODs(value);
    }

    static void WriteVarint(Rapt0R::Writer& writer, uint64_t value)
    {
        Byte bytes[10];
        size_t count = 0;
        do
        {
            Byte byte = static_cast<Byte>(value & 0x7F);
            value >>= 7;
            if(value)
                byte |= 0x80;
            bytes[count++] = byte;
        } while(value);
        writer.WriteRawBytes(bytes, count);
    }

    static bool ReadVarint(Rapt0R::Reader& reader, uint64_t& outValue)
    {
        outValue = 0;
        for(int shift = 0; shift < 64; shift += 7)
        {
            uint8_t byte = 0;
            if(!reader.ReadPODs(byte))
                return false;
            outValue |= static_cast<uint64_t>(byte & 0x7F) << shift;
            if(!(byte & 0x80))
                return true;
        }
        return false; // More than 10 bytes
    }

    static uint64_t ZigZag(int64_t value) { return (static_cast<uint64_t>(value) << 1) ^ static_cast<uint64_t>(value >> 63); }
    static int64_t UnZigZag(uint64_t value) { return static_cast<int64_t>(value >> 1) ^ -static_cast<int64_t>(value & 1); }

    static bool EncodeValue(lua_State* L, int index, Rapt0R::Writer& writer, int depth, String& outError);

    static bool EncodeTable(lua_State* L, int index, Rapt0R::Writer& writer, int depth, String& outError)
    {
        if(depth >= MAX_DEPTH)
        {
            outError = std::format("tables nested deeper than {} levels (cyclic table?)", MAX_DEPTH);
            return false;
        }
        if(!lua_checkstack(L, 4))
        {
            outError = "Lua stack overflow";
            return false;
        }

        // First pass: a sequence 1..n is sent as an array, anything else as a map
        lua_Integer count = 0;
        lua_Integer maxKey = 0;
        bool isArray = true;
        lua_pushnil(L);
        while(lua_next(L, index) != 0)
        {
            count++;
            if(isArray)
            {
                if(lua_type(L, -2) == LUA_TNUMBER && lua_isinteger(L, -2) && lua_tointeger(L, -2) >= 1)
                    maxKey = std::max(maxKey, lua_tointeger(L, -2));
                else
                    isArray = false;
            }
            lua_pop(L, 1);
        }

        if(isArray && maxKey == count)
        {
            WriteTag(writer, Tag::ARRAY);
            WriteVarint(writer, static_cast<uint64_t>(count));
            for(lua_Integer i = 1; i <= count; i++)
            {
                lua_rawgeti(L, index, i);
                const bool encoded = EncodeValue(L, lua_gettop(L), writer, depth + 1, outError);
                lua_pop(L, 1);
                if(!encoded)
                    return false;
            }
            return true;
        }

        WriteTag(writer, Tag::MAP);
        WriteVarint(writer, static_cast<uint64_t>(count));
        lua_pushnil(L);
        while(lua_next(L, index) != 0)
        {
            const int top = lua_gettop(L);
            if(!EncodeValue(L, top - 1, writer, depth + 1, outError) || !EncodeValue(L, top, writer, depth + 1, outError))
            {
                lua_pop(L, 2);
                return false;
            }
            lua_pop(L, 1);
        }
        return true;
    }

    static bool EncodeUserdata(lua_State* L, int index, Rapt0R::Writer& writer, String& outError)
    {
        if(sol::stack::check<glm::vec2>(L, index, sol::no_panic))
        {
            const glm::vec2 v = sol::stack::get<glm::vec2>(L, index);
            WriteTag(writer, Tag::VEC2);
            writer.WritePODs(v.x, v.y);
            return true;
        }
        if(sol::stack::check<glm::vec3>(L, index, sol::no_panic))
        {
            const glm::vec3 v = sol::stack::get<glm::vec3>(L, index);
            WriteTag(writer, Tag::VEC3);
            writer.WritePODs(v.x, v.y, v.z);
            return true;
        }
        if(sol::stack::check<glm::vec4>(L, index, sol::no_panic))
        {
            const glm::vec4 v = sol::stack::get<glm::vec4>(L, index);
            WriteTag(writer, Tag::VEC4);
            writer.WritePODs(v.x, v.y, v.z, v.w);
            return true;
        }
        if(sol::stack::check<glm::quat>(L, index, sol::no_panic))
        {
            const glm::quat q = sol::stack::get<glm::quat>(L, index);
            WriteTag(writer, Tag::QUAT);
            writer.WritePODs(q.x, q.y, q.z, q.w);
            return true;
        }

        outError = "this userdata cannot be sent (only Math.Vec2/Vec3/Vec4/Quat can)";
        return false;
    }

    static bool EncodeValue(lua_State* L, int index, Rapt0R::Writer& writer, int depth, String& outError)
    {
        switch(lua_type(L, index))
        {
            case LUA_TNONE:
            case LUA_TNIL:
                WriteTag(writer, Tag::NIL);
                return true;
            case LUA_TBOOLEAN:
                WriteTag(writer, lua_toboolean(L, index) ? Tag::BOOL_TRUE : Tag::BOOL_FALSE);
                return true;
            case LUA_TNUMBER:
                if(lua_isinteger(L, index))
                {
                    WriteTag(writer, Tag::INTEGER);
                    WriteVarint(writer, ZigZag(static_cast<int64_t>(lua_tointeger(L, index))));
                }
                else
                {
                    const double number = static_cast<double>(lua_tonumber(L, index));
                    WriteTag(writer, Tag::NUMBER);
                    writer.WritePODs(number);
                }
                return true;
            case LUA_TSTRING:
            {
                size_t length = 0;
                const char* text = lua_tolstring(L, index, &length);
                WriteTag(writer, Tag::STRING);
                WriteVarint(writer, length);
                writer.WriteRawBytes(text, length);
                return true;
            }
            case LUA_TTABLE: return EncodeTable(L, index, writer, depth, outError);
            case LUA_TUSERDATA: return EncodeUserdata(L, index, writer, outError);
            default:
                outError = std::format("a {} cannot be sent (only nil, booleans, numbers, strings, tables and Math vectors)", lua_typename(L, lua_type(L, index)));
                return false;
        }
    }

    static bool IsValidKey(lua_State* L, int index)
    {
        const int type = lua_type(L, index);
        if(type == LUA_TNIL)
            return false;
        if(type == LUA_TNUMBER && !lua_isinteger(L, index))
        {
            // lua_rawset raises an error on a NaN key. Checked on the bits: fast math (/fp:fast, -ffast-math) folds isnan to false
            const double number = static_cast<double>(lua_tonumber(L, index));
            uint64_t bits = 0;
            std::memcpy(&bits, &number, sizeof(bits));
            return (bits & 0x7FF0000000000000ull) != 0x7FF0000000000000ull || (bits & 0x000FFFFFFFFFFFFFull) == 0;
        }
        return true;
    }

    static bool DecodeValue(lua_State* L, Rapt0R::Reader& reader, int depth)
    {
        if(depth > MAX_DEPTH || !lua_checkstack(L, 3))
            return false;

        uint8_t tagByte = 0;
        if(!reader.ReadPODs(tagByte) || tagByte >= static_cast<uint8_t>(Tag::COUNT))
            return false;

        switch(static_cast<Tag>(tagByte))
        {
            case Tag::NIL: lua_pushnil(L); return true;
            case Tag::BOOL_FALSE: lua_pushboolean(L, 0); return true;
            case Tag::BOOL_TRUE: lua_pushboolean(L, 1); return true;
            case Tag::INTEGER:
            {
                uint64_t value = 0;
                if(!ReadVarint(reader, value))
                    return false;
                lua_pushinteger(L, static_cast<lua_Integer>(UnZigZag(value)));
                return true;
            }
            case Tag::NUMBER:
            {
                double number = 0.0;
                if(!reader.ReadPODs(number))
                    return false;
                lua_pushnumber(L, static_cast<lua_Number>(number));
                return true;
            }
            case Tag::STRING:
            {
                uint64_t length = 0;
                if(!ReadVarint(reader, length) || !reader.EnsureRemaining(static_cast<size_t>(length)))
                    return false;
                lua_pushlstring(L, reinterpret_cast<const char*>(reader.UnreadSpan().data()), static_cast<size_t>(length));
                return reader.Skip(static_cast<size_t>(length));
            }
            case Tag::ARRAY:
            {
                uint64_t count = 0;
                if(!ReadVarint(reader, count) || !reader.EnsureElements(static_cast<size_t>(count), 1))
                    return false;
                lua_createtable(L, static_cast<int>(count), 0);
                for(uint64_t i = 0; i < count; i++)
                {
                    if(!DecodeValue(L, reader, depth + 1))
                        return false;
                    lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
                }
                return true;
            }
            case Tag::MAP:
            {
                uint64_t count = 0;
                if(!ReadVarint(reader, count) || !reader.EnsureElements(static_cast<size_t>(count), 2))
                    return false;
                lua_createtable(L, 0, static_cast<int>(count));
                for(uint64_t i = 0; i < count; i++)
                {
                    if(!DecodeValue(L, reader, depth + 1) || !IsValidKey(L, -1) || !DecodeValue(L, reader, depth + 1))
                        return false;
                    lua_rawset(L, -3);
                }
                return true;
            }
            case Tag::VEC2:
            {
                float x = 0.0f, y = 0.0f;
                if(!reader.ReadPODs(x, y))
                    return false;
                sol::stack::push(L, glm::vec2(x, y));
                return true;
            }
            case Tag::VEC3:
            {
                float x = 0.0f, y = 0.0f, z = 0.0f;
                if(!reader.ReadPODs(x, y, z))
                    return false;
                sol::stack::push(L, glm::vec3(x, y, z));
                return true;
            }
            case Tag::VEC4:
            {
                float x = 0.0f, y = 0.0f, z = 0.0f, w = 0.0f;
                if(!reader.ReadPODs(x, y, z, w))
                    return false;
                sol::stack::push(L, glm::vec4(x, y, z, w));
                return true;
            }
            case Tag::QUAT:
            {
                float x = 0.0f, y = 0.0f, z = 0.0f, w = 1.0f;
                if(!reader.ReadPODs(x, y, z, w))
                    return false;
                sol::stack::push(L, glm::quat(w, x, y, z));
                return true;
            }
            case Tag::COUNT: return false;
        }
        return false;
    }

    bool Encode(lua_State* L, int index, Rapt0R::Writer& writer, String& outError)
    {
        const int top = lua_gettop(L);
        const bool encoded = EncodeValue(L, lua_absindex(L, index), writer, 0, outError);
        lua_settop(L, top);
        if(encoded && writer.HasError())
        {
            outError = "out of memory";
            return false;
        }
        return encoded;
    }

    bool Decode(lua_State* L, Rapt0R::Reader& reader)
    {
        const int top = lua_gettop(L);
        if(!DecodeValue(L, reader, 0) || reader.HasError() || reader.RemainingBytes() != 0)
        {
            lua_settop(L, top);
            return false;
        }
        return true;
    }

} // namespace Surge::LuaValueCodec
