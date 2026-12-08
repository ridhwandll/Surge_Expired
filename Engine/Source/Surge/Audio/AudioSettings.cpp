// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Surge/Audio/AudioSettings.hpp"
#include "Surge/Core/Defines.hpp"
#include <algorithm>
#include <array>
#include <format>

namespace Surge
{
    namespace
    {
        constexpr std::array<const char*, AudioSettings::BUILTIN_COUNT> BUILTIN_NAMES = { "Master", "Music", "SFX", "UI", "Voice" };
        // Music and UI keep playing under a pause menu, gameplay sounds freeze
        constexpr std::array<bool, AudioSettings::BUILTIN_COUNT> BUILTIN_PAUSES_WITH_GAME = { false, false, true, false, true };
    }

    AudioSettings::AudioSettings()
    {
        Buses.reserve(BUILTIN_COUNT);
        for(uint16_t id = 0; id < BUILTIN_COUNT; id++)
        {
            AudioBusSettings& bus = Buses.emplace_back();
            bus.Name = BUILTIN_NAMES[id];
            bus.ID = id;
            bus.Parent = MASTER;
            bus.PausesWithGame = BUILTIN_PAUSES_WITH_GAME[id];
        }
    }

    const char* AudioSettings::GetBuiltinName(uint16_t id)
    {
        SG_ASSERT(IsBuiltin(id), "[Audio] GetBuiltinName takes a built-in bus ID");
        return BUILTIN_NAMES[id];
    }

    int AudioSettings::GetMaxVoices() const
    {
#ifdef SURGE_PLATFORM_ANDROID
        return MaxVoicesMobile;
#else
        return MaxVoicesDesktop;
#endif
    }

    int AudioSettings::FindBus(std::string_view name) const
    {
        for(size_t i = 0; i < Buses.size(); i++)
            if(Buses[i].Name == name)
                return static_cast<int>(i);
        return -1;
    }

    int AudioSettings::FindBusByID(uint16_t id) const
    {
        for(size_t i = 0; i < Buses.size(); i++)
            if(Buses[i].ID == id)
                return static_cast<int>(i);
        return -1;
    }

    int AudioSettings::FindSnapshot(std::string_view name) const
    {
        for(size_t i = 0; i < Snapshots.size(); i++)
            if(Snapshots[i].Name == name)
                return static_cast<int>(i);
        return -1;
    }

    bool AudioSettings::IsDescendant(uint16_t bus, uint16_t ancestor) const
    {
        // Sanitized chains end at Master within MAX_BUSES steps
        for(uint32_t step = 0; step <= MAX_BUSES; step++)
        {
            if(bus == ancestor)
                return true;
            const int index = FindBusByID(bus);
            if(index < 0 || bus == MASTER)
                return false;
            bus = Buses[static_cast<size_t>(index)].Parent;
        }
        return false;
    }

