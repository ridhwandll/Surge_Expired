// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Scripting/LuaCompletion.hpp"
#include "Scripting/LuaApi.hpp"
#include "Scripting/LuaSnippets.hpp"
#include <algorithm>
#include <array>
#include <cctype>

namespace Surge
{
    namespace
    {
        using LuaCompletion::Item;
        using LuaCompletion::ItemKind;
        using LuaCompletion::TypeRef;
        using LuaSymbols::Symbol;
        using LuaSymbols::SymbolKind;

        constexpr int MAX_RESOLVE_DEPTH = 4; // local a = b, b = c, ...: initializers followed this deep
        constexpr size_t MAX_ITEMS = 300;
        constexpr size_t MAX_VALUE_PREVIEW = 48;

        constexpr std::array<const char*, 22> KEYWORDS = { "and", "break", "do", "else", "elseif", "end", "false", "for", "function", "goto", "if",
                                                           "in", "local", "nil", "not", "or", "repeat", "return", "then", "true", "until", "while" };

        constexpr bool IsNameGlyph(ImWchar c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c >= 0x80; }
        constexpr bool IsDigit(ImWchar c) { return c >= '0' && c <= '9'; }

        String ToString(const std::vector<ImWchar>& line, int from, int to)
        {
            String text;
            for(int i = std::max(from, 0); i < to && i < static_cast<int>(line.size()); i++)
                text.push_back(line[static_cast<size_t>(i)] < 0x80 ? static_cast<char>(line[static_cast<size_t>(i)]) : '?');
            return text;
        }

        // -------------------- Line scanning

        struct Bracket
        {
            ImWchar Open = 0; // '(' '{' '['
            int Column = 0;
            int Commas = 0;
        };

        struct Scan
        {
            bool InString = false;
            ImWchar Quote = 0;
            int StringStart = 0; // First character inside the quotes
            bool InComment = false;
            Vector<Bracket> Brackets; // Still open at the cursor
        };

        Scan ScanLine(const std::vector<ImWchar>& line, int column)
        {
            Scan scan;
            const int end = std::min(column, static_cast<int>(line.size()));
            for(int i = 0; i < end; i++)
            {
                const ImWchar c = line[static_cast<size_t>(i)];
                if(scan.InString)
                {
                    if(c == '\\')
                        i++;
                    else if(c == scan.Quote)
                        scan.InString = false;
                    continue;
                }
                if(c == '-' && i + 1 < static_cast<int>(line.size()) && line[static_cast<size_t>(i + 1)] == '-')
                {
                    scan.InComment = true;
                    break;
                }
                if(c == '"' || c == '\'')
                {
                    scan.InString = true;
                    scan.Quote = c;
                    scan.StringStart = i + 1;
                }
                else if(c == '(' || c == '{' || c == '[')
                    scan.Brackets.push_back({ c, i, 0 });
                else if((c == ')' || c == '}' || c == ']') && !scan.Brackets.empty())
                    scan.Brackets.pop_back();
                else if(c == ',' && !scan.Brackets.empty())
                    scan.Brackets.back().Commas++;
            }
            return scan;
        }

        // The name chain ending right before 'end' (the '.', ':' or '(' after it): entity.TransformC -> { entity, TransformC }.
        // False on anything it can't follow (t[1].x, "str":x)
        bool ParseChainBackward(const std::vector<ImWchar>& line, int end, Vector<String>& outNames, Vector<bool>& outCalls, bool* outLastIsMethod = nullptr)
        {
            outNames.clear();
            outCalls.clear();
            int p = end;
            bool first = true;
            while(true)
            {
                while(p > 0 && line[static_cast<size_t>(p - 1)] == ' ')
                    p--;
                bool call = false;
                if(p > 0 && line[static_cast<size_t>(p - 1)] == ')') // f(...). : the result of a call
                {
                    int depth = 0;
                    int q = p - 1;
                    for(; q >= 0; q--)
                    {
                        const ImWchar c = line[static_cast<size_t>(q)];
                        if(c == ')')
                            depth++;
                        else if(c == '(' && --depth == 0)
                            break;
                    }
                    if(q < 0)
                        return false;
                    p = q;
                    call = true;
                    while(p > 0 && line[static_cast<size_t>(p - 1)] == ' ')
                        p--;
                }
                const int nameEnd = p;
                while(p > 0 && IsNameGlyph(line[static_cast<size_t>(p - 1)]))
                    p--;
                if(p == nameEnd || IsDigit(line[static_cast<size_t>(p)]))
                    return false;
                outNames.insert(outNames.begin(), ToString(line, p, nameEnd));
                outCalls.insert(outCalls.begin(), call);

                const bool separated = p > 0 && (line[static_cast<size_t>(p - 1)] == '.' || line[static_cast<size_t>(p - 1)] == ':') && !(p > 1 && line[static_cast<size_t>(p - 2)] == '.');
                if(first && outLastIsMethod)
                    *outLastIsMethod = separated && line[static_cast<size_t>(p - 1)] == ':';
                first = false;
                if(!separated)
                    return true;
                p--;
            }
        }

        // The leading name chain of an expression: "Physics.Raycast(o, d, 10)" -> { Physics, Raycast() }
        bool ParseChainForward(std::string_view text, Vector<String>& outNames, Vector<bool>& outCalls)
        {
            outNames.clear();
            outCalls.clear();
            size_t i = 0;
            while(true)
            {
                while(i < text.size() && text[i] == ' ')
                    i++;
                const size_t start = i;
                while(i < text.size() && IsNameGlyph(static_cast<unsigned char>(text[i])))
                    i++;
                if(i == start || IsDigit(static_cast<unsigned char>(text[start])))
                    return false; // Not a name: a number, an operator, ...
                outNames.push_back(String(text.substr(start, i - start)));
                bool call = false;
                while(i < text.size() && text[i] == ' ')
                    i++;
                if(i < text.size() && text[i] == '(')
                {
                    int depth = 0;
                    for(; i < text.size(); i++)
                    {
                        if(text[i] == '(')
                            depth++;
                        else if(text[i] == ')' && --depth == 0)
                            break;
                    }
                    if(i >= text.size())
                        return false;
                    i++;
                    call = true;
                }
                outCalls.push_back(call);
                while(i < text.size() && text[i] == ' ')
                    i++;
                if(i < text.size() && (text[i] == '.' || text[i] == ':') && !(i + 1 < text.size() && text[i + 1] == '.'))
                {
                    i++;
                    continue;
                }
                // The chain must be the whole expression: "a.b + 1" or "x or y" has no single type
                return i >= text.size();
            }
        }

