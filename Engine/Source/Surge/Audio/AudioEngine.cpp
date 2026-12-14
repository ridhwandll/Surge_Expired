// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Surge/Audio/AudioEngine.hpp"
#include "Surge/Audio/Audio.hpp"
#include "Surge/Core/Scope.hpp"
#include "Surge/Core/Profiler.hpp"
#include "AudioEngineState.hpp"

#include <array>
#include <atomic>
#include <cmath>
#include <format>
#include <utility>

namespace Surge
{
    void AudioEngine::Initialize()
    {
        mState = new AudioEngineState();

        // Our own resource manager without miniaudio's job thread: clips are registered from memory and every load is synchronous on the main thread, so the one the engine would create only keeps an idle thread around
        ma_resource_manager_config resourceConfig = ma_resource_manager_config_init();
        resourceConfig.jobThreadCount = 0;
        resourceConfig.flags |= MA_RESOURCE_MANAGER_FLAG_NO_THREADING;
        ma_result result = ma_resource_manager_init(&resourceConfig, &mState->ResourceManager);
        mState->ResourceManagerReady = result == MA_SUCCESS;
        if(!mState->ResourceManagerReady)
        {
            Log<Severity::Error>("[AudioEngine] Failed to initialize miniaudio's resource manager! ({})", static_cast<int>(result));
            return;
        }

        ma_engine_config config = ma_engine_config_init();
        config.pResourceManager = &mState->ResourceManager;
        result = ma_engine_init(&config, &mState->Engine);
        mState->Ready = result == MA_SUCCESS;
        if(!mState->Ready)
        {
            Log<Severity::Error>("[AudioEngine] Failed to initialize miniaudio! ({})", static_cast<int>(result));
            return;
        }
        mState->SampleRate = ma_engine_get_sample_rate(&mState->Engine);
        mState->Channels = ma_engine_get_channels(&mState->Engine);
        mState->Slots.reserve(128);
        mState->FreeSlots.reserve(128);
        mState->Scratch.reserve(128);

        // The preview bus skips Master: the Editor's Play pause and the mixer never touch it
        if(mState->InitBusNodes(mState->PreviewBus))
        {
            ma_node_attach_output_bus(&mState->PreviewBus.Group, 0, ma_engine_get_endpoint(&mState->Engine), 0);
            mState->PreviewBusReady = true;
        }
        ApplySettings(AudioSettings());
    }

    String AudioEngine::GetInitSummary() const
    {
        if(!mState || !mState->Ready)
            return "no audio device, sounds are silent";
        return std::format("miniaudio {}, {} Hz, {} channels", MA_VERSION_STRING, mState->SampleRate, mState->Channels);
    }

    void AudioEngine::Shutdown()
    {
        if(!mState)
            return;
        if(mState->Ready)
        {
            for(uint32_t i = 0; i < mState->Slots.size(); i++)
                mState->DestroySlot(i);
            for(Bus& bus : mState->Buses)
                mState->UninitBusNodes(*bus.Nodes);
            mState->Buses.clear();
            if(mState->PreviewBusReady)
                mState->UninitBusNodes(mState->PreviewBus);
            ma_engine_uninit(&mState->Engine);
        }
        if(mState->ResourceManagerReady)
            ma_resource_manager_uninit(&mState->ResourceManager); // After the engine: its sounds read from it
        delete mState;
        mState = nullptr;
    }

    void AudioEngine::Suspend()
    {
        if(mState && mState->Ready && ma_engine_stop(&mState->Engine) != MA_SUCCESS)
            Log<Severity::Warn>("[AudioEngine] Failed to suspend the audio device");
    }

    void AudioEngine::Resume()
    {
        if(mState && mState->Ready && ma_engine_start(&mState->Engine) != MA_SUCCESS)
            Log<Severity::Warn>("[AudioEngine] Failed to resume the audio device");
    }

