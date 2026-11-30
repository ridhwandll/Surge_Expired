# ImGuiColorTextEdit (goossens rewrite, MIT): the Editor's Script Editor widget
# Upstream: https://github.com/goossens/ImGuiColorTextEdit @ 399fcae7f4140c480d3ba96cf4f1c761eec06cdf (TextDiff, dtl, extras and the example are left out)
include(${CMAKE_SOURCE_DIR}/scripts/CMakeUtils.cmake)

add_library(ImGuiColorTextEdit STATIC
    ${CMAKE_SOURCE_DIR}/Editor/Vendor/ImGuiColorTextEdit/TextEditor.cpp
    ${CMAKE_SOURCE_DIR}/Editor/Vendor/ImGuiColorTextEdit/TextEditor.h
    ${CMAKE_SOURCE_DIR}/Editor/Vendor/ImGuiColorTextEdit/TextEditorLanguages.h
)

target_include_directories(ImGuiColorTextEdit SYSTEM PUBLIC .) # SYSTEM: the Editor's /W4 must not see the header's warnings
target_include_directories(ImGuiColorTextEdit SYSTEM PRIVATE
    ${CMAKE_SOURCE_DIR}/Engine/Vendor/ImGui
    ${CMAKE_SOURCE_DIR}/Engine/Vendor/glm # imconfig.h
)
target_link_libraries(ImGuiColorTextEdit PRIVATE ImGui)

# Vendor code: no warnings (the Editor builds with /W4)
if ("${CMAKE_CXX_COMPILER_ID}" STREQUAL "Clang")
    target_compile_options(ImGuiColorTextEdit PRIVATE -w)
elseif ("${CMAKE_CXX_COMPILER_ID}" STREQUAL "MSVC")
    target_compile_options(ImGuiColorTextEdit PRIVATE /W0)
endif()

GroupSourcesByFolder(ImGuiColorTextEdit)
set_target_properties(ImGuiColorTextEdit PROPERTIES FOLDER Dependencies)
