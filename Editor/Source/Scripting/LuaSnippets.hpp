// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/String.hpp"
#include "Surge/Core/Vector.hpp"
#include <span>
#include <string_view>

// Script Editor snippets: type the prefix, then Tab. Bodies use the common snippet syntax (VS Code's / TextMate's):
// $1 / ${1:default} / ${1|a,b|} (the first choice) are the fields Tab walks through, a number used again mirrors the first one,
// $0 is where the cursor ends (after the text when missing), \t one indentation step, ${TM_FILENAME_BASE} the script's name
namespace Surge::LuaSnippets
{
    struct Snippet
    {
        const char* Prefix;
        const char* Description;
        const char* Body;
    };

    std::span<const Snippet> GetAll();
    const Snippet* Find(std::string_view prefix);

    struct Stop
    {
        int Number = 0;  // 1, 2, ... then 0 (the final cursor)
        int Line = 0;    // Relative to the first inserted line
        int Column = 0;  // Code points: on line 0 after the insertion point, on later lines from the line start
        int Length = 0;  // Default text, selected when the stop is reached
        bool Mirror = false; // Takes the text of the first stop with the same number when Tab leaves it
    };

    struct Expansion
    {
        String Text;
        Vector<Stop> Stops; // In text order
    };

    // indent: the whitespace starting the line the prefix is on (continued on every new line), indentUnit: one \t (spaces or a tab)
    Expansion Expand(const Snippet& snippet, std::string_view indent, std::string_view indentUnit, std::string_view fileName);

} // namespace Surge::LuaSnippets
