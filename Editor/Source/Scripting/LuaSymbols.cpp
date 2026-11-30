// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Scripting/LuaSymbols.hpp"
#include <algorithm>
#include <array>
#include <unordered_map>

namespace Surge
{
    namespace
    {
        using LuaSymbols::Symbol;
        using LuaSymbols::SymbolKind;
        using LuaSymbols::Token;
        using LuaSymbols::TokenType;

        struct Comment
        {
            std::string_view Text; // After the "--" (a long comment: its contents)
            int Line = 0;
            int Column = 0;
        };

        constexpr bool IsNameStart(unsigned char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c >= 0x80; }
        constexpr bool IsDigit(unsigned char c) { return c >= '0' && c <= '9'; }
        constexpr bool IsNameChar(unsigned char c) { return IsNameStart(c) || IsDigit(c); }

        constexpr std::array<std::string_view, 22> KEYWORDS = { "and", "break", "do", "else", "elseif", "end", "false", "for", "function", "goto", "if",
                                                                "in", "local", "nil", "not", "or", "repeat", "return", "then", "true", "until", "while" };
        bool IsLuaKeyword(std::string_view word) { return std::find(KEYWORDS.begin(), KEYWORDS.end(), word) != KEYWORDS.end(); }

        class Tokenizer
        {
        public:
            explicit Tokenizer(std::string_view source, Vector<Comment>* comments = nullptr)
                : mSource(source), mComments(comments) {}

            Vector<Token> Run()
            {
                Vector<Token> tokens;
                tokens.reserve(mSource.size() / 4);
                while(mPosition < mSource.size())
                {
                    const unsigned char c = static_cast<unsigned char>(mSource[mPosition]);
                    const unsigned char next = mPosition + 1 < mSource.size() ? static_cast<unsigned char>(mSource[mPosition + 1]) : 0;
                    if(c == ' ' || c == '\t' || c == '\r' || c == '\n')
                    {
                        Advance(1);
                        continue;
                    }
                    if(c == '-' && next == '-') // Comment, --[[ ]] or to the end of the line
                    {
                        Comment comment;
                        comment.Line = mLine;
                        comment.Column = mColumn;
                        Advance(2);
                        const int level = LongBracketLevel(mPosition);
                        if(level >= 0)
                            comment.Text = SkipLongBracket(level);
                        else
                        {
                            const size_t start = mPosition;
                            const size_t end = mSource.find('\n', mPosition);
                            Advance((end == std::string_view::npos ? mSource.size() : end) - mPosition);
                            comment.Text = mSource.substr(start, mPosition - start);
                        }
                        if(mComments)
                            mComments->push_back(comment);
                        continue;
                    }

                    Token token;
                    token.Line = mLine;
                    token.Column = mColumn;
                    token.Offset = mPosition;
                    if(IsNameStart(c))
                    {
                        size_t end = mPosition;
                        while(end < mSource.size() && IsNameChar(static_cast<unsigned char>(mSource[end])))
                            end++;
                        token.Type = TokenType::NAME;
                        token.Text = mSource.substr(mPosition, end - mPosition);
                        Advance(end - mPosition);
                    }
                    else if(IsDigit(c) || (c == '.' && IsDigit(next)))
                    {
                        size_t end = mPosition + 1;
                        while(end < mSource.size())
                        {
                            const unsigned char d = static_cast<unsigned char>(mSource[end]);
                            const unsigned char previous = static_cast<unsigned char>(mSource[end - 1]);
                            const bool exponentSign = (d == '+' || d == '-') && (previous == 'e' || previous == 'E' || previous == 'p' || previous == 'P');
                            if(!IsNameChar(d) && d != '.' && !exponentSign)
                                break;
                            end++;
                        }
                        token.Type = TokenType::NUMBER;
                        token.Text = mSource.substr(mPosition, end - mPosition);
                        Advance(end - mPosition);
                    }
                    else if(c == '"' || c == '\'')
                    {
                        size_t end = mPosition + 1;
                        while(end < mSource.size() && mSource[end] != static_cast<char>(c) && mSource[end] != '\n')
                            end += (mSource[end] == '\\' && end + 1 < mSource.size()) ? 2 : 1;
                        end = std::min(end, mSource.size());
                        token.Type = TokenType::STRING;
                        token.Text = mSource.substr(mPosition + 1, end - mPosition - 1);
                        const bool closed = end < mSource.size() && mSource[end] == static_cast<char>(c);
                        token.Closed = closed;
                        Advance((closed ? end + 1 : end) - mPosition); // An unterminated string ends at the line end
                    }
                    else if(c == '[' && LongBracketLevel(mPosition) >= 0)
                    {
                        token.Type = TokenType::STRING;
                        token.Text = SkipLongBracket(LongBracketLevel(mPosition));
                    }
                    else
                    {
                        static constexpr std::array<std::string_view, 9> TWO_CHAR_OPS = { "==", "~=", "<=", ">=", "..", "::", "//", "<<", ">>" };
                        const std::string_view rest = mSource.substr(mPosition);
                        size_t length = 1;
                        if(rest.starts_with("..."))
                            length = 3;
                        else if(std::any_of(TWO_CHAR_OPS.begin(), TWO_CHAR_OPS.end(), [rest](std::string_view op) { return rest.starts_with(op); }))
                            length = 2;
                        token.Type = TokenType::OP;
                        token.Text = rest.substr(0, length);
                        Advance(length);
                    }
                    tokens.push_back(token);
                }
                return tokens;
            }

