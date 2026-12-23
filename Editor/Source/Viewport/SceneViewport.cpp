// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Viewport/SceneViewport.hpp"
#include "Surge/Core/Core.hpp"
#include "Surge/Core/Input/Input.hpp"
#include "Surge/ECS/Components/Components.hpp"
#include "Surge/Graphics/Renderer/Renderer.hpp"
#include "Surge/Graphics/HighLevel/Mesh.hpp"
#include "SurgeMath/Math.hpp"
#include "Editor.hpp"
#include "Panels/RendererSettingsInspector.hpp"
#include "Utility/EditorUI.hpp"
#include "Gizmos/GizmoIcons.hpp"
#include "Gizmos/GizmoCanvas.hpp"
#include "Picking/ScenePlacement.hpp"

#include <ImGuizmo.h>
#include <glm/gtc/type_ptr.hpp>
#include <glm/gtc/constants.hpp>
#include <algorithm>
#include <utility>

namespace Surge
{
    namespace
    {
        constexpr float CLICK_DRAG_THRESHOLD = 4.0f; // Pixels: a press moved further is a box selection, not a click
        constexpr double CONTEXT_CLICK_SECONDS = 0.4; // A right button held longer flies the camera, no menu

        // Where a selection box must enclose an entity: the middle of its mesh's bounds, its position otherwise
        glm::vec3 GetBoxSelectPoint(entt::registry& registry, entt::entity entity, const TransformComponent& transform)
        {
            const glm::mat4& world = transform.GetTransform();
            const MeshComponent* meshComponent = registry.try_get<MeshComponent>(entity);
            const Ref<Mesh> mesh = meshComponent && meshComponent->MeshAsset ? meshComponent->MeshAsset.As<Mesh>() : nullptr;
            if(!mesh)
                return glm::vec3(world[3]);

            if(mesh->IsSkinned())
            {
                const AABB& bounds = mesh->GetRestBounds();
                return glm::vec3(world * glm::vec4((bounds.Min + bounds.Max) * 0.5f, 1.0f));
            }

            glm::vec3 min(FLT_MAX), max(-FLT_MAX);
            for(const Submesh& submesh : mesh->GetSubmeshes())
            {
                const AABB& box = submesh.BoundingBox;
                if(box.Min.x > box.Max.x)
                    continue; // Empty
                const glm::mat4 toWorld = world * submesh.Transform;
                for(int corner = 0; corner < 8; corner++)
                {
                    const glm::vec3 local((corner & 1) ? box.Max.x : box.Min.x, (corner & 2) ? box.Max.y : box.Min.y, (corner & 4) ? box.Max.z : box.Min.z);
                    const glm::vec3 point = glm::vec3(toWorld * glm::vec4(local, 1.0f));
                    min = glm::min(min, point);
                    max = glm::max(max, point);
                }
            }
            return min.x <= max.x ? (min + max) * 0.5f : glm::vec3(world[3]);
        }

        // Unit axes (columns) and their lengths
        glm::mat3 GetAxes(const glm::mat4& matrix, glm::vec3& outScale)
        {
            outScale = glm::vec3(glm::length(glm::vec3(matrix[0])), glm::length(glm::vec3(matrix[1])), glm::length(glm::vec3(matrix[2])));
            const glm::vec3 safe = glm::max(outScale, glm::vec3(1e-6f));
            return glm::mat3(glm::vec3(matrix[0]) / safe.x, glm::vec3(matrix[1]) / safe.y, glm::vec3(matrix[2]) / safe.z);
        }
    } // namespace

    SceneViewport::SceneViewport(Uint index, const EditorCamera& camera)
        : EditorViewport(ViewportType::SCENE, index), mCamera(camera)
    {
        mCamera.SetActive(false);
    }

