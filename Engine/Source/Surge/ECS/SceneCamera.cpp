// Copyright (c) - SurgeTechnologies - All rights reserved
// Scene -> cameras: the view a frame renders (primary camera + blend + shake), camera switches, and the camera tool components advanced once a
// frame in running scenes (zones, follow rigs, dolly tracks). Their state lives in the components (CameraComponent::Shake/Blend, each tool's
// Runtime); these are component loops over the few cameras a scene has
#include "Surge/ECS/Scene.hpp"
#include "Surge/ECS/Components/Components.hpp"
#include "Surge/Graphics/Camera/CameraFraming.hpp"
#include "Surge/Graphics/Camera/CameraSpline.hpp"
#include "Surge/Physics/Physics.hpp"
#include "Surge/Core/Profiler.hpp"
#include <algorithm>
#include <cmath>

namespace Surge
{
    namespace
    {
        const glm::vec3 WORLD_UP = { 0.0f, 1.0f, 0.0f };
        const glm::vec3 WORLD_RIGHT = { 1.0f, 0.0f, 0.0f };
        constexpr float FOLLOW_RETURN_TIME = 0.35f; // Seconds a rig takes to ease back out once an obstacle is gone

        glm::vec2 NearFarOf(const RuntimeCamera& camera)
        {
            if(camera.GetProjectionType() == RuntimeCamera::ProjectionType::Orthographic)
                return { camera.GetOrthographicNearClip(), camera.GetOrthographicFarClip() };
            return { camera.GetPerspectiveNearClip(), camera.GetPerspectiveFarClip() };
        }

        CameraLookMode ToLookMode(int value)
        {
            return value >= 0 && value < static_cast<int>(CameraLookMode::COUNT) ? static_cast<CameraLookMode>(value) : CameraLookMode::PATH;
        }
    } // namespace

    //////////////////////////////////////////////////////////////////////////
    // The rendered camera
    //////////////////////////////////////////////////////////////////////////

    Entity Scene::GetPrimaryCameraEntity()
    {
        auto view = mRegistry.view<TransformComponent, CameraComponent>();
        const entt::entity entity = FindSceneWide(view, [&view](entt::entity e) {
            const CameraComponent& camera = view.get<CameraComponent>(e);
            return camera.Primary && camera.Active;
        });
        return entity != entt::null ? Entity(entity, this) : Entity {};
    }

    Pair<RuntimeCamera*, glm::mat4> Scene::GetMainCameraObj()
    {
        const Entity entity = GetPrimaryCameraEntity();
        if(!entity)
            return { nullptr, glm::mat4(1.0f) };

        const auto& [transform, camera] = mRegistry.get<TransformComponent, CameraComponent>(entity.Raw());
        return { &camera.Camera, transform.GetTransform() };
    }

    bool Scene::GetRenderCamera(SceneRenderCamera& out, const glm::vec2* viewportSize)
    {
        const Entity entity = GetPrimaryCameraEntity();
        if(!entity)
            return false;

        const CameraComponent& camera = mRegistry.get<CameraComponent>(entity.Raw());
        RuntimeCamera lens = camera.Camera;
        if(viewportSize && !camera.FixedAspectRatio && viewportSize->x > 0.0f && viewportSize->y > 0.0f)
            lens.SetViewportSize(viewportSize->x, viewportSize->y);

        // Fresh world matrix (Lua asks between UpdateTransforms passes, the camera may be a child)
        const glm::mat4 world = GetWorldMatrix(entity.Raw());
        glm::mat4 viewWorld = world;
        out.Pose = CameraMath::MakePose(world, lens);
        if(camera.Blend.IsActive())
        {
            out.Pose = camera.Blend.Apply(out.Pose);
            CameraMath::ApplyPerspectiveFOVAndOrthoSize(lens, out.Pose);
            viewWorld = out.Pose.ToMatrix();
        }

        const glm::mat4 steadyView = glm::inverse(viewWorld);
        out.CameraEntity = entity.Raw();
        // The shake sits on the camera's own axes: applied before the world placement (see CameraShake)
        out.View = camera.Shake.IsShaking() ? glm::inverse(viewWorld * camera.Shake.GetMatrix()) : steadyView;
        out.Projection = lens.GetProjectionMatrix();
        out.NearFar = NearFarOf(lens);

        out.FirstPerson.Enabled = lens.GetProjectionType() == RuntimeCamera::ProjectionType::Perspective;
        if(out.FirstPerson.Enabled)
        {
            lens.SetPerspective(glm::radians(glm::clamp(camera.FirstPersonFOV, 1.0f, 170.0f)), glm::min(out.NearFar.x, FirstPersonCamera::NEAR_CLIP), out.NearFar.y);
            out.FirstPerson.View = steadyView;
            out.FirstPerson.Projection = lens.GetProjectionMatrix();
        }
        return true;
    }

