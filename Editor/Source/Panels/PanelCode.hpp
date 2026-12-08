// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once

namespace Surge
{
    enum class PanelCode
    {
        SceneHierarchy = 0,
        Inspector,
        ContentBrowser,
        MaterialEditor,
        Export,
        UIEditor,
        Console,
        History,
        AssetRegistry,
        Diagnostics,
        ParticleEditor,
        ProjectSettings,
        ScriptEditor,
        AudioMixer
    };

    constexpr const char* PanelCodeToString(PanelCode code)
    {
        switch (code)
        {
            case PanelCode::SceneHierarchy: return "Hierarchy";
            case PanelCode::Inspector: return "Inspector";
            case PanelCode::ContentBrowser: return "Content Browser";
            case PanelCode::MaterialEditor: return "MaterialEditor";
            case PanelCode::Export: return "Export";
            case PanelCode::UIEditor: return "UI Editor";
            case PanelCode::Console: return "Console";
            case PanelCode::History: return "History";
            case PanelCode::AssetRegistry: return "Asset Registry";
            case PanelCode::Diagnostics: return "Diagnostics"; // Every engine system's measurements, render graph visualizer and pass stats
            case PanelCode::ParticleEditor: return "Particle Editor";
            case PanelCode::ProjectSettings: return "Project Settings"; // General, physics (layers, collision matrix), audio limits of the .surgeproj
            case PanelCode::ScriptEditor: return "Script Editor"; // Lua scripts, tabs (imgui.ini docking keys on the name)
            case PanelCode::AudioMixer: return "Audio Mixer"; // Buses, ducking, snapshots of the .surgeproj, meters while shown
        }
        return nullptr;
    }

} // namespace Surge
