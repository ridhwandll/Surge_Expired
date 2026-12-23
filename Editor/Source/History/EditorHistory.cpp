// Copyright (c) - SurgeTechnologies - All rights reserved
#include "History/EditorHistory.hpp"
#include "History/SceneCommands.hpp"
#include "Surge/ECS/Components/Components.hpp"
#include "Asset/SourceIO/SceneSourceIO.hpp"
#include "Prefab/PrefabEditing.hpp"
#include <unordered_map>
#include <utility>

namespace Surge
{
    static const String sEmptyName;

    void EditorHistory::SetScene(Scene* scene)
    {
        Clear();
        mScene = scene;
    }

    void EditorHistory::Clear()
    {
        mCommands.clear();
        mPosition = 0;
        mSavedPosition = 0;
        mRevision++;
        ResetTracking();
    }

    void EditorHistory::Push(Scope<EditorCommand> command)
    {
        FlushTracked();
        PushInternal(std::move(command));
    }

    void EditorHistory::PushApplied(Scope<EditorCommand> command)
    {
        PushInternal(std::move(command));
        ResyncTracked();
    }

    void EditorHistory::PushInternal(Scope<EditorCommand> command)
    {
        // A new edit drops the redo branch, the saved state might have lived there
        if(mSavedPosition > static_cast<int64_t>(mPosition))
            mSavedPosition = -1;

        mCommands.erase(mCommands.begin() + static_cast<std::ptrdiff_t>(mPosition), mCommands.end());  // Kill the redo branch
        mCommands.push_back(std::move(command));                                                       // Append
        mPosition++;
        mRevision++;

        if(mCommands.size() > MAX_STEPS)
        {
            mCommands.erase(mCommands.begin());
            mPosition--;
            if(mSavedPosition >= 0)
                mSavedPosition--; // 0 -> -1: the saved state was the dropped one
        }
    }

    bool EditorHistory::Undo(Vector<UUID>& outSelection)
    {
        if(!mScene)
            return false;

        FlushTracked();
        if(!CanUndo())
            return false;

        mPosition--;
        mRevision++;
        outSelection.clear();
        mCommands[mPosition]->Undo(*mScene, outSelection);
        ResyncTracked();
        return true;
    }

    bool EditorHistory::Redo(Vector<UUID>& outSelection)
    {
        if(!mScene)
            return false;

        FlushTracked();
        if(!CanRedo())
            return false;

        outSelection.clear();
        mCommands[mPosition]->Redo(*mScene, outSelection);
        mPosition++;
        mRevision++;
        ResyncTracked();
        return true;
    }

    bool EditorHistory::JumpTo(size_t position, Vector<UUID>& outSelection)
    {
        if(position > mCommands.size())
            return false;

        bool changed = false;
        while(mPosition > position && Undo(outSelection))
            changed = true;
        while(mPosition < position && Redo(outSelection))
            changed = true;
        return changed;
    }

    const String& EditorHistory::GetUndoName() const
    {
        return CanUndo() ? mCommands[mPosition - 1]->GetName() : sEmptyName;
    }

    const String& EditorHistory::GetRedoName() const
    {
        return CanRedo() ? mCommands[mPosition]->GetName() : sEmptyName;
    }

    void EditorHistory::TrackSelection(const EditorSelection& selection, bool interacting)
    {
        if(!mScene)
            return;

        if(selection.GetRevision() != mTrackedSelection)
        {
            FlushTracked(); // Changes made to the previous selection before the switch
            RebuildTracked(selection);
            mTrackedSelection = selection.GetRevision();
            mWasInteracting = interacting;
            mPendingChecks = 0;
            return;
        }

        if(mTracked.empty())
            return;

        if(interacting)
        {
            mWasInteracting = true;
            return;
        }

        // Check on the frame the interaction ends and on the next one, edits deferred to the frame end (e.g. Remove Component) land in between
        if(mWasInteracting)
        {
            mWasInteracting = false;
            mPendingChecks = 2; 
            // (Rid) Why 2 checks?
            // The user clicks "Remove Component → Rigidbody".The editor doesn't remove it immediately;
            // it queues the removal for the end of the frame, after TrackSelection has already run. So due to deffered deletion, there is 2 checks
        }

        if(mPendingChecks > 0)
        {
            mPendingChecks--;
            FlushTracked();
        }
    }