        // -------------------- Types

        TypeRef ApiFromType(std::string_view type)
        {
            const String base = LuaApi::BaseType(type);
            if(!base.empty() && LuaApi::FindClass(base))
                return { TypeRef::Category::API, base };
            return {};
        }

        bool HasMembersQualifiedBy(const Vector<Symbol>& symbols, std::string_view name)
        {
            return std::any_of(symbols.begin(), symbols.end(), [name](const Symbol& symbol) { return symbol.Qualifier == name && (symbol.Kind == SymbolKind::FIELD || symbol.Kind == SymbolKind::FUNCTION); });
        }

        Vector<String> SplitSignature(const String& signature)
        {
            Vector<String> params;
            std::string_view list(signature);
            if(list.starts_with("("))
                list.remove_prefix(1);
            if(list.ends_with(")"))
                list.remove_suffix(1);
            while(!list.empty())
            {
                const size_t comma = list.find(',');
                std::string_view item = list.substr(0, comma);
                while(!item.empty() && item.front() == ' ')
                    item.remove_prefix(1);
                if(!item.empty())
                    params.push_back(String(item));
                if(comma == std::string_view::npos)
                    break;
                list = list.substr(comma + 1);
            }
            return params;
        }

        TypeRef ResolveChain(const LuaCompletion::Environment& environment, const Vector<String>& chain, const Vector<bool>& calls, int depth);

        // What a required module exposes under a name: a member of one of its top level tables, or one of its globals
        const Symbol* FindModuleMember(const Vector<Symbol>& symbols, std::string_view name)
        {
            for(const Symbol& symbol : symbols)
            {
                if(symbol.Local || symbol.Name != name || symbol.Kind == SymbolKind::PARAMETER || symbol.Qualifier == "self")
                    continue;
                if(!symbol.Qualifier.empty() || symbol.Kind == SymbolKind::GLOBAL || symbol.Kind == SymbolKind::FUNCTION)
                    return &symbol;
            }
            return nullptr;
        }

        // The type a symbol's annotations give: called, a function's first ---@return; otherwise its ---@type (a table carrying its own
        // ---@class stays a TABLE of this file: its unsaved members are the live ones, CompleteMembers adds the class's ---@field lines)
        TypeRef DeclaredType(const Symbol& symbol, bool called)
        {
            if(called)
                return symbol.Kind == SymbolKind::FUNCTION && !symbol.Returns.empty() ? ApiFromType(symbol.Returns.front()) : TypeRef();
            return symbol.Type.empty() || symbol.DeclaresClass ? TypeRef() : ApiFromType(symbol.Type);
        }

        TypeRef ResolveValue(const LuaCompletion::Environment& environment, const String& value, const String& tableName, int line, int depth)
        {
            if(value.empty() || depth >= MAX_RESOLVE_DEPTH)
                return {};
            if(value.front() == '{')
                return { TypeRef::Category::TABLE, tableName };
            if(value.front() == '"' || value.front() == '\'' || value.starts_with("[["))
                return { TypeRef::Category::API, "string" };

            Vector<String> chain;
            Vector<bool> calls;
            if(!ParseChainForward(value, chain, calls))
                return {};
            LuaCompletion::Environment atDefinition = environment; // Names in the initializer are seen from where it is written
            atDefinition.Line = line;
            return ResolveChain(atDefinition, chain, calls, depth + 1);
        }

        TypeRef ResolveName(const LuaCompletion::Environment& environment, const String& name, bool called, int depth)
        {
            const Vector<Symbol>& symbols = *environment.Symbols;
            if(called)
            {
                if(const Symbol* function = LuaSymbols::FindVisible(symbols, name, environment.Line)) // The file's function hides the API's
                    return DeclaredType(*function, true);
                if(const LuaApi::Member* function = LuaApi::FindGlobalFunction(name); function && !function->Returns.empty())
                    return ApiFromType(function->Returns.front());
                return {};
            }

            if(name == "self") // Inside function Player:Update: Player's members (and self.X assignments)
            {
                const Symbol* method = LuaSymbols::FindEnclosingFunction(symbols, environment.Line);
                return { TypeRef::Category::TABLE, method && !method->Qualifier.empty() ? method->Qualifier : String("self") };
            }

            if(const Symbol* symbol = LuaSymbols::FindVisible(symbols, name, environment.Line))
            {
                if(const TypeRef declared = DeclaredType(*symbol, false); declared.Kind != TypeRef::Category::UNKNOWN) // ---@type, ---@param
                    return declared;
                if(symbol->Kind == SymbolKind::PARAMETER) // OnUpdate(entity, dt): the engine passes an Entity
                {
                    const Symbol* owner = LuaSymbols::FindEnclosingFunction(symbols, symbol->Line);
                    if(owner && !owner->Local && owner->Qualifier.empty())
                    {
                        const Vector<String> params = SplitSignature(owner->Signature);
                        const auto it = std::find(params.begin(), params.end(), name);
                        if(it != params.end())
                        {
                            const String type = LuaCompletion::CallbackParamType(owner->Name, static_cast<int>(it - params.begin()));
                            if(!type.empty())
                                return { TypeRef::Category::API, type };
                        }
                    }
                    return {};
                }
                if(!symbol->Module.empty())
                    return { TypeRef::Category::MODULE, symbol->Module };
                if(const TypeRef fromValue = ResolveValue(environment, symbol->Value, name, symbol->Line, depth); fromValue.Kind != TypeRef::Category::UNKNOWN)
                    return fromValue;
                if(HasMembersQualifiedBy(symbols, name))
                    return { TypeRef::Category::TABLE, name };
                return {};
            }

            if(LuaApi::FindClass(name)) // Physics, Input, Key, math, string, ...
                return { TypeRef::Category::API, name };
            if(HasMembersQualifiedBy(symbols, name)) // function M.Foo() without a visible local M
                return { TypeRef::Category::TABLE, name };
            return {};
        }

