// Copyright (c) - SurgeTechnologies - All rights reserved
// (Rid) ONLY TO BE INCLUDED IN AudioEngine.cpp
#include "Surge/Core/Defines.hpp"
#include "Surge/Core/Scope.hpp"
#include "Surge/Core/Memory.hpp"
#include "AudioTypes.hpp"
#include "AudioSettings.hpp"
#include "Audio.hpp"

#include <miniaudio/miniaudio.h>
#include <cstdint>
#include <algorithm>
#include <array>
#include <glm/geometric.hpp>

namespace Surge
{
    namespace
    {
        constexpr uint32_t INVALID_SLOT = AudioHandle::INVALID_INDEX;
        constexpr float INAUDIBLE = 1.0e-4f;     // A looping source quieter than this gives its voice up...
        constexpr float AUDIBLE_AGAIN = 2.0e-4f; // ...and takes one back above this (hysteresis: no flapping at the edge)
        constexpr ma_uint64 STEAL_FADE_MS = 10;  // Voices taken away fade out this fast: no click
        constexpr ma_uint64 REVIVE_FADE_MS = 20;
        constexpr uint32_t SMOOTHING_DIVISOR = 200;     // Sound/bus volume changes ramp over sampleRate / 200 frames (5 ms): no zipper noise
        constexpr Uint IDLE_ONESHOTS_ABOVE_VOICES = 16; // Finished one-shot sounds kept for reuse: MaxVoices + this
        constexpr float MAX_DELTA = 0.25f;              // A hitch doesn't jump fades/virtual playheads further than this
        constexpr float MIN_LOW_PASS_CHANGE = 0.005f;   // Relative cutoff change worth recomputing the filter for

        enum class SlotKind : uint8_t
        {
            FREE = 0, // No sound
            SOURCE,   // An AudioSourceComponent's (CreateSound)
            ONESHOT,  // A live one-shot
            IDLE,     // A finished one-shot, still set up for its clip: the next shot of that clip reuses it, no allocation
            MUSIC,    // A music deck
            PREVIEW   // The Editor's preview
        };

        // Measures the peak of whatever passes through (Mixer meters). Inserted between a bus and its parent only while metering
        struct MeterNode
        {
            ma_node_base Base; // First: miniaudio casts the node to its base
            std::atomic<float> Peak { 0.0f };
        };

        void MeterProcess(ma_node* node, const float** framesIn, ma_uint32*, float**, ma_uint32* frameCountOut)
        {
            // Passthrough: framesIn[0] is the output buffer, already filled
            MeterNode* meter = static_cast<MeterNode*>(node);
            const ma_uint32 sampleCount = *frameCountOut * ma_node_get_output_channels(node, 0);
            const float* samples = framesIn[0];
            float peak = 0.0f;
            for(ma_uint32 i = 0; i < sampleCount; i++)
                peak = std::max(peak, std::fabs(samples[i]));

            float stored = meter->Peak.load(std::memory_order_relaxed);
            while(peak > stored && !meter->Peak.compare_exchange_weak(stored, peak, std::memory_order_relaxed)) {}
        }

        const ma_node_vtable METER_VTABLE = { MeterProcess, nullptr, 1, 1, MA_NODE_FLAG_PASSTHROUGH };

        // miniaudio nodes link to each other by address: a bus' nodes live on the heap, so the bus list can grow/reorder freely
        struct BusNodes
        {
            ma_sound_group Group;
            ma_lpf_node LowPass;
            MeterNode Meter;
            bool LowPassReady = false; // Initialized (on first use, kept)
            bool LowPassWired = false; // In the chain
            bool MeterReady = false;
            bool MeterWired = false;
        };

        struct Bus
        {
            Scope<BusNodes> Nodes;
            uint16_t ID = 0;
            int Parent = -1; // Index, -1 for Master (endpoint)

            // Runtime layer (Lua, never saved): a fadeable volume on top of the settings
            float RuntimeVolume = 1.0f;
            float RuntimeFrom = 1.0f;
            float RuntimeTarget = 1.0f;
            float RuntimeElapsed = 0.0f;
            float RuntimeDuration = 0.0f;
            bool Muted = false;
            bool Solo = false;
            uint8_t PauseReasons = 0;

            // Snapshot blend: the bus' base volume / cutoff move from -> to while a snapshot transition runs
            float SnapFromVolume = 1.0f;
            float SnapToVolume = 1.0f;
            float SnapFromLowPass = AudioSettings::MAX_LOW_PASS_HZ;
            float SnapToLowPass = AudioSettings::MAX_LOW_PASS_HZ;
            float LowPassHz = AudioSettings::MAX_LOW_PASS_HZ;

            float DuckDb = 0.0f;
            float Gain = 1.0f;          // Own: base x runtime x duck x solo gate, 0 muted
            float EffectiveGain = 1.0f; // Gain x every parent's: what reaches the device (audibility)
            float AppliedGain = -1.0f;  // Last value written to the group
            float AppliedLowPass = AudioSettings::MAX_LOW_PASS_HZ;
            bool NodeStopped = false;
            bool EffectivePaused = false;
            Uint Voices = 0;
        };

        struct SoundData
        {
            ma_sound Sound;
            ma_decoder Decoder; // Streaming: decodes the clip's bytes while the sound plays
        };

