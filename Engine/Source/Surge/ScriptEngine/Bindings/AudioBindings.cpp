// Copyright (c) - SurgeTechnologies - All rights reserved
#include "AudioBindings.hpp"
#include "BindingUtils.hpp"
#include "Surge/ScriptEngine/Lua.hpp"
#include "Surge/Core/Core.hpp"
#include "Surge/Asset/AssetManager.hpp"
#include "Surge/Audio/Audio.hpp"
#include "Surge/Audio/AudioEngine.hpp"
#include "Surge/ECS/Components/Components.hpp"
#include <algorithm>
#include <array>
#include <string_view>

namespace Surge::ScriptBinding
{
    namespace
    {
        AudioEngine& Engine() { return *Core::GetAudioEngine(); }

        // Path -> AssetID without a String per call: footsteps call PlayOneShot with the same few literals every frame. Direct mapped, keyed on
        // the FNV-1a of the path, emptied when the registry changes (an import, a rename)
        struct PathCache
        {
            struct Entry
            {
                uint64_t Hash = 0;
                String Path;
                AssetID ID = AssetID::INVALID;
            };
            static constexpr size_t SIZE = 64;
            std::array<Entry, SIZE> Entries;
            uint64_t RegistryVersion = ~0ull;

            AssetID Find(std::string_view path)
            {
                AssetManager* assetManager = Core::GetAssetManager();
                if(assetManager->GetRegistryVersion() != RegistryVersion)
                {
                    Entries.fill(Entry());
                    RegistryVersion = assetManager->GetRegistryVersion();
                }

                uint64_t hash = 14695981039346656037ull;
                for(const char c : path)
                    hash = (hash ^ static_cast<uint8_t>(c)) * 1099511628211ull;

                Entry& entry = Entries[hash % SIZE];
                if(entry.Hash == hash && entry.Path == path)
                    return entry.ID;
                entry.Hash = hash;
                entry.Path.assign(path);
                entry.ID = assetManager->GetIDFromPath(entry.Path);
                return entry.ID;
            }
        };
        PathCache sPathCache;

        Ref<Audio> LoadClip(std::string_view path)
        {
            const AssetID id = sPathCache.Find(path);
            AssetManager* assetManager = Core::GetAssetManager();
            if(!id.IsValid() || assetManager->GetMetadata(id).Type != AssetType::AUDIO)
            {
                Log<Severity::Warn>("[Audio] '{}' is not an audio asset (paths are relative to the Assets folder)", path);
                return nullptr;
            }
            if(Ref<Audio> loaded = assetManager->GetLoaded<Audio>(id))
                return loaded;
            return assetManager->Load<Audio>(id);
        }

        // Bus name -> ID, -1 (with a warning) when no bus has that name
        int BusID(std::string_view name)
        {
            const AudioSettings& settings = Engine().GetSettings();
            const int index = settings.FindBus(name);
            if(index < 0)
            {
                Log<Severity::Warn>("[Audio] No mixer bus named '{}' (Audio Mixer panel)", name);
                return -1;
            }
            return settings.Buses[static_cast<size_t>(index)].ID;
        }

        int BusIndex(std::string_view name)
        {
            const int index = Engine().FindBus(name);
            if(index < 0)
                Log<Severity::Warn>("[Audio] No mixer bus named '{}' (Audio Mixer panel)", name);
            return index;
        }

        AudioHandle HandleFromLua(int64_t handle) { return AudioHandle::Unpack(static_cast<uint64_t>(handle)); }

        sol::object HandleToLua(sol::this_state s, AudioHandle handle)
        {
            return handle.IsValid() ? sol::make_object(s, static_cast<int64_t>(handle.Pack())) : sol::make_object(s, sol::lua_nil);
        }

