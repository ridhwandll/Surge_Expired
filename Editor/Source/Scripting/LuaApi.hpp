// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/String.hpp"
#include "Surge/Core/Vector.hpp"
#include <cstdint>
#include <string_view>

// The Lua API the Script Editor knows: SurgeAPI.lua's annotations (classes, parents, fields, functions with ---@param / ---@return and
// their doc comments, enums, global tables) plus Lua's standard library as the engine opens it. Parsed once, on first use.
// Plus the project's own types: the ---@class declarations of its scripts (SetProjectClasses, from the ScriptChecker), looked up after
// the Surge ones by the same functions. Drives the completion, parameter info, quick info, type coloring, the checks and Alt+G
namespace Surge::LuaApi
{
    // Path of the Lua API definitions, relative to the working directory (the repository root)
    constexpr const char* SURGE_API_PATH = "Engine/Source/Surge/ScriptEngine/Intellisense/SurgeAPI.lua";

    enum class MemberKind
    {
        FUNCTION,
        FIELD,
        ENUM_MEMBER
    };

    struct Param
    {
        String Name;
        String Type;
        String Doc;
        bool Optional = false; // name? or a |nil type
    };

    struct Member
    {
        String Name;
        MemberKind Kind = MemberKind::FIELD;
        String Type;            // Fields: their type as written ("TransformComponent|nil")
        Vector<Param> Params;   // Functions
        Vector<String> Returns; // Functions: return types as written
        String Doc;
        bool Method = false;    // function A:B(): called with ':'
        int Line = -1;          // In SurgeAPI.lua, -1 for the standard library
    };

    struct Class
    {
        String Name;
        String Parent;       // ---@class UIButton : UIImage
        String Doc;
        bool Global = false; // A global table with this name exists (Physics = {}): reachable from scripts as a name
        bool Enum = false;
        bool Library = false; // Lua's standard library (math, string, ...), not Surge
        Vector<Member> Members;
        int Line = -1;
        uint64_t Script = 0; // A project class: the script asset declaring it (its members' lines are in it). 0: SurgeAPI.lua / Lua's library
    };

    const Vector<Class>& GetClasses();
    const Vector<Member>& GetGlobalFunctions(); // print, pairs, require, ... and global functions SurgeAPI.lua declares

    const Class* FindClass(std::string_view name);
    // A member of a class or one of its parents
    const Member* FindMember(std::string_view className, std::string_view memberName);
    // Every member of a class and its parents (a child's member hides the parent's with the same name)
    Vector<const Member*> CollectMembers(std::string_view className);
    const Member* FindGlobalFunction(std::string_view name);

    // "RaycastHit|nil" -> "RaycastHit", "Vec3?" -> "Vec3", "string" -> "string"; empty for arrays, functions and unions of several types
    String BaseType(std::string_view type);
    // "(origin, direction, maxDistance, layerMask?)" / with types: "(origin: Vec3, ...)"
    String FormatParams(const Member& member, bool withTypes);
    String FormatReturns(const Member& member); // "RaycastHit|nil", "" when it returns nothing

    // A Surge class, enum or global table (colored as a type), not the standard library
    bool IsSurgeType(std::string_view name);
    bool IsProjectType(std::string_view name); // A ---@class of the project's scripts

    // The project's ---@class types, replaced as a whole. Pointers FindClass/FindMember returned into the previous set are gone after it:
    // only called between frames (Editor::OnUpdate, before any panel draws)
    void SetProjectClasses(Vector<Class> classes);
    const Vector<Class>& GetProjectClasses();

    // Alt+G: where a name is defined in SurgeAPI.lua (qualifier empty: a global, a class or an enum; otherwise a member of that class,
    // of the class a field of that name holds (TransformC.Position), or the first member with that name)
    struct Definition
    {
        String Qualifier;
        String Name;
        int Line = 0;
        uint64_t Script = 0; // A project class or member: in this script asset, not SurgeAPI.lua
    };
    const Definition* FindDefinition(std::string_view qualifier, std::string_view name);

} // namespace Surge::LuaApi