    void AudioEngine::ApplySettings(const AudioSettings& settings)
    {
        if(!mState || !mState->Ready)
            return;
        AudioEngineState& state = *mState;

        AudioSettings previous = std::move(state.Settings);
        state.Settings = settings;
        state.Settings.Sanitize();

        // Buses are matched by ID: a kept bus keeps its nodes (its sounds stay attached), runtime volume, pause and solo
        Vector<Bus> old = std::move(state.Buses);
        state.Buses.clear();
        state.Buses.reserve(state.Settings.Buses.size());
        bool droppedBus = false;
        for(size_t i = 0; i < state.Settings.Buses.size(); i++)
        {
            const AudioBusSettings& busSettings = state.Settings.Buses[i];
            auto it = std::find_if(old.begin(), old.end(), [&busSettings](const Bus& bus) { return bus.Nodes && bus.ID == busSettings.ID; });
            if(it != old.end())
            {
                Bus& bus = state.Buses.emplace_back(std::move(*it));
                const int before = previous.FindBusByID(busSettings.ID);
                if(before < 0 || previous.Buses[static_cast<size_t>(before)].Muted != busSettings.Muted)
                    bus.Muted = busSettings.Muted; // A Mixer edit wins over Lua's runtime mute
                continue;
            }

            Bus bus;
            bus.Nodes = CreateScope<BusNodes>();
            if(!state.InitBusNodes(*bus.Nodes))
            {
                // Buses and Settings.Buses must stay index aligned: a custom bus that can't be built leaves the settings too
                Log<Severity::Error>("[AudioEngine] Failed to create bus '{}'", busSettings.Name);
                SG_ASSERT(!AudioSettings::IsBuiltin(busSettings.ID), "[Audio] A built-in bus failed to initialize");
                state.Settings.Buses.erase(state.Settings.Buses.begin() + static_cast<std::ptrdiff_t>(i--));
                droppedBus = true;
                continue;
            }
            bus.ID = busSettings.ID;
            bus.Muted = busSettings.Muted;
            bus.SnapFromVolume = bus.SnapToVolume = busSettings.Volume;
            bus.SnapFromLowPass = bus.SnapToLowPass = busSettings.LowPassHz;
            state.Buses.push_back(std::move(bus));
        }
        if(droppedBus)
            state.Settings.Sanitize(); // Children of the dropped bus go to Master, its rules and snapshot entries go (no new bus is added)
        const AudioSettings& next = state.Settings;
        SG_ASSERT(state.Buses.size() == next.Buses.size(), "[Audio] Buses and Settings.Buses are index aligned");

        // Sounds on a deleted bus move to SFX, then the bus goes
        for(Bus& removed : old)
        {
            if(!removed.Nodes)
                continue;
            const int sfx = state.BusIndexOf(AudioSettings::SFX);
            for(Slot& slot : state.Slots)
            {
                if(slot.Initialized && slot.Bus == removed.ID)
                {
                    ma_node_attach_output_bus(&slot.Data->Sound, 0, state.BusInput(sfx), 0);
                    slot.Bus = AudioSettings::SFX;
                }
            }
            state.UninitBusNodes(*removed.Nodes);
        }

        for(size_t i = 0; i < state.Buses.size(); i++)
        {
            Bus& bus = state.Buses[i];
            bus.Parent = bus.ID == AudioSettings::MASTER ? -1 : state.BusIndexOf(next.Buses[i].Parent);
        }
        for(Bus& bus : state.Buses)
            state.Wire(bus, bus.Nodes->LowPassWired);
        for(Slot& slot : state.Slots)
        {
            if(slot.Initialized)
                slot.BusIndex = static_cast<int8_t>(state.BusIndexOf(slot.Bus));
        }

        // A snapshot that no longer exists falls back to Default; the targets follow the new values (live Mixer edits apply now)
        if(state.SnapshotIndex >= 0)
        {
            state.SnapshotIndex = next.FindSnapshot(state.SnapshotName);
            if(state.SnapshotIndex < 0)
                state.SnapshotName = AudioSettings::DEFAULT_SNAPSHOT;
        }
        const bool blending = state.SnapshotT() < 1.0f;
        for(size_t i = 0; i < state.Buses.size(); i++)
        {
            Bus& bus = state.Buses[i];
            state.SnapshotTarget(i, bus.SnapToVolume, bus.SnapToLowPass);
            if(!blending)
            {
                bus.SnapFromVolume = bus.SnapToVolume;
                bus.SnapFromLowPass = bus.SnapToLowPass;
            }
        }
        if(next.DuckRules.size() != previous.DuckRules.size())
            state.DuckRuleDb.fill(0.0f);
        state.ApplyGamePause();
        state.RecomputeSolo();
        state.UpdateBuses(0.0f);
    }

    const AudioSettings& AudioEngine::GetSettings() const
    {
        static const AudioSettings sDefault;
        return mState ? mState->Settings : sDefault;
    }

    void AudioEngine::Update(float deltaTime)
    {
        if(!mState || !mState->Ready)
            return;
        SURGE_PROFILE_FUNC("AudioEngine::Update");
        AudioEngineState& state = *mState;
        deltaTime = std::clamp(deltaTime, 0.0f, MAX_DELTA);
        state.Time += deltaTime;

        if(state.SnapshotDuration > 0.0f)
            state.SnapshotElapsed += deltaTime;

        // Slots first (finished sounds, virtual playheads, voices per bus), then ducking from those voices, bus gains, voice limit
        state.UpdateSlots(deltaTime);
        state.UpdateDucking(deltaTime);
        state.UpdateBuses(deltaTime);
        state.UpdateVoices();

        state.SecondTimer += deltaTime;
        if(state.SecondTimer >= 1.0f)
        {
            state.SecondTimer = std::fmod(state.SecondTimer, 1.0f);
            state.StolenPerSecond = std::exchange(state.Stolen, 0u);
            state.DroppedPerSecond = std::exchange(state.Dropped, 0u);
        }
    }

