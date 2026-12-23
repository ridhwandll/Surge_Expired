// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/ECS/Scene.hpp"
#include <span>
#include <unordered_set>
#include <utility>

namespace Surge
{
    struct SceneVisibilitySettings;

    /*
     * What the Scene views show of the edited scene, Editor only (Play mode always shows everything):
     * - Hidden (Hierarchy eye, H): not drawn, picked or box selected, nor its children. Lights, sky, GI and audio keep working
     * - Locked (Hierarchy lock): can't be picked or box selected in a Scene view, its children neither. The Hierarchy still selects it
     * - Isolate (Shift+H): only the isolated entities and their children show, until it ends. Entities created meanwhile show too
     * Eye and lock are saved per scene in EditorSettings.json, never in the scene. Drawn hidden entities carry an EditorHiddenComponent,
     * the tag the engine's draw loops skip, refreshed by Update() after a change of the state or of the scene
     */
    class SceneVisibility
    {
    public:
        SceneVisibility() = default;
        ~SceneVisibility() = default;
        SURGE_DISABLE_COPY_AND_MOVE(SceneVisibility);

        // The edited scene with its saved state (null: nothing hidden or locked). Ends Isolate
        void SetScene(Scene* scene, UUID key, const SceneVisibilitySettings* saved);
        Scene* GetScene() const { return mScene; }
        UUID GetKey() const { return mKey; } // The scene's or (Prefab Mode) the prefab's asset ID: where the state is saved
        void Store(SceneVisibilitySettings& out) const;
        bool TakeSaveRequest() { return std::exchange(mSaveRequested, false); } // The eye or a lock changed: write it to the settings

        // Once a frame before the scene renders: tags the hidden entities again when the state, the history or the entity count changed
        void Update(uint64_t historyRevision);

        bool IsEnabled(Entity entity) const { return mScene && entity && entity.GetScene() == mScene; } // Edit mode: entities of the edited scene
        bool IsHidden(Entity entity) const;        // Its own eye
        bool IsLocked(Entity entity) const;        // Its own lock
        bool IsHiddenInScene(Entity entity) const; // Not drawn: hidden itself, by a parent or by Isolate
        bool IsLockedInScene(Entity entity) const; // Locked itself or by a parent
        bool IsPickable(Entity entity) const;      // Scene view clicks and box selection
        bool HasHidden() const { return !mHidden.empty(); }
        bool HasLocked() const { return !mLocked.empty(); }

        void SetHidden(std::span<const Entity> entities, bool hidden);
        void SetLocked(Entity entity, bool locked);
        void ShowAll();
        void UnlockAll();

        void Isolate(std::span<const Entity> entities);
        void EndIsolate();
        bool IsIsolating() const { return mIsolating; }

    private:
        void ApplyTags();

    private:
        Scene* mScene = nullptr;
        UUID mKey = UUID::INVALID;
        std::unordered_set<UUID> mHidden;
        std::unordered_set<UUID> mLocked;
        std::unordered_set<UUID> mIsolateHidden; // Everything outside the isolated trees when Isolate started
        bool mIsolating = false;

        bool mDirty = false;
        bool mSaveRequested = false;
        uint64_t mHistoryRevision = 0;
        size_t mEntityCount = 0;
        Vector<std::pair<entt::entity, bool>> mStack; // ApplyTags' walk: entity, hidden by a parent
    };

} // namespace Surge
