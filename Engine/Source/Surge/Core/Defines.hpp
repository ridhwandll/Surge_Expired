// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Logger/Logger.hpp"
#include "Surge/Core/Time/Timer.hpp"
#include <cstdint>

// Platform detection
#ifdef _WIN32
    // Compiler sets SURGE_PLATFORM_WINDOWS
    #define SCRIPT_API __declspec(dllexport)

    #ifdef SURGE_EXPORT
    #define SURGE_API
    #else
    #define SURGE_API
    #endif // SURGE_EXPORT

#elif __APPLE__
    #define SURGE_APPLE
    #error "WE DO NOT SUPPORT AND WILL NOT SUPPORT MAC"
    #define SCRIPT_API "Compiler dependent kekw! Fill this with correct alterantive of __declspec(dllexport)"

#elif __ANDROID__
    // Compiler sets SURGE_PLATFORM_ANDROID
    #define SCRIPT_API __attribute__((visibility("default")))

    #ifdef SURGE_EXPORT
    #define SURGE_API
    #else
    #define SURGE_API
    #endif // SURGE_EXPORT

#elif __linux__
    #define SURGE_LINUX
    #error "WE WILL NOT SUPPORT LINUX PC"
    #define SCRIPT_API "Compiler dependent kekw! Fill this with correct alterantive of __declspec(dllexport)"
#endif

// Assertions
#ifdef SURGE_DEBUG

#ifdef _MSC_VER
    #define ASSERT() __debugbreak()
#else
    #define ASSERT() __builtin_trap()
#endif

// do/while(0): one statement, so 'if(x) SG_ASSERT(...); else ...' compiles
#define SG_ASSERT(condition, ...)                                  \
    do                                                             \
    {                                                              \
        if (!(condition))                                          \
        {                                                          \
            ::Surge::Log<::Surge::Severity::Fatal>(__VA_ARGS__);   \
            ASSERT();                                              \
        }                                                          \
    } while (0)
#define SG_ASSERT_NOMSG(condition)                                         \
    do                                                                     \
    {                                                                      \
        if (!(condition))                                                  \
        {                                                                  \
            ::Surge::Log<::Surge::Severity::Fatal>("Assertion Failed!");   \
            ASSERT();                                                      \
        }                                                                  \
    } while (0)
#define SG_ASSERT_INTERNAL(...)                                \
    do                                                         \
    {                                                          \
        ::Surge::Log<::Surge::Severity::Fatal>(__VA_ARGS__);   \
        ASSERT();                                              \
    } while (0)
#define SG_VERIFY(condition, ...)                                          \
    (static_cast<bool>(condition) ? true : [&]() -> bool                   \
    {                                                                      \
        ::Surge::Log<::Surge::Severity::Fatal>(__VA_ARGS__);               \
        ASSERT();                                                          \
        return false;                                                      \
    }())
#define SCOPED_TIMER(...) Timer tImEr(std::format(__VA_ARGS__), true)
#else
#define ASSERT() ((void)0)
#define SG_ASSERT(...) ((void)0)
#define SG_ASSERT_NOMSG(...) ((void)0)
#define SG_ASSERT_INTERNAL(...) ((void)0)
// Release keeps the check: logs an error once per call site (a check failing every frame doesn't flood the log) and returns false
#define SG_VERIFY(condition, ...)                                          \
    (static_cast<bool>(condition) ? true : [&]() -> bool                   \
    {                                                                      \
        static std::atomic<bool> sReported{ false };                       \
        if (!sReported.exchange(true, std::memory_order_relaxed))          \
            ::Surge::Log<::Surge::Severity::Error>(__VA_ARGS__);           \
        return false;                                                      \
    }())
#define SCOPED_TIMER(...) Timer tImEr(std::format(__VA_ARGS__), true)
#endif
// SG_ASSERT: compiled out in Release, for hot paths and failures there's no sane way to continue from (never put side effects inside).
// SG_VERIFY: stays in Release for cold paths that can bail out: 'if(!SG_VERIFY(entity, "[Scene] ...")) return;'. The condition always runs.

// Defines and stuff

#if defined(__clang__) || defined(__GNUC__)
    #define FORCEINLINE __attribute__((always_inline)) inline
#elif defined(_MSC_VER)
    #define FORCEINLINE __forceinline
#else
    #define FORCEINLINE inline
#endif

#define NODISCARD [[nodiscard]]

#define BIT(x) (1 << x)
#define MAKE_BIT_ENUM(type, enumDeriveType)                                                                                                    \
    FORCEINLINE type operator|(type a, type b) { return static_cast<type>(static_cast<enumDeriveType>(a) | static_cast<enumDeriveType>(b)); }        \
    FORCEINLINE type& operator|=(type& a, type b) { return a = static_cast<type>(static_cast<enumDeriveType>(a) | static_cast<enumDeriveType>(b)); } \
    FORCEINLINE bool operator&(type a, type b) { return static_cast<bool>(static_cast<enumDeriveType>(a) & static_cast<enumDeriveType>(b)); }

#define SURGE_DISABLE_COPY(CLASS) \
public:                           \
    CLASS(const CLASS&) = delete; \
    CLASS& operator=(const CLASS&) = delete

#define SURGE_DISABLE_COPY_AND_MOVE(CLASS) \
public:                                    \
    CLASS(const CLASS&) = delete;          \
    CLASS(CLASS&&) = delete;               \
    CLASS& operator=(CLASS&&) = delete;    \
    CLASS& operator=(const CLASS&) = delete

//TODO: Maybe move to a platform specific file
// Platform specific macros
#define ENABLE_WIN32_DEBUG_MESSAGE 0
#if defined(SURGE_PLATFORM_WINDOWS) && defined(SURGE_DEBUG) && (ENABLE_WIN32_DEBUG_MESSAGE == 1)
#define SURGE_GET_WIN32_LAST_ERROR                                                                                                                                                  \
    {                                                                                                                                                                               \
        DWORD err = GetLastError();                                                                                                                                                 \
        LPSTR buffer;                                                                                                                                                               \
        FormatMessageA(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, err, 0, reinterpret_cast<LPSTR>(&buffer), 0, nullptr); \
        ::Surge::Log<Surge::Severity::Debug>("[Windows] Function: {0} - File: {1}, at line {2} - Message: {3}", __FUNCTION__, __FILE__, __LINE__, buffer);                          \
    }
#else
#define SURGE_GET_WIN32_LAST_ERROR
#endif // SURGE_WINDOWS

#define EVER (;;) // (Rid) Just for the love of the game

namespace Surge
{
    using Uint = uint32_t;
    using Byte = uint8_t;

    template <typename T1, typename T2>
    struct Pair
    {
        T1 Data1;
        T2 Data2;
    };

} // namespace Surge