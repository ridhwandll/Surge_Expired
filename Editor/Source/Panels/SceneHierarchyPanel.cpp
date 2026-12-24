// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Panels/SceneHierarchyPanel.hpp"
#include "Asset/AssetDatabase.hpp"
#include "Asset/AssetExtensions.hpp"
#include "Surge/Core/Core.hpp"

#include "Surge/Asset/Asset.hpp"
#include "Surge/ECS/Components/Components.hpp"
#include "Surge/ECS/Components/ScriptComponent.hpp"

#include "Utility/EditorUI.hpp"
#include "History/SceneCommands.hpp"
#include "Gizmos/GizmoIcons.hpp"
#include "Panels/ContentBrowserPanel.hpp"
#include "Editor.hpp"
#include "Prefab/PrefabEditing.hpp"
#include "Surge/Utility/Filesystem.hpp"
#include "Surge/Asset/AssetManager.hpp"
#include "Surge/Audio/Audio.hpp"
#include "Surge/Graphics/HighLevel/DefaultMeshes.hpp"
#include "Surge/Graphics/HighLevel/Font.hpp"
#include "Surge/Graphics/HighLevel/Mesh.hpp"
#include "Surge/Graphics/UISystem/UILayout.hpp"
#include "Surge/Graphics/Particles/ParticleEffect.hpp"
#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_stdlib.h>
#include <algorithm>
#include <utility>

namespace Surge
{
    namespace
    {
        namespace Colors = EditorUI::Colors;
        using EditorUI::WithAlpha;
        constexpr ImU32 DROP_INDICATOR = EditorUI::ToU32(Colors::Accent);
        constexpr float ROW_GRADIENT_WIDTH = 0.2f;  // Fraction of the row the type color fades over
        constexpr float ROW_GRADIENT_ALPHA = 0.22f; // Opacity at the left edge
        constexpr float PERSISTENT_STRIPE_ALPHA = 0.16f; // DontDestroyOnLoad roots: amber stripes over the whole row
        constexpr float PERSISTENT_STRIPE_SPACING = 10.0f;
        constexpr float PERSISTENT_STRIPE_THICKNESS = 4.0f;
        constexpr float PERSISTENT_BAR_WIDTH = 3.0f; // Solid edge on the root and every entity of its carried tree
        constexpr float VISIBILITY_SLOT_PADDING = 4.0f; // Eye and lock buttons: the glyph's size + this

        // The DontDestroyOnLoad root e is carried by, if any (the tag counts on roots only)
        NODISCARD Entity FindPersistentRoot(Entity e)
        {
            entt::registry& registry = e.GetScene()->GetRegistry();
            entt::entity root = e.Raw();
            for(Uint parent = registry.get<RelationshipComponent>(root).Parent; parent != RELATIONSHIP_NULL; parent = registry.get<RelationshipComponent>(root).Parent)
                root = static_cast<entt::entity>(parent);

            const DontDestroyOnLoadComponent* tag = registry.try_get<DontDestroyOnLoadComponent>(root);
            return tag && tag->Active ? Entity(root, e.GetScene()) : Entity();
        }

        using GizmoIcons::EntityIcon;
        using GizmoIcons::GetEntityIcon;

        // "t:<keyword>" search tokens, a token matches every keyword it is a prefix of ("t:cam" -> camera)
        struct TypeFilter
        {
            const char* Keyword;
            bool (*Matches)(Entity);
        };

        const TypeFilter sTypeFilters[] = {
            { "camera", [](Entity e) { return e.HasComponent<CameraComponent>(); } },
            { "light", [](Entity e) { return e.HasComponent<LightComponent>(); } },
            { "mesh", [](Entity e) { return e.HasComponent<MeshComponent>(); } },
            { "sprite", [](Entity e) { return e.HasComponent<SpriteRendererComponent>(); } },
            { "text", [](Entity e) { return e.HasComponent<TextComponent>(); } },
            { "audio", [](Entity e) { return e.HasComponent<AudioSourceComponent>() || e.HasComponent<AudioListenerComponent>(); } },
            { "script", [](Entity e) { return e.HasComponent<ScriptComponent>(); } },
            { "canvas", [](Entity e) { return e.HasComponent<UICanvasComponent>(); } },
            { "ui", [](Entity e) { return e.HasComponent<UICanvasComponent>(); } },
            { "environment", [](Entity e) { return e.HasComponent<EnvironmentComponent>(); } },
            { "rendersettings", [](Entity e) { return e.HasComponent<RendererSettingsComponent>(); } },
            { "particles", [](Entity e) { return e.HasComponent<ParticleSystemComponent>(); } },
            { "animator", [](Entity e) { return e.HasComponent<AnimatorComponent>(); } },
            { "bone", [](Entity e) { return e.HasComponent<BoneAttachmentComponent>(); } },
            { "rigidbody", [](Entity e) { return e.HasComponent<RigidbodyComponent>(); } },
            { "character", [](Entity e) { return e.HasComponent<CharacterControllerComponent>(); } },
            { "joint", [](Entity e) { return e.HasComponent<JointComponent>(); } },
            { "cloth", [](Entity e) { return e.HasComponent<ClothComponent>(); } },
            { "collider", [](Entity e) {
                  return e.HasComponent<BoxColliderComponent>() || e.HasComponent<SphereColliderComponent>() || e.HasComponent<CapsuleColliderComponent>() ||
                         e.HasComponent<CylinderColliderComponent>() || e.HasComponent<ConvexColliderComponent>() || e.HasComponent<MeshColliderComponent>();
              } },
        };

        void ToLower(String& str)
        {
            std::transform(str.begin(), str.end(), str.begin(), [](char c) { return static_cast<char>(::tolower(static_cast<unsigned char>(c))); });
        }

        bool IsCreatableAsset(AssetID id)
        {
            switch(Core::GetAssetManager()->GetMetadata(id).Type)
            {
                case AssetType::MESH:
                case AssetType::TEXTURE2D:
                case AssetType::AUDIO:
                case AssetType::FONT:
                case AssetType::UI_LAYOUT:
                case AssetType::PARTICLE_EFFECT:
                case AssetType::PREFAB: return true;
                default: return false;
            }
        }

        // Selecting brings a docked Inspector tab to the front without taking the keyboard focus away from the Hierarchy (arrow keys, F2)
        void ShowInspectorTab()
        {
            ImGuiWindow* inspector = ImGui::FindWindowByName(PanelCodeToString(PanelCode::Inspector));
            ImGuiWindow* hierarchy = ImGui::GetCurrentWindow()->RootWindow;
            if(inspector && inspector->DockNode && inspector->DockNode->TabBar && inspector->DockNode != hierarchy->DockNode)
                inspector->DockNode->TabBar->NextSelectedTabId = inspector->TabId;
        }
    } // namespace

    void SceneHierarchyPanel::Init(void*)
    {
        mCode = GetStaticCode();
        mSceneContext = nullptr;
    }

    void SceneHierarchyPanel::OnEvent(Event&)
    {
        // Delete/Duplicate/Copy/Paste shortcuts live in Editor::HandleShortcuts (they go through the undo history)
    }

