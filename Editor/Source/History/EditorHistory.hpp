// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Defines.hpp"
#include "Surge/Core/Scope.hpp"
#include "Surge/Core/String.hpp"
#include "Surge/Core/UUID.hpp"
#include "Surge/Core/Vector.hpp"
#include "Surge/ECS/Scene.hpp"
#include "Selection/EditorSelection.hpp"

namespace Surge
{
    // An already applied, reversible scene edit. Undo/Redo append the entities to select afterwards (none clears the selection)
    // Commands only reference entities by UUID: undo/redo recreate entities, so entt handles do not survive
    class EditorCommand
    {
    public:
        explicit EditorCommand(String name)
            : mName(std::move(name)) {}
        virtual ~EditorCommand() = default;

        virtual void Undo(Scene& scene, Vector<UUID>& outSelection) = 0;
        virtual void Redo(Scene& scene, Vector<UUID>& outSelection) = 0;

        const String& GetName() const { return mName; }

    protected:
        String mName;
    };

    /*
     * Scene Undo/Redo (Edit mode only)
     * - Create, delete, duplicate, paste, reparent are pushed explicitly as commands by the Editor
     * - Property edits are picked up automatically: the selected entities are snapshotted (SceneSourceIO::EntityToJson) and when an interaction
     *   ends (mouse released, widget deactivated) the snapshots are compared against the live entities, the differences become one undo step.
     *   Every Inspector field, the gizmo and Add/Remove Component are undoable this way without the widgets knowing about the history,
     *   and a whole drag/typing session merges into a single step
     * - With several selected, an edit of the active entity (the Inspector's) is copied to the others: the fields it changed, in the components
     *   they have too (SceneEditUtils::CopyChangedFields). Only the active entity is compared, unless MarkSelectionEdited() said a tool
     *   (the gizmo) changed them all
     */
    class EditorHistory
    {
    public:
        static constexpr size_t MAX_STEPS = 256;

        EditorHistory() = default;
        ~EditorHistory() = default;
        SURGE_DISABLE_COPY(EditorHistory);

        void SetScene(Scene* scene); // Also clears the history
        void Clear();

        // 'command' must already be applied. Pending tracked changes are committed first so the steps stay in order
        void Push(Scope<EditorCommand> command);
        // For a command applied after FlushTracked(): pushed as is, the tracked entity is re-baselined so its change isn't recorded a second time
        void PushApplied(Scope<EditorCommand> command);

        // Return false when there was nothing to do, outSelection is what to select
        bool Undo(Vector<UUID>& outSelection);
        bool Redo(Vector<UUID>& outSelection);
        bool JumpTo(size_t position, Vector<UUID>& outSelection);

        bool CanUndo() const { return mPosition > 0; }
        bool CanRedo() const { return mPosition < mCommands.size(); }
        const String& GetUndoName() const;
        const String& GetRedoName() const;

        size_t GetPosition() const { return mPosition; }
        size_t GetSize() const { return mCommands.size(); }
        const EditorCommand& GetCommand(size_t index) const { return *mCommands[index]; }

        void MarkSaved() { mSavedPosition = static_cast<int64_t>(mPosition); }
        bool IsDirty() const { return mSavedPosition != static_cast<int64_t>(mPosition); }
        bool IsSavedPosition(size_t position) const { return mSavedPosition == static_cast<int64_t>(position); }
        uint64_t GetRevision() const { return mRevision; } // Never the same again after an edit, undo or redo (the position is: undo, then another edit)

        // Selection tracker, call once per frame (edit mode) after every panel had the chance to modify the selected entities
        void TrackSelection(const EditorSelection& selection, bool interacting);
        void FlushTracked();        // Commits pending changes of the tracked entities right away
        void ResetTracking();       // Forgets the tracked entities without committing (e.g. play mode)
        void MarkSelectionEdited() { mSelectionEdited = true; } // Every selected entity may have changed, not only the active one: the next commit compares them all

    private:
        struct TrackedEntity
        {
            UUID ID;
            entt::entity Handle; // Fast path, validated against ID before use
            String State;        // Serialized snapshot = "before"
        };

        void PushInternal(Scope<EditorCommand> command);
        void ResyncTracked();
        void RebuildTracked(const EditorSelection& selection);
        Entity FindTrackedEntity(TrackedEntity& tracked);

    private:
        Scene* mScene = nullptr;
        Vector<Scope<EditorCommand>> mCommands;
        size_t mPosition = 0; // Position inside mCommands (cursor)
        int64_t mSavedPosition = 0; // -1 when the saved state is no longer reachable (dropped redo branch or trimmed history)
        uint64_t mRevision = 1;

        // Selection tracker
        Vector<TrackedEntity> mTracked;        // (Rid) which entities we're watching, the active one first
        uint64_t mTrackedSelection = 0;        // EditorSelection revision mTracked was built from
        bool mSelectionEdited = false;
        bool mWasInteracting = false;
        int mPendingChecks = 0;
    };

    /*
    * UNDO/REDO system explanation (Rid):
    * mCommands:  [A] [B] [C] [D]
                            ^
                     mPosition = 3
      Applied: [A], [B], [C]      Redoable: [D]

      [0, mPosition) is applied(can be undone) and [mPosition, end) can be redone
      Undo moves the cursor left(mPosition--) and calls mCommands[mPosition]->Undo().
      Redo calls mCommands[mPosition]->Redo() and moves the cursor right(mPosition++).
      CanUndo is mPosition > 0, and CanRedo is mPosition < size.
    */

} // namespace Surge