    void AudioEngine::ResetSession()
    {
        if(!mState || !mState->Ready)
            return;
        AudioEngineState& state = *mState;
        for(uint32_t& music : state.MusicSlots)
            state.ReleaseStream(music, 0.0f);
        // One-shots stop and the cached ones go too: edit mode must not keep the session's clips (and their decoded PCM) loaded
        for(uint32_t i = 0; i < state.Slots.size(); i++)
        {
            const SlotKind kind = state.Slots[i].Kind;
            if(kind == SlotKind::ONESHOT || kind == SlotKind::IDLE)
                state.DestroySlot(i);
        }

        state.GamePaused = false;
        for(size_t i = 0; i < state.Buses.size(); i++)
        {
            Bus& bus = state.Buses[i];
            bus.RuntimeVolume = bus.RuntimeFrom = bus.RuntimeTarget = 1.0f;
            bus.RuntimeDuration = 0.0f;
            bus.Muted = state.Settings.Buses[i].Muted;
            state.SetPauseReason(bus, AudioPauseReason::SCRIPT, false);
            state.SetPauseReason(bus, AudioPauseReason::GAME, false);
        }
        state.DuckRuleDb.fill(0.0f);
        state.BeginSnapshot(-1, 0.0f);
        state.UpdateBuses(0.0f);
    }

    void AudioEngine::ReleaseIdleSounds()
    {
        if(!mState)
            return;
        for(uint32_t i = 0; i < mState->Slots.size(); i++)
        {
            if(mState->Slots[i].Kind == SlotKind::IDLE)
                mState->DestroySlot(i);
        }
    }

    void AudioEngine::SetListener(const glm::vec3& position, const glm::vec3& forward, const glm::vec3& up)
    {
        if(!mState || !mState->Ready)
            return;
        mState->ListenerPosition = position;
        ma_engine_listener_set_position(&mState->Engine, 0, position.x, position.y, position.z);
        ma_engine_listener_set_direction(&mState->Engine, 0, forward.x, forward.y, forward.z);
        ma_engine_listener_set_world_up(&mState->Engine, 0, up.x, up.y, up.z);
    }

    // ---- Sounds ----------------------------------------------------------------------------------------------------------------
    AudioHandle AudioEngine::CreateSound(const Ref<Audio>& clip, const AudioSoundDesc& desc)
    {
        if(!mState || !mState->Ready || !clip || clip->GetEncodedData().empty())
            return {};
        AudioEngineState& state = *mState;

        const uint32_t index = state.AllocateSlot();
        Slot& slot = state.Slots[index];
        if(!state.InitSound(slot, clip, desc.Streaming, desc.Spatialized, desc.Looping, state.BusIndexOf(desc.Bus)))
        {
            state.FreeSlots.push_back(index);
            return {};
        }
        slot.Kind = SlotKind::SOURCE;
        slot.Priority = desc.Priority;
        slot.Volume = std::clamp(desc.Volume, 0.0f, 2.0f);
        slot.Pitch = std::clamp(desc.Pitch, 0.1f, 3.0f);
        slot.Pan = std::clamp(desc.Pan, -1.0f, 1.0f);
        slot.MinDistance = desc.MinDistance;
        slot.MaxDistance = desc.MaxDistance;
        slot.Attenuation = desc.Attenuation;
        slot.Position = desc.Position;

        ma_sound* sound = &slot.Data->Sound;
        ma_sound_set_volume(sound, slot.Volume);
        ma_sound_set_pitch(sound, slot.Pitch);
        ma_sound_set_pan(sound, slot.Pan);
        if(desc.Spatialized)
        {
            ma_sound_set_attenuation_model(sound, static_cast<ma_attenuation_model>(desc.Attenuation));
            ma_sound_set_min_distance(sound, desc.MinDistance);
            ma_sound_set_max_distance(sound, desc.MaxDistance);
            ma_sound_set_position(sound, desc.Position.x, desc.Position.y, desc.Position.z);
        }
        slot.Audibility = state.ComputeAudibility(slot);
        return AudioHandle { index, slot.Generation };
    }

    void AudioEngine::DestroySound(AudioHandle& sound)
    {
        if(mState && mState->Resolve(sound))
            mState->DestroySlot(sound.Index);
        sound.Reset();
    }