        // Hot data of a pooled sound. The miniaudio objects sit behind Data (allocated once per slot, reused by every sound it holds)
        struct Slot
        {
            Ref<Audio> Clip;
            Scope<SoundData> Data;
            uint32_t Generation = 1;
            uint32_t StartOrder = 0; // When it last started: oldest instance / oldest idle sound
            uint32_t IdlePrev = INVALID_SLOT; // IDLE: neighbors in its clip's list of finished sounds (Audio::mIdleSlot is the head)
            uint32_t IdleNext = INVALID_SLOT;
            SlotKind Kind = SlotKind::FREE;
            AudioSoundState State = AudioSoundState::STOPPED;
            uint8_t Priority = 128;
            int8_t BusIndex = 0;
            uint16_t Bus = AudioSettings::SFX;
            bool Initialized = false; // Data->Sound is a live ma_sound
            bool HasDecoder = false;
            bool Streaming = false;
            bool Spatialized = false;
            bool Looping = false;
            bool Releasing = false;  // Fading out after a stop/steal: still mixing, no longer counted as a voice
            bool HoldsVoice = false; // Counted in AudioEngineState::Voices
            bool NeedsSeek = false;  // Its playhead lives in VirtualTime (was virtual): seek there before mixing again
            float Volume = 1.0f;
            float FadeFrom = 1.0f; // FadeTo: Volume moves FadeFrom -> FadeTarget
            float FadeTarget = 1.0f;
            float FadeElapsed = 0.0f;
            float FadeDuration = 0.0f;
            float Pitch = 1.0f;
            float Pan = 0.0f;
            float MinDistance = 1.0f;
            float MaxDistance = 100.0f;
            AttenuationModel Attenuation = AttenuationModel::INVERSE_DISTANCE;
            glm::vec3 Position = glm::vec3(0.0f);
            float Audibility = 1.0f;
            float VirtualTime = 0.0f;
            float Length = 0.0f;
        };

        FORCEINLINE float DbToLinear(float db) { return std::pow(10.0f, db * 0.05f); }

        // Mirrors miniaudio's attenuation (rolloff 1) so the voice limit judges sounds by what the listener actually hears
        float DistanceGain(const Slot& slot, const glm::vec3& listener)
        {
            if(!slot.Spatialized || slot.Attenuation == AttenuationModel::NONE)
                return 1.0f;

            const float minDistance = std::max(slot.MinDistance, 0.01f);
            const float maxDistance = std::max(slot.MaxDistance, minDistance);
            const float distance = std::clamp(glm::distance(slot.Position, listener), minDistance, maxDistance);
            switch(slot.Attenuation)
            {
                case AttenuationModel::LINEAR_DISTANCE:
                    return maxDistance > minDistance ? 1.0f - (distance - minDistance) / (maxDistance - minDistance) : 1.0f;
                case AttenuationModel::INVERSE_DISTANCE:
                case AttenuationModel::EXPONENTIAL_DISTANCE: // Both are minDistance / distance at rolloff 1
                    return minDistance / distance;
                case AttenuationModel::NONE: break;
            }
            return 1.0f;
        }

        // Higher priority wins, equal priorities go to the louder sound (a new sound wins ties: fresh hits matter more)
        FORCEINLINE bool Outranks(uint8_t priority, float audibility, const Slot& other)
        {
            return priority > other.Priority || (priority == other.Priority && audibility >= other.Audibility);
        }

        FORCEINLINE bool IsVoiceKind(SlotKind kind) { return kind == SlotKind::SOURCE || kind == SlotKind::ONESHOT; }
    } // namespace

    struct AudioStats;
    struct AudioEngineState
    {
        ma_resource_manager ResourceManager; // (Rid) Without default job threads of miniaudio (look at AudioEngine::Initialize)
        bool ResourceManagerReady = false;
        ma_engine Engine;
        bool Ready = false;
        ma_uint32 SampleRate = 0;
        ma_uint32 Channels = 0;

        AudioSettings Settings;
        Vector<Bus> Buses; // Same order as Settings.Buses
        BusNodes PreviewBus;
        bool PreviewBusReady = false;

        Vector<Slot> Slots;
        Vector<uint32_t> FreeSlots;
        Vector<uint32_t> Scratch; // Revive candidates, reused
        std::array<uint32_t, 2> MusicSlots = { INVALID_SLOT, INVALID_SLOT };
        uint32_t MusicDeck = 0; // MusicSlots[MusicDeck] is the current track
        uint32_t PreviewSlot = INVALID_SLOT;

        glm::vec3 ListenerPosition = glm::vec3(0.0f);
        std::array<float, AudioSettings::MAX_DUCK_RULES> DuckRuleDb {};
        int SnapshotIndex = -1;
        String SnapshotName = AudioSettings::DEFAULT_SNAPSHOT;
        float SnapshotElapsed = 0.0f;
        float SnapshotDuration = 0.0f;
        bool GamePaused = false;
        bool Metering = false;
        bool AnySolo = false;

        double Time = 0.0; // Real seconds (Audio ignores the time scale)
        uint32_t StartCounter = 0;
        uint32_t RandomState = 0x9E3779B9u;
        Uint Voices = 0;
        Uint VirtualVoices = 0;
        Uint OneShots = 0;
        Uint IdleOneShots = 0;
        Uint Stolen = 0;
        Uint Dropped = 0;
        Uint StolenPerSecond = 0;
        Uint DroppedPerSecond = 0;
        float SecondTimer = 0.0f;
        Uint ClipCounter = 0;
        AudioStats Counters; // Sounds, StreamingSounds, DecodedClips, DecodedBytes

        // ---- Helpers ----
        float RandomSigned() // xorshift32 in [-1, 1]: variance needs speed, not quality
        {
            RandomState ^= RandomState << 13;
            RandomState ^= RandomState >> 17;
            RandomState ^= RandomState << 5;
            return static_cast<float>(RandomState) * (2.0f / 4294967295.0f) - 1.0f;
        }

        int BusIndexOf(uint16_t id) const
        {
            for(size_t i = 0; i < Buses.size(); i++)
                if(Buses[i].ID == id)
                    return static_cast<int>(i);
            const int sfx = Settings.FindBusByID(AudioSettings::SFX);
            SG_ASSERT(sfx >= 0, "[Audio] Sanitized settings always hold the built-in buses");
            return sfx;
        }