    void AudioSettings::Sanitize()
    {
        // Unique IDs, the first occurrence wins
        Vector<AudioBusSettings> buses;
        buses.reserve(std::min<size_t>(Buses.size() + BUILTIN_COUNT, MAX_BUSES));
        for(uint16_t id = 0; id < BUILTIN_COUNT; id++) // Built-ins first, in ID order, recreated when missing
        {
            const int index = FindBusByID(id);
            AudioBusSettings& bus = buses.emplace_back(index >= 0 ? Buses[static_cast<size_t>(index)] : AudioBusSettings());
            bus.ID = id;
            bus.Name = BUILTIN_NAMES[id];
            if(index < 0)
                bus.PausesWithGame = BUILTIN_PAUSES_WITH_GAME[id];
        }
        for(const AudioBusSettings& bus : Buses)
        {
            if(buses.size() >= MAX_BUSES)
                break;
            const bool taken = std::any_of(buses.begin(), buses.end(), [&bus](const AudioBusSettings& other) { return other.ID == bus.ID; });
            if(!IsBuiltin(bus.ID) && bus.ID >= FIRST_CUSTOM_ID && !taken)
                buses.push_back(bus);
        }
        Buses = std::move(buses);

        uint16_t highestID = 0;
        for(size_t i = 0; i < Buses.size(); i++)
        {
            AudioBusSettings& bus = Buses[i];
            highestID = std::max(highestID, bus.ID);
            bus.Volume = std::clamp(bus.Volume, 0.0f, MAX_BUS_VOLUME);
            bus.LowPassHz = std::clamp(bus.LowPassHz, MIN_LOW_PASS_HZ, MAX_LOW_PASS_HZ);

            if(bus.ID == MASTER)
            {
                bus.Parent = MASTER;
                bus.PausesWithGame = false;
                continue;
            }
            if(bus.Parent == bus.ID || FindBusByID(bus.Parent) < 0)
                bus.Parent = MASTER;

            // Custom names: unique and not empty (Lua finds buses by name)
            if(!IsBuiltin(bus.ID))
            {
                if(bus.Name.empty())
                    bus.Name = std::format("Bus {}", bus.ID);
                for(size_t j = 0; j < i; j++)
                {
                    if(Buses[j].Name == bus.Name)
                    {
                        bus.Name = std::format("{} {}", bus.Name, bus.ID);
                        break;
                    }
                }
            }
        }

        // A parent chain that doesn't reach Master (a cycle) is cut there
        for(AudioBusSettings& bus : Buses)
        {
            uint16_t current = bus.Parent;
            uint32_t steps = 0;
            while(current != MASTER && steps++ < MAX_BUSES)
                current = Buses[static_cast<size_t>(FindBusByID(current))].Parent;
            if(current != MASTER)
                bus.Parent = MASTER;
        }
        if(highestID < 0xFFFF)
            NextBusID = std::max<uint16_t>(std::max<uint16_t>(NextBusID, FIRST_CUSTOM_ID), static_cast<uint16_t>(highestID + 1));

        if(DuckRules.size() > MAX_DUCK_RULES)
            DuckRules.resize(MAX_DUCK_RULES);
        std::erase_if(DuckRules, [this](const AudioDuckRule& rule) { return rule.Target == rule.Trigger || rule.Target == MASTER || FindBusByID(rule.Target) < 0 || FindBusByID(rule.Trigger) < 0; });
        for(AudioDuckRule& rule : DuckRules)
        {
            rule.AmountDb = std::clamp(rule.AmountDb, MIN_DUCK_DB, 0.0f);
            rule.AttackSeconds = std::clamp(rule.AttackSeconds, 0.0f, 10.0f);
            rule.ReleaseSeconds = std::clamp(rule.ReleaseSeconds, 0.0f, 10.0f);
        }

        if(Snapshots.size() > MAX_SNAPSHOTS)
            Snapshots.resize(MAX_SNAPSHOTS);
        for(size_t i = 0; i < Snapshots.size(); i++)
        {
            AudioSnapshot& snapshot = Snapshots[i];
            if(snapshot.Name.empty() || snapshot.Name == DEFAULT_SNAPSHOT)
                snapshot.Name = std::format("Snapshot {}", i + 1);
            for(size_t j = 0; j < i; j++)
            {
                if(Snapshots[j].Name == snapshot.Name)
                {
                    snapshot.Name = std::format("{} {}", snapshot.Name, i + 1);
                    break;
                }
            }

            Vector<AudioSnapshotBus>& entries = snapshot.Buses;
            for(size_t e = 0; e < entries.size();)
            {
                const bool duplicate = std::any_of(entries.begin(), entries.begin() + static_cast<std::ptrdiff_t>(e), [&](const AudioSnapshotBus& other) { return other.Bus == entries[e].Bus; });
                if(duplicate || FindBusByID(entries[e].Bus) < 0)
                {
                    entries.erase(entries.begin() + static_cast<std::ptrdiff_t>(e));
                    continue;
                }
                entries[e].Volume = std::clamp(entries[e].Volume, 0.0f, MAX_BUS_VOLUME);
                entries[e].LowPassHz = std::clamp(entries[e].LowPassHz, MIN_LOW_PASS_HZ, MAX_LOW_PASS_HZ);
                e++;
            }
        }

        MaxVoicesMobile = std::clamp(MaxVoicesMobile, MIN_VOICES, MAX_VOICES);
        MaxVoicesDesktop = std::clamp(MaxVoicesDesktop, MIN_VOICES, MAX_VOICES);
        MaxInstancesPerClip = std::clamp(MaxInstancesPerClip, 1, MAX_INSTANCES_PER_CLIP);
        RepeatGuardMs = std::clamp(RepeatGuardMs, 0.0f, MAX_REPEAT_GUARD_MS);
    }

} // namespace Surge
