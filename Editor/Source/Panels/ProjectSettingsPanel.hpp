// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Panels/IPanel.hpp"

namespace Surge
{
    // Project wide settings of the .surgeproj, one page per category (FILE > Project Settings...):
    //  - General: name, version, start scene
    //  - Physics: world, layers, collision matrix. Edits apply to the simulation immediately and are saved once the interaction ends
    //  - Audio: voice limits and one-shot spam guards (buses, ducking and snapshots live in the Audio Mixer panel)
    class ProjectSettingsPanel : public IPanel
    {
    public:
        enum class Page
        {
            GENERAL = 0,
            PHYSICS,
            AUDIO,
            COUNT
        };

        ProjectSettingsPanel() = default;
        virtual ~ProjectSettingsPanel() override = default;

        virtual void Init(void* panelInitArgs) override;
        virtual void OnEvent([[maybe_unused]] Event& e) override {}
        virtual void Render(bool* show) override;
        virtual void Shutdown() override {}

        void Open(Page page); // Shows, focuses and selects the page

        static PanelCode GetStaticCode() { return PanelCode::ProjectSettings; }

    private:
        bool DrawGeneral();
        bool DrawPhysicsWorld();
        bool DrawPhysicsLayers();
        bool DrawCollisionMatrix();
        bool DrawAudio();

    private:
        PanelCode mCode;
        Page mPage = Page::GENERAL;
        bool mFocusRequested = false;
        bool mPendingSave = false;
        bool mPainting = false;
        bool mPaintValue = false; // Collision matrix drag: the state the first clicked cell got, applied to every cell dragged over
    };

} // namespace Surge