    void SceneViewport::SetupManipulatorStyle()
    {
        ImGuizmo::Style& style = ImGuizmo::GetStyle();

        style.CenterCircleSize = 5.0f;
        style.TranslationLineThickness = 3.5f;
        style.TranslationLineArrowSize = 8.0f;
        style.RotationLineThickness = 3.0f;
        style.RotationOuterLineThickness = 3.0f;
        style.ScaleLineThickness = 3.5f;
        style.ScaleLineCircleSize = 8.0f;
        style.HatchedAxisLineThickness = 0.0f;
        style.OutlineThickness = 1.25f;
        style.InfoRounding = 4.0f;

        style.Colors[ImGuizmo::COLOR::DIRECTION_X] = EditorUI::WithAlpha(EditorUI::Colors::AxisX, 0.95f);
        style.Colors[ImGuizmo::COLOR::PLANE_X] = EditorUI::WithAlpha(EditorUI::Colors::AxisX, 0.25f);

        style.Colors[ImGuizmo::COLOR::DIRECTION_Y] = EditorUI::WithAlpha(EditorUI::Colors::AxisY, 0.95f);
        style.Colors[ImGuizmo::COLOR::PLANE_Y] = EditorUI::WithAlpha(EditorUI::Colors::AxisY, 0.25f);

        style.Colors[ImGuizmo::COLOR::DIRECTION_Z] = EditorUI::WithAlpha(EditorUI::Colors::AxisZ, 0.95f);
        style.Colors[ImGuizmo::COLOR::PLANE_Z] = EditorUI::WithAlpha(EditorUI::Colors::AxisZ, 0.25f);

        style.Colors[ImGuizmo::COLOR::SELECTION] = EditorUI::Colors::Accent;
        style.Colors[ImGuizmo::COLOR::TRANSLATION_LINE] = EditorUI::Colors::Accent;
        style.Colors[ImGuizmo::COLOR::ROTATION_USING_BORDER] = EditorUI::Colors::Accent;
        style.Colors[ImGuizmo::COLOR::ROTATION_USING_FILL] = EditorUI::WithAlpha(EditorUI::Colors::Accent, 0.25f);
        style.Colors[ImGuizmo::COLOR::SCALE_LINE] = EditorUI::WithAlpha(EditorUI::Colors::Viewport::TextFaint, 0.7f);
        style.Colors[ImGuizmo::COLOR::INACTIVE] = EditorUI::WithAlpha(EditorUI::Colors::Viewport::Inactive, 0.6f);
        style.Colors[ImGuizmo::COLOR::OUTLINE] = EditorUI::WithAlpha(EditorUI::Colors::Black, 0.55f);
        style.Colors[ImGuizmo::COLOR::INFO_BACKGROUND] = EditorUI::WithAlpha(EditorUI::Colors::Viewport::Shade, 0.85f);
        style.Colors[ImGuizmo::COLOR::TEXT] = EditorUI::Colors::Viewport::Text;
    }

    void SceneViewport::ApplySettings(const ViewportSettings& settings)
    {
        if(settings.HasCameraView)
            mCamera.SetView(settings.CameraFocalPoint, settings.CameraDistance, settings.CameraPitch, settings.CameraYaw);
        mCamera.SetCameraSpeed(settings.CameraSpeed);
    }

    void SceneViewport::CaptureSettings(ViewportSettings& settings) const
    {
        settings.HasCameraView = true;
        settings.CameraFocalPoint = mCamera.GetFocalPoint();
        settings.CameraDistance = mCamera.GetDistance();
        settings.CameraPitch = mCamera.GetPitch();
        settings.CameraYaw = mCamera.GetYaw();
        settings.CameraSpeed = mCamera.GetCameraSpeed();
    }

    void SceneViewport::UpdateCamera(bool ownsInput)
    {
        mCamera.SetActive(ownsInput);
        mCamera.OnUpdate(); // Inactive cameras still settle their damping
    }

    void SceneViewport::UpdateViewCamera(Scene&)
    {
        Core::GetRenderer()->SetViewCamera(mView, mCamera.GetViewMatrix(), mCamera.GetProjectionMatrix(), mCamera.GetNearAndFarPlane());
    }

    void SceneViewport::OnEvent(Event& e)
    {
        EditorViewport::OnEvent(e);
        if(!IsHovered())
            return;

        EventDispatcher dispatcher(e);
        dispatcher.Dispatch<KeyPressedEvent>([this](KeyPressedEvent& keyEvent) {
            // F (focus) lives in Editor::HandleShortcuts, it also works from the Hierarchy
            if(mGizmoInUse || Input::IsMouseButtonPressed(Mouse::ButtonRight) || Input::IsKeyPressed(Key::LeftControl))
                return;

            EditorSettings& settings = static_cast<Editor*>(Core::GetClient())->GetSettings();
            switch(keyEvent.GetKeyCode())
            {
                case Key::Q: settings.GizmoOperation = -1; break;
                case Key::W: settings.GizmoOperation = ImGuizmo::OPERATION::TRANSLATE; break;
                case Key::E: settings.GizmoOperation = ImGuizmo::OPERATION::ROTATE; break;
                case Key::R: settings.GizmoOperation = ImGuizmo::OPERATION::SCALE; break;
                case Key::T: settings.GizmoOperation = ImGuizmo::OPERATION::UNIVERSAL; break;
                case Key::X: settings.GizmoWorldSpace = !settings.GizmoWorldSpace; break;
                default: break;
            }
        });
    }