    void Scene::SetPrimaryCamera(Entity camera, float blendSeconds, CameraEasing easing, const CameraPose* from)
    {
        SG_ASSERT(camera && camera.GetScene() == this && camera.HasComponent<CameraComponent>(), "[Scene] SetPrimaryCamera needs a camera entity of this scene");

        // The pose on screen now, before the primary changes
        CameraPose fromPose;
        bool blend = false;
        if(blendSeconds > 0.0f)
        {
            SceneRenderCamera current;
            if(from)
            {
                fromPose = *from;
                blend = true;
            }
            else if(GetRenderCamera(current))
            {
                fromPose = current.Pose;
                blend = true;
            }
        }

        // One primary at a time: a scene with two would show whichever FindSceneWide meets first
        for(auto&& [entity, component] : mRegistry.view<CameraComponent>().each())
        {
            if(entity == camera.Raw())
                continue;
            component.Primary = false;
            component.Blend.Cancel();
        }

        CameraComponent& target = camera.GetComponent<CameraComponent>();
        target.Primary = true;
        target.Active = true;
        if(blend)
            target.Blend.Start(fromPose, blendSeconds, easing);
        else
            target.Blend.Cancel();
    }

    bool Scene::FrameDialogue(Entity camera, Entity speaker, Entity listener, const DialogueFramingDesc& desc, float fieldOfView, float blendSeconds, CameraEasing easing)
    {
        if(!camera || !camera.HasComponent<CameraComponent>() || !speaker || !listener || speaker == listener)
            return false;
        SG_ASSERT(camera.GetScene() == this && speaker.GetScene() == this && listener.GetScene() == this, "[Scene] FrameDialogue: entities of another scene");

        // Taken before the camera moves: it may be the one on screen
        SceneRenderCamera current;
        const bool blend = blendSeconds > 0.0f && GetRenderCamera(current);

        // 180 degree rule: the side of the line comes from the pair in a fixed (UUID) order, so the reverse shot stays on the same side
        const glm::vec3 speakerFeet = GetWorldPosition(speaker.Raw());
        const glm::vec3 listenerFeet = GetWorldPosition(listener.Raw());
        const bool speakerFirst = speaker.GetComponent<IDComponent>().ID.Get() < listener.GetComponent<IDComponent>().ID.Get();
        const glm::vec3 lineSide = CameraFraming::GetLineSide(speakerFirst ? speakerFeet : listenerFeet, speakerFirst ? listenerFeet : speakerFeet, desc.Side);

        glm::vec3 position;
        glm::quat rotation;
        CameraFraming::FrameDialogue(speakerFeet, listenerFeet, lineSide, desc, position, rotation);
        SetTransformFromWorld(camera.Raw(), position, &rotation);

        if(fieldOfView > 0.0f)
            camera.GetComponent<CameraComponent>().Camera.SetPerspectiveVerticalFOV(glm::clamp(fieldOfView, 1.0f, 170.0f));
        SetPrimaryCamera(camera, blend ? blendSeconds : 0.0f, easing, blend ? &current.Pose : nullptr);
        return true;
    }