        // Audio.PlayOneShot options (a table scripts keep and reuse, D2)
        void ReadOneShotOptions(const sol::table& options, AudioOneShotDesc& desc)
        {
            if(sol::optional<std::string_view> bus = options.get<sol::optional<std::string_view>>("Bus"))
            {
                const int id = BusID(*bus);
                if(id >= 0)
                    desc.Bus = static_cast<uint16_t>(id);
            }
            desc.Volume = options.get_or("Volume", desc.Volume);
            desc.Pitch = options.get_or("Pitch", desc.Pitch);
            desc.VolumeVariance = std::clamp(options.get_or("VolumeVariance", 0.0f), 0.0f, 1.0f);
            desc.PitchVariance = std::clamp(options.get_or("PitchVariance", 0.0f), 0.0f, 1.0f);
            desc.Priority = static_cast<uint8_t>(std::clamp(options.get_or("Priority", 128), 0, 255));
            desc.MinDistance = options.get_or("MinDistance", desc.MinDistance);
            desc.MaxDistance = options.get_or("MaxDistance", desc.MaxDistance);
            desc.Attenuation = options.get_or("Attenuation", desc.Attenuation);
        }

        // Clips = { "a.wav", "b.wav" }: one at random per shot (footstep variations)
        std::string_view PickClip(std::string_view path, const sol::table* options)
        {
            if(!options)
                return path;
            const sol::optional<sol::table> clips = options->get<sol::optional<sol::table>>("Clips");
            if(!clips)
                return path;
            const size_t count = clips->size();
            if(count == 0)
                return path;
            static uint32_t sState = 0x2545F491u;
            sState ^= sState << 13;
            sState ^= sState >> 17;
            sState ^= sState << 5;
            return clips->get_or<std::string_view>(static_cast<int>(sState % count) + 1, path);
        }

        AudioHandle PlayOneShotAt(std::string_view path, const glm::vec3* position, const sol::table* options)
        {
            AudioOneShotDesc desc;
            if(options)
                ReadOneShotOptions(*options, desc);
            if(position)
            {
                desc.Spatialized = true;
                desc.Position = *position;
            }
            Ref<Audio> clip = LoadClip(PickClip(path, options));
            return clip ? Engine().PlayOneShot(clip, desc) : AudioHandle();
        }

        void BindAudioTable(sol::state_view& lua)
        {
            sol::table audio = lua.create_named_table("Audio");

            // PlayOneShot(path, position?, options?) and PlayOneShot(path, options): the position decides 2D/3D
            audio.set_function("PlayOneShot", [](std::string_view path, sol::object second, sol::object third, sol::this_state s) {
                const glm::vec3* position = nullptr;
                const sol::table* options = nullptr;
                sol::table optionsTable;
                if(second.is<glm::vec3>())
                    position = &second.as<const glm::vec3&>();
                else if(second.get_type() == sol::type::table)
                {
                    optionsTable = second.as<sol::table>();
                    options = &optionsTable;
                }
                if(!options && third.get_type() == sol::type::table)
                {
                    optionsTable = third.as<sol::table>();
                    options = &optionsTable;
                }
                return HandleToLua(s, PlayOneShotAt(path, position, options));
            });
            audio.set_function("Stop", [](int64_t handle, sol::optional<float> fade) { Engine().Stop(HandleFromLua(handle), fade.value_or(0.0f)); });
            audio.set_function("IsPlaying", [](int64_t handle) { return Engine().GetState(HandleFromLua(handle)) == AudioSoundState::PLAYING; });
            audio.set_function("SetVolume", [](int64_t handle, float volume, sol::optional<float> fade) { Engine().FadeTo(HandleFromLua(handle), volume, fade.value_or(0.0f)); });
            audio.set_function("Preload", [](std::string_view path) {
                Ref<Audio> clip = LoadClip(path);
                return clip && Engine().Preload(*clip.Raw());
            });

            audio.set_function("PlayMusic", [](std::string_view path, sol::optional<float> fade, sol::optional<sol::table> options) {
                Ref<Audio> clip = LoadClip(path);
                if(!clip)
                    return;
                AudioMusicDesc desc;
                if(options)
                {
                    desc.Volume = options->get_or("Volume", desc.Volume);
                    desc.Loop = options->get_or("Loop", desc.Loop);
                    desc.StartTime = std::max(options->get_or("StartTime", 0.0f), 0.0f);
                    if(sol::optional<std::string_view> bus = options->get<sol::optional<std::string_view>>("Bus"))
                    {
                        const int id = BusID(*bus);
                        if(id >= 0)
                            desc.Bus = static_cast<uint16_t>(id);
                    }
                }
                Engine().PlayMusic(clip, desc, fade.value_or(1.0f));
            });
            audio.set_function("StopMusic", [](sol::optional<float> fade) { Engine().StopMusic(fade.value_or(1.0f)); });
            audio.set_function("GetMusic", [](sol::this_state s) -> sol::object {
                const Audio* clip = Engine().GetMusicClip();
                if(!clip)
                    return sol::make_object(s, sol::lua_nil);
                return sol::make_object(s, Core::GetAssetManager()->GetMetadata(clip->GetID()).RelativePath);
            });

            audio.set_function("SetBusVolume", [](std::string_view bus, float volume, sol::optional<float> fade) { Engine().SetBusVolume(BusIndex(bus), volume, fade.value_or(0.0f)); });
            audio.set_function("GetBusVolume", [](std::string_view bus) { return Engine().GetBusVolume(BusIndex(bus)); });
            audio.set_function("SetBusMuted", [](std::string_view bus, bool muted) { Engine().SetBusMuted(BusIndex(bus), muted); });
            audio.set_function("IsBusMuted", [](std::string_view bus) { return Engine().IsBusMuted(BusIndex(bus)); });
            audio.set_function("PauseBus", [](std::string_view bus, sol::optional<bool> paused) { Engine().SetBusPaused(BusIndex(bus), AudioPauseReason::SCRIPT, paused.value_or(true)); });
            audio.set_function("IsBusPaused", [](std::string_view bus) { return Engine().IsBusPaused(BusIndex(bus)); });
            audio.set_function("SetPaused", [](bool paused) { Engine().SetGamePaused(paused); });
            audio.set_function("IsPaused", []() { return Engine().IsGamePaused(); });
            audio.set_function("SetSnapshot", [](std::string_view name, sol::optional<float> seconds) {
                const bool found = Engine().SetSnapshot(name, seconds.value_or(0.5f));
                if(!found)
                    Log<Severity::Warn>("[Audio] No snapshot named '{}' (Audio Mixer panel)", name);
                return found;
            });
            audio.set_function("GetSnapshot", []() -> const String& { return Engine().GetSnapshot(); });
            audio.set_function("GetVoiceCount", []() { return Engine().GetStats().Voices; });
            audio.set_function("GetMaxVoices", []() { return Engine().GetSettings().GetMaxVoices(); });
        }

