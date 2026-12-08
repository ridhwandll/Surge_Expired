// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Scripting/LuaDiagnostics.hpp"
#include "Scripting/LuaSymbols.hpp"
#include "Surge/Asset/Asset.hpp"
#include "Surge/Core/String.hpp"
#include "Surge/Core/Vector.hpp"
#include <cstdint>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace Surge
{
    // Every script of the open project checked as saved on disk (what Play runs): syntax (luaL_loadbuffer, compiled, never run), the project
    // checks and the code checks (LuaDiagnostics). A script's problems go to the Console as errors whenever they change ("<path>.lua:<line>:
    // ...", the Console opens it in the Script Editor), and any problem in any script blocks Play.
    // Built for big projects, nothing here walks every script in one frame:
    //   - the registry is snapshotted (LuaDiagnostics::Project, indices built once) only when AssetManager::GetRegistryVersion, the physics
    //     layers or the audio buses/snapshots change; script write times are polled a few per frame, round robin
    //   - work is time sliced (a budget per frame): changed scripts are parsed first (symbols, ---@class types, _G writes), then checked once
    //     every parse is done, so a script never sees another one half known. Results that depend on other scripts (the project, the ---@class
    //     types, modules' annotated surface, _G writes) re-check every script only when those change, hashed
    //   - CheckNow (Play) finishes whatever is pending right away
    // It also publishes the project's ---@class types to LuaApi (completion, quick info, Alt+G) and keeps the runtime's global names
    class ScriptChecker
    {
    public:
        struct Problem
        {
            int Line = 0;   // 1 based
            int Column = 0; // 0 based, code points
            String Message;
            bool Syntax = false;
        };

        void Update();   // Every frame while a project is open
        void CheckNow(); // Everything pending, now (Play: a script may have been saved this frame)
        void Reset();    // The project closed

        bool HasProblems() const { return mProblemCount > 0; }
        size_t GetProblemCount() const { return mProblemCount; }
        size_t GetScriptsWithProblems() const;
        bool IsBusy() const { return !mParseQueue.empty() || !mCheckQueue.empty(); }

        // Shared with the Script Editor's live checks of unsaved text
        const LuaDiagnostics::Project& GetProject() const { return mProject; }
        uint64_t GetProjectHash() const { return mContextHash; } // Changes whenever anything a check reads besides the script itself changes
        const std::unordered_set<String>& GetRuntimeGlobals() const { return mRuntimeGlobals; }

        // Compile only. False with the 1 based line and Lua's message (without its "path:line: " prefix) when it doesn't compile
        static bool CheckSyntax(std::string_view source, const String& chunkName, int& outLine, String& outMessage);

    private:
        struct ScriptState
        {
            String Path;                // Relative to the Assets folder
            uint64_t ModTime = 0;
            bool Missing = false;       // The source file couldn't be read
            String Source;              // As saved: checked again without a read when only the context changes
            Vector<LuaSymbols::Symbol> Symbols;
            Vector<LuaSymbols::ClassDecl> Classes;
            uint64_t SurfaceHash = 0;   // Its globals/top level table members with their annotations: what other scripts may depend on
            uint64_t CheckedContext = 0; // mContextHash it was checked against
            bool Checked = false;
            Vector<Problem> Problems;
        };

        void RefreshProject();       // Registry version / layers changed: snapshot + the script list
        void SnapshotRuntimeGlobals();
        void ScanWriteTimes(size_t count);
        void Parse(uint64_t id);
        void Check(uint64_t id);
        void UpdateContext();        // After every parse: ---@class types to LuaApi, _G writes, the context hash
        void Report(const ScriptState& state, const Vector<Problem>& previous) const;
        bool Work(double budgetMilliseconds); // False when nothing is left
        const Vector<LuaSymbols::Symbol>* ModuleSymbols(const String& module) const;
        void UpdateStatusTask();

    private:
        std::unordered_map<uint64_t, ScriptState> mScripts; // AssetID
        Vector<uint64_t> mScanOrder;                         // Round robin of the write time polls
        size_t mScanCursor = 0;
        Vector<uint64_t> mParseQueue;
        Vector<uint64_t> mCheckQueue;
        std::unordered_set<uint64_t> mQueuedParse;
        std::unordered_set<uint64_t> mQueuedCheck;
        std::unordered_map<String, uint64_t> mModulePaths; // Lower case script path -> AssetID (require resolution)

        LuaDiagnostics::Project mProject;
        uint64_t mRegistryVersion = UINT64_MAX;
        uint64_t mNamesHash = 0; // Physics layers + audio buses/snapshots: what the string rules check besides the registry
        uint64_t mProjectHash = 0;
        uint64_t mContextHash = 0;
        bool mContextDirty = true;

        std::unordered_set<String> mEngineGlobals;  // The engine's _G, taken once per project
        std::unordered_set<String> mRuntimeGlobals; // + names scripts write into _G
        size_t mProblemCount = 0;
        size_t mTaskTotal = 0; // Status bar progress of a large pass
    };

} // namespace Surge
