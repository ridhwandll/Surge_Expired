// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Scripting/ScriptLanguage.hpp"
#include "Scripting/LuaApi.hpp"
#include <string_view>
#include <unordered_set>

namespace Surge
{
    namespace
    {
        std::unordered_set<String> sKeywords; // Lua's + self (Visual Assist colors 'this' as a keyword)
        const std::unordered_set<String> sLibraries = { "math", "string", "table", "os", "coroutine", "utf8", "_G", "_ENV" };

        constexpr bool IsNameStart(ImWchar c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c >= 0x80; }
        constexpr bool IsNameChar(ImWchar c) { return IsNameStart(c) || (c >= '0' && c <= '9'); }

        // MAX_SPEED, Key.SPACE: at least two characters, no lower case letter
        bool IsConstantName(const String& name)
        {
            bool hasLetter = false;
            for(char c : name)
            {
                if(c >= 'a' && c <= 'z')
                    return false;
                hasLetter |= (c >= 'A' && c <= 'Z');
            }
            return hasLetter && name.size() > 1;
        }

        // Runs before the editor's own identifier tokenizer, returning start hands everything else (numbers, punctuation) back to it
        TextEditor::Iterator Tokenize(TextEditor::Iterator start, TextEditor::Iterator end, TextEditor::Color& color)
        {
            if(!IsNameStart(*start))
                return start;

            String name;
            TextEditor::Iterator tokenEnd = start;
            while(tokenEnd < end && IsNameChar(*tokenEnd))
            {
                const ImWchar c = *tokenEnd;
                name.push_back(c < 0x80 ? static_cast<char>(c) : '?');
                ++tokenEnd;
            }

            if(sKeywords.contains(name))
            {
                color = TextEditor::Color::keyword;
                return tokenEnd;
            }

            TextEditor::Iterator next = tokenEnd;
            while(next < end && (*next == ' ' || *next == '\t'))
                ++next;
            const ImWchar following = next < end ? *next : 0;
            const bool call = following == '(' || following == '"' || following == '\'' || following == '{'; // f(x), f"x", f{x}
            const bool member = start.hasPrevious() && (start.previous() == '.' || start.previous() == ':');

            if(call)
                color = ScriptLanguage::METHOD;
            else if(IsConstantName(name))
                color = member ? ScriptLanguage::ENUM_MEMBER : ScriptLanguage::CONSTANT; // Key.SPACE / MAX_SPEED
            else if(member)
                color = ScriptLanguage::VARIABLE;
            else if(LuaApi::IsSurgeType(name) || LuaApi::IsProjectType(name)) // Every ---@class, ---@enum and global table of SurgeAPI.lua, the project's ---@class types
                color = ScriptLanguage::TYPE;
            else if(sLibraries.contains(name))
                color = ScriptLanguage::NAMESPACE;
            else
                color = ScriptLanguage::VARIABLE;
            return tokenEnd;
        }

    } // namespace

    const TextEditor::Language* ScriptLanguage::GetLua()
    {
        static TextEditor::Language language;
        static bool initialized = false;
        if(!initialized)
        {
            initialized = true;
            if(const TextEditor::Language* lua = TextEditor::LookupLanguage("Lua"))
                language = *lua; // Comments, strings, long brackets, numbers
            language.name = "Lua";
            language.customTokenizer = Tokenize;

            for(const std::string& keyword : language.keywords)
                sKeywords.insert(keyword);
            sKeywords.insert("self");
            LuaApi::GetClasses(); // Parsed now rather than on the first highlighted line
        }
        return &language;
    }

    TextEditor::Palette ScriptLanguage::GetPalette(EditorUI::Theme theme)
    {
        using Color = TextEditor::Color;
        const EditorUI::Colors::Code::Palette& code = theme == EditorUI::Theme::LIGHT ? EditorUI::Colors::Code::Light : EditorUI::Colors::Code::Dark;

        TextEditor::Palette palette = TextEditor::GetDarkPalette();
        auto set = [&palette](Color slot, const ImVec4& color) { palette[static_cast<size_t>(slot)] = EditorUI::ToU32(color); };

        set(Color::text, code.Text);
        set(Color::keyword, code.Keyword);
        set(Color::declaration, code.Type);
        set(Color::number, code.Number);
        set(Color::string, code.String);
        set(Color::punctuation, code.Punctuation);
        set(Color::preprocessor, code.Constant);
        set(Color::identifier, code.Variable);
        set(Color::qualifiedSeparator, code.Punctuation);
        set(Color::comment, code.Comment);
        set(Color::background, code.Background);
        set(Color::cursor, code.Cursor);
        set(Color::selection, code.Selection);
        set(Color::whitespace, code.Whitespace);
        set(Color::matchingBracketBackground, code.BracketBackground);
        set(Color::matchingBracketActive, code.BracketActive);
        set(Color::matchingBracketLevel1, code.Punctuation); // No rainbow brackets in Visual Assist
        set(Color::matchingBracketLevel2, code.Punctuation);
        set(Color::matchingBracketLevel3, code.Punctuation);
        set(Color::matchingBracketError, code.BracketError);
        set(Color::lineNumber, code.LineNumber);
        set(Color::currentLineNumber, code.CurrentLineNumber);
        set(Color::currentLineHighlight, code.CurrentLine);
        set(Color::currentLineHighlightBorder, code.CurrentLineBorder);

        set(METHOD, code.Method);
        set(TYPE, code.Type);
        set(VARIABLE, code.Variable);
        set(CONSTANT, code.Constant);
        set(NAMESPACE, code.Namespace);
        set(ENUM_MEMBER, code.EnumMember);
        for(Color unused : { Color::customColor7, Color::customColor8, Color::customColor9 })
            set(unused, code.Text);
        return palette;
    }

} // namespace Surge