    void AudioEngine::Play(AudioHandle sound, float fadeSeconds)
    {
        Slot* slot = mState ? mState->Resolve(sound) : nullptr;
        if(!slot || slot->Kind != SlotKind::SOURCE)
            return;
        if(slot->State == AudioSoundState::VIRTUAL || (slot->State == AudioSoundState::PLAYING && !slot->Releasing))
            return;

        if(slot->State == AudioSoundState::STOPPED)
        {
            // Play after a Stop(fade) restarts, it doesn't continue the fading sound
            if(slot->Releasing)
                mState->StopSource(*slot, 0.0f);
            slot->VirtualTime = 0.0f;
            slot->NeedsSeek = false;
        }
        slot->Audibility = mState->ComputeAudibility(*slot);
        if(!mState->AcquireVoice(slot->Priority, slot->Audibility))
        {
            // No voice for it now: it plays virtually and takes one once free
            if(!slot->NeedsSeek)
            {
                float cursor = 0.0f;
                ma_sound_get_cursor_in_seconds(&slot->Data->Sound, &cursor);
                slot->VirtualTime = ma_sound_at_end(&slot->Data->Sound) ? 0.0f : cursor;
                slot->NeedsSeek = true;
            }
            slot->State = AudioSoundState::VIRTUAL;
            return;
        }
        mState->StartVoice(*slot, static_cast<ma_uint64>(std::max(fadeSeconds, 0.0f) * 1000.0f));
    }

    void AudioEngine::Stop(AudioHandle sound, float fadeSeconds)
    {
        Slot* slot = mState ? mState->Resolve(sound) : nullptr;
        if(!slot)
            return;
        if(slot->Kind == SlotKind::ONESHOT)
        {
            mState->EndOneShot(*slot, static_cast<ma_uint64>(std::max(fadeSeconds, 0.0f) * 1000.0f));
            return;
        }
        if(slot->Kind == SlotKind::SOURCE && (slot->State != AudioSoundState::STOPPED || slot->Releasing))
            mState->StopSource(*slot, fadeSeconds);
    }

    void AudioEngine::Pause(AudioHandle sound)
    {
        Slot* slot = mState ? mState->Resolve(sound) : nullptr;
        if(!slot || slot->Kind != SlotKind::SOURCE)
            return;
        if(slot->State == AudioSoundState::PLAYING && !slot->Releasing)
            ma_sound_stop(&slot->Data->Sound); // The playhead stays
        else if(slot->State != AudioSoundState::VIRTUAL)
            return;
        slot->State = AudioSoundState::PAUSED;
        mState->RefreshVoice(*slot);
    }

    void AudioEngine::Resume(AudioHandle sound)
    {
        Slot* slot = mState ? mState->Resolve(sound) : nullptr;
        if(!slot || slot->Kind != SlotKind::SOURCE || slot->State != AudioSoundState::PAUSED)
            return;
        slot->Audibility = mState->ComputeAudibility(*slot);
        if(!mState->AcquireVoice(slot->Priority, slot->Audibility))
        {
            if(!slot->NeedsSeek)
            {
                float cursor = 0.0f;
                ma_sound_get_cursor_in_seconds(&slot->Data->Sound, &cursor);
                slot->VirtualTime = cursor;
                slot->NeedsSeek = true;
            }
            slot->State = AudioSoundState::VIRTUAL;
            return;
        }
        mState->StartVoice(*slot, 0);
    }

    void AudioEngine::FadeTo(AudioHandle sound, float volume, float seconds)
    {
        Slot* slot = mState ? mState->Resolve(sound) : nullptr;
        if(!slot)
            return;
        volume = std::clamp(volume, 0.0f, 2.0f);
        if(seconds <= 0.0f)
        {
            slot->FadeDuration = 0.0f;
            slot->Volume = volume;
            mState->ApplyVolume(*slot);
            return;
        }
        slot->FadeFrom = slot->Volume;
        slot->FadeTarget = volume;
        slot->FadeElapsed = 0.0f;
        slot->FadeDuration = seconds;
    }

    void AudioEngine::Seek(AudioHandle sound, float seconds)
    {
        Slot* slot = mState ? mState->Resolve(sound) : nullptr;
        if(!slot)
            return;
        seconds = std::max(seconds, 0.0f);
        if(slot->State == AudioSoundState::VIRTUAL || slot->NeedsSeek)
        {
            slot->VirtualTime = seconds;
            slot->NeedsSeek = true;
            return;
        }
        ma_sound_seek_to_second(&slot->Data->Sound, seconds);
    }

    void AudioEngine::SetVolume(AudioHandle sound, float volume)
    {
        Slot* slot = mState ? mState->Resolve(sound) : nullptr;
        if(!slot)
            return;
        volume = std::clamp(volume, 0.0f, 2.0f);
        // The scene pushes the component's Volume every frame: the value a FadeTo heads for must not cancel it
        if(slot->FadeDuration > 0.0f ? volume == slot->FadeTarget : volume == slot->Volume)
            return;
        slot->FadeDuration = 0.0f;
        slot->Volume = volume;
        mState->ApplyVolume(*slot);
    }

