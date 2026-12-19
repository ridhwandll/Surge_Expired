// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Asset/SourceIO/ProjectSourceIO.hpp"
#include "Surge/Utility/Filesystem.hpp"
#include <json/json.hpp>
#include <algorithm>
#include <type_traits>

namespace Surge
{
    static nlohmann::json PhysicsToJson(const PhysicsSettings& settings)
    {
        nlohmann::json out;
        out["Gravity"] = { settings.Gravity.x, settings.Gravity.y, settings.Gravity.z };
        out["FixedRate"] = settings.FixedRate;
        out["CollisionSubsteps"] = settings.CollisionSubsteps;
        out["MaxBodies"] = settings.MaxBodies;
        out["MobileClothVertices"] = settings.MobileClothVertices;
        out["DesktopClothVertices"] = settings.DesktopClothVertices;
        out["Layers"] = settings.LayerNames;
        out["CollisionMatrix"] = settings.CollisionMatrix;
        return out;
    }

    // Missing or mistyped entries keep their defaults: projects saved before physics settings existed load unchanged
    static void PhysicsFromJson(const nlohmann::json& in, PhysicsSettings& settings)
    {
        const auto gravity = in.find("Gravity");
        if(gravity != in.end() && gravity->is_array() && gravity->size() == 3)
            settings.Gravity = { (*gravity)[0].get<float>(), (*gravity)[1].get<float>(), (*gravity)[2].get<float>() };

        settings.FixedRate = std::clamp(in.value("FixedRate", settings.FixedRate), PhysicsSettings::MIN_FIXED_RATE, PhysicsSettings::MAX_FIXED_RATE);
        settings.CollisionSubsteps = std::clamp(in.value("CollisionSubsteps", settings.CollisionSubsteps), 1, PhysicsSettings::MAX_SUBSTEPS);
        settings.MaxBodies = std::clamp(in.value("MaxBodies", settings.MaxBodies), PhysicsSettings::MIN_BODIES, PhysicsSettings::MAX_BODIES);
        settings.MobileClothVertices = std::clamp(in.value("MobileClothVertices", settings.MobileClothVertices), 0, PhysicsSettings::MAX_CLOTH_VERTICES);
        settings.DesktopClothVertices = std::clamp(in.value("DesktopClothVertices", settings.DesktopClothVertices), 0, PhysicsSettings::MAX_CLOTH_VERTICES);

        const auto layers = in.find("Layers");
        if(layers != in.end() && layers->is_array())
            for(size_t i = 1; i < std::min(layers->size(), settings.LayerNames.size()); i++) // Layer 0 stays "Default"
                if((*layers)[i].is_string())
                    settings.LayerNames[i] = (*layers)[i].get<String>();

        const auto matrix = in.find("CollisionMatrix");
        if(matrix != in.end() && matrix->is_array())
            for(size_t i = 0; i < std::min(matrix->size(), settings.CollisionMatrix.size()); i++)
                if((*matrix)[i].is_number_unsigned())
                    settings.CollisionMatrix[i] = (*matrix)[i].get<uint16_t>();
    }

    // Entries of the wrong type keep the default instead of throwing (a hand edited .surgeproj)
    template <typename T>
    static T ReadValue(const nlohmann::json& in, const char* key, T fallback)
    {
        const auto it = in.find(key);
        if(it == in.end())
            return fallback;
        if constexpr(std::is_same_v<T, bool>)
            return it->is_boolean() ? it->get<bool>() : fallback;
        else if constexpr(std::is_same_v<T, String>)
            return it->is_string() ? it->get<String>() : fallback;
        else
            return it->is_number() ? it->get<T>() : fallback;
    }

    static nlohmann::json AudioToJson(const AudioSettings& settings)
    {
        nlohmann::json out;
        nlohmann::json& buses = out["Buses"] = nlohmann::json::array();
        for(const AudioBusSettings& bus : settings.Buses)
            buses.push_back({ { "Name", bus.Name }, { "ID", bus.ID }, { "Parent", bus.Parent }, { "Volume", bus.Volume }, { "LowPassHz", bus.LowPassHz },
                              { "Muted", bus.Muted }, { "PausesWithGame", bus.PausesWithGame } });

        nlohmann::json& rules = out["Ducking"] = nlohmann::json::array();
        for(const AudioDuckRule& rule : settings.DuckRules)
            rules.push_back({ { "Target", rule.Target }, { "Trigger", rule.Trigger }, { "AmountDb", rule.AmountDb }, { "Attack", rule.AttackSeconds }, { "Release", rule.ReleaseSeconds } });

        nlohmann::json& snapshots = out["Snapshots"] = nlohmann::json::array();
        for(const AudioSnapshot& snapshot : settings.Snapshots)
        {
            nlohmann::json entry = { { "Name", snapshot.Name }, { "Buses", nlohmann::json::array() } };
            for(const AudioSnapshotBus& bus : snapshot.Buses)
                entry["Buses"].push_back({ { "Bus", bus.Bus }, { "Volume", bus.Volume }, { "LowPassHz", bus.LowPassHz } });
            snapshots.push_back(std::move(entry));
        }

        out["MaxVoicesMobile"] = settings.MaxVoicesMobile;
        out["MaxVoicesDesktop"] = settings.MaxVoicesDesktop;
        out["MaxInstancesPerClip"] = settings.MaxInstancesPerClip;
        out["RepeatGuardMs"] = settings.RepeatGuardMs;
        out["NextBusID"] = settings.NextBusID;
        return out;
    }