    bool Scene::BuildCameraPath(entt::entity pathEntity, CameraSpline& out) const
    {
        out.Clear();
        const CameraPathComponent* path = mRegistry.try_get<CameraPathComponent>(pathEntity);
        if(!path)
            return false;

        // Children in hierarchy order are the control points
        Uint child = mRegistry.get<RelationshipComponent>(pathEntity).FirstChild;
        while(child != RELATIONSHIP_NULL)
        {
            const entt::entity point = static_cast<entt::entity>(child);
            const glm::mat4 world = GetWorldMatrix(point);
            out.AddPoint(glm::vec3(world[3]), CameraMath::ExtractRotation(world));
            child = mRegistry.get<RelationshipComponent>(point).NextSibling;
        }
        out.Build(path->Closed);
        return out.IsValid();
    }

    //////////////////////////////////////////////////////////////////////////
    // Camera tools (running scenes)
    //////////////////////////////////////////////////////////////////////////

    void Scene::UpdateCameras(float deltaTime)
    {
        SURGE_PROFILE_FUNC("Scene::UpdateCameras");
        SG_ASSERT(mIsRunning, "[Scene] Camera tools only run in a running scene");

        // Zones first: a switch this frame blends from last frame's pose. Dollies after rigs: a playing dolly overrides a rig on its camera
        UpdateCameraZones();
        UpdateFollowRigs(deltaTime);
        UpdateDollies(deltaTime);

        // A scene has a few cameras: an idle one costs two branches
        for(auto&& [entity, camera] : mRegistry.view<CameraComponent>().each())
        {
            camera.Blend.Update(deltaTime);
            if(camera.Shake.IsShaking())
                camera.Shake.Update(deltaTime, camera.Camera);
        }
    }

    void Scene::UpdateCameraZones()
    {
        auto view = mRegistry.view<CameraZoneComponent>();
        if(view.empty())
            return;

        // Without an Activator a zone watches the first character
        auto characters = mRegistry.view<CharacterControllerComponent>();
        const entt::entity defaultActivator = characters.empty() ? entt::null : *characters.begin();

        entt::entity best = entt::null;
        entt::entity current = entt::null;
        for(const entt::entity entity : view)
        {
            CameraZoneComponent& zone = view.get<CameraZoneComponent>(entity);
            if(zone.Runtime.Current)
                current = entity;
            zone.Runtime.Inside = false;
            if(!zone.Active)
                continue;

            const Entity custom = zone.Activator.IsValid() ? FindEntityByUUID(zone.Activator) : Entity();
            const entt::entity activator = custom ? custom.Raw() : defaultActivator;
            if(activator == entt::null)
                continue;

            // The activator's origin in the zone's local space, against the box (the entity's scale scales it)
            const glm::vec3 local = glm::vec3(glm::inverse(GetWorldMatrix(entity)) * glm::vec4(GetWorldPosition(activator), 1.0f));
            const glm::vec3 half = glm::abs(zone.Size) * 0.5f;
            zone.Runtime.Inside = glm::all(glm::lessThanEqual(glm::abs(local), half));
            if(zone.Runtime.Inside && (best == entt::null || zone.Priority > view.get<CameraZoneComponent>(best).Priority))
                best = entity;
        }

        if(best == current)
            return;

        // The camera to come back to is the one on screen before the first zone took over, handed from zone to zone
        UUID returnCamera = UUID(UUID::INVALID);
        if(current != entt::null)
        {
            CameraZoneComponent& leaving = view.get<CameraZoneComponent>(current);
            returnCamera = leaving.Runtime.ReturnCamera;
            leaving.Runtime.Current = false;
        }
        else if(const Entity primary = GetPrimaryCameraEntity())
            returnCamera = primary.GetComponent<IDComponent>().ID;

        if(best != entt::null)
        {
            CameraZoneComponent& entering = view.get<CameraZoneComponent>(best);
            entering.Runtime.Current = true;
            entering.Runtime.ReturnCamera = returnCamera;
            const Entity camera = entering.Camera.IsValid() ? FindEntityByUUID(entering.Camera) : Entity();
            if(camera && camera.HasComponent<CameraComponent>())
                SetPrimaryCamera(camera, entering.BlendTime, CameraMath::ToEasing(entering.Easing));
            return;
        }

        // Left every zone: back to the camera from before, with the leaving zone's blend
        const CameraZoneComponent& leaving = view.get<CameraZoneComponent>(current);
        const Entity camera = returnCamera.IsValid() ? FindEntityByUUID(returnCamera) : Entity();
        if(camera && camera.HasComponent<CameraComponent>())
            SetPrimaryCamera(camera, leaving.BlendTime, CameraMath::ToEasing(leaving.Easing));
    }