    void AudioEngine::SetPitch(AudioHandle sound, float pitch)
    {
        Slot* slot = mState ? mState->Resolve(sound) : nullptr;
        pitch = std::clamp(pitch, 0.1f, 3.0f);
        if(slot && slot->Pitch != pitch)
        {
            slot->Pitch = pitch;
            ma_sound_set_pitch(&slot->Data->Sound, pitch);
        }
    }

    void AudioEngine::SetLooping(AudioHandle sound, bool looping)
    {
        Slot* slot = mState ? mState->Resolve(sound) : nullptr;
        if(slot && slot->Looping != looping)
        {
            slot->Looping = looping;
            ma_sound_set_looping(&slot->Data->Sound, looping);
        }
    }

    void AudioEngine::SetPan(AudioHandle sound, float pan)
    {
        Slot* slot = mState ? mState->Resolve(sound) : nullptr;
        pan = std::clamp(pan, -1.0f, 1.0f);
        if(slot && slot->Pan != pan)
        {
            slot->Pan = pan;
            ma_sound_set_pan(&slot->Data->Sound, pan);
        }
    }

    void AudioEngine::SetPriority(AudioHandle sound, uint8_t priority)
    {
        if(Slot* slot = mState ? mState->Resolve(sound) : nullptr)
            slot->Priority = priority;
    }

    void AudioEngine::SetBus(AudioHandle sound, uint16_t busID)
    {
        Slot* slot = mState ? mState->Resolve(sound) : nullptr;
        if(!slot)
            return;
        const int index = mState->BusIndexOf(busID);
        if(index == slot->BusIndex)
            return;
        ma_node_attach_output_bus(&slot->Data->Sound, 0, mState->BusInput(index), 0);
        slot->BusIndex = static_cast<int8_t>(index);
        slot->Bus = mState->Buses[static_cast<size_t>(index)].ID;
    }

    void AudioEngine::SetSpatialRange(AudioHandle sound, float minDistance, float maxDistance, AttenuationModel model)
    {
        Slot* slot = mState ? mState->Resolve(sound) : nullptr;
        if(!slot || (slot->MinDistance == minDistance && slot->MaxDistance == maxDistance && slot->Attenuation == model))
            return;
        slot->MinDistance = minDistance;
        slot->MaxDistance = maxDistance;
        slot->Attenuation = model;
        ma_sound* ma = &slot->Data->Sound;
        ma_sound_set_attenuation_model(ma, static_cast<ma_attenuation_model>(model));
        ma_sound_set_min_distance(ma, minDistance);
        ma_sound_set_max_distance(ma, maxDistance);
    }

    void AudioEngine::SetPosition(AudioHandle sound, const glm::vec3& position)
    {
        Slot* slot = mState ? mState->Resolve(sound) : nullptr;
        if(!slot || slot->Position == position)
            return;
        slot->Position = position;
        ma_sound_set_position(&slot->Data->Sound, position.x, position.y, position.z);
    }

    AudioSoundState AudioEngine::GetState(AudioHandle sound) const
    {
        const Slot* slot = mState ? mState->Resolve(sound) : nullptr;
        return slot ? slot->State : AudioSoundState::STOPPED;
    }

    bool AudioEngine::IsValid(AudioHandle sound) const { return mState && mState->Resolve(sound); }

    float AudioEngine::GetCursor(AudioHandle sound) const
    {
        const Slot* slot = mState ? mState->Resolve(sound) : nullptr;
        if(!slot)
            return 0.0f;
        if(slot->NeedsSeek)
            return slot->Looping && slot->Length > 0.0f ? std::fmod(slot->VirtualTime, slot->Length) : slot->VirtualTime;
        float cursor = 0.0f;
        ma_sound_get_cursor_in_seconds(&slot->Data->Sound, &cursor);
        return cursor;
    }

    float AudioEngine::GetLength(AudioHandle sound) const
    {
        const Slot* slot = mState ? mState->Resolve(sound) : nullptr;
        return slot ? slot->Length : 0.0f;
    }

    const Audio* AudioEngine::GetClip(AudioHandle sound) const
    {
        const Slot* slot = mState ? mState->Resolve(sound) : nullptr;
        return slot ? slot->Clip.Raw() : nullptr;
    }