    // Missing entries keep the defaults (the five built-in buses); Sanitize fixes whatever is left out of range
    static void AudioFromJson(const nlohmann::json& in, AudioSettings& settings)
    {
        const auto buses = in.find("Buses");
        if(buses != in.end() && buses->is_array())
        {
            settings.Buses.clear();
            for(const nlohmann::json& entry : *buses)
            {
                if(!entry.is_object())
                    continue;
                AudioBusSettings& bus = settings.Buses.emplace_back();
                bus.Name = ReadValue<String>(entry, "Name", "");
                bus.ID = ReadValue<uint16_t>(entry, "ID", 0xFFFF);
                bus.Parent = ReadValue<uint16_t>(entry, "Parent", AudioSettings::MASTER);
                bus.Volume = ReadValue(entry, "Volume", bus.Volume);
                bus.LowPassHz = ReadValue(entry, "LowPassHz", bus.LowPassHz);
                bus.Muted = ReadValue(entry, "Muted", bus.Muted);
                bus.PausesWithGame = ReadValue(entry, "PausesWithGame", bus.PausesWithGame);
            }
        }

        const auto rules = in.find("Ducking");
        if(rules != in.end() && rules->is_array())
        {
            for(const nlohmann::json& entry : *rules)
            {
                if(!entry.is_object())
                    continue;
                AudioDuckRule& rule = settings.DuckRules.emplace_back();
                rule.Target = ReadValue(entry, "Target", rule.Target);
                rule.Trigger = ReadValue(entry, "Trigger", rule.Trigger);
                rule.AmountDb = ReadValue(entry, "AmountDb", rule.AmountDb);
                rule.AttackSeconds = ReadValue(entry, "Attack", rule.AttackSeconds);
                rule.ReleaseSeconds = ReadValue(entry, "Release", rule.ReleaseSeconds);
            }
        }

        const auto snapshots = in.find("Snapshots");
        if(snapshots != in.end() && snapshots->is_array())
        {
            for(const nlohmann::json& entry : *snapshots)
            {
                if(!entry.is_object())
                    continue;
                AudioSnapshot& snapshot = settings.Snapshots.emplace_back();
                snapshot.Name = ReadValue<String>(entry, "Name", "");
                const auto snapshotBuses = entry.find("Buses");
                if(snapshotBuses == entry.end() || !snapshotBuses->is_array())
                    continue;
                for(const nlohmann::json& busEntry : *snapshotBuses)
                {
                    if(!busEntry.is_object())
                        continue;
                    AudioSnapshotBus& bus = snapshot.Buses.emplace_back();
                    bus.Bus = ReadValue<uint16_t>(busEntry, "Bus", 0xFFFF);
                    bus.Volume = ReadValue(busEntry, "Volume", bus.Volume);
                    bus.LowPassHz = ReadValue(busEntry, "LowPassHz", bus.LowPassHz);
                }
            }
        }

        settings.MaxVoicesMobile = ReadValue(in, "MaxVoicesMobile", settings.MaxVoicesMobile);
        settings.MaxVoicesDesktop = ReadValue(in, "MaxVoicesDesktop", settings.MaxVoicesDesktop);
        settings.MaxInstancesPerClip = ReadValue(in, "MaxInstancesPerClip", settings.MaxInstancesPerClip);
        settings.RepeatGuardMs = ReadValue(in, "RepeatGuardMs", settings.RepeatGuardMs);
        settings.NextBusID = ReadValue(in, "NextBusID", settings.NextBusID);
        settings.Sanitize();
    }

    namespace ProjectSourceIO
    {
        bool Save(const Project& project, const Path& path)
        {
            nlohmann::json outJson;
            outJson["Project"]["Name"] = project.Name;
            outJson["Project"]["Version"] = project.Version;
            outJson["Project"]["StartScene"] = project.StartScene.Get(); // Not static_cast: on a const UUID it goes through operator bool and writes 1
            outJson["Project"]["Physics"] = PhysicsToJson(project.Physics);
            outJson["Project"]["Audio"] = AudioToJson(project.Audio);

            if(!Filesystem::WriteTextFile(path, outJson.dump(4)))
            {
                Log<Severity::Error>("[Project] Failed to write to '{}'", path.string());
                return false;
            }
            return true;
        }

        bool Load(const Path& path, Project& outProject)
        {
            String jsonContents;
            if(!Filesystem::ReadTextFile(path, jsonContents))
            {
                Log<Severity::Error>("[Project] Failed to read file '{}'", path.string());
                return false;
            }

            nlohmann::json parsedJson = nlohmann::json::parse(jsonContents);
            if(parsedJson.is_discarded())
            {
                Log<Severity::Error>("[Project] Corrupt or invalid JSON at '{}'", path.string());
                return false;
            }

            if(!parsedJson.contains("Project"))
            {
                Log<Severity::Error>("[Project] Corrupted file '{}'", path.string());
                return false;
            }

            const auto& projNode = parsedJson["Project"];
            outProject.Name = projNode.value("Name", "");
            outProject.Version = projNode.value("Version", "1.0");
            outProject.StartScene = static_cast<AssetID>(projNode.value("StartScene", 0ULL));
            outProject.Physics = {};
            if(projNode.contains("Physics") && projNode["Physics"].is_object())
                PhysicsFromJson(projNode["Physics"], outProject.Physics);
            outProject.Audio = {};
            if(projNode.contains("Audio") && projNode["Audio"].is_object())
                AudioFromJson(projNode["Audio"], outProject.Audio);
            return true;
        }
    }
}
