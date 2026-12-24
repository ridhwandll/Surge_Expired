// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Scripting/LuaSnippets.hpp"
#include <algorithm>
#include <array>
#include <unordered_map>

namespace Surge
{
    namespace
    {
        using LuaSnippets::Snippet;

        // Lua basics, then Surge's own (callbacks, Properties, components, UI, physics, ...)
        constexpr std::array<Snippet, 44> SNIPPETS = { {
            // Lua
            { "fn", "Function", "function ${1:Name}(${2})\n\t$0\nend" },
            { "lfn", "Local function", "local function ${1:Name}(${2})\n\t$0\nend" },
            { "if", "If", "if ${1:condition} then\n\t$0\nend" },
            { "ife", "If / else", "if ${1:condition} then\n\t$2\nelse\n\t$0\nend" },
            { "elif", "Else if", "elseif ${1:condition} then\n\t$0" },
            { "for", "Numeric for", "for ${1:i} = ${2:1}, ${3:10} do\n\t$0\nend" },
            { "fori", "For over an array (ipairs)", "for ${1:i}, ${2:value} in ipairs(${3:array}) do\n\t$0\nend" },
            { "forp", "For over a table (pairs)", "for ${1:key}, ${2:value} in pairs(${3:t}) do\n\t$0\nend" },
            { "while", "While", "while ${1:condition} do\n\t$0\nend" },
            { "rep", "Repeat / until", "repeat\n\t$0\nuntil ${1:condition}" },
            { "log", "Log.Info", "Log.Info(\"${1:Message}\")" },

            // Surge
            { "surge-script", "Entity script: Properties, OnCreate and OnUpdate",
              "Properties = {\n\t${1:Speed} = Property.Float(${2:5.0}, ${3:0.0}, ${4:20.0}, \"${5:Units per second}\"),\n}\n\n---@param entity Entity\nfunction OnCreate(entity)\n\t$0\nend\n\n"
              "---@param entity Entity\n---@param deltaTime number\nfunction OnUpdate(entity, deltaTime)\nend" },
            { "surge-module", "Module shared through require()", "local ${1:${TM_FILENAME_BASE}} = {}\n\n$0\n\nreturn ${1}" },
            { "OnCreate", "Once, the frame the script starts", "---@param entity Entity\nfunction OnCreate(entity)\n\t$0\nend" },
            { "OnEnable", "After OnCreate, and whenever the script is enabled again", "---@param entity Entity\nfunction OnEnable(entity)\n\t$0\nend" },
            { "OnDisable", "When disabled, and before OnDestroy", "---@param entity Entity\nfunction OnDisable(entity)\n\t$0\nend" },
            { "OnUpdate", "Every frame", "---@param entity Entity\n---@param deltaTime number\nfunction OnUpdate(entity, deltaTime)\n\t$0\nend" },
            { "OnLateUpdate", "Every frame, after every OnUpdate (cameras, follow logic)", "---@param entity Entity\n---@param deltaTime number\nfunction OnLateUpdate(entity, deltaTime)\n\t$0\nend" },
            { "OnFixedUpdate", "Before every physics step, forces go here", "---@param entity Entity\n---@param fixedDeltaTime number\nfunction OnFixedUpdate(entity, fixedDeltaTime)\n\t$0\nend" },
            { "OnDestroy", "Entity destroyed, scene unloaded or Play stopped", "---@param entity Entity\nfunction OnDestroy(entity)\n\t$0\nend" },
            { "OnCollisionEnter", "Physics contact begins", "---@param entity Entity\n---@param other Entity\n---@param hit ContactHit Point, Normal (toward this entity), Speed\nfunction OnCollisionEnter(entity, other, hit)\n\t$0\nend" },
            { "OnCollisionExit", "Physics contact ends ('other' may be destroyed already)",
              "---@param entity Entity\n---@param other Entity\nfunction OnCollisionExit(entity, other)\n\tif not other:IsValid() then return end\n\t$0\nend" },
            { "OnTriggerEnter", "A sensor (IsSensor) contact begins", "---@param entity Entity\n---@param other Entity\nfunction OnTriggerEnter(entity, other)\n\t$0\nend" },
            { "OnControllerHit", "A character touched something (on both sides)",
              "---@param entity Entity\n---@param other Entity\n---@param hit ContactHit Point, Normal (toward this entity), Speed\nfunction OnControllerHit(entity, other, hit)\n\t$0\nend" },
            { "OnJointBreak", "One of this entity's joints broke",
              "---@param entity Entity\n---@param jointName string\n---@param other Entity|nil Connected entity, nil for the world\nfunction OnJointBreak(entity, jointName, other)\n\t$0\nend" },
            { "OnAnimationEvent", "The playing clip passed an event (Animator > Events)",
              "---@param entity Entity\n---@param event string The event's name\n---@param clip string The clip it is in\nfunction OnAnimationEvent(entity, event, clip)\n\tif event == \"${1:Hit}\" then\n\t\t$0\n\tend\nend" },
            { "OnTriggerExit", "A sensor contact ends ('other' may be destroyed already)",
              "---@param entity Entity\n---@param other Entity\nfunction OnTriggerExit(entity, other)\n\tif not other:IsValid() then return end\n\t$0\nend" },
            { "Properties", "Per-entity values edited in the Inspector", "Properties = {\n\t$0\n}" },
            { "prop-float", "Property.Float", "${1:Name} = Property.Float(${2:1.0}, ${3:0.0}, ${4:10.0}, \"${5:Tooltip}\")," },
            { "prop-int", "Property.Int", "${1:Name} = Property.Int(${2:1}, ${3:0}, ${4:10}, \"${5:Tooltip}\")," },
            { "prop-bool", "Property.Bool", "${1:Name} = Property.Bool(${2|true,false|}, \"${3:Tooltip}\")," },
            { "prop-string", "Property.String", "${1:Name} = Property.String(\"${2}\", \"${3:Tooltip}\")," },
            { "prop-vec3", "Property.Vec3", "${1:Name} = Property.Vec3(${2:0}, ${3:0}, ${4:0}, \"${5:Tooltip}\")," },
            { "prop-color", "Property.Color", "${1:Tint} = Property.Color(${2:1}, ${3:1}, ${4:1}, ${5:1}, \"${6:Tooltip}\")," },
            { "prop-entity", "Property.Entity (nil when nothing is assigned)", "${1:Target} = Property.Entity(\"${2:Tooltip}\")," },
            { "prop-asset", "Property.Asset (the script gets the asset's path)",
              "${1:Asset} = Property.Asset(\"${2|MESH,TEXTURE2D,AUDIO,MATERIAL,SCRIPT,FONT,SCENE,UI_LAYOUT,PARTICLE_EFFECT,PREFAB|}\", nil, \"${3:Tooltip}\")," },
            { "prop-enum", "Property.Enum", "${1:Mode} = Property.Enum(\"${2:A}\", { \"${2:A}\", \"${3:B}\" }, \"${4:Tooltip}\")," },
            { "prop-array", "Property.Array", "${1:Items} = Property.Array(\"${2|Float,Int,Bool,String,Vec2,Vec3,Vec4,Color,Entity,Asset|}\", nil, \"${3:Tooltip}\")," },
            { "require", "Module from the Assets folder (Scripts.Game.State = Assets/Scripts/Game/State.lua)", "local ${1:Module} = require(\"${2:Scripts.${1}}\")" },
            { "raycast", "Physics.Raycast", "local hit = Physics.Raycast(${1:origin}, ${2:direction}, ${3:100.0})\nif hit and hit.Entity then\n\t$0\nend" },
            { "touches", "Every active touch (left mouse counts as one on desktop)", "for i = 1, Input.GetTouchCount() do\n\tlocal touch = Input.GetTouch(i)\n\t$0\nend" },
            { "findwidget", "UICanvasC:FindWidget",
              "local ${1:button} = entity.UICanvasC:FindWidget(\"${2:Name}\") --[[@as ${3|UIButton,UIText,UIImage,UIImageButton,UIProgressBar,UIToggle,UISlider,UIJoystick,UIScrollView,UIListView,UIInputField,UIDropdown,UIModal,UITabView|}]]" },
            { "onclick", "Button click handler", "${1:button}:OnClick(function(self)\n\t$0\nend)" },
            { "getstats", "Diagnostics stats (one reused table, no garbage)",
              "local stats = {}\nDiagnostics.GetStats(stats)\nLog.Info(string.format(\"%.1f FPS, CPU %.2f ms, GPU %.2f ms\", stats.FPS, stats.CPUWorkMs, stats.GPUWorkMs))" },
        } };