    // ---- One-shots -------------------------------------------------------------------------------------------------------------
    AudioHandle AudioEngine::PlayOneShot(const Ref<Audio>& clip, const AudioOneShotDesc& desc)
    {
        if(!mState || !mState->Ready || !clip || clip->GetEncodedData().empty())
            return {};
        AudioEngineState& state = *mState;
        const Audio& audio = *clip;

        // Spam guard: a burst of the same clip in one frame (or a few ms) is one sound
        if(state.Settings.RepeatGuardMs > 0.0f && (state.Time - audio.mLastOneShotTime) * 1000.0 < state.Settings.RepeatGuardMs)
        {
            state.Dropped++;
            return {};
        }

        const int busIndex = state.BusIndexOf(desc.Bus);
        Slot probe; // Audibility of the shot before it has a slot
        probe.Volume = std::clamp(desc.Volume * (1.0f + desc.VolumeVariance * state.RandomSigned()), 0.0f, 2.0f);
        probe.Pitch = std::clamp(desc.Pitch * (1.0f + desc.PitchVariance * state.RandomSigned()), 0.1f, 3.0f);
        probe.Spatialized = desc.Spatialized;
        probe.MinDistance = desc.MinDistance;
        probe.MaxDistance = desc.MaxDistance;
        probe.Attenuation = desc.Attenuation;
        probe.Position = desc.Position;
        probe.BusIndex = static_cast<int8_t>(busIndex);
        const float audibility = state.ComputeAudibility(probe);

        // Too many instances of this clip: the oldest one makes room
        if(audio.mOneShotInstances >= static_cast<uint16_t>(state.Settings.MaxInstancesPerClip))
        {
            Slot* oldest = nullptr;
            for(Slot& slot : state.Slots)
                if(slot.Kind == SlotKind::ONESHOT && slot.HoldsVoice && slot.Clip.Raw() == &audio && (!oldest || slot.StartOrder < oldest->StartOrder))
                    oldest = &slot;
            if(oldest)
                state.EndOneShot(*oldest, STEAL_FADE_MS);
        }
        if(!state.AcquireVoice(desc.Priority, audibility))
        {
            state.Dropped++;
            return {};
        }

        // A finished sound of this clip is reused as is: no allocation, no decoder (the clip heads its list of them: no search)
        uint32_t index = audio.mIdleSlot;
        if(index != INVALID_SLOT)
        {
            state.UnlinkIdle(index);
            state.IdleOneShots--;
            Slot& slot = state.Slots[index];
            ma_sound* sound = &slot.Data->Sound;
            ma_sound_seek_to_pcm_frame(sound, 0);
            if(slot.BusIndex != busIndex)
            {
                ma_node_attach_output_bus(sound, 0, state.BusInput(busIndex), 0);
                slot.BusIndex = static_cast<int8_t>(busIndex);
                slot.Bus = state.Buses[static_cast<size_t>(busIndex)].ID;
            }
            if(slot.Spatialized != desc.Spatialized)
            {
                ma_sound_set_spatialization_enabled(sound, desc.Spatialized);
                slot.Spatialized = desc.Spatialized;
            }
        }
        else
        {
            index = state.AllocateSlot();
            if(!state.InitSound(state.Slots[index], clip, false, desc.Spatialized, false, busIndex))
            {
                state.FreeSlots.push_back(index);
                return {};
            }
        }

        Slot& slot = state.Slots[index];
        ma_sound* sound = &slot.Data->Sound;
        slot.Kind = SlotKind::ONESHOT;
        slot.Priority = desc.Priority;
        slot.Volume = probe.Volume;
        slot.Pitch = probe.Pitch;
        slot.FadeDuration = 0.0f;
        slot.MinDistance = desc.MinDistance;
        slot.MaxDistance = desc.MaxDistance;
        slot.Attenuation = desc.Attenuation;
        slot.Position = desc.Position;
        slot.Audibility = audibility;
        slot.NeedsSeek = false;
        ma_sound_set_volume(sound, slot.Volume);
        ma_sound_set_pitch(sound, slot.Pitch);
        if(desc.Spatialized)
        {
            ma_sound_set_attenuation_model(sound, static_cast<ma_attenuation_model>(desc.Attenuation));
            ma_sound_set_min_distance(sound, desc.MinDistance);
            ma_sound_set_max_distance(sound, desc.MaxDistance);
            ma_sound_set_position(sound, desc.Position.x, desc.Position.y, desc.Position.z);
        }
        state.OneShots++;
        audio.mOneShotInstances++;
        audio.mLastOneShotTime = state.Time;
        state.StartVoice(slot, 0);
        return AudioHandle { index, slot.Generation };
    }

    bool AudioEngine::Preload(const Audio& clip)
    {
        return mState && mState->Ready && mState->EnsureDecoded(clip);
    }