        private:
            void Advance(size_t count)
            {
                for(size_t i = 0; i < count && mPosition < mSource.size(); i++)
                {
                    const unsigned char c = static_cast<unsigned char>(mSource[mPosition++]);
                    if(c == '\n')
                    {
                        mLine++;
                        mColumn = 0;
                    }
                    else if((c & 0xC0) != 0x80) // UTF-8 continuation bytes are part of the previous code point
                        mColumn++;
                }
            }

            // [[ or [==[ at 'at': its level, -1 when it isn't a long bracket
            int LongBracketLevel(size_t at) const
            {
                if(at >= mSource.size() || mSource[at] != '[')
                    return -1;
                size_t i = at + 1;
                int level = 0;
                while(i < mSource.size() && mSource[i] == '=')
                {
                    level++;
                    i++;
                }
                return (i < mSource.size() && mSource[i] == '[') ? level : -1;
            }

            // Skips the long bracket opened at mPosition, returns its contents (to the end of the source when it's never closed)
            std::string_view SkipLongBracket(int level)
            {
                Advance(static_cast<size_t>(level) + 2);
                const size_t start = mPosition;
                String closer = "]";
                closer.append(static_cast<size_t>(level), '=');
                closer.push_back(']');
                const size_t found = mSource.find(closer, start);
                if(found == std::string_view::npos)
                {
                    Advance(mSource.size() - mPosition);
                    return mSource.substr(start);
                }
                Advance(found + closer.size() - mPosition);
                return mSource.substr(start, found - start);
            }

        private:
            std::string_view mSource;
            Vector<Comment>* mComments = nullptr;
            size_t mPosition = 0;
            int mLine = 0;
            int mColumn = 0;
        };

        class Parser
        {
        public:
            Parser(const Vector<Token>& tokens, std::string_view source)
                : mTokens(tokens), mSource(source)
            {
                mBlocks.emplace_back(); // The chunk
            }

            Vector<Symbol> Run()
            {
                for(size_t i = 0; i < mTokens.size(); i++)
                {
                    const Token& token = mTokens[i];
                    if(token.Type == TokenType::OP)
                    {
                        HandleOp(i);
                        continue;
                    }
                    if(token.Type != TokenType::NAME)
                        continue;

                    const std::string_view word = token.Text;
                    if(word == "local")
                        i = ParseLocal(i);
                    else if(word == "function")
                        i = ParseFunction(i, false);
                    else if(word == "if" || word == "do" || word == "repeat") // while/for open their block with 'do'
                        OpenBlock();
                    else if(word == "end" || word == "until")
                        CloseBlock(token.Line);
                    else if(word == "for")
                    {
                        size_t j = i + 1;
                        while(IsName(j) && !IsLuaKeyword(mTokens[j].Text))
                        {
                            DeclareLocal(mTokens[j], SymbolKind::LOCAL, true); // Live in the loop's 'do' block
                            j++;
                            if(!IsOp(j, ","))
                                break;
                            j++;
                        }
                        i = j - 1;
                    }
                    else if(!IsLuaKeyword(word))
                        i = ParseAssignment(i);
                }
                return std::move(mSymbols);
            }

        private:
            struct Block
            {
                Vector<size_t> Locals;
                int Function = -1; // Symbol whose body this is
            };

