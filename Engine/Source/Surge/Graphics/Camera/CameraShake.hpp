// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Defines.hpp"
#include <glm/glm.hpp>
#include <array>

namespace Surge
{
    class RuntimeCamera;

    struct CameraShakeDesc
    {
        float Strength = 1.0f;   // 1 = a hard hit, unclamped
        float Duration = 0.5f;   // Seconds of decay after FadeIn, ignored by Loop
        float Frequency = 14.0f; // Noise speed in Hz: low sways, high rattles
        float Angle = 3.0f;      // Max yaw/pitch at strength 1 in degrees, roll gets 2/3 (perspective)
        float Offset = 0.08f;    // Max local translation at strength 1: units (perspective), share of the orthographic size (orthographic)
        float FadeIn = 0.0f;     // Seconds
        bool Loop = false;       // Holds Strength until Stop
    };

    // Live shake of a CameraComponent (Lua CameraC:Shake): up to MAX_LAYERS shakes added together, each smooth seeded value noise times an envelope. Only the rendered
    // view moves (CameraComponent::GetViewTransform), never the TransformComponent, so scripts, physics and the audio listener keep the steady pose. Fixed storage, no allocation. A copy starts empty (Play mode copies, duplicates, prefabs)
    class CameraShake
    {
    public:
        static constexpr Uint MAX_LAYERS = 4;

        CameraShake() = default;
        ~CameraShake() = default;
        CameraShake(const CameraShake&) {}
        CameraShake& operator=(const CameraShake& other)
        {
            if(this != &other)
                *this = CameraShake();
            return *this;
        }
        CameraShake(CameraShake&&) noexcept = default;
        CameraShake& operator=(CameraShake&&) noexcept = default;

        // Adds a layer, a full stack replaces the one with the least energy left. Shown from the next Update
        void Add(const CameraShakeDesc& desc);
        // Every layer fades out linearly over 'fadeOut' seconds, 0 stops at once
        void Stop(float fadeOut);
        // Advances the layers by 'deltaTime' (scaled scene time) and evaluates the offset for 'camera''s projection
        void Update(float deltaTime, const RuntimeCamera& camera);

        bool IsShaking() const { return mActiveCount != 0; }

        // Camera local offset (translation, then rotation) as of the last Update. Identity while not shaking
        const glm::mat4& GetMatrix() const { return mMatrix; }

    private:
        struct Layer
        {
            CameraShakeDesc Desc;
            float Time = 0.0f;
            float Phase = 0.0f;         // Time * Frequency, wrapped (see NOISE_PERIOD)
            float StopDuration = 0.0f;  // > 0 once Stop was called
            float StopRemaining = 0.0f;
            float Energy = 0.0f;        // Envelope * Strength as of the last Update (picks the layer a full stack replaces)
            Uint Seed = 0;
            bool Active = false;
        };

        // Envelope of a layer at its current time, 0 = finished
        static float EvaluateEnvelope(const Layer& layer);

    private:
        std::array<Layer, MAX_LAYERS> mLayers {};
        Uint mActiveCount = 0;
        Uint mNextSeed = 1;
        glm::mat4 mMatrix { 1.0f };
    };

} // namespace Surge