    // ---- Music -----------------------------------------------------------------------------------------------------------------
    void AudioEngine::PlayMusic(const Ref<Audio>& clip, const AudioMusicDesc& desc, float fadeSeconds)
    {
        if(!mState || !mState->Ready || !clip || clip->GetEncodedData().empty())
            return;
        AudioEngineState& state = *mState;
        const float volume = std::clamp(desc.Volume, 0.0f, 2.0f);
        const int busIndex = state.BusIndexOf(desc.Bus);

        // The same track again: only its settings change, no restart
        uint32_t& current = state.MusicSlots[state.MusicDeck];
        if(current != INVALID_SLOT)
        {
            Slot& slot = state.Slots[current];
            if(slot.Clip.Raw() == clip.Raw() && slot.State == AudioSoundState::PLAYING && !slot.Releasing)
            {
                FadeTo(AudioHandle { current, slot.Generation }, volume, fadeSeconds);
                SetLooping(AudioHandle { current, slot.Generation }, desc.Loop);
                SetBus(AudioHandle { current, slot.Generation }, desc.Bus);
                return;
            }
        }

        // Crossfade: the current deck fades out, the other one (cut short if it was still fading) starts the new track
        state.ReleaseStream(current, fadeSeconds);
        state.MusicDeck ^= 1u;
        state.ReleaseStream(state.MusicSlots[state.MusicDeck], 0.0f);
        state.MusicSlots[state.MusicDeck] = state.StartStream(clip, busIndex, desc.Loop, volume, desc.StartTime, fadeSeconds, SlotKind::MUSIC);
    }

    void AudioEngine::StopMusic(float fadeSeconds)
    {
        if(!mState || !mState->Ready)
            return;
        for(uint32_t& music : mState->MusicSlots)
            mState->ReleaseStream(music, fadeSeconds);
    }

    const Audio* AudioEngine::GetMusicClip() const
    {
        if(!mState)
            return nullptr;
        const uint32_t current = mState->MusicSlots[mState->MusicDeck];
        if(current == INVALID_SLOT)
            return nullptr;
        const Slot& slot = mState->Slots[current];
        return slot.State == AudioSoundState::PLAYING && !slot.Releasing ? slot.Clip.Raw() : nullptr;
    }

    // ---- Mixer -----------------------------------------------------------------------------------------------------------------
    int AudioEngine::FindBus(std::string_view name) const { return mState ? mState->Settings.FindBus(name) : -1; }

    void AudioEngine::SetBusVolume(int bus, float volume, float fadeSeconds)
    {
        if(!mState || bus < 0 || bus >= static_cast<int>(mState->Buses.size()))
            return;
        Bus& state = mState->Buses[static_cast<size_t>(bus)];
        volume = std::clamp(volume, 0.0f, AudioSettings::MAX_BUS_VOLUME);
        state.RuntimeFrom = state.RuntimeVolume;
        state.RuntimeTarget = volume;
        state.RuntimeElapsed = 0.0f;
        state.RuntimeDuration = std::max(fadeSeconds, 0.0f);
        if(state.RuntimeDuration == 0.0f)
            state.RuntimeVolume = volume;
    }

    float AudioEngine::GetBusVolume(int bus) const
    {
        if(!mState || bus < 0 || bus >= static_cast<int>(mState->Buses.size()))
            return 0.0f;
        return mState->Buses[static_cast<size_t>(bus)].RuntimeTarget;
    }

    void AudioEngine::SetBusMuted(int bus, bool muted)
    {
        if(mState && bus >= 0 && bus < static_cast<int>(mState->Buses.size()))
            mState->Buses[static_cast<size_t>(bus)].Muted = muted;
    }

    bool AudioEngine::IsBusMuted(int bus) const
    {
        return mState && bus >= 0 && bus < static_cast<int>(mState->Buses.size()) && mState->Buses[static_cast<size_t>(bus)].Muted;
    }

    void AudioEngine::SetBusPaused(int bus, AudioPauseReason reason, bool paused)
    {
        if(!mState || bus < 0 || bus >= static_cast<int>(mState->Buses.size()))
            return;
        mState->SetPauseReason(mState->Buses[static_cast<size_t>(bus)], reason, paused);
        mState->UpdateBuses(0.0f); // Takes effect now, not at the next Update (Editor pause before the frame ends)
    }

    bool AudioEngine::IsBusPaused(int bus) const
    {
        return mState && bus >= 0 && bus < static_cast<int>(mState->Buses.size()) && mState->Buses[static_cast<size_t>(bus)].EffectivePaused;
    }

    void AudioEngine::SetGamePaused(bool paused)
    {
        if(!mState || mState->GamePaused == paused)
            return;
        mState->GamePaused = paused;
        mState->ApplyGamePause();
        mState->UpdateBuses(0.0f);
    }

    bool AudioEngine::IsGamePaused() const { return mState && mState->GamePaused; }

    bool AudioEngine::SetSnapshot(std::string_view name, float seconds)
    {
        if(!mState)
            return false;
        int snapshot = -1;
        if(name != AudioSettings::DEFAULT_SNAPSHOT)
        {
            snapshot = mState->Settings.FindSnapshot(name);
            if(snapshot < 0)
                return false;
        }
        mState->BeginSnapshot(snapshot, seconds);
        return true;
    }

