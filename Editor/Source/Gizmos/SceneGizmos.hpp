// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/ECS/Scene.hpp"
#include "Gizmos/GizmoIcons.hpp"
#include "Gizmos/GizmoCanvas.hpp"
#include "Surge/Graphics/Camera/CameraSpline.hpp"
#include <glm/glm.hpp>
#include <imgui.h>

namespace Surge
{
    class RuntimeCamera;
    class AnimatorRuntime;
    class EditorSelection;
    class SceneVisibility;
    struct ParticleSystemComponent;
    struct JointComponent;
    struct ClothComponent;

    struct GizmoSettings
    {
        bool ShowIcons = true;
        float IconSize = 30.0f;      // Pixels
        bool ShowWireForAll = false; // Frustums and light/audio ranges for every entity, otherwise only for the selection
        bool ShowCameraFrustums = true;
        bool ShowLightGizmos = true;
        bool ShowAudioGizmos = true;
        bool ShowParticleGizmos = true; // Emitter shapes
        bool ShowColliders = true;
        bool ShowSkeletons = true; // Joint hierarchy of the selected animator
        bool ShowCameraTools = true; // Camera paths, zones and follow rigs
    };

    // Editor-only scene visualization. Component icons and wire gizmos (camera frustums, light and audio ranges) are an ImGui overlay (ImGuizmo)
    class SceneGizmos
    {
    public:
        SceneGizmos() = default;
        ~SceneGizmos() = default;
        SURGE_DISABLE_COPY_AND_MOVE(SceneGizmos);

        void Shutdown();

        // (Rid) Called through Scene::Update(EditorCamera&, editorDraw), editorDraw callback, in Editor.cpp. The selected entities' colliders
        void SubmitSceneDebug(Scene& scene, const EditorSelection& selection);

        // (Rid) Called before ImGuizmo so the manipulator stays on top, in Viewport/SceneViewport.cpp. Entities hidden in the Scene views
        // get no gizmo, locked ones no hover
        void DrawOverlay(Scene& scene, const EditorSelection& selection, const SceneVisibility& visibility, const glm::mat4& view, const glm::mat4& projection, float nearClip,
                         const ImVec2& viewportMin, const ImVec2& viewportSize, bool allowHover);

        // Entity whose icon is under the mouse (nearest one wins), invalid when none. Valid after DrawOverlay() for the current frame
        Entity GetHoveredEntity() const { return mHoveredEntity; }

        void OnSettingsGUI();
        GizmoSettings& GetSettings() { return mSettings; }

    private:
        struct IconCmd
        {
            entt::entity Handle;
            ImVec2 ScreenPos;
            float Depth;
            GizmoIcon Icon;
            ImU32 Tint;
            bool Inactive;
        };

        void DrawCameraFrustum(const glm::mat4& cameraWorld, const RuntimeCamera& camera, ImU32 color, float thickness);
        void DrawDirectionalLight(const glm::vec3& origin, const glm::vec3& direction, ImU32 color, float thickness);
        void DrawSpotLight(const glm::vec3& apex, const glm::vec3& direction, float range, float innerAngle, float outerAngle, ImU32 color, float thickness);
        void DrawParticleShapes(const ParticleSystemComponent& particles, const glm::mat4& world, ImU32 color, float thickness);
        void DrawSkeleton(const AnimatorRuntime& runtime, ImU32 color, float thickness);
        void DrawCapsule(const glm::vec3& center, float radius, float height, ImU32 color, float thickness); // Standing along Y
        void DrawJoints(Scene& scene, entt::entity entity, const JointComponent& joints, float alpha, float thickness);
        void DrawCloth(Scene& scene, entt::entity entity, const ClothComponent& cloth);
        void DrawIcons(Scene& scene, const SceneVisibility& visibility, bool allowHover);
        void DrawCameraTools(Scene& scene, entt::entity activeHandle, bool wireForAll);

        bool IsSelected(entt::entity entity) const;
        bool IsHidden(entt::entity entity) const { return mHidden && mHidden->contains(entity); }

    private:
        GizmoSettings mSettings;
        Vector<IconCmd> mIcons;
        Vector<glm::vec3> mClothPositions; // Scratch
        CameraSpline mPathSpline; // Reused for every drawn camera path: no allocation once it holds the longest one
        Entity mHoveredEntity;

        // Per-overlay state
        GizmoCanvas mCanvas;
        ImDrawList* mDrawList = nullptr;
        const EditorSelection* mSelection = nullptr; // Null when it belongs to another scene
        const entt::sparse_set* mHidden = nullptr;   // EditorHiddenComponent storage, null when nothing is hidden
    };
} // namespace Surge
