// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include <glm/ext/vector_float3.hpp>
#include <cstdint>

// Plain data shared by the AudioEngine, the components and the bindings. miniaudio stays out of this header
namespace Surge
{
    // A sound of the AudioEngine's pool: the slot index + the generation it had when handed out. A handle whose sound was
    // released (and the slot reused) no longer resolves, so components and Lua can keep stale handles safely
    struct AudioHandle
    {
        static constexpr uint32_t INVALID_INDEX = 0xFFFFFFFFu;

        uint32_t Index = INVALID_INDEX;
        uint32_t Generation = 0;

        bool IsValid() const { return Index != INVALID_INDEX; }
        void Reset() { Index = INVALID_INDEX; Generation = 0; }
        bool operator==(const AudioHandle&) const = default;

        // Lua carries one-shot handles as one integer
        uint64_t Pack() const { return (static_cast<uint64_t>(Generation) << 32) | Index; }
        static AudioHandle Unpack(uint64_t packed) { return AudioHandle { static_cast<uint32_t>(packed & 0xFFFFFFFFu), static_cast<uint32_t>(packed >> 32) }; }
    };

    enum class AttenuationModel : uint8_t
    {
        NONE = 0,
        INVERSE_DISTANCE = 1,
        LINEAR_DISTANCE = 2,
        EXPONENTIAL_DISTANCE = 3
    };

    // What a sound is doing, as the component/Lua see it
    enum class AudioSoundState : uint8_t
    {
        STOPPED = 0, // Never started, stopped, or reached its end
        PLAYING,     // Holds a voice and mixes (also while its bus is paused: it resumes exactly where it froze)
        VIRTUAL,     // Lost its voice (limit, inaudible): its playhead keeps moving, it resumes once it gets a voice back
        PAUSED       // Pause() on the sound itself
    };

    // Why a bus is paused. Reasons are independent: the bus resumes once none is left
    enum class AudioPauseReason : uint8_t
    {
        SCRIPT = 1 << 0, // Audio.PauseBus
        GAME = 1 << 1,   // Audio.SetPaused, buses flagged PausesWithGame
        EDITOR = 1 << 2  // The Editor's Play pause (Master)
    };

    // How a sound of an AudioSourceComponent is built and mixed
    struct AudioSoundDesc
    {
        uint16_t Bus = 2; // AudioSettings::SFX
        uint8_t Priority = 128;
        bool Streaming = false;
        bool Spatialized = false;
        bool Looping = false;
        float Volume = 1.0f;
        float Pitch = 1.0f;
        float Pan = 0.0f; // 2D only: -1 left, 1 right
        float MinDistance = 1.0f;
        float MaxDistance = 100.0f;
        AttenuationModel Attenuation = AttenuationModel::INVERSE_DISTANCE;
        glm::vec3 Position = glm::vec3(0.0f);
    };

    // Audio.PlayOneShot / AudioSourceC:PlayOneShot
    struct AudioOneShotDesc
    {
        uint16_t Bus = 2; // AudioSettings::SFX
        uint8_t Priority = 128;
        bool Spatialized = false; // A position was given
        float Volume = 1.0f;
        float Pitch = 1.0f;
        float VolumeVariance = 0.0f; // Random +-fraction of Volume per shot
        float PitchVariance = 0.0f;  // Random +-fraction of Pitch per shot
        float MinDistance = 1.0f;
        float MaxDistance = 100.0f;
        AttenuationModel Attenuation = AttenuationModel::INVERSE_DISTANCE;
        glm::vec3 Position = glm::vec3(0.0f);
    };

    // Audio.PlayMusic
    struct AudioMusicDesc
    {
        uint16_t Bus = 1; // AudioSettings::MUSIC
        float Volume = 1.0f;
        bool Loop = true;
        float StartTime = 0.0f; // Seconds into the track
    };

} // namespace Surge