        int CodePoints(std::string_view text)
        {
            return static_cast<int>(std::count_if(text.begin(), text.end(), [](char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; }));
        }

        class Expander
        {
        public:
            Expander(std::string_view body, std::string_view indent, std::string_view indentUnit, std::string_view fileName)
                : mBody(body), mIndent(indent), mIndentUnit(indentUnit), mFileName(fileName) {}

            LuaSnippets::Expansion Run()
            {
                Parse(0, false);
                if(std::none_of(mResult.Stops.begin(), mResult.Stops.end(), [](const LuaSnippets::Stop& stop) { return stop.Number == 0; }))
                {
                    LuaSnippets::Stop end; // No $0: the cursor ends after the text
                    end.Line = mLine;
                    end.Column = mColumn;
                    mResult.Stops.push_back(end);
                }
                return std::move(mResult);
            }

        private:
            void Append(std::string_view text)
            {
                for(char c : text)
                {
                    if(c == '\n')
                    {
                        mResult.Text.push_back('\n');
                        mResult.Text.append(mIndent);
                        mLine++;
                        mColumn = CodePoints(mIndent);
                    }
                    else if(c == '\t')
                    {
                        mResult.Text.append(mIndentUnit);
                        mColumn += CodePoints(mIndentUnit);
                    }
                    else
                    {
                        mResult.Text.push_back(c);
                        if((static_cast<unsigned char>(c) & 0xC0) != 0x80)
                            mColumn++;
                    }
                }
            }