        void BindAudioSource(sol::state_view& lua)
        {
            lua.new_usertype<AudioSourceComponent>("AudioSourceComponent", sol::no_constructor,
                "Active", BIND_PROP(AudioSourceComponent, Active),
                "PlayOnAwake", BIND_PROP(AudioSourceComponent, PlayOnAwake),
                "IsSpatialized", BIND_PROP(AudioSourceComponent, IsSpatialized),
                "IsStreaming", BIND_PROP(AudioSourceComponent, IsStreaming),
                // Values are pushed to the sound by the scene after the scripts ran: a change is heard this frame
                "Volume", BIND_PROP(AudioSourceComponent, Volume),
                "Pitch", BIND_PROP(AudioSourceComponent, Pitch),
                "Loop", BIND_PROP(AudioSourceComponent, Loop),
                "Pan", BIND_PROP(AudioSourceComponent, Pan),
                "Priority", BIND_PROP(AudioSourceComponent, Priority),
                "FadeInSeconds", BIND_PROP(AudioSourceComponent, FadeInSeconds),
                "MinDistance", BIND_PROP(AudioSourceComponent, MinDistance),
                "MaxDistance", BIND_PROP(AudioSourceComponent, MaxDistance),
                "Attenuation", BIND_PROP(AudioSourceComponent, Attenuation),
                "Bus", sol::property(
                    [](AudioSourceComponent& c) -> String {
                        const AudioSettings& settings = Engine().GetSettings();
                        const int index = settings.FindBusByID(static_cast<uint16_t>(std::clamp(c.Bus, 0, 0xFFFF)));
                        return index >= 0 ? settings.Buses[static_cast<size_t>(index)].Name : String(AudioSettings::GetBuiltinName(AudioSettings::SFX));
                    },
                    [](AudioSourceComponent& c, std::string_view name) {
                        const int id = BusID(name);
                        if(id >= 0)
                            c.Bus = id;
                    }),
                "IsPlaying", sol::property([](AudioSourceComponent& c) {
                    const AudioSoundState state = Engine().GetState(c.Runtime.Sound);
                    return c.Runtime.PendingPlay || state == AudioSoundState::PLAYING || state == AudioSoundState::VIRTUAL;
                }),
                "IsVirtual", sol::property([](AudioSourceComponent& c) { return Engine().GetState(c.Runtime.Sound) == AudioSoundState::VIRTUAL; }),
                "Time", sol::property([](AudioSourceComponent& c) { return Engine().GetCursor(c.Runtime.Sound); }),
                "Length", sol::property([](AudioSourceComponent& c) { return Engine().GetLength(c.Runtime.Sound); }),
                "Play", [](AudioSourceComponent& c, sol::optional<float> fade) {
                    if(!c.Active)
                        return;
                    const float fadeSeconds = fade.value_or(c.FadeInSeconds);
                    if(c.Runtime.Sound.IsValid())
                    {
                        Engine().Play(c.Runtime.Sound, fadeSeconds);
                        return;
                    }
                    // No sound yet (created this frame, clip just set): the scene starts it once it built it
                    c.Runtime.PendingPlay = true;
                    c.Runtime.PendingFade = fadeSeconds;
                },
                "Stop", [](AudioSourceComponent& c, sol::optional<float> fade) {
                    c.Runtime.PendingPlay = false;
                    Engine().Stop(c.Runtime.Sound, fade.value_or(0.0f));
                },
                "Pause", [](AudioSourceComponent& c) { Engine().Pause(c.Runtime.Sound); },
                "Resume", [](AudioSourceComponent& c) { Engine().Resume(c.Runtime.Sound); },
                "FadeTo", [](AudioSourceComponent& c, float volume, float seconds) {
                    c.Volume = std::clamp(volume, 0.0f, 2.0f); // Where it ends: the scene's per frame push doesn't cancel the fade
                    Engine().FadeTo(c.Runtime.Sound, c.Volume, seconds);
                },
                "Seek", [](AudioSourceComponent& c, float seconds) { Engine().Seek(c.Runtime.Sound, seconds); },
                // A one-shot with this source's settings at its position: overlapping hits from one emitter
                "PlayOneShot", [](AudioSourceComponent& c, sol::optional<std::string_view> path, sol::optional<float> volumeScale, sol::this_state s) {
                    Ref<Audio> clip;
                    if(path)
                        clip = LoadClip(*path);
                    else if(c.AudioClip && c.AudioClip->GetAssetType() == AssetType::AUDIO)
                        clip = c.AudioClip.As<Audio>();
                    if(!clip)
                        return HandleToLua(s, AudioHandle());
                    AudioOneShotDesc desc;
                    desc.Bus = static_cast<uint16_t>(std::clamp(c.Bus, 0, 0xFFFF));
                    desc.Priority = static_cast<uint8_t>(std::clamp(c.Priority, 0, 255));
                    desc.Volume = c.Volume * volumeScale.value_or(1.0f);
                    desc.Pitch = c.Pitch;
                    desc.Spatialized = c.IsSpatialized;
                    desc.Position = c.Runtime.AppliedPosition;
                    desc.MinDistance = c.MinDistance;
                    desc.MaxDistance = c.MaxDistance;
                    desc.Attenuation = c.Attenuation;
                    return HandleToLua(s, Engine().PlayOneShot(clip, desc));
                },
                "SetAudioClip", [](AudioSourceComponent& c, std::string_view path) {
                    if(Ref<Audio> clip = LoadClip(path))
                        c.AudioClip = clip;
                },
                STRICT_READ(AudioSourceComponent));
        }
    } // namespace

    void BindAudio(void* luaState)
    {
        sol::state_view& lua = *static_cast<sol::state_view*>(luaState);
        lua.new_enum("AttenuationModel",
                     "NONE", AttenuationModel::NONE,
                     "INVERSE_DISTANCE", AttenuationModel::INVERSE_DISTANCE,
                     "LINEAR_DISTANCE", AttenuationModel::LINEAR_DISTANCE,
                     "EXPONENTIAL_DISTANCE", AttenuationModel::EXPONENTIAL_DISTANCE);
        BindAudioSource(lua);
        BindAudioTable(lua);
    }
}
