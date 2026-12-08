// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once

// Must be defined before ANY inclusion of sol.hpp
#define SOL_USING_CXX_LUA   0    // Lua compiled as C, not C++
#define SOL_PRINT_ERRORS    0

// Debug builds and the Editor's engine library (SurgeEditor: SURGE_LUA_SAFETY, Engine/CMakeLists.txt) check every Lua call's
// arguments, a bad one is a Lua error with a traceback. The runtime's Release (Player, exports, Android) compiles the checks out:
// there a wrong argument (nil for a Vec3, ...) is undefined behavior, usually a crash.
#if defined(SURGE_DEBUG) || defined(SURGE_LUA_SAFETY)
#define SOL_ALL_SAFETIES_ON 1
#else
#define SOL_SAFE_NUMERICS        0
#define SOL_SAFE_GETTER          0
#define SOL_SAFE_FUNCTION        0
#define SOL_SAFE_FUNCTION_CALLS  0
#define SOL_SAFE_USERTYPE        0
#endif

#include <sol2/sol.hpp>
#include "Surge/Core/Memory.hpp"

namespace sol
{
    // Ref<T> handed to Lua keeps the object alive (assets, widgets) for as long as Lua holds it
    template <typename T>
    struct unique_usertype_traits<Surge::Ref<T>>
    {
        typedef T type;
        typedef Surge::Ref<T> actual_type;
        static const bool is_shared = true;
        static bool is_null(const actual_type& ptr) { return !ptr; }
        static type* get(const actual_type& ptr) { return const_cast<type*>(ptr.get()); }
    };
}

namespace Surge
{
    // sol puts __gc on every value usertype, trivially destructible ones too (glm vectors, Entity). Lua then tracks every instance
    // as finalizable: a dead one is resurrected for an empty finalizer call and only freed a whole GC cycle later.
    // Call after the usertype is fully bound: instances created afterwards are plain userdata
    template <typename T>
    inline void RemoveTrivialFinalizer(lua_State* L)
    {
        static_assert(std::is_trivially_destructible_v<T>, "Only types without a destructor can drop sol's __gc");
        for(const char* metatableName : { sol::usertype_traits<T>::metatable().c_str(), sol::usertype_traits<const T>::metatable().c_str() })
        {
            if(luaL_getmetatable(L, metatableName) == LUA_TTABLE)
            {
                lua_pushliteral(L, "__gc");
                lua_pushnil(L);
                lua_rawset(L, -3); // Also resets the metatable's metamethod cache
            }
            lua_pop(L, 1);
        }
    }
} // namespace Surge