        ma_node* BusInput(int index) { return &Buses[static_cast<size_t>(index)].Nodes->Group; }

        Slot* Resolve(AudioHandle handle)
        {
            if(handle.Index >= Slots.size())
                return nullptr;
            Slot& slot = Slots[handle.Index];
            return slot.Generation == handle.Generation && slot.Kind != SlotKind::FREE && slot.Kind != SlotKind::IDLE ? &slot : nullptr;
        }

        const Slot* Resolve(AudioHandle handle) const { return const_cast<AudioEngineState*>(this)->Resolve(handle); }

        void RefreshVoice(Slot& slot)
        {
            const bool holds = IsVoiceKind(slot.Kind) && slot.State == AudioSoundState::PLAYING && !slot.Releasing;
            if(holds != slot.HoldsVoice)
            {
                slot.HoldsVoice = holds;
                if(holds)
                    Voices++;
                else
                    Voices--;
            }
        }

        uint32_t IndexOf(const Slot& slot) const
        {
            SG_ASSERT(&slot >= Slots.data() && &slot < Slots.data() + Slots.size(), "[Audio] IndexOf takes a slot of the pool");
            return static_cast<uint32_t>(&slot - Slots.data());
        }

        // IDLE slots of one clip form a doubly linked list headed by Audio::mIdleSlot: the next shot of that clip finds one in O(1), any slot leaves in O(1)
        void LinkIdle(uint32_t index)
        {
            Slot& slot = Slots[index];
            SG_ASSERT(slot.Kind == SlotKind::IDLE && slot.Clip, "[Audio] LinkIdle takes an idle slot with its clip");
            const Audio& clip = *slot.Clip;
            slot.IdlePrev = INVALID_SLOT;
            slot.IdleNext = clip.mIdleSlot;
            if(clip.mIdleSlot != INVALID_SLOT)
                Slots[clip.mIdleSlot].IdlePrev = index;
            clip.mIdleSlot = index;
        }

        void UnlinkIdle(uint32_t index)
        {
            Slot& slot = Slots[index];
            SG_ASSERT(slot.Kind == SlotKind::IDLE && slot.Clip, "[Audio] UnlinkIdle takes an idle slot with its clip");
            if(slot.IdlePrev != INVALID_SLOT)
                Slots[slot.IdlePrev].IdleNext = slot.IdleNext;
            else
            {
                SG_ASSERT(slot.Clip->mIdleSlot == index, "[Audio] An idle slot without a previous one heads its clip's list");
                slot.Clip->mIdleSlot = slot.IdleNext;
            }
            if(slot.IdleNext != INVALID_SLOT)
                Slots[slot.IdleNext].IdlePrev = slot.IdlePrev;
            slot.IdlePrev = INVALID_SLOT;
            slot.IdleNext = INVALID_SLOT;
        }

        uint32_t AllocateSlot()
        {
            if(!FreeSlots.empty())
            {
                const uint32_t index = FreeSlots.back();
                FreeSlots.pop_back();
                return index;
            }
            Slots.emplace_back();
            return static_cast<uint32_t>(Slots.size() - 1);
        }

        bool EnsureDecoded(const Audio& clip)
        {
            if(!clip.mRegisteredName.empty())
                return true;

            // 16 bit PCM at the file's own channel count/rate, miniaudio converts while mixing
            const Vector<Byte>& encoded = clip.GetEncodedData();
            ma_decoder_config decoderConfig = ma_decoder_config_init(ma_format_s16, 0, 0);
            ma_decoder decoder;
            if(ma_decoder_init_memory(encoded.data(), encoded.size(), &decoderConfig, &decoder) != MA_SUCCESS)
                return false;

            ma_format format;
            ma_uint32 channels = 0;
            ma_uint32 sampleRate = 0;
            ma_decoder_get_data_format(&decoder, &format, &channels, &sampleRate, nullptr, 0);
            if(channels == 0 || sampleRate == 0)
            {
                ma_decoder_uninit(&decoder);
                return false;
            }

            // The whole estimated length in one read: a right estimate costs exactly one allocation of the PCM's size. Past it a stack probe
            // reads on (the length is only an estimate for some formats, mp3), so a stream that really ended never grows the buffer
            Vector<int16_t>& frames = clip.mDecodedFrames;
            ma_uint64 estimatedFrames = 0;
            if(ma_decoder_get_length_in_pcm_frames(&decoder, &estimatedFrames) == MA_SUCCESS && estimatedFrames > 0)
            {
                frames.resize(static_cast<size_t>(estimatedFrames * channels));
                ma_uint64 framesRead = 0;
                ma_decoder_read_pcm_frames(&decoder, frames.data(), estimatedFrames, &framesRead);
                frames.resize(static_cast<size_t>(framesRead * channels)); // Shrinking keeps the allocation
            }

            std::array<int16_t, 4096> probe;
            const ma_uint64 probeFrames = probe.size() / channels;
            SG_ASSERT(probeFrames > 0, "[Audio] miniaudio caps the channel count far below the probe size");
            for EVER
            {
                ma_uint64 framesRead = 0;
                const ma_result result = ma_decoder_read_pcm_frames(&decoder, probe.data(), probeFrames, &framesRead);
                frames.insert(frames.end(), probe.begin(), probe.begin() + static_cast<std::ptrdiff_t>(framesRead * channels));
                if(result != MA_SUCCESS || framesRead < probeFrames)
                    break;
            }
            ma_decoder_uninit(&decoder);

            // Only reallocates when the estimate was wrong: growing past it (or reading less) left spare capacity, which would stay for the clip's lifetime
            frames.shrink_to_fit();
            if(frames.empty())
                return false;

            String name = std::format("surge-audio:{}", ++ClipCounter);
            const ma_uint64 frameCount = frames.size() / channels;
            if(ma_resource_manager_register_decoded_data(ma_engine_get_resource_manager(&Engine), name.c_str(), frames.data(), frameCount, ma_format_s16, channels, sampleRate) != MA_SUCCESS)
            {
                frames = Vector<int16_t>(); // Frees the memory, clear() would keep it
                return false;
            }

            clip.mRegisteredName = std::move(name);
            clip.mDecodedSeconds = static_cast<float>(static_cast<double>(frameCount) / sampleRate);
            Counters.DecodedClips++;
            Counters.DecodedBytes += frames.size() * sizeof(int16_t);
            return true;
        }

