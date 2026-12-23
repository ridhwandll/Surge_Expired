// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Gizmos/SceneGizmos.hpp"
#include "Surge/Core/Core.hpp"
#include "Surge/ECS/Components/Components.hpp"
#include "Surge/Graphics/Renderer/Renderer.hpp"
#include "Surge/Graphics/HighLevel/Mesh.hpp"
#include "Surge/Graphics/Particles/ParticleEffect.hpp"
#include "Surge/Graphics/RenderGraph/FrameBlackboard.hpp"
#include "Surge/Graphics/Sky/SkyAtmosphere.hpp"
#include "Gizmos/ClothPreview.hpp"
#include "Gizmos/ParticleGizmos.hpp"
#include "Utility/EditorUI.hpp"
#include "Selection/EditorSelection.hpp"
#include "Selection/SceneVisibility.hpp"
#include "Surge/Physics/Physics.hpp"

#include <Jolt/Renderer/DebugRenderer.h>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <array>
#include <span>

namespace Surge
{
    static constexpr float SELECTED_THICKNESS = 1.75f;
    static constexpr float UNSELECTED_THICKNESS = 1.25f;
    static constexpr ImU32 SELECTION_COLOR = EditorUI::ToU32(EditorUI::Colors::Accent); // Matches the ImGuizmo selection color (see SceneViewport::SetupManipulatorStyle)
    static constexpr ImU32 AUDIO_COLOR = EditorUI::ToU32(EditorUI::Colors::Gizmo::AudioRange);

    static constexpr size_t MAX_COLLIDER_GIZMOS = 64; // Selected entities whose colliders are drawn (a Ctrl+A of a big level would rebuild thousands of shapes a frame)

    // ConvexColliderComponent hulls are expensive to build: one per selected entity, rebuilt only when the component is dirty or its scale changed,
    // dropped once its entity is no longer selected
    struct ConvexShapeCacheEntry
    {
        entt::entity Owner = entt::null;
        glm::vec3 Scale = glm::vec3(1.0f);
        glm::vec3 Offset = glm::vec3(0.0f); // Undo restores the fields without marking the component dirty
        glm::vec3 Rotation = glm::vec3(0.0f);
        JPH::ShapeRefC Shape;
        bool Used = false;
    };
    static Vector<ConvexShapeCacheEntry> sConvexShapeCache;

    // The selection's colliders as the body would get them (world scale baked into the sizes)
    static JPH::ShapeRefC BuildColliderShape(Scene& scene, Entity entity, const glm::vec3& scale)
    {
        std::array<ColliderShapeDesc, MAX_COLLIDERS_PER_BODY> descs;
        const Uint count = scene.BuildColliderDescs(entity.Raw(), descs.data());
        if(count == 0)
            return nullptr;
        return Core::GetPhysics()->CreateShape(std::span<const ColliderShapeDesc>(descs.data(), count), scale, static_cast<Uint>(entity.Raw()));
    }

    // Keeps the hue of a light color but lifts dark/low intensity ones so the gizmo stays visible
    static glm::vec3 GetDisplayColor(const glm::vec3& color)
    {
        const float maxComponent = glm::max(glm::max(color.r, color.g), glm::max(color.b, 1e-4f));
        return glm::mix(glm::clamp(color / maxComponent, 0.0f, 1.0f), glm::vec3(1.0f), 0.3f);
    }

    static bool IsColliderShown(Entity entity)
    {
        if(const BoxColliderComponent* c = entity.TryGetComponent<BoxColliderComponent>()) return c->ShowCollider;
        if(const SphereColliderComponent* c = entity.TryGetComponent<SphereColliderComponent>()) return c->ShowCollider;
        if(const CapsuleColliderComponent* c = entity.TryGetComponent<CapsuleColliderComponent>()) return c->ShowCollider;
        if(const CylinderColliderComponent* c = entity.TryGetComponent<CylinderColliderComponent>()) return c->ShowCollider;
        if(const ConvexColliderComponent* c = entity.TryGetComponent<ConvexColliderComponent>()) return c->ShowCollider;
        if(const MeshColliderComponent* c = entity.TryGetComponent<MeshColliderComponent>()) return c->ShowCollider;
        return false;
    }

    void SceneGizmos::Shutdown()
    {
        sConvexShapeCache.clear(); // Before Physics shuts Jolt down
        mIcons.clear();
        mHoveredEntity = {};
    }

    //////////////////////////////////////////////////////////////////////////
    // Renderer side (inside the edit scene's frame)
    //////////////////////////////////////////////////////////////////////////

    bool SceneGizmos::IsSelected(entt::entity entity) const
    {
        return mSelection && mSelection->Contains(entity);
    }

