// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Scripting/LuaSymbols.hpp"
#include "Surge/Core/String.hpp"
#include "Surge/Core/Vector.hpp"
#include <imgui.h>
#include <functional>
#include <string_view>
#include <unordered_map>
#include <vector>

// The Script Editor's autocomplete, no UI: what is being completed at the cursor (a name, a member after '.'/':', a string argument),
// the type of the receiver (Surge API annotations, callback parameters, local initializers, required modules, the file's tables),
// the candidates, their ranking (prefix, CamelHumps, how often they were picked) and the signature for parameter info
namespace Surge::LuaCompletion
{
    enum class ItemKind
    {
        KEYWORD,
        LOCAL,
        PARAMETER,
        FUNCTION,
        METHOD,
        FIELD,
        TYPE,
        ENUM_MEMBER,
        NAMESPACE, // Lua's libraries, required modules
        SNIPPET,
        VALUE,     // A string argument: an asset path, an entity name, ...
        WORD       // The receiver's type is unknown: member names used in this file
    };

    struct Item
    {
        String Label;  // What gets inserted
        ItemKind Kind = ItemKind::WORD;
        String Detail; // On the row: the signature or the type
        String Owner;  // On the row, dim: the class/table it belongs to
        String Doc;    // The side panel
        bool Callable = false;
        bool HasParams = false;
        int Score = 0;
    };

    enum class Mode
    {
        NONE,
        NAME,
        MEMBER,
        STRING
    };

    // What the cursor is in, from its line alone
    struct Context
    {
        Mode Kind = Mode::NONE;
        String Prefix;      // Typed so far
        int ReplaceStart = 0; // Code points on the line: accepting replaces [ReplaceStart, ReplaceEnd)
        int ReplaceEnd = 0;
        Vector<String> Receiver; // MEMBER: entity.TransformC. -> { "entity", "TransformC" }
        Vector<bool> ReceiverCalls; // Parallel: that name is called (x().y)
        bool MethodCall = false;    // ':'
        Vector<String> Callee;      // STRING: the call the string is an argument of
        int Argument = 0;
        String FirstArgument;       // STRING: the call's first argument when it is a string literal (Property.Asset's kind)
    };

    // The call the cursor is inside of, for parameter info
    struct CallInfo
    {
        bool Valid = false;
        Vector<String> Callee;
        Vector<bool> CalleeCalls;
        bool MethodCall = false;
        int Argument = 0;
        int OpenColumn = 0; // The '('
    };

    Context Analyze(const std::vector<ImWchar>& line, int column);
    CallInfo AnalyzeCall(const std::vector<ImWchar>& line, int column);

    struct TypeRef
    {
        enum class Category
        {
            UNKNOWN,
            API,    // A class of LuaApi (Surge or Lua's library)
            TABLE,  // A table of this file (local M = {}, self)
            MODULE  // A required script
        };
        Category Kind = Category::UNKNOWN;
        String Name; // Class / table name / module path
    };

    struct Environment
    {
        const Vector<LuaSymbols::Symbol>* Symbols = nullptr; // Of the edited file
        int Line = 0;                                        // The cursor's
        std::function<const Vector<LuaSymbols::Symbol>*(const String& module)> ModuleSymbols; // A required script's definitions
    };

    TypeRef Resolve(const Environment& environment, const Vector<String>& chain, const Vector<bool>& calls);
    Vector<Item> CompleteNames(const Environment& environment);
    // source: the file, for the unknown receiver fallback (member names it uses)
    Vector<Item> CompleteMembers(const Environment& environment, const TypeRef& type, bool methodCall, std::string_view source);
    // Filters by prefix (prefix, case insensitive prefix, CamelHumps, substring) and sorts, picks counted in usage rank higher
    void Rank(Vector<Item>& items, const String& prefix, const std::unordered_map<String, int>& usage);

    struct Signature
    {
        String Name;
        Vector<String> Params;    // "origin: Vec3", "layerMask?: integer"
        Vector<String> ParamDocs; // Parallel
        String Returns;
        String Doc;
    };
    bool FindSignature(const Environment& environment, const CallInfo& call, Signature& outSignature);

    // Quick info for the name at a column of a line (the mouse): Surge API members and global functions, API classes/enums/libraries
    // (SurgeAPI.lua's docs), the project's ---@class types, and the script's own functions, fields, modules and locals with their ---
    // annotations. False for keywords, strings, comments and plain values nothing documents
    struct QuickInfo
    {
        String Kind;               // "method", "function", "field", "enum member", "class", "enum", "library", "global table", "parameter", "local"
        String Title;              // Physics.Raycast(origin: Vec3, direction: Vec3, ...)  RETURNS RaycastHit|nil
        String Doc;
        Vector<String> ParamNames; // Documented parameters only
        Vector<String> ParamDocs;  // Parallel
        int Start = 0;             // The name's columns (code points) on the line
        int End = 0;
    };
    bool Describe(const Environment& environment, const std::vector<ImWchar>& line, int column, QuickInfo& outInfo);

    // What ScriptEngine passes an entity callback's parameters (OnUpdate(entity, dt): index 0 -> "Entity"), empty when it has no members
    String CallbackParamType(std::string_view function, int index);

} // namespace Surge::LuaCompletion