            struct Brace
            {
                String Table; // Name the constructor was assigned to, empty when unknown
                int ParenDepth = 0;
                size_t BlockDepth = 0;
            };

            bool IsName(size_t i, std::string_view text = {}) const { return i < mTokens.size() && mTokens[i].Type == TokenType::NAME && (text.empty() || mTokens[i].Text == text); }
            bool IsOp(size_t i, std::string_view text) const { return i < mTokens.size() && mTokens[i].Type == TokenType::OP && mTokens[i].Text == text; }

            static Symbol MakeSymbol(const Token& token, SymbolKind kind)
            {
                Symbol symbol;
                symbol.Name = String(token.Text);
                symbol.Kind = kind;
                symbol.Line = token.Line;
                symbol.Column = token.Column;
                return symbol;
            }

            size_t AddSymbol(Symbol symbol)
            {
                mSymbols.push_back(std::move(symbol));
                return mSymbols.size() - 1;
            }

            // forNextBlock: parameters and loop variables belong to the block that opens next
            size_t DeclareLocal(const Token& token, SymbolKind kind, bool forNextBlock)
            {
                Symbol symbol = MakeSymbol(token, kind);
                symbol.Local = true;
                const size_t index = AddSymbol(std::move(symbol));
                (forNextBlock ? mPending : mBlocks.back().Locals).push_back(index);
                return index;
            }

            void OpenBlock()
            {
                Block block;
                block.Locals = std::move(mPending);
                block.Function = mPendingFunction;
                mPending.clear();
                mPendingFunction = -1;
                mBlocks.push_back(std::move(block));
            }

            void CloseBlock(int line)
            {
                if(mBlocks.size() <= 1) // A stray 'end' never closes the chunk
                    return;
                for(size_t index : mBlocks.back().Locals)
                    mSymbols[index].ScopeEnd = line;
                if(mBlocks.back().Function >= 0)
                    mSymbols[static_cast<size_t>(mBlocks.back().Function)].BodyEnd = line;
                mBlocks.pop_back();
            }

            bool IsLocalVisible(std::string_view name) const
            {
                for(const Block& block : mBlocks)
                {
                    for(size_t index : block.Locals)
                    {
                        if(mSymbols[index].Name == name)
                            return true;
                    }
                }
                return false;
            }

            bool HasGlobal(std::string_view name) const
            {
                return std::any_of(mSymbols.begin(), mSymbols.end(), [name](const Symbol& symbol) { return !symbol.Local && symbol.Qualifier.empty() && symbol.Name == name; });
            }

            void HandleOp(size_t i)
            {
                const std::string_view op = mTokens[i].Text;
                if(op == "{")
                {
                    Brace brace;
                    if(i > 0 && IsOp(i - 1, "="))
                        brace.Table = mPendingTable;
                    brace.ParenDepth = mParenDepth;
                    brace.BlockDepth = mBlocks.size();
                    mBraces.push_back(std::move(brace));
                    mPendingTable.clear();
                }
                else if(op == "}" && !mBraces.empty())
                    mBraces.pop_back();
                else if(op == "(")
                    mParenDepth++;
                else if(op == ")")
                    mParenDepth = std::max(mParenDepth - 1, 0);
            }

            // The expression starting at token i, to the end of its line, without a trailing comment
            String ValueFrom(size_t i) const
            {
                if(i >= mTokens.size())
                    return {};
                const size_t start = mTokens[i].Offset;
                size_t end = mSource.find('\n', start);
                if(end == std::string_view::npos)
                    end = mSource.size();
                char quote = 0;
                for(size_t k = start; k + 1 < end; k++) // A "--" outside a string starts a comment
                {
                    const char c = mSource[k];
                    if(quote)
                    {
                        if(c == '\\')
                            k++;
                        else if(c == quote)
                            quote = 0;
                    }
                    else if(c == '"' || c == '\'')
                        quote = c;
                    else if(c == '-' && mSource[k + 1] == '-')
                    {
                        end = k;
                        break;
                    }
                }
                std::string_view value = mSource.substr(start, end - start);
                while(!value.empty() && (value.back() == ' ' || value.back() == '\t' || value.back() == '\r' || value.back() == ';'))
                    value.remove_suffix(1);
                return String(value);
            }

