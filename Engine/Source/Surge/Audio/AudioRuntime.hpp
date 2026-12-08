// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Defines.hpp"
#include "Surge/Audio/AudioTypes.hpp"
#include <utility>

namespace Surge
{
    class Asset;

    // Live state of an AudioSourceComponent: its sound in the AudioEngine and what it was built with. A copy starts empty (Play mode
    // copies, duplicates and prefab spawns get their own sound), a move transfers ownership (entt moves components around in its pools).
    // Scene::OnAudioSourceDestroyed releases the sound before the component goes
    struct AudioSourceRuntime
    {
        AudioSourceRuntime() = default;
        AudioSourceRuntime(const AudioSourceRuntime&) {}
        AudioSourceRuntime& operator=(const AudioSourceRuntime&) { return *this; } // Keeps its own sound
        AudioSourceRuntime(AudioSourceRuntime&& other) noexcept { MoveFrom(other); }
        AudioSourceRuntime& operator=(AudioSourceRuntime&& other) noexcept
        {
            if(this != &other)
                MoveFrom(other);
            return *this;
        }
        ~AudioSourceRuntime() { SG_ASSERT(!Sound.IsValid(), "[Audio] A source's sound was never released: Scene::OnAudioSourceDestroyed must run before its component goes"); }

        AudioHandle Sound;
        const Asset* Clip = nullptr; // The clip the sound was built from: a different one (SetAudioClip, the Inspector) rebuilds it
        bool Streaming = false;      // Built streaming/spatialized: toggling either rebuilds the sound
        bool Spatialized = false;
        bool Enabled = false;        // Active as of the last update: turning Active back on replays PlayOnAwake sources
        bool Started = false;        // PlayOnAwake ran (once per sound, not again after a rebuild)
        bool PendingPlay = false;    // Play() before the sound existed, consumed when it's created
        float PendingFade = 0.0f;
        uint16_t AppliedBus = 0xFFFF;
        glm::vec3 AppliedPosition = glm::vec3(0.0f); // Spatialized: the last world position pushed to the engine

    private:
        void MoveFrom(AudioSourceRuntime& other)
        {
            // A fresh runtime moved over a live one (entt replace/patch of the component): the live one keeps its sound
            if(!other.Sound.IsValid() && Sound.IsValid())
                return;
            SG_ASSERT(!Sound.IsValid(), "[Audio] Moving a source runtime over a live one would leak its sound");
            Sound = std::exchange(other.Sound, AudioHandle());
            Clip = other.Clip;
            Streaming = other.Streaming;
            Spatialized = other.Spatialized;
            Enabled = other.Enabled;
            Started = other.Started;
            PendingPlay = other.PendingPlay;
            PendingFade = other.PendingFade;
            AppliedBus = other.AppliedBus;
            AppliedPosition = other.AppliedPosition;
        }
    };

} // namespace Surge