    void SceneHierarchyPanel::Render(bool* show)
    {
        if(!*show || !mSceneContext)
            return;

        ImGui::PushStyleColor(ImGuiCol_HeaderHovered, WithAlpha(Colors::Ink, 0.06f));
        ImGui::PushStyleColor(ImGuiCol_HeaderActive, WithAlpha(Colors::Ink, 0.1f));

        mHierarchyFocused = false;
        mHierarchyHovered = false;
        if(ImGui::Begin(PanelCodeToString(mCode), show))
        {
            Editor* editor = static_cast<Editor*>(Core::GetClient());
            mHierarchyHovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows);
            mHierarchyFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);

            const Entity active = editor->GetSelectedEntity();
            if(!mRenamingEntity || mRenamingEntity != active)
                mRenamingEntity = {}; // Selection moved on, or the entity is gone

            const bool typing = ImGui::GetIO().WantTextInput;
            if((mHierarchyFocused || mHierarchyHovered) && !typing)
            {
                if(active && !mRenamingEntity && ImGui::IsKeyPressed(ImGuiKey_F2, false))
                    StartRename(active);
                if(ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_F, false))
                    mFocusSearch = true;
            }

            DrawToolbar();
            UpdateSearch();
            const bool searching = IsSearching();

            mRoots.clear();
            const bool prefabMode = editor->IsEditingPrefab() && !editor->IsPlaying();
            mSceneContext->GetRegistry().each([&](entt::entity entity) {
                const RelationshipComponent* rel = mSceneContext->GetRegistry().try_get<RelationshipComponent>(entity);
                if(!rel || rel->Parent != entt::null || (searching && !mSearchVisible.contains(entity)))
                    return;
                if(prefabMode && editor->IsPrefabPreviewEntity(mSceneContext->GetRegistry().get<IDComponent>(entity).ID))
                    return; // Prefab Mode's light/environment
                mRoots.push_back(entity);
            });

            // The tree scrolls on its own, the toolbar stays. Arrow keys drive the selection, not ImGui's nav cursor
            mVisibleRows.clear();
            if(ImGui::BeginChild("##HierarchyTree", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None, ImGuiWindowFlags_NoNavInputs))
            {
                ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4.0f, 4.0f));
                ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(4.0f, 0.0f));

                // Search results keep their own open state, clearing the search brings the tree back as it was
                ImGui::PushID(searching ? "Search" : "Tree");
                if(ImGui::BeginTable("##HierarchyTable", 1, ImGuiTableFlags_None))
                {
                    for(entt::entity root : mRoots)
                    {
                        if(mSceneContext->GetRegistry().valid(root))
                            DrawEntityNode(Entity(root, mSceneContext), false);
                    }
                    ImGui::EndTable();
                }
                ImGui::PopID();
                ImGui::PopStyleVar(3);

                if(mRoots.empty())
                {
                    ImGui::Spacing();
                    ImGui::PushTextWrapPos(0.0f);
                    if(searching)
                        ImGui::TextDisabled("No entity matches \"%s\"", mSearchBuffer.c_str());
                    else
                        ImGui::TextDisabled("Seems like this scene is as empty as your brain\nPress + or right click here to create an entity");
                    ImGui::PopTextWrapPos();
                }

                // Empty space below the tree: deselect, context menu, drop to move to the root level / create from an asset
                const ImVec2 emptySpace = ImGui::GetContentRegionAvail();
                if(emptySpace.y > 0.0f && emptySpace.x > 0.0f)
                {
                    ImGui::InvisibleButton("##EmptySpace", emptySpace);
                    if(ImGui::IsItemClicked(ImGuiMouseButton_Left) && !ImGui::GetIO().KeyCtrl && !ImGui::GetIO().KeyShift)
                        Select({}, false);
                    if(ImGui::IsItemClicked(ImGuiMouseButton_Right))
                        mOpenSpacePopup = true;
                    AcceptDrop({}, ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), 0.0f, false);
                }
            }
            ImGui::EndChild();

            // A press whose row was gone at the release (collapsed, scrolled away) must not select it at a later release
            if(!ImGui::IsMouseDown(ImGuiMouseButton_Left))
                mPressedEntity = entt::null;

            // Every row is listed now: a Shift+click can select the rows in between
            if(mPendingClick.Handle != entt::null)
            {
                ApplyClick(std::exchange(mPendingClick, {}));
                ShowInspectorTab();
            }

            // State requested for this frame was consumed by the rows, what the code below asks for applies next frame
            mRevealSelection = false;
            mOpenRequests.clear();
            mSetAllOpen = -1;
            mExpandSubtree = std::exchange(mNextExpandSubtree, entt::null);

            // Popups live in the panel's ID scope, the ADD button and the tree's empty space open the same ones
            if(mOpenCreatePopup)
                ImGui::OpenPopup("##CreateEntity");
            if(mOpenSpacePopup)
                ImGui::OpenPopup("##HierarchySpace");
            mOpenCreatePopup = mOpenSpacePopup = false;

            EditorUI::StyledPopupVars::Push();
            if(ImGui::BeginPopup("##CreateEntity"))
            {
                DrawCreateMenu({});
                EditorUI::EndStyledPopup();
            }
            else
                EditorUI::StyledPopupVars::Pop();

            EditorUI::StyledPopupVars::Push();
            if(ImGui::BeginPopup("##HierarchySpace"))
            {
                if(EditorUI::StyledMenuItem("Paste", "Ctrl+V", nullptr, editor->HasEntityInClipboard() && !editor->IsPlaying()))
                    Core::AddFrameEndCallback([editor]() { editor->PasteEntities(); });
                if(EditorUI::StyledMenuItem("Select All", "Ctrl+A"))
                    editor->SelectAll();
                EditorUI::StyledSeparator();

                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4.0f, 4.0f));
                if(ImGui::BeginMenu("Create"))
                {
                    DrawCreateMenu({});
                    ImGui::EndMenu();
                }
                ImGui::PopStyleVar();
                EditorUI::StyledSeparator();

                if(EditorUI::StyledMenuItem("Expand All"))
                    mSetAllOpen = 1;
                if(EditorUI::StyledMenuItem("Collapse All"))
                    mSetAllOpen = 0;

                // Scene view visibility (edit mode)
                SceneVisibility& visibility = editor->GetVisibility();
                if(!editor->IsPlaying() && (visibility.HasHidden() || visibility.HasLocked() || visibility.IsIsolating()))
                {
                    EditorUI::StyledSeparator();
                    if(EditorUI::StyledMenuItem("Show All", "Alt+H", nullptr, visibility.HasHidden() || visibility.IsIsolating()))
                        visibility.ShowAll();
                    if(EditorUI::StyledMenuItem("Unlock All", nullptr, nullptr, visibility.HasLocked()))
                        visibility.UnlockAll();
                }
                EditorUI::EndStyledPopup();
            }
            else
                EditorUI::StyledPopupVars::Pop();

            HandleKeyboardNavigation();
            ApplyPendingEdits();
        }
        ImGui::End();
        ImGui::PopStyleColor(2);
    }

    void SceneHierarchyPanel::DrawToolbar()
    {
        Editor* editor = static_cast<Editor*>(Core::GetClient());

        // Prefab Mode: what is edited, and the way back to the scene
        const bool prefabMode = editor->IsEditingPrefab() && !editor->IsPlaying();
        if(prefabMode)
        {
            const float backWidth = ImGui::CalcTextSize("BACK").x + ImGui::GetStyle().FramePadding.x * 2.0f + 8.0f;
            ImGui::PushStyleColor(ImGuiCol_Button, WithAlpha(Colors::Asset::Prefab, 0.25f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, WithAlpha(Colors::Asset::Prefab, 0.4f));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, WithAlpha(Colors::Asset::Prefab, 0.55f));
            if(ImGui::Button("BACK", ImVec2(backWidth, 0.0f)))
                Core::AddFrameEndCallback([editor]() { editor->ClosePrefab(); });
            ImGui::PopStyleColor(3);
            ImGui::SameLine();
            if(ImGui::Button("SAVE"))
                Core::AddFrameEndCallback([editor]() { editor->SavePrefab(); });
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
        }

        // Scene name, play state and entity count
        {
            const String title = std::format("{}{}", mSceneContext->GetName(), GetExtensionFromAssetType(prefabMode ? AssetType::PREFAB : AssetType::SCENE));
            const float lineStart = ImGui::GetCursorPosX();
            const float right = lineStart + ImGui::GetContentRegionAvail().x;
            {
                EditorUI::ScopedBoldFont font;
                if(prefabMode)
                    ImGui::TextColored(Colors::Asset::Prefab, "%s", title.c_str());
                else
                    ImGui::TextUnformatted(title.c_str());
            }

            // Prefab Mode's hidden preview light/environment aren't counted, like they aren't listed
            const size_t entityCount = mSceneContext->GetRegistry().alive() - (prefabMode ? editor->GetPrefabPreviewEntityCount() : 0);
            const String count = std::format("{} {}", entityCount, entityCount == 1 ? "entity" : "entities");
            const char* playState = editor->IsPlaying() ? "PLAYING" : nullptr;
            const float countWidth = ImGui::CalcTextSize(count.c_str()).x;
            const float playWidth = playState ? ImGui::CalcTextSize(playState).x + ImGui::GetStyle().ItemSpacing.x : 0.0f;
            ImGui::SameLine(glm::max(right - countWidth - playWidth, lineStart + ImGui::GetItemRectSize().x + 8.0f));
            if(playState)
            {
                ImGui::TextColored(Colors::Accent, "%s", playState);
                ImGui::SameLine();
            }
            ImGui::TextDisabled("%s", count.c_str());
        }

        // Search + ADD
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 2.0f);
        {
            const float addButtonSize = ImGui::GetFrameHeight();

            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - addButtonSize - ImGui::GetStyle().ItemSpacing.x);
            if(mFocusSearch)
            {
                ImGui::SetKeyboardFocusHere();
                mFocusSearch = false;
            }
            ImGui::InputTextWithHint("##Search", "Search...  (t:mesh, t:light)", &mSearchBuffer, ImGuiInputTextFlags_EscapeClearsAll);
            EditorUI::DelayedToolTip("...");

            ImGui::SameLine();
            if(GizmoIcons::IconButton("##Add", GizmoIcon::ADD, ImVec2(addButtonSize, addButtonSize), Colors::Text))
                mOpenCreatePopup = true;
            EditorUI::DelayedToolTip("Create entity");
        }
        ImGui::PopStyleVar();
        ImGui::Spacing();
    }

    void SceneHierarchyPanel::DrawCreateMenu(Entity parent)
    {
        auto item = [&](const char* label, CreateKind kind, const char* defaultMesh = nullptr) {
            if(EditorUI::StyledMenuItem(label))
                mPendingCreate = { .Kind = kind, .Parent = parent, .DefaultMesh = defaultMesh, .Asset = {} };
        };

        item("Empty Entity", CreateKind::EMPTY);

        EditorUI::StyledSeparator();
        EditorUI::MenuHeader("RENDERING");
        item("Camera", CreateKind::CAMERA);
        item("Sprite Renderer", CreateKind::SPRITE);
        item("Particle System", CreateKind::PARTICLE_SYSTEM);

        EditorUI::StyledSeparator();
        EditorUI::MenuHeader("3D PRIMITIVES");
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4.0f, 4.0f));
        if(ImGui::BeginMenu("Meshes"))
        {
            item("Empty Mesh", CreateKind::MESH);
            item("Cube", CreateKind::MESH, DefaultMesh::CUBE);
            item("Sphere", CreateKind::MESH, DefaultMesh::SPHERE);
            item("Bean", CreateKind::MESH, DefaultMesh::BEAN);
            item("Cone", CreateKind::MESH, DefaultMesh::CONE);
            item("Cylinder", CreateKind::MESH, DefaultMesh::CYLINDER);
            item("Torus", CreateKind::MESH, DefaultMesh::TORUS);
            item("Plane", CreateKind::MESH, DefaultMesh::PLANE);
            ImGui::EndMenu();
        }
        ImGui::PopStyleVar();

        EditorUI::StyledSeparator();
        EditorUI::MenuHeader("WORLD & UI");
        item("Environment", CreateKind::ENVIRONMENT);
        item("GI Volume", CreateKind::GI_VOLUME);
        item("Directional Light", CreateKind::DIRECTIONAL_LIGHT);
        item("Point Light", CreateKind::POINT_LIGHT);
        item("Spot Light", CreateKind::SPOT_LIGHT);
        item("Text", CreateKind::TEXT);
        item("UI Canvas", CreateKind::UI_CANVAS);
        item("Audio Source", CreateKind::AUDIO_SOURCE);
        item("Audio Listener", CreateKind::AUDIO_LISTENER);
    }

    void SceneHierarchyPanel::DrawEntityNode(Entity e, bool forceOpen)
    {
        const entt::entity handle = e.Raw();
        const RelationshipComponent& rel = e.GetComponent<RelationshipComponent>();
        const bool searching = IsSearching();

        // Children shown in this mode: all of them, or only those leading to a search match
        bool hasChildren = false;
        for(entt::entity child = static_cast<entt::entity>(rel.FirstChild); child != entt::null && !hasChildren;
            child = static_cast<entt::entity>(mSceneContext->GetRegistry().get<RelationshipComponent>(child).NextSibling))
            hasChildren = !searching || mSearchVisible.contains(child);

        Editor* editor = static_cast<Editor*>(Core::GetClient());
        const EditorSelection& selection = editor->GetSelection();
        const Entity active = selection.GetActive();
        const bool isSelected = selection.Contains(e);
        const bool isRenaming = mRenamingEntity == e;
        const bool hasVisibilityButtons = !editor->IsPlaying() && editor->GetVisibility().IsEnabled(e);

        // Overlap: the rename field and the eye/lock buttons sit on top of the row
        ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanFullWidth | ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_FramePadding | ImGuiTreeNodeFlags_DrawLinesFull | ImGuiTreeNodeFlags_AllowOverlap;
        if(isSelected)
            flags |= ImGuiTreeNodeFlags_Selected;
        if(!hasChildren)
            flags |= ImGuiTreeNodeFlags_Leaf;

        // Row first: SetNextItemOpen() is ignored while SkipItems is set, which BeginTable()/TableNextRow() do until TableNextColumn() (the first row lost it)
        ImGui::TableNextRow();
        ImGui::TableNextColumn();

        // Last call wins: search default < reveal < explicit requests < expand/collapse all
        if(hasChildren)
        {
            if(searching && mSearchChanged)
                ImGui::SetNextItemOpen(true);
            if(mRevealSelection && active && active != e && SceneEditUtils::IsDescendantOf(active, e))
                ImGui::SetNextItemOpen(true);
            for(const auto& [entity, open] : mOpenRequests)
            {
                if(entity == handle)
                    ImGui::SetNextItemOpen(open);
            }
            forceOpen = forceOpen || handle == mExpandSubtree;
            if(forceOpen || mSetAllOpen >= 0)
                ImGui::SetNextItemOpen(forceOpen || mSetAllOpen == 1);
        }

        const float labelX = ImGui::GetCursorScreenPos().x + ImGui::GetTreeNodeToLabelSpacing();
        ImGui::PushStyleColor(ImGuiCol_Header, Colors::Selection);
        if(isSelected)
        {
            ImGui::PushStyleColor(ImGuiCol_HeaderHovered, Colors::Selection);
            ImGui::PushStyleColor(ImGuiCol_HeaderActive, Colors::Selection);
        }
        // The item flag too: the tree node flag only reaches its own press logic, IsItemHovered/Clicked would still see the row under the buttons
        ImGui::SetNextItemAllowOverlap();
        const bool opened = ImGui::TreeNodeEx(reinterpret_cast<void*>(static_cast<uint64_t>(static_cast<Uint>(handle))), flags, "%s", ""); // Label drawn below, with the icon
        ImGui::PopStyleColor(isSelected ? 3 : 1);

        const ImVec2 rowMin = ImGui::GetItemRectMin();
        const ImVec2 rowMax = ImGui::GetItemRectMax();
        const float buttonsWidth = hasVisibilityButtons ? (ImGui::GetFontSize() + VISIBILITY_SLOT_PADDING) * 2.0f : 0.0f;

        // Read before the drag & drop source opens its tooltip window.
        // Selected on release, not on press: dragging a row onto an Inspector field must not switch the Inspector to the dragged entity.
        // The release, not the item's deactivation: ImGui's tree nodes don't activate while Ctrl or Shift is held (left to its own multi-select API)
        const ImGuiIO& io = ImGui::GetIO();
        if(ImGui::IsItemClicked(ImGuiMouseButton_Left))
            mPressedEntity = ImGui::IsItemToggledOpen() ? entt::null : handle;
        bool clicked = false;
        if(mPressedEntity == handle && ImGui::IsMouseReleased(ImGuiMouseButton_Left))
        {
            clicked = !ImGui::IsMouseDragPastThreshold(ImGuiMouseButton_Left);
            mPressedEntity = entt::null;
        }
        const bool doubleClicked = ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);

        mVisibleRows.push_back({ handle, static_cast<entt::entity>(rel.Parent), hasChildren, opened });

        if(e == active && mRevealSelection)
            ImGui::ScrollToItem(ImGuiScrollFlags_KeepVisibleEdgeY);

        DrawRowContents(e, rowMin, rowMax, labelX, isSelected, isRenaming, buttonsWidth);

        // Dragging one of several selected rows moves them all, an unselected row moves alone
        if(!isRenaming && ImGui::BeginDragDropSource())
        {
            ImGui::SetDragDropPayload(IMGUI_ENTITY_PAYLOAD, &handle, sizeof(entt::entity));
            if(isSelected && selection.GetCount() > 1)
                ImGui::Text("Move %zu entities", selection.GetCount());
            else
                ImGui::Text("Move %s", e.GetComponent<NameComponent>().Name.c_str());
            ImGui::EndDragDropSource();
        }
        AcceptDrop(e, rowMin, rowMax, labelX, opened && hasChildren);

        if(clicked)
            mPendingClick = { .Handle = handle, .Ctrl = io.KeyCtrl, .Shift = io.KeyShift };
        if(doubleClicked && !isRenaming)
            editor->FocusEntity(e);

        DrawEntityContextMenu(e); // Right after the row: it opens on the last item
        if(hasVisibilityButtons && !isRenaming)
            DrawVisibilityButtons(e, rowMin, rowMax, isSelected);

        if(isRenaming)
            DrawRenameField(e, ImVec2(labelX + ImGui::GetFontSize() + 1.0f, rowMin.y));

        if(opened)
        {
            for(entt::entity child = static_cast<entt::entity>(e.GetComponent<RelationshipComponent>().FirstChild); child != entt::null;)
            {
                // Next sibling read first: nothing below relinks, but keep the walk independent of the child's row
                const entt::entity next = static_cast<entt::entity>(mSceneContext->GetRegistry().get<RelationshipComponent>(child).NextSibling);
                if(!searching || mSearchVisible.contains(child))
                    DrawEntityNode(Entity(child, mSceneContext), forceOpen);
                child = next;
            }
            ImGui::TreePop();
        }
    }

    void SceneHierarchyPanel::DrawRowContents(Entity e, const ImVec2& rowMin, const ImVec2& rowMax, float labelX, bool isSelected, bool isRenaming, float buttonsWidth)
    {
        ImDrawList* drawList = ImGui::GetWindowDrawList();
        const float fontSize = ImGui::GetFontSize();
        const float centerY = (rowMin.y + rowMax.y) * 0.5f;

        const EntityIcon icon = GetEntityIcon(e);

        // Row background: the type color fading out from the left edge (instead of alternating table row colors)
        {
            const float gradientEnd = rowMin.x + (rowMax.x - rowMin.x) * ROW_GRADIENT_WIDTH;
            const ImU32 left = WithAlpha(icon.Color, ROW_GRADIENT_ALPHA);
            const ImU32 right = WithAlpha(icon.Color, 0.0f);
            EditorUI::AddHorizontalGradient(drawList, rowMin, ImVec2(gradientEnd, rowMax.y), left, right);
        }

        // DontDestroyOnLoad: the root striped with an amber edge, the tree it carries through Scene.Load the same edge
        const Entity persistentRoot = FindPersistentRoot(e);
        const bool isPersistentRoot = persistentRoot == e;
        if(persistentRoot)
        {
            if(isPersistentRoot)
                EditorUI::AddDiagonalStripes(drawList, rowMin, rowMax, EditorUI::ToU32(WithAlpha(Colors::Tone96, PERSISTENT_STRIPE_ALPHA)), PERSISTENT_STRIPE_SPACING, PERSISTENT_STRIPE_THICKNESS);
            drawList->AddRectFilled(rowMin, ImVec2(rowMin.x + PERSISTENT_BAR_WIDTH, rowMax.y), EditorUI::ToU32(Colors::Accent));
        }

        // Type icon
        const ImU32 background = isSelected ? ImGui::GetColorU32(Colors::Selection) : ImGui::GetColorU32(ImGuiCol_WindowBg);
        GizmoIcons::DrawGlyph(drawList, ImVec2(labelX + fontSize * 0.5f, centerY), fontSize * 0.86f, icon.Icon, isSelected ? EditorUI::ToU32(Colors::Tone96) : icon.Color, background);

        // Script indicator on the right edge, left of the eye and lock buttons
        const float rightEdge = rowMax.x - buttonsWidth;
        float textClipX = rightEdge - 4.0f;
        if(const ScriptComponent* scripts = e.TryGetComponent<ScriptComponent>(); scripts && !scripts->Scripts.empty())
        {
            const ImVec2 center(rightEdge - fontSize * 0.5f - 6.0f, centerY);
            GizmoIcons::DrawGlyph(drawList, center, fontSize * 0.72f, GizmoIcon::SCRIPT, isSelected ? EditorUI::ToU32(Colors::Tone96) : ImGui::GetColorU32(ImGuiCol_TextDisabled), background);
            textClipX = center.x - fontSize * 0.5f - 4.0f;

            const ImVec2 half(fontSize * 0.5f, fontSize * 0.5f);
            if(ImGui::IsMouseHoveringRect(ImVec2(center.x - half.x, center.y - half.y), ImVec2(center.x + half.x, center.y + half.y)) && !ImGui::GetDragDropPayload())
                ImGui::SetTooltip("%zu script%s", scripts->Scripts.size(), scripts->Scripts.size() == 1 ? "" : "s");
        }

        if(isRenaming)
            return; // The rename field takes the label's place

        const String& name = e.GetComponent<NameComponent>().Name;
        const ImVec2 textPos(labelX + fontSize + 5.0f, centerY - fontSize * 0.5f);
        const ImVec4 clip(rowMin.x, rowMin.y, textClipX, rowMax.y);

        ImFont* font = isSelected ? EditorUI::BoldFont() : ImGui::GetFont();
        ImU32 textColor = isSelected ? EditorUI::ToU32(Colors::Tone96) : ImGui::GetColorU32(ImGuiCol_Text);

        // Prefab instances: the root in the prefab color, its prefab entities a bit dimmer (entities added on the instance stay plain).
        // Hidden in the Scene views: dimmed
        Editor* editor = static_cast<Editor*>(Core::GetClient());
        if(!isSelected && !editor->IsPlaying())
        {
            const PrefabEditing::InstanceInfo prefab = PrefabEditing::Describe(e);
            if(prefab.Root && !prefab.Asset)
                textColor = EditorUI::ToU32(Colors::Error); // The prefab is missing
            else if(prefab.Root && (prefab.IsRoot || prefab.Source.IsValid()))
                textColor = EditorUI::ToU32(Colors::Asset::Prefab);
            if(editor->GetVisibility().IsHiddenInScene(e))
                textColor = ImGui::GetColorU32(ImGuiCol_TextDisabled);
        }

        if(IsSearching())
        {
            const auto it = mSearchVisible.find(e.Raw());
            const bool isMatch = it != mSearchVisible.end() && it->second;
            if(!isMatch && !isSelected)
                textColor = ImGui::GetColorU32(ImGuiCol_TextDisabled); // Only here to show where a match lives

            // Highlight the matched part of the name (lower casing keeps the byte offsets)
            if(isMatch && !mSearchName.empty())
            {
                String lowered = name;
                ToLower(lowered);
                const size_t start = lowered.find(mSearchName);
                if(start != String::npos)
                {
                    const float before = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, name.c_str(), name.c_str() + start).x;
                    const float width = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, name.c_str() + start, name.c_str() + start + mSearchName.size()).x;
                    drawList->AddRectFilled(ImVec2(textPos.x + before - 1.0f, rowMin.y + 3.0f), ImVec2(textPos.x + before + width + 1.0f, rowMax.y - 3.0f), EditorUI::ToU32(WithAlpha(Colors::Accent, 90.0f / 255.0f)), 2.0f);
                }
            }
        }

        drawList->AddText(font, fontSize, textPos, textColor, name.c_str(), nullptr, 0.0f, &clip);
    }

    void SceneHierarchyPanel::GetGroup(Entity e, Vector<Entity>& outGroup) const
    {
        outGroup.clear();
        const EditorSelection& selection = static_cast<Editor*>(Core::GetClient())->GetSelection();
        if(selection.GetCount() > 1 && selection.Contains(e))
            selection.GetRoots(outGroup);
        else if(e)
            outGroup.push_back(e);
    }

    void SceneHierarchyPanel::ApplyClick(const ClickRequest& click)
    {
        if(!mSceneContext->GetRegistry().valid(click.Handle))
            return;

        EditorSelection& selection = static_cast<Editor*>(Core::GetClient())->GetSelection();
        const Entity clicked(click.Handle, mSceneContext);

        // Shift: every listed row from the anchor to the clicked one (Ctrl+Shift adds them), the clicked one active. The anchor stays
        if(click.Shift && mRangeAnchor != entt::null)
        {
            const auto findRow = [this](entt::entity handle) {
                return std::find_if(mVisibleRows.begin(), mVisibleRows.end(), [handle](const VisibleRow& row) { return row.Handle == handle; });
            };
            const auto anchor = findRow(mRangeAnchor);
            const auto target = findRow(click.Handle);
            if(anchor != mVisibleRows.end() && target != mVisibleRows.end())
            {
                if(!click.Ctrl)
                    selection.Clear();
                for(auto row = std::min(anchor, target); row != std::max(anchor, target) + 1; ++row)
                    selection.Add(Entity(row->Handle, mSceneContext));
                selection.Add(clicked);
                return;
            }
        }

        if(click.Ctrl)
            selection.Toggle(clicked);
        else if(click.Shift)
            selection.Add(clicked);
        else
            selection.Select(clicked);
        mRangeAnchor = click.Handle;
    }

    void SceneHierarchyPanel::DrawVisibilityButtons(Entity e, const ImVec2& rowMin, const ImVec2& rowMax, bool isSelected)
    {
        // Shown while the row is hovered, and always when the state is set (own: bright, from a parent or Isolate: dimmed).
        // Hovered also while a button is held (an active item blocks plain window hover): a button gone mid click loses the click
        SceneVisibility& visibility = static_cast<Editor*>(Core::GetClient())->GetVisibility();
        const bool hidden = visibility.IsHidden(e);
        const bool locked = visibility.IsLocked(e);
        const bool hiddenInScene = visibility.IsHiddenInScene(e);
        const bool lockedInScene = visibility.IsLockedInScene(e);
        const bool rowHovered = !ImGui::GetDragDropPayload() && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && ImGui::IsMouseHoveringRect(rowMin, rowMax);
        if(!rowHovered && !hiddenInScene && !lockedInScene)
            return;

        const float fontSize = ImGui::GetFontSize();
        const float slot = fontSize + VISIBILITY_SLOT_PADDING;
        const float centerY = (rowMin.y + rowMax.y) * 0.5f;
        ImDrawList* drawList = ImGui::GetWindowDrawList();
        const ImU32 background = isSelected ? ImGui::GetColorU32(Colors::Selection) : ImGui::GetColorU32(ImGuiCol_WindowBg);
        const ImU32 bright = isSelected ? EditorUI::ToU32(Colors::Tone96) : ImGui::GetColorU32(ImGuiCol_Text);
        const ImU32 dim = ImGui::GetColorU32(ImGuiCol_TextDisabled);

        auto button = [&](const char* id, float x, GizmoIcon icon, bool own, const char* tip) -> bool {
            ImGui::SetCursorScreenPos(ImVec2(x, rowMin.y));
            const bool pressed = ImGui::InvisibleButton(id, ImVec2(slot, rowMax.y - rowMin.y));
            const bool hovered = ImGui::IsItemHovered();
            GizmoIcons::DrawGlyph(drawList, ImVec2(x + slot * 0.5f, centerY), fontSize * 0.8f, icon, own || hovered ? bright : dim, background);
            if(hovered)
                EditorUI::DelayedToolTip(tip);
            return pressed;
        };

        ImGui::PushID(static_cast<int>(static_cast<Uint>(e.Raw())));
        if(rowHovered || hiddenInScene)
        {
            const char* tip = hidden          ? "Hidden in the Scene views with its children (H). Click to show it.\nThe game still shows it in Play"
                              : !hiddenInScene ? "Hide it and its children in the Scene views (H). Its lights and sounds keep working.\nThe game still shows it in Play"
                              : visibility.IsIsolating() ? "Hidden by Isolate: Shift+H shows everything again"
                                                         : "Hidden with its parent";
            const bool pressed = button("##Eye", rowMax.x - slot, hiddenInScene ? GizmoIcon::EYE_HIDDEN : GizmoIcon::EYE, hidden, tip);
            if(pressed && (hidden || !hiddenInScene))
            {
                const Entity entities[] = { e };
                visibility.SetHidden(entities, !hidden);
            }
        }
        if(rowHovered || lockedInScene)
        {
            const char* tip = locked          ? "Locked: Scene view clicks and box selection pass through it and its children. Click to unlock it"
                              : !lockedInScene ? "Lock it: Scene view clicks and box selection pass through it and its children.\nThe Hierarchy still selects it"
                                               : "Locked with its parent";
            const bool pressed = button("##Lock", rowMax.x - slot * 2.0f, lockedInScene ? GizmoIcon::LOCK : GizmoIcon::LOCK_OPEN, locked, tip);
            if(pressed && (locked || !lockedInScene))
                visibility.SetLocked(e, !locked);
        }
        ImGui::PopID();
    }

    void SceneHierarchyPanel::DrawEntityContextMenu(Entity e)
    {
        if(!EditorUI::BeginStyledPopupContextItem())
            return;

        Editor* editor = static_cast<Editor*>(Core::GetClient());
        const RelationshipComponent& rel = e.GetComponent<RelationshipComponent>();
        const EditorSelection& selection = editor->GetSelection();

        // One of several selected: the items act on the selection
        Vector<Entity> group;
        GetGroup(e, group);
        const bool multi = selection.GetCount() > 1 && selection.Contains(e);
        const Entity rootLevel = editor->GetRootLevelParent();

        if(multi)
            EditorUI::MenuHeader(std::format("{} selected", selection.GetCount()).c_str());
        else
            EditorUI::MenuHeader(e.GetComponent<NameComponent>().Name.c_str());

        if(!multi && EditorUI::StyledMenuItem("Rename", "F2"))
        {
            editor->SelectEntity(e); // Renames are recorded through the selection tracker
            StartRename(e);
        }
        if(EditorUI::StyledMenuItem("Focus", "F"))
        {
            if(multi)
                editor->FocusSelection();
            else
                editor->FocusEntity(e);
        }

        if(!multi)
        {
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4.0f, 4.0f));
            if(ImGui::BeginMenu("Create Child"))
            {
                DrawCreateMenu(e);
                ImGui::EndMenu();
            }
            ImGui::PopStyleVar();

            if(rel.FirstChild != entt::null && EditorUI::StyledMenuItem("Expand All Children"))
                mNextExpandSubtree = e.Raw();
        }

        SceneVisibility& visibility = editor->GetVisibility();
        if(!editor->IsPlaying() && visibility.IsEnabled(e))
        {
            const bool allHidden = std::all_of(group.begin(), group.end(), [&visibility](Entity entity) { return visibility.IsHidden(entity); });
            if(EditorUI::StyledMenuItem(allHidden ? "Show in Scene View" : "Hide in Scene View", "H"))
                visibility.SetHidden(group, !allHidden);
        }
        EditorUI::StyledSeparator();

        // Prefab Mode: unparenting stops at the root
        const bool canUnparent = std::any_of(group.begin(), group.end(), [&rootLevel](Entity entity) {
            const Entity parent = SceneEditUtils::GetParent(entity);
            return parent && parent != rootLevel;
        });
        if(canUnparent)
        {
            if(EditorUI::StyledMenuItem("Unparent"))
                mPendingMove = { .Target = e, .Parent = {}, .InsertAfter = {}, .KeepOrder = true };
            EditorUI::StyledSeparator();
        }

        // Prefabs (edit mode, one entity). The separator only follows items: in Prefab Mode the prefab's own entities show none
        const PrefabEditing::InstanceInfo prefab = editor->IsPlaying() || multi ? PrefabEditing::InstanceInfo {} : PrefabEditing::Describe(e);
        const bool hasPrefabItems = !editor->IsPlaying() && !multi && ((prefab.Root && prefab.Asset) || prefab.IsRoot || !editor->IsEditingPrefab());
        if(hasPrefabItems)
        {
            if(prefab.Root && prefab.Asset)
            {
                const AssetID prefabID = prefab.Asset->GetID();
                if(EditorUI::StyledMenuItem("Open Prefab"))
                    Core::AddFrameEndCallback([editor, prefabID]() { editor->OpenPrefab(prefabID); });
                if(EditorUI::StyledMenuItem("Select Prefab Asset"))
                    editor->GetPanelManager().GetPanel<ContentBrowserPanel>()->SetSelectedAsset(prefabID);
            }
            if(prefab.IsRoot && EditorUI::StyledMenuItem("Unpack Prefab"))
            {
                Entity root = prefab.Root;
                Core::AddFrameEndCallback([root]() { PrefabEditing::Unpack(root); });
            }
            if(!editor->IsEditingPrefab())
            {
                if(EditorUI::StyledMenuItem("Create Prefab"))
                {
                    Core::AddFrameEndCallback([e]() {
                        const Path folder = Path(Core::GetAssetManager()->GetAssetsDirectory()) / "Prefabs";
                        Filesystem::CreateOrEnsureDirectories(folder);
                        PrefabEditing::CreateFromEntityInFolder(e, folder);
                    });
                }
                EditorUI::DelayedToolTip("Saves this entity and its children as a prefab in Assets/Prefabs, this entity becomes its first instance.\nDrop the entity on a Content Browser folder to pick another folder");
            }
            EditorUI::StyledSeparator();
        }

        // Creating entities while the tree is being drawn is not safe, these run at the end of the frame
        if(EditorUI::StyledMenuItem("Copy", "Ctrl+C"))
            editor->CopyEntities(group);
        if(EditorUI::StyledMenuItem("Paste", "Ctrl+V", nullptr, editor->HasEntityInClipboard() && !editor->IsPlaying()))
        {
            Entity target = e;
            Core::AddFrameEndCallback([editor, target]() {
                editor->SelectEntity(target); // Pastes right after the clicked entity
                editor->PasteEntities();
            });
        }
        if(EditorUI::StyledMenuItem("Duplicate", "Ctrl+D"))
            Core::AddFrameEndCallback([editor, group]() { editor->DuplicateEntities(group); });
        if(EditorUI::StyledMenuItem("Delete", "Del"))
            editor->DeleteEntities(group);
        EditorUI::EndStyledPopup();
    }

    void SceneHierarchyPanel::AcceptDrop(Entity target, const ImVec2& rowMin, const ImVec2& rowMax, float labelX, bool targetOpen)
    {
        if(!ImGui::BeginDragDropTarget())
            return;

        ImDrawList* drawList = ImGui::GetWindowDrawList();
        if(const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(IMGUI_ENTITY_PAYLOAD, ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect))
        {
            // The whole group must be able to go there: not onto or into one of the moved trees
            Entity dragged(*static_cast<const entt::entity*>(payload->Data), mSceneContext);
            GetGroup(dragged, mDragGroup);
            const bool fits = std::none_of(mDragGroup.begin(), mDragGroup.end(), [&target](Entity moved) { return moved == target || (target && SceneEditUtils::IsDescendantOf(target, moved)); });
            if(dragged && fits)
            {
                if(!target)
                {
                    // Root level: roots have no sibling order (registry order), so this only unparents. Prefab Mode: back under the prefab's root
                    const Entity rootLevel = static_cast<Editor*>(Core::GetClient())->GetRootLevelParent();
                    const bool unparents = std::any_of(mDragGroup.begin(), mDragGroup.end(), [&rootLevel](Entity moved) { return moved != rootLevel && SceneEditUtils::GetParent(moved) != rootLevel; });
                    if(unparents)
                    {
                        drawList->AddRect(rowMin, rowMax, DROP_INDICATOR, 3.0f, ImDrawFlags_None, 2.0f);
                        if(payload->IsDelivery())
                            mPendingMove = { .Target = dragged, .Parent = {}, .InsertAfter = {}, .KeepOrder = true };
                    }
                }
                else
                {
                    // Upper/lower quarter: next to the target among its siblings (children only), the rest: into it
                    enum class Zone { BEFORE, INSIDE, AFTER };
                    const Entity targetParent = SceneEditUtils::GetParent(target);
                    const float t = (ImGui::GetMousePos().y - rowMin.y) / glm::max(rowMax.y - rowMin.y, 1.0f);
                    Zone zone = Zone::INSIDE;
                    if(targetParent && t < 0.25f)
                        zone = Zone::BEFORE;
                    else if((targetParent || targetOpen) && t > 0.75f)
                        zone = Zone::AFTER;

                    const float lineStart = labelX + (zone == Zone::AFTER && targetOpen ? ImGui::GetStyle().IndentSpacing : 0.0f);
                    switch(zone)
                    {
                        case Zone::BEFORE: drawList->AddLine(ImVec2(lineStart, rowMin.y + 1.0f), ImVec2(rowMax.x, rowMin.y + 1.0f), DROP_INDICATOR, 2.0f); break;
                        case Zone::AFTER: drawList->AddLine(ImVec2(lineStart, rowMax.y - 1.0f), ImVec2(rowMax.x, rowMax.y - 1.0f), DROP_INDICATOR, 2.0f); break;
                        case Zone::INSIDE: drawList->AddRect(rowMin, rowMax, DROP_INDICATOR, 3.0f, ImDrawFlags_None, 2.0f); break;
                    }

                    if(payload->IsDelivery())
                    {
                        switch(zone)
                        {
                            case Zone::BEFORE: mPendingMove = { .Target = dragged, .Parent = targetParent, .InsertAfter = SceneEditUtils::GetPreviousSibling(target), .KeepOrder = false }; break;
                            // Below an open node reads as "its first child", like the rows suggest
                            case Zone::AFTER: mPendingMove = targetOpen ? MoveRequest { .Target = dragged, .Parent = target, .InsertAfter = {}, .KeepOrder = false } : MoveRequest { .Target = dragged, .Parent = targetParent, .InsertAfter = target, .KeepOrder = false }; break;
                            case Zone::INSIDE: mPendingMove = { .Target = dragged, .Parent = target, .InsertAfter = {}, .KeepOrder = true }; break;
                        }
                    }
                }
            }
        }

        // Assets from the Content Browser create an entity using them (as a child of the row they are dropped on)
        const ImGuiPayload* peek = ImGui::GetDragDropPayload();
        if(peek && peek->IsDataType(CONTENT_BROWSER_PAYLOAD) && IsCreatableAsset(*static_cast<const AssetID*>(peek->Data)))
        {
            if(const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(CONTENT_BROWSER_PAYLOAD, ImGuiDragDropFlags_AcceptNoDrawDefaultRect))
                mPendingCreate = { .Kind = CreateKind::FROM_ASSET, .Parent = target, .DefaultMesh = nullptr, .Asset = *static_cast<const AssetID*>(payload->Data) };
            else if(ImGui::IsDragDropActive())
                drawList->AddRect(rowMin, rowMax, DROP_INDICATOR, 3.0f, ImDrawFlags_None, 2.0f);
        }

        ImGui::EndDragDropTarget();
    }

    void SceneHierarchyPanel::HandleKeyboardNavigation()
    {
        const Entity active = static_cast<Editor*>(Core::GetClient())->GetSelectedEntity();
        if(!mHierarchyFocused || ImGui::GetIO().WantTextInput || mRenamingEntity || !active)
            return;

        const entt::entity selected = active.Raw();
        const auto it = std::find_if(mVisibleRows.begin(), mVisibleRows.end(), [selected](const VisibleRow& row) { return row.Handle == selected; });
        if(it == mVisibleRows.end())
            return;

        const size_t index = static_cast<size_t>(it - mVisibleRows.begin());
        const VisibleRow& row = *it;
        auto selectRow = [this](size_t i) { Select(Entity(mVisibleRows[i].Handle, mSceneContext), true); };

        if(ImGui::IsKeyPressed(ImGuiKey_UpArrow) && index > 0)
            selectRow(index - 1);
        else if(ImGui::IsKeyPressed(ImGuiKey_DownArrow) && index + 1 < mVisibleRows.size())
            selectRow(index + 1);
        else if(ImGui::IsKeyPressed(ImGuiKey_LeftArrow))
        {
            if(row.HasChildren && row.Open)
                RequestOpen(row.Handle, false);
            else if(row.Parent != entt::null)
                Select(Entity(row.Parent, mSceneContext), true);
        }
        else if(ImGui::IsKeyPressed(ImGuiKey_RightArrow) && row.HasChildren)
        {
            if(!row.Open)
                RequestOpen(row.Handle, true);
            else if(index + 1 < mVisibleRows.size())
                selectRow(index + 1); // First child
        }
    }

    void SceneHierarchyPanel::ApplyPendingEdits()
    {
        Editor* editor = static_cast<Editor*>(Core::GetClient());

        if(mPendingMove.Target)
        {
            const MoveRequest move = std::exchange(mPendingMove, {});
            GetGroup(move.Target, mDragGroup);
            editor->MoveEntities(mDragGroup, move.Parent, move.InsertAfter, move.KeepOrder);

            if(move.Parent)
                RequestOpen(move.Parent.Raw(), true); // Keep the moved entity in sight
        }

        if(mPendingCreate.Kind == CreateKind::NONE)
            return;

        const CreateRequest request = mPendingCreate;
        mPendingCreate = {};

        AssetManager* assetManager = Core::GetAssetManager();
        if(request.Kind == CreateKind::FROM_ASSET && assetManager->GetMetadata(request.Asset).Type == AssetType::PREFAB)
        {
            Entity instance = PrefabEditing::Place(*mSceneContext, request.Asset, request.Parent);
            if(instance)
                editor->OnEntityCreated(instance); // Records "Create" (the whole instance), selects and reveals it
            return;
        }

        Entity entity;
        switch(request.Kind)
        {
            case CreateKind::NONE: return;
            case CreateKind::EMPTY: mSceneContext->CreateEntity(entity, "Entity"); break;
            case CreateKind::CAMERA:
                mSceneContext->CreateEntity(entity, "Camera");
                entity.AddComponent<CameraComponent>();
                break;
            case CreateKind::SPRITE:
                mSceneContext->CreateEntity(entity, "Sprite");
                entity.AddComponent<SpriteRendererComponent>(glm::vec4 { 1.0f, 1.0f, 1.0f, 1.0f });
                break;
            case CreateKind::MESH:
            {
                mSceneContext->CreateEntity(entity, "Mesh");
                MeshComponent& meshComponent = entity.AddComponent<MeshComponent>();
                if(request.DefaultMesh)
                    meshComponent.MeshAsset = assetManager->Load<Mesh>(AssetDatabase::Get().Import(request.DefaultMesh, AssetType::MESH));
                break;
            }
            case CreateKind::ENVIRONMENT:
                mSceneContext->CreateEntity(entity, "Environment");
                entity.AddComponent<EnvironmentComponent>();
                break;
            case CreateKind::GI_VOLUME:
                mSceneContext->CreateEntity(entity, "GI Volume");
                entity.AddComponent<GIVolumeComponent>();
                break;
            case CreateKind::DIRECTIONAL_LIGHT:
                mSceneContext->CreateEntity(entity, "Directional Light");
                entity.AddComponent<LightComponent>().Type = LightType::DIRECTIONAL;
                break;
            case CreateKind::POINT_LIGHT:
                mSceneContext->CreateEntity(entity, "Point Light");
                entity.AddComponent<LightComponent>().Type = LightType::POINT;
                break;
            case CreateKind::SPOT_LIGHT:
            {
                mSceneContext->CreateEntity(entity, "Spot Light");
                LightComponent& light = entity.AddComponent<LightComponent>();
                light.Type = LightType::SPOT;
                light.Radius = 10.0f;
                light.Intensity = 20.0f;
                entity.GetComponent<TransformComponent>().Rotation = { 90.0f, 0.0f, 0.0f }; // +Z down: a ceiling lamp
                break;
            }
            case CreateKind::TEXT:
                mSceneContext->CreateEntity(entity, "Text");
                entity.AddComponent<TextComponent>();
                break;
            case CreateKind::UI_CANVAS:
                mSceneContext->CreateEntity(entity, "Canvas");
                entity.AddComponent<UICanvasComponent>();
                break;
            case CreateKind::AUDIO_SOURCE:
                mSceneContext->CreateEntity(entity, "AudioSource");
                entity.AddComponent<AudioSourceComponent>();
                break;
            case CreateKind::AUDIO_LISTENER:
                mSceneContext->CreateEntity(entity, "AudioListener");
                entity.AddComponent<AudioListenerComponent>();
                break;
            case CreateKind::PARTICLE_SYSTEM:
                mSceneContext->CreateEntity(entity, "Particle System");
                entity.AddComponent<ParticleSystemComponent>();
                break;
            case CreateKind::FROM_ASSET:
            {
                const AssetMetadata& meta = assetManager->GetMetadata(request.Asset);
                mSceneContext->CreateEntity(entity, Path(meta.RelativePath).stem().string());
                switch(meta.Type)
                {
                    case AssetType::MESH: entity.AddComponent<MeshComponent>().MeshAsset = assetManager->Load<Mesh>(request.Asset); break;
                    case AssetType::TEXTURE2D: entity.AddComponent<SpriteRendererComponent>(glm::vec4 { 1.0f, 1.0f, 1.0f, 1.0f }).TextureAsset = assetManager->Load<Texture2D>(request.Asset); break;
                    case AssetType::AUDIO: entity.AddComponent<AudioSourceComponent>().AudioClip = assetManager->Load<Audio>(request.Asset); break;
                    case AssetType::UI_LAYOUT: entity.AddComponent<UICanvasComponent>().Layout = assetManager->Load<UILayout>(request.Asset); break;
                    case AssetType::PARTICLE_EFFECT: entity.AddComponent<ParticleSystemComponent>().Effect = assetManager->Load<ParticleEffect>(request.Asset); break;
                    case AssetType::FONT:
                    {
                        TextComponent& text = entity.AddComponent<TextComponent>();
                        text.Text = "Text";
                        text.FontAsset = assetManager->Load<Font>(request.Asset);
                        break;
                    }
                    default: break;
                }
                break;
            }
        }

        if(request.Parent)
            mSceneContext->SetParent(entity, request.Parent);
        editor->OnEntityCreated(entity); // Records "Create" (with its place in the hierarchy), selects and reveals it
    }

    void SceneHierarchyPanel::Select(Entity e, bool reveal)
    {
        static_cast<Editor*>(Core::GetClient())->GetSelection().Select(e);
        mRevealSelection = reveal;
        mRangeAnchor = e ? e.Raw() : entt::null;
    }

    void SceneHierarchyPanel::UpdateSearch()
    {
        mSearchChanged = mSearchBuffer != mLastSearchBuffer;
        if(mSearchChanged)
            mLastSearchBuffer = mSearchBuffer;

        // Split "name words t:type t:type"
        mSearchName.clear();
        mSearchTypes.clear();
        size_t start = 0;
        while(start < mSearchBuffer.size())
        {
            const size_t end = std::min(mSearchBuffer.find(' ', start), mSearchBuffer.size());
            String token = mSearchBuffer.substr(start, end - start);
            ToLower(token);
            if(token.size() > 2 && token.starts_with("t:"))
                mSearchTypes.push_back(token.substr(2));
            else if(!token.empty() && token != "t:")
                mSearchName += mSearchName.empty() ? token : " " + token;
            start = end + 1;
        }

        mSearchVisible.clear();
        if(!IsSearching())
            return;

        entt::registry& registry = mSceneContext->GetRegistry();
        String lowered;
        registry.each([&](entt::entity entity) {
            const NameComponent* name = registry.try_get<NameComponent>(entity);
            if(!name || !registry.all_of<RelationshipComponent>(entity))
                return;

            lowered = name->Name;
            ToLower(lowered);
            if(lowered.find(mSearchName) == String::npos || !MatchesTypeFilters(Entity(entity, mSceneContext)))
                return;

            mSearchVisible[entity] = true;

            // Ancestors lead to the match. An ancestor already in the map had its own ancestors added back then
            for(entt::entity parent = static_cast<entt::entity>(registry.get<RelationshipComponent>(entity).Parent); parent != entt::null;
                parent = static_cast<entt::entity>(registry.get<RelationshipComponent>(parent).Parent))
            {
                if(!mSearchVisible.try_emplace(parent, false).second)
                    break;
            }
        });
    }

    bool SceneHierarchyPanel::MatchesTypeFilters(Entity e) const
    {
        for(const String& type : mSearchTypes)
        {
            bool matched = false;
            for(const TypeFilter& filter : sTypeFilters)
            {
                if(std::string_view(filter.Keyword).starts_with(type) && filter.Matches(e))
                {
                    matched = true;
                    break;
                }
            }
            if(!matched)
                return false;
        }
        return true;
    }

    void SceneHierarchyPanel::StartRename(Entity entity)
    {
        if(!entity)
            return;

        mRenamingEntity = entity;
        mRenameBuffer = entity.GetComponent<NameComponent>().Name;
        mFocusRename = true;
        mRenameGraceFrames = 3;
    }

    void SceneHierarchyPanel::DrawRenameField(Entity& e, const ImVec2& position)
    {
        ImGui::SetCursorScreenPos(position);
        if(mFocusRename)
        {
            ImGui::SetKeyboardFocusHere();
            mFocusRename = false;
        }

        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputText("##RenameEntity", &mRenameBuffer, ImGuiInputTextFlags_AutoSelectAll);

        // Enter or clicking elsewhere applies, Esc cancels
        if(ImGui::IsItemDeactivated())
        {
            if(!ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !mRenameBuffer.empty())
                e.GetComponent<NameComponent>().Name = mRenameBuffer;
            mRenamingEntity = {};
        }
        else if(!ImGui::IsItemActive() && --mRenameGraceFrames < 0)
            mRenamingEntity = {}; // Never got the keyboard focus
    }

    void SceneHierarchyPanel::Shutdown()
    {
    }

} // namespace Surge
