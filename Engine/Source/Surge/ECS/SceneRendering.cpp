// Copyright (c) - SurgeTechnologies - All rights reserved
// Scene -> Renderer: particles, animation and every frame's submissions (settings, sprites, text, lights, environment, meshes). The Renderer
// stays ECS-agnostic, this file turns components into its submit calls. The components' Refs keep their assets alive for the frame, so the
// loops cast the raw pointers instead of building a Ref per object (two atomic ops each)
#include "Surge/ECS/Scene.hpp"
#include "Surge/ECS/Components/Components.hpp"
#include "Surge/Core/Profiler.hpp"
#include "Surge/Graphics/Renderer/Renderer.hpp"
#include "Surge/Graphics/HighLevel/Mesh.hpp"
#include "Surge/Graphics/HighLevel/Texture2D.hpp"
#include "Surge/Graphics/HighLevel/Font.hpp"
#include "Surge/Graphics/Lighting/LightingData.hpp"
#include <utility>

namespace Surge
{
    namespace
    {
        // (Rid) Desktop TAA only: where a mesh was drawn last frame. Added the first frame the Renderer wants motion vectors, never saved
        // or copied (not in SERIALIZABLE_COMPONENTS), so mobile scenes never get one
        struct MotionHistoryComponent
        {
            glm::mat4 PreviousTransform;
            Uint Frame; // Scene::mRenderFrame it was drawn at: a gap means PreviousTransform is older than last frame
        };

        // First active one wins (the loaded scene's before a carried one)
        void SubmitRenderSettings(Scene& scene, Renderer& renderer)
        {
            const RenderProfile profile = renderer.GetRenderProfile();
            auto view = scene.GetRegistry().view<RendererSettingsComponent>();
            const entt::entity entity = scene.FindSceneWide(view, [&view](entt::entity e) { return view.get<RendererSettingsComponent>(e).Active; });
            renderer.SubmitRenderSettings(entity != entt::null ? view.get<RendererSettingsComponent>(entity).GetProfileSettings(profile) : RenderSettings::GetDefault(profile));
        }

        void SubmitSprites(entt::registry& registry, Renderer& renderer)
        {
            for(const auto& [entity, sprite, transform] : registry.view<SpriteRendererComponent, TransformComponent>().each())
            {
                if(!sprite.Active)
                    continue;

                const ImageHandle textureHandle = sprite.TextureAsset ? static_cast<const Texture2D*>(sprite.TextureAsset.Raw())->GetRHIImage() : ImageHandle::Invalid();
                renderer.SubmitQuad(transform.GetTransform(), sprite.Color, sprite.Billboard, textureHandle);
            }
        }

        void SubmitText(entt::registry& registry, Renderer& renderer)
        {
            for(const auto& [entity, text, transform] : registry.view<TextComponent, TransformComponent>().each())
            {
                if(!text.Active || !text.FontAsset)
                    continue;

                const Font* font = static_cast<const Font*>(text.FontAsset.Raw());
                renderer.SubmitText(transform.GetTransform(), text.Text, text.Color, text.MaxWidth, text.LetterSpacing, text.LineSpacing, text.Alignment,
                                    text.VerticalAlignment, text.Italic, text.Underline, text.ShadowEnabled, text.ShadowOffset, text.ShadowColor, font,
                                    text.Billboard);
            }
        }

        // Only the first active environment is submitted (the loaded scene's before a carried one), FollowSun lights take its sun
        const EnvironmentComponent* FindActiveEnvironment(Scene& scene)
        {
            auto view = scene.GetRegistry().view<EnvironmentComponent>();
            const entt::entity entity = scene.FindSceneWide(view, [&view](entt::entity e) { return view.get<EnvironmentComponent>(e).Active; });
            return entity != entt::null ? &view.get<EnvironmentComponent>(entity) : nullptr;
        }