    void SceneGizmos::SubmitSceneDebug(Scene& scene, const EditorSelection& selection)
    {
        for(ConvexShapeCacheEntry& entry : sConvexShapeCache)
            entry.Used = false;

        if(mSettings.ShowColliders && selection.GetScene() == &scene)
        {
            const Vector<entt::entity>& selected = selection.GetEntities();
            const entt::sparse_set& hidden = scene.GetRegistry().storage<EditorHiddenComponent>();
            const size_t first = selected.size() > MAX_COLLIDER_GIZMOS ? selected.size() - MAX_COLLIDER_GIZMOS : 0; // The last selected ones
            for(size_t i = first; i < selected.size(); i++)
            {
                Entity entity(selected[i], &scene);
                if(!entity || hidden.contains(entity.Raw()) || !IsColliderShown(entity))
                    continue;

                // World pose like the body's: parents included, scale baked into the shape
                const glm::mat4 world = scene.GetWorldMatrix(entity.Raw());
                const glm::vec3 scale(glm::length(glm::vec3(world[0])), glm::length(glm::vec3(world[1])), glm::length(glm::vec3(world[2])));
                const glm::vec3 safeScale = glm::max(scale, glm::vec3(1e-6f));
                const glm::quat q = glm::normalize(glm::quat_cast(glm::mat3(glm::vec3(world[0]) / safeScale.x, glm::vec3(world[1]) / safeScale.y, glm::vec3(world[2]) / safeScale.z)));

                JPH::ShapeRefC shape;
                if(ConvexColliderComponent* convexComp = entity.HasComponent<ConvexColliderComponent>() ? &entity.GetComponent<ConvexColliderComponent>() : nullptr)
                {
                    auto cached = std::find_if(sConvexShapeCache.begin(), sConvexShapeCache.end(), [&entity](const ConvexShapeCacheEntry& entry) { return entry.Owner == entity.Raw(); });
                    if(cached == sConvexShapeCache.end())
                    {
                        sConvexShapeCache.emplace_back().Owner = entity.Raw();
                        cached = sConvexShapeCache.end() - 1;
                    }

                    if(!cached->Shape || convexComp->IsDirty || cached->Scale != scale || cached->Offset != convexComp->LocalOffset || cached->Rotation != convexComp->LocalRotation)
                    {
                        cached->Offset = convexComp->LocalOffset;
                        cached->Rotation = convexComp->LocalRotation;
                        cached->Scale = scale;
                        cached->Shape = BuildColliderShape(scene, entity, scale);
                        convexComp->IsDirty = false;
                    }
                    cached->Used = true;
                    shape = cached->Shape;
                }
                else
                    shape = BuildColliderShape(scene, entity, scale);

                if(shape)
                {
                    // Shape::Draw takes the center of mass transform: the body sits at the entity, its COM offset rotated into place
                    const JPH::Quat joltRotation = JPH::Quat(q.x, q.y, q.z, q.w);
                    JPH::Vec3 joltPosition = JPH::Vec3(world[3].x, world[3].y, world[3].z);
                    joltPosition = joltPosition + joltRotation * shape->GetCenterOfMass();

                    const JPH::RMat44 joltTransform = JPH::RMat44::sRotationTranslation(joltRotation, joltPosition);
                    shape->Draw(Core::GetPhysics()->GetDebugRenderer(), joltTransform, JPH::Vec3::sReplicate(1.0f), JPH::Color::sGreen, false, true);
                }
            }
        }

        std::erase_if(sConvexShapeCache, [](const ConvexShapeCacheEntry& entry) { return !entry.Used; });
    }

    ///////////////////
    // ImGui overlay //
    ///////////////////

