// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Surge/Graphics/Camera/CameraShake.hpp"
#include "Surge/Graphics/Camera/RuntimeCamera.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <cmath>

namespace Surge
{
    namespace
    {
        // Lattice indices wrap at NOISE_PERIOD and so does a layer's phase: the noise stays continuous across the wrap and the phase never grows large enough to lose float precision, however long a looping shake runs
        constexpr Uint NOISE_PERIOD = 65536;
        constexpr Uint CHANNELS = 5; // Yaw, pitch, roll, offset X, offset Y
        constexpr float ROLL_SHARE = 2.0f / 3.0f;

        // Hashed lattice value in [-1, 1]
        FORCEINLINE float LatticeValue(Uint index, Uint seed)
        {
            Uint h = (index & (NOISE_PERIOD - 1)) * 374761393u + seed * 668265263u;
            h = (h ^ (h >> 13)) * 1274126177u;
            h ^= h >> 16;
            return static_cast<float>(h >> 8) * (2.0f / 16777215.0f) - 1.0f; // Top 24 bits: exact in a float
        }

        // Smooth 1D value noise in [-1, 1]: lattice values blended with a smoothstep, so the camera eases between targets instead of jittering
        FORCEINLINE float ValueNoise(float x, Uint seed)
        {
            const float cell = std::floor(x);
            const float f = x - cell;
            const float u = f * f * (3.0f - 2.0f * f);
            const Uint index = static_cast<Uint>(cell);
            return glm::mix(LatticeValue(index, seed), LatticeValue(index + 1, seed), u);
        }

        FORCEINLINE bool IsStopping(float stopDuration) { return stopDuration > 0.0f; }

    } // namespace

    void CameraShake::Add(const CameraShakeDesc& desc)
    {
        SG_ASSERT(desc.Strength > 0.0f && desc.Frequency > 0.0f, "[CameraShake] Strength and Frequency must be positive (the Lua binding sanitizes them)");
        SG_ASSERT(desc.Loop || desc.Duration > 0.0f, "[CameraShake] A one-shot shake needs a positive Duration");
        SG_ASSERT(desc.FadeIn >= 0.0f && desc.Angle >= 0.0f && desc.Offset >= 0.0f, "[CameraShake] FadeIn, Angle and Offset can't be negative");

        Layer* target = &mLayers[0];
        for(Layer& layer : mLayers)
        {
            if(!layer.Active)
            {
                target = &layer;
                break;
            }
            if(layer.Energy < target->Energy)
                target = &layer;
        }

        if(!target->Active)
            mActiveCount++;

        SG_ASSERT(mActiveCount <= MAX_LAYERS, "[CameraShake] Active count out of sync with the layers");

        *target = Layer {};
        target->Desc = desc;
        target->Energy = desc.Strength; // Its peak: another Add in the same frame must not replace it before it ever showed
        target->Seed = mNextSeed++;     // Every shake gets its own noise, two equal calls don't move in lockstep
        target->Active = true;
    }

    void CameraShake::Stop(float fadeOut)
    {
        if(fadeOut <= 0.0f)
        {
            mLayers = {};
            mActiveCount = 0;
            mMatrix = glm::mat4(1.0f);
            return;
        }

        for(Layer& layer : mLayers)
        {
            if(!layer.Active)
                continue;

            if(!IsStopping(layer.StopDuration))
            {
                layer.StopDuration = fadeOut;
                layer.StopRemaining = fadeOut;
            }
            else if(fadeOut < layer.StopRemaining)
            {
                // Already fading: a shorter fade continues from the current level (same ratio) instead of jumping to full
                const float ratio = layer.StopRemaining / layer.StopDuration;
                layer.StopRemaining = fadeOut;
                layer.StopDuration = fadeOut / ratio;
            }
        }
    }

    float CameraShake::EvaluateEnvelope(const Layer& layer)
    {
        const CameraShakeDesc& desc = layer.Desc;

        float envelope = 1.0f;
        if(layer.Time < desc.FadeIn)
            envelope = layer.Time / desc.FadeIn;
        else if(!desc.Loop)
        {
            // Squared falloff: a fast attack and a soft tail read as an impact rather than a vibration
            const float decay = 1.0f - (layer.Time - desc.FadeIn) / desc.Duration;
            if(decay <= 0.0f)
                return 0.0f;
            envelope = decay * decay;
        }

        if(IsStopping(layer.StopDuration))
        {
            if(layer.StopRemaining <= 0.0f)
                return 0.0f;
            envelope *= layer.StopRemaining / layer.StopDuration;
        }
        return envelope;
    }

    void CameraShake::Update(float deltaTime, const RuntimeCamera& camera)
    {
        SG_ASSERT(deltaTime >= 0.0f, "[CameraShake] Negative delta time");
        if(mActiveCount == 0)
            return;

        glm::vec3 angles(0.0f); // Pitch, yaw, roll in degrees
        glm::vec2 offset(0.0f);
        Uint activeCount = 0;

        for(Layer& layer : mLayers)
        {
            if(!layer.Active)
                continue;

            const CameraShakeDesc& desc = layer.Desc;
            layer.Time += deltaTime;
            layer.Phase = std::fmod(layer.Phase + deltaTime * desc.Frequency, static_cast<float>(NOISE_PERIOD));
            if(IsStopping(layer.StopDuration))
                layer.StopRemaining -= deltaTime;

            const bool finished = (!desc.Loop && layer.Time >= desc.FadeIn + desc.Duration) || (IsStopping(layer.StopDuration) && layer.StopRemaining <= 0.0f);
            if(finished)
            {
                layer.Active = false;
                layer.Energy = 0.0f;
                continue;
            }

            const float amount = EvaluateEnvelope(layer) * desc.Strength;
            layer.Energy = amount;

            const Uint seed = layer.Seed * CHANNELS;
            const float angle = amount * desc.Angle;
            const float translation = amount * desc.Offset;
            angles.y += ValueNoise(layer.Phase, seed) * angle;
            angles.x += ValueNoise(layer.Phase, seed + 1) * angle;
            angles.z += ValueNoise(layer.Phase, seed + 2) * angle * ROLL_SHARE;
            offset.x += ValueNoise(layer.Phase, seed + 3) * translation;
            offset.y += ValueNoise(layer.Phase, seed + 4) * translation;
            activeCount++;
        }

        mActiveCount = activeCount;
        if(activeCount == 0)
        {
            mMatrix = glm::mat4(1.0f);
            return;
        }

        if(camera.GetProjectionType() == RuntimeCamera::ProjectionType::Orthographic)
        {
            angles.x = 0.0f;
            angles.y = 0.0f;
            offset *= camera.GetOrthographicSize();
        }

        mMatrix = glm::translate(glm::mat4(1.0f), glm::vec3(offset, 0.0f)) * glm::mat4_cast(glm::quat(glm::radians(angles)));
    }

} // namespace Surge
