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
#include "Surge/Graphics/Sky/SkyAtmosphere.hpp"
#include "Surge/Physics/Cloth.hpp"
#include "Surge/Physics/Physics.hpp"
#include <utility>

namespace Surge
{
    namespace
    {
        // Entities the Editor hides (EditorHiddenComponent), null when there are none: always in Play mode and games, one branch per loop
        NODISCARD const entt::sparse_set* FindEditorHidden(entt::registry& registry)
        {
            const entt::sparse_set& hidden = registry.storage<EditorHiddenComponent>();
            return hidden.empty() ? nullptr : &hidden;
        }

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
            const entt::sparse_set* hidden = FindEditorHidden(registry);
            for(const auto& [entity, sprite, transform] : registry.view<SpriteRendererComponent, TransformComponent>().each())
            {
                if(!sprite.Active || (hidden && hidden->contains(entity)))
                    continue;

                const ImageHandle textureHandle = sprite.TextureAsset ? static_cast<const Texture2D*>(sprite.TextureAsset.Raw())->GetRHIImage() : ImageHandle::Invalid();
                renderer.SubmitQuad(transform.GetTransform(), sprite.Color, sprite.Billboard, textureHandle);
            }
        }

        void SubmitText(entt::registry& registry, Renderer& renderer)
        {
            const entt::sparse_set* hidden = FindEditorHidden(registry);
            for(const auto& [entity, text, transform] : registry.view<TextComponent, TransformComponent>().each())
            {
                if(!text.FontAsset)
                    text.FontAsset = renderer.GetEngineFont();

                if(!text.Active || !text.FontAsset || (hidden && hidden->contains(entity)))
                    continue;

                const Font* font = static_cast<const Font*>(text.FontAsset.Raw());
                renderer.SubmitText(transform.GetTransform(), text.Text, text.Color, text.MaxWidth, text.LetterSpacing, text.LineSpacing, text.Alignment,
                                    text.VerticalAlignment, text.Italic, text.Underline, text.ShadowEnabled, text.ShadowOffset, text.ShadowColor, font,
                                    text.Billboard);
            }
        }

        // Only the first active environment is submitted (the loaded scene's before a carried one), FollowSun lights take its sun
        EnvironmentComponent* FindActiveEnvironment(Scene& scene)
        {
            auto view = scene.GetRegistry().view<EnvironmentComponent>();
            const entt::entity entity = scene.FindSceneWide(view, [&view](entt::entity e) { return view.get<EnvironmentComponent>(e).Active; });
            return entity != entt::null ? &view.get<EnvironmentComponent>(entity) : nullptr;
        }