        // Sets slot.Data->Sound up for the clip, attached to the bus. Every sound ramps volume changes over 5 ms
        bool InitSound(Slot& slot, const Ref<Audio>& clip, bool streaming, bool spatialized, bool looping, int busIndex, ma_node* attachment = nullptr)
        {
            SG_ASSERT(!slot.Initialized, "[Audio] InitSound over a live sound");
            if(!slot.Data)
                slot.Data = CreateScope<SoundData>();
            SoundData& data = *slot.Data;

            ma_sound_config config = ma_sound_config_init_2(&Engine);
            config.pInitialAttachment = attachment ? attachment : BusInput(busIndex);
            config.flags = (spatialized ? 0u : static_cast<ma_uint32>(MA_SOUND_FLAG_NO_SPATIALIZATION)) | (looping ? static_cast<ma_uint32>(MA_SOUND_FLAG_LOOPING) : 0u);
            config.volumeSmoothTimeInPCMFrames = SampleRate / SMOOTHING_DIVISOR;

            ma_result result = MA_ERROR;
            if(streaming)
            {
                const Vector<Byte>& encoded = clip->GetEncodedData();
                result = ma_decoder_init_memory(encoded.data(), encoded.size(), nullptr, &data.Decoder);
                if(result == MA_SUCCESS)
                {
                    slot.HasDecoder = true;
                    config.pDataSource = &data.Decoder;
                    result = ma_sound_init_ex(&Engine, &config, &data.Sound);
                }
            }
            else if(EnsureDecoded(*clip))
            {
                config.pFilePath = clip->mRegisteredName.c_str();
                result = ma_sound_init_ex(&Engine, &config, &data.Sound);
            }

            if(result != MA_SUCCESS)
            {
                Log<Severity::Error>("[AudioEngine] Failed to create a sound for audio asset {} ({})", clip->GetID().Get(), static_cast<int>(result));
                if(slot.HasDecoder)
                    ma_decoder_uninit(&data.Decoder);
                slot.HasDecoder = false;
                return false;
            }

            slot.Initialized = true;
            slot.Clip = clip;
            slot.Streaming = streaming;
            slot.Spatialized = spatialized;
            slot.Looping = looping;
            slot.BusIndex = static_cast<int8_t>(busIndex);
            slot.Bus = Buses[static_cast<size_t>(busIndex)].ID;
            slot.State = AudioSoundState::STOPPED;
            slot.Releasing = false;
            slot.NeedsSeek = false;
            slot.VirtualTime = 0.0f;
            slot.FadeDuration = 0.0f;
            float length = 0.0f;
            slot.Length = ma_sound_get_length_in_seconds(&data.Sound, &length) == MA_SUCCESS ? length : 0.0f;

            Counters.Sounds++;
            if(slot.HasDecoder)
                Counters.StreamingSounds++;
            return true;
        }

        // Back to FREE: the sound is uninitialized, its clip Ref dropped (the slot keeps its SoundData for the next sound)
        void DestroySlot(uint32_t index)
        {
            Slot& slot = Slots[index];
            if(slot.Kind == SlotKind::FREE)
                return;

            if(slot.Kind == SlotKind::IDLE)
            {
                IdleOneShots--;
                UnlinkIdle(index);
            }
            else if(slot.Kind == SlotKind::ONESHOT)
            {
                OneShots--;
                if(slot.State == AudioSoundState::PLAYING && !slot.Releasing && slot.Clip)
                    slot.Clip->mOneShotInstances--;
            }
            if(slot.Initialized)
            {
                ma_sound_uninit(&slot.Data->Sound);
                if(slot.HasDecoder)
                {
                    ma_decoder_uninit(&slot.Data->Decoder);
                    Counters.StreamingSounds--;
                }
                Counters.Sounds--;
            }
            slot.Initialized = false;
            slot.HasDecoder = false;
            slot.Kind = SlotKind::FREE;
            slot.State = AudioSoundState::STOPPED;
            slot.Releasing = false;
            RefreshVoice(slot);
            slot.Generation++;
            slot.Clip.Reset(); // May be the clip's last Ref: ~Audio unregisters its decoded data
            FreeSlots.push_back(index);
        }

        void ApplyVolume(Slot& slot) { ma_sound_set_volume(&slot.Data->Sound, slot.Volume); }

        // Mixes the sound from where it is (or from its virtual playhead), with an optional fade in
        void StartVoice(Slot& slot, ma_uint64 fadeMs)
        {
            ma_sound* sound = &slot.Data->Sound;
            const float fadeFrom = slot.Releasing ? ma_sound_get_current_fade_volume(sound) : 0.0f;
            ma_sound_reset_stop_time_and_fade(sound); // A scheduled stop (fade out) would stop it again right away
            if(slot.NeedsSeek)
            {
                float time = slot.VirtualTime;
                if(slot.Looping && slot.Length > 0.0f)
                    time = std::fmod(time, slot.Length);
                ma_sound_seek_to_second(sound, time);
                slot.NeedsSeek = false;
            }
            if(fadeMs > 0)
                ma_sound_set_fade_in_milliseconds(sound, fadeFrom, 1.0f, fadeMs);
            ma_sound_start(sound);
            slot.State = AudioSoundState::PLAYING;
            slot.Releasing = false;
            slot.StartOrder = ++StartCounter;
            RefreshVoice(slot);
        }