            // After an assignment target at j ('=' at j + 1): remembers what the value names
            void NoteAssignedValue(size_t index, size_t equals)
            {
                mSymbols[index].Value = ValueFrom(equals + 1);
                if(IsName(equals + 1, "function"))
                    mLastAssigned = static_cast<int>(index); // local Update = function(...)
                if(IsOp(equals + 1, "{"))
                    mPendingTable = mSymbols[index].Name; // local M = { ... }
            }

            // local a, b <const> = ...   local function f(...)   Returns the last token it consumed
            size_t ParseLocal(size_t i)
            {
                if(IsName(i + 1, "function"))
                    return ParseFunction(i + 1, true);

                size_t j = i + 1;
                int first = -1;
                while(IsName(j) && !IsLuaKeyword(mTokens[j].Text))
                {
                    const size_t index = DeclareLocal(mTokens[j], SymbolKind::LOCAL, false);
                    if(first < 0)
                        first = static_cast<int>(index);
                    j++;
                    if(IsOp(j, "<") && IsName(j + 1) && IsOp(j + 2, ">")) // <const>, <close>
                        j += 3;
                    if(!IsOp(j, ","))
                        break;
                    j++;
                }

                if(first < 0 || !IsOp(j, "="))
                    return j - 1;

                Symbol& symbol = mSymbols[static_cast<size_t>(first)];
                if(IsName(j + 1, "require")) // local State = require("Scripts.Game.State") / require "x"
                {
                    size_t k = j + 2;
                    if(IsOp(k, "("))
                        k++;
                    if(k < mTokens.size() && mTokens[k].Type == TokenType::STRING)
                        symbol.Module = String(mTokens[k].Text);
                }
                NoteAssignedValue(static_cast<size_t>(first), j);
                return j;
            }

            // i: the 'function' token. Named (function a.b:c()), local or assigned (x = function()). Returns the token closing its parameters
            size_t ParseFunction(size_t i, bool isLocal)
            {
                size_t j = i + 1;
                int symbolIndex = -1;
                if(IsName(j) && !IsLuaKeyword(mTokens[j].Text))
                {
                    size_t nameIndex = j;
                    size_t qualifierIndex = mTokens.size();
                    bool method = false;
                    while((IsOp(j + 1, ".") || IsOp(j + 1, ":")) && IsName(j + 2))
                    {
                        method = IsOp(j + 1, ":");
                        qualifierIndex = j;
                        j += 2;
                        nameIndex = j;
                    }

                    Symbol symbol = MakeSymbol(mTokens[nameIndex], SymbolKind::FUNCTION);
                    if(qualifierIndex < mTokens.size())
                        symbol.Qualifier = String(mTokens[qualifierIndex].Text);
                    symbol.Method = method;
                    symbol.Local = isLocal;
                    symbolIndex = static_cast<int>(AddSymbol(std::move(symbol)));
                    if(isLocal)
                        mBlocks.back().Locals.push_back(static_cast<size_t>(symbolIndex)); // Visible in its own body too (recursion)
                    j++;
                }
                else if(i > 0 && IsOp(i - 1, "=") && mLastAssigned >= 0)
                {
                    symbolIndex = mLastAssigned;
                    mSymbols[static_cast<size_t>(symbolIndex)].Kind = SymbolKind::FUNCTION;
                }
                mLastAssigned = -1;

                String signature = "(";
                if(IsOp(j, "("))
                {
                    j++;
                    while(j < mTokens.size() && !IsOp(j, ")"))
                    {
                        if(IsName(j))
                        {
                            DeclareLocal(mTokens[j], SymbolKind::PARAMETER, true);
                            signature += mTokens[j].Text;
                        }
                        else if(IsOp(j, "..."))
                            signature += "...";
                        else if(IsOp(j, ","))
                            signature += ", ";
                        else
                            break; // Half typed: stop at whatever comes next
                        j++;
                    }
                }
                signature += ")";
                if(symbolIndex >= 0)
                    mSymbols[static_cast<size_t>(symbolIndex)].Signature = std::move(signature);

                mPendingFunction = symbolIndex;
                OpenBlock();
                return std::min(j, mTokens.size() - 1);
            }