        TypeRef MemberType(const LuaCompletion::Environment& environment, const TypeRef& type, const String& name, bool called, int depth)
        {
            switch(type.Kind)
            {
                case TypeRef::Category::API:
                {
                    const LuaApi::Member* member = LuaApi::FindMember(type.Name, name);
                    if(!member)
                        return {};
                    if(member->Kind == LuaApi::MemberKind::FUNCTION)
                        return called && !member->Returns.empty() ? ApiFromType(member->Returns.front()) : TypeRef();
                    if(member->Kind == LuaApi::MemberKind::FIELD)
                        return ApiFromType(member->Type);
                    return {};
                }
                case TypeRef::Category::TABLE:
                {
                    const Symbol* member = LuaSymbols::FindMember(*environment.Symbols, type.Name, name);
                    if(!member && type.Name != "self")
                        member = LuaSymbols::FindMember(*environment.Symbols, "self", name);
                    if(!member) // A ---@field of the ---@class the table carries
                    {
                        const Symbol* table = LuaSymbols::FindVisible(*environment.Symbols, type.Name, environment.Line);
                        if(table && !table->Type.empty() && LuaApi::FindClass(table->Type))
                            return MemberType(environment, { TypeRef::Category::API, table->Type }, name, called, depth);
                        return {};
                    }
                    if(member->Kind == SymbolKind::FUNCTION)
                        return called ? DeclaredType(*member, true) : TypeRef();
                    if(member->Kind != SymbolKind::FIELD || called)
                        return {};
                    if(const TypeRef declared = DeclaredType(*member, false); declared.Kind != TypeRef::Category::UNKNOWN)
                        return declared;
                    return ResolveValue(environment, member->Value, name, member->Line, depth);
                }
                case TypeRef::Category::MODULE:
                {
                    const Vector<Symbol>* symbols = environment.ModuleSymbols ? environment.ModuleSymbols(type.Name) : nullptr;
                    const Symbol* member = symbols ? FindModuleMember(*symbols, name) : nullptr;
                    return member ? DeclaredType(*member, called) : TypeRef();
                }
                case TypeRef::Category::UNKNOWN:
                    return {};
            }
            return {};
        }

        TypeRef ResolveChain(const LuaCompletion::Environment& environment, const Vector<String>& chain, const Vector<bool>& calls, int depth)
        {
            if(chain.empty() || calls.size() != chain.size() || !environment.Symbols)
                return {};
            TypeRef type = ResolveName(environment, chain[0], calls[0], depth);
            for(size_t i = 1; i < chain.size() && type.Kind != TypeRef::Category::UNKNOWN; i++)
                type = MemberType(environment, type, chain[i], calls[i], depth);
            return type;
        }

        // -------------------- Items

        String Shorten(const String& text)
        {
            return text.size() > MAX_VALUE_PREVIEW ? text.substr(0, MAX_VALUE_PREVIEW) + "..." : text;
        }

        String FunctionDoc(const LuaApi::Member& member)
        {
            String doc = member.Doc;
            for(const LuaApi::Param& param : member.Params)
            {
                if(param.Doc.empty() && param.Type.empty())
                    continue;
                doc += doc.empty() ? "" : "\n";
                doc += "  " + param.Name + (param.Type.empty() ? "" : ": " + param.Type) + (param.Doc.empty() ? "" : "  " + param.Doc);
            }
            return doc;
        }

        Item ApiItem(const LuaApi::Member& member, const String& owner)
        {
            Item item;
            item.Label = member.Name;
            item.Owner = owner;
            switch(member.Kind)
            {
                case LuaApi::MemberKind::FUNCTION:
                {
                    item.Kind = member.Method ? ItemKind::METHOD : ItemKind::FUNCTION;
                    const String returns = LuaApi::FormatReturns(member);
                    item.Detail = LuaApi::FormatParams(member, false) + (returns.empty() ? "" : "  RETURNS " + returns);
                    item.Doc = FunctionDoc(member);
                    item.Callable = true;
                    item.HasParams = !member.Params.empty();
                    break;
                }
                case LuaApi::MemberKind::FIELD:
                    item.Kind = ItemKind::FIELD;
                    item.Detail = member.Type;
                    item.Doc = member.Doc;
                    break;
                case LuaApi::MemberKind::ENUM_MEMBER:
                    item.Kind = ItemKind::ENUM_MEMBER;
                    item.Doc = member.Doc;
                    break;
            }
            return item;
        }

        String JoinTypes(const Vector<String>& types)
        {
            String text;
            for(const String& type : types)
                text += (text.empty() ? "" : ", ") + type;
            return text;
        }

        // "(target: Entity, speed: number)" from the signature's names and the ---@param types
        String TypedSignature(const Symbol& symbol)
        {
            const Vector<String> names = LuaSymbols::SplitParameters(symbol.Signature);
            String text = "(";
            for(size_t i = 0; i < names.size(); i++)
            {
                text += (i > 0 ? ", " : "") + names[i];
                if(i < symbol.ParamTypes.size() && !symbol.ParamTypes[i].empty())
                    text += ": " + symbol.ParamTypes[i];
            }
            return text + ")";
        }