    bool SceneViewport::GetDropTarget(const ImVec2& imageMin, const ImVec2& imageSize, DropTarget& outTarget)
    {
        // The surface under the cursor (hidden entities are not surfaces), else the grid's ground (y = 0) nearby, else 10 m in front of the
        // camera (the sky, the horizon)
        Editor* editor = static_cast<Editor*>(Core::GetClient());
        const ImVec2 mouse = ImGui::GetMousePos();
        const PickRay ray = ScenePicker::ScreenToRay({ mouse.x, mouse.y }, { imageMin.x, imageMin.y }, { imageSize.x, imageSize.y }, mCamera.GetViewMatrix(), mCamera.GetProjectionMatrix());

        SurfaceHit hit;
        if(ScenePicker::RaycastSurface(*editor->GetCurrentScene(), ray, editor->GetVisibility(), {}, hit))
        {
            outTarget = { hit.Point, hit.Normal, true };
            return true;
        }
        glm::vec3 ground;
        if(ScenePlacement::RaycastGround(ray, ground))
        {
            outTarget = { ground, glm::vec3(0.0f, 1.0f, 0.0f), true };
            return true;
        }
        outTarget = { ray.Origin + ray.Direction * 10.0f, glm::vec3(0.0f, 1.0f, 0.0f), false };
        return true;
    }

    void SceneViewport::DrawDropPreview(const ImVec2& imageMin, const ImVec2& imageSize)
    {
        const ImVec2 mouse = ImGui::GetMousePos();
        const int frame = ImGui::GetFrameCount();
        if(mDropPreviewFrame + 1 != frame || mouse.x != mDropPreviewMouse.x || mouse.y != mDropPreviewMouse.y)
        {
            GetDropTarget(imageMin, imageSize, mDropPreview);
            mDropPreviewMouse = mouse;
        }
        mDropPreviewFrame = frame;
        if(!mDropPreview.OnSurface)
            return;

        // A ring lying on the surface and its normal: where the dropped asset will stand
        GizmoCanvas canvas;
        canvas.Begin(ImGui::GetWindowDrawList(), mCamera.GetViewMatrix(), mCamera.GetProjectionMatrix(), mCamera.GetNearAndFarPlane().x, imageMin, imageSize);
        glm::vec3 axisU, axisV;
        GizmoCanvas::GetPerpendicularBasis(mDropPreview.Normal, axisU, axisV);
        const float radius = canvas.GetWorldPerPixel(mDropPreview.Point) * 14.0f;
        const ImU32 color = EditorUI::ToU32(EditorUI::Colors::Accent);
        canvas.DrawCircle3D(mDropPreview.Point, axisU, axisV, radius, color, 2.0f);
        canvas.DrawLine3D(mDropPreview.Point, mDropPreview.Point + mDropPreview.Normal * radius * 1.5f, color, 2.0f);
    }

