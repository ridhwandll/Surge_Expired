// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Surge/Graphics/UISystem/UIScreenEffects.hpp"
#include "Surge/Graphics/UISystem/UIWidgets.hpp"
#include <algorithm>
#include <cmath>

namespace Surge::UI
{
    void ScreenEffects::FadeTo(float alpha, float duration, const glm::vec3& color, CameraEasing easing)
    {
        mFadeColor = glm::clamp(color, glm::vec3(0.0f), glm::vec3(1.0f));
        mFadeFrom = mFadeAlpha;
        mFadeTo = glm::clamp(alpha, 0.0f, 1.0f);
        mFadeEasing = easing;
        mFadeTime = 0.0f;
        mFadeDuration = std::max(duration, 0.0f);
        if(mFadeDuration <= 0.0f)
            mFadeAlpha = mFadeTo; // Instant: IsFading() is already false
    }

    void ScreenEffects::SetLetterbox(float amount, float duration)
    {
        mLetterboxFrom = mLetterbox;
        mLetterboxTo = glm::clamp(amount, 0.0f, 0.45f);
        mLetterboxTime = 0.0f;
        mLetterboxDuration = std::max(duration, 0.0f);
        if(mLetterboxDuration <= 0.0f)
            mLetterbox = mLetterboxTo;
    }

    void ScreenEffects::Update(float deltaTime)
    {
        if(mFadeTime < mFadeDuration)
        {
            mFadeTime = std::min(mFadeTime + deltaTime, mFadeDuration);
            mFadeAlpha = glm::mix(mFadeFrom, mFadeTo, CameraMath::ApplyEasing(mFadeEasing, mFadeTime / mFadeDuration));
        }
        if(mLetterboxTime < mLetterboxDuration)
        {
            mLetterboxTime = std::min(mLetterboxTime + deltaTime, mLetterboxDuration);
            mLetterbox = glm::mix(mLetterboxFrom, mLetterboxTo, CameraMath::ApplyEasing(CameraEasing::SINE_IN_OUT, mLetterboxTime / mLetterboxDuration));
        }
    }

    void ScreenEffects::DrawFade(DrawList& drawList, const glm::vec2& resolution) const
    {
        if(mFadeAlpha <= 0.0f)
            return;

        UISpriteCmd cmd = {};
        cmd.Min = { 0.0f, 0.0f };
        cmd.Max = resolution;
        cmd.Color = glm::vec4(mFadeColor, mFadeAlpha);
        cmd.Texture = ImageHandle::Invalid(); // The UI pass binds its white image
        drawList.AddSprite(cmd);
    }

    void ScreenEffects::DrawBelowUI(DrawList& drawList, const glm::vec2& resolution) const
    {
        if(mLetterbox > 0.0f)
        {
            // Rounded up: half a pixel of scene peeking through a bar's edge flickers while it slides
            const float height = std::ceil(mLetterbox * resolution.y);
            UISpriteCmd bar = {};
            bar.Color = { 0.0f, 0.0f, 0.0f, 1.0f };
            bar.Texture = ImageHandle::Invalid();
            bar.Min = { 0.0f, 0.0f };
            bar.Max = { resolution.x, height };
            drawList.AddSprite(bar);
            bar.Min = { 0.0f, resolution.y - height };
            bar.Max = resolution;
            drawList.AddSprite(bar);
        }
        if(!mFadeAboveUI)
            DrawFade(drawList, resolution);
    }

    void ScreenEffects::DrawAboveUI(DrawList& drawList, const glm::vec2& resolution) const
    {
        if(mFadeAboveUI)
            DrawFade(drawList, resolution);
    }

} // namespace Surge::UI
