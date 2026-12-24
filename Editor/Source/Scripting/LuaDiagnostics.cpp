// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Scripting/LuaDiagnostics.hpp"
#include "Scripting/LuaApi.hpp"
#include "Scripting/LuaCallRules.hpp"
#include "Scripting/LuaCompletion.hpp"
#include "Scripting/LuaSymbols.hpp"
#include <algorithm>
#include <array>
#include <cctype>
#include <format>
#include <unordered_map>
#include <unordered_set>

namespace Surge
{
    namespace
    {
        using LuaDiagnostics::Diagnostic;
        using LuaDiagnostics::Severity;
        using LuaSymbols::Token;
        using LuaSymbols::TokenType;

        constexpr int MAX_CALL_LOOKBACK = 512; // Tokens walked back from a string to find the call it is an argument of

        // ScriptEngine looks these up by name, a misspelled one silently never runs (ENGINE_CALLBACKS in ScriptEditorPanel.cpp: keep in sync)
        constexpr std::array<std::string_view, 14> CALLBACKS = { "OnCreate", "OnEnable", "OnDisable", "OnFixedUpdate", "OnUpdate", "OnLateUpdate",
                                                                 "OnDestroy", "OnCollisionEnter", "OnCollisionExit", "OnTriggerEnter", "OnTriggerExit",
                                                                 "OnControllerHit", "OnJointBreak", "OnAnimationEvent" };

        // Keywords that start or end a statement: walking back over one means the string is not inside a call
        constexpr std::array<std::string_view, 12> STOP_KEYWORDS = { "local", "return", "then", "do", "else", "elseif", "end", "until", "repeat", "break", "goto", "function" };