    void SceneViewport::OnViewportGUI(const ImVec2& imageMin, const ImVec2& imageSize)
    {
        if(mCamera.GetViewportSize() != glm::vec2(imageSize.x, imageSize.y))
            mCamera.SetViewportSize({ imageSize.x, imageSize.y });

        Editor* editor = static_cast<Editor*>(Core::GetClient());
        EditorSettings& settings = editor->GetSettings();
        Scene& scene = *editor->GetContextScene();
        const EditorSelection& selection = editor->GetSelection();
        Entity selectedEntity = editor->GetSelectedEntity(); // The active one: the manipulator sits on it
        const bool hovered = IsHovered();

        // Editor gizmos: component icons, camera frustums, light/audio ranges
        SceneGizmos& gizmos = editor->GetGizmos();
        const bool allowIconHover = hovered && !ImGuizmo::IsUsingAny() && !ImGui::IsAnyItemHovered() && !Input::IsMouseButtonPressed(Mouse::ButtonRight) && !mBoxSelecting;
        gizmos.DrawOverlay(scene, selection, editor->GetVisibility(), mCamera.GetViewMatrix(), mCamera.GetProjectionMatrix(), mCamera.GetNearAndFarPlane().x, imageMin, imageSize, allowIconHover);

        // Toolbar
        constexpr float padding = 3.0f;
        ImGui::SetCursorScreenPos(ImVec2(imageMin.x + padding, imageMin.y + padding));
        DrawToolbar(settings, RendererSettingsInspector::FindActiveSettings(scene));

        // Scene name (* = unsaved changes), the running world while playing
        const ViewportManager& viewports = editor->GetViewports();
        const String label = editor->IsPlaying() ? String(editor->IsPaused() ? "RUNTIME (PAUSED)" : "RUNTIME")
                                                 : (editor->GetHistory().IsDirty() ? viewports.GetSceneName() + " *" : viewports.GetSceneName());
        DrawCornerLabel(label.c_str(), imageMin, imageSize);

        // Transform manipulator, one ImGuizmo ID per view so a drag in one view doesn't move the others
        ImGuizmo::PushID(static_cast<int>(GetIndex()));
        ImGuizmo::SetDrawlist();
        ImGuizmo::SetRect(imageMin.x, imageMin.y, imageSize.x, imageSize.y);

        const bool manipulatorActive = selectedEntity && settings.GizmoOperation > 0;
        if(manipulatorActive)
        {
            glm::mat4 cameraView = mCamera.GetViewMatrix();
            glm::mat4 cameraProjection = mCamera.GetProjectionMatrix();
            cameraProjection[1][1] *= -1;

            TransformComponent& transformComponent = selectedEntity.GetComponent<TransformComponent>();
            glm::mat4 transform = transformComponent.GetTransform();
            const glm::mat4 before = transform;

            // Snapping, holding Ctrl inverts the toolbar toggle
            const bool snap = settings.SnapEnabled != Input::IsKeyPressed(Key::LeftControl);
            float snapValue = settings.SnapTranslate;
            if(settings.GizmoOperation == ImGuizmo::OPERATION::ROTATE)
                snapValue = settings.SnapRotate;
            else if(settings.GizmoOperation == ImGuizmo::OPERATION::SCALE)
                snapValue = settings.SnapScale;

            float snapValues[3] = { snapValue, snapValue, snapValue };
            const ImGuizmo::MODE space = settings.GizmoWorldSpace ? ImGuizmo::WORLD : ImGuizmo::LOCAL;
            ImGuizmo::SetGizmoSizeClipSpace(0.15f);
            ImGuizmo::Manipulate(glm::value_ptr(cameraView), glm::value_ptr(cameraProjection), static_cast<ImGuizmo::OPERATION>(settings.GizmoOperation), space, glm::value_ptr(transform), nullptr, snap ? snapValues : nullptr);

            mGizmoInUse = ImGuizmo::IsUsing();
            if(mGizmoInUse && selection.GetCount() > 1)
                ManipulateSelection(scene, before, transform);
            else if(mGizmoInUse)
            {
                RelationshipComponent& relationship = selectedEntity.GetComponent<RelationshipComponent>();
                if(relationship.Parent != entt::null)
                {
                    Entity parentEntity(static_cast<entt::entity>(relationship.Parent), &scene);
                    transform = glm::inverse(parentEntity.GetComponent<TransformComponent>().GetTransform()) * transform;
                }

                glm::vec3 translation, rotation, scale;
                Math::DecomposeTransform(transform, translation, rotation, scale);

                const glm::vec3 deltaRotation = glm::degrees(rotation) - transformComponent.Rotation;
                transformComponent.Position = translation;
                transformComponent.Rotation += deltaRotation;
                transformComponent.Scale = scale;
                transformComponent.MarkDirty();
            }
        }
        else
            mGizmoInUse = false;

        HandleSelectionClick(selectedEntity, manipulatorActive, imageMin, imageSize);
        HandleContextMenu(imageMin, imageSize);
        ImGuizmo::PopID();
    }

