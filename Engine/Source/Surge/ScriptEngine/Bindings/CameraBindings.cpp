// Copyright (c) - SurgeTechnologies - All rights reserved
#include "CameraBindings.hpp"
#include "BindingUtils.hpp"
#include "Surge/Core/Core.hpp"
#include "Surge/Core/SceneManager.hpp"
#include "Surge/ECS/Scene.hpp"
#include "Surge/ECS/Components/Components.hpp"
#include "Surge/ECS/Components/ScriptComponent.hpp"
#include "Surge/Graphics/Camera/CameraFraming.hpp"
#include "Surge/Graphics/Renderer/Renderer.hpp"
#include "Surge/Graphics/UISystem/UIManager.hpp"
#include "Surge/ScriptEngine/Lua.hpp"
#include <algorithm>
#include <cmath>

namespace Surge::ScriptBinding
{
    // The scene scripts run in (the SceneManager's active scene)
    static Scene* RuntimeScene()
    {
        const SceneManager* scenes = Core::GetSceneManager();
        return scenes ? scenes->GetActiveScene() : nullptr;
    }

    static sol::object EntityOrNil(sol::this_state s, Entity entity)
    {
        return entity ? sol::make_object(s, entity) : sol::make_object(s, sol::lua_nil);
    }

    // Entity reference fields are UUIDs: nil <-> invalid
    static sol::object EntityFromUUID(sol::this_state s, UUID id)
    {
        Scene* scene = RuntimeScene();
        return scene && id.IsValid() ? EntityOrNil(s, scene->FindEntityByUUID(id)) : sol::make_object(s, sol::lua_nil);
    }