    void SceneGizmos::DrawOverlay(Scene& scene, const EditorSelection& selection, const SceneVisibility& visibility, const glm::mat4& view, const glm::mat4& projection, float nearClip,
                                  const ImVec2& viewportMin, const ImVec2& viewportSize, bool allowHover)
    {
        mIcons.clear();
        mHoveredEntity = {};
        if(viewportSize.x <= 0.0f || viewportSize.y <= 0.0f)
            return;

        mDrawList = ImGui::GetWindowDrawList();
        mCanvas.Begin(mDrawList, view, projection, nearClip, viewportMin, viewportSize);

        mDrawList->PushClipRect(viewportMin, ImVec2(viewportMin.x + viewportSize.x, viewportMin.y + viewportSize.y), true);

        // Every selected entity gets its wires, the active one also its cloth, skeleton and follow rig
        entt::registry& registry = scene.GetRegistry();
        mSelection = selection.GetScene() == &scene ? &selection : nullptr;
        const entt::sparse_set& hidden = registry.storage<EditorHiddenComponent>();
        mHidden = hidden.empty() ? nullptr : &hidden;
        const Entity selected = mSelection ? selection.GetActive() : Entity();
        const entt::entity selectedHandle = selected ? selected.Raw() : entt::null;
        const bool wireForAll = mSettings.ShowWireForAll;

        if(mSettings.ShowCameraFrustums)
        {
            for(const auto& [entity, transform, cameraComp] : registry.view<TransformComponent, CameraComponent>().each())
            {
                const bool isSelected = IsSelected(entity);
                if((!isSelected && !wireForAll) || IsHidden(entity))
                    continue;

                const ImU32 color = isSelected ? EditorUI::ToU32(EditorUI::Colors::Viewport::Text) : EditorUI::ToU32(EditorUI::WithAlpha(EditorUI::Colors::Viewport::TextDim, 0.43f));
                DrawCameraFrustum(transform.GetTransform(), cameraComp.Camera, color, isSelected ? SELECTED_THICKNESS : UNSELECTED_THICKNESS);
            }
        }

        if(mSettings.ShowCameraTools)
            DrawCameraTools(scene, selectedHandle, wireForAll);

        // GI volumes: the axis aligned box the probes fill (the runtime ignores the entity's rotation and scale)
        if(mSettings.ShowLightGizmos)
        {
            for(const auto& [entity, volume] : registry.view<GIVolumeComponent>().each())
            {
                const bool isSelected = IsSelected(entity);
                if((!isSelected && !wireForAll) || IsHidden(entity))
                    continue;

                const glm::vec3 center = glm::vec3(scene.GetWorldMatrix(entity)[3]);
                const glm::vec3 half = glm::max(volume.Size, glm::vec3(0.1f)) * 0.5f;
                const auto corner = [&](float x, float y, float z) { return center + half * glm::vec3(x, y, z); };
                const ImU32 color = EditorUI::ScaleAlpha(EditorUI::ToU32(EditorUI::Colors::Component::GIVolume), (isSelected ? 0.9f : 0.45f) * (volume.Active ? 1.0f : 0.5f));
                const float thickness = isSelected ? SELECTED_THICKNESS : UNSELECTED_THICKNESS;
                for(int i = 0; i < 4; i++)
                {
                    const float a = (i & 1) ? 1.0f : -1.0f, b = (i >> 1) ? 1.0f : -1.0f;
                    mCanvas.DrawLine3D(corner(-1.0f, a, b), corner(1.0f, a, b), color, thickness);
                    mCanvas.DrawLine3D(corner(a, -1.0f, b), corner(a, 1.0f, b), color, thickness);
                    mCanvas.DrawLine3D(corner(a, b, -1.0f), corner(a, b, 1.0f), color, thickness);
                }
            }
        }

        if(mSettings.ShowLightGizmos)
        {
            // FollowSun lights point away from the first active environment's sun (or moon), like Scene::UpdateRendering submits them
            const EnvironmentComponent* activeEnv = nullptr;
            for(const auto& [entity, env] : registry.view<EnvironmentComponent>().each())
            {
                if(env.Active)
                {
                    activeEnv = &env;
                    break;
                }
            }

            for(const auto& [entity, transform, light] : registry.view<TransformComponent, LightComponent>().each())
            {
                const bool isSelected = IsSelected(entity);
                if((!isSelected && !wireForAll) || IsHidden(entity))
                    continue;

                const float alpha = (isSelected ? 0.9f : 0.45f) * (light.Active ? 1.0f : 0.5f);
                const ImU32 color = EditorUI::ToU32(ImVec4(glm::vec4(GetDisplayColor(light.Color), alpha)));
                const float thickness = isSelected ? SELECTED_THICKNESS : UNSELECTED_THICKNESS;
                const glm::mat4& world = transform.GetTransform();

                if(light.Type == LightType::POINT)
                    mCanvas.DrawWireSphere(glm::vec3(world[3]), light.Radius, color, thickness);
                else if(light.Type == LightType::SPOT)
                    DrawSpotLight(glm::vec3(world[3]), glm::vec3(world[2]), light.Radius, light.InnerAngle, light.OuterAngle, color, thickness);
                else
                {
                    const glm::vec3 forward = light.FollowSun && activeEnv ? -Sky::GetKeyLight(activeEnv->ToEnvironment()).Direction : glm::vec3(world[2]);
                    DrawDirectionalLight(glm::vec3(world[3]), forward, color, thickness);
                }
            }
        }

        if(mSettings.ShowAudioGizmos)
        {
            for(const auto& [entity, transform, audioSrc] : registry.view<TransformComponent, AudioSourceComponent>().each())
            {
                const bool isSelected = IsSelected(entity);
                if(!audioSrc.IsSpatialized || (!isSelected && !wireForAll) || IsHidden(entity))
                    continue;

                const float alpha = (isSelected ? 0.85f : 0.4f) * (audioSrc.Active ? 1.0f : 0.5f);
                const float thickness = isSelected ? SELECTED_THICKNESS : UNSELECTED_THICKNESS;
                const glm::vec3 position = glm::vec3(transform.GetTransform()[3]);
                mCanvas.DrawWireSphere(position, audioSrc.MinDistance, EditorUI::ScaleAlpha(AUDIO_COLOR, alpha), thickness);
                mCanvas.DrawWireSphere(position, audioSrc.MaxDistance, EditorUI::ScaleAlpha(EditorUI::ToU32(EditorUI::Colors::Gizmo::AudioRangeInner), alpha * 0.8f), thickness);
            }
        }

        if(mSettings.ShowParticleGizmos)
        {
            for(const auto& [entity, transform, particles] : registry.view<TransformComponent, ParticleSystemComponent>().each())
            {
                const bool isSelected = IsSelected(entity);
                if((!isSelected && !wireForAll) || IsHidden(entity))
                    continue;

                const float alpha = (isSelected ? 0.85f : 0.4f) * (particles.Active ? 1.0f : 0.5f);
                DrawParticleShapes(particles, transform.GetTransform(), EditorUI::ScaleAlpha(EditorUI::ToU32(EditorUI::Colors::Component::Particles), alpha), isSelected ? SELECTED_THICKNESS : UNSELECTED_THICKNESS);
            }
        }

        if(mSettings.ShowColliders)
        {
            // Character capsules: unrotated like the character itself, Center offsets them from the entity origin
            for(const auto& [entity, cc] : registry.view<CharacterControllerComponent>().each())
            {
                const bool isSelected = IsSelected(entity);
                if((!isSelected && !wireForAll) || !cc.ShowCollider || IsHidden(entity))
                    continue;

                const float alpha = (isSelected ? 0.9f : 0.45f) * (cc.Active ? 1.0f : 0.5f);
                const glm::vec3 origin = glm::vec3(scene.GetWorldMatrix(entity)[3]);
                DrawCapsule(origin + cc.Center, cc.Radius, cc.Height, EditorUI::ScaleAlpha(EditorUI::ToU32(EditorUI::Colors::Component::Character), alpha),
                            isSelected ? SELECTED_THICKNESS : UNSELECTED_THICKNESS);
            }

            for(const auto& [entity, joints] : registry.view<JointComponent>().each())
            {
                const bool isSelected = IsSelected(entity);
                if((!isSelected && !wireForAll) || IsHidden(entity))
                    continue;
                DrawJoints(scene, entity, joints, (isSelected ? 0.95f : 0.45f) * (joints.Active ? 1.0f : 0.5f), isSelected ? SELECTED_THICKNESS : UNSELECTED_THICKNESS);
            }
        }

        if(mSettings.ShowColliders && selected && !IsHidden(selectedHandle))
        {
            if(const ClothComponent* cloth = selected.TryGetComponent<ClothComponent>())
                DrawCloth(scene, selectedHandle, *cloth);
        }

        if(mSettings.ShowSkeletons && selected && !IsHidden(selectedHandle))
        {
            const AnimatorComponent* animator = selected.TryGetComponent<AnimatorComponent>();
            if(animator && animator->Active && animator->Runtime.HasPose())
                DrawSkeleton(animator->Runtime, EditorUI::ToU32(EditorUI::WithAlpha(EditorUI::Colors::Gizmo::Skeleton, 0.9f)), SELECTED_THICKNESS);
        }

        if(mSettings.ShowIcons)
            DrawIcons(scene, visibility, allowHover);

        mDrawList->PopClipRect();
        mDrawList = nullptr;
        mSelection = nullptr;
        mHidden = nullptr;
    }