        // The --- doc lines, then each documented parameter
        String SymbolDoc(const Symbol& symbol)
        {
            String doc = symbol.Doc;
            const Vector<String> names = LuaSymbols::SplitParameters(symbol.Signature);
            for(size_t i = 0; i < names.size() && i < symbol.ParamDocs.size(); i++)
            {
                if(symbol.ParamDocs[i].empty())
                    continue;
                doc += doc.empty() ? "" : "\n";
                doc += "  " + names[i] + "  " + symbol.ParamDocs[i];
            }
            return doc;
        }

        Item SymbolItem(const Symbol& symbol, const String& owner)
        {
            Item item;
            item.Label = symbol.Name;
            item.Owner = owner;
            item.Doc = SymbolDoc(symbol);
            switch(symbol.Kind)
            {
                case SymbolKind::FUNCTION:
                    item.Kind = symbol.Method ? ItemKind::METHOD : ItemKind::FUNCTION;
                    item.Detail = symbol.Signature + (symbol.Returns.empty() ? String() : "  RETURNS " + JoinTypes(symbol.Returns));
                    item.Callable = true;
                    item.HasParams = !symbol.Signature.empty() && symbol.Signature != "()";
                    break;
                case SymbolKind::PARAMETER:
                    item.Kind = ItemKind::PARAMETER;
                    item.Detail = symbol.Type.empty() ? String("parameter") : symbol.Type;
                    break;
                case SymbolKind::LOCAL:
                    item.Kind = ItemKind::LOCAL;
                    item.Detail = !symbol.Type.empty() ? symbol.Type : symbol.Value.empty() ? String("local") : "= " + Shorten(symbol.Value);
                    break;
                case SymbolKind::GLOBAL:
                case SymbolKind::FIELD:
                    item.Kind = ItemKind::FIELD;
                    item.Detail = !symbol.Type.empty() ? symbol.Type : symbol.Value.empty() ? String() : "= " + Shorten(symbol.Value);
                    break;
            }
            return item;
        }

        bool Contains(const Vector<Item>& items, const String& label)
        {
            return std::any_of(items.begin(), items.end(), [&label](const Item& item) { return item.Label == label; });
        }

        // -------------------- Ranking

        // -1: no match. Prefix beats CamelHumps (gtc -> GetTouchCount) beats a substring
        int MatchScore(const String& label, const String& prefix)
        {
            if(prefix.empty())
                return 0;
            if(label.starts_with(prefix))
                return 1000;
            auto lower = [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); };
            if(label.size() >= prefix.size() && std::equal(prefix.begin(), prefix.end(), label.begin(), [&lower](char a, char b) { return lower(a) == lower(b); }))
                return 900;

            // Subsequence, preferring characters at the start of a word (upper case, after '_')
            size_t matched = 0;
            int humps = 0;
            for(size_t i = 0; i < label.size() && matched < prefix.size(); i++)
            {
                if(lower(label[i]) != lower(prefix[matched]))
                    continue;
                const bool hump = i == 0 || std::isupper(static_cast<unsigned char>(label[i])) || label[i - 1] == '_';
                humps += hump ? 1 : 0;
                matched++;
            }
            if(matched == prefix.size() && humps * 2 >= static_cast<int>(prefix.size()))
                return 500 + humps * 20 - static_cast<int>(label.size());

