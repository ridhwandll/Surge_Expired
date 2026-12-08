// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/String.hpp"
#include "Surge/Core/Vector.hpp"
#include <cstdint>
#include <string_view>

namespace Surge
{
    // One mixer bus. Built-in buses keep their IDs and names (Lua and the Editor look them up by name), custom ones get IDs from
    // FIRST_CUSTOM_ID up, never reused: components store the ID, so renaming or reordering a bus never breaks a scene
    struct AudioBusSettings
    {
        String Name;
        uint16_t ID = 0;
        uint16_t Parent = 0;        // Bus ID it mixes into. Master (0) is the root, its own parent
        float Volume = 1.0f;        // Linear gain (the Mixer shows dB), up to AudioSettings::MAX_BUS_VOLUME
        float LowPassHz = 20000.0f; // At MAX_LOW_PASS_HZ the bus has no filter in the graph
        bool Muted = false;
        bool PausesWithGame = true; // Audio.SetPaused(true) freezes it (Master never: it would freeze the UI too)
    };

    // Ducks Target while a voice plays on Trigger (or under it): music under voice lines
    struct AudioDuckRule
    {
        uint16_t Target = 1;  // MUSIC
        uint16_t Trigger = 4; // VOICE
        float AmountDb = -10.0f;
        float AttackSeconds = 0.1f;
        float ReleaseSeconds = 0.6f;
    };

    // A snapshot's value for one bus, buses it doesn't list keep their settings values
    struct AudioSnapshotBus
    {
        uint16_t Bus = 0;
        float Volume = 1.0f;
        float LowPassHz = 20000.0f;
    };

    struct AudioSnapshot
    {
        String Name;
        Vector<AudioSnapshotBus> Buses;
    };

    // Project wide (saved in the .surgeproj, cooked into Project.rPROJ by the export), applied with AudioEngine::ApplySettings
    struct AudioSettings
    {
        static constexpr uint16_t MASTER = 0;
        static constexpr uint16_t MUSIC = 1;
        static constexpr uint16_t SFX = 2;
        static constexpr uint16_t UI = 3;
        static constexpr uint16_t VOICE = 4;
        static constexpr uint16_t BUILTIN_COUNT = 5;
        static constexpr uint16_t FIRST_CUSTOM_ID = 16;

        static constexpr uint32_t MAX_BUSES = 16;
        static constexpr uint32_t MAX_DUCK_RULES = 8;
        static constexpr uint32_t MAX_SNAPSHOTS = 8;
        static constexpr int MIN_VOICES = 8;
        static constexpr int MAX_VOICES = 128;
        static constexpr int MAX_INSTANCES_PER_CLIP = 32;
        static constexpr float MAX_REPEAT_GUARD_MS = 500.0f;
        static constexpr float MAX_BUS_VOLUME = 2.0f; // +6 dB
        static constexpr float MIN_LOW_PASS_HZ = 100.0f;
        static constexpr float MAX_LOW_PASS_HZ = 20000.0f;
        static constexpr float MIN_DUCK_DB = -60.0f;
        static constexpr const char* DEFAULT_SNAPSHOT = "Default"; // The bus settings themselves

        Vector<AudioBusSettings> Buses; // Mixer strip order: the built-ins first
        Vector<AudioDuckRule> DuckRules;
        Vector<AudioSnapshot> Snapshots;
        int MaxVoicesMobile = 32;   // Sounds mixing at once on Android, the rest wait as virtual voices
        int MaxVoicesDesktop = 64;
        int MaxInstancesPerClip = 4; // One-shots of one clip playing at once: a new one replaces the oldest
        float RepeatGuardMs = 40.0f; // A one-shot of a clip that started less than this ago is dropped
        uint16_t NextBusID = FIRST_CUSTOM_ID;

        AudioSettings(); // The five built-in buses

        int GetMaxVoices() const;
        int FindBus(std::string_view name) const; // Index into Buses, -1 when no bus has that name
        int FindBusByID(uint16_t id) const;       // Index into Buses, -1
        int FindSnapshot(std::string_view name) const;
        bool IsDescendant(uint16_t bus, uint16_t ancestor) const; // bus == ancestor counts

        // Brings anything loaded from a file in range: missing built-ins come back, unknown parents/rules/snapshot entries are fixed or
        // dropped, values clamped, so the AudioEngine can trust every ID and parent chain (it always ends at Master)
        void Sanitize();

        static bool IsBuiltin(uint16_t id) { return id < BUILTIN_COUNT; }
        static const char* GetBuiltinName(uint16_t id);
    };

} // namespace Surge