    void SceneGizmos::DrawIcons(Scene& scene, const SceneVisibility& visibility, bool allowHover)
    {
        entt::registry& registry = scene.GetRegistry();

        // One icon per entity, the first matching component in this order wins. Hidden entities have none
        auto addIcon = [&](entt::entity entity, const TransformComponent& transform, GizmoIcon icon, ImU32 tint, bool inactive) {
            if(IsHidden(entity))
                return;
            ImVec2 screenPos;
            float depth;
            if(mCanvas.ProjectPoint(glm::vec3(transform.GetTransform()[3]), screenPos, &depth))
                mIcons.push_back(IconCmd { entity, screenPos, depth, icon, tint, inactive });
        };

        for(const auto& [entity, transform, cameraComp] : registry.view<TransformComponent, CameraComponent>().each())
            addIcon(entity, transform, GizmoIcon::CAMERA, EditorUI::ToU32(cameraComp.Primary ? EditorUI::Colors::Viewport::Text : EditorUI::Colors::Viewport::TextDim), !cameraComp.Active);

        for(const auto& [entity, transform, light] : registry.view<TransformComponent, LightComponent>().each())
        {
            if(!registry.any_of<CameraComponent>(entity))
                addIcon(entity, transform, light.Type == LightType::DIRECTIONAL ? GizmoIcon::DIRECTIONAL_LIGHT : GizmoIcon::POINT_LIGHT, EditorUI::ToU32(ImVec4(glm::vec4(GetDisplayColor(light.Color), 1.0f))), !light.Active);
        }

        for(const auto& [entity, transform, audioSrc] : registry.view<TransformComponent, AudioSourceComponent>().each())
        {
            if(!registry.any_of<CameraComponent, LightComponent>(entity))
                addIcon(entity, transform, GizmoIcon::AUDIO_SOURCE, AUDIO_COLOR, !audioSrc.Active);
        }

        for(const auto& [entity, transform, listener] : registry.view<TransformComponent, AudioListenerComponent>().each())
        {
            if(!registry.any_of<CameraComponent, LightComponent, AudioSourceComponent>(entity))
                addIcon(entity, transform, GizmoIcon::AUDIO_LISTENER, AUDIO_COLOR, !listener.Active);
        }

        for(const auto& [entity, transform, env] : registry.view<TransformComponent, EnvironmentComponent>().each())
        {
            if(!registry.any_of<CameraComponent, LightComponent, AudioSourceComponent, AudioListenerComponent>(entity))
                addIcon(entity, transform, GizmoIcon::ENVIRONMENT, EditorUI::ToU32(EditorUI::Colors::Gizmo::EnvironmentIcon), !env.Active);
        }

        for(const auto& [entity, transform, particles] : registry.view<TransformComponent, ParticleSystemComponent>().each())
        {
            if(!registry.any_of<CameraComponent, LightComponent, AudioSourceComponent, AudioListenerComponent, EnvironmentComponent>(entity))
                addIcon(entity, transform, GizmoIcon::PARTICLES, EditorUI::ToU32(EditorUI::Colors::Component::Particles), !particles.Active);
        }

        if(mIcons.empty())
            return;

        // Far to near so the closest icon ends up on top
        std::sort(mIcons.begin(), mIcons.end(), [](const IconCmd& a, const IconCmd& b) { return a.Depth > b.Depth; });

        const float radius = mSettings.IconSize * 0.5f;
        int hoveredIndex = -1;
        if(allowHover)
        {
            // Locked entities let the mouse through to what is behind them
            const ImVec2 mouse = ImGui::GetMousePos();
            for(int i = static_cast<int>(mIcons.size()) - 1; i >= 0; i--)
            {
                const float dx = mouse.x - mIcons[i].ScreenPos.x;
                const float dy = mouse.y - mIcons[i].ScreenPos.y;
                if(dx * dx + dy * dy <= radius * radius && visibility.IsPickable(Entity(mIcons[i].Handle, &scene)))
                {
                    hoveredIndex = i;
                    break;
                }
            }
        }

        for(int i = 0; i < static_cast<int>(mIcons.size()); i++)
        {
            const IconCmd& icon = mIcons[i];
            const bool isSelected = IsSelected(icon.Handle);
            const bool isHovered = i == hoveredIndex;

            // Fades out right in front of the camera instead of covering the view
            float alpha = glm::clamp((icon.Depth - mCanvas.GetNearClip()) / 1.5f, 0.0f, 1.0f);
            if(icon.Inactive)
                alpha *= 0.45f;
            if(alpha <= 0.01f)
                continue;

            GizmoIcons::BadgeStyle style;
            style.Background = EditorUI::ScaleAlpha(isHovered ? EditorUI::ToU32(EditorUI::WithAlpha(EditorUI::Colors::Gizmo::IconBackgroundHovered, 0.94f)) : EditorUI::ToU32(EditorUI::WithAlpha(EditorUI::Colors::Gizmo::IconBackground, 0.86f)), alpha);
            style.Rim = EditorUI::ScaleAlpha(isSelected ? SELECTION_COLOR : (EditorUI::ToU32(EditorUI::WithAlpha(EditorUI::Colors::White, isHovered ? 0.63f : 0.18f))), alpha);
            style.RimThickness = isSelected ? 2.0f : 1.0f;
            style.Shadow = EditorUI::ScaleAlpha(EditorUI::ToU32(EditorUI::WithAlpha(EditorUI::Colors::Black, 0.35f)), alpha);
            GizmoIcons::DrawBadge(mDrawList, icon.ScreenPos, radius, icon.Icon, EditorUI::ScaleAlpha(icon.Tint, alpha), style);
        }

        if(hoveredIndex >= 0)
        {
            const IconCmd& icon = mIcons[hoveredIndex];
            mHoveredEntity = Entity(icon.Handle, &scene);

            if(const NameComponent* nameComp = registry.try_get<NameComponent>(icon.Handle))
            {
                const char* name = nameComp->Name.c_str();
                const ImVec2 textSize = ImGui::CalcTextSize(name);
                const ImVec2 padding(6.0f, 3.0f);
                const ImVec2 labelMin(icon.ScreenPos.x - textSize.x * 0.5f - padding.x, icon.ScreenPos.y + radius + 5.0f);
                const ImVec2 labelMax(labelMin.x + textSize.x + padding.x * 2.0f, labelMin.y + textSize.y + padding.y * 2.0f);
                mDrawList->AddRectFilled(labelMin, labelMax, EditorUI::ToU32(EditorUI::WithAlpha(EditorUI::Colors::Viewport::Shade, 0.88f)), 2.0f);
                mDrawList->AddText(ImVec2(labelMin.x + padding.x, labelMin.y + padding.y), EditorUI::ToU32(EditorUI::Colors::Viewport::Text), name);
            }
        }
    }

