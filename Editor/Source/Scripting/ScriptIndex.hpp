// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Scripting/LuaSymbols.hpp"
#include "Surge/Asset/Asset.hpp"
#include <functional>

namespace Surge
{
    // Every registered script of the project with its source and definitions, for the Script Editor's project wide tools
    // (Alt+Shift+S symbols, references, rename, the TODO list). Refreshed on demand, never per frame: a closed script is parsed
    // again only when its file changed, an open tab always from its (unsaved) text
    class ScriptIndex
    {
    public:
        struct Script
        {
            AssetID ID = UUID::INVALID;
            String RelativePath;
            String Source; // \n line endings, like the editor's text
            Vector<LuaSymbols::Symbol> Symbols;
            uint64_t ModTime = 0;   // Of the file the source was read from, 0 when it came from a tab
            bool FromBuffer = false;
        };

        // The unsaved text of an open tab: true and the text, false when the script isn't open
        using BufferProvider = std::function<bool(AssetID id, String& outText)>;

        void Refresh(const BufferProvider& buffers);
        const Vector<Script>& GetScripts() const { return mScripts; } // Sorted by path
        const Script* Find(AssetID id) const;
        void Clear() { mScripts.clear(); }

    private:
        Vector<Script> mScripts;
    };
} // namespace Surge