    void SceneViewport::HandleContextMenu(const ImVec2& imageMin, const ImVec2& imageSize)
    {
        const ImVec2 mouse = ImGui::GetMousePos();
        if(ImGui::IsMouseClicked(ImGuiMouseButton_Right))
        {
            const bool insideImage = mouse.x >= imageMin.x && mouse.y >= imageMin.y && mouse.x < imageMin.x + imageSize.x && mouse.y < imageMin.y + imageSize.y;
            mContextPending = IsHovered() && insideImage && !ImGui::IsAnyItemHovered() && !ImGui::GetIO().KeyAlt; // Alt + RMB zooms
            mContextPressPos = mouse;
            mContextPressTime = ImGui::GetTime();
            mContextPressCamera = mCamera.GetPosition();
        }
        if(mContextPending && ImGui::IsMouseReleased(ImGuiMouseButton_Right))
        {
            mContextPending = false;
            const float dragX = mouse.x - mContextPressPos.x;
            const float dragY = mouse.y - mContextPressPos.y;
            const bool click = dragX * dragX + dragY * dragY <= CLICK_DRAG_THRESHOLD * CLICK_DRAG_THRESHOLD && ImGui::GetTime() - mContextPressTime < CONTEXT_CLICK_SECONDS &&
                               glm::length(mCamera.GetPosition() - mContextPressCamera) < 1e-4f;
            if(click)
            {
                mContextRay = ScenePicker::ScreenToRay({ mContextPressPos.x, mContextPressPos.y }, { imageMin.x, imageMin.y }, { imageSize.x, imageSize.y }, mCamera.GetViewMatrix(), mCamera.GetProjectionMatrix());
                ImGui::OpenPopup("##SceneViewMenu");
            }
        }

        EditorUI::StyledPopupVars::Push();
        if(ImGui::BeginPopup("##SceneViewMenu"))
        {
            Editor* editor = static_cast<Editor*>(Core::GetClient());
            const bool playing = editor->IsPlaying();
            const bool hasSelection = static_cast<bool>(editor->GetSelectedEntity());
            if(EditorUI::StyledMenuItem("Play From Here", nullptr, nullptr, !playing && !editor->IsEditingPrefab()))
                editor->PlayFromHere();
            EditorUI::ItemHelp("Plays the scene with the primary camera starting where this view looks from. The scene itself is not changed. Also Ctrl+F5");
            EditorUI::StyledSeparator();
            if(EditorUI::StyledMenuItem("Move Selection Here", nullptr, nullptr, hasSelection))
                editor->MoveSelectionTo(mContextRay);
            EditorUI::ItemHelp("Puts the selection on the clicked surface: its geometry rests on it, its rotation stays. Several selected keep their places around the active one");
            if(EditorUI::StyledMenuItem("Drop to Ground", "End", nullptr, hasSelection))
                editor->DropSelectionToGround();
            EditorUI::ItemHelp("Moves the selection straight down until it stands on what is below it");
            EditorUI::EndStyledPopup();
        }
        else
            EditorUI::StyledPopupVars::Pop();
    }

    void SceneViewport::ManipulateSelection(Scene& scene, const glm::mat4& before, const glm::mat4& after)
    {
        if(before == after)
            return;

        // The active entity's change: a move, a turn around it and a scale along its own axes. The other selected trees follow it the same way
        // (their offset from it turned and scaled with it); a plain move only shifts positions, so no rotation drifts in the Inspector
        glm::vec3 beforeScale, afterScale;
        const glm::mat3 beforeAxes = GetAxes(before, beforeScale);
        const glm::mat3 afterAxes = GetAxes(after, afterScale);
        const glm::vec3 ratio = afterScale / glm::max(beforeScale, glm::vec3(1e-6f));
        const bool scaled = glm::any(glm::greaterThan(glm::abs(ratio - 1.0f), glm::vec3(1e-4f)));
        const glm::mat3 turn = afterAxes * glm::transpose(beforeAxes);
        const bool rotated = glm::any(glm::greaterThan(glm::abs(turn[0] - glm::vec3(1.0f, 0.0f, 0.0f)) + glm::abs(turn[1] - glm::vec3(0.0f, 1.0f, 0.0f)), glm::vec3(1e-5f)));
        const glm::vec3 pivotBefore(before[3]);
        const glm::vec3 pivotAfter(after[3]);

        Editor* editor = static_cast<Editor*>(Core::GetClient());
        editor->GetSelectionRoots(mRoots);
        for(Entity root : mRoots)
        {
            TransformComponent& transform = root.GetComponent<TransformComponent>();
            const glm::mat4 world = transform.GetTransform();
            const glm::vec3 position = pivotAfter + afterAxes * (ratio * (glm::transpose(beforeAxes) * (glm::vec3(world[3]) - pivotBefore)));

            const RelationshipComponent& relationship = root.GetComponent<RelationshipComponent>();
            const glm::mat4 parentInverse = relationship.Parent != entt::null ? glm::inverse(Entity(static_cast<entt::entity>(relationship.Parent), &scene).GetComponent<TransformComponent>().GetTransform()) : glm::mat4(1.0f);
            if(rotated)
            {
                glm::vec3 worldScale;
                glm::mat4 turned = glm::mat4(turn * GetAxes(world, worldScale));
                turned[0] *= worldScale.x;
                turned[1] *= worldScale.y;
                turned[2] *= worldScale.z;
                turned[3] = glm::vec4(position, 1.0f);

                glm::vec3 translation, rotation, scale;
                Math::DecomposeTransform(parentInverse * turned, translation, rotation, scale);
                transform.Position = translation;
                transform.Rotation = glm::degrees(rotation);
            }
            else
                transform.Position = glm::vec3(parentInverse * glm::vec4(position, 1.0f));

            if(scaled)
                transform.Scale *= ratio;
            transform.MarkDirty();
        }
        editor->GetHistory().MarkSelectionEdited(); // The undo step compares every selected entity, not only the active one
    }