    void Scene::UpdateFollowRigs(float deltaTime)
    {
        auto view = mRegistry.view<CameraFollowComponent>();
        for(const entt::entity entity : view)
        {
            CameraFollowComponent& rig = view.get<CameraFollowComponent>(entity);
            if(!rig.Active || !rig.Target.IsValid())
                continue;
            const Entity target = FindEntityByUUID(rig.Target);
            if(!target || target.Raw() == entity)
                continue;

            CameraFollowRuntime& runtime = rig.Runtime;
            const glm::mat4 targetWorld = GetWorldMatrix(target.Raw());
            const glm::vec3 pivotGoal = glm::vec3(targetWorld[3]) + rig.PivotOffset;
            rig.Pitch = glm::clamp(rig.Pitch, std::min(rig.MinPitch, rig.MaxPitch), std::max(rig.MinPitch, rig.MaxPitch));

            // Yaw: the script's value, or relative to the target's heading (its -Z, the engine's forward) to swing in behind it
            float yawGoal = rig.Yaw;
            if(rig.FollowTargetYaw)
            {
                const glm::vec3 forward = -glm::vec3(targetWorld[2]);
                if(forward.x * forward.x + forward.z * forward.z > 1e-6f)
                    yawGoal += glm::degrees(std::atan2(-forward.x, -forward.z));
                else
                    yawGoal = runtime.Yaw; // Looking straight up/down: no heading, hold
            }

            if(!runtime.Initialized)
            {
                runtime.Pivot = pivotGoal;
                runtime.PivotVelocity = glm::vec3(0.0f);
                runtime.Yaw = yawGoal;
                runtime.YawVelocity = 0.0f;
                runtime.DistanceFraction = 1.0f;
                runtime.DistanceVelocity = 0.0f;
                runtime.Initialized = true;
            }
            else
            {
                runtime.Pivot = CameraMath::SmoothDamp(runtime.Pivot, pivotGoal, runtime.PivotVelocity, rig.PositionSmoothTime, deltaTime);
                runtime.Yaw = rig.FollowTargetYaw ? CameraMath::SmoothDampAngle(runtime.Yaw, yawGoal, runtime.YawVelocity, rig.RotationSmoothTime, deltaTime) : yawGoal;
            }

            // Orbit: yaw around world up, then pitch (positive looks down). The camera looks down -Z, so +Z of its rotation points back
            // from the pivot; the framing shifts the orbit sideways/up in camera space, the view stays parallel (over the shoulder)
            const glm::quat rotation = glm::angleAxis(glm::radians(runtime.Yaw), WORLD_UP) * glm::angleAxis(glm::radians(-rig.Pitch), WORLD_RIGHT);
            const glm::vec3 offset = rotation * glm::vec3(rig.FramingOffset.x, rig.FramingOffset.y, std::max(rig.Distance, 0.0f) + rig.FramingOffset.z);
            const float length = glm::length(offset);

            float allowed = 1.0f;
            if(rig.AvoidObstacles && mPhysicsRunning && length > 1e-3f)
            {
                QueryFilter filter;
                filter.LayerMask = static_cast<Uint>(rig.CollisionLayers);
                filter.IncludeSensors = false; // Trigger volumes never push the camera
                if(const RigidbodyComponent* body = mRegistry.try_get<RigidbodyComponent>(target.Raw()))
                    filter.Ignore = body->RuntimeBodyID;
                else if(const CharacterControllerComponent* character = mRegistry.try_get<CharacterControllerComponent>(target.Raw()))
                    filter.Ignore = mContext.Physics_->GetCharacterInnerBody(character->Runtime);

                const ColliderShapeDesc sphere = { ColliderShapeType::SPHERE, glm::vec3(std::max(rig.CollisionRadius, 0.01f)), glm::vec3(0.0f), glm::vec3(0.0f), nullptr };
                RaycastHit hit;
                if(mContext.Physics_->ShapeCast(sphere, runtime.Pivot, glm::quat(1.0f, 0.0f, 0.0f, 0.0f), offset / length, length, hit, filter))
                    allowed = glm::clamp(hit.Distance / length, std::min(rig.MinDistance / length, 1.0f), 1.0f);
            }

            // Pulled in at once (never through the wall), eased back out once the way is clear
            if(allowed < runtime.DistanceFraction)
            {
                runtime.DistanceFraction = allowed;
                runtime.DistanceVelocity = 0.0f;
            }
            else
                runtime.DistanceFraction = CameraMath::SmoothDamp(runtime.DistanceFraction, allowed, runtime.DistanceVelocity, FOLLOW_RETURN_TIME, deltaTime);

            SetTransformFromWorld(entity, runtime.Pivot + offset * runtime.DistanceFraction, &rotation);
        }
    }

