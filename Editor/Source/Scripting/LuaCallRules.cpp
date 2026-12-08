// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Scripting/LuaCallRules.hpp"
#include <array>
#include <utility>

namespace Surge
{
    namespace
    {
        using LuaCallRules::Role;

        // Tail: the callee's last names must match (Scene.Load). Method: only its last name, with a receiver (entity.MeshC:SetMesh).
        // Argument -1: any argument
        struct Rule
        {
            const char* TailOwner; // nullptr for Method rules and one-name tails (require)
            const char* Name;
            bool Method;
            int Argument;
            Role Kind;
            AssetType Type;
        };

        constexpr Rule RULES[] = {
            { "Scene", "Load", false, 0, Role::ASSET, AssetType::SCENE },
            { "Scene", "Instantiate", false, 0, Role::ASSET, AssetType::PREFAB },
            { nullptr, "SetMesh", true, 0, Role::ASSET, AssetType::MESH },
            { nullptr, "SetMaterialOverride", true, 1, Role::ASSET, AssetType::MATERIAL },
            { nullptr, "AddScript", true, 0, Role::ASSET, AssetType::SCRIPT },
            { nullptr, "SetScript", true, 0, Role::ASSET, AssetType::SCRIPT },
            { nullptr, "SetAudioClip", true, 0, Role::ASSET, AssetType::AUDIO },
            { "Audio", "PlayOneShot", false, 0, Role::ASSET, AssetType::AUDIO },
            { nullptr, "PlayOneShot", true, 0, Role::ASSET, AssetType::AUDIO }, // AudioSourceC:PlayOneShot(path?)
            { "Audio", "PlayMusic", false, 0, Role::ASSET, AssetType::AUDIO },
            { "Audio", "Preload", false, 0, Role::ASSET, AssetType::AUDIO },
            { nullptr, "SetEffect", true, 0, Role::ASSET, AssetType::PARTICLE_EFFECT },
            { "Particles", "Play", false, 0, Role::ASSET, AssetType::PARTICLE_EFFECT },
            { nullptr, "SetTexture", true, 0, Role::ASSET, AssetType::TEXTURE2D },
            { "UIImage", "new", false, 0, Role::ASSET, AssetType::TEXTURE2D },
            { "UIImageButton", "new", false, 0, Role::ASSET, AssetType::TEXTURE2D },
            { "UIButton", "new", false, 1, Role::ASSET, AssetType::FONT },
            { "UIButton", "new", false, 2, Role::ASSET, AssetType::TEXTURE2D },
            { "UIText", "new", false, 1, Role::ASSET, AssetType::FONT },
            { "UIToggle", "new", false, 1, Role::ASSET, AssetType::FONT },
            { "UITabView", "new", false, 0, Role::ASSET, AssetType::FONT },
            { "UIInputField", "new", false, 0, Role::ASSET, AssetType::FONT },
            { "UIDropdown", "new", false, 0, Role::ASSET, AssetType::FONT },
            { "Property", "Asset", false, 0, Role::ASSET_KIND, AssetType::NONE },
            { "Property", "Asset", false, 1, Role::ASSET_OF_KIND, AssetType::NONE },
            { "Property", "Array", false, 0, Role::ARRAY_ELEMENT, AssetType::NONE },
            { nullptr, "require", false, 0, Role::MODULE, AssetType::NONE },
            { nullptr, "HasScript", true, 0, Role::SCRIPT_NAME, AssetType::NONE },
            { nullptr, "IsScriptActive", true, 0, Role::SCRIPT_NAME, AssetType::NONE },
            { nullptr, "SetScriptActive", true, 0, Role::SCRIPT_NAME, AssetType::NONE },
            { nullptr, "GetScript", true, 0, Role::SCRIPT_NAME, AssetType::NONE },
            { "Scene", "FindEntity", false, 0, Role::ENTITY_NAME, AssetType::NONE },
            { nullptr, "FindEntityByName", true, 0, Role::ENTITY_NAME, AssetType::NONE },
            { nullptr, "FindWidget", true, 0, Role::WIDGET_NAME, AssetType::NONE },
            { "Physics", "GetLayer", false, 0, Role::LAYER, AssetType::NONE },
            { "Physics", "GetLayerMask", false, -1, Role::LAYER, AssetType::NONE },
            { "Audio", "SetBusVolume", false, 0, Role::BUS, AssetType::NONE },
            { "Audio", "GetBusVolume", false, 0, Role::BUS, AssetType::NONE },
            { "Audio", "SetBusMuted", false, 0, Role::BUS, AssetType::NONE },
            { "Audio", "IsBusMuted", false, 0, Role::BUS, AssetType::NONE },
            { "Audio", "PauseBus", false, 0, Role::BUS, AssetType::NONE },
            { "Audio", "IsBusPaused", false, 0, Role::BUS, AssetType::NONE },
            { "Audio", "SetSnapshot", false, 0, Role::SNAPSHOT, AssetType::NONE },
            { "Diagnostics", "SetOverlay", false, 0, Role::OVERLAY_MODE, AssetType::NONE },
        };