            // NAME (. NAME)* = ...  Records globals, fields and constructor fields. Returns the last token it consumed
            size_t ParseAssignment(size_t i)
            {
                if(i > 0 && (IsOp(i - 1, ".") || IsOp(i - 1, ":"))) // Not the start of a chain
                    return i;

                size_t j = i;
                while(IsOp(j + 1, ".") && IsName(j + 2))
                    j += 2;
                if(!IsOp(j + 1, "="))
                    return j;

                int index = -1;
                if(j == i)
                {
                    const bool constructorField = !mBraces.empty() && mBraces.back().ParenDepth == mParenDepth && mBraces.back().BlockDepth == mBlocks.size();
                    if(constructorField) // { Speed = 5 }
                    {
                        Symbol symbol = MakeSymbol(mTokens[i], SymbolKind::FIELD);
                        symbol.Qualifier = mBraces.back().Table;
                        index = static_cast<int>(AddSymbol(std::move(symbol)));
                    }
                    else if(!IsLocalVisible(mTokens[i].Text) && !HasGlobal(mTokens[i].Text)) // First assignment of a global
                        index = static_cast<int>(AddSymbol(MakeSymbol(mTokens[i], SymbolKind::GLOBAL)));
                }
                else // Player.Speed = 5, self.Health = 100
                {
                    Symbol symbol = MakeSymbol(mTokens[j], SymbolKind::FIELD);
                    symbol.Qualifier = String(mTokens[j - 2].Text);
                    index = static_cast<int>(AddSymbol(std::move(symbol)));
                }

                if(index >= 0)
                    NoteAssignedValue(static_cast<size_t>(index), j + 1);
                return j + 1;
            }

        private:
            const Vector<Token>& mTokens;
            std::string_view mSource;
            Vector<Symbol> mSymbols;
            Vector<Block> mBlocks;
            Vector<Brace> mBraces;
            Vector<size_t> mPending; // Parameters/loop variables waiting for their block
            int mPendingFunction = -1;
            int mParenDepth = 0;
            int mLastAssigned = -1; // Symbol the next 'function' defines when it directly follows its '='
            String mPendingTable;   // Name of the table the next '{' (right after a '=') constructs
        };
    } // namespace