    void SceneGizmos::DrawCameraFrustum(const glm::mat4& cameraWorld, const RuntimeCamera& camera, ImU32 color, float thickness)
    {
        // Frustum corners from the camera's own projection: Vulkan clip space (y down, depth 0..1), so index 0/1 is the top edge
        static const glm::vec2 ndcCorners[4] = { { -1.0f, -1.0f }, { 1.0f, -1.0f }, { 1.0f, 1.0f }, { -1.0f, 1.0f } };
        const glm::mat4 inverseProjection = glm::inverse(camera.GetProjectionMatrix());

        glm::vec3 localNear[4], nearCorners[4], farCorners[4];
        for(int i = 0; i < 4; i++)
        {
            glm::vec4 n = inverseProjection * glm::vec4(ndcCorners[i], 0.0f, 1.0f);
            glm::vec4 f = inverseProjection * glm::vec4(ndcCorners[i], 1.0f, 1.0f);
            n /= n.w;
            f /= f.w;
            localNear[i] = glm::vec3(n);
            nearCorners[i] = glm::vec3(cameraWorld * glm::vec4(glm::vec3(n), 1.0f));
            farCorners[i] = glm::vec3(cameraWorld * glm::vec4(glm::vec3(f), 1.0f));
        }

        const ImU32 faintColor = EditorUI::ScaleAlpha(color, 0.6f);
        mCanvas.DrawPolyline3D(nearCorners, 4, true, color, thickness);
        mCanvas.DrawPolyline3D(farCorners, 4, true, faintColor, thickness);
        for(int i = 0; i < 4; i++)
            mCanvas.DrawLine3D(nearCorners[i], farCorners[i], faintColor, thickness);

        // Viewfinder: a one unit deep pyramid (perspective) or the near plane (orthographic), with an "up" marker on top
        const bool isPerspective = camera.GetProjectionType() == RuntimeCamera::ProjectionType::Perspective;
        glm::vec3 body[4];
        if(isPerspective)
        {
            const float bodyDepth = glm::min(1.0f, camera.GetPerspectiveFarClip());
            const glm::vec3 origin = glm::vec3(cameraWorld[3]);
            for(int i = 0; i < 4; i++)
            {
                const glm::vec3 local = localNear[i] * (bodyDepth / glm::max(-localNear[i].z, 1e-4f));
                body[i] = glm::vec3(cameraWorld * glm::vec4(local, 1.0f));
                mCanvas.DrawLine3D(origin, body[i], color, thickness);
            }
            mCanvas.DrawPolyline3D(body, 4, true, color, thickness);
        }
        else
        {
            for(int i = 0; i < 4; i++)
                body[i] = nearCorners[i];
        }

        const glm::vec3 up = glm::normalize(glm::vec3(cameraWorld[1]));
        const glm::vec3 topEdge = body[1] - body[0];
        const glm::vec3 triangle[3] = { body[0] + topEdge * 0.3f, body[0] + topEdge * 0.7f, body[0] + topEdge * 0.5f + up * glm::length(topEdge) * 0.25f };

        ImVec2 screen[3];
        if(mCanvas.ProjectPoint(triangle[0], screen[0]) && mCanvas.ProjectPoint(triangle[1], screen[1]) && mCanvas.ProjectPoint(triangle[2], screen[2]))
        {
            mDrawList->AddTriangleFilled(screen[0], screen[1], screen[2], EditorUI::ScaleAlpha(color, 0.45f));
            mDrawList->AddTriangle(screen[0], screen[1], screen[2], color, thickness);
        }
    }

    void SceneGizmos::DrawDirectionalLight(const glm::vec3& origin, const glm::vec3& direction, ImU32 color, float thickness)
    {
        // Constant size on screen: a disc facing the light direction with parallel rays and a center arrow
        const glm::vec3 forward = glm::normalize(direction);
        glm::vec3 u, v;
        GizmoCanvas::GetPerpendicularBasis(forward, u, v);

        const float unit = mCanvas.GetWorldPerPixel(origin) * mSettings.IconSize;
        const float discRadius = unit * 0.9f;
        const float rayLength = unit * 2.2f;

        mCanvas.DrawCircle3D(origin, u, v, discRadius, color, thickness);
        for(int i = 0; i < 8; i++)
        {
            const float angle = static_cast<float>(i) * glm::pi<float>() * 0.25f;
            const glm::vec3 start = origin + (u * glm::cos(angle) + v * glm::sin(angle)) * discRadius;
            mCanvas.DrawLine3D(start, start + forward * rayLength, EditorUI::ScaleAlpha(color, 0.8f), thickness);
        }

        const glm::vec3 tip = origin + forward * rayLength * 1.35f;
        const glm::vec3 headBase = tip - forward * unit * 0.4f;
        mCanvas.DrawLine3D(origin, tip, color, thickness);
        mCanvas.DrawLine3D(tip, headBase + u * unit * 0.2f, color, thickness);
        mCanvas.DrawLine3D(tip, headBase - u * unit * 0.2f, color, thickness);
        mCanvas.DrawLine3D(tip, headBase + v * unit * 0.2f, color, thickness);
        mCanvas.DrawLine3D(tip, headBase - v * unit * 0.2f, color, thickness);
    }

    void SceneGizmos::DrawSpotLight(const glm::vec3& apex, const glm::vec3& direction, float range, float innerAngle, float outerAngle, ImU32 color, float thickness)
    {
        // (Rid) The cone as the shader sees it: four edges to the outer rim, the outer rim and a fainter inner rim, both where the range ends
        const glm::vec3 forward = glm::normalize(direction);
        glm::vec3 u, v;
        GizmoCanvas::GetPerpendicularBasis(forward, u, v);

        const float outer = glm::radians(glm::clamp(outerAngle, 0.5f, 89.0f));
        const float inner = glm::radians(glm::clamp(innerAngle, 0.0f, glm::degrees(outer)));
        const glm::vec3 outerCenter = apex + forward * (range * glm::cos(outer));
        const float outerRadius = range * glm::sin(outer);
        mCanvas.DrawCircle3D(outerCenter, u, v, outerRadius, color, thickness);
        if(inner > 0.01f)
            mCanvas.DrawCircle3D(apex + forward * (range * glm::cos(inner)), u, v, range * glm::sin(inner), EditorUI::ScaleAlpha(color, 0.45f), thickness);

        for(int i = 0; i < 4; i++)
        {
            const float angle = static_cast<float>(i) * glm::half_pi<float>();
            mCanvas.DrawLine3D(apex, outerCenter + (u * glm::cos(angle) + v * glm::sin(angle)) * outerRadius, color, thickness);
        }
        mCanvas.DrawLine3D(apex, apex + forward * range, EditorUI::ScaleAlpha(color, 0.6f), thickness);
    }

