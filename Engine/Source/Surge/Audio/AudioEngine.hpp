// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Defines.hpp"
#include "Surge/Core/Memory.hpp"
#include "Surge/Core/String.hpp"
#include "Surge/Audio/AudioTypes.hpp"
#include "Surge/Audio/AudioSettings.hpp"
#include <string_view>

namespace Surge
{
    class Audio;
    struct AudioEngineState; // (Rid) miniaudio objects, AudioEngineState.hpp; Included in AudioEngine.cpp only

    struct AudioStats
    {
        Uint Sounds = 0;          // Initialized sounds (sources, one-shots, music, cached one-shots)
        Uint StreamingSounds = 0; // Of those, decoding their clip while playing
        Uint DecodedClips = 0;    // Clips decoded to s16 PCM once and shared by their non-streaming sounds
        uint64_t DecodedBytes = 0;
        Uint Voices = 0;          // Sounds mixing right now
        Uint MaxVoices = 0;       // The project's limit for this platform
        Uint VirtualVoices = 0;   // Playing without a voice (limit, inaudible)
        Uint OneShots = 0;        // Live one-shots
        Uint CachedOneShots = 0;  // Finished one-shot sounds kept for their clip's next shot
        Uint StolenPerSecond = 0; // Voices taken by more important sounds, last second
        Uint DroppedPerSecond = 0; // One-shots refused (no voice, spam guard), last second
        bool MusicPlaying = false;
        const char* Backend = ""; // miniaudio backend ("WASAPI", "AAudio", ...), "" without a device
        Uint SampleRate = 0;
        Uint Channels = 0;
        bool Running = false;     // The device is started (stopped while the app is suspended)
    };

    // One bus as the mixer runs it (Audio Mixer panel, Diagnostics)
    struct AudioBusInfo
    {
        Uint Voices = 0;          // Playing on it or a bus under it
        float Gain = 1.0f;        // Its own gain: volume x snapshot x duck, 0 muted (parents not included)
        float DuckDb = 0.0f;
        float LowPassHz = AudioSettings::MAX_LOW_PASS_HZ;
        uint8_t PauseReasons = 0; // AudioPauseReason bits of the bus itself
        bool Paused = false;      // Itself or a bus above it
    };

    // miniaudio behind a small mixer: every bus is an ma_sound_group (pausing one stops its node, which freezes everything under it for
    // free), sounds live in a pool and are addressed by generational handles, at most MaxVoices of them mix at once (the rest wait as
    // virtual voices). Knows nothing about entities: the scene's audio loop drives the AudioSourceComponents' sounds, Lua the rest.
    // Main thread only
    class AudioEngine
    {
    public:
        void Initialize();
        void Shutdown();

        // Stops/restarts the audio device (app minimized)
        void Suspend();
        void Resume();

        // Project open, Mixer edits: keeps buses by ID (their sounds stay attached), rebuilds only what changed
        void ApplySettings(const AudioSettings& settings);
        const AudioSettings& GetSettings() const;
        // Once per frame (Core::Run, real time): fades, ducking, snapshots, finished/virtual voices, bus gains
        void Update(float deltaTime);
        // Editor Play start/stop: music and one-shots stop, runtime bus volumes/mutes/pauses and the snapshot go back to the settings
        void ResetSession();
        // Scene change: cached one-shot sounds drop their clips (before AssetManager::UnloadUnreferenced)
        void ReleaseIdleSounds();

        void SetListener(const glm::vec3& position, const glm::vec3& forward, const glm::vec3& up);

        // Sounds of AudioSourceComponents. Invalid or stale handles are ignored everywhere
        AudioHandle CreateSound(const Ref<Audio>& clip, const AudioSoundDesc& desc);
        void DestroySound(AudioHandle& sound); // Resets the handle
        void Play(AudioHandle sound, float fadeSeconds = 0.0f); // No-op while playing, resumes a paused sound
        void Stop(AudioHandle sound, float fadeSeconds = 0.0f); // Back to the start once stopped
        void Pause(AudioHandle sound);
        void Resume(AudioHandle sound);
        void FadeTo(AudioHandle sound, float volume, float seconds);
        void Seek(AudioHandle sound, float seconds);
        void SetVolume(AudioHandle sound, float volume); // Cancels a running FadeTo
        void SetPitch(AudioHandle sound, float pitch);
        void SetLooping(AudioHandle sound, bool looping);
        void SetPan(AudioHandle sound, float pan);
        void SetPriority(AudioHandle sound, uint8_t priority);
        void SetBus(AudioHandle sound, uint16_t busID); // Unknown IDs go to SFX
        void SetSpatialRange(AudioHandle sound, float minDistance, float maxDistance, AttenuationModel model);
        void SetPosition(AudioHandle sound, const glm::vec3& position);
        AudioSoundState GetState(AudioHandle sound) const;
        bool IsValid(AudioHandle sound) const;
        float GetTime(AudioHandle sound) const;   // Seconds into the clip
        float GetLength(AudioHandle sound) const; // Seconds, 0 when unknown
        const Audio* GetClip(AudioHandle sound) const;

        // One-shots (Audio.PlayOneShot): pooled sounds without an entity, a finished one is kept for its clip's next shot.
        // Invalid when dropped (no voice for its priority, MaxInstancesPerClip reached by louder shots, RepeatGuardMs)
        AudioHandle PlayOneShot(const Ref<Audio>& clip, const AudioOneShotDesc& desc);
        bool Preload(const Audio& clip); // Decodes now (loading screens), false when the clip can't be decoded

        // Music (Audio.PlayMusic): two streaming decks, the new track fades in while the old one fades out. Survives scene changes
        void PlayMusic(const Ref<Audio>& clip, const AudioMusicDesc& desc, float fadeSeconds);
        void StopMusic(float fadeSeconds);
        const Audio* GetMusicClip() const; // The track playing or fading in, null without one

        // Mixer at runtime: bus = index into GetSettings().Buses
        int FindBus(std::string_view name) const;
        void SetBusVolume(int bus, float volume, float fadeSeconds = 0.0f); // On top of the settings volume, not saved
        float GetBusVolume(int bus) const;
        void SetBusMuted(int bus, bool muted);
        bool IsBusMuted(int bus) const;
        void SetBusPaused(int bus, AudioPauseReason reason, bool paused);
        bool IsBusPaused(int bus) const; // Itself or a bus above it
        void SetGamePaused(bool paused); // Every bus flagged PausesWithGame
        bool IsGamePaused() const;
        bool SetSnapshot(std::string_view name, float seconds); // "Default" = the settings. False for an unknown name
        const String& GetSnapshot() const;
        AudioBusInfo GetBusInfo(int bus) const;

        // Editor
        void SetBusSolo(int bus, bool solo); // Audition: every bus that isn't soloed (or above/under one) is silent
        bool IsBusSolo(int bus) const;
        void SetMeteringEnabled(bool enabled); // Peak taps between the buses and their parents, only while the Mixer shows meters
        float ReadBusPeak(int bus);            // Linear peak since the last read, 0 while metering is off
        void PlayPreview(const Ref<Audio>& clip); // On a bus of its own, outside Master: never paused, no voice taken
        void StopPreview();
        const Audio* GetPreviewClip() const;

        AudioStats GetStats() const;

        // Called by ~Audio once no sound plays the clip: drops its decoded data registration
        void UnregisterClip(Audio& clip);

    private:
        AudioEngineState* mState = nullptr;
    };
}