        // Takes the voice away from a playing sound: a looping/streaming source goes virtual (keeps time), a one-shot ends
        void Steal(Slot& slot)
        {
            SG_ASSERT(slot.HoldsVoice, "[Audio] Steal takes a sound holding a voice");
            Stolen++;
            if(slot.Kind == SlotKind::ONESHOT)
            {
                EndOneShot(slot, STEAL_FADE_MS);
                return;
            }
            Virtualize(slot);
        }

        void Virtualize(Slot& slot)
        {
            float cursor = 0.0f;
            ma_sound_get_cursor_in_seconds(&slot.Data->Sound, &cursor);
            slot.VirtualTime = cursor;
            slot.NeedsSeek = true;
            slot.State = AudioSoundState::VIRTUAL;
            slot.Releasing = true;
            ma_sound_stop_with_fade_in_milliseconds(&slot.Data->Sound, STEAL_FADE_MS);
            RefreshVoice(slot);
        }

        void EndOneShot(Slot& slot, ma_uint64 fadeMs)
        {
            SG_ASSERT(slot.Kind == SlotKind::ONESHOT, "[Audio] EndOneShot takes a one-shot");
            if(slot.State == AudioSoundState::PLAYING && !slot.Releasing)
                slot.Clip->mOneShotInstances--;
            slot.State = AudioSoundState::STOPPED;
            if(fadeMs > 0)
            {
                slot.Releasing = true;
                ma_sound_stop_with_fade_in_milliseconds(&slot.Data->Sound, fadeMs);
                RefreshVoice(slot);
                return;
            }
            ma_sound_stop(&slot.Data->Sound);
            MakeIdle(slot);
        }

        // A finished one-shot keeps its sound for the next shot of its clip; the oldest idle sound goes once there are too many
        void MakeIdle(Slot& slot)
        {
            slot.Kind = SlotKind::IDLE;
            slot.State = AudioSoundState::STOPPED;
            slot.Releasing = false;
            slot.Generation++; // Its handle is done
            RefreshVoice(slot);
            OneShots--;
            IdleOneShots++;
            LinkIdle(IndexOf(slot));

            const Uint cap = static_cast<Uint>(Settings.GetMaxVoices()) + IDLE_ONESHOTS_ABOVE_VOICES;
            if(IdleOneShots <= cap)
                return;
            uint32_t oldest = INVALID_SLOT;
            for(uint32_t i = 0; i < Slots.size(); i++)
                if(Slots[i].Kind == SlotKind::IDLE && (oldest == INVALID_SLOT || Slots[i].StartOrder < Slots[oldest].StartOrder))
                    oldest = i;
            if(oldest != INVALID_SLOT)
                DestroySlot(oldest);
        }

        int FindLowestVoice() const
        {
            int lowest = -1;
            for(size_t i = 0; i < Slots.size(); i++)
            {
                const Slot& slot = Slots[i];
                if(!slot.HoldsVoice)
                    continue;
                if(lowest < 0)
                {
                    lowest = static_cast<int>(i);
                    continue;
                }
                const Slot& other = Slots[static_cast<size_t>(lowest)];
                if(slot.Priority < other.Priority || (slot.Priority == other.Priority && slot.Audibility < other.Audibility))
                    lowest = static_cast<int>(i);
            }
            return lowest;
        }

        // True when a new sound with this rank gets a voice (stealing the weakest when the limit is reached)
        bool AcquireVoice(uint8_t priority, float audibility)
        {
            if(Voices < static_cast<Uint>(Settings.GetMaxVoices()))
                return true;
            const int lowest = FindLowestVoice();
            if(lowest < 0 || !Outranks(priority, audibility, Slots[static_cast<size_t>(lowest)]))
                return false;
            Steal(Slots[static_cast<size_t>(lowest)]);
            return true;
        }

        float ComputeAudibility(const Slot& slot) const
        {
            return slot.Volume * Buses[static_cast<size_t>(slot.BusIndex)].EffectiveGain * DistanceGain(slot, ListenerPosition);
        }

        // ---- Buses ----
        bool InitBusNodes(BusNodes& nodes)
        {
            ma_sound_group_config config = ma_sound_group_config_init_2(&Engine);
            config.flags = MA_SOUND_FLAG_NO_DEFAULT_ATTACHMENT | MA_SOUND_FLAG_NO_PITCH | MA_SOUND_FLAG_NO_SPATIALIZATION;
            config.volumeSmoothTimeInPCMFrames = SampleRate / SMOOTHING_DIVISOR;
            return ma_sound_group_init_ex(&Engine, &config, &nodes.Group) == MA_SUCCESS;
        }

        void UninitBusNodes(BusNodes& nodes)
        {
            if(nodes.MeterReady)
                ma_node_uninit(&nodes.Meter, nullptr);
            if(nodes.LowPassReady)
                ma_lpf_node_uninit(&nodes.LowPass, nullptr);
            ma_sound_group_uninit(&nodes.Group);
            nodes.MeterReady = nodes.LowPassReady = nodes.MeterWired = nodes.LowPassWired = false;
        }

        // Group -> [low-pass] -> [meter] -> parent group (Master: the endpoint)
        void Wire(Bus& bus, bool wantLowPass)
        {
            BusNodes& nodes = *bus.Nodes;
            const bool wantMeter = Metering && nodes.MeterReady;
            ma_node* parent = bus.Parent >= 0 ? BusInput(bus.Parent) : ma_engine_get_endpoint(&Engine);

            ma_node* last = &nodes.Group;
            if(wantLowPass)
            {
                ma_node_attach_output_bus(last, 0, &nodes.LowPass, 0);
                last = &nodes.LowPass;
            }
            else if(nodes.LowPassWired)
                ma_node_detach_output_bus(&nodes.LowPass, 0);
            if(wantMeter)
            {
                ma_node_attach_output_bus(last, 0, &nodes.Meter, 0);
                last = &nodes.Meter;
            }
            else if(nodes.MeterWired)
                ma_node_detach_output_bus(&nodes.Meter, 0);
            ma_node_attach_output_bus(last, 0, parent, 0);
            nodes.LowPassWired = wantLowPass;
            nodes.MeterWired = wantMeter;
        }

