// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Scripting/LuaApi.hpp"
#include "Utility/EditorUI.hpp"
#include <TextEditor.h>
#include <string_view>

// Lua for the Script Editor, colored the way Visual Assist colors C++: calls are functions/methods, members and locals are variables,
// Surge API classes/tables/enums are classes, ALL_CAPS names are macros (enum members after a '.'), Lua's libraries are namespaces
namespace Surge::ScriptLanguage
{
    // Visual Assist roles on the editor's custom palette slots
    constexpr TextEditor::Color METHOD = TextEditor::Color::customColor1;
    constexpr TextEditor::Color TYPE = TextEditor::Color::customColor2;
    constexpr TextEditor::Color VARIABLE = TextEditor::Color::customColor3;
    constexpr TextEditor::Color CONSTANT = TextEditor::Color::customColor4;
    constexpr TextEditor::Color NAMESPACE = TextEditor::Color::customColor5;
    constexpr TextEditor::Color ENUM_MEMBER = TextEditor::Color::customColor6;

    // Path of the Lua API definitions (Scripting/LuaApi parses it)
    constexpr const char* SURGE_API_PATH = LuaApi::SURGE_API_PATH;

    // Built on first use: Lua's definition + a tokenizer knowing every type SurgeAPI.lua declares (LuaApi)
    const TextEditor::Language* GetLua();
    TextEditor::Palette GetPalette(EditorUI::Theme theme);

} // namespace Surge::ScriptLanguage