        void SubmitLights(entt::registry& registry, Renderer& renderer, const EnvironmentComponent* activeEnv)
        {
            for(const auto& [entity, light, transform] : registry.view<LightComponent, TransformComponent>().each())
            {
                if(!light.Active)
                    continue;

                Light gpuLight {};
                gpuLight.Color = light.Color;
                gpuLight.Intensity = light.Intensity;
                gpuLight.Radius = light.Radius;
                gpuLight.Falloff = light.Falloff;

                const glm::mat4& world = transform.GetTransform();
                if(light.Type == LightType::DIRECTIONAL)
                {
                    // Travel direction (the shader lights along -xyz): away from the sun, without an environment the entity's rotation
                    const glm::vec3 dirLightDir = light.FollowSun && activeEnv ? -activeEnv->GetSunDirection() : glm::vec3(world[2]);
                    gpuLight.PositionType = glm::vec4(dirLightDir, 0.0f); // w = 0.0f for dir light
                }
                else
                {
                    gpuLight.PositionType = glm::vec4(glm::vec3(world[3]), static_cast<float>(light.Type));
                    if(light.Type == LightType::SPOT)
                    {
                        // (Rid) Same axis as a directional light (+Z), so turning one into a spot keeps where it points
                        const glm::vec2 cone = ComputeSpotCone(light.InnerAngle, light.OuterAngle);
                        gpuLight.DirectionScale = glm::vec4(glm::normalize(glm::vec3(world[2])), cone.x);
                        gpuLight.ConeOffset = cone.y;
                    }
                }

                renderer.SubmitLight(gpuLight, static_cast<Uint>(entity), light.CastShadows && light.Type != LightType::DIRECTIONAL, light.ShadowBias);
            }
        }

        void SubmitEnvironment(Renderer& renderer, const EnvironmentComponent& env)
        {
            Environnment e {};
            e.Elevation = env.Elevation;
            e.Azimuth = env.Azimuth;
            e.Turbidity = env.Turbidity;
            e.Exposure = env.Exposure;
            e.SunIntensity = env.SunIntensity;
            e.EnableSunDisk = env.EnableSunDisk;
            e.AmbientFromSky = env.AmbientFromSky;
            e.SkyLightIntensity = env.SkyLightIntensity;
            e.SkyAmbient = env.SkyAmbient;
            e.HorizonAmbient = env.HorizonAmbient;
            e.GroundAmbient = env.GroundAmbient;
            renderer.SubmitEnvironment(std::move(e));

            // (Rid) The probes ride along with the Environment: the component's Ref keeps them alive for the frame
            if(env.BakedLighting && env.BakedLighting->GetAssetType() == AssetType::LIGHTING_DATA)
                renderer.SubmitBakedLighting(static_cast<const LightingData*>(env.BakedLighting.Raw()));
        }

        void SubmitMeshes(entt::registry& registry, Renderer& renderer, Uint frame)
        {
            const bool motionVectors = renderer.WantsMotionVectors();
            auto meshGroup = registry.group<MeshComponent>(entt::get<TransformComponent>);
            for(const auto& [entity, meshComponent, transformComponent] : meshGroup.each())
            {
                if(!meshComponent.Active || !meshComponent.MeshAsset)
                    continue;

                const Mesh* mesh = static_cast<const Mesh*>(meshComponent.MeshAsset.Raw());

                // Skinned meshes draw the animator's pose, the rest pose without one (SubmitMesh)
                const glm::mat4& transform = transformComponent.GetTransform();
                AnimatorComponent* animator = mesh->IsSkinned() ? registry.try_get<AnimatorComponent>(entity) : nullptr;
                const bool animated = animator && animator->Active && animator->Runtime.HasPose() && animator->Runtime.GetMesh() == mesh;
                if(animated)
                    animator->Runtime.Submit(renderer, transform, meshComponent.DropShadow);
                else
                    renderer.SubmitMesh(transform, mesh, meshComponent.DropShadow);

                if(motionVectors)
                {
                    // Only what moved gets a velocity draw (animated meshes always: their pose moves in place), the rest reprojects with the camera
                    MotionHistoryComponent* history = registry.try_get<MotionHistoryComponent>(entity);
                    if(!history)
                        history = &registry.emplace<MotionHistoryComponent>(entity, transform, frame);
                    else if(history->Frame + 1 != frame)
                        history->PreviousTransform = transform; // Not drawn last frame (inactive, no mesh, TAA off): no velocity from back then
                    if(animated || history->PreviousTransform != transform)
                        renderer.SubmitMotion(history->PreviousTransform);
                    history->PreviousTransform = transform;
                    history->Frame = frame;
                }
            }
        }

    } // namespace

