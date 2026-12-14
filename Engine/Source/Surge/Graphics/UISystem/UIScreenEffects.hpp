// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Graphics/Camera/CameraTypes.hpp"
#include <glm/glm.hpp>

namespace Surge::UI
{
    struct DrawList;

    // Full screen fades and cinematic letterbox bars (Lua Screen.*), owned by the UI Manager. Plain colored quads in the UI pass: no extra
    // render pass, nothing drawn while idle. They run on real time (they keep moving while the game is paused) and reset with the session
    class ScreenEffects
    {
    public:
        // Fades the screen's cover to 'alpha' (0 clear, 1 opaque 'color') over 'duration' seconds, from the current alpha
        void FadeTo(float alpha, float duration, const glm::vec3& color, CameraEasing easing);
        bool IsFading() const { return mFadeTime < mFadeDuration; }
        float GetFadeAlpha() const { return mFadeAlpha; }
        // false: the fade sits under the game UI (a chapter title over black), true (default): above it, the performance overlay excepted
        void SetFadeAboveUI(bool above) { mFadeAboveUI = above; }
        bool IsFadeAboveUI() const { return mFadeAboveUI; }

        // Black bars at the top and bottom, each 'amount' of the screen height (0 hides them), sliding over 'duration' seconds
        void SetLetterbox(float amount, float duration);
        float GetLetterbox() const { return mLetterbox; }

        void Reset() { *this = ScreenEffects(); }
        void Update(float deltaTime);

        // Under every canvas: the bars (subtitles on a canvas stay readable) and a fade below the UI. Above every canvas: a fade above it
        void DrawBelowUI(DrawList& drawList, const glm::vec2& resolution) const;
        void DrawAboveUI(DrawList& drawList, const glm::vec2& resolution) const;

    private:
        void DrawFade(DrawList& drawList, const glm::vec2& resolution) const;

        glm::vec3 mFadeColor { 0.0f };
        float mFadeAlpha = 0.0f;
        float mFadeFrom = 0.0f;
        float mFadeTo = 0.0f;
        float mFadeTime = 0.0f;
        float mFadeDuration = 0.0f;
        CameraEasing mFadeEasing = CameraEasing::LINEAR;
        bool mFadeAboveUI = true;

        float mLetterbox = 0.0f;
        float mLetterboxFrom = 0.0f;
        float mLetterboxTo = 0.0f;
        float mLetterboxTime = 0.0f;
        float mLetterboxDuration = 0.0f;
    };

} // namespace Surge::UI