    void SceneViewport::HandleSelectionClick(Entity selectedEntity, bool manipulatorActive, const ImVec2& imageMin, const ImVec2& imageSize)
    {
        const ImVec2 mouse = ImGui::GetMousePos();
        if(ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            // The manipulator, overlay widgets and Alt (camera orbit) own the press
            const bool insideImage = mouse.x >= imageMin.x && mouse.y >= imageMin.y && mouse.x < imageMin.x + imageSize.x && mouse.y < imageMin.y + imageSize.y;
            const bool manipulatorHovered = manipulatorActive && (ImGuizmo::IsOver() || ImGuizmo::IsUsing());
            mPickPending = IsHovered() && insideImage && !manipulatorHovered && !ImGui::IsAnyItemHovered() && !Input::IsKeyPressed(Key::LeftAlt);
            mPickPressPos = mouse;
            mBoxSelecting = false;
        }

        if(!mPickPending)
            return;

        const float dragX = mouse.x - mPickPressPos.x;
        const float dragY = mouse.y - mPickPressPos.y;
        const bool dragged = dragX * dragX + dragY * dragY > CLICK_DRAG_THRESHOLD * CLICK_DRAG_THRESHOLD;
        if(ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            // Held: past the threshold it becomes a selection box, drawn until the release
            mBoxSelecting = mBoxSelecting || (dragged && !mGizmoInUse);
            if(mBoxSelecting)
            {
                const ImVec2 min(std::min(mPickPressPos.x, mouse.x), std::min(mPickPressPos.y, mouse.y));
                const ImVec2 max(std::max(mPickPressPos.x, mouse.x), std::max(mPickPressPos.y, mouse.y));
                ImDrawList* drawList = ImGui::GetWindowDrawList();
                drawList->PushClipRect(imageMin, ImVec2(imageMin.x + imageSize.x, imageMin.y + imageSize.y), true);
                drawList->AddRectFilled(min, max, EditorUI::ToU32(EditorUI::WithAlpha(EditorUI::Colors::Accent, 0.1f)));
                drawList->AddRect(min, max, EditorUI::ToU32(EditorUI::WithAlpha(EditorUI::Colors::Accent, 0.85f)));
                drawList->PopClipRect();
            }
            return;
        }

        // Released. Ctrl adds or removes, Shift adds, a plain click selects only what is under the cursor
        mPickPending = false;
        Editor* editor = static_cast<Editor*>(Core::GetClient());
        const bool ctrl = ImGui::GetIO().KeyCtrl;
        const bool shift = ImGui::GetIO().KeyShift;
        if(std::exchange(mBoxSelecting, false))
        {
            BoxSelect(*editor->GetContextScene(), mPickPressPos, mouse, imageMin, imageSize, ctrl || shift);
            return;
        }
        if(mGizmoInUse || dragged)
            return;

        Entity picked = editor->GetGizmos().GetHoveredEntity(); // Icons are drawn on top of everything, so they win over the geometry behind them
        if(!picked)
        {
            const PickRay ray = ScenePicker::ScreenToRay({ mouse.x, mouse.y }, { imageMin.x, imageMin.y }, { imageSize.x, imageSize.y }, mCamera.GetViewMatrix(), mCamera.GetProjectionMatrix());
            picked = mPicker.Pick(*editor->GetContextScene(), ray, mCamera.GetViewMatrix(), { mouse.x, mouse.y }, selectedEntity, editor->GetVisibility());
        }

        EditorSelection& selection = editor->GetSelection();
        if(ctrl || shift)
        {
            if(!picked)
                return;
            if(ctrl)
                selection.Toggle(picked);
            else
                selection.Add(picked);
            editor->RevealSelection();
        }
        else if(picked != selectedEntity || selection.GetCount() > 1)
            editor->SelectEntity(picked); // Empty space clears the selection
    }