    void SceneGizmos::DrawParticleShapes(const ParticleSystemComponent& particles, const glm::mat4& world, ImU32 color, float thickness)
    {
        if(!particles.Effect || particles.Effect->GetAssetType() != AssetType::PARTICLE_EFFECT)
            return;

        const ParticleEffect& effect = *static_cast<const ParticleEffect*>(particles.Effect.Raw());
        for(const ParticleEmitterDesc& emitter : effect.Emitters)
        {
            // Sub-emitter targets spawn on other particles, their shape has no fixed place
            if(emitter.Enabled && emitter.Shape.Enabled && !emitter.IsSubEmitterTarget)
                ParticleGizmos::DrawEmitterShape(mCanvas, emitter.Shape, world, color, thickness);
        }
    }

    void SceneGizmos::OnSettingsGUI()
    {
        ImGui::SeparatorText("Gizmos");
        ImGui::Checkbox("Icons", &mSettings.ShowIcons);
        ImGui::BeginDisabled(!mSettings.ShowIcons);
        ImGui::SliderFloat("Icon Size", &mSettings.IconSize, 16.0f, 64.0f, "%.0f px");
        ImGui::EndDisabled();
        ImGui::Checkbox("Camera Frustums", &mSettings.ShowCameraFrustums);
        ImGui::Checkbox("Light Gizmos", &mSettings.ShowLightGizmos);
        ImGui::Checkbox("Audio Gizmos", &mSettings.ShowAudioGizmos);
        ImGui::Checkbox("Particle Shapes", &mSettings.ShowParticleGizmos);
        ImGui::Checkbox("Wire Gizmos For All", &mSettings.ShowWireForAll);
        ImGui::SetItemTooltip("Frustums and light/audio ranges for every entity instead of only the selected one");
        ImGui::Checkbox("Colliders", &mSettings.ShowColliders);
        ImGui::SetItemTooltip("Collider shapes of the selection, character capsules and joints (anchors, axes, limits)");
        ImGui::Checkbox("Skeletons", &mSettings.ShowSkeletons);
        ImGui::SetItemTooltip("Joint hierarchy of the selected entity's Animator");
        ImGui::Checkbox("Camera Tools", &mSettings.ShowCameraTools);
        ImGui::SetItemTooltip("Camera paths (curve + shot directions), camera zones and follow rigs");
    }

    void SceneGizmos::DrawCameraTools(Scene& scene, entt::entity selectedHandle, bool wireForAll)
    {
        entt::registry& registry = scene.GetRegistry();
        const ImU32 toolColor = EditorUI::ToU32(EditorUI::Colors::Component::CameraTools);
        const entt::entity selectedParent = selectedHandle != entt::null && registry.valid(selectedHandle) ? static_cast<entt::entity>(registry.get<RelationshipComponent>(selectedHandle).Parent) : entt::null;

        // Paths: the curve, each point's shot direction (-Z) and a cross on it. Drawn while the path or one of its points (the active one) is selected
        for(const auto& [entity, path] : registry.view<CameraPathComponent>().each())
        {
            const bool isSelected = IsSelected(entity) || entity == selectedParent;
            if((!isSelected && !wireForAll && !path.ShowPath) || IsHidden(entity))
                continue;
            if(!scene.BuildCameraPath(entity, mPathSpline))
                continue;

            const float alpha = (isSelected ? 0.95f : 0.5f) * (path.Active ? 1.0f : 0.5f);
            const ImU32 color = EditorUI::ScaleAlpha(toolColor, alpha);
            const float thickness = isSelected ? SELECTED_THICKNESS : UNSELECTED_THICKNESS;
            const Uint segments = mPathSpline.GetSegmentCount();
            constexpr Uint STEPS = 16;
            glm::vec3 previous = mPathSpline.EvaluateSegment(0, 0.0f);
            for(Uint segment = 0; segment < segments; segment++)
            {
                for(Uint i = 1; i <= STEPS; i++)
                {
                    const glm::vec3 point = mPathSpline.EvaluateSegment(segment, static_cast<float>(i) / static_cast<float>(STEPS));
                    mCanvas.DrawLine3D(previous, point, color, thickness);
                    previous = point;
                }
            }

            for(Uint child = registry.get<RelationshipComponent>(entity).FirstChild; child != RELATIONSHIP_NULL; child = registry.get<RelationshipComponent>(static_cast<entt::entity>(child)).NextSibling)
            {
                const entt::entity point = static_cast<entt::entity>(child);
                const glm::mat4 world = scene.GetWorldMatrix(point);
                const glm::vec3 position = glm::vec3(world[3]);
                const float size = mCanvas.GetWorldPerPixel(position) * 7.0f;
                const ImU32 pointColor = IsSelected(point) ? SELECTION_COLOR : color;
                mCanvas.DrawLine3D(position - glm::vec3(size, 0.0f, 0.0f), position + glm::vec3(size, 0.0f, 0.0f), pointColor, thickness);
                mCanvas.DrawLine3D(position - glm::vec3(0.0f, size, 0.0f), position + glm::vec3(0.0f, size, 0.0f), pointColor, thickness);
                mCanvas.DrawLine3D(position - glm::vec3(0.0f, 0.0f, size), position + glm::vec3(0.0f, 0.0f, size), pointColor, thickness);
                if(isSelected)
                {
                    const glm::vec3 forward = -glm::normalize(glm::vec3(world[2]));
                    mCanvas.DrawArrow3D(position, position + forward * size * 6.0f, size * 1.5f, pointColor, thickness);
                }
            }
        }

        // Zones: the oriented box (scaled by the entity like the runtime test), a line to their camera while selected
        for(const auto& [entity, zone] : registry.view<CameraZoneComponent>().each())
        {
            const bool isSelected = IsSelected(entity);
            if((!isSelected && !wireForAll) || IsHidden(entity))
                continue;

            const glm::mat4 world = scene.GetWorldMatrix(entity);
            const glm::vec3 half = glm::abs(zone.Size) * 0.5f;
            const auto corner = [&](float x, float y, float z) { return glm::vec3(world * glm::vec4(half * glm::vec3(x, y, z), 1.0f)); };
            const ImU32 color = EditorUI::ScaleAlpha(toolColor, (isSelected ? 0.9f : 0.45f) * (zone.Active ? 1.0f : 0.5f));
            const float thickness = isSelected ? SELECTED_THICKNESS : UNSELECTED_THICKNESS;
            for(int i = 0; i < 4; i++)
            {
                const float a = (i & 1) ? 1.0f : -1.0f, b = (i >> 1) ? 1.0f : -1.0f;
                mCanvas.DrawLine3D(corner(-1.0f, a, b), corner(1.0f, a, b), color, thickness);
                mCanvas.DrawLine3D(corner(a, -1.0f, b), corner(a, 1.0f, b), color, thickness);
                mCanvas.DrawLine3D(corner(a, b, -1.0f), corner(a, b, 1.0f), color, thickness);
            }
            if(isSelected && zone.Camera.IsValid())
            {
                if(const Entity camera = scene.FindEntityByUUID(zone.Camera))
                    mCanvas.DrawArrow3D(glm::vec3(world[3]), glm::vec3(scene.GetWorldMatrix(camera.Raw())[3]), 0.25f, EditorUI::ScaleAlpha(toolColor, 0.6f), UNSELECTED_THICKNESS);
            }
        }

        // Follow rigs (the active entity): the orbited pivot with the collision sphere, and the arm to the camera
        if(selectedHandle != entt::null && registry.valid(selectedHandle) && !IsHidden(selectedHandle))
        {
            const CameraFollowComponent* rig = registry.try_get<CameraFollowComponent>(selectedHandle);
            const Entity target = rig && rig->Target.IsValid() ? scene.FindEntityByUUID(rig->Target) : Entity();
            if(target)
            {
                const glm::vec3 pivot = glm::vec3(scene.GetWorldMatrix(target.Raw())[3]) + rig->PivotOffset;
                const ImU32 color = EditorUI::ScaleAlpha(toolColor, 0.9f);
                mCanvas.DrawWireSphere(pivot, std::max(rig->CollisionRadius, 0.05f), color, SELECTED_THICKNESS);
                mCanvas.DrawLine3D(pivot, glm::vec3(scene.GetWorldMatrix(selectedHandle)[3]), EditorUI::ScaleAlpha(toolColor, 0.6f), UNSELECTED_THICKNESS);
            }
        }
    }

