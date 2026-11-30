// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Scripting/LuaApi.hpp"
#include "Surge/Utility/Filesystem.hpp"
#include <algorithm>
#include <unordered_map>

namespace Surge
{
    namespace
    {
        using LuaApi::Class;
        using LuaApi::Member;
        using LuaApi::MemberKind;
        using LuaApi::Param;

        struct ApiData
        {
            Vector<Class> Classes;
            Vector<Member> GlobalFunctions;
            Vector<LuaApi::Definition> Definitions;
            std::unordered_map<String, size_t> ClassIndex;
            bool Loaded = false;
        };
        ApiData sApi;

        // The project's ---@class types (SetProjectClasses), searched after the Surge API
        struct ProjectData
        {
            Vector<Class> Classes;
            Vector<LuaApi::Definition> Definitions;
            std::unordered_map<String, size_t> ClassIndex;
        };
        ProjectData sProject;

        constexpr bool IsNameStart(unsigned char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c >= 0x80; }
        constexpr bool IsNameChar(unsigned char c) { return IsNameStart(c) || (c >= '0' && c <= '9'); }

        size_t NameLength(std::string_view text)
        {
            size_t length = 0;
            while(length < text.size() && IsNameChar(static_cast<unsigned char>(text[length])))
                length++;
            return length;
        }