    void SceneViewport::BoxSelect(Scene& scene, const ImVec2& from, const ImVec2& to, const ImVec2& imageMin, const ImVec2& imageSize, bool additive)
    {
        // Every entity the Scene view shows something of (geometry or an icon) whose point lies in the box. Hidden and locked ones are left out
        Editor* editor = static_cast<Editor*>(Core::GetClient());
        EditorSelection& selection = editor->GetSelection();
        const SceneVisibility& visibility = editor->GetVisibility();
        const bool prefabMode = editor->IsEditingPrefab() && !editor->IsPlaying();
        const ImVec2 min(std::min(from.x, to.x), std::min(from.y, to.y));
        const ImVec2 max(std::max(from.x, to.x), std::max(from.y, to.y));
        const glm::mat4 viewProjection = mCamera.GetProjectionMatrix() * mCamera.GetViewMatrix();

        // Added boxes keep the active entity (the Inspector stays on it)
        selection.SetScene(&scene);
        const Entity active = additive ? selection.GetActive() : Entity();
        if(!additive)
            selection.Clear();

        entt::registry& registry = scene.GetRegistry();
        for(const auto& [handle, transform] : registry.view<TransformComponent>().each())
        {
            if(!registry.any_of<MeshComponent, SpriteRendererComponent, TextComponent, ParticleSystemComponent, CameraComponent, LightComponent, AudioSourceComponent, AudioListenerComponent, EnvironmentComponent>(handle))
                continue;

            const Entity entity(handle, &scene);
            if(!visibility.IsPickable(entity) || (prefabMode && editor->IsPrefabPreviewEntity(registry.get<IDComponent>(handle).ID)))
                continue;

            // Vulkan clip space: y points down like the screen
            const glm::vec4 clip = viewProjection * glm::vec4(GetBoxSelectPoint(registry, handle, transform), 1.0f);
            if(clip.w <= 1e-4f)
                continue; // Behind the camera
            const float x = imageMin.x + (clip.x / clip.w * 0.5f + 0.5f) * imageSize.x;
            const float y = imageMin.y + (clip.y / clip.w * 0.5f + 0.5f) * imageSize.y;
            if(x >= min.x && x <= max.x && y >= min.y && y <= max.y)
                selection.Add(entity);
        }

        if(active)
            selection.Add(active);
        editor->RevealSelection();
    }

    void SceneViewport::DrawToolbar(EditorSettings& settings, RenderSettings* renderSettings)
    {
        struct Tool
        {
            ToolIcon Icon;
            int Operation;
            const char* Tooltip;
        };
        static constexpr Tool sTools[] = {
            { ToolIcon::SELECT, -1, "Select only (Q)" },
            { ToolIcon::MOVE, ImGuizmo::OPERATION::TRANSLATE, "Move (W)" },
            { ToolIcon::ROTATE, ImGuizmo::OPERATION::ROTATE, "Rotate (E)" },
            { ToolIcon::SCALE, ImGuizmo::OPERATION::SCALE, "Scale (R)" },
            { ToolIcon::UNIVERSAL, ImGuizmo::OPERATION::UNIVERSAL, "Move + Rotate + Scale (T)" },
        };
        Editor* editor = static_cast<Editor*>(Core::GetClient());
        Scope<GraphicsRHI>& rhi = Core::GetRenderer()->GetRHI();

        // Highlighted like the selection in the Hierarchy
        auto toggleButton = [](const char* label, bool active, const char* tooltip) -> bool {
            if(active)
            {
                ImGui::PushStyleColor(ImGuiCol_Button, EditorUI::Colors::Selection);
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, EditorUI::Colors::Selection);
                ImGui::PushStyleColor(ImGuiCol_Text, EditorUI::Colors::Ink);
            }
            const bool pressed = ImGui::Button(label);
            if(active)
                ImGui::PopStyleColor(3);
            EditorUI::ItemTooltip(tooltip);
            return pressed;
        };