    namespace
    {
        std::string_view TrimView(std::string_view text)
        {
            while(!text.empty() && (text.front() == ' ' || text.front() == '\t'))
                text.remove_prefix(1);
            while(!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r'))
                text.remove_suffix(1);
            return text;
        }

        size_t NameLength(std::string_view text)
        {
            size_t length = 0;
            while(length < text.size() && IsNameChar(static_cast<unsigned char>(text[length])))
                length++;
            return length;
        }

        // A type as written, up to the first space outside brackets: "table<string, number>", "fun(x: number)", "Vec3|nil"
        std::string_view ReadAnnotationType(std::string_view text, size_t& outEnd)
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

        // One block of --- lines (top to bottom), what it says about the definition below it
        struct AnnotationBlock
        {
            Vector<String> Doc;
            String Type;
            Vector<std::pair<String, String>> Params; // Name, type
            Vector<String> ParamDocs;                 // Parallel
            Vector<String> Returns;
            bool HasClass = false;
            LuaSymbols::ClassDecl Class;
        };

        AnnotationBlock ReadBlock(const Vector<std::pair<int, std::string_view>>& lines)
        {
            AnnotationBlock block;
            for(const auto& [line, raw] : lines)
            {
                const std::string_view text = TrimView(raw);
                if(!text.starts_with("@"))
                {
                    if(text.find_first_not_of("-=*") != std::string_view::npos) // "----------" separators aren't documentation
                        block.Doc.emplace_back(text);
                    continue;
                }
                if(text.starts_with("@class "))
                {
                    const std::string_view rest = TrimView(text.substr(7));
                    const size_t length = NameLength(rest);
                    if(length == 0)
                        continue;
                    block.HasClass = true;
                    block.Class.Name = String(rest.substr(0, length));
                    block.Class.Line = line;
                    const size_t colon = rest.find(':', length);
                    if(colon != std::string_view::npos)
                    {
                        const std::string_view parent = TrimView(rest.substr(colon + 1));
                        block.Class.Parent = String(parent.substr(0, NameLength(parent)));
                    }
                }
                else if(text.starts_with("@field "))
                {
                    std::string_view rest = TrimView(text.substr(7));
                    for(std::string_view scope : { "public ", "private ", "protected ", "package " })
                    {
                        if(rest.starts_with(scope))
                            rest = TrimView(rest.substr(scope.size()));
                    }
                    const size_t length = NameLength(rest);
                    if(length == 0)
                        continue;
                    const size_t afterName = length + (length < rest.size() && rest[length] == '?' ? 1 : 0);
                    const std::string_view typeText = TrimView(rest.substr(afterName));
                    size_t typeEnd = 0;
                    const std::string_view type = ReadAnnotationType(typeText, typeEnd);
                    block.Class.Fields.push_back({ String(rest.substr(0, length)), String(type), String(TrimView(typeText.substr(typeEnd))), line });
                }
                else if(text.starts_with("@param "))
                {
                    const std::string_view rest = TrimView(text.substr(7));
                    const size_t length = rest.starts_with("...") ? 3 : NameLength(rest);
                    if(length == 0)
                        continue;
                    const size_t afterName = length + (length < rest.size() && rest[length] == '?' ? 1 : 0);
                    const std::string_view typeText = TrimView(rest.substr(afterName));
                    size_t typeEnd = 0;
                    const std::string_view type = ReadAnnotationType(typeText, typeEnd);
                    block.Params.emplace_back(String(rest.substr(0, length)), String(type));
                    block.ParamDocs.emplace_back(TrimView(typeText.substr(typeEnd)));
                }
                else if(text.starts_with("@return "))
                {
                    size_t typeEnd = 0;
                    block.Returns.emplace_back(ReadAnnotationType(TrimView(text.substr(8)), typeEnd));
                }
                else if(text.starts_with("@type "))
                {
                    size_t typeEnd = 0;
                    block.Type = String(ReadAnnotationType(TrimView(text.substr(6)), typeEnd));
                }
                // Other tags (@alias, @deprecated, @nodiscard, ...): nothing here uses them
            }
            return block;
        }

        String JoinLines(const Vector<String>& lines)
        {
            String text;
            for(const String& line : lines)
                text += (text.empty() ? "" : "\n") + line;
            return text;
        }

        // Every block of --- lines alone on their lines goes to the definition on the line right below it (or makes a ---@class of its own)
        void Annotate(const Vector<Token>& tokens, const Vector<Comment>& comments, Vector<Symbol>& symbols, Vector<LuaSymbols::ClassDecl>* outClasses)
        {
            int lastLine = 0;
            for(const Token& token : tokens)
                lastLine = std::max(lastLine, token.Line);
            for(const Comment& comment : comments)
                lastLine = std::max(lastLine, comment.Line);
            Vector<bool> codeLine(static_cast<size_t>(lastLine) + 2, false);
            for(const Token& token : tokens)
                codeLine[static_cast<size_t>(token.Line)] = true;

            // "---text" comments alone on their line: the tokenizer's text starts after "--"
            Vector<std::pair<int, std::string_view>> docLines;
            for(const Comment& comment : comments)
            {
                if(!comment.Text.starts_with("-") || comment.Text.find('\n') != std::string_view::npos || codeLine[static_cast<size_t>(comment.Line)])
                    continue;
                docLines.emplace_back(comment.Line, comment.Text.substr(1));
            }
            if(docLines.empty())
                return;

            // The first definition on each line (parameters and loop variables aren't definitions a comment documents)
            std::unordered_map<int, size_t> definitionAt;
            for(size_t i = 0; i < symbols.size(); i++)
            {
                if(symbols[i].Kind != SymbolKind::PARAMETER)
                    definitionAt.try_emplace(symbols[i].Line, i);
            }

            size_t first = 0;
            while(first < docLines.size())
            {
                size_t last = first;
                while(last + 1 < docLines.size() && docLines[last + 1].first == docLines[last].first + 1)
                    last++;
                const Vector<std::pair<int, std::string_view>> lines(docLines.begin() + static_cast<std::ptrdiff_t>(first), docLines.begin() + static_cast<std::ptrdiff_t>(last) + 1);
                AnnotationBlock block = ReadBlock(lines);
                const auto target = definitionAt.find(docLines[last].first + 1);
                first = last + 1;

                if(target == definitionAt.end())
                {
                    if(block.HasClass && outClasses) // A class declared on its own
                    {
                        block.Class.Doc = JoinLines(block.Doc);
                        outClasses->push_back(std::move(block.Class));
                    }
                    continue;
                }

                const size_t index = target->second;
                Symbol& symbol = symbols[index];
                symbol.Doc = JoinLines(block.Doc);
                symbol.Returns = std::move(block.Returns);
                if(!block.Type.empty())
                    symbol.Type = block.Type;
                if(block.HasClass)
                {
                    symbol.Type = block.Class.Name;
                    symbol.DeclaresClass = symbol.Kind == SymbolKind::LOCAL || symbol.Kind == SymbolKind::GLOBAL;
                    if(symbol.DeclaresClass)
                        block.Class.Table = symbol.Name;
                    block.Class.Doc = symbol.Doc;
                    if(outClasses)
                        outClasses->push_back(std::move(block.Class));
                }

                if(symbol.Kind != SymbolKind::FUNCTION || block.Params.empty())
                    continue;
                // ---@param by name, onto the signature's order, and onto the parameter symbols that follow the function
                const Vector<String> parameters = LuaSymbols::SplitParameters(symbol.Signature);
                symbol.ParamTypes.assign(parameters.size(), String());
                symbol.ParamDocs.assign(parameters.size(), String());
                for(size_t p = 0; p < parameters.size(); p++)
                {
                    for(size_t a = 0; a < block.Params.size(); a++)
                    {
                        if(block.Params[a].first == parameters[p])
                        {
                            symbol.ParamTypes[p] = block.Params[a].second;
                            symbol.ParamDocs[p] = block.ParamDocs[a];
                            break;
                        }
                    }
                }
                for(size_t k = index + 1; k < symbols.size() && symbols[k].Kind == SymbolKind::PARAMETER; k++)
                {
                    for(const auto& [name, type] : block.Params)
                    {
                        if(name == symbols[k].Name)
                        {
                            symbols[k].Type = type;
                            break;
                        }
                    }
                }
            }
        }
    } // namespace

