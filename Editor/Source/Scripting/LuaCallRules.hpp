// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Asset/Asset.hpp"
#include "Surge/Core/String.hpp"
#include "Surge/Core/Vector.hpp"
#include <span>
#include <string_view>

// Calls whose string arguments name something of the project (Scene.Load("Scenes/Level2.srg"), FindEntity("Player"), require("...")):
// the Script Editor completes those strings from the registry, the open scene, the UI layouts, the physics layers and the audio mixer, and the project
// checks (LuaDiagnostics) verify them. A Lua binding taking an asset path or a script/entity/widget/layer name needs a rule here
namespace Surge::LuaCallRules
{
    enum class Role
    {
        ASSET,          // An asset of Type
        ASSET_KIND,     // Property.Asset's first argument: "MESH", "TEXTURE2D", ...
        ASSET_OF_KIND,  // Property.Asset's path: the kind is the first argument
        ARRAY_ELEMENT,  // Property.Array's element type
        MODULE,         // require(): "Scripts.Game.State"
        SCRIPT_NAME,    // A script's file name without extension (HasScript, GetScript)
        ENTITY_NAME,
        WIDGET_NAME,
        LAYER,          // A physics layer name
        BUS,            // An audio mixer bus name (Audio Mixer panel)
        SNAPSHOT,       // An audio mixer snapshot name, "Default" included
        OVERLAY_MODE
    };

    struct Match
    {
        Role Kind = Role::ASSET;
        AssetType Type = AssetType::NONE; // ASSET
    };

    // callee: the names before '(' ("Scene", "Load" / "entity", "MeshC", "SetMesh"), argument: 0 based
    bool Find(const Vector<String>& callee, int argument, Match& outMatch);

    std::span<const char* const> AssetKindNames();  // Property.Asset kinds
    std::span<const char* const> ArrayElements();   // Property.Array element types
    std::span<const char* const> OverlayModes();    // Diagnostics.SetOverlay
    AssetType AssetTypeFromName(std::string_view name); // "TEXTURE2D" -> AssetType::TEXTURE2D, NONE when unknown

} // namespace Surge::LuaCallRules
