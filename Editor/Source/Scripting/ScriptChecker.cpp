// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Surge/ScriptEngine/Lua.hpp" // sol before anything else includes Lua's headers
#include "Scripting/ScriptChecker.hpp"
#include "Scripting/LuaApi.hpp"
#include "Asset/AssetDatabase.hpp"
#include "Editor.hpp"
#include "StatusBar/EditorStatusBar.hpp"
#include "Surge/Asset/AssetManager.hpp"
#include "Surge/Core/Core.hpp"
#include "Surge/ScriptEngine/ScriptEngine.hpp"
#include "Surge/Utility/Filesystem.hpp"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <imgui.h>
#include <format>

namespace Surge
{
    namespace
    {
        using LuaSymbols::Symbol;
        using LuaSymbols::SymbolKind;

        constexpr double FRAME_BUDGET_MS = 2.0;   // Parsing/checking per frame, the rest waits for the next one
        constexpr double SCAN_CYCLE_SECONDS = 1.0; // Every script's write time is polled about this often, spread over the frames
        constexpr size_t MAX_SCANS_PER_FRAME = 64;
        constexpr size_t TASK_THRESHOLD = 24;     // A pass at least this big shows in the status bar
        constexpr const char* STATUS_TASK = "ScriptChecker";

        // "Scripts/Player.lua:12: unexpected symbol near 'x'" -> 12, "unexpected symbol near 'x'"
        void ParseLuaError(const String& message, int& outLine, String& outText)
        {
            outLine = 1;
            outText = message;
            for(size_t i = 0; i + 1 < message.size(); i++)
            {
                if(message[i] != ':' || !std::isdigit(static_cast<unsigned char>(message[i + 1])))
                    continue;

                size_t end = i + 1;
                int line = 0;
                while(end < message.size() && std::isdigit(static_cast<unsigned char>(message[end])))
                    line = line * 10 + (message[end++] - '0');
                if(end < message.size() && message[end] == ':')
                {
                    outLine = std::max(line, 1);
                    outText = message.substr(std::min(end + 2, message.size())); // ": "
                    return;
                }
            }
        }