    static UUID UUIDFromEntity(const sol::object& value, const char* field)
    {
        if(value.is<Entity>())
        {
            Entity entity = value.as<Entity>();
            if(entity)
                return entity.GetComponent<IDComponent>().ID;
        }
        if(value.valid() && value.get_type() != sol::type::lua_nil)
            Log<Severity::Warn>("[Lua] {}: expected an Entity or nil", field);
        return UUID(UUID::INVALID);
    }

#define BIND_ENTITY_PROP(STRUCTT, PROP)                                                                             \
    sol::property([](STRUCTT& c, sol::this_state s) { return EntityFromUUID(s, c.PROP); },                         \
                  [](STRUCTT& c, sol::object value) { c.PROP = UUIDFromEntity(value, #STRUCTT "." #PROP); })

    static CameraEasing EasingOr(const sol::optional<int>& value, CameraEasing fallback)
    {
        return value ? CameraMath::ToEasing(*value) : fallback;
    }

    // A Vec3 or Vec4 color (alpha ignored)
    static glm::vec3 ColorOr(const sol::object& value, const glm::vec3& fallback)
    {
        if(value.is<glm::vec3>())
            return value.as<glm::vec3>();
        if(value.is<glm::vec4>())
            return glm::vec3(value.as<glm::vec4>());
        return fallback;
    }

    // The frame's camera at the UI's resolution: what the player sees, with blend and shake
    static bool GetScreenCamera(SceneRenderCamera& out, glm::vec2& outResolution)
    {
        Scene* scene = RuntimeScene();
        Renderer* renderer = Core::GetRenderer();
        if(!scene || !renderer)
            return false;
        outResolution = renderer->GetUIManager().GetTargetResolution();
        return outResolution.x > 0.0f && outResolution.y > 0.0f && scene->GetRenderCamera(out, &outResolution);
    }

    // World point -> raw window coordinates (the space of Input.GetMousePosition and touches). Behind the camera the point is mirrored back,
    // so it still tells the direction (off-screen markers clamp it to the edge). False without a camera
    static bool WorldToScreen(const glm::vec3& world, glm::vec2& outScreen, bool& outVisible)
    {
        SceneRenderCamera camera;
        glm::vec2 resolution;
        if(!GetScreenCamera(camera, resolution))
            return false;

        const glm::vec4 clip = camera.Projection * camera.View * glm::vec4(world, 1.0f);
        const glm::vec2 ndc = glm::vec2(clip) / std::max(std::abs(clip.w), 1e-6f);
        const float depth = clip.z / (std::abs(clip.w) > 1e-6f ? clip.w : 1e-6f);
        outVisible = clip.w > 0.0f && depth >= 0.0f && depth <= 1.0f && std::abs(ndc.x) <= 1.0f && std::abs(ndc.y) <= 1.0f;

        // Vulkan's flipped projection: NDC y -1 is the top of the screen, like UI pixels
        const glm::vec2 uiPixels = (ndc * 0.5f + 0.5f) * resolution;
        outScreen = Core::GetRenderer()->GetUIManager().UIToScreen(uiPixels);
        return true;
    }

    static void ApplyFramingOptions(const sol::table& options, DialogueFramingDesc& desc)
    {
        const int shot = options.get_or("Shot", static_cast<int>(desc.Shot));
        desc.Shot = shot >= 0 && shot < static_cast<int>(DialogueShot::COUNT) ? static_cast<DialogueShot>(shot) : DialogueShot::OVER_SHOULDER;
        desc.Side = options.get_or("Side", desc.Side) < 0.0f ? -1.0f : 1.0f;
        desc.EyeHeight = options.get_or("EyeHeight", desc.EyeHeight);
        desc.Distance = std::max(options.get_or("Distance", desc.Distance), 0.0f);
        desc.ShoulderOffset = options.get_or("ShoulderOffset", desc.ShoulderOffset);
    }

    static void BindCameraTable(sol::state_view& lua)
    {
        sol::table camera = lua.create_named_table("Camera");

        // Makes 'entity' the game's camera. blendTime > 0 eases from what is on screen now, 0 (default) cuts
        camera["Switch"] = [](Entity entity, sol::optional<float> blendTime, sol::optional<int> easing) {
            if(!entity || !entity.HasComponent<CameraComponent>())
            {
                Log<Severity::Warn>("[Lua] Camera.Switch: the entity has no CameraC");
                return;
            }
            entity.GetScene()->SetPrimaryCamera(entity, std::max(blendTime.value_or(0.0f), 0.0f), EasingOr(easing, CameraEasing::SINE_IN_OUT));
        };
        camera["IsBlending"] = []() {
            Scene* scene = RuntimeScene();
            const Entity primary = scene ? scene->GetPrimaryCameraEntity() : Entity();
            return primary && primary.GetComponent<CameraComponent>().Blend.IsActive();
        };

        // Places 'cameraEntity' for a dialogue shot and switches to it. options: Shot, Side, EyeHeight, Distance, ShoulderOffset,
        // FieldOfView, BlendTime, Easing
        camera["FrameDialogue"] = [](Entity cameraEntity, Entity speaker, Entity listener, sol::optional<sol::table> options) {
            if(!cameraEntity || !speaker || !listener)
            {
                Log<Severity::Warn>("[Lua] Camera.FrameDialogue: camera, speaker and listener must be valid entities");
                return false;
            }
            DialogueFramingDesc desc;
            float fieldOfView = 0.0f;
            float blendTime = 0.0f;
            CameraEasing easing = CameraEasing::SINE_IN_OUT;
            if(options)
            {
                ApplyFramingOptions(*options, desc);
                fieldOfView = options->get_or("FieldOfView", 0.0f);
                blendTime = std::max(options->get_or("BlendTime", 0.0f), 0.0f);
                easing = CameraMath::ToEasing(options->get_or("Easing", static_cast<int>(easing)));
            }
            return cameraEntity.GetScene()->FrameDialogue(cameraEntity, speaker, listener, desc, fieldOfView, blendTime, easing);
        };

        // World point -> raw window coordinates + whether it is on screen (nil without a camera)
        camera["WorldToScreen"] = [](const glm::vec3& world, sol::this_state s) -> std::tuple<sol::object, sol::object> {
            glm::vec2 screen;
            bool visible = false;
            if(!WorldToScreen(world, screen, visible))
                return { sol::make_object(s, sol::lua_nil), sol::make_object(s, false) };
            return { sol::make_object(s, screen), sol::make_object(s, visible) };
        };

        // Raw window coordinates (a touch, the mouse) -> world ray: origin on the near plane and unit direction, for Physics.Raycast
        camera["ScreenToRay"] = [](float x, float y, sol::this_state s) -> std::tuple<sol::object, sol::object> {
            SceneRenderCamera renderCamera;
            glm::vec2 resolution;
            if(!GetScreenCamera(renderCamera, resolution))
                return { sol::make_object(s, sol::lua_nil), sol::make_object(s, sol::lua_nil) };

            const glm::vec2 uiPixels = Core::GetRenderer()->GetUIManager().ScreenToUI(x, y);
            const glm::vec2 ndc = uiPixels / resolution * 2.0f - 1.0f;
            const glm::mat4 inverse = glm::inverse(renderCamera.Projection * renderCamera.View);
            const glm::vec4 nearPoint = inverse * glm::vec4(ndc, 0.0f, 1.0f); // Depth 0..1 (GLM_FORCE_DEPTH_ZERO_TO_ONE)
            const glm::vec4 farPoint = inverse * glm::vec4(ndc, 1.0f, 1.0f);
            const glm::vec3 origin = glm::vec3(nearPoint) / nearPoint.w;
            const glm::vec3 direction = glm::normalize(glm::vec3(farPoint) / farPoint.w - origin);
            return { sol::make_object(s, origin), sol::make_object(s, direction) };
        };
    }

    static void BindScreenTable(sol::state_view& lua)
    {
        sol::table screen = lua.create_named_table("Screen");
        auto effects = []() -> UI::ScreenEffects& { return Core::GetRenderer()->GetUIManager().GetScreenEffects(); };

        screen["FadeOut"] = [effects](sol::optional<float> duration, sol::object color, sol::optional<int> easing) {
            effects().FadeTo(1.0f, duration.value_or(1.0f), ColorOr(color, glm::vec3(0.0f)), EasingOr(easing, CameraEasing::SINE_IN_OUT));
        };
        screen["FadeIn"] = [effects](sol::optional<float> duration, sol::optional<int> easing) {
            effects().FadeTo(0.0f, duration.value_or(1.0f), glm::vec3(0.0f), EasingOr(easing, CameraEasing::SINE_IN_OUT));
        };
        screen["FadeTo"] = [effects](float alpha, sol::optional<float> duration, sol::object color, sol::optional<int> easing) {
            effects().FadeTo(alpha, duration.value_or(1.0f), ColorOr(color, glm::vec3(0.0f)), EasingOr(easing, CameraEasing::SINE_IN_OUT));
        };
        screen["IsFading"] = [effects]() { return effects().IsFading(); };
        screen["GetFadeAlpha"] = [effects]() { return effects().GetFadeAlpha(); };
        screen["SetFadeAboveUI"] = [effects](bool above) { effects().SetFadeAboveUI(above); };
        screen["Letterbox"] = [effects](sol::optional<float> amount, sol::optional<float> duration) {
            effects().SetLetterbox(amount.value_or(0.12f), duration.value_or(0.6f));
        };
        screen["HideLetterbox"] = [effects](sol::optional<float> duration) { effects().SetLetterbox(0.0f, duration.value_or(0.6f)); };
        screen["GetLetterbox"] = [effects]() { return effects().GetLetterbox(); };
    }

    void BindCamera(void* luaState)
    {
        sol::state_view& lua = *static_cast<sol::state_view*>(luaState);

        lua.new_enum("CameraEasing",
                     "LINEAR", CameraEasing::LINEAR,
                     "SINE_IN_OUT", CameraEasing::SINE_IN_OUT,
                     "QUAD_IN_OUT", CameraEasing::QUAD_IN_OUT,
                     "CUBIC_IN_OUT", CameraEasing::CUBIC_IN_OUT,
                     "CUBIC_IN", CameraEasing::CUBIC_IN,
                     "CUBIC_OUT", CameraEasing::CUBIC_OUT,
                     "EXPO_OUT", CameraEasing::EXPO_OUT);
        lua.new_enum("CameraLookMode",
                     "PATH", CameraLookMode::PATH,
                     "TARGET", CameraLookMode::TARGET,
                     "ALONG_PATH", CameraLookMode::ALONG_PATH);
        lua.new_enum("DialogueShot",
                     "OVER_SHOULDER", DialogueShot::OVER_SHOULDER,
                     "CLOSE_UP", DialogueShot::CLOSE_UP,
                     "TWO_SHOT", DialogueShot::TWO_SHOT);

        BindCameraTable(lua);
        BindScreenTable(lua);

        sol::usertype<CameraComponent> cameraType = lua["CameraComponent"];
        cameraType.set_function("IsBlending", [](const CameraComponent& c) { return c.Blend.IsActive(); });

        lua.new_usertype<CameraFollowComponent>("CameraFollowComponent", sol::no_constructor,
                                                "Active", BIND_PROP(CameraFollowComponent, Active),
                                                "Target", BIND_ENTITY_PROP(CameraFollowComponent, Target),
                                                "Distance", BIND_PROP(CameraFollowComponent, Distance),
                                                "Yaw", BIND_PROP(CameraFollowComponent, Yaw),
                                                "Pitch", BIND_PROP(CameraFollowComponent, Pitch),
                                                "MinPitch", BIND_PROP(CameraFollowComponent, MinPitch),
                                                "MaxPitch", BIND_PROP(CameraFollowComponent, MaxPitch),
                                                "PivotOffset", BIND_PROP(CameraFollowComponent, PivotOffset),
                                                "FramingOffset", BIND_PROP(CameraFollowComponent, FramingOffset),
                                                "FollowTargetYaw", BIND_PROP(CameraFollowComponent, FollowTargetYaw),
                                                "PositionSmoothTime", BIND_PROP(CameraFollowComponent, PositionSmoothTime),
                                                "RotationSmoothTime", BIND_PROP(CameraFollowComponent, RotationSmoothTime),
                                                "AvoidObstacles", BIND_PROP(CameraFollowComponent, AvoidObstacles),
                                                "CollisionRadius", BIND_PROP(CameraFollowComponent, CollisionRadius),
                                                "CollisionLayers", BIND_PROP(CameraFollowComponent, CollisionLayers),
                                                "MinDistance", BIND_PROP(CameraFollowComponent, MinDistance),
                                                // Orbit input: adds degrees (yaw around up, pitch clamped to MinPitch..MaxPitch)
                                                "Orbit", [](CameraFollowComponent& c, float yawDegrees, float pitchDegrees) {
                                                    c.Yaw = std::remainder(c.Yaw + yawDegrees, 360.0f);
                                                    c.Pitch = glm::clamp(c.Pitch + pitchDegrees, std::min(c.MinPitch, c.MaxPitch), std::max(c.MinPitch, c.MaxPitch));
                                                },
                                                // Jumps to the target next update (a teleport, a cut back to this camera)
                                                "SnapToTarget", [](CameraFollowComponent& c) { c.Runtime.Initialized = false; },
                                                STRICT_READ(CameraFollowComponent));

        lua.new_usertype<CameraPathComponent>("CameraPathComponent", sol::no_constructor,
                                              "Active", BIND_PROP(CameraPathComponent, Active),
                                              "Closed", BIND_PROP(CameraPathComponent, Closed),
                                              "ShowPath", BIND_PROP(CameraPathComponent, ShowPath),
                                              STRICT_READ(CameraPathComponent));

        lua.new_usertype<CameraDollyComponent>("CameraDollyComponent", sol::no_constructor,
                                               "Active", BIND_PROP(CameraDollyComponent, Active),
                                               "Path", BIND_ENTITY_PROP(CameraDollyComponent, Path),
                                               "Duration", BIND_PROP(CameraDollyComponent, Duration),
                                               "Easing", BIND_PROP(CameraDollyComponent, Easing),
                                               "PlayOnStart", BIND_PROP(CameraDollyComponent, PlayOnStart),
                                               "Loop", BIND_PROP(CameraDollyComponent, Loop),
                                               "LookMode", BIND_PROP(CameraDollyComponent, LookMode),
                                               "LookAt", BIND_ENTITY_PROP(CameraDollyComponent, LookAt),
                                               "LookAtOffset", BIND_PROP(CameraDollyComponent, LookAtOffset),
                                               // Starts from the beginning (or 'fromProgress' 0..1)
                                               "Play", [](CameraDollyComponent& c, sol::optional<float> fromProgress) {
                                                   c.Runtime.Playing = true;
                                                   c.Runtime.Started = true;
                                                   c.Runtime.Time = glm::clamp(fromProgress.value_or(0.0f), 0.0f, 1.0f) * std::max(c.Duration, 0.01f);
                                               },
                                               "Stop", [](CameraDollyComponent& c) { c.Runtime.Playing = false; },
                                               "Resume", [](CameraDollyComponent& c) { c.Runtime.Playing = c.Runtime.Time < std::max(c.Duration, 0.01f) || c.Loop; },
                                               "IsPlaying", [](const CameraDollyComponent& c) { return c.Runtime.Playing; },
                                               "GetProgress", [](const CameraDollyComponent& c) { return glm::clamp(c.Runtime.Time / std::max(c.Duration, 0.01f), 0.0f, 1.0f); },
                                               // Places the camera at 'progress' (0..1 of the time, before easing) now, playing or not (scrubbing, scroll driven shots)
                                               "SetProgress", [](CameraDollyComponent& c, float progress) {
                                                   c.Runtime.Time = glm::clamp(progress, 0.0f, 1.0f) * std::max(c.Duration, 0.01f);
                                                   c.Runtime.EvaluatePending = true;
                                                   c.Runtime.Started = true;
                                               },
                                               STRICT_READ(CameraDollyComponent));

        lua.new_usertype<CameraZoneComponent>("CameraZoneComponent", sol::no_constructor,
                                              "Active", BIND_PROP(CameraZoneComponent, Active),
                                              "Camera", BIND_ENTITY_PROP(CameraZoneComponent, Camera),
                                              "Size", BIND_PROP(CameraZoneComponent, Size),
                                              "BlendTime", BIND_PROP(CameraZoneComponent, BlendTime),
                                              "Easing", BIND_PROP(CameraZoneComponent, Easing),
                                              "Priority", BIND_PROP(CameraZoneComponent, Priority),
                                              "Activator", BIND_ENTITY_PROP(CameraZoneComponent, Activator),
                                              "IsInside", [](const CameraZoneComponent& c) { return c.Runtime.Inside; },
                                              "IsCurrent", [](const CameraZoneComponent& c) { return c.Runtime.Current; },
                                              STRICT_READ(CameraZoneComponent));

        // entity.UICanvasC:WorldToCanvas(position) -> canvas units (what widget Offsets are authored in) + on screen, for markers over objects
        sol::usertype<UICanvasComponent> canvasType = lua["UICanvasComponent"];
        canvasType.set_function("WorldToCanvas", [](UICanvasComponent& canvas, const glm::vec3& world, sol::this_state s) -> std::tuple<sol::object, sol::object> {
            glm::vec2 screen;
            bool visible = false;
            if(!canvas.RuntimeCanvasID || !WorldToScreen(world, screen, visible))
                return { sol::make_object(s, sol::lua_nil), sol::make_object(s, false) };
            return { sol::make_object(s, Core::GetRenderer()->GetUIManager().ScreenToCanvas(canvas.RuntimeCanvasID, screen.x, screen.y)), sol::make_object(s, visible) };
        });
    }

#undef BIND_ENTITY_PROP

} // namespace Surge::ScriptBinding
