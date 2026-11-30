// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/String.hpp"
#include "Surge/Core/Vector.hpp"
#include <climits>
#include <string_view>

// Definitions in one Lua source for the Script Editor's navigation (Alt+G, Alt+M). One tolerant pass over the tokens:
// half typed code still yields what it can, nothing is evaluated
namespace Surge::LuaSymbols
{
    enum class SymbolKind
    {
        FUNCTION,
        LOCAL,
        PARAMETER,
        GLOBAL,
        FIELD // a.b = ..., function a.b(), { b = ... } (Qualifier: the table)
    };

    struct Symbol
    {
        String Name;
        String Qualifier;       // Name before the last '.'/':' ("Player" for function Player:Update), the table a constructor field belongs to
        String Signature;       // Functions: "(entity, dt)"
        String Module;          // local State = require("Scripts.Game.State"): the path
        String Value;           // Locals, globals, fields: the expression assigned, up to the end of its line (completion infers types from it)
        SymbolKind Kind = SymbolKind::GLOBAL;
        bool Local = false;     // Visible from Line to ScopeEnd only
        bool Method = false;    // function A:B()
        int Line = 0;           // 0 based
        int Column = 0;         // In code points, like TextEditor::DocPos::index
        int ScopeEnd = INT_MAX; // Locals: last line of the block they live in
        int BodyEnd = INT_MAX;  // Functions: line of their 'end'

        // The --- lines right above the definition (LuaLS annotations, the syntax SurgeAPI.lua uses)
        String Doc;                // Plain --- lines
        String Type;               // ---@type X; on a table carrying ---@class X: X. Parameters: their ---@param type
        Vector<String> ParamTypes; // Functions: ---@param types, parallel to the signature's parameters ("" when undocumented)
        Vector<String> ParamDocs;
        Vector<String> Returns;    // Functions: ---@return types
        bool DeclaresClass = false; // The ---@class sits on this table: its fields and functions are the class's members
    };

    // A ---@class block: its ---@field lines and the table it sits on (local Player = {}), whose functions are the class's methods
    struct ClassDecl
    {
        struct Field
        {
            String Name;
            String Type;
            String Doc;
            int Line = 0;
        };

        String Name;
        String Parent; // ---@class Boss : Enemy
        String Doc;
        String Table;  // Empty: a declaration on its own (fields only)
        int Line = 0;
        Vector<Field> Fields;
    };

    // outClasses: the ---@class declarations, for the project's types (ScriptChecker)
    Vector<Symbol> Parse(std::string_view source, Vector<ClassDecl>* outClasses = nullptr);
    Vector<String> SplitParameters(std::string_view signature); // "(entity, dt, ...)" -> { "entity", "dt", "..." }
    bool IsKeyword(std::string_view word); // and, end, function, local, nil, ...

    // The lexer under every pass here (and the project checks, LuaDiagnostics): comments skipped, keywords are NAMEs (IsKeyword)
    enum class TokenType
    {
        NAME,
        STRING, // Text: the contents, without quotes or brackets
        NUMBER,
        OP
    };

    struct Token
    {
        TokenType Type = TokenType::OP;
        std::string_view Text; // Into the source
        int Line = 0;
        int Column = 0;        // Code points
        size_t Offset = 0;     // Byte where the token starts (strings: their opening quote)
        bool Closed = true;    // Strings: false when unterminated
    };
    Vector<Token> Tokenize(std::string_view source);

    // The innermost local or parameter called name visible on line, else the first global definition (function or assignment)
    const Symbol* FindVisible(const Vector<Symbol>& symbols, std::string_view name, int line);
    // Definition of qualifier.name in this file (function Player:Update, Player.Speed = ..., { Speed = ... })
    const Symbol* FindMember(const Vector<Symbol>& symbols, std::string_view qualifier, std::string_view name);
    // The innermost function whose body holds line, nullptr at the top level
    const Symbol* FindEnclosingFunction(const Vector<Symbol>& symbols, int line);

    // A name as written in the source, comments and strings skipped (references, rename, highlighting)
    struct Occurrence
    {
        int Line = 0;
        int Column = 0;      // Code points
        bool Member = false; // After '.' or ':': a field or method, not a variable
    };
    Vector<Occurrence> FindOccurrences(std::string_view source, std::string_view name);
    // Every name the source uses after a '.' or ':' (completion's fallback when a receiver's type is unknown), unique
    Vector<String> MemberNames(std::string_view source);

    // TODO / FIXME / HACK / BUG / NOTE and #hashtags (Visual Assist's hashtags) in comments
    struct Tag
    {
        String Kind; // "TODO", ... or the hashtag itself ("#physics")
        String Text; // The rest of its comment line
        int Line = 0;
        int Column = 0;
    };
    Vector<Tag> FindTags(std::string_view source);

} // namespace Surge::LuaSymbols
