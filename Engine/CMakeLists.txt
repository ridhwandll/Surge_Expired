include(${CMAKE_SOURCE_DIR}/scripts/CMakeUtils.cmake)

file(GLOB_RECURSE SOURCE_FILES
    Source/*.cpp
    Source/*.hpp
)

set(INCLUDE_DIRS
    Source
    Source/SurgeReflect/Include
)
set(VENDOR_INCLUDES
    Vendor
    Vendor/glm
    Vendor/Vulkan-Headers/Include
    Vendor/VulkanMemoryAllocator/Include
    Vendor/volk
    Vendor/ImGui
    Vendor/Optick/Include
    Vendor/entt/Include
    Vendor/json/Include
    Vendor/FontAwesome
    Vendor/basisu
    Vendor/JoltPhysics
    Vendor/lua/src
    Vendor/enet/include
)

set(LIB_LINKS
    volk
    ImGui
    Optick
    basisu
    Jolt
    lua
    miniaudio
    enet
)

if (WIN32)
    set(PLATFORM_COMPILE_DEFS VK_USE_PLATFORM_WIN32_KHR NOMINMAX SURGE_PLATFORM_WINDOWS)
endif (WIN32)
if (ANDROID)
    set(PLATFORM_COMPILE_DEFS VK_USE_PLATFORM_ANDROID_KHR SURGE_PLATFORM_ANDROID)
endif (ANDROID)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}")

# The engine library, built from the same sources once per consumer (only what an app links is compiled when building it)
function(AddSurgeLibrary target)
    add_library(${target} STATIC ${SOURCE_FILES})
    target_include_directories(${target} PUBLIC ${INCLUDE_DIRS})
    target_include_directories(${target} SYSTEM PUBLIC ${VENDOR_INCLUDES})
    target_link_libraries(${target} PUBLIC ${LIB_LINKS})
    if (WIN32)
        target_link_libraries(${target} PUBLIC winhttp) # Network/HTTP backend
    endif (WIN32)

    # Add Precompiled Header
    target_precompile_headers(${target} PRIVATE "Source/Surge/Pch.hpp")

    GroupSourcesByFolder(${target})
    set_property(TARGET ${target} PROPERTY VS_DEBUGGER_WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    set_target_properties(${target} PROPERTIES FOLDER Engine)

    target_compile_definitions(${target}

        PUBLIC
        "_CRT_SECURE_NO_WARNINGS"
        "_SILENCE_STDEXT_ARR_ITERS_DEPRECATION_WARNING"
        "GLM_FORCE_DEPTH_ZERO_TO_ONE"
        "GLM_FORCE_RADIANS"
        "GLM_FORCE_INTRINSICS"

        ${PLATFORM_COMPILE_DEFS}

        $<$<CONFIG:Debug>:SURGE_DEBUG>
        $<$<CONFIG:MinSizeRel>:SURGE_DEBUG>
        $<$<CONFIG:RelWithDebInfo>:SURGE_DEBUG>
        $<$<CONFIG:Release>:SURGE_RELEASE>

        PRIVATE
        SURGE_EXPORT
    )

    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
            "${CMAKE_SOURCE_DIR}/Engine/Assets/"
            "${CMAKE_SOURCE_DIR}/Android/app/src/main/assets/Engine/Assets/"
        COMMENT "Copying Engine/Assets directory to Android Assets folder"
    )
endfunction()

# Surge: the runtime (Player, Windows exports). SurgeEditor: the Editor's copy, which keeps sol2's Lua argument checks in
# Release too (SURGE_LUA_SAFETY, see ScriptEngine/Lua.hpp): a bad Lua call logs an error there instead of crashing.
# The define changes sol's inline code in every file that includes it, so an app must link exactly one of the two.
AddSurgeLibrary(Surge)
if (WIN32)
    AddSurgeLibrary(SurgeEditor)
    target_compile_definitions(SurgeEditor PUBLIC SURGE_LUA_SAFETY)
endif (WIN32)