    void EditorHistory::RebuildTracked(const EditorSelection& selection)
    {
        // Entities still selected keep their snapshot (current: FlushTracked just ran), new ones are serialized now
        std::unordered_map<UUID, size_t> previousIndex;
        previousIndex.reserve(mTracked.size());
        for(size_t i = 0; i < mTracked.size(); i++)
            previousIndex.emplace(mTracked[i].ID, i);
        Vector<TrackedEntity> previous = std::move(mTracked);
        mTracked.clear();
        mSelectionEdited = false;

        const Vector<entt::entity>& entities = selection.GetEntities();
        if(selection.GetScene() != mScene || entities.empty())
            return;

        auto track = [&](entt::entity handle) {
            Entity entity(handle, mScene);
            const UUID id = entity.GetComponent<IDComponent>().ID;
            const auto it = previousIndex.find(id);
            mTracked.push_back({ id, handle, it != previousIndex.end() ? std::move(previous[it->second].State) : SceneSourceIO::EntityToJson(entity) });
        };

        mTracked.reserve(entities.size());
        track(entities.back()); // The active one first
        for(size_t i = 0; i + 1 < entities.size(); i++)
            track(entities[i]);
    }

    // One tracked entity compared with its snapshot: a difference is added to the step and becomes the new snapshot
    static bool RecordChange(UUID id, String& state, Entity entity, Vector<EntityChangeCommand::Change>& outChanges)
    {
        String current = SceneSourceIO::EntityToJson(entity);
        if(current == state)
            return false;

        // Inside a prefab instance the changed fields become overrides (kept when the prefab changes). The instance root holds them:
        // read again when that is this entity, so undo/redo restore the overrides with the values
        if(PrefabEditing::RecordEdit(entity, state, current))
            current = SceneSourceIO::EntityToJson(entity);

        outChanges.push_back({ id, std::move(state), current });
        state = std::move(current);
        return true;
    }

    void EditorHistory::FlushTracked()
    {
        if(mTracked.empty() || !mScene)
            return;

        // The active entity: any panel may have changed it. The others only through a tool that said so (the gizmo), or when the active
        // one's edit is copied to them (the Inspector with several selected). Destroyed ones are skipped: the delete command owns that change
        bool compareOthers = std::exchange(mSelectionEdited, false);
        Vector<EntityChangeCommand::Change> changes;
        TrackedEntity& active = mTracked.front();
        Entity activeEntity = FindTrackedEntity(active);
        if(activeEntity && RecordChange(active.ID, active.State, activeEntity, changes) && !compareOthers && mTracked.size() > 1)
        {
            Vector<Entity> others;
            others.reserve(mTracked.size() - 1);
            for(size_t i = 1; i < mTracked.size(); i++)
            {
                if(Entity other = FindTrackedEntity(mTracked[i]))
                    others.push_back(other);
            }
            SceneEditUtils::CopyChangedFields(changes.front().Before, changes.front().After, others);
            compareOthers = true;
        }

        if(compareOthers)
        {
            for(size_t i = 1; i < mTracked.size(); i++)
            {
                if(Entity other = FindTrackedEntity(mTracked[i]))
                    RecordChange(mTracked[i].ID, mTracked[i].State, other, changes);
            }
        }

        if(!changes.empty())
            PushInternal(CreateScope<EntityChangeCommand>(std::move(changes)));
    }

    void EditorHistory::ResetTracking()
    {
        mTracked.clear();
        mTrackedSelection = 0; // Rebuilt from the selection on the next TrackSelection
        mSelectionEdited = false;
        mWasInteracting = false;
        mPendingChecks = 0;
    }

    void EditorHistory::ResyncTracked()
    {
        // The command might have changed (or recreated) the tracked entities, re-baseline so that is not seen as a new edit
        for(TrackedEntity& tracked : mTracked)
        {
            if(Entity entity = FindTrackedEntity(tracked))
                tracked.State = SceneSourceIO::EntityToJson(entity);
        }
        mSelectionEdited = false;
        mWasInteracting = false;
        mPendingChecks = 0;
    }

    Entity EditorHistory::FindTrackedEntity(TrackedEntity& tracked)
    {
        entt::registry& registry = mScene->GetRegistry();
        if(tracked.Handle != entt::null && registry.valid(tracked.Handle)) // Fast path
        {
            const IDComponent* idComponent = registry.try_get<IDComponent>(tracked.Handle);
            if(idComponent && idComponent->ID == tracked.ID)
                return Entity(tracked.Handle, mScene);
        }

        // Slow path
        Entity entity = mScene->FindEntityByUUID(tracked.ID);
        tracked.Handle = entity ? entity.Raw() : entt::null;
        return entity;
    }

} // namespace Surge