    void SceneGizmos::DrawCapsule(const glm::vec3& center, float radius, float height, ImU32 color, float thickness)
    {
        const glm::vec3 up(0.0f, 1.0f, 0.0f);
        const glm::vec3 x(1.0f, 0.0f, 0.0f);
        const glm::vec3 z(0.0f, 0.0f, 1.0f);
        const float halfCylinder = std::max(height * 0.5f - radius, 0.0f);
        const glm::vec3 top = center + up * halfCylinder;
        const glm::vec3 bottom = center - up * halfCylinder;

        mCanvas.DrawCircle3D(top, x, z, radius, color, thickness);
        mCanvas.DrawCircle3D(bottom, x, z, radius, color, thickness);
        for(const glm::vec3& side : { x, -x, z, -z })
            mCanvas.DrawLine3D(top + side * radius, bottom + side * radius, color, thickness);

        // Caps: half circles in the XY and ZY planes
        constexpr int SEGMENTS = 12;
        for(const glm::vec3& side : { x, z })
        {
            glm::vec3 topArc[SEGMENTS + 1];
            glm::vec3 bottomArc[SEGMENTS + 1];
            for(int i = 0; i <= SEGMENTS; i++)
            {
                const float angle = glm::pi<float>() * static_cast<float>(i) / static_cast<float>(SEGMENTS);
                const glm::vec3 offset = side * std::cos(angle) * radius;
                const float rise = std::sin(angle) * radius;
                topArc[i] = top + offset + up * rise;
                bottomArc[i] = bottom + offset - up * rise;
            }
            mCanvas.DrawPolyline3D(topArc, SEGMENTS + 1, false, color, thickness);
            mCanvas.DrawPolyline3D(bottomArc, SEGMENTS + 1, false, color, thickness);
        }
    }