            int ReadNumber(size_t& position) const
            {
                int number = 0;
                while(position < mBody.size() && mBody[position] >= '0' && mBody[position] <= '9')
                    number = number * 10 + (mBody[position++] - '0');
                return number;
            }

            // A stop starts here, its default (if any) gets appended by the caller. Returns its index
            size_t BeginStop(int number)
            {
                LuaSnippets::Stop stop;
                stop.Number = number;
                stop.Line = mLine;
                stop.Column = mColumn;
                stop.Mirror = mDefaults.contains(number);
                mResult.Stops.push_back(stop);
                return mResult.Stops.size() - 1;
            }

            void EndStop(size_t index, size_t textStart)
            {
                LuaSnippets::Stop& stop = mResult.Stops[index];
                stop.Length = stop.Line == mLine ? mColumn - stop.Column : 0;
                if(!stop.Mirror)
                    mDefaults[stop.Number] = mResult.Text.substr(textStart);
            }

            // Appends the body from position until the end (or the '}' closing a default when nested). Returns where it stopped
            size_t Parse(size_t position, bool nested)
            {
                while(position < mBody.size())
                {
                    const char c = mBody[position];
                    if(nested && c == '}')
                        return position;
                    if(c == '\\' && position + 1 < mBody.size() && (mBody[position + 1] == '$' || mBody[position + 1] == '}' || mBody[position + 1] == '\\'))
                    {
                        Append(mBody.substr(position + 1, 1));
                        position += 2;
                        continue;
                    }
                    if(c != '$' || position + 1 >= mBody.size())
                    {
                        Append(mBody.substr(position, 1));
                        position++;
                        continue;
                    }

                    const char next = mBody[position + 1];
                    if(next >= '0' && next <= '9') // $1: an empty stop, or a mirror of an earlier one
                    {
                        position++;
                        const int number = ReadNumber(position);
                        const size_t textStart = mResult.Text.size();
                        const size_t index = BeginStop(number);
                        if(const auto it = mDefaults.find(number); it != mDefaults.end())
                            Append(it->second);
                        EndStop(index, textStart);
                    }
                    else if(next == '{' && position + 2 < mBody.size() && mBody[position + 2] >= '0' && mBody[position + 2] <= '9')
                    {
                        position += 2;
                        const int number = ReadNumber(position);
                        const size_t textStart = mResult.Text.size();
                        const size_t index = BeginStop(number);
                        if(position < mBody.size() && mBody[position] == ':') // ${1:default}
                            position = Parse(position + 1, true);
                        else if(position < mBody.size() && mBody[position] == '|') // ${1|a,b|}: the first choice
                        {
                            const size_t end = mBody.find('|', position + 1);
                            const size_t comma = mBody.find(',', position + 1);
                            const size_t choiceEnd = std::min(end, comma);
                            Append(mBody.substr(position + 1, (choiceEnd == std::string_view::npos ? mBody.size() : choiceEnd) - position - 1));
                            position = end == std::string_view::npos ? mBody.size() : end + 1;
                        }
                        else if(const auto it = mDefaults.find(number); it != mDefaults.end()) // ${1}: a mirror
                            Append(it->second);
                        EndStop(index, textStart);
                        if(position < mBody.size() && mBody[position] == '}')
                            position++;
                    }
                    else if(next == '{') // ${VARIABLE} / ${VARIABLE:default}
                    {
                        size_t end = position + 2;
                        while(end < mBody.size() && mBody[end] != '}' && mBody[end] != ':')
                            end++;
                        const std::string_view variable = mBody.substr(position + 2, end - position - 2);
                        if(variable == "TM_FILENAME_BASE")
                        {
                            Append(mFileName);
                            if(end < mBody.size() && mBody[end] == ':') // Skip the default
                                end = mBody.find('}', end);
                            position = end == std::string_view::npos ? mBody.size() : end + 1;
                        }
                        else
                        {
                            position = end < mBody.size() && mBody[end] == ':' ? Parse(end + 1, true) : end;
                            if(position < mBody.size() && mBody[position] == '}')
                                position++;
                        }
                    }
                    else
                    {
                        Append("$");
                        position++;
                    }
                }
                return position;
            }

        private:
            std::string_view mBody;
            std::string_view mIndent;
            std::string_view mIndentUnit;
            std::string_view mFileName;
            LuaSnippets::Expansion mResult;
            std::unordered_map<int, String> mDefaults; // Text of each number's first stop, what its mirrors start with
            int mLine = 0;
            int mColumn = 0;
        };
    } // namespace

    std::span<const LuaSnippets::Snippet> LuaSnippets::GetAll()
    {
        return SNIPPETS;
    }

    const LuaSnippets::Snippet* LuaSnippets::Find(std::string_view prefix)
    {
        for(const Snippet& snippet : SNIPPETS)
        {
            if(prefix == snippet.Prefix)
                return &snippet;
        }
        return nullptr;
    }

    LuaSnippets::Expansion LuaSnippets::Expand(const Snippet& snippet, std::string_view indent, std::string_view indentUnit, std::string_view fileName)
    {
        return Expander(snippet.Body, indent, indentUnit, fileName).Run();
    }

} // namespace Surge