    const String& AudioEngine::GetSnapshot() const
    {
        static const String sDefault = AudioSettings::DEFAULT_SNAPSHOT;
        return mState ? mState->SnapshotName : sDefault;
    }

    AudioBusInfo AudioEngine::GetBusInfo(int bus) const
    {
        AudioBusInfo info;
        if(!mState || bus < 0 || bus >= static_cast<int>(mState->Buses.size()))
            return info;
        const Bus& state = mState->Buses[static_cast<size_t>(bus)];
        info.Voices = state.Voices;
        info.Gain = state.Gain;
        info.DuckDb = state.DuckDb;
        info.LowPassHz = state.LowPassHz;
        info.PauseReasons = state.PauseReasons;
        info.Paused = state.EffectivePaused;
        return info;
    }

    // ---- Editor ----------------------------------------------------------------------------------------------------------------
    void AudioEngine::SetBusSolo(int bus, bool solo)
    {
        if(!mState || bus < 0 || bus >= static_cast<int>(mState->Buses.size()))
            return;
        mState->Buses[static_cast<size_t>(bus)].Solo = solo;
        mState->RecomputeSolo();
    }

    bool AudioEngine::IsBusSolo(int bus) const
    {
        return mState && bus >= 0 && bus < static_cast<int>(mState->Buses.size()) && mState->Buses[static_cast<size_t>(bus)].Solo;
    }

    void AudioEngine::SetMeteringEnabled(bool enabled)
    {
        if(!mState || !mState->Ready || mState->Metering == enabled)
            return;
        mState->Metering = enabled;
        for(Bus& bus : mState->Buses)
        {
            if(enabled)
                mState->EnsureMeter(*bus.Nodes);
            mState->Wire(bus, bus.Nodes->LowPassWired);
        }
    }

    float AudioEngine::ReadBusPeak(int bus)
    {
        if(!mState || !mState->Metering || bus < 0 || bus >= static_cast<int>(mState->Buses.size()))
            return 0.0f;
        BusNodes& nodes = *mState->Buses[static_cast<size_t>(bus)].Nodes;
        return nodes.MeterReady ? nodes.Meter.Peak.exchange(0.0f, std::memory_order_relaxed) : 0.0f;
    }

    void AudioEngine::PlayPreview(const Ref<Audio>& clip)
    {
        if(!mState || !mState->Ready || !mState->PreviewBusReady || !clip || clip->GetEncodedData().empty())
            return;
        StopPreview();

        AudioEngineState& state = *mState;
        state.PreviewSlot = state.StartStream(clip, state.BusIndexOf(AudioSettings::MASTER), false, 1.0f, 0.0f, 0.0f, SlotKind::PREVIEW, &state.PreviewBus.Group);
    }

    void AudioEngine::StopPreview()
    {
        if(mState)
            mState->ReleaseStream(mState->PreviewSlot, 0.0f);
    }

    const Audio* AudioEngine::GetPreviewClip() const
    {
        return mState && mState->PreviewSlot != INVALID_SLOT ? mState->Slots[mState->PreviewSlot].Clip.Raw() : nullptr;
    }

    AudioStats AudioEngine::GetStats() const
    {
        if(!mState)
            return {};
        const AudioEngineState& state = *mState;
        AudioStats stats = state.Counters;
        stats.Voices = state.Voices;
        stats.MaxVoices = static_cast<Uint>(state.Settings.GetMaxVoices());
        stats.VirtualVoices = state.VirtualVoices;
        stats.OneShots = state.OneShots;
        stats.CachedOneShots = state.IdleOneShots;
        stats.StolenPerSecond = state.StolenPerSecond;
        stats.DroppedPerSecond = state.DroppedPerSecond;
        stats.MusicPlaying = GetMusicClip() != nullptr;
        if(!state.Ready)
            return stats;

        if(const ma_device* device = ma_engine_get_device(const_cast<ma_engine*>(&state.Engine)))
        {
            stats.Backend = ma_get_backend_name(device->pContext->backend);
            stats.Running = ma_device_get_state(device) == ma_device_state_started;
        }
        stats.SampleRate = state.SampleRate;
        stats.Channels = state.Channels;
        return stats;
    }

    void AudioEngine::UnregisterClip(Audio& clip)
    {
        if(clip.mRegisteredName.empty())
            return;
        if(mState && mState->Ready)
        {
            ma_resource_manager_unregister_data(ma_engine_get_resource_manager(&mState->Engine), clip.mRegisteredName.c_str());
            mState->Counters.DecodedClips--;
            mState->Counters.DecodedBytes -= std::min<uint64_t>(mState->Counters.DecodedBytes, clip.mDecodedFrames.size() * sizeof(int16_t));
        }
        clip.mRegisteredName.clear();
    }
}