    // Anchor (small sphere), a line to what it holds, the axis of hinges/sliders and their limits. Sizes follow the screen, not the scene
    void SceneGizmos::DrawJoints(Scene& scene, entt::entity entity, const JointComponent& joints, float alpha, float thickness)
    {
        const glm::mat4 world = scene.GetWorldMatrix(entity);
        const ImU32 color = EditorUI::ScaleAlpha(EditorUI::ToU32(EditorUI::Colors::Component::Joint), alpha);
        const ImU32 limitColor = EditorUI::ScaleAlpha(EditorUI::ToU32(EditorUI::Colors::Gizmo::JointLimit), alpha);
        for(const JointEntry& joint : joints.Joints)
        {
            const ImU32 jointColor = joint.Enabled && !joint.Runtime.Broken ? color : EditorUI::ScaleAlpha(color, 0.4f);
            const glm::vec3 anchor = glm::vec3(world * glm::vec4(joint.Anchor, 1.0f));
            const float unit = mCanvas.GetWorldPerPixel(anchor) * 14.0f;
            mCanvas.DrawWireSphere(anchor, unit * 0.25f, jointColor, thickness);

            // The other end: the connected entity (its anchor for DISTANCE), or the anchor in world space for a DISTANCE joint to the world
            const Entity connected = joint.ConnectedEntity.Get() != 0 ? scene.FindEntityByUUID(joint.ConnectedEntity) : Entity();
            if(connected)
            {
                const glm::mat4 connectedWorld = scene.GetWorldMatrix(connected.Raw());
                const glm::vec3 end = joint.Type == JointType::DISTANCE ? glm::vec3(connectedWorld * glm::vec4(joint.ConnectedAnchor, 1.0f)) : glm::vec3(connectedWorld[3]);
                mCanvas.DrawLine3D(anchor, end, jointColor, thickness);
            }
            else if(joint.Type == JointType::DISTANCE)
                mCanvas.DrawLine3D(anchor, joint.ConnectedAnchor, jointColor, thickness);

            if(joint.Type != JointType::HINGE && joint.Type != JointType::SLIDER)
                continue;

            const glm::vec3 axisRaw = glm::mat3(world) * joint.Axis;
            const float axisLength = glm::length(axisRaw);
            if(axisLength < 1e-6f)
                continue;
            const glm::vec3 axis = axisRaw / axisLength;
            mCanvas.DrawArrow3D(anchor, anchor + axis * unit * 2.0f, unit * 0.4f, jointColor, thickness);
            if(!joint.LimitsEnabled)
                continue;

            if(joint.Type == JointType::HINGE)
            {
                // Arc from LimitMin to LimitMax around the axis, starting from a perpendicular direction (where Jolt measures 0)
                glm::vec3 u, v;
                GizmoCanvas::GetPerpendicularBasis(axis, u, v);
                const float minAngle = glm::radians(std::clamp(joint.LimitMin, -180.0f, 0.0f));
                const float maxAngle = glm::radians(std::clamp(joint.LimitMax, 0.0f, 180.0f));
                constexpr int SEGMENTS = 24;
                glm::vec3 arc[SEGMENTS + 1];
                for(int i = 0; i <= SEGMENTS; i++)
                {
                    const float angle = minAngle + (maxAngle - minAngle) * static_cast<float>(i) / static_cast<float>(SEGMENTS);
                    arc[i] = anchor + (u * std::cos(angle) + v * std::sin(angle)) * unit * 1.5f;
                }
                mCanvas.DrawPolyline3D(arc, SEGMENTS + 1, false, limitColor, thickness);
                mCanvas.DrawLine3D(anchor, arc[0], limitColor, thickness);
                mCanvas.DrawLine3D(anchor, arc[SEGMENTS], limitColor, thickness);
            }
            else
            {
                // Travel along the axis, meters from where it was placed
                const glm::vec3 from = anchor + axis * std::min(joint.LimitMin, 0.0f);
                const glm::vec3 to = anchor + axis * std::max(joint.LimitMax, 0.0f);
                glm::vec3 u, v;
                GizmoCanvas::GetPerpendicularBasis(axis, u, v);
                mCanvas.DrawLine3D(from, to, limitColor, thickness);
                mCanvas.DrawLine3D(from - u * unit * 0.4f, from + u * unit * 0.4f, limitColor, thickness);
                mCanvas.DrawLine3D(to - u * unit * 0.4f, to + u * unit * 0.4f, limitColor, thickness);
            }
        }
    }

    // The simulated edges and the pinned vertices: where they are in Play, on the mesh's rest pose otherwise
    void SceneGizmos::DrawCloth(Scene& scene, entt::entity entity, const ClothComponent& cloth)
    {
        constexpr size_t MAX_DRAWN_EDGES = 6000; // A finer cloth would be a solid blob of lines: only its pins
        constexpr float PIN_RADIUS = 3.0f;       // Pixels

        const MeshComponent* meshComponent = scene.GetRegistry().try_get<MeshComponent>(entity);
        if(!meshComponent || !meshComponent->MeshAsset)
            return;
        const ClothPreview& preview = ClothPreview::Get(cloth, *static_cast<const Mesh*>(meshComponent->MeshAsset.Raw()));
        if(!preview.Valid)
            return;

        const ClothGeometry& geometry = preview.Geometry;
        mClothPositions.clear();
        if(cloth.Runtime.IsValid())
            Core::GetPhysics()->GetClothPositions(*cloth.Runtime.Instance, mClothPositions);
        if(mClothPositions.size() != geometry.GetVertexCount()) // Not simulated, or rebuilt next frame
        {
            const glm::mat4 world = scene.GetWorldMatrix(entity);
            mClothPositions.clear();
            for(const glm::vec3& position : geometry.RestPositions)
                mClothPositions.push_back(glm::vec3(world * glm::vec4(position, 1.0f)));
        }

        const float alpha = cloth.Active ? 1.0f : 0.5f;
        const ImU32 color = EditorUI::ScaleAlpha(EditorUI::ToU32(EditorUI::Colors::Component::Cloth), 0.45f * alpha);
        if(preview.Edges.size() <= MAX_DRAWN_EDGES)
        {
            for(const glm::uvec2& edge : preview.Edges)
                mCanvas.DrawLine3D(mClothPositions[edge.x], mClothPositions[edge.y], color, 1.0f);
        }

        const ImU32 pinColor = EditorUI::ScaleAlpha(SELECTION_COLOR, alpha);
        for(Uint i = 0; i < geometry.GetVertexCount(); i++)
        {
            ImVec2 screen;
            if(geometry.Freedom[i] == 0.0f && mCanvas.ProjectPoint(mClothPositions[i], screen))
                mDrawList->AddCircleFilled(screen, PIN_RADIUS, pinColor);
        }
    }

    void SceneGizmos::DrawSkeleton(const AnimatorRuntime& runtime, ImU32 color, float thickness)
    {
        // Parent -> child lines in this frame's pose (every node of the skeleton, the armature root included)
        for(Uint joint = 0; joint < runtime.GetJointCount(); joint++)
        {
            const int parent = runtime.GetJointParent(static_cast<int>(joint));
            if(parent < 0)
                continue;

            const glm::vec3 from = glm::vec3(runtime.GetJointWorldTransform(parent)[3]);
            const glm::vec3 to = glm::vec3(runtime.GetJointWorldTransform(static_cast<int>(joint))[3]);
            mCanvas.DrawLine3D(from, to, color, thickness);
        }
    }

} // namespace Surge