        std::string_view Trim(std::string_view text)
        {
            while(!text.empty() && (text.front() == ' ' || text.front() == '\t'))
                text.remove_prefix(1);
            while(!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r'))
                text.remove_suffix(1);
            return text;
        }

        // A type as written, up to the first space outside brackets: "table<string, number>", "fun(x: number)", "Vec3|nil"
        std::string_view ReadType(std::string_view text, size_t& outEnd)
        {
            int depth = 0;
            size_t i = 0;
            while(i < text.size())
            {
                const char c = text[i];
                if(c == '<' || c == '(' || c == '{' || c == '[')
                    depth++;
                else if((c == '>' || c == ')' || c == '}' || c == ']') && depth > 0)
                    depth--;
                else if((c == ' ' || c == '\t') && depth == 0)
                    break;
                i++;
            }
            outEnd = i;
            return text.substr(0, i);
        }

        Class& GetOrCreateClass(std::string_view name)
        {
            if(const auto it = sApi.ClassIndex.find(String(name)); it != sApi.ClassIndex.end())
                return sApi.Classes[it->second];
            Class created;
            created.Name = String(name);
            sApi.Classes.push_back(std::move(created));
            sApi.ClassIndex[String(name)] = sApi.Classes.size() - 1;
            return sApi.Classes.back();
        }

        Member* FindOwnMember(Class& owner, std::string_view name)
        {
            for(Member& member : owner.Members)
            {
                if(member.Name == name)
                    return &member;
            }
            return nullptr;
        }

        void AddDefinition(std::string_view qualifier, std::string_view name, int line)
        {
            if(line >= 0)
                sApi.Definitions.push_back({ String(qualifier), String(name), line });
        }

        // "SPACE = 32, -- doc" inside an enum / constant table
        void AddTableMembers(Class& owner, std::string_view text, int line)
        {
            size_t i = 0;
            const size_t comment = text.find("--");
            const std::string_view doc = comment == std::string_view::npos ? std::string_view() : Trim(text.substr(comment + 2));
            const std::string_view code = text.substr(0, comment);
            while(i < code.size())
            {
                const unsigned char c = static_cast<unsigned char>(code[i]);
                if(!IsNameStart(c) || (i > 0 && IsNameChar(static_cast<unsigned char>(code[i - 1]))))
                {
                    i++;
                    continue;
                }
                const size_t length = NameLength(code.substr(i));
                size_t j = i + length;
                while(j < code.size() && code[j] == ' ')
                    j++;
                if(j < code.size() && code[j] == '=' && (j + 1 >= code.size() || code[j + 1] != '=') && !FindOwnMember(owner, code.substr(i, length)))
                {
                    Member member;
                    member.Name = String(code.substr(i, length));
                    member.Kind = MemberKind::ENUM_MEMBER;
                    size_t valueStart = j + 1;
                    while(valueStart < code.size() && code[valueStart] == ' ')
                        valueStart++;
                    member.Type = valueStart < code.size() && (code[valueStart] == '"' || code[valueStart] == '\'') ? "string" : "integer";
                    member.Doc = String(doc);
                    member.Line = line;
                    owner.Members.push_back(std::move(member));
                    AddDefinition(owner.Name, code.substr(i, length), line);
                }
                i += length;
            }
        }

        // Comment state between declarations: the doc lines, ---@param and ---@return of the function that follows
        struct Pending
        {
            Vector<String> Doc;
            Vector<Param> Params;
            Vector<String> Returns;

            void Clear()
            {
                Doc.clear();
                Params.clear();
                Returns.clear();
            }

            String JoinDoc() const
            {
                String text;
                for(const String& line : Doc)
                {
                    if(!text.empty())
                        text += '\n';
                    text += line;
                }
                return text;
            }
        };

        void ParseSurgeApi()
        {
            String source;
            if(!Filesystem::ReadTextFile(LuaApi::SURGE_API_PATH, source))
            {
                Log<Severity::Warn>("[ScriptEditor] {} not found: no Surge API completion, highlighting or Alt+G into it", LuaApi::SURGE_API_PATH);
                return;
            }

            Pending pending;
            String currentClass;   // Owner of the ---@field lines that follow
            String openTable;      // Inside a multi line "Key = {"
            const std::string_view view(source);
            size_t position = 0;
            int lineIndex = -1;
            while(position < view.size())
            {
                size_t lineEnd = view.find('\n', position);
                if(lineEnd == std::string_view::npos)
                    lineEnd = view.size();
                const std::string_view rawLine = view.substr(position, lineEnd - position);
                position = lineEnd + 1;
                lineIndex++;
                const std::string_view line = Trim(rawLine);

                if(!openTable.empty())
                {
                    if(line.starts_with("}"))
                        openTable.clear();
                    else if(!line.starts_with("--"))
                        AddTableMembers(GetOrCreateClass(openTable), line, lineIndex);
                    continue;
                }

                if(line.starts_with("---@class ") || line.starts_with("---@enum "))
                {
                    const bool isEnum = line.starts_with("---@enum ");
                    const std::string_view rest = Trim(line.substr(isEnum ? 9 : 10));
                    const size_t length = NameLength(rest);
                    if(length == 0)
                        continue;
                    Class& owner = GetOrCreateClass(rest.substr(0, length));
                    owner.Enum = owner.Enum || isEnum;
                    owner.Line = lineIndex;
                    if(owner.Doc.empty())
                        owner.Doc = pending.JoinDoc();
                    const size_t colon = rest.find(':', length);
                    if(colon != std::string_view::npos)
                    {
                        const std::string_view parent = Trim(rest.substr(colon + 1));
                        owner.Parent = String(parent.substr(0, NameLength(parent)));
                    }
                    currentClass = owner.Name;
                    AddDefinition({}, owner.Name, lineIndex);
                    pending.Clear();
                }
                else if(line.starts_with("---@field "))
                {
                    std::string_view rest = Trim(line.substr(10));
                    for(std::string_view scope : { "public ", "private ", "protected ", "package " })
                    {
                        if(rest.starts_with(scope))
                            rest = Trim(rest.substr(scope.size()));
                    }
                    const size_t length = NameLength(rest);
                    if(length == 0 || currentClass.empty())
                        continue;
                    size_t typeEnd = 0;
                    const std::string_view afterName = Trim(rest.substr(length + (length < rest.size() && rest[length] == '?' ? 1 : 0)));
                    const std::string_view type = ReadType(afterName, typeEnd);
                    Class& owner = GetOrCreateClass(currentClass);
                    if(!FindOwnMember(owner, rest.substr(0, length)))
                    {
                        Member member;
                        member.Name = String(rest.substr(0, length));
                        member.Kind = MemberKind::FIELD;
                        member.Type = String(type);
                        member.Doc = String(Trim(afterName.substr(typeEnd)));
                        member.Line = lineIndex;
                        owner.Members.push_back(std::move(member));
                        AddDefinition(owner.Name, rest.substr(0, length), lineIndex);
                    }
                }
                else if(line.starts_with("---@param "))
                {
                    const std::string_view rest = Trim(line.substr(10));
                    const size_t length = rest.starts_with("...") ? 3 : NameLength(rest);
                    if(length == 0)
                        continue;
                    Param param;
                    param.Name = String(rest.substr(0, length));
                    size_t afterLength = length;
                    if(afterLength < rest.size() && rest[afterLength] == '?')
                    {
                        param.Optional = true;
                        afterLength++;
                    }
                    size_t typeEnd = 0;
                    const std::string_view afterName = Trim(rest.substr(afterLength));
                    param.Type = String(ReadType(afterName, typeEnd));
                    param.Doc = String(Trim(afterName.substr(typeEnd)));
                    param.Optional = param.Optional || param.Type.ends_with("|nil") || param.Type.ends_with("?");
                    pending.Params.push_back(std::move(param));
                }
                else if(line.starts_with("---@return "))
                {
                    size_t typeEnd = 0;
                    pending.Returns.push_back(String(ReadType(Trim(line.substr(11)), typeEnd)));
                }
                else if(line.starts_with("---@"))
                    continue; // nodiscard, overload, meta, alias, type, deprecated: nothing completion uses
                else if(line.starts_with("---"))
                    pending.Doc.push_back(String(Trim(line.substr(3))));
                else if(line.starts_with("function "))
                {
                    // function Physics.Raycast(origin, ...) / function UIWidget:SetVisible(...) / function require(name)
                    const std::string_view rest = line.substr(9);
                    const size_t first = NameLength(rest);
                    if(first == 0)
                    {
                        pending.Clear();
                        continue;
                    }
                    String owner;
                    std::string_view name = rest.substr(0, first);
                    bool method = false;
                    size_t parameters = first;
                    if(first < rest.size() && (rest[first] == '.' || rest[first] == ':'))
                    {
                        method = rest[first] == ':';
                        owner = String(name);
                        const std::string_view memberPart = rest.substr(first + 1);
                        name = memberPart.substr(0, NameLength(memberPart));
                        parameters = first + 1 + name.size();
                    }

                    Member member;
                    member.Name = String(name);
                    member.Kind = MemberKind::FUNCTION;
                    member.Method = method;
                    member.Doc = pending.JoinDoc();
                    member.Returns = pending.Returns;
                    member.Line = lineIndex;
                    if(!pending.Params.empty())
                        member.Params = pending.Params;
                    else // No ---@param: the names of the signature
                    {
                        const size_t open = rest.find('(', parameters);
                        const size_t close = rest.find(')', parameters);
                        if(open != std::string_view::npos && close != std::string_view::npos && close > open)
                        {
                            std::string_view list = rest.substr(open + 1, close - open - 1);
                            while(!list.empty())
                            {
                                const size_t comma = list.find(',');
                                const std::string_view item = Trim(list.substr(0, comma));
                                if(!item.empty())
                                    member.Params.push_back({ String(item), {}, {}, false });
                                if(comma == std::string_view::npos)
                                    break;
                                list = list.substr(comma + 1);
                            }
                        }
                    }

                    if(owner.empty())
                    {
                        AddDefinition({}, member.Name, lineIndex);
                        sApi.GlobalFunctions.push_back(std::move(member));
                    }
                    else
                    {
                        Class& ownerClass = GetOrCreateClass(owner);
                        AddDefinition(owner, member.Name, lineIndex);
                        if(Member* existing = FindOwnMember(ownerClass, member.Name)) // A ---@field declared it already: the function wins
                            *existing = std::move(member);
                        else
                            ownerClass.Members.push_back(std::move(member));
                    }
                    pending.Clear();
                }
                else if(!line.empty() && rawLine[0] >= 'A' && rawLine[0] <= 'Z') // Global tables: "Physics = {}", "Key = {", "Math.PI = ..."
                {
                    const size_t length = NameLength(line);
                    std::string_view rest = Trim(line.substr(length));
                    if(!rest.empty() && rest[0] == '.') // Table.Member = value
                    {
                        const std::string_view memberPart = rest.substr(1);
                        const size_t memberLength = NameLength(memberPart);
                        const std::string_view afterMember = Trim(memberPart.substr(memberLength));
                        if(memberLength > 0 && afterMember.starts_with("=") && !afterMember.starts_with("=="))
                        {
                            Class& owner = GetOrCreateClass(line.substr(0, length));
                            if(!FindOwnMember(owner, memberPart.substr(0, memberLength)))
                            {
                                Member member;
                                member.Name = String(memberPart.substr(0, memberLength));
                                member.Kind = MemberKind::FIELD;
                                member.Doc = pending.JoinDoc();
                                member.Line = lineIndex;
                                owner.Members.push_back(std::move(member));
                                AddDefinition(owner.Name, memberPart.substr(0, memberLength), lineIndex);
                            }
                        }
                        pending.Clear();
                        continue;
                    }
                    if(rest.empty() || rest[0] != '=' || (rest.size() > 1 && rest[1] == '='))
                    {
                        pending.Clear();
                        continue;
                    }

                    Class& owner = GetOrCreateClass(line.substr(0, length));
                    owner.Global = true;
                    if(owner.Line < 0)
                    {
                        owner.Line = lineIndex;
                        AddDefinition({}, owner.Name, lineIndex);
                    }
                    if(owner.Doc.empty())
                        owner.Doc = pending.JoinDoc();
                    rest = Trim(rest.substr(1));
                    if(rest.starts_with("{"))
                    {
                        if(rest.find('}') != std::string_view::npos)
                            AddTableMembers(owner, rest.substr(1, rest.find('}') - 1), lineIndex); // UIImageMode = { SIMPLE = 0, SLICED = 1 }
                        else
                            openTable = owner.Name;
                    }
                    pending.Clear();
                }
                else if(!line.starts_with("--")) // Code or a blank line: the comment above was not about what follows
                    pending.Clear();
            }
        }

        // -------------------- Lua's standard library, as ScriptEngine opens it (no io, no debug, os reduced to time functions)
        struct Builtin
        {
            const char* Owner; // "" = global
            const char* Name;
            const char* Params; // "name: type, name?: type", nullptr = a field
            const char* Returns;
            const char* Doc;
        };

        constexpr Builtin BUILTINS[] = {
            { "", "print", "...: any", "", "Writes its arguments to the engine log (the Editor's Console, logcat on Android)" },
            { "", "pairs", "t: table", "function, table", "Iterates every key and value of t, in no particular order" },
            { "", "ipairs", "t: table", "function, table, integer", "Iterates t[1], t[2], ... until the first nil" },
            { "", "next", "t: table, key?: any", "any, any", "The key/value after key (the first pair when key is nil)" },
            { "", "type", "v: any", "string", "\"nil\", \"number\", \"string\", \"boolean\", \"table\", \"function\", \"userdata\" or \"thread\"" },
            { "", "tostring", "v: any", "string", "The value as a string (calls __tostring)" },
            { "", "tonumber", "v: any, base?: integer", "number|nil", "The value as a number, nil when it isn't one" },
            { "", "select", "index: integer|string, ...: any", "any", "The arguments from index on, or their count with \"#\"" },
            { "", "error", "message: any, level?: integer", "", "Raises an error (level 2: blame the caller)" },
            { "", "assert", "v: any, message?: any", "any", "Raises message when v is false or nil, returns its arguments otherwise" },
            { "", "pcall", "f: function, ...: any", "boolean, any", "Calls f in protected mode: false and the error instead of raising it" },
            { "", "xpcall", "f: function, handler: function, ...: any", "boolean, any", "pcall with an error handler (e.g. one adding a traceback)" },
            { "", "require", "name: string", "any", "A module from the Assets folder: \"Scripts.Game.State\" is Assets/Scripts/Game/State.lua. Runs once per session, every caller gets the same value" },
            { "", "setmetatable", "t: table, metatable: table|nil", "table", "Sets the metatable of t, returns t" },
            { "", "getmetatable", "v: any", "table|nil", "The metatable of v" },
            { "", "rawget", "t: table, key: any", "any", "t[key] without __index" },
            { "", "rawset", "t: table, key: any, value: any", "table", "t[key] = value without __newindex" },
            { "", "rawequal", "a: any, b: any", "boolean", "a == b without __eq" },
            { "", "rawlen", "v: table|string", "integer", "#v without __len" },
            { "", "collectgarbage", "option?: string, arg?: integer", "any", "Controls the garbage collector (\"collect\", \"count\", \"step\", ...)" },

            { "math", "abs", "x: number", "number", "Absolute value" },
            { "math", "ceil", "x: number", "integer", "Smallest integer >= x" },
            { "math", "floor", "x: number", "integer", "Largest integer <= x" },
            { "math", "sqrt", "x: number", "number", "Square root" },
            { "math", "sin", "x: number", "number", "Sine (radians)" },
            { "math", "cos", "x: number", "number", "Cosine (radians)" },
            { "math", "tan", "x: number", "number", "Tangent (radians)" },
            { "math", "asin", "x: number", "number", "Arc sine (radians)" },
            { "math", "acos", "x: number", "number", "Arc cosine (radians)" },
            { "math", "atan", "y: number, x?: number", "number", "Arc tangent of y/x, the quadrant from both signs (radians)" },
            { "math", "exp", "x: number", "number", "e^x" },
            { "math", "log", "x: number, base?: number", "number", "Logarithm (natural by default)" },
            { "math", "fmod", "x: number, y: number", "number", "Remainder of x/y, rounded towards zero" },
            { "math", "modf", "x: number", "number, number", "Integral and fractional parts" },
            { "math", "max", "x: number, ...: number", "number", "The largest argument" },
            { "math", "min", "x: number, ...: number", "number", "The smallest argument" },
            { "math", "random", "m?: integer, n?: integer", "number", "[0, 1) without arguments, [1, m] with one, [m, n] with two" },
            { "math", "randomseed", "x?: integer", "", "Seeds the generator" },
            { "math", "tointeger", "x: number", "integer|nil", "x as an integer when it is one" },
            { "math", "type", "x: any", "string|nil", "\"integer\", \"float\" or nil" },
            { "math", "ult", "m: integer, n: integer", "boolean", "m < n as unsigned integers" },
            { "math", "pi", nullptr, "number", "3.14159..." },
            { "math", "huge", nullptr, "number", "Infinity" },
            { "math", "maxinteger", nullptr, "integer", "Largest integer" },
            { "math", "mininteger", nullptr, "integer", "Smallest integer" },

            { "string", "byte", "s: string, i?: integer, j?: integer", "integer", "Character codes of s[i..j]" },
            { "string", "char", "...: integer", "string", "A string of these character codes" },
            { "string", "find", "s: string, pattern: string, init?: integer, plain?: boolean", "integer|nil, integer|nil", "Start and end of the first match" },
            { "string", "format", "format: string, ...: any", "string", "printf style formatting: %d %5.2f %s %q %x" },
            { "string", "gmatch", "s: string, pattern: string", "function", "Iterator over every match" },
            { "string", "gsub", "s: string, pattern: string, replacement: string|table|function, n?: integer", "string, integer", "Replaces matches, returns the count too" },
            { "string", "len", "s: string", "integer", "Length in bytes" },
            { "string", "lower", "s: string", "string", "Lower case copy" },
            { "string", "upper", "s: string", "string", "Upper case copy" },
            { "string", "match", "s: string, pattern: string, init?: integer", "string|nil", "The captures of the first match" },
            { "string", "rep", "s: string, n: integer, sep?: string", "string", "n copies of s" },
            { "string", "reverse", "s: string", "string", "Reversed copy" },
            { "string", "sub", "s: string, i: integer, j?: integer", "string", "s[i..j] (negative indices count from the end)" },

            { "table", "insert", "t: table, pos: integer, value: any", "", "Inserts value at pos (table.insert(t, value) appends)" },
            { "table", "remove", "t: table, pos?: integer", "any", "Removes and returns t[pos] (the last element by default)" },
            { "table", "concat", "t: table, sep?: string, i?: integer, j?: integer", "string", "Joins the strings/numbers of t" },
            { "table", "sort", "t: table, comp?: function", "", "Sorts t in place (comp(a, b): a before b)" },
            { "table", "unpack", "t: table, i?: integer, j?: integer", "any", "Returns t[i], ..., t[j]" },
            { "table", "pack", "...: any", "table", "The arguments in a table, the count in n" },
            { "table", "move", "a1: table, f: integer, e: integer, t: integer, a2?: table", "table", "Copies a1[f..e] to a2[t..]" },

            { "os", "clock", "", "number", "CPU time used by the program, in seconds" },
            { "os", "date", "format?: string, time?: integer", "string|osdate", "Formats a time (\"*t\" returns a table)" },
            { "os", "difftime", "t2: integer, t1?: integer", "number", "Seconds from t1 to t2" },
            { "os", "time", "date?: table", "integer", "Current time, or the time of a date table" },

            { "coroutine", "create", "f: function", "thread", "A coroutine running f" },
            { "coroutine", "resume", "co: thread, ...: any", "boolean, any", "Starts or continues co" },
            { "coroutine", "yield", "...: any", "any", "Suspends the running coroutine" },
            { "coroutine", "status", "co: thread", "string", "\"running\", \"suspended\", \"normal\" or \"dead\"" },
            { "coroutine", "wrap", "f: function", "function", "A function resuming a coroutine running f" },
            { "coroutine", "isyieldable", "", "boolean", "Whether the running code can yield" },
            { "coroutine", "running", "", "thread, boolean", "The running coroutine" },
            { "coroutine", "close", "co: thread", "boolean", "Closes a suspended or dead coroutine" },

            { "utf8", "char", "...: integer", "string", "A string of these code points" },
            { "utf8", "codepoint", "s: string, i?: integer, j?: integer", "integer", "Code points of s[i..j]" },
            { "utf8", "len", "s: string, i?: integer, j?: integer", "integer|nil", "Number of characters" },
            { "utf8", "offset", "s: string, n: integer, i?: integer", "integer", "Byte position of the n-th character" },
            { "utf8", "codes", "s: string", "function", "Iterator over the code points" },
            { "utf8", "charpattern", nullptr, "string", "Pattern matching one UTF-8 character" },
        };

        Vector<Param> ParseParams(std::string_view list)
        {
            Vector<Param> params;
            while(!list.empty())
            {
                const size_t comma = list.find(',');
                const std::string_view item = Trim(list.substr(0, comma));
                if(!item.empty())
                {
                    Param param;
                    const size_t colon = item.find(':');
                    std::string_view name = Trim(item.substr(0, colon));
                    if(name.ends_with("?"))
                    {
                        param.Optional = true;
                        name.remove_suffix(1);
                    }
                    param.Name = String(name);
                    if(colon != std::string_view::npos)
                        param.Type = String(Trim(item.substr(colon + 1)));
                    params.push_back(std::move(param));
                }
                if(comma == std::string_view::npos)
                    break;
                list = list.substr(comma + 1);
            }
            return params;
        }

        Vector<String> ParseReturns(std::string_view list)
        {
            Vector<String> returns;
            while(!list.empty())
            {
                const size_t comma = list.find(',');
                const std::string_view item = Trim(list.substr(0, comma));
                if(!item.empty())
                    returns.push_back(String(item));
                if(comma == std::string_view::npos)
                    break;
                list = list.substr(comma + 1);
            }
            return returns;
        }

        void AddBuiltins()
        {
            for(const Builtin& builtin : BUILTINS)
            {
                Member member;
                member.Name = builtin.Name;
                member.Doc = builtin.Doc;
                if(builtin.Params)
                {
                    member.Kind = MemberKind::FUNCTION;
                    member.Params = ParseParams(builtin.Params);
                    member.Returns = ParseReturns(builtin.Returns);
                }
                else
                {
                    member.Kind = MemberKind::FIELD;
                    member.Type = builtin.Returns;
                }

                if(builtin.Owner[0] == '\0')
                {
                    if(!LuaApi::FindGlobalFunction(member.Name))
                        sApi.GlobalFunctions.push_back(std::move(member));
                    continue;
                }
                Class& owner = GetOrCreateClass(builtin.Owner);
                owner.Global = true;
                owner.Library = true;
                if(!FindOwnMember(owner, member.Name))
                    owner.Members.push_back(std::move(member));
            }
        }

        void EnsureLoaded()
        {
            if(sApi.Loaded)
                return;
            sApi.Loaded = true;
            ParseSurgeApi();
            AddBuiltins();
        }

        const LuaApi::Definition* FindExactDefinition(std::string_view qualifier, std::string_view name)
        {
            for(const Vector<LuaApi::Definition>* definitions : { &sApi.Definitions, &sProject.Definitions })
            {
                for(const LuaApi::Definition& definition : *definitions)
                {
                    if(definition.Name == name && definition.Qualifier == qualifier)
                        return &definition;
                }
            }
            return nullptr;
        }
    } // namespace