    bool LuaSymbols::IsKeyword(std::string_view word)
    {
        return IsLuaKeyword(word);
    }

    Vector<String> LuaSymbols::SplitParameters(std::string_view signature)
    {
        Vector<String> parameters;
        if(signature.starts_with("("))
            signature.remove_prefix(1);
        if(signature.ends_with(")"))
            signature.remove_suffix(1);
        while(!signature.empty())
        {
            const size_t comma = signature.find(',');
            const std::string_view item = TrimView(signature.substr(0, comma));
            if(!item.empty())
                parameters.emplace_back(item);
            if(comma == std::string_view::npos)
                break;
            signature = signature.substr(comma + 1);
        }
        return parameters;
    }

    Vector<Token> LuaSymbols::Tokenize(std::string_view source)
    {
        return Tokenizer(source).Run();
    }

    Vector<Symbol> LuaSymbols::Parse(std::string_view source, Vector<ClassDecl>* outClasses)
    {
        Vector<Comment> comments;
        const Vector<Token> tokens = Tokenizer(source, &comments).Run();
        Vector<Symbol> symbols = Parser(tokens, source).Run();
        Annotate(tokens, comments, symbols, outClasses);
        return symbols;
    }

    const Symbol* LuaSymbols::FindVisible(const Vector<Symbol>& symbols, std::string_view name, int line)
    {
        const Symbol* best = nullptr;
        for(const Symbol& symbol : symbols)
        {
            if(symbol.Local && symbol.Name == name && symbol.Line <= line && symbol.ScopeEnd >= line && (!best || symbol.Line >= best->Line))
                best = &symbol;
        }
        if(best)
            return best;

        for(const Symbol& symbol : symbols)
        {
            if(!symbol.Local && symbol.Qualifier.empty() && symbol.Name == name && (symbol.Kind == SymbolKind::GLOBAL || symbol.Kind == SymbolKind::FUNCTION))
                return &symbol;
        }
        return nullptr;
    }

    const Symbol* LuaSymbols::FindMember(const Vector<Symbol>& symbols, std::string_view qualifier, std::string_view name)
    {
        for(const Symbol& symbol : symbols)
        {
            if(symbol.Name == name && symbol.Qualifier == qualifier && (symbol.Kind == SymbolKind::FIELD || symbol.Kind == SymbolKind::FUNCTION))
                return &symbol;
        }
        return nullptr;
    }

    Vector<LuaSymbols::Occurrence> LuaSymbols::FindOccurrences(std::string_view source, std::string_view name)
    {
        Vector<Occurrence> occurrences;
        const Vector<Token> tokens = Tokenizer(source).Run();
        for(size_t i = 0; i < tokens.size(); i++)
        {
            if(tokens[i].Type != TokenType::NAME || tokens[i].Text != name)
                continue;
            Occurrence occurrence;
            occurrence.Line = tokens[i].Line;
            occurrence.Column = tokens[i].Column;
            occurrence.Member = i > 0 && tokens[i - 1].Type == TokenType::OP && (tokens[i - 1].Text == "." || tokens[i - 1].Text == ":");
            occurrences.push_back(occurrence);
        }
        return occurrences;
    }