        bool EnsureMeter(BusNodes& nodes)
        {
            if(nodes.MeterReady)
                return true;
            ma_node_config config = ma_node_config_init();
            config.vtable = &METER_VTABLE;
            config.pInputChannels = &Channels;
            config.pOutputChannels = &Channels;
            nodes.Meter.Peak.store(0.0f, std::memory_order_relaxed);
            nodes.MeterReady = ma_node_init(ma_engine_get_node_graph(&Engine), &config, nullptr, &nodes.Meter) == MA_SUCCESS;
            return nodes.MeterReady;
        }

        bool EnsureLowPass(BusNodes& nodes, float cutoff)
        {
            if(nodes.LowPassReady)
                return true;
            const ma_lpf_node_config config = ma_lpf_node_config_init(Channels, SampleRate, cutoff, 2);
            nodes.LowPassReady = ma_lpf_node_init(ma_engine_get_node_graph(&Engine), &config, nullptr, &nodes.LowPass) == MA_SUCCESS;
            return nodes.LowPassReady;
        }

        // The base volume / cutoff a bus blends towards: the snapshot's entry, or the settings
        void SnapshotTarget(size_t busIndex, float& volume, float& lowPass) const
        {
            const AudioBusSettings& settings = Settings.Buses[busIndex];
            volume = settings.Volume;
            lowPass = settings.LowPassHz;
            if(SnapshotIndex < 0)
                return;
            for(const AudioSnapshotBus& entry : Settings.Snapshots[static_cast<size_t>(SnapshotIndex)].Buses)
            {
                if(entry.Bus == settings.ID)
                {
                    volume = entry.Volume;
                    lowPass = entry.LowPassHz;
                    return;
                }
            }
        }

        float SnapshotT() const { return SnapshotDuration > 0.0f ? std::min(SnapshotElapsed / SnapshotDuration, 1.0f) : 1.0f; }

        float BaseVolume(const Bus& bus) const { return bus.SnapFromVolume + (bus.SnapToVolume - bus.SnapFromVolume) * SnapshotT(); }

        // Cutoffs blend in log space: a sweep sounds even
        float BaseLowPass(const Bus& bus) const
        {
            const float t = SnapshotT();
            return std::exp(std::log(bus.SnapFromLowPass) + (std::log(bus.SnapToLowPass) - std::log(bus.SnapFromLowPass)) * t);
        }

        void BeginSnapshot(int snapshot, float seconds)
        {
            // Start the transition from where every bus is now (also mid way through another one)
            for(Bus& bus : Buses)
            {
                bus.SnapFromVolume = BaseVolume(bus);
                bus.SnapFromLowPass = BaseLowPass(bus);
            }
            SnapshotIndex = snapshot;
            SnapshotName = snapshot >= 0 ? Settings.Snapshots[static_cast<size_t>(snapshot)].Name : String(AudioSettings::DEFAULT_SNAPSHOT);
            for(size_t i = 0; i < Buses.size(); i++)
                SnapshotTarget(i, Buses[i].SnapToVolume, Buses[i].SnapToLowPass);
            SnapshotElapsed = 0.0f;
            SnapshotDuration = std::max(seconds, 0.0f);
        }

        void SetPauseReason(Bus& bus, AudioPauseReason reason, bool paused)
        {
            const uint8_t bit = static_cast<uint8_t>(reason);
            bus.PauseReasons = paused ? static_cast<uint8_t>(bus.PauseReasons | bit) : static_cast<uint8_t>(bus.PauseReasons & ~bit);
        }

        void ApplyGamePause()
        {
            for(size_t i = 0; i < Buses.size(); i++)
                SetPauseReason(Buses[i], AudioPauseReason::GAME, GamePaused && Settings.Buses[i].PausesWithGame);
        }

        void RecomputeSolo()
        {
            AnySolo = std::any_of(Buses.begin(), Buses.end(), [](const Bus& bus) { return bus.Solo; });
        }

        bool SoloGate(size_t index) const
        {
            if(!AnySolo)
                return true;
            const uint16_t id = Buses[index].ID;
            for(const Bus& other : Buses)
                if(other.Solo && (Settings.IsDescendant(id, other.ID) || Settings.IsDescendant(other.ID, id)))
                    return true;
            return false;
        }