        constexpr std::array<const char*, 10> ASSET_KINDS = { "MESH", "TEXTURE2D", "AUDIO", "MATERIAL", "SCRIPT", "FONT", "SCENE", "UI_LAYOUT", "PARTICLE_EFFECT", "PREFAB" };
        constexpr std::array<const char*, 20> ARRAY_ELEMENTS = { "Float", "Int", "Bool", "String", "Vec2", "Vec3", "Vec4", "Color", "Entity", "Asset",
                                                                 "Asset:TEXTURE2D", "Asset:MESH", "Asset:MATERIAL", "Asset:SCENE", "Asset:SCRIPT",
                                                                 "Asset:FONT", "Asset:AUDIO", "Asset:UI_LAYOUT", "Asset:PARTICLE_EFFECT", "Asset:PREFAB" };
        constexpr std::array<const char*, 3> OVERLAY_MODES = { "Off", "Compact", "Detailed" };
    } // namespace

    bool LuaCallRules::Find(const Vector<String>& callee, int argument, Match& outMatch)
    {
        if(callee.empty())
            return false;
        const String& last = callee.back();
        for(const Rule& rule : RULES)
        {
            if(last != rule.Name || (rule.Argument >= 0 && rule.Argument != argument))
                continue;
            if(rule.Method && callee.size() < 2)
                continue; // entity:SetMesh, never a bare SetMesh
            if(rule.TailOwner && (callee.size() < 2 || callee[callee.size() - 2] != rule.TailOwner))
                continue;
            if(!rule.TailOwner && !rule.Method && callee.size() != 1)
                continue; // require(...), not x.require(...)
            outMatch.Kind = rule.Kind;
            outMatch.Type = rule.Type;
            return true;
        }
        return false;
    }

    std::span<const char* const> LuaCallRules::AssetKindNames() { return ASSET_KINDS; }
    std::span<const char* const> LuaCallRules::ArrayElements() { return ARRAY_ELEMENTS; }
    std::span<const char* const> LuaCallRules::OverlayModes() { return OVERLAY_MODES; }

    AssetType LuaCallRules::AssetTypeFromName(std::string_view name)
    {
        constexpr std::array<std::pair<const char*, AssetType>, 10> TYPES = { { { "TEXTURE2D", AssetType::TEXTURE2D }, { "MESH", AssetType::MESH },
                                                                               { "MATERIAL", AssetType::MATERIAL }, { "SCENE", AssetType::SCENE },
                                                                               { "SCRIPT", AssetType::SCRIPT }, { "FONT", AssetType::FONT },
                                                                               { "AUDIO", AssetType::AUDIO }, { "UI_LAYOUT", AssetType::UI_LAYOUT },
                                                                               { "PARTICLE_EFFECT", AssetType::PARTICLE_EFFECT }, { "PREFAB", AssetType::PREFAB } } };
        for(const auto& [typeName, type] : TYPES)
        {
            if(name == typeName)
                return type;
        }
        return AssetType::NONE;
    }

} // namespace Surge