        String ToLower(std::string_view text)
        {
            String lower(text);
            std::transform(lower.begin(), lower.end(), lower.begin(), [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
            return lower;
        }

        int CodePoints(std::string_view text)
        {
            return static_cast<int>(std::count_if(text.begin(), text.end(), [](char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; }));
        }

        bool IsOp(const Token& token, std::string_view op) { return token.Type == TokenType::OP && token.Text == op; }
        bool IsKeyword(const Token& token) { return token.Type == TokenType::NAME && LuaSymbols::IsKeyword(token.Text); }
        bool IsPlainName(const Token& token) { return token.Type == TokenType::NAME && !LuaSymbols::IsKeyword(token.Text); }

        String FileNameOf(std::string_view path)
        {
            const size_t slash = path.find_last_of('/');
            return String(slash == std::string_view::npos ? path : path.substr(slash + 1));
        }

        String StemOf(std::string_view path)
        {
            const String name = FileNameOf(path);
            const size_t dot = name.find_last_of('.');
            return dot == String::npos || dot == 0 ? name : name.substr(0, dot);
        }

        // "MESH" for AssetType::MESH (Property.Asset's spelling), empty for the types scripts never name
        String KindName(AssetType type)
        {
            for(const char* kind : LuaCallRules::AssetKindNames())
            {
                if(LuaCallRules::AssetTypeFromName(kind) == type)
                    return kind;
            }
            return {};
        }

        const char* KindExtensions(AssetType type)
        {
            switch(type)
            {
                case AssetType::TEXTURE2D: return ".png, .jpg, .jpeg";
                case AssetType::MESH: return ".glb, .gltf";
                case AssetType::MATERIAL: return ".smat";
                case AssetType::SCENE: return ".srg";
                case AssetType::SCRIPT: return ".lua";
                case AssetType::FONT: return ".ttf, .otf";
                case AssetType::AUDIO: return ".wav, .mp3, .ogg";
                case AssetType::UI_LAYOUT: return ".sui";
                case AssetType::PARTICLE_EFFECT: return ".spfx";
                case AssetType::PREFAB: return ".sprefab";
                default: return "";
            }
        }

        String WithArticle(const String& kind)
        {
            const bool vowel = !kind.empty() && (kind[0] == 'A' || kind[0] == 'E' || kind[0] == 'I' || kind[0] == 'O');
            return (vowel ? "an " : "a ") + kind;
        }

        String Join(const Vector<String>& items)
        {
            String joined;
            for(const String& item : items)
                joined += (joined.empty() ? "" : ", ") + item;
            return joined;
        }

        template <typename T>
        String JoinNames(const T& names)
        {
            String joined;
            for(const char* name : names)
                joined += (joined.empty() ? "" : ", ") + String(name);
            return joined;
        }

        int EditDistance(std::string_view a, std::string_view b)
        {
            Vector<int> row(b.size() + 1);
            for(size_t j = 0; j <= b.size(); j++)
                row[j] = static_cast<int>(j);
            for(size_t i = 1; i <= a.size(); i++)
            {
                int diagonal = row[0];
                row[0] = static_cast<int>(i);
                for(size_t j = 1; j <= b.size(); j++)
                {
                    const int above = row[j];
                    row[j] = std::min({ row[j] + 1, row[j - 1] + 1, diagonal + (a[i - 1] == b[j - 1] ? 0 : 1) });
                    diagonal = above;
                }
            }
            return row[b.size()];
        }

        // Callee names ending at token i: { "entity", "MeshC", "SetMesh" }, "?" first for a method of a call result (GetEntity():GetScript("x"))
        bool ReadCallee(const Vector<Token>& tokens, int i, Vector<String>& outCallee)
        {
            outCallee.clear();
            if(i < 0 || !IsPlainName(tokens[static_cast<size_t>(i)]))
                return false;
            outCallee.emplace_back(tokens[static_cast<size_t>(i)].Text);
            while(i >= 2 && (IsOp(tokens[static_cast<size_t>(i - 1)], ".") || IsOp(tokens[static_cast<size_t>(i - 1)], ":")) && IsPlainName(tokens[static_cast<size_t>(i - 2)]))
            {
                outCallee.insert(outCallee.begin(), String(tokens[static_cast<size_t>(i - 2)].Text));
                i -= 2;
            }
            if(i >= 1 && (IsOp(tokens[static_cast<size_t>(i - 1)], ".") || IsOp(tokens[static_cast<size_t>(i - 1)], ":")))
                outCallee.insert(outCallee.begin(), "?");
            return true;
        }

        struct Call
        {
            Vector<String> Callee;
            int Argument = 0;
            int OpenIndex = -1; // Its '(' token, -1 for f"x"
        };

        // The call the string token at index is a direct argument of
        bool FindCall(const Vector<Token>& tokens, int index, Call& outCall)
        {
            if(index < 1)
                return false;
            const Token& previous = tokens[static_cast<size_t>(index - 1)];
            if(previous.Type == TokenType::NAME)
            {
                outCall.Argument = 0;
                outCall.OpenIndex = -1;
                return ReadCallee(tokens, index - 1, outCall.Callee);
            }
            if(!IsOp(previous, "(") && !IsOp(previous, ","))
                return false;

            int argument = 0;
            int depth = 0;
            for(int i = index - 1; i >= 0 && i >= index - MAX_CALL_LOOKBACK; i--)
            {
                const Token& token = tokens[static_cast<size_t>(i)];
                if(token.Type == TokenType::NAME)
                {
                    if(depth == 0 && std::find(STOP_KEYWORDS.begin(), STOP_KEYWORDS.end(), token.Text) != STOP_KEYWORDS.end())
                        return false;
                    continue;
                }
                if(token.Type != TokenType::OP)
                    continue;

                const std::string_view op = token.Text;
                if(op == ")" || op == "]" || op == "}")
                    depth++;
                else if(op == "(" || op == "[" || op == "{")
                {
                    if(depth > 0)
                    {
                        depth--;
                        continue;
                    }
                    if(op != "(")
                        return false; // A table constructor or an index
                    outCall.Argument = argument;
                    outCall.OpenIndex = i;
                    return ReadCallee(tokens, i - 1, outCall.Callee);
                }
                else if(depth == 0 && op == ",")
                    argument++;
                else if(depth == 0 && op == "=")
                    return false;
            }
            return false;
        }

        // "Scene.Load", "Property.Asset", but only "SetMesh" for entity.MeshC:SetMesh
        String CalleeName(const Vector<String>& callee)
        {
            Vector<String> names;
            for(const String& name : callee)
            {
                if(name != "?")
                    names.push_back(name);
            }
            if(names.empty())
                return "the call";
            if(names.size() == 2 && callee[0] != "?" && std::isupper(static_cast<unsigned char>(names[0][0])))
                return names[0] + "." + names[1];
            return names.back();
        }

        // Names every script may read without defining them: the implicit 'self' of a method, the chunk's environment
        constexpr std::array<std::string_view, 2> IMPLICIT_NAMES = { "self", "_ENV" };

        class Checker
        {
        public:
            Checker(std::string_view source, const LuaDiagnostics::Project& project, const LuaDiagnostics::CodeContext& code)
                : mSource(source), mProject(project), mCode(code)
            {
                for(const String& layer : project.Layers)
                {
                    if(!layer.empty())
                        mLayers.push_back(layer);
                }
            }

            Vector<Diagnostic> Run()
            {
                if(mSource.starts_with("---@meta")) // API definitions (SurgeAPI.lua), not a script
                    return {};

                mTokens = LuaSymbols::Tokenize(mSource);
                for(int i = 0; i < static_cast<int>(mTokens.size()); i++)
                {
                    const Token& token = mTokens[static_cast<size_t>(i)];
                    if(token.Type == TokenType::STRING)
                        CheckString(i);
                    else if(token.Type == TokenType::NAME && token.Text == "function")
                        CheckCallbackName(i);
                    else if(token.Type == TokenType::NAME && (token.Text == "dofile" || token.Text == "loadfile"))
                    {
                        const bool member = i > 0 && (IsOp(mTokens[static_cast<size_t>(i - 1)], ".") || IsOp(mTokens[static_cast<size_t>(i - 1)], ":"));
                        if(!member)
                            Report(token.Line, token.Column, token.Column + CodePoints(token.Text),
                                   std::format("{} reads the file system, which exported games don't have (Android reads assets from the APK): use require() for scripts and Storage for save data.", token.Text));
                    }
                }
                if(mCode.Symbols)
                    CheckCode();
                // Source order: the Script Editor walks them with F8
                std::stable_sort(mDiagnostics.begin(), mDiagnostics.end(), [](const Diagnostic& a, const Diagnostic& b) { return a.Line != b.Line ? a.Line < b.Line : a.Column < b.Column; });
                return std::move(mDiagnostics);
            }

        private:
            void Report(int line, int column, int endColumn, String message, Severity level = Severity::WARNING, String fixTitle = {}, String fixText = {})
            {
                Diagnostic diagnostic;
                diagnostic.Line = line;
                diagnostic.Column = column;
                diagnostic.EndColumn = std::max(endColumn, column + 1);
                diagnostic.Level = level;
                diagnostic.Message = std::move(message);
                diagnostic.FixTitle = std::move(fixTitle);
                diagnostic.FixText = std::move(fixText);
                mDiagnostics.push_back(std::move(diagnostic));
            }

            void CheckString(int index)
            {
                const Token& token = mTokens[static_cast<size_t>(index)];
                // Quoted strings on one line only: the flagged range is the text between the quotes
                const char quote = token.Offset < mSource.size() ? mSource[token.Offset] : 0;
                if(!token.Closed || (quote != '"' && quote != '\'') || token.Text.find('\n') != std::string_view::npos)
                    return;

                Call call;
                LuaCallRules::Match match;
                if(!FindCall(mTokens, index, call) || !LuaCallRules::Find(call.Callee, call.Argument, match))
                    return;
                // The whole argument, not part of a concatenation
                const bool last = index + 1 >= static_cast<int>(mTokens.size());
                if(!last && call.OpenIndex >= 0 && !IsOp(mTokens[static_cast<size_t>(index + 1)], ")") && !IsOp(mTokens[static_cast<size_t>(index + 1)], ","))
                    return;

                mValue = String(token.Text);
                mLine = token.Line;
                mStart = token.Column + 1;
                mEnd = mStart + CodePoints(token.Text);
                mCallName = CalleeName(call.Callee);

                switch(match.Kind)
                {
                    case LuaCallRules::Role::ASSET:
                        CheckAsset(match.Type);
                        break;
                    case LuaCallRules::Role::ASSET_OF_KIND:
                    {
                        // Property.Asset("MESH", "path"): nil or an unknown kind accepts any asset
                        AssetType kind = AssetType::NONE;
                        if(call.OpenIndex >= 0 && call.OpenIndex + 1 < static_cast<int>(mTokens.size()))
                        {
                            const Token& first = mTokens[static_cast<size_t>(call.OpenIndex + 1)];
                            if(first.Type == TokenType::STRING)
                                kind = LuaCallRules::AssetTypeFromName(first.Text);
                        }
                        CheckAsset(kind);
                        break;
                    }
                    case LuaCallRules::Role::MODULE:
                        CheckModule();
                        break;
                    case LuaCallRules::Role::SCRIPT_NAME:
                        CheckScriptName();
                        break;
                    case LuaCallRules::Role::LAYER:
                        if(!mLayers.empty() && std::find(mLayers.begin(), mLayers.end(), mValue) == mLayers.end())
                            Report(mLine, mStart, mEnd, std::format("No physics layer named '{}' (layers: {}). GetLayer returns -1 for it.", mValue, Join(mLayers)));
                        break;
                    case LuaCallRules::Role::BUS:
                        if(!mProject.Buses.empty() && std::find(mProject.Buses.begin(), mProject.Buses.end(), mValue) == mProject.Buses.end())
                            Report(mLine, mStart, mEnd, std::format("No audio bus named '{}' (buses: {}). Add it in the Audio Mixer panel.", mValue, Join(mProject.Buses)));
                        break;
                    case LuaCallRules::Role::SNAPSHOT:
                        if(!mProject.Snapshots.empty() && std::find(mProject.Snapshots.begin(), mProject.Snapshots.end(), mValue) == mProject.Snapshots.end())
                            Report(mLine, mStart, mEnd, std::format("No audio snapshot named '{}' (snapshots: {}). SetSnapshot returns false for it.", mValue, Join(mProject.Snapshots)));
                        break;
                    case LuaCallRules::Role::ASSET_KIND:
                        if(LuaCallRules::AssetTypeFromName(mValue) == AssetType::NONE)
                            Report(mLine, mStart, mEnd, std::format("Unknown asset kind '{}', expected one of {}.", mValue, JoinNames(LuaCallRules::AssetKindNames())));
                        break;
                    case LuaCallRules::Role::ARRAY_ELEMENT:
                    {
                        const auto elements = LuaCallRules::ArrayElements();
                        if(std::none_of(elements.begin(), elements.end(), [this](const char* element) { return mValue == element; }))
                            Report(mLine, mStart, mEnd, std::format("Unknown Property.Array element type '{}', expected one of {}.", mValue, JoinNames(elements)));
                        break;
                    }
                    case LuaCallRules::Role::OVERLAY_MODE:
                    {
                        const auto modes = LuaCallRules::OverlayModes();
                        if(std::none_of(modes.begin(), modes.end(), [this](const char* mode) { return mValue == mode; }))
                            Report(mLine, mStart, mEnd, std::format("Overlay mode is one of {}.", JoinNames(modes)));
                        break;
                    }
                    case LuaCallRules::Role::ENTITY_NAME: // Entities and widgets can be created at runtime: completed, never flagged
                    case LuaCallRules::Role::WIDGET_NAME:
                        break;
                }
            }

            void ReportWithFix(const String& message, const String& replacement, Severity level = Severity::WARNING)
            {
                Report(mLine, mStart, mEnd, message, level, std::format("Use '{}'", replacement), replacement);
            }

            void CheckAsset(AssetType kind)
            {
                if(mValue.empty())
                    return;
                const String kindName = KindName(kind);
                const String expected = kindName.empty() ? String("an asset") : WithArticle(kindName) + " asset";

                if(mValue.find('\\') != String::npos)
                {
                    String fixed;
                    for(char c : mValue) // Runs of backslashes become one '/'
                    {
                        if(c != '\\')
                            fixed.push_back(c);
                        else if(fixed.empty() || fixed.back() != '/')
                            fixed.push_back('/');
                    }
                    ReportWithFix("Asset paths use forward slashes.", fixed);
                    return;
                }

                if(const auto found = mProject.ByPath.find(mValue); found != mProject.ByPath.end())
                {
                    const LuaDiagnostics::Project::Asset& asset = mProject.Assets[found->second];
                    if(kind != AssetType::NONE && asset.Type != kind)
                    {
                        const String actual = KindName(asset.Type);
                        Report(mLine, mStart, mEnd, std::format("'{}' is {} asset, {} expects {}.", mValue, actual.empty() ? String("another kind of") : WithArticle(actual), mCallName, expected));
                    }
                    return;
                }

                // "Assets/Textures/A.png", "./Assets/...", "/Assets/...": paths are relative to the Assets folder
                std::string_view stripped(mValue);
                if(stripped.starts_with("./"))
                    stripped.remove_prefix(2);
                else if(stripped.starts_with("/"))
                    stripped.remove_prefix(1);
                if(stripped.size() > 7 && ToLower(stripped.substr(0, 7)) == "assets/")
                {
                    const String rest(stripped.substr(7));
                    if(mProject.ByPath.contains(rest))
                    {
                        ReportWithFix("Asset paths are relative to the Assets folder.", rest);
                        return;
                    }
                }

                if(const auto caseMatch = mProject.ByLowerPath.find(ToLower(mValue)); caseMatch != mProject.ByLowerPath.end())
                {
                    const String& path = mProject.Assets[caseMatch->second].Path;
                    ReportWithFix(std::format("Asset paths are case sensitive (the Android APK too): the asset is '{}'.", path), path);
                    return;
                }

                if(!mValue.starts_with("Engine://") && !mProject.AssetsDirectory.empty())
                {
                    std::error_code error;
                    if(std::filesystem::is_regular_file(mProject.AssetsDirectory / Path(mValue), error))
                    {
                        Report(mLine, mStart, mEnd, std::format("'{}' is not imported yet: import it from the Content Browser.", mValue), Severity::INFO);
                        return;
                    }
                }

                // The same file name elsewhere: probably moved
                const LuaDiagnostics::Project::Asset* moved = nullptr;
                int movedCount = 0;
                if(const auto sameName = mProject.ByLowerFileName.find(ToLower(FileNameOf(mValue))); sameName != mProject.ByLowerFileName.end())
                {
                    for(size_t index : sameName->second)
                    {
                        const LuaDiagnostics::Project::Asset& asset = mProject.Assets[index];
                        if(kind == AssetType::NONE || asset.Type == kind)
                        {
                            moved = &asset;
                            movedCount++;
                        }
                    }
                }
                if(movedCount == 1)
                    ReportWithFix(std::format("No asset '{}' in this project, did you mean '{}'?", mValue, moved->Path), moved->Path);
                else
                {
                    const char* extensions = KindExtensions(kind);
                    Report(mLine, mStart, mEnd, std::format("No asset '{}' in this project, {} expects {}{} relative to the Assets folder.", mValue, mCallName, expected,
                                                            *extensions ? std::format(" ({})", extensions) : String()));
                }
            }

            // Mirrors ScriptEngine::ResolveModule: "Scripts.Game.State", "Scripts/Game/State(.lua)", or a file name unique in the project
            void CheckModule()
            {
                if(mValue.empty())
                    return;
                String key = mValue;
                std::replace(key.begin(), key.end(), '\\', '/');
                if(key.size() > 4 && ToLower(key.substr(key.size() - 4)) == ".lua")
                    key.resize(key.size() - 4);
                if(key.find('/') == String::npos)
                    std::replace(key.begin(), key.end(), '.', '/');
                const String wanted = ToLower(key + ".lua");
                if(mProject.Modules.contains(wanted))
                    return;

                const String suffix = "/" + wanted;
                Vector<String> candidates;
                for(const auto& [lowerPath, index] : mProject.Modules)
                {
                    if(lowerPath.size() > suffix.size() && lowerPath.ends_with(suffix))
                        candidates.push_back(mProject.Assets[index].Path);
                }
                if(candidates.size() == 1)
                    return;
                if(candidates.empty())
                    Report(mLine, mStart, mEnd, std::format("No script asset '{}.lua' in the project (paths are relative to the Assets folder).", key));
                else
                {
                    std::sort(candidates.begin(), candidates.end());
                    Report(mLine, mStart, mEnd, std::format("'{}' is ambiguous, use the full path: {}.", mValue, Join(candidates)));
                }
            }

            void CheckScriptName()
            {
                if(mProject.ScriptStems.contains(mValue))
                    return;
                // "Scripts/Player.lua", "Scripts.Player": the file name without extension
                String stem = mValue;
                if(stem.size() > 4 && ToLower(stem.substr(stem.size() - 4)) == ".lua")
                    stem.resize(stem.size() - 4);
                if(const size_t separator = stem.find_last_of("/."); separator != String::npos)
                    stem = stem.substr(separator + 1);
                const String message = std::format("No script named '{}' in this project: {} takes the script's file name without extension.", mValue, mCallName);
                if(stem != mValue && mProject.ScriptStems.contains(stem))
                    ReportWithFix(message, stem);
                else
                    Report(mLine, mStart, mEnd, message);
            }

            // A global 'function OnUpate(' close to an engine callback
            void CheckCallbackName(int index)
            {
                if(index + 2 >= static_cast<int>(mTokens.size()))
                    return;
                const Token& name = mTokens[static_cast<size_t>(index + 1)];
                if(!IsPlainName(name) || !IsOp(mTokens[static_cast<size_t>(index + 2)], "("))
                    return;
                if(index > 0 && IsKeyword(mTokens[static_cast<size_t>(index - 1)]) && mTokens[static_cast<size_t>(index - 1)].Text == "local")
                    return;
                if(std::find(CALLBACKS.begin(), CALLBACKS.end(), name.Text) != CALLBACKS.end() || name.Text.size() < 2 || ToLower(name.Text.substr(0, 2)) != "on")
                    return;

                std::string_view closest;
                int best = 3;
                for(std::string_view callback : CALLBACKS)
                {
                    const int distance = ToLower(callback) == ToLower(name.Text) ? 0 : EditDistance(name.Text, callback);
                    if(distance < best)
                    {
                        best = distance;
                        closest = callback;
                    }
                }
                if(closest.empty())
                    return;
                Report(name.Line, name.Column, name.Column + CodePoints(name.Text),
                       std::format("'{}' is not a Surge callback and never runs on its own, did you mean '{}'?", name.Text, closest), Severity::WARNING,
                       std::format("Rename to '{}'", closest), String(closest));
            }

            // -------------------- Code checks

            // The names before a member/call at token i ("entity", "TransformC" for entity.TransformC.Position, calls marked: x():y),
            // false when it isn't a plain chain (an index, a string, a parenthesized expression)
            bool ReadChain(int i, Vector<String>& outNames, Vector<bool>& outCalls) const
            {
                outNames.clear();
                outCalls.clear();
                int k = i;
                while(k >= 0)
                {
                    bool called = false;
                    if(IsOp(mTokens[static_cast<size_t>(k)], ")")) // name(...)
                    {
                        int depth = 0;
                        while(k >= 0)
                        {
                            if(IsOp(mTokens[static_cast<size_t>(k)], ")"))
                                depth++;
                            else if(IsOp(mTokens[static_cast<size_t>(k)], "(") && --depth == 0)
                                break;
                            k--;
                        }
                        k--;
                        called = true;
                    }
                    if(k < 0 || !IsPlainName(mTokens[static_cast<size_t>(k)]))
                        return false;
                    outNames.insert(outNames.begin(), String(mTokens[static_cast<size_t>(k)].Text));
                    outCalls.insert(outCalls.begin(), called);
                    if(k >= 2 && (IsOp(mTokens[static_cast<size_t>(k - 1)], ".") || IsOp(mTokens[static_cast<size_t>(k - 1)], ":")))
                    {
                        k -= 2;
                        continue;
                    }
                    break;
                }
                return !outNames.empty();
            }

            LuaCompletion::Environment MakeEnvironment(int line) const
            {
                LuaCompletion::Environment environment;
                environment.Symbols = mCode.Symbols;
                environment.Line = line;
                environment.ModuleSymbols = mCode.ModuleSymbols;
                return environment;
            }

            // A Surge class the checks trust to be complete: not Lua's library (only partly listed), not a project ---@class (tables are open)
            static const LuaApi::Class* SurgeClass(const LuaCompletion::TypeRef& type)
            {
                if(type.Kind != LuaCompletion::TypeRef::Category::API || LuaApi::IsProjectType(type.Name))
                    return nullptr;
                const LuaApi::Class* owner = LuaApi::FindClass(type.Name);
                return owner && !owner->Library && !owner->Members.empty() ? owner : nullptr;
            }

            void CheckCode()
            {
                // Every plain name assigned somewhere (a, b = 1, 2 defines both; the parser keeps the last one only): never undefined
                for(size_t i = 1; i < mTokens.size(); i++)
                {
                    if(!IsOp(mTokens[i], "="))
                        continue;
                    for(size_t k = i; k >= 1 && IsPlainName(mTokens[k - 1]); k -= 2)
                    {
                        if(k >= 2 && (IsOp(mTokens[k - 2], ".") || IsOp(mTokens[k - 2], ":")))
                            break; // a.b = ...: a field
                        mAssigned.insert(String(mTokens[k - 1].Text));
                        if(k < 2 || !IsOp(mTokens[k - 2], ","))
                            break;
                    }
                }

                Vector<char> brackets; // Open ( [ { while scanning, for table constructor keys
                std::unordered_set<String> reportedGlobals;
                Vector<String> chain;
                Vector<bool> calls;
                for(int i = 0; i < static_cast<int>(mTokens.size()); i++)
                {
                    const Token& token = mTokens[static_cast<size_t>(i)];
                    const Token* previous = i > 0 ? &mTokens[static_cast<size_t>(i - 1)] : nullptr;
                    const Token* next = i + 1 < static_cast<int>(mTokens.size()) ? &mTokens[static_cast<size_t>(i + 1)] : nullptr;
                    if(token.Type == TokenType::OP)
                    {
                        if(token.Text == "(" || token.Text == "[" || token.Text == "{")
                        {
                            if(token.Text == "(")
                                CheckArgumentCount(i);
                            brackets.push_back(token.Text[0]);
                        }
                        else if((token.Text == ")" || token.Text == "]" || token.Text == "}") && !brackets.empty())
                            brackets.pop_back();
                        continue;
                    }
                    if(!IsPlainName(token))
                        continue;

                    const bool member = previous && (IsOp(*previous, ".") || IsOp(*previous, ":"));
                    if(member)
                    {
                        CheckMember(i, chain, calls);
                        continue;
                    }

                    // Not a variable read: a label (::name::, goto name), an attribute (<const>), a table constructor key ({ Speed = 5 })
                    if((previous && (IsOp(*previous, "::") || (previous->Type == TokenType::NAME && previous->Text == "goto"))) || (previous && IsOp(*previous, "<") && next && IsOp(*next, ">")))
                        continue;
                    const bool assigned = next && IsOp(*next, "=");
                    if(assigned && !brackets.empty() && brackets.back() == '{' && previous && (IsOp(*previous, "{") || IsOp(*previous, ",") || IsOp(*previous, ";")))
                        continue;
                    CheckGlobal(token, reportedGlobals);
                }
            }

            // A name that is no local in scope, no global of this file, nothing the runtime provides and nothing Surge declares
            void CheckGlobal(const Token& token, std::unordered_set<String>& reported)
            {
                const String name(token.Text);
                if(std::find(IMPLICIT_NAMES.begin(), IMPLICIT_NAMES.end(), token.Text) != IMPLICIT_NAMES.end())
                    return;
                if(LuaSymbols::FindVisible(*mCode.Symbols, name, token.Line) || mAssigned.contains(name))
                    return;
                if(mCode.RuntimeGlobals && mCode.RuntimeGlobals->contains(name))
                    return;
                if(LuaApi::FindGlobalFunction(name) || LuaApi::FindClass(name))
                    return;
                const bool first = reported.insert(name).second;
                Report(token.Line, token.Column, token.Column + CodePoints(token.Text),
                       first ? std::format("Undefined global '{}': nothing defines it in this script, Lua or Surge (a typo, or a local declared below this line?). Reading it gives nil.", name)
                             : std::format("Undefined global '{}'.", name));
            }

            // entity.TransformC.Positon, Key.SPACEE: a member a Surge type doesn't have
            void CheckMember(int i, Vector<String>& chain, Vector<bool>& calls)
            {
                if(i < 2 || !ReadChain(i - 2, chain, calls))
                    return;
                const Token& token = mTokens[static_cast<size_t>(i)];
                const LuaApi::Class* owner = SurgeClass(LuaCompletion::Resolve(MakeEnvironment(token.Line), chain, calls));
                if(!owner || LuaApi::FindMember(owner->Name, token.Text))
                    return;
                Report(token.Line, token.Column, token.Column + CodePoints(token.Text),
                       std::format("'{}' is not a member of {} (SurgeAPI.lua lists every member of Surge's types).", token.Text, owner->Name));
            }

            // Physics.Raycast(a, b, c, d, e): more arguments than a Surge function takes (an expanding last argument only adds more)
            void CheckArgumentCount(int open)
            {
                if(open < 1 || !IsPlainName(mTokens[static_cast<size_t>(open - 1)]))
                    return;
                Vector<String> chain;
                Vector<bool> calls;
                if(!ReadChain(open - 1, chain, calls) || calls.back())
                    return;
                // function Foo(a, b): a definition, not a call
                const int chainStart = open - 1 - static_cast<int>(chain.size() - 1) * 2;
                if(chainStart > 0 && mTokens[static_cast<size_t>(chainStart - 1)].Type == TokenType::NAME && mTokens[static_cast<size_t>(chainStart - 1)].Text == "function")
                    return;

                const Token& callee = mTokens[static_cast<size_t>(open - 1)];
                const LuaApi::Member* function = nullptr;
                String owner;
                const bool colon = chain.size() > 1 && IsOp(mTokens[static_cast<size_t>(open - 2)], ":");
                if(chain.size() == 1)
                {
                    if(!LuaSymbols::FindVisible(*mCode.Symbols, chain[0], callee.Line))
                        function = LuaApi::FindGlobalFunction(chain[0]);
                }
                else
                {
                    const Vector<String> receiver(chain.begin(), chain.end() - 1);
                    const Vector<bool> receiverCalls(calls.begin(), calls.end() - 1);
                    if(const LuaApi::Class* type = SurgeClass(LuaCompletion::Resolve(MakeEnvironment(callee.Line), receiver, receiverCalls)))
                    {
                        function = LuaApi::FindMember(type->Name, chain.back());
                        owner = type->Name;
                    }
                }
                // Lua's standard library (Line < 0) is only partly described, varargs take anything
                if(!function || function->Kind != LuaApi::MemberKind::FUNCTION || function->Line < 0)
                    return;
                if(std::any_of(function->Params.begin(), function->Params.end(), [](const LuaApi::Param& param) { return param.Name == "..."; }))
                    return;

                // Top level commas up to the matching ')'. An inline function(a, b) ... end is one argument: commas inside a block
                // (function/if/do/repeat ... end/until; for and while open theirs with 'do') belong to its code
                int arguments = 0;
                int depth = 0;
                int blocks = 0;
                bool empty = true;
                for(size_t k = static_cast<size_t>(open) + 1; k < mTokens.size(); k++)
                {
                    const Token& token = mTokens[k];
                    if(token.Type == TokenType::NAME)
                    {
                        if(token.Text == "function" || token.Text == "if" || token.Text == "do" || token.Text == "repeat")
                            blocks++;
                        else if((token.Text == "end" || token.Text == "until") && blocks > 0)
                            blocks--;
                    }
                    else if(IsOp(token, "(") || IsOp(token, "[") || IsOp(token, "{"))
                        depth++;
                    else if(IsOp(token, ")") || IsOp(token, "]") || IsOp(token, "}"))
                    {
                        if(depth == 0)
                            break;
                        depth--;
                    }
                    else if(depth == 0 && blocks == 0 && IsOp(token, ","))
                        arguments++;
                    empty = false;
                }
                arguments += empty ? 0 : 1;

                // obj:f() passes obj too; Class.Method(obj, ...) passes it by hand
                int accepted = static_cast<int>(function->Params.size());
                if(function->Method && !colon)
                    accepted++;
                if(!function->Method && colon)
                    arguments++;
                if(arguments <= accepted)
                    return;
                const String name = owner.empty() ? function->Name : owner + (function->Method ? ":" : ".") + function->Name;
                Report(callee.Line, callee.Column, callee.Column + CodePoints(callee.Text),
                       std::format("{} takes {} argument{}, {} given: the extra ones are ignored.", name, accepted, accepted == 1 ? "" : "s", arguments));
            }

        private:
            std::string_view mSource;
            const LuaDiagnostics::Project& mProject;
            const LuaDiagnostics::CodeContext& mCode;
            std::unordered_set<String> mAssigned; // Plain names some statement assigns
            Vector<Token> mTokens;
            Vector<Diagnostic> mDiagnostics;
            Vector<String> mLayers;

            // The string being checked
            String mValue;
            String mCallName;
            int mLine = 0;
            int mStart = 0;
            int mEnd = 0;
        };
    } // namespace

    void LuaDiagnostics::Project::Build()
    {
        ByPath.clear();
        ByLowerPath.clear();
        Modules.clear();
        ByLowerFileName.clear();
        ScriptStems.clear();
        ByPath.reserve(Assets.size());
        ByLowerPath.reserve(Assets.size());
        for(size_t i = 0; i < Assets.size(); i++)
        {
            const Asset& asset = Assets[i];
            ByPath.try_emplace(asset.Path, i);
            ByLowerPath.try_emplace(ToLower(asset.Path), i);
            ByLowerFileName[ToLower(FileNameOf(asset.Path))].push_back(i);
            if(asset.Type == AssetType::SCRIPT && !asset.Path.starts_with("Engine://"))
            {
                ScriptStems.insert(StemOf(asset.Path));
                Modules.try_emplace(ToLower(asset.Path), i);
            }
        }
    }

    Vector<LuaDiagnostics::Diagnostic> LuaDiagnostics::Check(std::string_view source, const Project& project, const CodeContext& code)
    {
        return Checker(source, project, code).Run();
    }

} // namespace Surge