        void UpdateBuses(float deltaTime)
        {
            for(size_t i = 0; i < Buses.size(); i++)
            {
                Bus& bus = Buses[i];
                if(bus.RuntimeDuration > 0.0f)
                {
                    bus.RuntimeElapsed += deltaTime;
                    const float t = std::min(bus.RuntimeElapsed / bus.RuntimeDuration, 1.0f);
                    bus.RuntimeVolume = bus.RuntimeFrom + (bus.RuntimeTarget - bus.RuntimeFrom) * t;
                    if(t >= 1.0f)
                        bus.RuntimeDuration = 0.0f;
                }
                const bool gate = SoloGate(i);
                bus.Gain = bus.Muted || !gate ? 0.0f : BaseVolume(bus) * bus.RuntimeVolume * DbToLinear(bus.DuckDb);
                bus.LowPassHz = BaseLowPass(bus);
            }

            for(size_t i = 0; i < Buses.size(); i++)
            {
                Bus& bus = Buses[i];
                BusNodes& nodes = *bus.Nodes;

                // Parents are walked per bus (at most MAX_BUSES deep, 16 buses): no ordering needed
                float effective = bus.Gain;
                bool paused = bus.PauseReasons != 0;
                for(int parent = bus.Parent, steps = 0; parent >= 0 && steps < static_cast<int>(AudioSettings::MAX_BUSES); steps++)
                {
                    const Bus& parentBus = Buses[static_cast<size_t>(parent)];
                    effective *= parentBus.Gain;
                    paused |= parentBus.PauseReasons != 0;
                    parent = parentBus.Parent;
                }
                bus.EffectiveGain = effective;
                bus.EffectivePaused = paused;

                if(std::fabs(bus.Gain - bus.AppliedGain) > 1.0e-4f)
                {
                    ma_sound_group_set_volume(&nodes.Group, bus.Gain);
                    bus.AppliedGain = bus.Gain;
                }

                const bool stopped = bus.PauseReasons != 0;
                if(stopped != bus.NodeStopped)
                {
                    // A stopped node isn't pulled: every sound under it freezes where it is, at no cost
                    if(stopped)
                        ma_sound_group_stop(&nodes.Group);
                    else
                        ma_sound_group_start(&nodes.Group);
                    bus.NodeStopped = stopped;
                }

                const bool wantLowPass = bus.LowPassHz < AudioSettings::MAX_LOW_PASS_HZ - 1.0f && EnsureLowPass(nodes, bus.LowPassHz);
                if(wantLowPass && std::fabs(bus.LowPassHz - bus.AppliedLowPass) > bus.AppliedLowPass * MIN_LOW_PASS_CHANGE)
                {
                    const ma_lpf_config config = ma_lpf_config_init(ma_format_f32, Channels, SampleRate, bus.LowPassHz, 2);
                    ma_lpf_node_reinit(&config, &nodes.LowPass);
                    bus.AppliedLowPass = bus.LowPassHz;
                }
                if(wantLowPass != nodes.LowPassWired)
                    Wire(bus, wantLowPass);
            }
        }

        void UpdateDucking(float deltaTime)
        {
            for(Bus& bus : Buses)
                bus.DuckDb = 0.0f;
            for(size_t r = 0; r < Settings.DuckRules.size(); r++)
            {
                const AudioDuckRule& rule = Settings.DuckRules[r];
                const int target = BusIndexOf(rule.Target);
                const int trigger = Settings.FindBusByID(rule.Trigger);
                const bool active = trigger >= 0 && Buses[static_cast<size_t>(trigger)].Voices > 0;

                // Linear in dB: attack/release are the times for the full AmountDb
                float& current = DuckRuleDb[r];
                const float goal = active ? rule.AmountDb : 0.0f;
                const float seconds = active ? rule.AttackSeconds : rule.ReleaseSeconds;
                const float step = seconds > 0.0f ? std::fabs(rule.AmountDb) * deltaTime / seconds : 1.0e6f;
                current = current < goal ? std::min(current + step, goal) : std::max(current - step, goal);

                float& duck = Buses[static_cast<size_t>(target)].DuckDb;
                duck = std::min(duck, current); // Several rules on one bus: the deepest wins
            }
        }

        void CountBusVoice(int busIndex)
        {
            for(int bus = busIndex, steps = 0; bus >= 0 && steps <= static_cast<int>(AudioSettings::MAX_BUSES); steps++)
            {
                Buses[static_cast<size_t>(bus)].Voices++;
                bus = Buses[static_cast<size_t>(bus)].Parent;
            }
        }

        void ClearMusicSlot(uint32_t index)
        {
            for(uint32_t& music : MusicSlots)
                if(music == index)
                    music = INVALID_SLOT;
            if(PreviewSlot == index)
                PreviewSlot = INVALID_SLOT;
        }

        void UpdateSlots(float deltaTime)
        {
            for(Bus& bus : Buses)
                bus.Voices = 0;
            VirtualVoices = 0;

            for(uint32_t i = 0; i < Slots.size(); i++)
            {
                Slot& slot = Slots[i];
                if(slot.Kind == SlotKind::FREE || slot.Kind == SlotKind::IDLE)
                    continue;

                ma_sound* sound = &slot.Data->Sound;
                if(slot.Releasing && !ma_sound_is_playing(sound))
                {
                    // A fade out finished
                    slot.Releasing = false;
                    switch(slot.Kind)
                    {
                        case SlotKind::ONESHOT: MakeIdle(slot); continue;
                        case SlotKind::MUSIC:
                        case SlotKind::PREVIEW:
                            ClearMusicSlot(i);
                            DestroySlot(i);
                            continue;
                        case SlotKind::SOURCE:
                            if(slot.State == AudioSoundState::STOPPED)
                                ma_sound_seek_to_pcm_frame(sound, 0);
                            break;
                        case SlotKind::FREE:
                        case SlotKind::IDLE: break;
                    }
                }

                if(slot.State == AudioSoundState::PLAYING && !slot.Releasing && ma_sound_at_end(sound))
                {
                    // Reached its end (never for looping sounds)
                    switch(slot.Kind)
                    {
                        case SlotKind::ONESHOT:
                            slot.Clip->mOneShotInstances--;
                            MakeIdle(slot);
                            continue;
                        case SlotKind::MUSIC:
                        case SlotKind::PREVIEW:
                            ClearMusicSlot(i);
                            DestroySlot(i);
                            continue;
                        case SlotKind::SOURCE:
                            slot.State = AudioSoundState::STOPPED;
                            RefreshVoice(slot);
                            break;
                        case SlotKind::FREE:
                        case SlotKind::IDLE: break;
                    }
                }

                const Bus& bus = Buses[static_cast<size_t>(slot.BusIndex)];
                if(slot.State == AudioSoundState::VIRTUAL)
                {
                    VirtualVoices++;
                    if(!bus.EffectivePaused)
                    {
                        // The playhead keeps moving while nobody hears it
                        slot.VirtualTime += deltaTime * slot.Pitch;
                        if(!slot.Looping && slot.Length > 0.0f && slot.VirtualTime >= slot.Length)
                        {
                            slot.State = AudioSoundState::STOPPED;
                            slot.VirtualTime = 0.0f;
                            slot.NeedsSeek = false;
                            ma_sound_seek_to_pcm_frame(sound, 0);
                        }
                    }
                }

                if(slot.FadeDuration > 0.0f)
                {
                    slot.FadeElapsed += deltaTime;
                    const float t = std::min(slot.FadeElapsed / slot.FadeDuration, 1.0f);
                    slot.Volume = slot.FadeFrom + (slot.FadeTarget - slot.FadeFrom) * t;
                    if(t >= 1.0f)
                        slot.FadeDuration = 0.0f;
                    ApplyVolume(slot);
                }

                const bool mixing = slot.State == AudioSoundState::PLAYING && !slot.Releasing && slot.Kind != SlotKind::PREVIEW;
                if(mixing && !bus.EffectivePaused)
                    CountBusVoice(slot.BusIndex);
            }
        }

