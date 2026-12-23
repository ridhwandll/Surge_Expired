// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Defines.hpp"
#include "Surge/Core/String.hpp"
#include <functional>

namespace Surge
{
    // Something open in the Editor with unsaved changes: the scene (or Prefab Mode's prefab), a script, the open material, particle effect or
    // UI layout. The "save first?" question and the recovery copies both work on Editor::CollectUnsaved's list of them
    struct UnsavedDocument
    {
        const char* Kind = "";                 // "Scene", "Script", ...
        String RelativePath;                   // Its source file, relative to the Assets folder
        uint64_t Revision = 0;                 // Another value after every change. 0: not tracked, the recovery copy is always written again
        std::function<bool()> Save;            // Like its own Ctrl+S, false when it failed
        std::function<String()> GetSourceText; // What Save would write into the source file, empty when there is nothing to write
    };

} // namespace Surge