        ImGui::PushStyleColor(ImGuiCol_Button, EditorUI::Colors::Overlay);
        ImGui::PushStyleColor(ImGuiCol_FrameBg, EditorUI::Colors::Overlay);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, 0.0f));

        // Tool icons, square-ish frame height buttons
        const float frameHeight = ImGui::GetFrameHeight();
        const ImVec2 toolButtonSize(frameHeight * 1.15f, frameHeight);
        for(const Tool& tool : sTools)
        {
            const bool active = settings.GizmoOperation == tool.Operation;
            if(active)
            {
                ImGui::PushStyleColor(ImGuiCol_Button, EditorUI::Colors::Selection);
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, EditorUI::Colors::Selection);
            }

            ImGui::PushID(tool.Operation);
            const ImVec4 tint = active ? EditorUI::Colors::Ink : EditorUI::Colors::Tone85;
            if(GizmoIcons::IconButton("##Tool", rhi->GetImGuiImage(editor->GetToolIcon(tool.Icon)), toolButtonSize, tint, 0.9f))
                settings.GizmoOperation = tool.Operation;
            ImGui::PopID();

            if(active)
                ImGui::PopStyleColor(2);
            EditorUI::ItemTooltip(tool.Tooltip);
            ImGui::SameLine();
        }

        ImGui::SameLine(0.0f, 8.0f);
        if(toggleButton(settings.GizmoWorldSpace ? "World" : "Local", false, "Gizmo space: local / world (X)"))
            settings.GizmoWorldSpace = !settings.GizmoWorldSpace;

        ImGui::SameLine(0.0f, 8.0f);
        if(toggleButton("Snap", settings.SnapEnabled, "Snapping, holding Ctrl inverts it"))
            settings.SnapEnabled = !settings.SnapEnabled;
        ImGui::SameLine();
        if(ImGui::ArrowButton("##SnapSettings", ImGuiDir_Down))
            ImGui::OpenPopup("SnapSettingsPopup");

        ImGui::SameLine(0.0f, 8.0f);
        if(toggleButton("Camera", false, "Scene camera settings"))
            ImGui::OpenPopup("CameraSettingsPopup");

        // Stays lit while a debug view is on: it explains why the scene looks odd
        ImGui::SameLine(0.0f, 8.0f);
        const bool debugViewOn = renderSettings && RendererSettingsInspector::HasDebugViewOn(*renderSettings);
        if(toggleButton("Debug", debugViewOn, "Renderer debug views: shadow cascades, AO, light clusters, LODs, GI"))
            ImGui::OpenPopup("DebugViewsPopup");

        // Isolate (Shift+H) hides most of the scene: the way back stays in sight
        SceneVisibility& visibility = editor->GetVisibility();
        if(visibility.IsIsolating() && !editor->IsPlaying())
        {
            ImGui::SameLine(0.0f, 8.0f);
            if(toggleButton("EXIT ISOLATE", true, "Only the isolated entities and their children show in the Scene views.\nClick or press Shift+H to show everything again"))
                visibility.EndIsolate();
        }

        ImGui::PopStyleVar();
        ImGui::PopStyleColor(2);

        EditorUI::StyledPopupVars::Push();
        if(ImGui::BeginPopup("SnapSettingsPopup"))
        {
            ImGui::SetNextItemWidth(120.0f);
            ImGui::DragFloat("Move", &settings.SnapTranslate, 0.05f, 0.001f, 1000.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::SetNextItemWidth(120.0f);
            ImGui::DragFloat("Rotate (deg)", &settings.SnapRotate, 1.0f, 0.01f, 360.0f, "%.1f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::SetNextItemWidth(120.0f);
            ImGui::DragFloat("Scale", &settings.SnapScale, 0.01f, 0.001f, 100.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::EndPopup();
        }
        if(ImGui::BeginPopup("CameraSettingsPopup"))
        {
            float speed = mCamera.GetCameraSpeed();
            ImGui::SetNextItemWidth(160.0f);
            if(ImGui::SliderFloat("Fly Speed", &speed, 0.0005f, 2.0f, "%.4f", ImGuiSliderFlags_Logarithmic))
                mCamera.SetCameraSpeed(speed);
            ImGui::TextDisabled("RMB + scroll changes it while flying");

            if(ImGui::Button("Reset View"))
                mCamera.SetView(glm::vec3(0.0f), glm::length(glm::vec3(-5.0f, 5.0f, 5.0f)), glm::quarter_pi<float>(), 3.0f * glm::quarter_pi<float>()); // EditorCamera's initial view
            ImGui::SameLine();
            if(ImGui::Button("Top"))
                mCamera.SetView(mCamera.GetFocalPoint(), mCamera.GetDistance(), glm::half_pi<float>() - 0.01f, 0.0f);
            ImGui::SameLine();
            if(ImGui::Button("Front"))
                mCamera.SetView(mCamera.GetFocalPoint(), mCamera.GetDistance(), 0.0f, 0.0f);
            ImGui::SameLine();
            if(ImGui::Button("Side"))
                mCamera.SetView(mCamera.GetFocalPoint(), mCamera.GetDistance(), 0.0f, glm::half_pi<float>());
            ImGui::EndPopup();
        }
        ImGui::SetNextWindowSize(ImVec2(320.0f, 0.0f)); // The table's value column stretches: it needs a width, the height fits the rows
        if(ImGui::BeginPopup("DebugViewsPopup"))
        {
            if(!renderSettings)
                ImGui::TextWrapped("This scene has no active Renderer Settings component. Add one to an entity (the Environment is a good place) to use the debug views.");
            else if(EditorUI::BeginPropertyTable("##DebugViews", 150.0f))
            {
                RendererSettingsInspector::DrawDebugRows(*renderSettings);
                ImGui::EndTable();

                ImGui::BeginDisabled(!debugViewOn);
                if(ImGui::Button("TURN ALL OFF", ImVec2(-FLT_MIN, 0.0f)))
                    RendererSettingsInspector::TurnOffDebugViews(*renderSettings);
                ImGui::EndDisabled();
                ImGui::TextDisabled("Shown in every viewport, never saved");
            }
            ImGui::EndPopup();
        }
        EditorUI::StyledPopupVars::Pop();
    }

} // namespace Surge