    void Scene::UpdateDollies(float deltaTime)
    {
        auto view = mRegistry.view<CameraDollyComponent>();
        for(const entt::entity entity : view)
        {
            CameraDollyComponent& dolly = view.get<CameraDollyComponent>(entity);
            CameraDollyRuntime& runtime = dolly.Runtime;
            if(!runtime.Started)
            {
                runtime.Started = true;
                if(dolly.PlayOnStart && dolly.Active)
                {
                    runtime.Playing = true;
                    runtime.Time = 0.0f;
                }
            }
            if(!dolly.Active || (!runtime.Playing && !runtime.EvaluatePending))
                continue;

            const float duration = std::max(dolly.Duration, 0.01f);
            if(runtime.Playing)
            {
                runtime.Time += deltaTime;
                if(runtime.Time >= duration)
                {
                    if(dolly.Loop)
                        runtime.Time = std::fmod(runtime.Time, duration);
                    else
                    {
                        runtime.Time = duration; // Holds the last frame, IsPlaying() turns false
                        runtime.Playing = false;
                    }
                }
            }
            runtime.EvaluatePending = false;

            // Rebuilt every evaluated frame: the points are entities, a script or an animation may move them
            const Entity path = dolly.Path.IsValid() ? FindEntityByUUID(dolly.Path) : Entity();
            const CameraPathComponent* pathComponent = path ? mRegistry.try_get<CameraPathComponent>(path.Raw()) : nullptr;
            if(!pathComponent || !pathComponent->Active || !BuildCameraPath(path.Raw(), runtime.Spline))
                continue;

            const float progress = CameraMath::ApplyEasing(CameraMath::ToEasing(dolly.Easing), runtime.Time / duration);
            glm::vec3 position;
            glm::quat rotation;
            runtime.Spline.Sample(progress, position, rotation);
            switch(ToLookMode(dolly.LookMode))
            {
                case CameraLookMode::PATH:
                    break;
                case CameraLookMode::TARGET:
                {
                    const Entity lookAt = dolly.LookAt.IsValid() ? FindEntityByUUID(dolly.LookAt) : Entity();
                    if(lookAt)
                        rotation = CameraMath::LookRotation(GetWorldPosition(lookAt.Raw()) + dolly.LookAtOffset - position);
                    break;
                }
                case CameraLookMode::ALONG_PATH:
                {
                    // Down the curve: the direction between two samples around this point
                    constexpr float STEP = 0.005f;
                    const glm::vec3 ahead = runtime.Spline.SamplePosition(std::min(progress + STEP, 1.0f));
                    const glm::vec3 behind = runtime.Spline.SamplePosition(std::max(progress - STEP, 0.0f));
                    rotation = CameraMath::LookRotation(ahead - behind);
                    break;
                }
                case CameraLookMode::COUNT:
                    SG_ASSERT_INTERNAL("[Scene] ToLookMode never returns COUNT");
                    break;
            }
            SetTransformFromWorld(entity, position, &rotation);
        }
    }

} // namespace Surge