    const Vector<LuaApi::Class>& LuaApi::GetClasses()
    {
        EnsureLoaded();
        return sApi.Classes;
    }

    const Vector<LuaApi::Member>& LuaApi::GetGlobalFunctions()
    {
        EnsureLoaded();
        return sApi.GlobalFunctions;
    }

    const LuaApi::Class* LuaApi::FindClass(std::string_view name)
    {
        EnsureLoaded();
        const String key(name);
        if(const auto it = sApi.ClassIndex.find(key); it != sApi.ClassIndex.end())
            return &sApi.Classes[it->second];
        const auto project = sProject.ClassIndex.find(key); // A project class never hides a Surge one
        return project == sProject.ClassIndex.end() ? nullptr : &sProject.Classes[project->second];
    }

    bool LuaApi::IsProjectType(std::string_view name)
    {
        return sProject.ClassIndex.contains(String(name)) && !sApi.ClassIndex.contains(String(name));
    }

    void LuaApi::SetProjectClasses(Vector<Class> classes)
    {
        sProject.Classes = std::move(classes);
        sProject.ClassIndex.clear();
        sProject.Definitions.clear();
        for(size_t i = 0; i < sProject.Classes.size(); i++)
        {
            const Class& owner = sProject.Classes[i];
            sProject.ClassIndex.try_emplace(owner.Name, i); // The first declaration wins when two scripts declare the same name
            sProject.Definitions.push_back({ String(), owner.Name, std::max(owner.Line, 0), owner.Script });
            for(const Member& member : owner.Members)
                sProject.Definitions.push_back({ owner.Name, member.Name, std::max(member.Line, 0), owner.Script });
        }
    }

