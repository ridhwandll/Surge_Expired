// Copyright (c) - SurgeTechnologies - All rights reserved
// Scene <-> AudioEngine: the listener and every AudioSourceComponent's sound in a running scene. The engine only sees handles and
// plain values; its setters ignore unchanged values, so pushing the components every frame costs a compare each
#include "Surge/ECS/Scene.hpp"
#include "Surge/ECS/Components/Components.hpp"
#include "Surge/Audio/AudioEngine.hpp"
#include "Surge/Audio/Audio.hpp"
#include "Surge/Core/Profiler.hpp"
#include "Surge/Graphics/Camera/RuntimeCamera.hpp"
#include <glm/geometric.hpp>
#include <algorithm>

namespace Surge
{
    namespace
    {
        FORCEINLINE AudioSoundDesc MakeSoundDesc(const AudioSourceComponent& source, const glm::vec3& position)
        {
            AudioSoundDesc desc;
            desc.Bus = static_cast<uint16_t>(std::clamp(source.Bus, 0, 0xFFFF));
            desc.Priority = static_cast<uint8_t>(std::clamp(source.Priority, 0, 255));
            desc.Streaming = source.IsStreaming;
            desc.Spatialized = source.IsSpatialized;
            desc.Looping = source.Loop;
            desc.Volume = source.Volume;
            desc.Pitch = source.Pitch;
            desc.Pan = source.Pan;
            desc.MinDistance = source.MinDistance;
            desc.MaxDistance = source.MaxDistance;
            desc.Attenuation = source.Attenuation;
            desc.Position = position;
            return desc;
        }
    } // namespace

    glm::vec3 Scene::GetWorldPosition(entt::entity entity) const
    {
        // Root entities (most sources) read their transform as is
        if(mRegistry.get<RelationshipComponent>(entity).Parent == RELATIONSHIP_NULL)
            return mRegistry.get<TransformComponent>(entity).Position;
        return glm::vec3(GetWorldMatrix(entity)[3]);
    }

    void Scene::UpdateAudio()
    {
        if(!mIsRunning)
            return;
        SURGE_PROFILE_FUNC("Scene::UpdateAudio");
        AudioEngine* audioEngine = mContext.AudioEngine_;
        SG_ASSERT(audioEngine, "[Scene] A running scene needs the AudioEngine in its SceneContext");

        // Listener: the first active AudioListener, else the primary camera (a scene without a listener still hears its sources)
        bool hasListener = false;
        for(auto [entity, transform, listener] : mRegistry.view<TransformComponent, AudioListenerComponent>().each())
        {
            if(!listener.Active)
                continue;
            const glm::mat4 world = GetWorldMatrix(entity);
            audioEngine->SetListener(glm::vec3(world[3]), -glm::normalize(glm::vec3(world[2])), glm::normalize(glm::vec3(world[1])));
            hasListener = true;
            break;
        }
        if(!hasListener)
        {
            const Pair<RuntimeCamera*, glm::mat4> camera = GetMainCameraEntity();
            if(camera.Data1)
                audioEngine->SetListener(glm::vec3(camera.Data2[3]), -glm::normalize(glm::vec3(camera.Data2[2])), glm::normalize(glm::vec3(camera.Data2[1])));
        }

        for(auto [entity, transform, source] : mRegistry.view<TransformComponent, AudioSourceComponent>().each())
        {
            AudioSourceRuntime& runtime = source.Runtime;
            if(!source.Active)
            {
                // Turning Active back on starts it over (PlayOnAwake)
                if(runtime.Enabled)
                {
                    audioEngine->Stop(runtime.Sound);
                    runtime.Enabled = false;
                    runtime.Started = false;
                    runtime.PendingPlay = false;
                }
                continue;
            }

            const Asset* clip = source.AudioClip.Raw();
            if(clip && clip->GetAssetType() != AssetType::AUDIO)
                clip = nullptr;

            // A different clip or build mode (Lua SetAudioClip, the Inspector): rebuild the sound, playing again if it was
            if(runtime.Sound.IsValid() && (runtime.Clip != clip || runtime.Streaming != source.IsStreaming || runtime.Spatialized != source.IsSpatialized))
            {
                const AudioSoundState state = audioEngine->GetState(runtime.Sound);
                if(state == AudioSoundState::PLAYING || state == AudioSoundState::VIRTUAL)
                {
                    runtime.PendingPlay = true;
                    runtime.PendingFade = 0.0f;
                }
                audioEngine->DestroySound(runtime.Sound);
                runtime.Clip = nullptr;
            }

            const bool needsPosition = source.IsSpatialized;
            glm::vec3 position = needsPosition ? GetWorldPosition(entity) : glm::vec3(0.0f);
            if(!runtime.Sound.IsValid())
            {
                // Clip tried and failed (undecodable): wait for another clip instead of retrying every frame
                if(!clip || runtime.Clip == clip)
                    continue;
                runtime.Clip = clip;
                runtime.Streaming = source.IsStreaming;
                runtime.Spatialized = source.IsSpatialized;
                runtime.Sound = audioEngine->CreateSound(source.AudioClip.As<Audio>(), MakeSoundDesc(source, position));
                if(!runtime.Sound.IsValid())
                    continue;
                runtime.AppliedBus = static_cast<uint16_t>(std::clamp(source.Bus, 0, 0xFFFF));
            }

            if(!runtime.Enabled)
            {
                runtime.Enabled = true;
                if(source.PlayOnAwake && !runtime.Started)
                {
                    runtime.PendingPlay = true;
                    runtime.PendingFade = source.FadeInSeconds;
                }
                runtime.Started = true;
            }

            const AudioHandle sound = runtime.Sound;
            audioEngine->SetVolume(sound, source.Volume);
            audioEngine->SetPitch(sound, source.Pitch);
            audioEngine->SetLooping(sound, source.Loop);
            audioEngine->SetPan(sound, source.Pan);
            audioEngine->SetPriority(sound, static_cast<uint8_t>(std::clamp(source.Priority, 0, 255)));
            const uint16_t bus = static_cast<uint16_t>(std::clamp(source.Bus, 0, 0xFFFF));
            if(bus != runtime.AppliedBus)
            {
                audioEngine->SetBus(sound, bus);
                runtime.AppliedBus = bus;
            }
            if(needsPosition)
            {
                runtime.AppliedPosition = position; // AudioSourceC:PlayOneShot plays from here
                audioEngine->SetSpatialRange(sound, source.MinDistance, source.MaxDistance, source.Attenuation);
                audioEngine->SetPosition(sound, position);
            }

            if(runtime.PendingPlay)
            {
                audioEngine->Play(sound, runtime.PendingFade);
                runtime.PendingPlay = false;
                runtime.PendingFade = 0.0f;
            }
        }
    }

    void Scene::ReleaseAudio()
    {
        if(!mContext.AudioEngine_)
            return;
        for(auto [entity, source] : mRegistry.view<AudioSourceComponent>().each())
        {
            mContext.AudioEngine_->DestroySound(source.Runtime.Sound);
            source.Runtime = AudioSourceRuntime(); // Back to "never ran": a restarted scene plays PlayOnAwake again
        }
    }

    void Scene::OnAudioSourceDestroyed(entt::registry& registry, entt::entity entity)
    {
        AudioSourceRuntime& runtime = registry.get<AudioSourceComponent>(entity).Runtime;
        if(runtime.Sound.IsValid())
        {
            SG_ASSERT(mContext.AudioEngine_, "[Scene] A sound exists, so does the AudioEngine");
            mContext.AudioEngine_->DestroySound(runtime.Sound);
        }
    }

} // namespace Surge