        void UpdateVoices()
        {
            Voices = 0;
            for(Slot& slot : Slots)
            {
                if(slot.Kind == SlotKind::FREE || slot.Kind == SlotKind::IDLE)
                    continue;
                slot.Audibility = ComputeAudibility(slot);
                if(slot.HoldsVoice)
                    Voices++;
            }

            // Inaudible loops (out of range on a linear falloff, muted bus) give their voice to sounds someone hears
            for(Slot& slot : Slots)
            {
                if(slot.HoldsVoice && slot.Kind == SlotKind::SOURCE && slot.Looping && slot.Audibility < INAUDIBLE && !Buses[static_cast<size_t>(slot.BusIndex)].EffectivePaused)
                    Virtualize(slot);
            }

            // The limit went down (settings): the weakest voices go
            const Uint maxVoices = static_cast<Uint>(Settings.GetMaxVoices());
            while(Voices > maxVoices)
            {
                const int lowest = FindLowestVoice();
                if(lowest < 0)
                    break;
                Steal(Slots[static_cast<size_t>(lowest)]);
            }

            if(Voices >= maxVoices || VirtualVoices == 0)
                return;

            // Free voices: the most important virtual sounds get them back
            Scratch.clear();
            for(uint32_t i = 0; i < Slots.size(); i++)
            {
                const Slot& slot = Slots[i];
                if(slot.State == AudioSoundState::VIRTUAL && !slot.Releasing && slot.Audibility >= AUDIBLE_AGAIN && !Buses[static_cast<size_t>(slot.BusIndex)].EffectivePaused)
                    Scratch.push_back(i);
            }
            const size_t revive = std::min<size_t>(Scratch.size(), maxVoices - Voices);
            std::partial_sort(Scratch.begin(), Scratch.begin() + static_cast<std::ptrdiff_t>(revive), Scratch.end(), [this](uint32_t a, uint32_t b) {
                const Slot& slotA = Slots[a];
                const Slot& slotB = Slots[b];
                return slotA.Priority != slotB.Priority ? slotA.Priority > slotB.Priority : slotA.Audibility > slotB.Audibility;
                              });
            for(size_t i = 0; i < revive; i++)
                StartVoice(Slots[Scratch[i]], REVIVE_FADE_MS);
        }

        void StopSource(Slot& slot, float fadeSeconds)
        {
            ma_sound* sound = &slot.Data->Sound;
            slot.FadeDuration = 0.0f;
            if(slot.State == AudioSoundState::PLAYING && !slot.Releasing && fadeSeconds > 0.0f)
            {
                ma_sound_stop_with_fade_in_milliseconds(sound, static_cast<ma_uint64>(fadeSeconds * 1000.0f));
                slot.Releasing = true; // Rewound once the fade is done
            }
            else
            {
                ma_sound_stop(sound);
                ma_sound_seek_to_pcm_frame(sound, 0);
                slot.Releasing = false;
            }
            slot.State = AudioSoundState::STOPPED;
            slot.NeedsSeek = false;
            slot.VirtualTime = 0.0f;
            RefreshVoice(slot);
        }

        // Music decks and the preview: no voice, stopped = released once the fade is done
        void ReleaseStream(uint32_t& index, float fadeSeconds)
        {
            if(index == INVALID_SLOT)
                return;
            Slot& slot = Slots[index];
            if(fadeSeconds > 0.0f && slot.State == AudioSoundState::PLAYING && ma_sound_is_playing(&slot.Data->Sound))
            {
                if(!slot.Releasing)
                    ma_sound_stop_with_fade_in_milliseconds(&slot.Data->Sound, static_cast<ma_uint64>(fadeSeconds * 1000.0f));
                slot.Releasing = true;
                slot.State = AudioSoundState::STOPPED;
                return; // UpdateSlots destroys it and clears the index
            }
            const uint32_t slotIndex = index;
            index = INVALID_SLOT;
            DestroySlot(slotIndex);
        }

        uint32_t StartStream(const Ref<Audio>& clip, int busIndex, bool looping, float volume, float startTime, float fadeSeconds, SlotKind kind, ma_node* attachment = nullptr)
        {
            const uint32_t index = AllocateSlot();
            Slot& slot = Slots[index];
            if(!InitSound(slot, clip, true, false, looping, busIndex, attachment))
            {
                FreeSlots.push_back(index);
                return INVALID_SLOT;
            }
            slot.Kind = kind;
            slot.Priority = 255;
            slot.Volume = volume;
            slot.Pitch = 1.0f;
            ApplyVolume(slot);
            if(startTime > 0.0f)
                ma_sound_seek_to_second(&slot.Data->Sound, startTime);
            StartVoice(slot, static_cast<ma_uint64>(std::max(fadeSeconds, 0.0f) * 1000.0f));
            return index;
        }
    };
}