    const Vector<LuaApi::Class>& LuaApi::GetProjectClasses()
    {
        return sProject.Classes;
    }

    const LuaApi::Member* LuaApi::FindMember(std::string_view className, std::string_view memberName)
    {
        const Class* owner = FindClass(className);
        for(int depth = 0; owner && depth < 16; depth++) // The chain of parents, guarded against cycles
        {
            for(const Member& member : owner->Members)
            {
                if(member.Name == memberName)
                    return &member;
            }
            owner = owner->Parent.empty() ? nullptr : FindClass(owner->Parent);
        }
        return nullptr;
    }

    Vector<const LuaApi::Member*> LuaApi::CollectMembers(std::string_view className)
    {
        Vector<const Member*> members;
        const Class* owner = FindClass(className);
        for(int depth = 0; owner && depth < 16; depth++)
        {
            for(const Member& member : owner->Members)
            {
                const bool hidden = std::any_of(members.begin(), members.end(), [&member](const Member* other) { return other->Name == member.Name; });
                if(!hidden)
                    members.push_back(&member);
            }
            owner = owner->Parent.empty() ? nullptr : FindClass(owner->Parent);
        }
        return members;
    }

    const LuaApi::Member* LuaApi::FindGlobalFunction(std::string_view name)
    {
        EnsureLoaded(); // Returns right away while loading (AddBuiltins calls this)
        for(const Member& member : sApi.GlobalFunctions)
        {
            if(member.Name == name)
                return &member;
        }
        return nullptr;
    }