    Vector<String> LuaSymbols::MemberNames(std::string_view source)
    {
        Vector<String> names;
        const Vector<Token> tokens = Tokenizer(source).Run();
        for(size_t i = 1; i < tokens.size(); i++)
        {
            if(tokens[i].Type != TokenType::NAME || tokens[i - 1].Type != TokenType::OP || (tokens[i - 1].Text != "." && tokens[i - 1].Text != ":"))
                continue;
            if(std::find(names.begin(), names.end(), tokens[i].Text) == names.end())
                names.push_back(String(tokens[i].Text));
        }
        return names;
    }

    Vector<LuaSymbols::Tag> LuaSymbols::FindTags(std::string_view source)
    {
        static constexpr std::array<std::string_view, 5> KINDS = { "TODO", "FIXME", "HACK", "BUG", "NOTE" };

        Vector<Comment> comments;
        Tokenizer(source, &comments).Run();

        Vector<Tag> tags;
        for(const Comment& comment : comments)
        {
            const std::string_view text = comment.Text;
            for(size_t i = 0; i < text.size(); i++)
            {
                const unsigned char previous = i > 0 ? static_cast<unsigned char>(text[i - 1]) : ' ';
                if(IsNameChar(previous))
                    continue; // Only at the start of a word

                std::string_view kind;
                size_t textStart = i;
                const bool hashtag = text[i] == '#' && i + 1 < text.size() && IsNameStart(static_cast<unsigned char>(text[i + 1])) && (previous == ' ' || previous == '\t' || previous == '-');
                if(hashtag)
                {
                    size_t end = i + 1;
                    while(end < text.size() && (IsNameChar(static_cast<unsigned char>(text[end])) || text[end] == '-'))
                        end++;
                    kind = text.substr(i, end - i);
                    textStart = end;
                }
                else
                {
                    for(std::string_view candidate : KINDS)
                    {
                        const size_t after = i + candidate.size();
                        if(text.substr(i).starts_with(candidate) && (after == text.size() || !IsNameChar(static_cast<unsigned char>(text[after]))))
                        {
                            kind = candidate;
                            textStart = after;
                            break;
                        }
                    }
                }
                if(kind.empty())
                    continue;

                size_t lineEnd = text.find('\n', textStart);
                if(lineEnd == std::string_view::npos)
                    lineEnd = text.size();
                std::string_view rest = text.substr(textStart, lineEnd - textStart);
                while(!rest.empty() && (rest.front() == ':' || rest.front() == ' ' || rest.front() == '\t' || rest.front() == '-'))
                    rest.remove_prefix(1);
                while(!rest.empty() && (rest.back() == ' ' || rest.back() == '\t' || rest.back() == '\r'))
                    rest.remove_suffix(1);

                // Position: lines inside a long comment count from its start
                Tag tag;
                tag.Kind = String(kind);
                tag.Text = String(rest);
                const std::string_view before = text.substr(0, i);
                const size_t newlines = static_cast<size_t>(std::count(before.begin(), before.end(), '\n'));
                const size_t lineStart = newlines > 0 ? before.rfind('\n') + 1 : 0;
                const int prefixColumns = static_cast<int>(std::count_if(before.begin() + static_cast<std::ptrdiff_t>(lineStart), before.end(), [](char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; }));
                tag.Line = comment.Line + static_cast<int>(newlines);
                tag.Column = newlines > 0 ? prefixColumns : comment.Column + 2 + prefixColumns;
                tags.push_back(std::move(tag));
                i = textStart > i ? textStart - 1 : i;
            }
        }
        return tags;
    }

    const Symbol* LuaSymbols::FindEnclosingFunction(const Vector<Symbol>& symbols, int line)
    {
        const Symbol* best = nullptr;
        for(const Symbol& symbol : symbols)
        {
            if(symbol.Kind == SymbolKind::FUNCTION && symbol.Line <= line && line <= symbol.BodyEnd && (!best || symbol.Line >= best->Line))
                best = &symbol;
        }
        return best;
    }

} // namespace Surge