    void Scene::UpdateParticles(float deltaTime, const Frustum* frustum, bool submit)
    {
        SURGE_PROFILE_FUNC("Scene::UpdateParticles");

        Renderer* renderer = mContext.Renderer_;
        FrameBlackboard& blackBoard = renderer->GetRenderGraphBlackBoard();

        ParticleBudget budget;
        budget.MaxParticles = blackBoard.Particles.MaxParticles;
        budget.EmissionScale = glm::clamp(blackBoard.Particles.EmissionQuality, ParticleSettings::MIN_EMISSION_QUALITY, 1.0f);

        ParticleStats stats;
        auto view = mRegistry.view<ParticleSystemComponent, TransformComponent>();
        for(const auto& [entity, particles, transform] : view.each())
        {
            if(!particles.Active)
                continue;

            // AutoPlay effects also play in the Editor's edit scene (a live preview), the copy made for Play mode starts over
            particles.Runtime.Update(particles, transform.GetTransform(), deltaTime, frustum, budget);
            stats.Systems++;
            if(particles.Runtime.IsCulled())
                stats.CulledSystems++;

            if(submit)
                particles.Runtime.Submit(*renderer);

            if(mIsRunning && particles.AutoDestroy && particles.Runtime.IsFinished())
                DestroyEntity(Entity(entity, this)); // Deferred to the frame end
        }

        stats.AliveParticles = budget.Used;
        blackBoard.ParticleStatistics = stats;
    }

    void Scene::UpdateAnimation(float deltaTime, const Frustum* frustum)
    {
        SURGE_PROFILE_FUNC("Scene::UpdateAnimation");

        AnimationStats stats;
        auto view = mRegistry.view<AnimatorComponent, MeshComponent, TransformComponent>();
        for(const auto& [entity, animator, meshComponent, transform] : view.each())
        {
            if(!animator.Active || !meshComponent.Active || !meshComponent.MeshAsset)
                continue;

            animator.Runtime.Update(animator, meshComponent.MeshAsset.As<Mesh>(), transform.GetTransform(), deltaTime, frustum, mIsRunning);
            stats.Animators++;

            if(animator.Runtime.IsCulled())
                stats.Culled++;
        }

        // OverBudget is counted by the Renderer while the meshes submit, later this frame
        mContext.Renderer_->GetRenderGraphBlackBoard().AnimationStatistics = stats;
    }

    void Scene::UpdateCameraShake(float deltaTime)
    {
        SG_ASSERT(mIsRunning, "[Scene] Camera shakes only advance in a running scene");

        for(auto&& [entity, camera] : mRegistry.view<CameraComponent>().each())
        {
            if(camera.Shake.IsShaking())
                camera.Shake.Update(deltaTime, camera.Camera);
        }
    }

    void Scene::UpdateRendering(const glm::mat4& viewMatrix, const glm::mat4& projectionMatrix, const glm::vec2& cameraNearFar, float scaledDeltaTime, bool cull, const std::function<void(Scene&)>* editorDraw)
    {
        SURGE_PROFILE_FUNC("Scene::UpdateRendering");

        Renderer& renderer = *mContext.Renderer_;
        renderer.BeginFrame(viewMatrix, projectionMatrix, cameraNearFar);
        mRenderFrame++;
        SubmitRenderSettings(*this, renderer);

        // After BeginFrame: culled with this frame's camera (transforms are final atp)
        const Frustum* frustum = cull ? &renderer.GetRenderGraphBlackBoard().CameraFrustum : nullptr;
        UpdateParticles(scaledDeltaTime, frustum, true);
        UpdateAnimation(scaledDeltaTime, frustum);

        SubmitSprites(mRegistry, renderer);
        SubmitText(mRegistry, renderer);

        const EnvironmentComponent* activeEnv = FindActiveEnvironment(*this);
        SubmitLights(mRegistry, renderer, activeEnv);
        if(activeEnv)
            SubmitEnvironment(renderer, *activeEnv);

        SubmitMeshes(mRegistry, renderer, mRenderFrame);

        // Editor-only debug geometry (colliders)
        if(editorDraw && *editorDraw)
            (*editorDraw)(*this);

        renderer.EndFrame();
    }

} // namespace Surge