        bool SameProblems(const Vector<ScriptChecker::Problem>& a, const Vector<ScriptChecker::Problem>& b)
        {
            return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const ScriptChecker::Problem& x, const ScriptChecker::Problem& y) {
                return x.Line == y.Line && x.Column == y.Column && x.Message == y.Message;
            });
        }

        String ToLower(String text)
        {
            std::transform(text.begin(), text.end(), text.begin(), [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
            return text;
        }

        // FNV-1a, a separator after each piece: "ab" + "c" differs from "a" + "bc"
        struct Hasher
        {
            uint64_t Value = 14695981039346656037ull;

            void Mix(std::string_view text)
            {
                for(char c : text)
                {
                    Value ^= static_cast<uint8_t>(c);
                    Value *= 1099511628211ull;
                }
                Value ^= 0xFF;
                Value *= 1099511628211ull;
            }
            void Mix(uint64_t number) { Mix(std::string_view(reinterpret_cast<const char*>(&number), sizeof(number))); }
        };

        // What other scripts may read of this one: its globals and the members of its top level tables, with their annotations
        uint64_t SurfaceHash(const Vector<Symbol>& symbols)
        {
            Hasher hasher;
            for(const Symbol& symbol : symbols)
            {
                if(symbol.Local || symbol.Kind == SymbolKind::PARAMETER)
                    continue;
                hasher.Mix(symbol.Qualifier);
                hasher.Mix(symbol.Name);
                hasher.Mix(symbol.Type);
                for(const String& returned : symbol.Returns)
                    hasher.Mix(returned);
            }
            return hasher.Value;
        }

        // A ---@class of a script as LuaApi knows types: its ---@field lines, then the functions and fields of the table it sits on
        LuaApi::Class MakeProjectClass(const LuaSymbols::ClassDecl& declaration, const Vector<Symbol>& symbols, uint64_t script)
        {
            LuaApi::Class owner;
            owner.Name = declaration.Name;
            owner.Parent = declaration.Parent;
            owner.Doc = declaration.Doc;
            owner.Line = declaration.Line;
            owner.Script = script;
            auto has = [&owner](const String& name) { return std::any_of(owner.Members.begin(), owner.Members.end(), [&name](const LuaApi::Member& member) { return member.Name == name; }); };

            for(const LuaSymbols::ClassDecl::Field& field : declaration.Fields)
            {
                LuaApi::Member member;
                member.Name = field.Name;
                member.Kind = LuaApi::MemberKind::FIELD;
                member.Type = field.Type;
                member.Doc = field.Doc;
                member.Line = field.Line;
                owner.Members.push_back(std::move(member));
            }
            if(declaration.Table.empty())
                return owner;

            for(const Symbol& symbol : symbols)
            {
                if(symbol.Qualifier != declaration.Table || (symbol.Kind != SymbolKind::FUNCTION && symbol.Kind != SymbolKind::FIELD))
                    continue;
                LuaApi::Member member;
                member.Name = symbol.Name;
                member.Doc = symbol.Doc;
                member.Line = symbol.Line;
                if(symbol.Kind == SymbolKind::FUNCTION)
                {
                    member.Kind = LuaApi::MemberKind::FUNCTION;
                    member.Method = symbol.Method;
                    member.Returns = symbol.Returns;
                    const Vector<String> names = LuaSymbols::SplitParameters(symbol.Signature);
                    for(size_t i = 0; i < names.size(); i++)
                    {
                        LuaApi::Param param;
                        param.Name = names[i];
                        param.Type = i < symbol.ParamTypes.size() ? symbol.ParamTypes[i] : String();
                        param.Doc = i < symbol.ParamDocs.size() ? symbol.ParamDocs[i] : String();
                        param.Optional = param.Type.ends_with("|nil") || param.Type.ends_with("?");
                        member.Params.push_back(std::move(param));
                    }
                }
                else
                {
                    member.Kind = LuaApi::MemberKind::FIELD;
                    member.Type = symbol.Type;
                }
                if(has(member.Name)) // A function wins over the ---@field that declared it
                {
                    if(member.Kind == LuaApi::MemberKind::FUNCTION)
                        *std::find_if(owner.Members.begin(), owner.Members.end(), [&member](const LuaApi::Member& other) { return other.Name == member.Name; }) = std::move(member);
                    continue;
                }
                owner.Members.push_back(std::move(member));
            }
            return owner;
        }
    } // namespace

    bool ScriptChecker::CheckSyntax(std::string_view source, const String& chunkName, int& outLine, String& outMessage)
    {
        outLine = 0;
        outMessage.clear();
        lua_State* L = luaL_newstate();
        if(!L)
            return true; // Out of memory: nothing to report about the script
        bool compiles = true;
        if(luaL_loadbuffer(L, source.data(), source.size(), chunkName.c_str()) != LUA_OK)
        {
            const char* message = lua_tostring(L, -1);
            ParseLuaError(message ? message : "Syntax error", outLine, outMessage);
            compiles = false;
        }
        lua_close(L);
        return compiles;
    }

    void ScriptChecker::Update()
    {
        if(!Core::GetAssetManager())
            return;
        RefreshProject();
        const double perFrame = std::ceil(static_cast<double>(mScanOrder.size()) * static_cast<double>(ImGui::GetIO().DeltaTime) / SCAN_CYCLE_SECONDS);
        ScanWriteTimes(std::clamp<size_t>(static_cast<size_t>(perFrame), 1, MAX_SCANS_PER_FRAME));
        Work(FRAME_BUDGET_MS);
        UpdateStatusTask();
    }

    void ScriptChecker::CheckNow()
    {
        if(!Core::GetAssetManager())
            return;
        RefreshProject();
        ScanWriteTimes(mScanOrder.size());
        while(Work(1000.0)) {}
        UpdateStatusTask();
    }

    void ScriptChecker::Reset()
    {
        mScripts.clear();
        mScanOrder.clear();
        mScanCursor = 0;
        mParseQueue.clear();
        mCheckQueue.clear();
        mQueuedParse.clear();
        mQueuedCheck.clear();
        mModulePaths.clear();
        mProject = {};
        mRegistryVersion = UINT64_MAX;
        mNamesHash = 0;
        mProjectHash = 0;
        mContextHash = 0;
        mContextDirty = true;
        mEngineGlobals.clear();
        mRuntimeGlobals.clear();
        mProblemCount = 0;
        mTaskTotal = 0;
        LuaApi::SetProjectClasses({});
        EditorStatusBar::Get().EndTask(STATUS_TASK);
    }

    size_t ScriptChecker::GetScriptsWithProblems() const
    {
        return static_cast<size_t>(std::count_if(mScripts.begin(), mScripts.end(), [](const auto& entry) { return !entry.second.Problems.empty(); }));
    }

    void ScriptChecker::RefreshProject()
    {
        AssetManager* assetManager = Core::GetAssetManager();
        Editor* editor = static_cast<Editor*>(Core::GetClient());
        const auto& layers = editor->GetPhysicsSettings().LayerNames;
        const AudioSettings& audio = editor->GetAudioSettings();
        // Every name a string rule checks besides the registry: layers, buses, snapshots (a few dozen strings, no allocation)
        Hasher namesHasher;
        for(const String& layer : layers)
            namesHasher.Mix(layer);
        namesHasher.Mix(static_cast<uint64_t>(audio.Buses.size()));
        for(const AudioBusSettings& bus : audio.Buses)
            namesHasher.Mix(bus.Name);
        for(const AudioSnapshot& snapshot : audio.Snapshots)
            namesHasher.Mix(snapshot.Name);
        if(assetManager->GetRegistryVersion() == mRegistryVersion && namesHasher.Value == mNamesHash)
            return; // The usual frame: two comparisons

        if(mEngineGlobals.empty())
            SnapshotRuntimeGlobals();
        mRegistryVersion = assetManager->GetRegistryVersion();
        mNamesHash = namesHasher.Value;

        LuaDiagnostics::Project project;
        project.AssetsDirectory = assetManager->GetAssetsDirectory();
        project.Assets.reserve(assetManager->GetRegistryMap().size());
        for(const auto& [id, metadata] : assetManager->GetRegistryMap())
        {
            if(metadata.IsValid())
                project.Assets.push_back({ metadata.RelativePath, metadata.Type });
        }
        // Sorted: the registry map's order isn't stable, the hash must only change with its contents
        std::sort(project.Assets.begin(), project.Assets.end(), [](const LuaDiagnostics::Project::Asset& a, const LuaDiagnostics::Project::Asset& b) { return a.Path < b.Path; });
        project.Layers.assign(layers.begin(), layers.end());
        project.Buses.reserve(audio.Buses.size());
        for(const AudioBusSettings& bus : audio.Buses)
            project.Buses.push_back(bus.Name);
        project.Snapshots.reserve(audio.Snapshots.size() + 1);
        project.Snapshots.emplace_back(AudioSettings::DEFAULT_SNAPSHOT);
        for(const AudioSnapshot& snapshot : audio.Snapshots)
            project.Snapshots.push_back(snapshot.Name);
        project.Build();

        Hasher projectHasher;
        for(const LuaDiagnostics::Project::Asset& asset : project.Assets)
        {
            projectHasher.Mix(asset.Path);
            projectHasher.Mix(static_cast<uint64_t>(asset.Type));
        }
        projectHasher.Mix(mNamesHash);
        projectHasher.Mix(project.AssetsDirectory.generic_string());
        mProject = std::move(project);
        if(projectHasher.Value != mProjectHash)
        {
            mProjectHash = projectHasher.Value;
            mContextDirty = true;
        }

        // The script list: new ones are parsed, moved ones parsed again (their chunk name changed), unregistered ones drop their problems
        std::unordered_set<uint64_t> registered;
        mModulePaths.clear();
        for(const auto& [id, metadata] : assetManager->GetRegistryMap())
        {
            if(metadata.Type != AssetType::SCRIPT || !metadata.IsValid() || metadata.RelativePath.starts_with("Engine://"))
                continue;
            const uint64_t key = id.Get();
            registered.insert(key);
            mModulePaths[ToLower(metadata.RelativePath)] = key;
            ScriptState& state = mScripts[key];
            if(state.Path != metadata.RelativePath)
            {
                state.Path = metadata.RelativePath;
                state.ModTime = 0; // Parsed below whatever its write time
                if(mQueuedParse.insert(key).second)
                    mParseQueue.push_back(key);
            }
        }
        const size_t before = mScripts.size();
        std::erase_if(mScripts, [&registered](const auto& entry) { return !registered.contains(entry.first); });
        if(mScripts.size() != before)
            mContextDirty = true; // A removed module or ---@class
        mScanOrder.assign(registered.begin(), registered.end());
        mScanCursor = 0;
        mProblemCount = 0;
        for(const auto& [key, state] : mScripts)
            mProblemCount += state.Problems.size();
    }

    void ScriptChecker::SnapshotRuntimeGlobals()
    {
        // The engine's _G as the Editor's Lua state has it: Lua's library + every Surge binding. Scripts' own globals live in their environments
        mEngineGlobals.clear();
        ScriptEngine* scriptEngine = Core::GetScriptEngine();
        void* solState = scriptEngine ? scriptEngine->GetSOLState() : nullptr;
        if(!solState)
            return;
        lua_State* L = static_cast<sol::state_view*>(solState)->lua_state();
        lua_pushglobaltable(L);
        lua_pushnil(L);
        while(lua_next(L, -2) != 0)
        {
            if(lua_type(L, -2) == LUA_TSTRING) // lua_tostring on a non string key would break lua_next
                mEngineGlobals.insert(lua_tostring(L, -2));
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
        mRuntimeGlobals = mEngineGlobals;
    }

    void ScriptChecker::ScanWriteTimes(size_t count)
    {
        count = std::min(count, mScanOrder.size());
        for(size_t i = 0; i < count; i++)
        {
            if(mScanCursor >= mScanOrder.size())
                mScanCursor = 0;
            const uint64_t key = mScanOrder[mScanCursor++];
            const auto it = mScripts.find(key);
            if(it == mScripts.end() || mQueuedParse.contains(key))
                continue;
            const uint64_t modTime = AssetDatabase::GetFileModTime(AssetDatabase::Get().GetAbsolutePath(it->second.Path));
            if(modTime != it->second.ModTime)
            {
                mQueuedParse.insert(key);
                mParseQueue.push_back(key);
            }
        }
    }

    bool ScriptChecker::Work(double budgetMilliseconds)
    {
        using Clock = std::chrono::steady_clock;
        const Clock::time_point start = Clock::now();
        auto withinBudget = [&start, budgetMilliseconds]() { return std::chrono::duration<double, std::milli>(Clock::now() - start).count() < budgetMilliseconds; };

        // Parses first: a script is only checked once every other one is known (types, modules, _G writes)
        while(!mParseQueue.empty())
        {
            const uint64_t key = mParseQueue.back();
            mParseQueue.pop_back();
            mQueuedParse.erase(key);
            Parse(key);
            if(!withinBudget())
                return true;
        }

        if(mContextDirty)
            UpdateContext();

        while(!mCheckQueue.empty())
        {
            const uint64_t key = mCheckQueue.back();
            mCheckQueue.pop_back();
            mQueuedCheck.erase(key);
            Check(key);
            if(!withinBudget())
                return !mCheckQueue.empty();
        }
        return false;
    }

    void ScriptChecker::Parse(uint64_t id)
    {
        const auto it = mScripts.find(id);
        if(it == mScripts.end())
            return;
        ScriptState& state = it->second;
        const Path path = AssetDatabase::Get().GetAbsolutePath(state.Path);
        state.ModTime = AssetDatabase::GetFileModTime(path);
        state.Source.clear();
        state.Missing = state.ModTime == 0 || !Filesystem::ReadTextFile(path, state.Source); // ReadTextFile drops the \r, columns stay the same

        const uint64_t previousSurface = state.SurfaceHash;
        const bool hadClasses = !state.Classes.empty();
        state.Classes.clear();
        state.Symbols = state.Missing ? Vector<Symbol>() : LuaSymbols::Parse(state.Source, &state.Classes);
        state.SurfaceHash = SurfaceHash(state.Symbols);
        if(state.SurfaceHash != previousSurface || hadClasses || !state.Classes.empty())
            mContextDirty = true; // What other scripts see of it may have changed: re-hashed in UpdateContext

        if(mQueuedCheck.insert(id).second)
            mCheckQueue.push_back(id);
    }

    void ScriptChecker::UpdateContext()
    {
        mContextDirty = false;

        // ---@class types of every script, in path order (the first declaration of a name wins)
        Vector<uint64_t> keys;
        keys.reserve(mScripts.size());
        for(const auto& [key, state] : mScripts)
            keys.push_back(key);
        std::sort(keys.begin(), keys.end(), [this](uint64_t a, uint64_t b) { return mScripts.at(a).Path < mScripts.at(b).Path; });

        Vector<LuaApi::Class> classes;
        mRuntimeGlobals = mEngineGlobals;
        Hasher hasher;
        hasher.Mix(mProjectHash);
        for(uint64_t key : keys)
        {
            const ScriptState& state = mScripts.at(key);
            hasher.Mix(state.Path);
            hasher.Mix(state.SurfaceHash);
            for(const LuaSymbols::ClassDecl& declaration : state.Classes)
            {
                classes.push_back(MakeProjectClass(declaration, state.Symbols, key));
                const LuaApi::Class& made = classes.back();
                hasher.Mix(made.Name);
                hasher.Mix(made.Parent);
                for(const LuaApi::Member& member : made.Members)
                {
                    hasher.Mix(member.Name);
                    hasher.Mix(member.Type);
                    for(const String& returned : member.Returns)
                        hasher.Mix(returned);
                }
            }
            for(const Symbol& symbol : state.Symbols) // _G.Name = ...: every script reads Name through its environment's fallback
            {
                if(symbol.Kind == SymbolKind::FIELD && symbol.Qualifier == "_G")
                {
                    mRuntimeGlobals.insert(symbol.Name);
                    hasher.Mix(symbol.Name);
                }
            }
        }
        LuaApi::SetProjectClasses(std::move(classes));

        if(hasher.Value == mContextHash)
            return;
        mContextHash = hasher.Value;
        for(const auto& [key, state] : mScripts) // Something every check reads changed: all of them again (time sliced)
        {
            if(mQueuedCheck.insert(key).second)
                mCheckQueue.push_back(key);
        }
        mTaskTotal = std::max(mTaskTotal, mCheckQueue.size());
    }

    const Vector<Symbol>* ScriptChecker::ModuleSymbols(const String& module) const
    {
        // Mirrors ScriptEngine::ResolveModule: "Scripts.Game.State", "Scripts/Game/State(.lua)", or a file name unique in the project
        String key = module;
        std::replace(key.begin(), key.end(), '\\', '/');
        if(key.size() > 4 && ToLower(key.substr(key.size() - 4)) == ".lua")
            key.resize(key.size() - 4);
        if(key.find('/') == String::npos)
            std::replace(key.begin(), key.end(), '.', '/');
        const String wanted = ToLower(key + ".lua");

        uint64_t found = 0;
        if(const auto exact = mModulePaths.find(wanted); exact != mModulePaths.end())
            found = exact->second;
        else
        {
            const String suffix = "/" + wanted;
            int matches = 0;
            for(const auto& [path, id] : mModulePaths)
            {
                if(path.size() > suffix.size() && path.ends_with(suffix))
                {
                    found = id;
                    matches++;
                }
            }
            if(matches != 1)
                return nullptr;
        }
        const auto it = mScripts.find(found);
        return it == mScripts.end() ? nullptr : &it->second.Symbols;
    }

    void ScriptChecker::Check(uint64_t id)
    {
        const auto it = mScripts.find(id);
        if(it == mScripts.end())
            return;
        ScriptState& state = it->second;
        const Vector<Problem> previous = std::move(state.Problems);
        state.Problems.clear();

        if(state.Missing)
            state.Problems.push_back({ 1, 0, "The script's source file is missing (deleted or moved outside the Editor)", false });
        else
        {
            int line = 0;
            String message;
            if(!CheckSyntax(state.Source, "@" + state.Path, line, message)) // Same chunk name as the ScriptCooker: reads like the runtime's message
                state.Problems.push_back({ line, 0, "Syntax error: " + message, true });

            LuaDiagnostics::CodeContext code;
            code.Symbols = &state.Symbols;
            code.RuntimeGlobals = &mRuntimeGlobals;
            code.ModuleSymbols = [this](const String& module) { return ModuleSymbols(module); };
            for(const LuaDiagnostics::Diagnostic& diagnostic : LuaDiagnostics::Check(state.Source, mProject, code))
                state.Problems.push_back({ diagnostic.Line + 1, diagnostic.Column, diagnostic.Message, false });
        }
        state.Checked = true;
        state.CheckedContext = mContextHash;
        Report(state, previous);
        mProblemCount = 0;
        for(const auto& [key, other] : mScripts)
            mProblemCount += other.Problems.size();
    }

    void ScriptChecker::Report(const ScriptState& state, const Vector<Problem>& previous) const
    {
        // Only when they change: polling never repeats a message. "<path>.lua:<line>" makes the Console row open the script
        if(SameProblems(state.Problems, previous))
            return;
        if(state.Problems.empty())
        {
            Log<Severity::Info>("[Script] {}: No Errors", state.Path);
            return;
        }
        for(const Problem& problem : state.Problems)
            Log<Severity::Error>("[Script] {}:{}: {}", state.Path, problem.Line, problem.Message);
    }

    void ScriptChecker::UpdateStatusTask()
    {
        const size_t pending = mParseQueue.size() + mCheckQueue.size();
        if(pending == 0)
        {
            if(mTaskTotal > 0)
                EditorStatusBar::Get().EndTask(STATUS_TASK);
            mTaskTotal = 0;
            return;
        }
        mTaskTotal = std::max(mTaskTotal, pending);
        if(mTaskTotal < TASK_THRESHOLD)
            return;
        const float progress = 1.0f - static_cast<float>(pending) / static_cast<float>(mTaskTotal);
        EditorStatusBar::Get().SetTask(STATUS_TASK, "Checking scripts", progress, std::format("{} left", pending));
    }

} // namespace Surge
