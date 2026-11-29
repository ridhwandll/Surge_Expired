// Copyright (c) - SurgeTechnologies - All rights reserved
#include "StorageBinding.hpp"
#include "LuaJson.hpp"
#include "Surge/ScriptEngine/Lua.hpp"
#include "Surge/Core/Core.hpp"
#include "Surge/Core/Client.hpp"
#include "Surge/Utility/Platform.hpp"

#include <json/json.hpp>
#include <filesystem>
#include <fstream>
#include <sstream>

// Persistent save data for scripts. One JSON file per key in <persistent storage>/<ProjectName>/SaveData/, written to a
// temporary file first and renamed, so a crash mid-write never leaves a half written save. Plain std::filesystem/fstream:
// the engine's Filesystem reads the (read only) APK on Android, saves live in the app's internal storage instead
namespace Surge::ScriptBinding
{
    namespace fs = std::filesystem;

    static constexpr size_t MAX_KEY_LENGTH = 64;

    static bool IsSafeChar(char c)
    {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
    }

    static bool IsValidKey(const String& key)
    {
        if(key.empty() || key.size() > MAX_KEY_LENGTH || key[0] == '.')
            return false;
        for(char c : key)
        {
            if(!IsSafeChar(c))
                return false;
        }
        return true;
    }

    static fs::path SaveDirectory()
    {
        String project = Core::GetClient() ? Core::GetClient()->GetProject().Name : String();
        for(char& c : project)
        {
            if(!IsSafeChar(c))
                c = '_';
        }
        if(project.empty())
            project = "Default";

        const fs::path dir = fs::path(Platform::GetPersistantStoragePath()) / project / "SaveData";
        std::error_code ec;
        fs::create_directories(dir, ec);
        return dir;
    }

    static fs::path KeyPath(const String& key)
    {
        return SaveDirectory() / (key + ".json");
    }

    void BindStorage(void* luaState)
    {
        sol::state_view& lua = *static_cast<sol::state_view*>(luaState);
        sol::table storage = lua.create_named_table("Storage");

        // Storage.Save("progress", { level = 3, coins = 120 }) -> true on success. Small values, not every frame (file IO)
        storage["Save"] = [](const String& key, sol::object value) -> bool {
            if(!IsValidKey(key))
            {
                Log<Severity::Warn>("[Storage] Save: invalid key '{}' (1-64 characters: letters, digits, _ - .)", key);
                return false;
            }

            nlohmann::json json;
            String error;
            if(!LuaJson::ToJson(value, json, key, error))
            {
                Log<Severity::Warn>("[Storage] Save('{}') failed: {}", key, error);
                return false;
            }

            const fs::path path = KeyPath(key);
            const fs::path temp = fs::path(path).concat(".tmp");
            {
                std::ofstream file(temp, std::ios::binary | std::ios::trunc);
                if(!file)
                {
                    Log<Severity::Error>("[Storage] Save('{}'): cannot write {}", key, temp.string());
                    return false;
                }
                file << json.dump();
                if(!file.good())
                    return false;
            }

            std::error_code ec;
            fs::rename(temp, path, ec);
            if(ec)
            {
                Log<Severity::Error>("[Storage] Save('{}'): {}", key, ec.message());
                return false;
            }
            return true;
        };

        // Storage.Load("progress", defaultValue) -> the saved value, or defaultValue (nil) when there is none
        storage["Load"] = [](const String& key, sol::object fallback, sol::this_state s) -> sol::object {
            if(!IsValidKey(key))
            {
                Log<Severity::Warn>("[Storage] Load: invalid key '{}'", key);
                return fallback;
            }

            std::ifstream file(KeyPath(key), std::ios::binary);
            if(!file)
                return fallback;

            std::stringstream text;
            text << file.rdbuf();
            const nlohmann::json json = nlohmann::json::parse(text.str(), nullptr, false);
            if(json.is_discarded())
            {
                Log<Severity::Warn>("[Storage] Load('{}'): the save file is corrupted, returning the default", key);
                return fallback;
            }
            return LuaJson::ToLua(json, sol::state_view(s));
        };

        storage["Has"] = [](const String& key) -> bool {
            std::error_code ec;
            return IsValidKey(key) && fs::exists(KeyPath(key), ec);
        };

        storage["Delete"] = [](const String& key) -> bool {
            std::error_code ec;
            return IsValidKey(key) && fs::remove(KeyPath(key), ec);
        };
    }
}