        void SubmitLights(entt::registry& registry, Renderer& renderer, const EnvironmentComponent* activeEnv)
        {
            // Where FollowSun lights shine from, and through how much air
            const Sky::KeyLight keyLight = activeEnv ? Sky::GetKeyLight(activeEnv->ToEnvironment()) : Sky::KeyLight {};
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
                    const bool followSun = light.FollowSun && activeEnv;
                    gpuLight.PositionType = glm::vec4(followSun ? -keyLight.Direction : glm::vec3(world[2]), 0.0f); // w = 0.0f for dir light
                    if(followSun)
                    {
                        // Sun and moon both down: no light to shade, no shadow cascades to render
                        if(glm::all(glm::lessThan(keyLight.Color, glm::vec3(0.0005f))))
                            continue;
                        gpuLight.Color *= keyLight.Color;
                    }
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

                renderer.SubmitLight(gpuLight, static_cast<Uint>(entity), light.CastShadows && light.Type != LightType::DIRECTIONAL, light.ShadowBias, light.AffectsGI);
            }
        }

        void SubmitEnvironment(Renderer& renderer, const EnvironmentComponent& env)
        {
            renderer.SubmitEnvironment(env.ToEnvironment());
        }

        // The first active one (the loaded scene's before a carried one): the box the GI probes fill, axis aligned at the entity's world position
        void SubmitGIVolume(Scene& scene, Renderer& renderer)
        {
            auto view = scene.GetRegistry().view<GIVolumeComponent, TransformComponent>();
            const entt::entity entity = scene.FindSceneWide(view, [&view](entt::entity e) { return view.get<GIVolumeComponent>(e).Active; });
            if(entity == entt::null)
                return;

            const auto& [volume, transform] = view.get<GIVolumeComponent, TransformComponent>(entity);
            renderer.SubmitGIVolume(glm::vec3(transform.GetTransform()[3]), volume.Size, volume.Intensity);
        }

        void SubmitMeshes(entt::registry& registry, Renderer& renderer, bool hasCloth)
        {
            const entt::sparse_set* hidden = FindEditorHidden(registry);
            auto meshGroup = registry.group<MeshComponent>(entt::get<TransformComponent>);
            for(const auto& [entity, meshComponent, transformComponent] : meshGroup.each())
            {
                if(!meshComponent.Active || !meshComponent.MeshAsset || (hidden && hidden->contains(entity)))
                    continue;

                const Mesh* mesh = static_cast<const Mesh*>(meshComponent.MeshAsset.Raw());
                const bool dropShadow = meshComponent.DropShadow && !meshComponent.FirstPerson; // Hands without a body would throw it
                MeshSubmitFlags flags = meshComponent.FirstPerson ? MeshSubmitFlags::FIRST_PERSON : MeshSubmitFlags::NONE;
                if(!meshComponent.AffectsGI)
                    flags |= MeshSubmitFlags::SKIP_GI;

                // The simulated part is drawn from its own vertices, the mesh draws what is left
                int clothSlot = NO_MATERIAL_SLOT;
                const ClothComponent* cloth = hasCloth ? registry.try_get<ClothComponent>(entity) : nullptr;
                if(cloth && cloth->Runtime.IsValid())
                {
                    const ClothInstance& instance = *cloth->Runtime.Instance;
                    clothSlot = instance.Shape->Desc.MaterialSlot;
                    if(instance.Drawn)
                        renderer.SubmitCloth(mesh, clothSlot, instance.Vertices, instance.Bounds, instance.Version, dropShadow, flags);
                    if(clothSlot == NO_MATERIAL_SLOT)
                        continue; // All of it
                }

                // Skinned meshes draw the animator's pose, the rest pose without one (SubmitMesh)
                const glm::mat4& transform = transformComponent.GetTransform();
                AnimatorComponent* animator = mesh->IsSkinned() ? registry.try_get<AnimatorComponent>(entity) : nullptr;
                if(animator && animator->Active && animator->Runtime.HasPose() && animator->Runtime.GetMesh() == mesh)
                    animator->Runtime.Submit(renderer, transform, dropShadow, flags, clothSlot);
                else
                    renderer.SubmitMeshWithoutSlot(transform, mesh, dropShadow, clothSlot, flags);
            }
        }

    } // namespace

    void Scene::UpdateParticles(float deltaTime, const Frustum* frustum, bool submit)
    {
        SURGE_PROFILE_FUNC("Scene::UpdateParticles");

        Renderer* renderer = mContext.Renderer_;
        FrameBlackboard& blackBoard = renderer->GetRenderGraphBlackBoard();

        ParticleBudget budget;
        budget.MaxParticles = blackBoard.Settings.Particles.MaxParticles;
        budget.EmissionScale = glm::clamp(blackBoard.Settings.Particles.EmissionQuality, ParticleSettings::MIN_EMISSION_QUALITY, 1.0f);

        ParticleStats stats;
        const entt::sparse_set* hidden = submit ? FindEditorHidden(mRegistry) : nullptr;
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

            if(submit && !(hidden && hidden->contains(entity)))
                particles.Runtime.Submit(*renderer);

            if(mIsRunning && particles.AutoDestroy && particles.Runtime.IsFinished())
                DestroyEntity(Entity(entity, this)); // Deferred to the frame end
        }

        stats.AliveParticles = budget.Used;
        blackBoard.Stats.Particles = stats;
    }

    void Scene::UpdateAnimation(float deltaTime, const Frustum* frustum)
    {
        SURGE_PROFILE_FUNC("Scene::UpdateAnimation");

        // What hangs from a bone may be in view, or asked where it is, while its character is not
        for(const auto& [entity, attachment, relationship] : mRegistry.view<BoneAttachmentComponent, RelationshipComponent>().each())
        {
            AnimatorComponent* animator = attachment.Active && relationship.Parent != RELATIONSHIP_NULL ? mRegistry.try_get<AnimatorComponent>(static_cast<entt::entity>(relationship.Parent)) : nullptr;
            if(animator)
                animator->Runtime.RequestPose();
        }

        AnimationStats stats;
        auto view = mRegistry.view<AnimatorComponent, MeshComponent, TransformComponent>();
        for(const auto& [entity, animator, meshComponent, transform] : view.each())
        {
            if(!animator.Active || !meshComponent.Active || !meshComponent.MeshAsset)
                continue;

            // First person meshes are drawn through another field of view, the camera's frustum says nothing about them
            animator.Runtime.Update(animator, meshComponent.MeshAsset.As<Mesh>(), transform.GetTransform(), deltaTime, meshComponent.FirstPerson ? nullptr : frustum, mIsRunning);
            stats.Animators++;

            if(animator.Runtime.IsCulled())
                stats.Culled++;

            for(const AnimatorRuntime::FiredEvent& fired : animator.Runtime.GetFiredEvents())
            {
                const AnimationEvent& event = animator.Events[fired.Index];
                mAnimationEvents.emplace_back(entity, event.Name, event.Clip);
            }
        }
        UpdateBoneAttachments();

        // OverBudget is counted by the Renderer while the meshes submit, later this frame
        mContext.Renderer_->GetRenderGraphBlackBoard().Stats.Animation = stats;
    }

    void Scene::UpdateBoneAttachments()
    {
        // Always, not only when dirty: the pose moves the bone without touching any transform. An attachment under another one is visited
        // twice at worst, whichever comes first the last pass has the right matrix
        for(const auto& [entity, attachment, relationship] : mRegistry.view<BoneAttachmentComponent, RelationshipComponent>().each())
        {
            if(relationship.Parent == RELATIONSHIP_NULL)
                continue;

            const entt::entity parent = static_cast<entt::entity>(relationship.Parent);
            const glm::mat4& world = mRegistry.get<TransformComponent>(parent).GetTransform();
            glm::mat4 bone;
            PropagateTransform(entity, GetBoneMatrix(entity, parent, bone) ? world * bone : world, true, true);
        }
    }

    void Scene::UpdateRendering(const SceneRenderCamera& camera, float scaledDeltaTime, bool cull, const std::function<void(Scene&)>* editorDraw, bool animate)
    {
        SURGE_PROFILE_FUNC("Scene::UpdateRendering");

        Renderer& renderer = *mContext.Renderer_;
        renderer.BeginFrame(camera.View, camera.Projection, camera.NearFar, camera.FirstPerson);
        SubmitRenderSettings(*this, renderer);

        // After BeginFrame: culled with this frame's camera (transforms are final atp)
        const Frustum* frustum = cull ? &renderer.GetRenderGraphBlackBoard().Camera.Frustum_ : nullptr;
        if(animate)
            UpdateAnimation(scaledDeltaTime, frustum); // First: effects and cloth may hang from an animated bone
        UpdateParticles(scaledDeltaTime, frustum, true);
        UpdateCloth(scaledDeltaTime, frustum); // Needs this frame's poses

        SubmitSprites(mRegistry, renderer);
        SubmitText(mRegistry, renderer);

        EnvironmentComponent* activeEnv = FindActiveEnvironment(*this);
        if(activeEnv)
            activeEnv->Time += scaledDeltaTime;
        SubmitLights(mRegistry, renderer, activeEnv);
        if(activeEnv)
            SubmitEnvironment(renderer, *activeEnv);

        SubmitMeshes(mRegistry, renderer, mPhysicsRunning && mContext.Physics_->GetClothCount() > 0);
        if constexpr(FULL_PBR_AVAILABLE) // Phones have no real-time GI
            SubmitGIVolume(*this, renderer);

        // Editor-only debug geometry (colliders)
        if(editorDraw && *editorDraw)
            (*editorDraw)(*this);

        renderer.EndFrame();
    }

} // namespace Surge
