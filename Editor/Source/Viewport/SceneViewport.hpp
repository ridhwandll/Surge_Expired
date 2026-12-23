// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Viewport/EditorViewport.hpp"
#include "Surge/Graphics/Camera/EditorCamera.hpp"
#include "Picking/ScenePicker.hpp"

namespace Surge
{
    struct EditorSettings;
    struct RenderSettings;
    struct ViewportSettings;
    class Entity;

    // Free editor camera with gizmos, the transform manipulator, click and box selection
    class SceneViewport final : public EditorViewport
    {
    public:
        SceneViewport(Uint index, const EditorCamera& camera);

        static void SetupManipulatorStyle(); // ImGuizmo look (global), once at startup

        virtual void OnEvent(Event& e) override;
        virtual void UpdateViewCamera(Scene& scene) override;

        // Before the scene update: only the viewport that owns the mouse interaction moves its camera
        void UpdateCamera(bool ownsInput);

        EditorCamera& GetCamera() { return mCamera; }
        bool IsManipulating() const { return mGizmoInUse; }

        void ApplySettings(const ViewportSettings& settings);
        void CaptureSettings(ViewportSettings& settings) const;

    protected:
        virtual void OnViewportGUI(const ImVec2& imageMin, const ImVec2& imageSize) override;
        virtual bool GetDropTarget(const ImVec2& imageMin, const ImVec2& imageSize, DropTarget& outTarget) override;
        virtual void DrawDropPreview(const ImVec2& imageMin, const ImVec2& imageSize) override;

    private:
        void DrawToolbar(EditorSettings& settings, RenderSettings* renderSettings); // renderSettings: null when the scene has no active Renderer Settings
        void ManipulateSelection(Scene& scene, const glm::mat4& before, const glm::mat4& after); // Several selected: the gizmo moved the active one
        void HandleSelectionClick(Entity selectedEntity, bool manipulatorActive, const ImVec2& imageMin, const ImVec2& imageSize);
        void BoxSelect(Scene& scene, const ImVec2& from, const ImVec2& to, const ImVec2& imageMin, const ImVec2& imageSize, bool additive);
        void HandleContextMenu(const ImVec2& imageMin, const ImVec2& imageSize);

    private:
        EditorCamera mCamera;
        bool mGizmoInUse = false;

        // Click selection, a press only selects when released without dragging. Dragged past 4 pixels it draws a selection box
        ScenePicker mPicker;
        ImVec2 mPickPressPos = { 0.0f, 0.0f };
        bool mPickPending = false;
        bool mBoxSelecting = false;
        Vector<Entity> mRoots; // Scratch: the selection's roots the gizmo moves

        // Right click: the context menu, when the button was let go at once without turning or flying the camera (held, it flies)
        ImVec2 mContextPressPos = { 0.0f, 0.0f };
        glm::vec3 mContextPressCamera = glm::vec3(0.0f);
        double mContextPressTime = 0.0;
        bool mContextPending = false;
        PickRay mContextRay = {}; // Through the clicked point: where Move Selection Here goes

        // An asset dragged over the image: where it would land, ray cast again only when the mouse moves
        DropTarget mDropPreview;
        ImVec2 mDropPreviewMouse = { -1.0f, -1.0f };
        int mDropPreviewFrame = -2;
    };

} // namespace Surge
