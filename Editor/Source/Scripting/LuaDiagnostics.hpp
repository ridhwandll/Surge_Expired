// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Scripting/LuaSymbols.hpp"
#include "Surge/Asset/Asset.hpp"
#include "Surge/Core/Path.hpp"
#include "Surge/Core/String.hpp"
#include "Surge/Core/Vector.hpp"
#include <functional>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

// Checks of one Lua script, no UI: mistakes that fail silently at runtime, often only on Android.
//   - Project checks: string arguments the LuaCallRules know (asset paths, require modules, script names, physics layers, Property kinds,
//     overlay modes) against the project, misspelled engine callbacks (function OnUpdte), file system calls exported games don't have
//   - Code checks (with a CodeContext): undefined globals, unknown members of Surge types (entity.TransformC.Positon, Key.SPACEE),
//     too many arguments to a Surge function
// Most project checks come with a fix (Alt+Shift+Q in the Script Editor) that replaces the flagged text
namespace Surge::LuaDiagnostics
{
    enum class Severity
    {
        WARNING,
        INFO
    };

    struct Diagnostic
    {
        int Line = 0;      // 0 based
        int Column = 0;    // Code points, like TextEditor::DocPos::index
        int EndColumn = 0; // Exclusive, same line
        Severity Level = Severity::WARNING;
        String Message;
        String FixTitle; // "Use 'Scenes/Level2.srg'", empty: no fix
        String FixText;  // Replaces [Column, EndColumn)
    };

    // What the project checks know about the project (the registry, the physics and audio settings). Fill Assets/Layers/Buses/Snapshots/AssetsDirectory, then
    // Build() once: every check reads the lookups it makes, nothing is rebuilt per script
    struct Project
    {
        struct Asset
        {
            String Path; // Relative to the Assets folder, as scripts write it
            AssetType Type = AssetType::NONE;
        };
        Vector<Asset> Assets;
        Vector<String> Layers;    // Named physics layers (unnamed slots are skipped)
        Vector<String> Buses;     // Audio mixer buses
        Vector<String> Snapshots; // Audio snapshots, "Default" included
        Path AssetsDirectory;  // Files there that aren't registered yet get a hint instead of a warning

        // Indices into Assets
        std::unordered_map<String, size_t> ByPath;
        std::unordered_map<String, size_t> ByLowerPath;
        std::unordered_map<String, size_t> Modules;                 // Lower case path of every script
        std::unordered_map<String, Vector<size_t>> ByLowerFileName; // "hero.png" -> every asset with that file name (moved assets)
        std::unordered_set<String> ScriptStems;                     // "Player" for Scripts/Player.lua

        void Build();
    };

    // What the code checks need beyond the source. Without Symbols they are skipped (the project checks always run)
    struct CodeContext
    {
        const Vector<LuaSymbols::Symbol>* Symbols = nullptr;        // LuaSymbols::Parse(source)
        const std::unordered_set<String>* RuntimeGlobals = nullptr; // The engine's _G (+ what any script writes into _G): never undefined
        std::function<const Vector<LuaSymbols::Symbol>*(const String& module)> ModuleSymbols; // A required script's definitions
    };

    Vector<Diagnostic> Check(std::string_view source, const Project& project, const CodeContext& code = {});

} // namespace Surge::LuaDiagnostics