    String LuaApi::BaseType(std::string_view type)
    {
        type = Trim(type);
        if(type.ends_with("|nil"))
            type.remove_suffix(4);
        if(type.starts_with("nil|"))
            type.remove_prefix(4);
        if(type.ends_with("?"))
            type.remove_suffix(1);
        if(type.empty() || type.find_first_of("|[]()<>{} ,") != std::string_view::npos)
            return {};
        return String(type);
    }

    String LuaApi::FormatParams(const Member& member, bool withTypes)
    {
        String text = "(";
        for(size_t i = 0; i < member.Params.size(); i++)
        {
            const Param& param = member.Params[i];
            if(i > 0)
                text += ", ";
            text += param.Name;
            if(param.Optional && param.Name != "...")
                text += '?';
            if(withTypes && !param.Type.empty())
                text += ": " + param.Type;
        }
        return text + ")";
    }

    String LuaApi::FormatReturns(const Member& member)
    {
        String text;
        for(size_t i = 0; i < member.Returns.size(); i++)
            text += (i > 0 ? ", " : "") + member.Returns[i];
        return text;
    }

    bool LuaApi::IsSurgeType(std::string_view name)
    {
        const Class* owner = FindClass(name);
        return owner && !owner->Library;
    }

    const LuaApi::Definition* LuaApi::FindDefinition(std::string_view qualifier, std::string_view name)
    {
        EnsureLoaded();
        // The class and its parents
        if(!qualifier.empty())
        {
            const Class* owner = FindClass(qualifier);
            for(int depth = 0; owner && depth < 16; depth++)
            {
                if(const Definition* found = FindExactDefinition(owner->Name, name))
                    return found;
                owner = owner->Parent.empty() ? nullptr : FindClass(owner->Parent);
            }
        }
        else if(const Definition* found = FindExactDefinition({}, name))
            return found;

        // A field holding a class: entity.TransformC.Position looks in TransformComponent
        if(!qualifier.empty())
        {
            for(const Class& owner : sApi.Classes)
            {
                for(const Member& field : owner.Members)
                {
                    if(field.Name != qualifier || field.Kind != MemberKind::FIELD)
                        continue;
                    const String type = BaseType(field.Type);
                    if(!type.empty() && FindMember(type, name))
                    {
                        if(const Class* holder = FindClass(type))
                        {
                            for(const Class* walk = holder; walk;)
                            {
                                if(const Definition* found = FindExactDefinition(walk->Name, name))
                                    return found;
                                walk = walk->Parent.empty() ? nullptr : FindClass(walk->Parent);
                            }
                        }
                    }
                }
            }
        }

        // The receiver's type is unknown (a local): the first member with that name
        for(const Definition& definition : sApi.Definitions)
        {
            if(!definition.Qualifier.empty() && definition.Name == name)
                return &definition;
        }
        return nullptr;
    }

} // namespace Surge