            String lowerLabel = label;
            String lowerPrefix = prefix;
            std::transform(lowerLabel.begin(), lowerLabel.end(), lowerLabel.begin(), lower);
            std::transform(lowerPrefix.begin(), lowerPrefix.end(), lowerPrefix.begin(), lower);
            if(lowerLabel.find(lowerPrefix) != String::npos)
                return 300;
            return -1;
        }
    } // namespace

    //////////////////////////////////////////////////////////////////////////
    // Context
    //////////////////////////////////////////////////////////////////////////

    LuaCompletion::Context LuaCompletion::Analyze(const std::vector<ImWchar>& line, int column)
    {
        Context context;
        column = std::clamp(column, 0, static_cast<int>(line.size()));
        const Scan scan = ScanLine(line, column);
        if(scan.InComment)
            return context;

        if(scan.InString)
        {
            context.Kind = Mode::STRING;
            context.Prefix = ToString(line, scan.StringStart, column);
            context.ReplaceStart = scan.StringStart;
            int end = column;
            while(end < static_cast<int>(line.size()) && line[static_cast<size_t>(end)] != scan.Quote)
                end++;
            context.ReplaceEnd = end < static_cast<int>(line.size()) ? end : column; // Up to the closing quote

            // f("...") / f(x, "...") / f "..."
            const int quote = scan.StringStart - 1;
            if(!scan.Brackets.empty() && scan.Brackets.back().Open == '(')
            {
                const Bracket& call = scan.Brackets.back();
                context.Argument = call.Commas;
                Vector<bool> calls;
                if(!ParseChainBackward(line, call.Column, context.Callee, calls))
                    context.Callee.clear();
                // The first argument when it is a string literal (Property.Asset's kind)
                int first = call.Column + 1;
                while(first < quote && line[static_cast<size_t>(first)] == ' ')
                    first++;
                if(context.Argument > 0 && first < quote && (line[static_cast<size_t>(first)] == '"' || line[static_cast<size_t>(first)] == '\''))
                {
                    const ImWchar open = line[static_cast<size_t>(first)];
                    int closing = first + 1;
                    while(closing < quote && line[static_cast<size_t>(closing)] != open)
                        closing++;
                    context.FirstArgument = ToString(line, first + 1, closing);
                }
            }
            else if(scan.Brackets.empty() || scan.Brackets.back().Open != '{')
            {
                int p = quote;
                while(p > 0 && line[static_cast<size_t>(p - 1)] == ' ')
                    p--;
                Vector<bool> calls;
                if(p > 0 && IsNameGlyph(line[static_cast<size_t>(p - 1)]) && ParseChainBackward(line, p, context.Callee, calls))
                    context.Argument = 0;
                else
                    context.Callee.clear();
            }
            return context;
        }

        int start = column;
        while(start > 0 && IsNameGlyph(line[static_cast<size_t>(start - 1)]))
            start--;
        int end = column;
        while(end < static_cast<int>(line.size()) && IsNameGlyph(line[static_cast<size_t>(end)]))
            end++;
        if(start < column && IsDigit(line[static_cast<size_t>(start)]))
            return context; // A number

        context.Prefix = ToString(line, start, column);
        context.ReplaceStart = start;
        context.ReplaceEnd = end;
        const bool member = start > 0 && (line[static_cast<size_t>(start - 1)] == '.' || line[static_cast<size_t>(start - 1)] == ':') && !(start > 1 && line[static_cast<size_t>(start - 2)] == '.');
        if(member)
        {
            if(start > 1 && IsDigit(line[static_cast<size_t>(start - 2)]) && line[static_cast<size_t>(start - 1)] == '.')
                return {}; // 1.5
            context.Kind = Mode::MEMBER;
            context.MethodCall = line[static_cast<size_t>(start - 1)] == ':';
            if(!ParseChainBackward(line, start - 1, context.Receiver, context.ReceiverCalls))
            {
                context.Receiver.clear();
                context.ReceiverCalls.clear();
            }
            return context;
        }
        context.Kind = Mode::NAME;
        return context;
    }

    LuaCompletion::CallInfo LuaCompletion::AnalyzeCall(const std::vector<ImWchar>& line, int column)
    {
        CallInfo call;
        column = std::clamp(column, 0, static_cast<int>(line.size()));
        const Scan scan = ScanLine(line, column);
        if(scan.InComment)
            return call;
        for(auto it = scan.Brackets.rbegin(); it != scan.Brackets.rend(); ++it) // The innermost '(' (a table constructor in the arguments is fine)
        {
            if(it->Open != '(')
                continue;
            if(ParseChainBackward(line, it->Column, call.Callee, call.CalleeCalls, &call.MethodCall))
            {
                call.Valid = !LuaSymbols::IsKeyword(call.Callee.back());
                call.Argument = it->Commas;
                call.OpenColumn = it->Column;
            }
            break;
        }
        return call;
    }

    //////////////////////////////////////////////////////////////////////////
    // Types and candidates
    //////////////////////////////////////////////////////////////////////////

    LuaCompletion::TypeRef LuaCompletion::Resolve(const Environment& environment, const Vector<String>& chain, const Vector<bool>& calls)
    {
        return ResolveChain(environment, chain, calls, 0);
    }

    Vector<LuaCompletion::Item> LuaCompletion::CompleteNames(const Environment& environment)
    {
        Vector<Item> items;
        if(environment.Symbols)
        {
            // Locals and parameters visible at the cursor, innermost first (they shadow the rest)
            Vector<const Symbol*> visible;
            for(const Symbol& symbol : *environment.Symbols)
            {
                if(symbol.Local && symbol.Line <= environment.Line && symbol.ScopeEnd >= environment.Line)
                    visible.push_back(&symbol);
            }
            std::sort(visible.begin(), visible.end(), [](const Symbol* a, const Symbol* b) { return a->Line > b->Line; });
            for(const Symbol* symbol : visible)
            {
                if(!Contains(items, symbol->Name))
                    items.push_back(SymbolItem(*symbol, {}));
            }
            // The file's globals and global functions
            for(const Symbol& symbol : *environment.Symbols)
            {
                if(!symbol.Local && symbol.Qualifier.empty() && (symbol.Kind == SymbolKind::GLOBAL || symbol.Kind == SymbolKind::FUNCTION) && !Contains(items, symbol.Name))
                    items.push_back(SymbolItem(symbol, {}));
            }
        }

        // Surge's and Lua's globals: functions, classes, enums, tables, libraries
        for(const LuaApi::Member& function : LuaApi::GetGlobalFunctions())
        {
            if(!Contains(items, function.Name))
                items.push_back(ApiItem(function, {}));
        }
        for(const LuaApi::Class& owner : LuaApi::GetClasses())
        {
            if(!(owner.Global || owner.Enum) || Contains(items, owner.Name))
                continue;
            Item item;
            item.Label = owner.Name;
            item.Kind = owner.Library ? ItemKind::NAMESPACE : ItemKind::TYPE;
            item.Detail = owner.Library ? "library" : (owner.Enum ? "enum" : (owner.Parent.empty() ? "class" : "class : " + owner.Parent));
            item.Doc = owner.Doc;
            items.push_back(std::move(item));
        }

        for(const char* keyword : KEYWORDS)
        {
            if(!Contains(items, keyword))
                items.emplace_back(keyword, ItemKind::KEYWORD, "keyword");
        }
        for(const LuaSnippets::Snippet& snippet : LuaSnippets::GetAll())
            items.emplace_back(snippet.Prefix, ItemKind::SNIPPET, snippet.Description, "snippet");
        return items;
    }

    Vector<LuaCompletion::Item> LuaCompletion::CompleteMembers(const Environment& environment, const TypeRef& type, bool methodCall, std::string_view source)
    {
        Vector<Item> items;
        switch(type.Kind)
        {
            case TypeRef::Category::API:
            {
                const LuaApi::Class* owner = LuaApi::FindClass(type.Name);
                const bool library = owner && owner->Library;
                for(const LuaApi::Member* member : LuaApi::CollectMembers(type.Name))
                {
                    // obj:x() passes obj as self: only methods (Lua's library functions take the value as their first argument, s:upper())
                    if(methodCall && (member->Kind != LuaApi::MemberKind::FUNCTION || (!member->Method && !library)))
                        continue;
                    items.push_back(ApiItem(*member, type.Name));
                }
                break;
            }
            case TypeRef::Category::TABLE:
            {
                if(!environment.Symbols)
                    break;
                for(const Symbol& symbol : *environment.Symbols)
                {
                    const bool owned = symbol.Qualifier == type.Name || (symbol.Qualifier == "self" && type.Name != "self");
                    if(!owned || (symbol.Kind != SymbolKind::FIELD && symbol.Kind != SymbolKind::FUNCTION) || Contains(items, symbol.Name))
                        continue;
                    if(methodCall && symbol.Kind != SymbolKind::FUNCTION)
                        continue;
                    items.push_back(SymbolItem(symbol, type.Name));
                }
                // The ---@class the table carries: its ---@field lines and what the saved version declares (and its parents)
                const Symbol* table = LuaSymbols::FindVisible(*environment.Symbols, type.Name, environment.Line);
                if(table && !table->Type.empty())
                {
                    for(const LuaApi::Member* member : LuaApi::CollectMembers(table->Type))
                    {
                        if(!Contains(items, member->Name) && !(methodCall && member->Kind != LuaApi::MemberKind::FUNCTION))
                            items.push_back(ApiItem(*member, type.Name));
                    }
                }
                break;
            }
            case TypeRef::Category::MODULE:
            {
                const Vector<Symbol>* symbols = environment.ModuleSymbols ? environment.ModuleSymbols(type.Name) : nullptr;
                if(!symbols)
                    break;
                // What a module exposes: the members of its top level tables and its globals
                const size_t dot = type.Name.find_last_of("./");
                const String owner = dot == String::npos ? type.Name : type.Name.substr(dot + 1);
                for(const Symbol& symbol : *symbols)
                {
                    if(symbol.Local || symbol.Kind == SymbolKind::PARAMETER || Contains(items, symbol.Name))
                        continue;
                    const bool exported = !symbol.Qualifier.empty() || symbol.Kind == SymbolKind::GLOBAL || symbol.Kind == SymbolKind::FUNCTION;
                    if(!exported || symbol.Qualifier == "self" || (methodCall && symbol.Kind != SymbolKind::FUNCTION))
                        continue;
                    items.push_back(SymbolItem(symbol, owner));
                }
                break;
            }
            case TypeRef::Category::UNKNOWN: // Like Visual Assist without type information: the member names this file uses
                for(const String& name : LuaSymbols::MemberNames(source))
                    items.emplace_back(name, ItemKind::WORD, String(), "word");
                break;
        }
        return items;
    }

    void LuaCompletion::Rank(Vector<Item>& items, const String& prefix, const std::unordered_map<String, int>& usage)
    {
        for(Item& item : items)
        {
            item.Score = MatchScore(item.Label, prefix);
            if(item.Score < 0)
                continue;
            if(const auto it = usage.find(item.Label); it != usage.end())
                item.Score += std::min(it->second, 10) * 15;
            if(item.Kind == ItemKind::LOCAL || item.Kind == ItemKind::PARAMETER)
                item.Score += 40;
            else if(item.Kind == ItemKind::SNIPPET || item.Kind == ItemKind::KEYWORD)
                item.Score -= 30; // A typed word first, its snippet right after
        }
        std::erase_if(items, [](const Item& item) { return item.Score < 0; });
        // Nothing typed yet: alphabetical like Visual Assist. Typing: the best match first, the shorter one on a tie
        const bool alphabetical = prefix.empty();
        std::stable_sort(items.begin(), items.end(), [alphabetical](const Item& a, const Item& b) {
            if(a.Score != b.Score)
                return a.Score > b.Score;
            if(!alphabetical && a.Label.size() != b.Label.size())
                return a.Label.size() < b.Label.size();
            return a.Label < b.Label;
        });
        if(items.size() > MAX_ITEMS)
            items.resize(MAX_ITEMS);
    }

    bool LuaCompletion::FindSignature(const Environment& environment, const CallInfo& call, Signature& outSignature)
    {
        if(!call.Valid || call.Callee.empty() || !environment.Symbols)
            return false;

        auto fromApi = [&outSignature](const LuaApi::Member& member) {
            outSignature.Name = member.Name;
            outSignature.Params.clear();
            outSignature.ParamDocs.clear();
            for(const LuaApi::Param& param : member.Params)
            {
                outSignature.Params.push_back(param.Name + (param.Optional && param.Name != "..." ? "?" : "") + (param.Type.empty() ? "" : ": " + param.Type));
                outSignature.ParamDocs.push_back(param.Doc);
            }
            outSignature.Returns = LuaApi::FormatReturns(member);
            outSignature.Doc = member.Doc;
            return true;
        };
        auto fromSymbol = [&outSignature](const Symbol& symbol) {
            outSignature.Name = symbol.Name;
            outSignature.Params = SplitSignature(symbol.Signature);
            outSignature.ParamDocs.assign(outSignature.Params.size(), String());
            for(size_t i = 0; i < outSignature.Params.size(); i++)
            {
                if(i < symbol.ParamTypes.size() && !symbol.ParamTypes[i].empty())
                    outSignature.Params[i] += ": " + symbol.ParamTypes[i];
                if(i < symbol.ParamDocs.size())
                    outSignature.ParamDocs[i] = symbol.ParamDocs[i];
            }
            outSignature.Returns = JoinTypes(symbol.Returns);
            outSignature.Doc = symbol.Doc;
            return true;
        };

        const String& name = call.Callee.back();
        if(call.Callee.size() == 1)
        {
            if(const Symbol* symbol = LuaSymbols::FindVisible(*environment.Symbols, name, environment.Line); symbol && symbol->Kind == SymbolKind::FUNCTION)
                return fromSymbol(*symbol);
            if(const LuaApi::Member* function = LuaApi::FindGlobalFunction(name))
                return fromApi(*function);
            return false;
        }

        const Vector<String> receiver(call.Callee.begin(), call.Callee.end() - 1);
        const Vector<bool> receiverCalls(call.CalleeCalls.begin(), call.CalleeCalls.end() - 1);
        const TypeRef type = Resolve(environment, receiver, receiverCalls);
        switch(type.Kind)
        {
            case TypeRef::Category::API:
                if(const LuaApi::Member* member = LuaApi::FindMember(type.Name, name); member && member->Kind == LuaApi::MemberKind::FUNCTION)
                    return fromApi(*member);
                return false;
            case TypeRef::Category::TABLE:
            {
                if(const Symbol* symbol = LuaSymbols::FindMember(*environment.Symbols, type.Name, name); symbol && symbol->Kind == SymbolKind::FUNCTION)
                    return fromSymbol(*symbol);
                const Symbol* table = LuaSymbols::FindVisible(*environment.Symbols, type.Name, environment.Line); // The class's saved members
                if(const LuaApi::Member* member = table && !table->Type.empty() ? LuaApi::FindMember(table->Type, name) : nullptr; member && member->Kind == LuaApi::MemberKind::FUNCTION)
                    return fromApi(*member);
                return false;
            }
            case TypeRef::Category::MODULE:
                if(const Vector<Symbol>* symbols = environment.ModuleSymbols ? environment.ModuleSymbols(type.Name) : nullptr)
                {
                    if(const Symbol* symbol = FindModuleMember(*symbols, name); symbol && symbol->Kind == SymbolKind::FUNCTION)
                        return fromSymbol(*symbol);
                }
                return false;
            case TypeRef::Category::UNKNOWN:
                return false;
        }
        return false;
    }

    //////////////////////////////////////////////////////////////////////////
    // Quick info
    //////////////////////////////////////////////////////////////////////////

    namespace
    {
        void DescribeMember(const LuaApi::Member& member, const String& owner, LuaCompletion::QuickInfo& outInfo)
        {
            switch(member.Kind)
            {
                case LuaApi::MemberKind::FUNCTION:
                {
                    outInfo.Kind = member.Method ? "method" : "function";
                    const String returns = LuaApi::FormatReturns(member);
                    outInfo.Title = (owner.empty() ? String() : owner + (member.Method ? ":" : ".")) + member.Name + LuaApi::FormatParams(member, true) + (returns.empty() ? "" : "  RETURNS " + returns);
                    for(const LuaApi::Param& param : member.Params)
                    {
                        if(param.Doc.empty())
                            continue;
                        outInfo.ParamNames.push_back(param.Name);
                        outInfo.ParamDocs.push_back(param.Doc);
                    }
                    break;
                }
                case LuaApi::MemberKind::FIELD:
                    outInfo.Kind = "field";
                    outInfo.Title = owner + "." + member.Name + (member.Type.empty() ? "" : ": " + member.Type);
                    break;
                case LuaApi::MemberKind::ENUM_MEMBER:
                    outInfo.Kind = "enum member";
                    outInfo.Title = owner + "." + member.Name;
                    break;
            }
            outInfo.Doc = member.Doc;
        }

        void DescribeClass(const LuaApi::Class& owner, LuaCompletion::QuickInfo& outInfo)
        {
            outInfo.Kind = owner.Enum ? "enum" : owner.Library ? "library" : owner.Global ? "global table" : "class";
            outInfo.Title = owner.Name + (owner.Parent.empty() ? String() : " : " + owner.Parent);
            outInfo.Doc = owner.Doc;
        }

        // A receiver of unknown type (self.Body:AddForce): the member only when a single Surge class has one with that name
        bool DescribeUniqueMember(const String& name, LuaCompletion::QuickInfo& outInfo)
        {
            const LuaApi::Member* found = nullptr;
            const LuaApi::Class* foundOwner = nullptr;
            for(const LuaApi::Class& owner : LuaApi::GetClasses())
            {
                if(owner.Library)
                    continue;
                for(const LuaApi::Member& member : owner.Members)
                {
                    if(member.Name != name)
                        continue;
                    if(found)
                        return false; // Ambiguous: no guessing
                    found = &member;
                    foundOwner = &owner;
                }
            }
            if(!found)
                return false;
            DescribeMember(*found, foundOwner->Name, outInfo);
            return true;
        }

        // The script's own definitions, with their --- annotations. Functions always (their signature), values when there is something to say
        bool DescribeSymbol(const Symbol& symbol, const String& owner, LuaCompletion::QuickInfo& outInfo)
        {
            const String prefix = owner.empty() ? String() : owner + (symbol.Method ? ":" : ".");
            if(symbol.Kind == SymbolKind::FUNCTION)
            {
                outInfo.Kind = symbol.Method ? "method" : symbol.Local ? "local function" : "function";
                outInfo.Title = prefix + symbol.Name + TypedSignature(symbol) + (symbol.Returns.empty() ? String() : "  RETURNS " + JoinTypes(symbol.Returns));
                outInfo.Doc = symbol.Doc;
                const Vector<String> names = LuaSymbols::SplitParameters(symbol.Signature);
                for(size_t i = 0; i < names.size() && i < symbol.ParamDocs.size(); i++)
                {
                    if(symbol.ParamDocs[i].empty())
                        continue;
                    outInfo.ParamNames.push_back(names[i]);
                    outInfo.ParamDocs.push_back(symbol.ParamDocs[i]);
                }
                return true;
            }

            if(symbol.Doc.empty() && symbol.Type.empty() && symbol.Value.empty())
                return false;
            switch(symbol.Kind)
            {
                case SymbolKind::PARAMETER: outInfo.Kind = "parameter"; break;
                case SymbolKind::LOCAL: outInfo.Kind = "local"; break;
                case SymbolKind::GLOBAL: outInfo.Kind = "global"; break;
                default: outInfo.Kind = "field"; break;
            }
            outInfo.Title = prefix + symbol.Name + (!symbol.Type.empty() ? ": " + symbol.Type : symbol.Value.empty() ? String() : " = " + Shorten(symbol.Value));
            outInfo.Doc = symbol.Doc;
            // A ---@type of a Surge or project class: its description too
            if(const LuaApi::Class* type = symbol.Type.empty() ? nullptr : LuaApi::FindClass(LuaApi::BaseType(symbol.Type)); type && !type->Library && !type->Doc.empty() && !symbol.DeclaresClass)
                outInfo.Doc += (outInfo.Doc.empty() ? "" : "\n\n") + type->Doc;
            return true;
        }
    } // namespace

    bool LuaCompletion::Describe(const Environment& environment, const std::vector<ImWchar>& line, int column, QuickInfo& outInfo)
    {
        const int size = static_cast<int>(line.size());
        if(!environment.Symbols || column < 0 || column >= size || !IsNameGlyph(line[static_cast<size_t>(column)]))
            return false;
        int start = column;
        while(start > 0 && IsNameGlyph(line[static_cast<size_t>(start - 1)]))
            start--;
        int end = column + 1;
        while(end < size && IsNameGlyph(line[static_cast<size_t>(end)]))
            end++;
        if(IsDigit(line[static_cast<size_t>(start)]))
            return false;

        const Context context = Analyze(line, end); // Comments and strings come back as NONE / STRING
        if(context.Kind != Mode::NAME && context.Kind != Mode::MEMBER)
            return false;
        const String name = ToString(line, start, end);
        if(LuaSymbols::IsKeyword(name) || name == "self")
            return false;

        outInfo = {};
        outInfo.Start = start;
        outInfo.End = end;
        if(context.Kind == Mode::MEMBER)
        {
            if(context.Receiver.empty())
                return false;
            const TypeRef receiver = Resolve(environment, context.Receiver, context.ReceiverCalls);
            switch(receiver.Kind)
            {
                case TypeRef::Category::API: // Surge's types and the project's ---@class types
                {
                    const LuaApi::Member* member = LuaApi::FindMember(receiver.Name, name);
                    if(!member)
                        return false;
                    DescribeMember(*member, receiver.Name, outInfo);
                    return true;
                }
                case TypeRef::Category::TABLE: // A table of this file (self in its methods)
                {
                    const Symbol* member = LuaSymbols::FindMember(*environment.Symbols, receiver.Name, name);
                    if(!member && receiver.Name != "self")
                        member = LuaSymbols::FindMember(*environment.Symbols, "self", name);
                    if(member)
                        return DescribeSymbol(*member, receiver.Name, outInfo);
                    const Symbol* table = LuaSymbols::FindVisible(*environment.Symbols, receiver.Name, environment.Line);
                    if(const LuaApi::Member* declared = table && !table->Type.empty() ? LuaApi::FindMember(table->Type, name) : nullptr)
                    {
                        DescribeMember(*declared, receiver.Name, outInfo);
                        return true;
                    }
                    return false;
                }
                case TypeRef::Category::MODULE: // A required script
                {
                    const Vector<Symbol>* symbols = environment.ModuleSymbols ? environment.ModuleSymbols(receiver.Name) : nullptr;
                    const Symbol* member = symbols ? FindModuleMember(*symbols, name) : nullptr;
                    const size_t dot = receiver.Name.find_last_of("./");
                    return member && DescribeSymbol(*member, dot == String::npos ? receiver.Name : receiver.Name.substr(dot + 1), outInfo);
                }
                case TypeRef::Category::UNKNOWN:
                    return DescribeUniqueMember(name, outInfo);
            }
            return false;
        }

        // A local, parameter or the file's own global hides Surge's: its annotations, or the API type it holds (OnUpdate's entity, local hit = Physics.Raycast(...))
        if(const Symbol* symbol = LuaSymbols::FindVisible(*environment.Symbols, name, environment.Line))
        {
            if(symbol->Kind == SymbolKind::LOCAL || symbol->Kind == SymbolKind::PARAMETER)
            {
                const TypeRef type = Resolve(environment, { name }, { false });
                const LuaApi::Class* owner = type.Kind == TypeRef::Category::API ? LuaApi::FindClass(type.Name) : nullptr;
                if(owner && symbol->Type.empty() && symbol->Doc.empty())
                {
                    outInfo.Kind = symbol->Kind == SymbolKind::PARAMETER ? "parameter" : "local";
                    outInfo.Title = name + ": " + owner->Name;
                    outInfo.Doc = owner->Library ? String() : owner->Doc;
                    return true;
                }
            }
            return DescribeSymbol(*symbol, {}, outInfo);
        }
        if(const LuaApi::Member* function = LuaApi::FindGlobalFunction(name))
        {
            DescribeMember(*function, {}, outInfo);
            return true;
        }
        if(const LuaApi::Class* owner = LuaApi::FindClass(name))
        {
            DescribeClass(*owner, outInfo);
            return true;
        }
        return false;
    }

    String LuaCompletion::CallbackParamType(std::string_view function, int index)
    {
        // ScriptEngine.cpp: every callback gets its entity first, the contact callbacks the other entity second, the updates a number
        // OnControllerHit as the contacts, OnJointBreak (entity, jointName, other), OnAnimationEvent (entity, event, clip)
        static constexpr std::array<std::string_view, 14> CALLBACKS = { "OnCreate", "OnEnable", "OnDisable", "OnFixedUpdate", "OnUpdate", "OnLateUpdate",
                                                                        "OnDestroy", "OnCollisionEnter", "OnCollisionExit", "OnTriggerEnter", "OnTriggerExit",
                                                                        "OnControllerHit", "OnJointBreak", "OnAnimationEvent" };
        if(std::find(CALLBACKS.begin(), CALLBACKS.end(), function) == CALLBACKS.end())
            return {};
        if(index == 0)
            return "Entity";
        const bool contact = function.starts_with("OnCollision") || function.starts_with("OnTrigger") || function == "OnControllerHit";
        if(contact && index == 1)
            return "Entity";
        if(contact && index == 2)
            return "ContactHit";
        if(function == "OnJointBreak" && index == 2)
            return "Entity";
        return {};
    }

} // namespace Surge
