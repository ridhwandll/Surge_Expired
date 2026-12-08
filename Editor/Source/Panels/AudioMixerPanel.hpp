// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Panels/IPanel.hpp"
#include "Surge/Audio/AudioSettings.hpp"
#include <array>

namespace Surge
{
    // The project's mixer (AudioSettings in the .surgeproj): one channel strip per bus (dB fader, peak meter, MUTE/SOLO, low-pass, parent,
    // pauses with the game), the ducking rules and the snapshots. Edits apply to the AudioEngine live and are saved once the interaction
    // ends; SOLO is an audition aid, never saved. Meters run only while the panel is on screen (the engine taps the buses then)
    class AudioMixerPanel : public IPanel
    {
    public:
        AudioMixerPanel() = default;
        virtual ~AudioMixerPanel() override = default;

        virtual void Init(void* panelInitArgs) override;
        virtual void OnEvent([[maybe_unused]] Event& e) override {}
        virtual void Render(bool* show) override;
        virtual void Shutdown() override;

        void Open(); // Shows and focuses it (Project Settings > Audio)

        static PanelCode GetStaticCode() { return PanelCode::AudioMixer; }

    private:
        bool DrawStrips(AudioSettings& settings, bool& structureChanged);
        bool DrawStrip(AudioSettings& settings, size_t index, bool& structureChanged);
        bool DrawDucking(AudioSettings& settings);
        bool DrawSnapshots(AudioSettings& settings);
        void SetMetering(bool enabled);

    private:
        PanelCode mCode;
        bool mFocusRequested = false;
        bool mPendingSave = false;
        bool mMetering = false;
        std::array<float, AudioSettings::MAX_BUSES> mMeterDb {}; // Displayed peak per strip, falls back at a fixed rate
        float mStripsHeight = 0.0f; // Tallest strip last frame: the strips area fits it exactly
        int mRenameBus = -1;
        String mRenameText;
    };

} // namespace Surge
