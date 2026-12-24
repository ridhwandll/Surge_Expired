// Copyright (c) - SurgeTechnologies - All rights reserved
#include "InspectorPanel.hpp"
#include "Surge/Core/Core.hpp"

#include "Surge/ECS/Components/Components.hpp"
#include "Surge/ECS/Components/ScriptComponent.hpp"
#include "Surge/ECS/Scene.hpp"

#include "Surge/Graphics/HighLevel/Mesh.hpp"
#include "Surge/Graphics/HighLevel/Font.hpp"

#include "Surge/Asset/AssetManager.hpp"

#include "Surge/ScriptEngine/ScriptAsset.hpp"
#include "Surge/Audio/Audio.hpp"
#include "Surge/Asset/Format/Mesh/MeshFormat.hpp"
#include "Asset/SourceIO/SceneSourceIO.hpp"
#include "Surge/Graphics/Renderer/Renderer.hpp"
#include "Surge/Graphics/RenderGraph/MeshLod.hpp"

#include "Editor.hpp"
#include "MaterialEditorPanel.hpp"
#include "ContentBrowserPanel.hpp"
#include "EnvironmentInspector.hpp"
#include "UIEditorPanel.hpp"
#include "ParticleEditorPanel.hpp"
#include "Surge/Graphics/Particles/ParticleEffect.hpp"
#include "Surge/Graphics/UISystem/UILayout.hpp"
#include "Utility/EditorUI.hpp"
#include "Gizmos/ClothPreview.hpp"
#include "Viewport/GameViewport.hpp"
#include "Viewport/SceneViewport.hpp"
#include "Gizmos/GizmoIcons.hpp"
#include "StatusBar/EditorStatusBar.hpp"
#include "Scripting/ScriptFields.hpp"
#include "Prefab/PrefabEditing.hpp"
#include "Surge/ScriptEngine/ScriptEngine.hpp"

#include <imgui.h>
#include <imgui_stdlib.h>
#include <imgui_internal.h>
#include <json/json.hpp>
#include "Surge/Utility/Filesystem.hpp"
#include "Surge/Audio/AudioEngine.hpp"
#include "Surge/Physics/Physics.hpp"
#include <algorithm>
#include <cctype>
#include <array>
#include <cstdio>

namespace Surge
{
    namespace
    {
        namespace Colors = EditorUI::Colors;
        using EditorUI::ToU32;
        using EditorUI::WithAlpha;
        constexpr float HEADER_GRADIENT_WIDTH = 0.45f; // Fraction of the header the component color fades over
        constexpr float HEADER_GRADIENT_ALPHA = 0.8f;  // Opacity at the right edge
        constexpr float OUTLINE_THICKNESS = 1.5f;

        struct ComponentStyle
        {
            GizmoIcon Icon;
            ImU32 Color;
        };

        // The prefab instance the inspected entity belongs to, set for the duration of one Render (holds the prefab: never kept across frames)
        PrefabEditing::InstanceInfo sPrefabInfo;


        template <typename T>
        ComponentStyle StyleOf()
        {
            if constexpr(std::is_same_v<T, TransformComponent>)              return { GizmoIcon::TRANSFORM, ToU32(Colors::Component::Transform) };
            else if constexpr(std::is_same_v<T, CameraComponent>)            return { GizmoIcon::CAMERA, ToU32(Colors::Component::Camera) };
            else if constexpr(std::is_same_v<T, SpriteRendererComponent>)    return { GizmoIcon::SPRITE, ToU32(Colors::Component::Sprite) };
            else if constexpr(std::is_same_v<T, MeshComponent>)              return { GizmoIcon::MESH, ToU32(Colors::Component::Mesh) };
            else if constexpr(std::is_same_v<T, LightComponent>)             return { GizmoIcon::POINT_LIGHT, ToU32(Colors::Component::Light) };
            else if constexpr(std::is_same_v<T, EnvironmentComponent>)       return { GizmoIcon::ENVIRONMENT, ToU32(Colors::Component::Environment) };
            else if constexpr(std::is_same_v<T, RendererSettingsComponent>)  return { GizmoIcon::CAMERA, ToU32(Colors::Component::RendererSettings) };
            else if constexpr(std::is_same_v<T, GIVolumeComponent>)          return { GizmoIcon::ENVIRONMENT, ToU32(Colors::Component::GIVolume) };
            else if constexpr(std::is_same_v<T, TextComponent>)              return { GizmoIcon::TEXT, ToU32(Colors::Component::Text) };
            else if constexpr(std::is_same_v<T, RigidbodyComponent>)         return { GizmoIcon::RIGIDBODY, ToU32(Colors::Component::Physics) };
            else if constexpr(std::is_same_v<T, CharacterControllerComponent>) return { GizmoIcon::RIGIDBODY, ToU32(Colors::Component::Character) };
            else if constexpr(std::is_same_v<T, JointComponent>)             return { GizmoIcon::LINK, ToU32(Colors::Component::Joint) };
            else if constexpr(std::is_same_v<T, ClothComponent>)             return { GizmoIcon::MESH, ToU32(Colors::Component::Cloth) };
            else if constexpr(std::is_same_v<T, ScriptComponent>)            return { GizmoIcon::SCRIPT, ToU32(Colors::Component::Script) };
            else if constexpr(std::is_same_v<T, UICanvasComponent>)          return { GizmoIcon::UI_CANVAS, ToU32(Colors::Component::UICanvas) };
            else if constexpr(std::is_same_v<T, AudioSourceComponent>)       return { GizmoIcon::AUDIO_SOURCE, ToU32(Colors::Component::Audio) };
            else if constexpr(std::is_same_v<T, AudioListenerComponent>)     return { GizmoIcon::AUDIO_LISTENER, ToU32(Colors::Component::Audio) };
            else if constexpr(std::is_same_v<T, ParticleSystemComponent>)    return { GizmoIcon::PARTICLES, ToU32(Colors::Component::Particles) };
            else if constexpr(std::is_same_v<T, AnimatorComponent>)          return { GizmoIcon::PLAY, ToU32(Colors::Component::Animator) };
            else if constexpr(std::is_same_v<T, BoneAttachmentComponent>)    return { GizmoIcon::LINK, ToU32(Colors::Component::Animator) };
            else if constexpr(std::is_same_v<T, DontDestroyOnLoadComponent>) return { GizmoIcon::LINK, ToU32(Colors::Component::Entity) };
            else if constexpr(std::is_same_v<T, CameraFollowComponent> || std::is_same_v<T, CameraPathComponent> || std::is_same_v<T, CameraDollyComponent> ||
                              std::is_same_v<T, CameraZoneComponent>)
                return { GizmoIcon::CAMERA, ToU32(Colors::Component::CameraTools) };
            else                                                             return { GizmoIcon::COLLIDER, ToU32(Colors::Component::Collider) }; // Colliders
        }

        // entity.<X> in Lua (ECSBindings.cpp, BindComponentToEntity), nullptr when scripts can't reach it. Dragging a header into the Script Editor writes it
        template <typename T>
        constexpr const char* LuaAccessorOf()
        {
            if constexpr(std::is_same_v<T, TransformComponent>)              return "TransformC";
            else if constexpr(std::is_same_v<T, CameraComponent>)            return "CameraC";
            else if constexpr(std::is_same_v<T, SpriteRendererComponent>)    return "SpriteRendererC";
            else if constexpr(std::is_same_v<T, MeshComponent>)              return "MeshC";
            else if constexpr(std::is_same_v<T, LightComponent>)             return "LightC";
            else if constexpr(std::is_same_v<T, EnvironmentComponent>)       return "EnvironmentC";
            else if constexpr(std::is_same_v<T, RendererSettingsComponent>)  return "RendererSettingsC";
            else if constexpr(std::is_same_v<T, GIVolumeComponent>)          return "GIVolumeC";
            else if constexpr(std::is_same_v<T, RigidbodyComponent>)         return "RigidbodyC";
            else if constexpr(std::is_same_v<T, BoxColliderComponent>)       return "BoxColliderC";
            else if constexpr(std::is_same_v<T, SphereColliderComponent>)    return "SphereColliderC";
            else if constexpr(std::is_same_v<T, CapsuleColliderComponent>)   return "CapsuleColliderC";
            else if constexpr(std::is_same_v<T, CylinderColliderComponent>)  return "CylinderColliderC";
            else if constexpr(std::is_same_v<T, ConvexColliderComponent>)    return "ConvexColliderC";
            else if constexpr(std::is_same_v<T, MeshColliderComponent>)      return "MeshColliderC";
            else if constexpr(std::is_same_v<T, CharacterControllerComponent>) return "CharacterControllerC";
            else if constexpr(std::is_same_v<T, JointComponent>)             return "JointC";
            else if constexpr(std::is_same_v<T, ClothComponent>)             return "ClothC";
            else if constexpr(std::is_same_v<T, ScriptComponent>)            return "ScriptC";
            else if constexpr(std::is_same_v<T, TextComponent>)              return "TextC";
            else if constexpr(std::is_same_v<T, UICanvasComponent>)          return "UICanvasC";
            else if constexpr(std::is_same_v<T, AudioSourceComponent>)       return "AudioSourceC";
            else if constexpr(std::is_same_v<T, ParticleSystemComponent>)    return "ParticleSystemC";
            else if constexpr(std::is_same_v<T, AnimatorComponent>)          return "AnimatorC";
            else if constexpr(std::is_same_v<T, BoneAttachmentComponent>)    return "BoneAttachmentC";
            else if constexpr(std::is_same_v<T, CameraFollowComponent>)      return "CameraFollowC";
            else if constexpr(std::is_same_v<T, CameraPathComponent>)        return "CameraPathC";
            else if constexpr(std::is_same_v<T, CameraDollyComponent>)       return "CameraDollyC";
            else if constexpr(std::is_same_v<T, CameraZoneComponent>)        return "CameraZoneC";
            else                                                             return nullptr; // AudioListener, DontDestroyOnLoad (entity:DontDestroyOnLoad())
        }

        template <typename T>
        bool HasComponentOf(Entity e) { return e.HasComponent<T>(); }

        // Components a user sees in the Inspector (ID/Name/Relationship are always there and not shown as components)
        template <typename... Ts>
        int CountComponents(Entity e) { return (static_cast<int>(e.HasComponent<Ts>()) + ...); }

        int CountVisibleComponents(Entity e)
        {
            return CountComponents<TransformComponent, CameraComponent, SpriteRendererComponent, MeshComponent, LightComponent, EnvironmentComponent, RendererSettingsComponent,
                                   GIVolumeComponent, RigidbodyComponent, BoxColliderComponent, SphereColliderComponent, CapsuleColliderComponent, CylinderColliderComponent,
                                   ConvexColliderComponent, MeshColliderComponent, CharacterControllerComponent, JointComponent, ClothComponent, ScriptComponent, TextComponent, UICanvasComponent,
                                   AudioListenerComponent, AudioSourceComponent, ParticleSystemComponent, AnimatorComponent, BoneAttachmentComponent, DontDestroyOnLoadComponent,
                                   CameraFollowComponent, CameraPathComponent, CameraDollyComponent, CameraZoneComponent>(e);
        }

        // ------------------------------------------------------------------ Component clipboard
        // Held as serialized JSON (the format undo uses): no asset Refs kept alive in a static, runtime handles never get copied

        struct ComponentClipboard
        {
            String Key; // Reflection class name, the component's key in SceneSourceIO::EntityToJson()
            String DisplayName;
            String Json;
            bool (*Has)(Entity) = nullptr;

            bool IsValid() const { return !Json.empty(); }
        };
        ComponentClipboard sComponentClipboard;

        template <typename T>
        const char* ComponentKey() { return SurgeReflect::GetReflection<T>()->GetName().c_str(); }

        template <typename T>
        void CopyComponent(Entity entity, const char* displayName)
        {
            const nlohmann::json state = nlohmann::json::parse(SceneSourceIO::EntityToJson(entity), nullptr, false);
            const char* key = ComponentKey<T>();
            if(state.is_discarded() || !state.contains(key))
                return;
            sComponentClipboard = { key, displayName, state[key].dump(), &HasComponentOf<T> };
        }

        // Applies at frame end: deserializing may add the component, nothing may hold component references then.
        // The selection tracker sees the change like any other edit (undoable)
        void PasteComponent(Entity entity)
        {
            Core::AddFrameEndCallback([entity, clipboard = sComponentClipboard]() {
                if(!entity)
                    return;
                nlohmann::json state = nlohmann::json::parse(SceneSourceIO::EntityToJson(entity), nullptr, false);
                nlohmann::json value = nlohmann::json::parse(clipboard.Json, nullptr, false);
                if(state.is_discarded() || value.is_discarded())
                    return;
                state[clipboard.Key] = std::move(value);
                SceneSourceIO::EntityFromJson(state.dump(), entity);
            });
        }

        // Script-driven components own live Lua instances, everything else can be reset to its defaults in edit mode
        template <typename T>
        constexpr bool IsResettable_v = !std::is_same_v<T, ScriptComponent> && !std::is_same_v<T, UICanvasComponent>;

        template <typename T>
        void ResetComponent(T& component)
        {
            if constexpr(std::is_same_v<T, SpriteRendererComponent>)
                component = SpriteRendererComponent(glm::vec4(1.0f));
            else
                component = T {};

            if constexpr(std::is_same_v<T, TransformComponent>)
                component.MarkDirty();
        }

        template <typename, typename = void>
        constexpr bool HasActiveProperty_v = false;
        template <typename T>
        constexpr bool HasActiveProperty_v<T, std::void_t<decltype(std::declval<T>().Active)>> = true;

        // ------------------------------------------------------------------ Property widgets

        template <typename T>
        bool DrawAssetDropSlot(const char* label, Ref<Asset>& assetPtr, AssetType expectedType, const char* dropHint)
        {
            bool modified = false;
            AssetManager* am = Core::GetAssetManager();
            const bool hasAsset = static_cast<bool>(assetPtr);

            ImGui::PushID(label); // Several slots per component (UI Canvas: Layout + Script), each needs its own button IDs
            EditorUI::TLabel(label);

            String buttonText = dropHint;
            if(hasAsset)
            {
                String text = Filesystem::GetFilenameWithExt(am->GetMetadata(assetPtr->GetID()).RelativePath);
                buttonText = text.empty() ? "ENGINE DEFAULT" : std::move(text);
            }

            // Highlight while a matching asset is dragged over the Inspector
            bool acceptsDrag = false;
            if(const ImGuiPayload* drag = ImGui::GetDragDropPayload(); drag && drag->IsDataType(CONTENT_BROWSER_PAYLOAD))
                acceptsDrag = am->GetMetadata(*static_cast<const AssetID*>(drag->Data)).Type == expectedType;

            EditorUI::ScopedBoldFont font;
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 2.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, OUTLINE_THICKNESS);
            ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));

            const float clearWidth = hasAsset ? ImGui::GetFrameHeight() : 0.0f;
            const float spacing = hasAsset ? 4.0f : 0.0f;
            const float slotWidth = ImGui::GetContentRegionAvail().x - clearWidth - spacing;

            const ImVec4 border = acceptsDrag ? Colors::Accent : (hasAsset ? Colors::Tone30 : Colors::ErrorMuted);
            ImGui::PushStyleColor(ImGuiCol_Border, border);
            ImGui::PushStyleColor(ImGuiCol_Button, Colors::Tone20);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Colors::Tone07);
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, Colors::Tone11);
            ImGui::PushStyleColor(ImGuiCol_Text, hasAsset ? ImGui::GetStyleColorVec4(ImGuiCol_Text) : Colors::ErrorSoft);

            if(ImGui::Button(buttonText.c_str(), ImVec2(slotWidth, 0.0f)) && hasAsset)
            {
                Editor* editor = static_cast<Editor*>(Core::GetClient());
                editor->GetPanelManager().GetPanel<ContentBrowserPanel>()->SetSelectedAsset(assetPtr->GetID());
            }
            ImGui::PopStyleColor(5);

            if(ImGui::BeginDragDropTarget())
            {
                if(const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(CONTENT_BROWSER_PAYLOAD))
                {
                    SG_ASSERT(payload->DataSize == sizeof(AssetID), "Payload size mismatch!");
                    const AssetID droppedAssetID = *static_cast<const AssetID*>(payload->Data);
                    if(am->GetMetadata(droppedAssetID).Type == expectedType)
                    {
                        assetPtr = am->Load<T>(droppedAssetID);
                        modified = true;
                    }
                    else
                        EditorStatusBar::Get().Notify(Severity::Warn, std::format("{} expects a {} asset", label, SurgeReflect::EnumToString(expectedType)));
                }
                ImGui::EndDragDropTarget();
            }

            if(hasAsset)
            {
                ImGui::SameLine(0.0f, spacing);
                if(EditorUI::CrossButton("##Clear", clearWidth, "Clear"))
                {
                    assetPtr = nullptr;
                    modified = true;
                }
            }

            ImGui::PopStyleVar(3);
            ImGui::PopID();
            return modified;
        }

        // ------------------------------------------------------------------ Component header + options

        template <typename XComponent>
        bool DrawComponentMenu(Entity entity, XComponent& component, const char* name, bool removable)
        {
            const bool playing = static_cast<Editor*>(Core::GetClient())->IsPlaying();
            bool remove = false;

            EditorUI::MenuHeader(name);

            if constexpr(std::is_same_v<XComponent, TransformComponent>)
            {
                if(EditorUI::StyledMenuItem("Reset"))
                    ResetComponent(component);
                if(EditorUI::StyledMenuItem("Reset Position"))
                {
                    component.Position = glm::vec3(0.0f);
                    component.MarkDirty();
                }
                if(EditorUI::StyledMenuItem("Reset Rotation"))
                {
                    component.Rotation = glm::vec3(0.0f);
                    component.MarkDirty();
                }
                if(EditorUI::StyledMenuItem("Reset Scale"))
                {
                    component.Scale = glm::vec3(1.0f);
                    component.MarkDirty();
                }
                EditorUI::StyledSeparator();
            }
            else if constexpr(IsResettable_v<XComponent>)
            {
                if(EditorUI::StyledMenuItem("Reset", nullptr, nullptr, !playing))
                    ResetComponent(component);
                EditorUI::StyledSeparator();
            }

            // Prefab instance: this component's overrides
            if(!playing && sPrefabInfo.Root && sPrefabInfo.Asset && sPrefabInfo.Source.IsValid())
            {
                const String key = ComponentKey<XComponent>();
                const bool overridden = PrefabEditing::HasComponentOverrides(sPrefabInfo.Root, sPrefabInfo.Source, key);
                const Entity root = sPrefabInfo.Root;
                const UUID source = sPrefabInfo.Source;
                if(EditorUI::StyledMenuItem("Revert to Prefab", nullptr, nullptr, overridden))
                    Core::AddFrameEndCallback([root, source, key]() { PrefabEditing::RevertComponent(root, source, key); });
                if(EditorUI::StyledMenuItem("Apply to Prefab", nullptr, nullptr, overridden))
                    Core::AddFrameEndCallback([root, source, key]() { PrefabEditing::ApplyComponent(root, source, key); });
                EditorUI::StyledSeparator();
            }

            if(EditorUI::StyledMenuItem("Copy"))
                CopyComponent<XComponent>(entity, name);
            const bool canPaste = !playing && sComponentClipboard.IsValid() && sComponentClipboard.Key == ComponentKey<XComponent>();
            if(EditorUI::StyledMenuItem("Paste Values", nullptr, nullptr, canPaste))
                PasteComponent(entity);

            if(removable)
            {
                EditorUI::StyledSeparator();
                ImGui::PushStyleColor(ImGuiCol_Text, Colors::Error);
                if(EditorUI::StyledMenuItem("Remove Component"))
                    remove = true;
                ImGui::PopStyleColor();
            }
            return remove;
        }

        // ------------------------------------------------------------------ Physics

        // Play mode: an edit reaches the live body like Lua's setters do (a static body turned moving is recreated by the scene's push pass)
        void ApplyRigidbodyEdit(RigidbodyComponent& rb)
        {
            if(rb.Type != RigidbodyType::KINEMATIC)
                rb.HasKinematicTarget = false;
            Physics* physics = Core::GetPhysics();
            if(rb.RuntimeBodyID != INVALID_RIGIDBODY_ID && !physics->ApplyBodySettings(rb.RuntimeBodyID, rb))
                rb.NeedsRecreate = true;
        }

        // The body's shape is rebuilt at the end of the frame (Play mode, nothing happens in edit mode)
        template <typename T>
        void MarkColliderDirty(T& collider)
        {
            collider.ShapeDirty = true;
            Core::GetPhysics()->MarkShapesDirty();
        }

        // The header's Active toggle: what a Lua setter would do in Play mode
        template <typename T>
        void OnActiveToggled(T& component)
        {
            if constexpr(std::is_same_v<T, RigidbodyComponent>)
                component.NeedsRecreate = true; // The push pass creates or destroys the body
            else if constexpr(std::is_same_v<T, BoxColliderComponent> || std::is_same_v<T, SphereColliderComponent> || std::is_same_v<T, CapsuleColliderComponent> ||
                              std::is_same_v<T, CylinderColliderComponent> || std::is_same_v<T, ConvexColliderComponent> || std::is_same_v<T, MeshColliderComponent>)
                MarkColliderDirty(component);
        }

        // Named layers only (Project Settings); a layer that was renamed away still shows its index. Returns true when changed
        // The submeshes a cloth takes: the whole mesh or one of its material slots, by name
        void ClothSlotCombo(ClothComponent& cloth, const Mesh& mesh)
        {
            const int slotCount = static_cast<int>(mesh.GetMaterials().size());
            const auto getName = [&mesh, slotCount](int slot) {
                if(slot < 0)
                    return String("Whole mesh");
                return slot < slotCount ? std::format("{} [{}]", mesh.GetMaterialPtrAtIndex(static_cast<Uint>(slot))->GetName(), slot) : std::format("Missing slot [{}]", slot);
            };

            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted("Material Slot");
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-1.0f);
            if(ImGui::BeginCombo("##ClothSlot", getName(cloth.MaterialSlot).c_str()))
            {
                for(int slot = -1; slot < slotCount; slot++)
                {
                    ImGui::PushID(slot);
                    if(ImGui::Selectable(getName(slot).c_str(), cloth.MaterialSlot == slot))
                        cloth.MaterialSlot = slot;
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            EditorUI::ItemTooltip("The part of the mesh that is cloth, a character's cape for example. The rest is drawn as usual");
        }

        bool LayerCombo(int& layer)
        {
            const PhysicsSettings& physicsSettings = static_cast<Editor*>(Core::GetClient())->GetPhysicsSettings();
            const String& layerName = physicsSettings.LayerNames[PhysicsSettings::ClampLayer(layer)];
            const String preview = layerName.empty() ? std::format("Layer {}", layer) : std::format("{} [{}]", layerName, layer);
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted("Layer");
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-1.0f);
            bool changed = false;
            if(ImGui::BeginCombo("##Layer", preview.c_str()))
            {
                for(int i = 0; i < PhysicsSettings::MAX_LAYERS; i++)
                {
                    if(physicsSettings.LayerNames[i].empty())
                        continue;

                    ImGui::PushID(i);
                    if(ImGui::Selectable(std::format("{} [{}]", physicsSettings.LayerNames[i], i).c_str(), layer == i))
                    {
                        changed = layer != i;
                        layer = i;
                    }
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            return changed;
        }

        // Entity reference row: the target's name (click selects it), drop a Hierarchy entity on it, X clears it. Returns true when changed
        bool DrawEntityReference(Entity owner, const char* label, UUID& reference, const char* emptyLabel, const char* tooltip, const char* clearTooltip,
                                 bool allowSelf = false)
        {
            Scene* scene = owner.GetScene();
            const Entity target = reference.Get() != 0 ? scene->FindEntityByUUID(reference) : Entity();
            String name = emptyLabel;
            if(reference.Get() != 0)
                name = target ? (target.HasComponent<NameComponent>() ? target.GetComponent<NameComponent>().Name : String("Entity")) : String("Missing entity");

            ImGui::PushID(label);
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(label);
            ImGui::TableNextColumn();

            bool changed = false;
            const float clearWidth = reference.Get() != 0 ? ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x : 0.0f;
            if(ImGui::Button(name.c_str(), ImVec2(ImGui::GetContentRegionAvail().x - clearWidth, 0.0f)) && target)
                static_cast<Editor*>(Core::GetClient())->SelectEntity(target);
            EditorUI::ItemTooltip(tooltip);
            if(ImGui::BeginDragDropTarget())
            {
                if(const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(IMGUI_ENTITY_PAYLOAD))
                {
                    const Entity dropped(*static_cast<const entt::entity*>(payload->Data), scene);
                    if(dropped && (allowSelf || dropped != owner) && dropped.HasComponent<IDComponent>())
                    {
                        reference = dropped.GetComponent<IDComponent>().ID;
                        changed = true;
                    }
                }
                ImGui::EndDragDropTarget();
            }
            if(reference.Get() != 0)
            {
                ImGui::SameLine();
                if(EditorUI::CrossButton("##Clear", ImGui::GetFrameHeight(), clearTooltip))
                {
                    reference = UUID(UUID::INVALID);
                    changed = true;
                }
            }
            ImGui::PopID();
            return changed;
        }

        // Connected Entity row of a joint: no target = the world
        bool DrawConnectedEntity(Entity owner, UUID& connected)
        {
            return DrawEntityReference(owner, "Connected To", connected, "World (drop an entity)", "The other body (needs a Rigidbody). Without one the joint holds this body to the world",
                                       "Back to the world");
        }

        // Physics layer bit mask (-1 = every layer): a combo of the project's named layers with a check per layer
        bool LayerMaskCombo(const char* label, int& mask)
        {
            const PhysicsSettings& physicsSettings = static_cast<Editor*>(Core::GetClient())->GetPhysicsSettings();
            const Uint bits = static_cast<Uint>(mask) & ((1u << PhysicsSettings::MAX_LAYERS) - 1u);
            const String preview = bits == (1u << PhysicsSettings::MAX_LAYERS) - 1u ? String("Everything") : bits == 0 ? String("Nothing") : std::format("Mixed (0x{:04X})", bits);

            ImGui::PushID(label);
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(label);
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-1.0f);
            bool changed = false;
            if(ImGui::BeginCombo("##LayerMask", preview.c_str()))
            {
                if(ImGui::Selectable("Everything", false, ImGuiSelectableFlags_DontClosePopups))
                {
                    changed = mask != -1;
                    mask = -1;
                }
                if(ImGui::Selectable("Nothing", false, ImGuiSelectableFlags_DontClosePopups))
                {
                    changed = mask != 0;
                    mask = 0;
                }
                EditorUI::StyledSeparator();
                for(int i = 0; i < PhysicsSettings::MAX_LAYERS; i++)
                {
                    if(physicsSettings.LayerNames[i].empty())
                        continue;

                    ImGui::PushID(i);
                    bool on = (static_cast<Uint>(mask) & (1u << i)) != 0;
                    if(ImGui::Checkbox(std::format("{} [{}]", physicsSettings.LayerNames[i], i).c_str(), &on))
                    {
                        mask = static_cast<int>(on ? (static_cast<Uint>(mask) | (1u << i)) : (static_cast<Uint>(mask) & ~(1u << i)));
                        changed = true;
                    }
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            ImGui::PopID();
            return changed;
        }

        constexpr std::array CAMERA_EASINGS = { "LINEAR", "SINE IN OUT", "QUAD IN OUT", "CUBIC IN OUT", "CUBIC IN", "CUBIC OUT", "EXPO OUT" };
        static_assert(CAMERA_EASINGS.size() == static_cast<size_t>(CameraEasing::COUNT));

        // Easing stored as an int (saved scenes): out of range values show as the runtime reads them
        bool EasingCombo(const char* label, int& easing)
        {
            int value = static_cast<int>(CameraMath::ToEasing(easing));
            if(!EditorUI::TComboBox(label, value, CAMERA_EASINGS))
                return false;
            easing = value;
            return true;
        }

        // One joint of the list. Returns true when REMOVE was clicked. Structure (type, bodies, anchors) applies when the joint is created (Play start),
        // limits, springs, motors and Enabled apply live
        bool DrawJointEntry(Entity owner, JointEntry& joint, bool playing)
        {
            constexpr std::array JOINT_TYPES = { "FIXED", "HINGE", "DISTANCE", "POINT", "SLIDER" };
            constexpr std::array MOTOR_MODES = { "OFF", "VELOCITY", "POSITION" };

            EditorUI::TSeparator(joint.Name.c_str(), !joint.Enabled || joint.Runtime.Broken);
            bool liveChanged = false;
            liveChanged |= EditorUI::TProperty<bool>("Enabled", &joint.Enabled);

            ImGui::BeginDisabled(playing);
            EditorUI::TInputText("Name", joint.Name);
            EditorUI::TComboBox("Type", joint.Type, JOINT_TYPES);
            DrawConnectedEntity(owner, joint.ConnectedEntity);
            EditorUI::TProperty<glm::vec3>("Anchor", &joint.Anchor);
            EditorUI::ItemTooltip("Where the joint holds, in this entity's local space (scaled)");
            if(joint.ConnectedEntity.Get() != 0)
            {
                ImGui::TableNextColumn();
                ImGui::TableNextColumn();
                if(EditorUI::Button("SNAP ANCHOR"))
                {
                    // Anchor at the connected entity's origin: a hinge/point joint turns around it
                    Scene* scene = owner.GetScene();
                    if(const Entity target = scene->FindEntityByUUID(joint.ConnectedEntity))
                        joint.Anchor = glm::vec3(glm::inverse(scene->GetWorldMatrix(owner.Raw())) * glm::vec4(glm::vec3(scene->GetWorldMatrix(target.Raw())[3]), 1.0f));
                }
                EditorUI::ItemTooltip("Moves the anchor to the connected entity's origin");
            }
            if(joint.Type == JointType::DISTANCE)
            {
                EditorUI::TProperty<glm::vec3>("Connected Anchor", &joint.ConnectedAnchor);
                EditorUI::ItemTooltip(joint.ConnectedEntity.Get() != 0 ? "The other end, in the connected entity's local space" : "The other end, in world space");
            }
            if(joint.Type == JointType::HINGE || joint.Type == JointType::SLIDER)
            {
                EditorUI::TProperty<glm::vec3>("Axis", &joint.Axis);
                EditorUI::ItemTooltip(joint.Type == JointType::HINGE ? "Rotation axis, this entity's local space" : "Sliding axis, this entity's local space");
            }
            EditorUI::TProperty<bool>("Collide Connected", &joint.CollideConnected);
            EditorUI::ItemTooltip("Off: the two bodies pass through each other (usual for chains and doors)");
            ImGui::EndDisabled();

            const bool hasLimits = joint.Type == JointType::HINGE || joint.Type == JointType::SLIDER || joint.Type == JointType::DISTANCE;
            if(hasLimits)
            {
                liveChanged |= EditorUI::TProperty<bool>("Limits", &joint.LimitsEnabled);
                if(joint.LimitsEnabled)
                {
                    const bool degrees = joint.Type == JointType::HINGE;
                    liveChanged |= EditorUI::TProperty<float>(degrees ? "Min (deg)" : "Min (m)", &joint.LimitMin, degrees ? -180.0f : (joint.Type == JointType::DISTANCE ? 0.0f : -10000.0f), degrees ? 0.0f : 10000.0f);
                    liveChanged |= EditorUI::TProperty<float>(degrees ? "Max (deg)" : "Max (m)", &joint.LimitMax, 0.0f, degrees ? 180.0f : 10000.0f);
                }
                liveChanged |= EditorUI::TProperty<float>("Spring (Hz)", &joint.SpringFrequency, 0.0f, 100.0f);
                EditorUI::ItemTooltip("0 = rigid. Softens the limits (and the motor's position target)");
                if(joint.SpringFrequency > 0.0f)
                    liveChanged |= EditorUI::TProperty<float>("Spring Damping", &joint.SpringDamping, 0.0f, 10.0f);
            }

            if(joint.Type == JointType::HINGE || joint.Type == JointType::SLIDER)
            {
                liveChanged |= EditorUI::TComboBox("Motor", joint.Motor, MOTOR_MODES);
                if(joint.Motor != JointMotorMode::OFF)
                {
                    const bool hinge = joint.Type == JointType::HINGE;
                    const char* targetLabel = joint.Motor == JointMotorMode::VELOCITY ? (hinge ? "Target (deg/s)" : "Target (m/s)") : (hinge ? "Target (deg)" : "Target (m)");
                    liveChanged |= EditorUI::TProperty<float>(targetLabel, &joint.MotorTarget);
                    liveChanged |= EditorUI::TProperty<float>(hinge ? "Max Torque (Nm)" : "Max Force (N)", &joint.MaxMotorForce, 0.0f, 1000000.0f);
                }
            }

            ImGui::BeginDisabled(playing);
            EditorUI::TProperty<float>("Break Force (N)", &joint.BreakForce, 0.0f, 10000000.0f);
            EditorUI::ItemTooltip("0 = unbreakable. Above it the joint breaks and OnJointBreak runs");
            EditorUI::TProperty<float>("Break Torque (Nm)", &joint.BreakTorque, 0.0f, 10000000.0f);
            ImGui::EndDisabled();

            if(playing)
            {
                if(joint.Runtime.Broken)
                    EditorUI::TString("State", "Broken");
                else if(!joint.Runtime.IsValid())
                    EditorUI::TString("State", "Not created (missing bodies?)");
                else if(joint.Type == JointType::HINGE || joint.Type == JointType::SLIDER || joint.Type == JointType::DISTANCE)
                    EditorUI::TString("Value", joint.Type == JointType::HINGE ? "%.1f deg" : "%.3f m", Core::GetPhysics()->GetJointValue(joint));
                if(liveChanged)
                    Core::GetPhysics()->ApplyJointSettings(joint);
                return false;
            }

            ImGui::TableNextColumn();
            ImGui::TableNextColumn();
            return EditorUI::Button("REMOVE JOINT");
        }

        template <typename XComponent, bool IsRemoveable = true, typename Func>
        void DrawComponent(Entity& entity, const char* name, Func&& function)
        {
            const int64_t hash = SurgeReflect::GetReflection<XComponent>()->GetHash();
            ImGui::PushID(static_cast<int>(hash));

            XComponent& component = entity.GetComponent<XComponent>();
            ComponentStyle style = StyleOf<XComponent>();
            if constexpr(std::is_same_v<XComponent, LightComponent>)
                style.Icon = component.Type == LightType::DIRECTIONAL ? GizmoIcon::DIRECTIONAL_LIGHT : GizmoIcon::POINT_LIGHT;

            bool active = true;
            if constexpr(HasActiveProperty_v<XComponent>)
                active = component.Active;

            // Header: framed tree node (keeps the open state per component type), everything else is drawn on top of it
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6.0f, 5.0f));

            if constexpr(HasActiveProperty_v<XComponent>)
            {
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(5.0f, 5.0f));
                if(ImGui::Checkbox("##Active", &component.Active))
                    OnActiveToggled(component);
                EditorUI::DelayedToolTip(component.Active ? "Enabled" : "Disabled");
                ImGui::PopStyleVar();
                ImGui::SameLine(0.0f, 8.0f);
            }

            const float labelX = ImGui::GetCursorScreenPos().x + ImGui::GetTreeNodeToLabelSpacing();
            const ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_Framed | ImGuiTreeNodeFlags_SpanAvailWidth |
                                             ImGuiTreeNodeFlags_AllowOverlap | ImGuiTreeNodeFlags_FramePadding;
            const bool open = ImGui::TreeNodeEx(reinterpret_cast<void*>(hash), flags, "%s", ""); // Label drawn below, with the icon
            const bool openMenuFromHeader = ImGui::IsItemClicked(ImGuiMouseButton_Right);
            const ImVec2 headerMin = ImGui::GetItemRectMin();
            const ImVec2 headerMax = ImGui::GetItemRectMax();

            // Into the Script Editor: entity.RigidbodyC (or Scene.FindEntity("Name").RigidbodyC)
            if constexpr(LuaAccessorOf<XComponent>() != nullptr)
            {
                if(ImGui::BeginDragDropSource())
                {
                    EditorUI::ComponentPayload payload = {};
                    payload.Entity = static_cast<uint32_t>(entity.Raw());
                    std::snprintf(payload.LuaAccessor, sizeof(payload.LuaAccessor), "%s", LuaAccessorOf<XComponent>());
                    ImGui::SetDragDropPayload(IMGUI_COMPONENT_PAYLOAD, &payload, sizeof(payload));
                    ImGui::TextUnformatted(name);
                    ImGui::TextColored(Colors::TextMuted, "entity.%s, drop it into a script", payload.LuaAccessor);
                    ImGui::EndDragDropSource();
                }
            }

            ImDrawList* drawList = ImGui::GetWindowDrawList();
            const float fontSize = ImGui::GetFontSize();
            const float centerY = (headerMin.y + headerMax.y) * 0.5f;
            const float headerHeight = headerMax.y - headerMin.y;

            // Component color fading out from the right edge, glyph and name
            {
                const ImU32 gradientColor = active ? style.Color : ToU32(Colors::Tone43);
                const ImU32 left = WithAlpha(gradientColor, 0.0f);
                const ImU32 right = WithAlpha(gradientColor, HEADER_GRADIENT_ALPHA);
                EditorUI::AddHorizontalGradient(drawList, ImVec2(headerMax.x - (headerMax.x - headerMin.x) * HEADER_GRADIENT_WIDTH, headerMin.y), headerMax, left, right);
            }
            GizmoIcons::DrawGlyph(drawList, ImVec2(labelX + fontSize * 0.5f, centerY), fontSize * 0.9f, style.Icon, active ? style.Color : ToU32(Colors::Tone43), ImGui::GetColorU32(ImGuiCol_Header));
            {
                EditorUI::ScopedBoldFont font;
                const ImU32 textColor = ImGui::GetColorU32(active ? ImGuiCol_Text : ImGuiCol_TextDisabled);
                drawList->AddText(ImVec2(labelX + fontSize + 7.0f, centerY - fontSize * 0.5f), textColor, name);
            }

            // Prefab override marker (Unity's blue bar): this component differs from the prefab on purpose
            if(sPrefabInfo.Root && sPrefabInfo.Source.IsValid() && PrefabEditing::HasComponentOverrides(sPrefabInfo.Root, sPrefabInfo.Source, ComponentKey<XComponent>()))
            {
                drawList->AddRectFilled(ImVec2(headerMin.x, headerMin.y + 1.0f), ImVec2(headerMin.x + 3.0f, headerMax.y - 1.0f), ToU32(Colors::Asset::Prefab), 1.0f);
                if(ImGui::IsMouseHoveringRect(headerMin, headerMax) && !ImGui::GetDragDropPayload())
                    EditorUI::DelayedToolTip("Overridden on this prefab instance: right click for Revert / Apply to Prefab");
            }

            // Right side: active toggle, options
            bool openMenu = openMenuFromHeader;
            float rightX = headerMax.x - 2.0f;
            {
                const float buttonSize = headerHeight - 4.0f;
                rightX -= buttonSize;
                ImGui::SetCursorScreenPos(ImVec2(rightX, headerMin.y + 2.0f));
                if(EditorUI::KebabButton("##Options", buttonSize))
                    openMenu = true;
            }
            ImGui::SetCursorScreenPos(ImVec2(headerMin.x, headerMax.y + ImGui::GetStyle().ItemSpacing.y));
            ImGui::PopStyleVar();

            if(openMenu)
                ImGui::OpenPopup("##ComponentMenu");

            bool removeComponent = false;
            EditorUI::StyledPopupVars::Push();
            if(ImGui::BeginPopup("##ComponentMenu"))
            {
                removeComponent = DrawComponentMenu(entity, component, name, IsRemoveable);
                EditorUI::EndStyledPopup();
            }
            else
                EditorUI::StyledPopupVars::Pop();

            if(open)
            {
                ImGui::Dummy(ImVec2(0.0f, 1.0f));
                ImGui::Indent(6.0f);
                const float labelWidth = glm::clamp(ImGui::GetContentRegionAvail().x * 0.38f, 90.0f, 170.0f);
                if(ImGui::BeginTable("##ComponentTable", 2, ImGuiTableFlags_SizingFixedFit))
                {
                    ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed, labelWidth);
                    ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);

                    if(!active)
                        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * 0.6f); // Still editable, just reads as off
                    function();
                    if(!active)
                        ImGui::PopStyleVar();

                    ImGui::EndTable();
                }
                ImGui::Unindent(6.0f);
                ImGui::Dummy(ImVec2(0.0f, 6.0f));
                ImGui::TreePop();
            }
            else
                ImGui::Dummy(ImVec2(0.0f, 2.0f));

            if constexpr(IsRemoveable)
            {
                if(removeComponent)
                    Core::AddFrameEndCallback([entity]() mutable {
                        if(entity && entity.HasComponent<XComponent>())
                            entity.RemoveComponent<XComponent>();
                    });
            }

            ImGui::PopID();
        }

        // ------------------------------------------------------------------ Add Component catalog

        struct AddableComponent
        {
            const char* Name;
            const char* Category;
            ComponentStyle Style;
            bool (*Has)(Entity);
            void (*Add)(Entity);
            const char* (*MissingRequirement)(Entity); // nullptr = always addable
        };

        template <typename T>
        void AddDefault(Entity e) { e.AddComponent<T>(); }

        const char* RequiresMesh(Entity e) { return e.HasComponent<MeshComponent>() ? nullptr : "Requires a Mesh component"; }
        const char* ExcludesCharacter(Entity e) { return e.HasComponent<CharacterControllerComponent>() ? "Has a Character Controller" : nullptr; }
        const char* ExcludesRigidbody(Entity e) { return e.HasComponent<RigidbodyComponent>() ? "Has a Rigidbody" : nullptr; }
        const char* RequiresAnimatedParent(Entity e)
        {
            const Entity parent = SceneEditUtils::GetParent(e);
            return parent && parent.HasComponent<AnimatorComponent>() ? nullptr : "Requires a parent with an Animator";
        }
        const char* RequiresCamera(Entity e) { return e.HasComponent<CameraComponent>() ? nullptr : "Requires a Camera component"; }

        const AddableComponent sAddableComponents[] = {
            { "Camera", "RENDERING", StyleOf<CameraComponent>(), &HasComponentOf<CameraComponent>, &AddDefault<CameraComponent>, nullptr },
            { "Sprite Renderer", "RENDERING", StyleOf<SpriteRendererComponent>(), &HasComponentOf<SpriteRendererComponent>,
              [](Entity e) { e.AddComponent<SpriteRendererComponent>(glm::vec4(1.0f)); }, nullptr },
            { "Mesh", "RENDERING", StyleOf<MeshComponent>(), &HasComponentOf<MeshComponent>, &AddDefault<MeshComponent>, nullptr },
            { "Light", "RENDERING", StyleOf<LightComponent>(), &HasComponentOf<LightComponent>, &AddDefault<LightComponent>, nullptr },
            { "Environment", "RENDERING", StyleOf<EnvironmentComponent>(), &HasComponentOf<EnvironmentComponent>, &AddDefault<EnvironmentComponent>, nullptr },
            { "Renderer Settings", "RENDERING", StyleOf<RendererSettingsComponent>(), &HasComponentOf<RendererSettingsComponent>, &AddDefault<RendererSettingsComponent>, nullptr },
            { "GI Volume", "RENDERING", StyleOf<GIVolumeComponent>(), &HasComponentOf<GIVolumeComponent>, &AddDefault<GIVolumeComponent>, nullptr },
            { "Text", "RENDERING", StyleOf<TextComponent>(), &HasComponentOf<TextComponent>, &AddDefault<TextComponent>, nullptr },
            { "Particle System", "RENDERING", StyleOf<ParticleSystemComponent>(), &HasComponentOf<ParticleSystemComponent>, &AddDefault<ParticleSystemComponent>, nullptr },
            { "Animator", "RENDERING", StyleOf<AnimatorComponent>(), &HasComponentOf<AnimatorComponent>, &AddDefault<AnimatorComponent>, &RequiresMesh },
            { "Bone Attachment", "RENDERING", StyleOf<BoneAttachmentComponent>(), &HasComponentOf<BoneAttachmentComponent>, &AddDefault<BoneAttachmentComponent>, &RequiresAnimatedParent },

            { "Rigidbody", "PHYSICS", StyleOf<RigidbodyComponent>(), &HasComponentOf<RigidbodyComponent>, &AddDefault<RigidbodyComponent>, &ExcludesCharacter },
            { "Box Collider", "PHYSICS", StyleOf<BoxColliderComponent>(), &HasComponentOf<BoxColliderComponent>, &AddDefault<BoxColliderComponent>, nullptr },
            { "Sphere Collider", "PHYSICS", StyleOf<SphereColliderComponent>(), &HasComponentOf<SphereColliderComponent>, &AddDefault<SphereColliderComponent>, nullptr },
            { "Capsule Collider", "PHYSICS", StyleOf<CapsuleColliderComponent>(), &HasComponentOf<CapsuleColliderComponent>, &AddDefault<CapsuleColliderComponent>, nullptr },
            { "Cylinder Collider", "PHYSICS", StyleOf<CylinderColliderComponent>(), &HasComponentOf<CylinderColliderComponent>, &AddDefault<CylinderColliderComponent>, nullptr },
            { "Convex Collider", "PHYSICS", StyleOf<ConvexColliderComponent>(), &HasComponentOf<ConvexColliderComponent>, &AddDefault<ConvexColliderComponent>, &RequiresMesh },
            { "Mesh Collider", "PHYSICS", StyleOf<MeshColliderComponent>(), &HasComponentOf<MeshColliderComponent>, &AddDefault<MeshColliderComponent>, &RequiresMesh },
            { "Character Controller", "PHYSICS", StyleOf<CharacterControllerComponent>(), &HasComponentOf<CharacterControllerComponent>, &AddDefault<CharacterControllerComponent>, &ExcludesRigidbody },
            { "Joint", "PHYSICS", StyleOf<JointComponent>(), &HasComponentOf<JointComponent>,
              [](Entity e) { e.AddComponent<JointComponent>().Joints.emplace_back(); }, nullptr }, // One joint to set up
            { "Cloth", "PHYSICS", StyleOf<ClothComponent>(), &HasComponentOf<ClothComponent>, &AddDefault<ClothComponent>, &RequiresMesh },

            { "Script", "SCRIPTING & UI", StyleOf<ScriptComponent>(), &HasComponentOf<ScriptComponent>,
              [](Entity e) { e.AddComponent<ScriptComponent>().Scripts.emplace_back(); }, nullptr }, // One empty slot to drop a script on
            { "UI Canvas", "SCRIPTING & UI", StyleOf<UICanvasComponent>(), &HasComponentOf<UICanvasComponent>, &AddDefault<UICanvasComponent>, nullptr },

            { "Audio Source", "AUDIO", StyleOf<AudioSourceComponent>(), &HasComponentOf<AudioSourceComponent>, &AddDefault<AudioSourceComponent>, nullptr },
            { "Audio Listener", "AUDIO", StyleOf<AudioListenerComponent>(), &HasComponentOf<AudioListenerComponent>, &AddDefault<AudioListenerComponent>, nullptr },

            { "Camera Follow", "CAMERA", StyleOf<CameraFollowComponent>(), &HasComponentOf<CameraFollowComponent>, &AddDefault<CameraFollowComponent>, &RequiresCamera },
            { "Camera Path", "CAMERA", StyleOf<CameraPathComponent>(), &HasComponentOf<CameraPathComponent>, &AddDefault<CameraPathComponent>, nullptr },
            { "Camera Dolly", "CAMERA", StyleOf<CameraDollyComponent>(), &HasComponentOf<CameraDollyComponent>, &AddDefault<CameraDollyComponent>, &RequiresCamera },
            { "Camera Zone", "CAMERA", StyleOf<CameraZoneComponent>(), &HasComponentOf<CameraZoneComponent>, &AddDefault<CameraZoneComponent>, nullptr },

            { "Dont Destroy On Load", "SCENE", StyleOf<DontDestroyOnLoadComponent>(), &HasComponentOf<DontDestroyOnLoadComponent>, &AddDefault<DontDestroyOnLoadComponent>, nullptr },
        };

        // One row of the Add Component list: glyph, name, and why it is unavailable. Returns true when clicked
        bool AddComponentRow(const char* id, const ComponentStyle& style, const char* label, const char* note, bool enabled, bool highlighted)
        {
            const float height = ImGui::GetFrameHeight();
            ImGui::BeginDisabled(!enabled);
            const bool clicked = ImGui::Selectable(id, highlighted, ImGuiSelectableFlags_None, ImVec2(0.0f, height));
            ImGui::EndDisabled();

            const ImVec2 min = ImGui::GetItemRectMin();
            const ImVec2 max = ImGui::GetItemRectMax();
            ImDrawList* drawList = ImGui::GetWindowDrawList();
            const float fontSize = ImGui::GetFontSize();
            const float centerY = (min.y + max.y) * 0.5f;

            GizmoIcons::DrawGlyph(drawList, ImVec2(min.x + 4.0f + fontSize * 0.5f, centerY), fontSize * 0.85f, style.Icon, enabled ? style.Color : ToU32(Colors::Tone43), ImGui::GetColorU32(ImGuiCol_PopupBg));
            drawList->AddText(ImVec2(min.x + fontSize + 12.0f, centerY - fontSize * 0.5f), ImGui::GetColorU32(enabled ? ImGuiCol_Text : ImGuiCol_TextDisabled), label);
            if(note)
            {
                const float noteWidth = ImGui::CalcTextSize(note).x;
                drawList->AddText(ImVec2(max.x - noteWidth - 4.0f, centerY - fontSize * 0.5f), ImGui::GetColorU32(ImGuiCol_TextDisabled), note);
            }
            return clicked;
        }

        bool ContainsCaseInsensitive(std::string_view text, std::string_view lowerNeedle)
        {
            if(lowerNeedle.empty())
                return true;
            auto it = std::search(text.begin(), text.end(), lowerNeedle.begin(), lowerNeedle.end(),
                                  [](char a, char b) { return ::tolower(static_cast<unsigned char>(a)) == b; });
            return it != text.end();
        }

        // ------------------------------------------------------------------ Animation
        // The events of the clip the animator shows, and a button adding one at its current time
        void DrawAnimationEvents(AnimatorComponent& component, bool running)
        {
            AnimatorRuntime& runtime = component.Runtime;
            EditorUI::TSeparator("Events");
            const String& clip = runtime.GetClipName();
            if(clip.empty())
            {
                EditorUI::THint("Pick a clip under Show to give it events", Colors::TextMuted, 14.0f);
                return;
            }

            const float buttonSize = ImGui::GetFrameHeight();
            size_t removeIndex = component.Events.size();
            for(size_t i = 0; i < component.Events.size(); i++)
            {
                AnimationEvent& event = component.Events[i];
                if(event.Clip != clip)
                    continue;

                ImGui::PushID(static_cast<int>(i));
                ImGui::TableNextColumn();
                ImGui::SetNextItemWidth(-FLT_MIN);
                const bool moved = ImGui::DragFloat("##Time", &event.Time, 0.005f, 0.0f, runtime.GetDuration(), "%.2f s", ImGuiSliderFlags_AlwaysClamp);
                if(!running && (moved || ImGui::IsItemActivated()))
                    runtime.SetTime(event.Time); // The pose the event sits on
                EditorUI::ItemHelp("When the event happens in the clip. Drag it to see the pose at that moment");

                ImGui::TableNextColumn();
                ImGui::SetNextItemWidth(-(buttonSize + ImGui::GetStyle().ItemSpacing.x));
                ImGui::InputText("##Name", &event.Name);
                EditorUI::ItemHelp("The name the script gets: function OnAnimationEvent(entity, event, clip)");
                ImGui::SameLine();
                if(EditorUI::Button("X", ImVec2(buttonSize, buttonSize)))
                    removeIndex = i;
                EditorUI::ItemHelp("Removes the event");
                ImGui::PopID();
            }
            if(removeIndex < component.Events.size())
                component.Events.erase(component.Events.begin() + static_cast<ptrdiff_t>(removeIndex));

            ImGui::TableNextColumn();
            ImGui::TableNextColumn();
            if(EditorUI::Button(std::format("ADD EVENT AT {:.2f} s###AddEvent", runtime.GetTime()).c_str()))
                component.Events.emplace_back(clip, "Event", runtime.GetTime());
            EditorUI::ItemHelp("Marks this moment of the clip: move Time to where the blow lands or the foot touches the ground first. When the game plays past it, "
                               "OnAnimationEvent runs in the scripts of this entity, or of the closest parent that has the function");
        }

        // The bones of the parent's model, with a search field
        void DrawBonePicker(BoneAttachmentComponent& component, const Skeleton& skeleton)
        {
            static String sFilter; // One combo is open at a time
            EditorUI::TLabel("Bone");
            ImGui::SetNextItemWidth(-FLT_MIN);
            if(!ImGui::BeginCombo("##Bone", component.Bone.empty() ? "None" : component.Bone.c_str(), ImGuiComboFlags_HeightLarge))
                return;

            if(ImGui::IsWindowAppearing())
            {
                sFilter.clear();
                ImGui::SetKeyboardFocusHere();
            }
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::InputTextWithHint("##Filter", "Search", &sFilter);

            String needle = sFilter;
            std::transform(needle.begin(), needle.end(), needle.begin(), [](char c) { return static_cast<char>(::tolower(static_cast<unsigned char>(c))); });
            for(size_t i = 0; i < skeleton.NodeNames.size(); i++)
            {
                const String& name = skeleton.NodeNames[i];
                if(name.empty() || !ContainsCaseInsensitive(name, needle))
                    continue;
                ImGui::PushID(static_cast<int>(i));
                if(ImGui::Selectable(name.c_str(), name == component.Bone))
                    component.Bone = name;
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }

        // ------------------------------------------------------------------ Mesh materials

        String sMaterialFilter; // Shown once a mesh has more slots than fit comfortably
        constexpr Uint MATERIAL_FILTER_THRESHOLD = 6;

        // An overridden slot's glTF material is released when the mesh loads: rebuilt from the cooked mesh before the override goes
        void ResetMaterialOverride(Ref<Mesh> mesh, Uint slot)
        {
            AssetManager* am = Core::GetAssetManager();
            if(!mesh->GetMaterials()[slot])
            {
                CookedFile file;
                MeshSpecification spec;
                bool read = CookedFileIO::Read(am->GetSidecarPath(mesh->GetID()), AssetType::MESH, MeshBinary::VERSION, file) == CookedFileError::NONE;
                if(read)
                {
                    Rapt0R::Reader payload = file.GetPayload();
                    read = MeshBinary::Read(am->GetContext(), payload, spec);
                }
                if(!read || slot >= spec.Materials.size() || !spec.Materials[slot])
                {
                    EditorStatusBar::Get().Notify(Severity::Error, "Could not read the mesh's own material, re-cook the mesh and try again");
                    return;
                }
                //(Rid) spec.Materials[slot] is the gLTF material which was originally assigned to this slot
                mesh->SetGLTFMaterial(slot, spec.Materials[slot]);
            }
            mesh->ClearMaterialOverride(slot);
            AssetDatabase::Get().Save(mesh->GetID()); // Its .import, then a re-cook
        }

        // Albedo map tinted by the albedo color (what the surface mostly looks like), the plain color without a map
        void DrawMaterialSwatch(Material* material, const ImVec2& min, float size)
        {
            ImDrawList* drawList = ImGui::GetWindowDrawList();
            const ImVec2 max(min.x + size, min.y + size);
            if(!material)
            {
                drawList->AddRectFilled(min, max, ImGui::GetColorU32(Colors::Tone20), 3.0f);
                drawList->AddRect(min, max, ToU32(Colors::ErrorMuted), 3.0f, 0, OUTLINE_THICKNESS);
                return;
            }

            const glm::vec3 albedo = glm::clamp(material->Get<glm::vec3>("Albedo"), glm::vec3(0.0f), glm::vec3(1.0f));
            const ImU32 tint = ImGui::GetColorU32(ImVec4(albedo.x, albedo.y, albedo.z, 1.0f));
            const Ref<Texture2D>& albedoMap = material->GetTexture("AlbedoMap");
            if(albedoMap && material->Get<int>("UseAlbedoMap"))
            {
                const ImTextureID image = static_cast<ImTextureID>(Core::GetRenderer()->GetRHI()->GetImGuiImage(albedoMap->GetRHIImage()));
                drawList->AddImageRounded(image, min, max, ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), tint, 3.0f);
            }
            else
                drawList->AddRectFilled(min, max, tint, 3.0f);
            drawList->AddRect(min, max, ImGui::GetColorU32(Colors::Tone30), 3.0f, 0, 1.0f);
        }

        // What the entity draws right now: MeshLodPicker with the blackboard of the view it is seen in (the Game view while playing, else the
        // active Scene view), one frame old, and the bounds GeometryPass culls and picks with, so it can't disagree with the picture
        void DrawShownLod(const Entity& entity, const MeshComponent& component, const Mesh& mesh)
        {
            Editor* editor = static_cast<Editor*>(Core::GetClient());
            ViewportManager& viewports = editor->GetViewports();
            EditorViewport* view = editor->IsPlaying() ? viewports.GetGameView() : nullptr;
            if(!view)
                view = viewports.GetActiveSceneView();
            const RenderGraph* graph = view ? Core::GetRenderer()->GetViewGraph(view->GetViewID()) : nullptr;
            if(!graph || graph->GetBlackboard().Camera.ScreenHeight < 1.0f)
            {
                EditorUI::TString("Showing", "%s", "no view open");
                return;
            }

            const FrameBlackboard& blackBoard = graph->GetBlackboard();
            const String& windowName = view->GetWindowName(); // "Scene (2)###SceneView2"
            const String viewName = windowName.substr(0, windowName.find("###"));
            const char* SHOWN_HELP = "What this entity draws right now, seen from the view named here: the Game view while playing, otherwise the Scene view "
                                     "last hovered. Every part of the model picks on its own, by its distance (Renderer Settings > Level of Detail); parts "
                                     "narrower than Hide Smaller Than are not drawn at all. "
                                     "The picture can be a frame ahead of this row.";

            if(!blackBoard.Settings.Lod.Enable)
            {
                EditorUI::TString("Showing", "%s", "full detail (LODs off in Renderer Settings)");
                EditorUI::ItemTooltip(SHOWN_HELP);
                return;
            }
            if(component.FirstPerson && blackBoard.Camera.FirstPerson.Enabled) // As GeometryPass decides it
            {
                EditorUI::TString("Showing", "%s", "full detail (first person meshes always are)");
                EditorUI::ItemTooltip(SHOWN_HELP);
                return;
            }

            const MeshLodPicker picker(blackBoard);
            const Frustum frustum(blackBoard.Camera.ViewProjection);
            const glm::mat4& world = entity.GetComponent<TransformComponent>().GetTransform();

            // Skinned meshes are culled and picked with their pose's box (the rest pose without an animator), see SceneRendering
            const AnimatorComponent* animator = mesh.IsSkinned() ? entity.TryGetComponent<AnimatorComponent>() : nullptr;
            const bool posed = animator && animator->Active && animator->Runtime.HasPose() && animator->Runtime.GetMesh() == &mesh;
            const AABB& skinBounds = posed ? animator->Runtime.GetBounds() : mesh.GetRestBounds();

            // A simulated cloth slot draws its own vertices with full detail triangles
            const ClothComponent* cloth = entity.TryGetComponent<ClothComponent>();
            const bool hasCloth = cloth && cloth->Active && cloth->Runtime.IsValid();

            std::array<Uint, SubmeshLods::MAX + 1> parts = {};
            Uint offScreen = 0;
            Uint tooSmall = 0; // LodSettings::MinPixelSize: not drawn, like off screen
            for(const Submesh& submesh : mesh.GetSubmeshes())
            {
                const glm::mat4 transform = mesh.IsSkinned() ? world : world * submesh.Transform;
                const AABB& bounds = mesh.IsSkinned() ? skinBounds : submesh.BoundingBox;
                if(!frustum.IntersectsAABB(bounds, transform))
                {
                    offScreen++;
                    continue;
                }
                if(!(component.FirstPerson && blackBoard.Camera.FirstPerson.Enabled) && picker.IsTooSmall(bounds, transform))
                {
                    tooSmall++;
                    continue;
                }
                const bool clothPart = hasCloth && (cloth->MaterialSlot < 0 || static_cast<Uint>(cloth->MaterialSlot) == submesh.MaterialIndex);
                parts[clothPart ? 0 : picker.Pick(submesh, bounds, transform)]++;
            }

            constexpr std::array<const char*, SubmeshLods::MAX + 1> NAMES = { "full detail", "level 1 (1/2)", "level 2 (1/4)", "level 3 (1/8)" };
            String text;
            const Uint shownParts = parts[0] + parts[1] + parts[2] + parts[3];
            if(shownParts == 0 && tooSmall > 0)
                text = std::format("too small to draw in {} (under {:.1f} px)", viewName, blackBoard.Settings.Lod.MinPixelSize);
            else if(shownParts == 0)
                text = std::format("off screen in {}", viewName);
            else
            {
                const bool oneLevel = std::count(parts.begin(), parts.end(), 0u) == static_cast<std::ptrdiff_t>(parts.size() - 1);
                for(Uint lod = 0; lod <= SubmeshLods::MAX; lod++)
                {
                    if(parts[lod] == 0)
                        continue;
                    if(!text.empty())
                        text += ", ";
                    text += oneLevel ? String(NAMES[lod]) : std::format("{}: {} part{}", NAMES[lod], parts[lod], parts[lod] == 1 ? "" : "s");
                }
                text[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(text[0])));
                if(tooSmall > 0)
                    text += std::format(", {} too small", tooSmall);
                if(offScreen > 0)
                    text += std::format(", {} off screen", offScreen);
                text += std::format(" in {}", viewName);
                if(blackBoard.Settings.Lod.ForceLod >= 0)
                    text += " (forced in Debug Views)";
            }
            EditorUI::TString("Showing", "%s", text.c_str());
            EditorUI::ItemTooltip(SHOWN_HELP);
        }

        // The model's simpler copies (MeshCooker::BuildLods): triangles drawn per level, its Generate LODs import setting and the level drawn now
        void DrawMeshLods(const Entity& entity, const MeshComponent& component)
        {
            const Ref<Mesh> mesh = component.MeshAsset.As<Mesh>();
            AssetManager* am = Core::GetAssetManager();
            const AssetID id = mesh->GetID();
            if(HasFlag(am->GetMetadata(id).Flags, AssetFlags::MEMORY))
                return; // Built-in shapes are a few hundred triangles at most: none

            // The setting is the model's .import file: read again only when another mesh shows (or this one was reloaded), never per frame
            static uint64_t sCachedSerial = 0;
            static bool sGenerate = true;
            if(sCachedSerial != mesh->GetSerial())
            {
                sCachedSerial = mesh->GetSerial();
                sGenerate = AssetDatabase::Get().GetImportSettings(id).GenerateLods;
            }

            Uint levels = 0;
            std::array<uint64_t, SubmeshLods::MAX + 1> triangles = {}; // A part without a level draws its simplest one there
            for(const Submesh& submesh : mesh->GetSubmeshes())
            {
                levels = std::max(levels, submesh.Lods.Count);
                for(Uint lod = 0; lod <= SubmeshLods::MAX; lod++)
                    triangles[lod] += submesh.GetLodIndexCount(std::min(lod, submesh.Lods.Count)) / 3;
            }

            bool generate = sGenerate;
            const bool playing = static_cast<Editor*>(Core::GetClient())->IsPlaying();
            const bool cooking = AssetDatabase::Get().IsCooking(id);
            ImGui::BeginDisabled(playing || cooking);
            const bool changed = EditorUI::TCheckbox(cooking ? "Generate LODs (importing...)" : "Generate LODs", &generate);
            ImGui::EndDisabled();
            EditorUI::TRowHelp("Simpler copies of this model that far away entities draw instead (Renderer Settings > Level of Detail). Made when the model "
                               "is imported: half, a quarter and an eighth of the triangles of every part with at least 512. Turn it off for a model whose "
                               "copies look wrong from afar, it then always draws in full detail.\n\nChanging it imports the model again in the background "
                               "(the status bar shows it), then every entity using it shows the new one. Not while playing.",
                               generate, true);
            if(changed)
            {
                ImportSettings settings = AssetDatabase::Get().GetImportSettings(id);
                settings.GenerateLods = generate;
                AssetDatabase::Get().SetImportSettings(id, settings); // Queues the cook, the Editor moves the scene's meshes to the new one when it's done
                sCachedSerial = 0;
            }

            if(levels == 0)
                EditorUI::TString("Triangles", "%llu (%s)", static_cast<unsigned long long>(triangles[0]), sGenerate ? "no part is large enough for LODs" : "LODs off");
            else
            {
                String text = std::format("{}", triangles[0]);
                for(Uint lod = 1; lod <= levels; lod++)
                    text += std::format(" > {}", triangles[lod]);
                EditorUI::TString("Triangles", "%s", text.c_str());
                EditorUI::ItemTooltip("Full detail, then every simpler copy (Renderer Settings > Debug Views > Force LOD shows them)");
                DrawShownLod(entity, component, *mesh);
            }
        }

        void DrawMaterialSlots(Ref<Mesh> mesh)
        {
            AssetManager* am = Core::GetAssetManager();
            Editor* editor = static_cast<Editor*>(Core::GetClient());
            const Uint slotCount = static_cast<Uint>(mesh->GetMaterials().size());
            const bool builtIn = HasFlag(am->GetMetadata(mesh->GetID()).Flags, AssetFlags::MEMORY);

            const String title = slotCount == 1 ? String("Material") : std::format("Materials ({})", slotCount);
            EditorUI::TSeparator(title.c_str());
            if(builtIn)
                EditorUI::THint("Built-in mesh: overrides change every entity using it and are not saved with the project", Colors::Warning, 14.0f, "Hint");

            Vector<Uint> submeshCounts(slotCount, 0);
            for(const Submesh& submesh : mesh->GetSubmeshes())
            {
                if(submesh.MaterialIndex < slotCount)
                    submeshCounts[submesh.MaterialIndex]++;
            }

            String filter;
            if(slotCount > MATERIAL_FILTER_THRESHOLD)
            {
                ImGui::TableNextColumn();
                ImGui::TableNextColumn();
                ImGui::SetNextItemWidth(-FLT_MIN);
                ImGui::InputTextWithHint("##MaterialFilter", "Filter by material name", &sMaterialFilter);
                filter = sMaterialFilter;
                std::transform(filter.begin(), filter.end(), filter.begin(), [](char c) { return static_cast<char>(::tolower(static_cast<unsigned char>(c))); });
            }

            // Highlight every slot while a material is dragged over the Inspector
            bool acceptsDrag = false;
            if(const ImGuiPayload* drag = ImGui::GetDragDropPayload(); drag && drag->IsDataType(CONTENT_BROWSER_PAYLOAD))
                acceptsDrag = am->GetMetadata(*static_cast<const AssetID*>(drag->Data)).Type == AssetType::MATERIAL;

            int resetSlot = -1;
            for(Uint i = 0; i < slotCount; i++)
            {
                Ref<Material> material = mesh->GetMaterialAtIndex(i);
                if(!filter.empty() && (!material || !ContainsCaseInsensitive(material->GetName(), filter)))
                    continue;

                const bool overridden = mesh->HasOverride(i);
                ImGui::PushID(static_cast<int>(i));

                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                ImGui::TextColored(Colors::TextMuted, "Slot %u", i);
                EditorUI::DelayedToolTip(std::format("Used by {} submesh{}", submeshCounts[i], submeshCounts[i] == 1 ? "" : "es").c_str());
                ImGui::TableNextColumn();

                const float frameHeight = ImGui::GetFrameHeight();
                constexpr float spacing = 4.0f;

                DrawMaterialSwatch(material.Raw(), ImGui::GetCursorScreenPos(), frameHeight);
                ImGui::Dummy(ImVec2(frameHeight, frameHeight));
                ImGui::SameLine(0.0f, spacing);

                // Name on the left, where the material comes from on the right
                const float buttonWidth = ImGui::GetContentRegionAvail().x - (overridden ? frameHeight + spacing : 0.0f);
                const ImVec4 border = acceptsDrag ? Colors::Accent : (material ? Colors::Tone30 : Colors::ErrorMuted);
                ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 2.0f);
                ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, OUTLINE_THICKNESS);
                ImGui::PushStyleColor(ImGuiCol_Border, border);
                ImGui::PushStyleColor(ImGuiCol_Button, Colors::Tone20);
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Colors::Tone07);
                ImGui::PushStyleColor(ImGuiCol_ButtonActive, Colors::Tone11);
                const bool clicked = ImGui::Button("##Material", ImVec2(std::max(buttonWidth, frameHeight), 0.0f));
                ImGui::PopStyleColor(4);
                ImGui::PopStyleVar(2);

                const ImVec2 buttonMin = ImGui::GetItemRectMin();
                const ImVec2 buttonMax = ImGui::GetItemRectMax();
                {
                    ImDrawList* drawList = ImGui::GetWindowDrawList();
                    const char* tag = !material ? "" : (overridden ? "OVERRIDE" : (material->GetID() ? "ASSET" : "glTF"));
                    const ImU32 tagColor = overridden ? ImGui::GetColorU32(Colors::Accent) : ImGui::GetColorU32(Colors::TextMuted);
                    const float tagWidth = ImGui::CalcTextSize(tag).x;
                    const float textY = (buttonMin.y + buttonMax.y - ImGui::GetTextLineHeight()) * 0.5f;
                    const float padding = ImGui::GetStyle().FramePadding.x;

                    drawList->AddText(ImVec2(buttonMax.x - padding - tagWidth, textY), tagColor, tag);

                    drawList->PushClipRect(buttonMin, ImVec2(buttonMax.x - padding - tagWidth - 8.0f, buttonMax.y), true);
                    {
                        EditorUI::ScopedBoldFont bold;
                        const char* name = material ? material->GetName().c_str() : "Missing material";
                        const ImU32 nameColor = material ? ImGui::GetColorU32(ImGuiCol_Text) : ToU32(Colors::ErrorSoft);
                        drawList->AddText(ImVec2(buttonMin.x + padding, (buttonMin.y + buttonMax.y - ImGui::GetTextLineHeight()) * 0.5f), nameColor, name);
                    }
                    drawList->PopClipRect();
                }

                if(clicked && material)
                    editor->GetPanelManager().GetPanel<MaterialEditorPanel>()->OpenMaterial(material, mesh, i);
                EditorUI::DelayedToolTip(material ? "Click: edit in the Material Editor, right click: more\nDrop a MATERIAL here to override this slot for every entity using this mesh"
                                                  : "Drop a MATERIAL here to fill this slot");

                if(ImGui::BeginDragDropTarget())
                {
                    if(const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(CONTENT_BROWSER_PAYLOAD))
                    {
                        SG_ASSERT(payload->DataSize == sizeof(AssetID), "Payload size mismatch!");
                        const AssetID dropped = *static_cast<const AssetID*>(payload->Data);
                        if(am->GetMetadata(dropped).Type == AssetType::MATERIAL)
                        {
                            if(Ref<Material> newMaterial = am->Load<Material>(dropped))
                            {
                                mesh->SetMaterialOverride(i, newMaterial);
                                AssetDatabase::Get().Save(mesh->GetID()); // Only the mesh (its .import + a re-cook): saving the material would also write its unsaved Material Editor edits
                            }
                        }
                        else
                            EditorStatusBar::Get().Notify(Severity::Warn, "Mesh slots take MATERIAL assets");
                    }
                    ImGui::EndDragDropTarget();
                }

                if(EditorUI::BeginStyledPopupContextItem("##SlotMenu"))
                {
                    if(EditorUI::StyledMenuItem("Edit in Material Editor", nullptr, nullptr, static_cast<bool>(material)))
                        editor->GetPanelManager().GetPanel<MaterialEditorPanel>()->OpenMaterial(material, mesh, i);
                    if(EditorUI::StyledMenuItem("Show in Content Browser", nullptr, nullptr, material && material->GetID()))
                        editor->GetPanelManager().GetPanel<ContentBrowserPanel>()->SetSelectedAsset(material->GetID());
                    EditorUI::StyledSeparator();
                    if(EditorUI::StyledMenuItem("Reset to Mesh Material", nullptr, nullptr, overridden))
                        resetSlot = static_cast<int>(i);
                    EditorUI::EndStyledPopup();
                }

                if(overridden)
                {
                    ImGui::SameLine(0.0f, spacing);
                    if(EditorUI::CrossButton("##ResetOverride", frameHeight, "Remove the override: back to the mesh's own material"))
                        resetSlot = static_cast<int>(i);
                }

                ImGui::PopID();
            }

            if(resetSlot >= 0)
                ResetMaterialOverride(mesh, static_cast<Uint>(resetSlot));
        }

        // A SCRIPT dropped on the Inspector fills the first empty slot of the Script component (added when missing), else gets a new slot
        void AddDroppedScript(Entity entity, AssetID scriptID)
        {
            SG_ASSERT(Core::GetAssetManager()->GetMetadata(scriptID).Type == AssetType::SCRIPT, "AddDroppedScript expects a SCRIPT asset");
            ScriptComponent& component = entity.HasComponent<ScriptComponent>() ? entity.GetComponent<ScriptComponent>() : entity.AddComponent<ScriptComponent>();
            const auto emptySlot = std::find_if(component.Scripts.begin(), component.Scripts.end(), [](const ScriptEntry& entry) { return !entry.ScriptAsset; });
            ScriptEntry& entry = emptySlot != component.Scripts.end() ? *emptySlot : component.Scripts.emplace_back();
            entry.ScriptAsset = Core::GetAssetManager()->Load<Script>(scriptID);
        }

        // The SCRIPT asset dragged from the Content Browser right now, or an invalid ID
        AssetID GetDraggedScript()
        {
            const ImGuiPayload* drag = ImGui::GetDragDropPayload();
            if(!drag || !drag->IsDataType(CONTENT_BROWSER_PAYLOAD))
                return AssetID(0);

            const AssetID dragged = *static_cast<const AssetID*>(drag->Data);
            return Core::GetAssetManager()->GetMetadata(dragged).Type == AssetType::SCRIPT ? dragged : AssetID(0);
        }
    } // namespace

    void InspectorPanel::Init(void*)
    {
        mCode = GetStaticCode();
    }

    void InspectorPanel::Render(bool* show)
    {
        if(!*show)
            return;

        if(ImGui::Begin(PanelCodeToString(mCode), show))
        {
            // The active entity of the selection. With several selected, EditorHistory copies the fields edited here to the others
            Editor* editor = static_cast<Editor*>(Core::GetClient());
            Entity entity = editor->GetSelectedEntity();
            if(!entity)
            {
                ImGui::SetCursorPosY(ImGui::GetCursorPosY() + glm::max(ImGui::GetContentRegionAvail().y * 0.35f, 8.0f));
                {
                    EditorUI::ScopedBoldFont font;
                    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                    EditorUI::TextCentered("Nothing selected");
                    ImGui::PopStyleColor();
                }
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                EditorUI::TextCentered("Select an entity in the Hierarchy or a Scene view");
                ImGui::PopStyleColor();
            }
            else
            {
                sPrefabInfo = PrefabEditing::Describe(entity);
                DrawEntityHeader(entity);
                if(const size_t count = editor->GetSelection().GetCount(); count > 1)
                {
                    ImGui::PushTextWrapPos(0.0f);
                    ImGui::TextDisabled("%zu items selected: The EDITS apply to all that have the component", count);
                    ImGui::PopTextWrapPos();
                }
                DrawPrefabBar(entity);
                DrawComponents(entity);
                DrawAddComponentButton(entity);
                sPrefabInfo = {};

                // A SCRIPT dropped anywhere on the panel is added to the entity (slots and the Add Script button take it themselves: the smallest target wins)
                if(GetDraggedScript().Get() != 0 && !editor->IsPlaying() && ImGui::BeginDragDropTargetCustom(ImGui::GetCurrentWindow()->InnerRect, ImGui::GetID("##InspectorScriptDrop")))
                {
                    if(const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(CONTENT_BROWSER_PAYLOAD))
                        AddDroppedScript(entity, *static_cast<const AssetID*>(payload->Data));
                    ImGui::EndDragDropTarget();
                }
            }
        }
        ImGui::End();
    }

    void InspectorPanel::DrawEntityHeader(Entity& entity)
    {
        const GizmoIcons::EntityIcon icon = GizmoIcons::GetEntityIcon(entity);
        ImDrawList* drawList = ImGui::GetWindowDrawList();

        // Type glyph
        const float badgeSize = 44.0f;
        const ImVec2 start = ImGui::GetCursorScreenPos();
        const ImVec2 badgeMax(start.x + badgeSize, start.y + badgeSize);
        GizmoIcons::DrawGlyph(drawList, ImVec2(start.x + badgeSize * 0.5f, start.y + badgeSize * 0.5f), badgeSize * 0.7f, icon.Icon, icon.Color, ImGui::GetColorU32(ImGuiCol_WindowBg));

        // Name, ID and component 
        ImGui::SetCursorScreenPos(ImVec2(badgeMax.x + 8.0f, start.y));
        ImGui::BeginGroup();
        {
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6.0f, 4.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 3.0f);
            ImGui::SetNextItemWidth(-FLT_MIN);
            {
                EditorUI::ScopedBoldFont font;
                ImGui::InputTextWithHint("##EntityName", "Name", &entity.GetComponent<NameComponent>().Name);
            }
            ImGui::PopStyleVar(2);

            const uint64_t id = entity.GetComponent<IDComponent>().ID.Get();
            ImGui::TextDisabled("ID %llu", static_cast<unsigned long long>(id));
            if(ImGui::IsItemHovered())
            {
                ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                EditorUI::DelayedToolTip("Click to copy");
            }
            if(ImGui::IsItemClicked())
            {
                ImGui::SetClipboardText(std::to_string(id).c_str());
                EditorStatusBar::Get().Notify(Severity::Info, "Entity ID copied to the clipboard", 2.0f);
            }

            const int count = CountVisibleComponents(entity);
            ImGui::SameLine();
            ImGui::TextDisabled("|  %d component%s", count, count == 1 ? "" : "s");
        }
        ImGui::EndGroup();

        // Below whichever is taller
        ImGui::SetCursorScreenPos(ImVec2(start.x, glm::max(badgeMax.y, ImGui::GetItemRectMax().y) + 6.0f));

        ImGui::Separator();
        ImGui::Dummy(ImVec2(0.0f, 2.0f));
    }

    void InspectorPanel::DrawPrefabBar(Entity& entity)
    {
        const PrefabEditing::InstanceInfo& info = sPrefabInfo;
        if(!info.Root)
            return;

        Editor* editor = static_cast<Editor*>(Core::GetClient());
        AssetManager* assetManager = Core::GetAssetManager();
        const bool playing = editor->IsPlaying();
        const AssetID prefabID = info.Asset ? info.Asset->GetID() : info.Root.GetComponent<PrefabInstanceComponent>().Prefab;
        const String prefabName = assetManager->IsRegistered(prefabID) ? Filesystem::GetFilenameWithExt(assetManager->GetMetadata(prefabID).RelativePath) : String("Missing prefab");

        ImGui::PushID("##PrefabBar");
        {
            EditorUI::ScopedBoldFont font;
            ImGui::TextColored(info.Asset ? Colors::Asset::Prefab : Colors::ErrorSoft, "PREFAB");
        }
        ImGui::SameLine();
        ImGui::TextUnformatted(prefabName.c_str());
        if(!info.IsRoot)
        {
            ImGui::SameLine();
            ImGui::TextDisabled(info.Source.IsValid() ? "// Part of '%s'" : "// Added to '%s'", SceneEditUtils::GetName(info.Root).c_str());
        }
        if(!info.Asset)
            EditorUI::DelayedToolTip("The prefab asset is MISSING: the instance keeps its data; Unpack turns it into plain entities");

        const Vector<PrefabOverride>& overrides = PrefabEditing::GetOverrides(info.Root);
        ImGui::BeginDisabled(playing || !info.Asset);
        if(ImGui::SmallButton("OPEN"))
            Core::AddFrameEndCallback([editor, prefabID]() { editor->OpenPrefab(prefabID); });
        EditorUI::DelayedToolTip("Edit the prefab in Prefab Mode");
        ImGui::SameLine();
        if(ImGui::SmallButton("SELECT"))
        {
            auto* cb = editor->GetPanelManager().GetPanel<ContentBrowserPanel>();
            //cb->Open() //TODO
            cb->SetSelectedAsset(prefabID);
        }
        EditorUI::DelayedToolTip("Show the prefab in the Content Browser");
        ImGui::SameLine();
        const String overridesLabel = std::format("OVERRIDES ({})###Overrides", overrides.size());
        if(ImGui::SmallButton(overridesLabel.c_str()))
            ImGui::OpenPopup("##PrefabOverrides");
        EditorUI::DelayedToolTip("What this instance changes compared to the Prefab Asset; Kept when the prefab changes");
        ImGui::EndDisabled();

        EditorUI::StyledPopupVars::Push();
        if(ImGui::BeginPopup("##PrefabOverrides"))
        {
            const Entity root = info.Root;
            EditorUI::MenuHeader(std::format("{} OVERRIDE{}", overrides.size(), overrides.size() == 1 ? "" : "S").c_str());
            if(overrides.empty())
                ImGui::TextDisabled("Same as the prefab (name, position and rotation of the root are always its own)");

            const float buttonsWidth = ImGui::CalcTextSize("APPLY").x + ImGui::CalcTextSize("REVERT").x + ImGui::GetStyle().FramePadding.x * 4.0f + ImGui::GetStyle().ItemSpacing.x * 2.0f;
            for(size_t i = 0; i < overrides.size(); i++)
            {
                const PrefabOverride item = overrides[i];
                ImGui::PushID(static_cast<int>(i));
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(PrefabEditing::DescribeOverride(root, item).c_str());
                ImGui::SameLine(0.0f, 12.0f);
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - buttonsWidth)); // Buttons on the right edge
                if(ImGui::SmallButton("APPLY"))
                    Core::AddFrameEndCallback([root, item]() { PrefabEditing::Apply(root, item); });
                EditorUI::DelayedToolTip("Write this value into the prefab: Every instance is updated");
                ImGui::SameLine();
                if(ImGui::SmallButton("REVERT"))
                    Core::AddFrameEndCallback([root, item]() { PrefabEditing::Revert(root, item); });
                EditorUI::DelayedToolTip("Back to the prefab's default values");
                ImGui::PopID();
            }

            EditorUI::StyledSeparator();
            if(EditorUI::StyledMenuItem("APPLY All", nullptr, nullptr, !overrides.empty()))
                Core::AddFrameEndCallback([root]() { PrefabEditing::ApplyAll(root); });
            if(EditorUI::StyledMenuItem("REVERT All"))
                Core::AddFrameEndCallback([root]() { PrefabEditing::RevertAll(root); });
            EditorUI::DelayedToolTip("Every override, and the entities added to this instance");
            EditorUI::StyledSeparator();
            if(EditorUI::StyledMenuItem("Unpack Prefab"))
                Core::AddFrameEndCallback([root]() { PrefabEditing::Unpack(root); });
            EditorUI::DelayedToolTip("Plain entities from now on: no longer updated by the prefab");
            EditorUI::EndStyledPopup();
        }
        else
            EditorUI::StyledPopupVars::Pop();

        ImGui::PopID();
        ImGui::Separator();
        ImGui::Dummy(ImVec2(0.0f, 2.0f));
        (void)entity;
    }

    void InspectorPanel::DrawAddComponentButton(Entity& entity)
    {
        ImGui::Dummy(ImVec2(0.0f, 6.0f));

        const float width = glm::min(ImGui::GetContentRegionAvail().x, 240.0f);
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (ImGui::GetContentRegionAvail().x - width) * 0.5f);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8.0f, 7.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 2.0f);
        ImGui::PushStyleColor(ImGuiCol_Button, Colors::Tone20);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Colors::Tone07);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, Colors::Tone11);
        bool openPopup = false;
        {
            EditorUI::ScopedBoldFont font;
            openPopup = ImGui::Button("+  Add Component", ImVec2(width, 0.0f));
        }
        ImGui::PopStyleColor(3);
        ImGui::PopStyleVar(2);

        if(openPopup)
        {
            mAddComponentSearch.clear();
            ImGui::OpenPopup("##AddComponent");
        }

        // Below the button, as wide as it
        const ImVec2 buttonMin = ImGui::GetItemRectMin();
        ImGui::SetNextWindowPos(ImVec2(buttonMin.x, ImGui::GetItemRectMax().y + 2.0f), ImGuiCond_Appearing);
        ImGui::SetNextWindowSizeConstraints(ImVec2(width, 0.0f), ImVec2(glm::max(width, 260.0f), 420.0f));

        EditorUI::StyledPopupVars::Push();
        if(!ImGui::BeginPopup("##AddComponent"))
        {
            EditorUI::StyledPopupVars::Pop();
            ImGui::Dummy(ImVec2(0.0f, 8.0f));
            return;
        }

        if(ImGui::IsWindowAppearing())
            ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(-FLT_MIN);
        const bool enterPressed = ImGui::InputTextWithHint("##Search", "Search components...", &mAddComponentSearch, ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::SetNavCursorVisible(false);

        String needle = mAddComponentSearch;
        std::transform(needle.begin(), needle.end(), needle.begin(), [](char c) { return static_cast<char>(::tolower(static_cast<unsigned char>(c))); });
        const bool searching = !needle.empty();

        // The first addable match is highlighted and taken by Enter
        const AddableComponent* firstMatch = nullptr;
        for(const AddableComponent& item : sAddableComponents)
        {
            if(ContainsCaseInsensitive(item.Name, needle) && !item.Has(entity) && !(item.MissingRequirement && item.MissingRequirement(entity)))
            {
                firstMatch = &item;
                break;
            }
        }

        const AddableComponent* toAdd = nullptr;

        // A copied component this entity does not have yet
        if(sComponentClipboard.IsValid() && sComponentClipboard.Has && !sComponentClipboard.Has(entity) && !static_cast<Editor*>(Core::GetClient())->IsPlaying())
        {
            const String label = std::format("Paste {}", sComponentClipboard.DisplayName);
            if(ContainsCaseInsensitive(label, needle))
            {
                EditorUI::StyledSeparator();
                if(AddComponentRow("##PasteComponent", ComponentStyle { GizmoIcon::ENTITY, ToU32(Colors::Accent) }, label.c_str(), "CLIPBOARD", true, false))
                    PasteComponent(entity);
            }
        }

        const char* category = nullptr;
        bool anyShown = false;
        for(const AddableComponent& item : sAddableComponents)
        {
            if(!ContainsCaseInsensitive(item.Name, needle))
                continue;

            if(!searching && (!category || strcmp(category, item.Category) != 0))
            {
                EditorUI::ScopedBoldFont font;
                category = item.Category;
                ImGui::TextColored(Colors::Hint, "%s", item.Category);
                EditorUI::StyledSeparator();
            }
            else if(searching && !anyShown)
                EditorUI::StyledSeparator();

            anyShown = true;

            const bool has = item.Has(entity);
            const char* missing = (!has && item.MissingRequirement) ? item.MissingRequirement(entity) : nullptr;
            ImGui::PushID(item.Name);
            if(AddComponentRow("##Item", item.Style, item.Name, has ? "ADDED" : nullptr, !has && !missing, &item == firstMatch && searching))
                toAdd = &item;
            if(missing)
                EditorUI::ItemTooltip(missing);
            ImGui::PopID();
        }

        if(!anyShown)
            ImGui::TextDisabled("No component matches \"%s\"", mAddComponentSearch.c_str());

        if(enterPressed && firstMatch)
            toAdd = firstMatch;
        if(toAdd)
        {
            toAdd->Add(entity);
            ImGui::CloseCurrentPopup();
        }

        ImGui::EndPopup();
        EditorUI::StyledPopupVars::Pop();
        ImGui::Dummy(ImVec2(0.0f, 8.0f));
    }

    void InspectorPanel::DrawComponents(Entity& entity)
    {
        if(entity.HasComponent<TransformComponent>())
        {
            TransformComponent& component = entity.GetComponent<TransformComponent>();
            DrawComponent<TransformComponent, false>(entity, "Transform", [&component, this]() {
                if(EditorUI::TVec3Control("Position", component.Position, 0.0f, 0.05f))
                    component.MarkDirty();
                if(EditorUI::TVec3Control("Rotation", component.Rotation, 0.0f, 0.5f))
                    component.MarkDirty();
                if(EditorUI::TVec3Control("Scale", component.Scale, 1.0f, 0.01f, &mUniformScale))
                    component.MarkDirty();
            });
        }

        if(entity.HasComponent<CameraComponent>())
        {
            CameraComponent& component = entity.GetComponent<CameraComponent>();
            DrawComponent<CameraComponent>(entity, "Camera", [&component, entity]() {
                RuntimeCamera& camera = component.Camera;
                EditorUI::TLabel("Transform");
                if(EditorUI::Button("COPY FROM SCENE VIEW"))
                    static_cast<Editor*>(Core::GetClient())->CopySceneViewTransform(entity);
                EditorUI::ItemTooltip("Moves this camera to where the Scene view looks from, so the game shows what you see there now. Fly to a good uwu shot, then press this (Ctrl+Shift+F does the same)");
                EditorUI::TProperty<bool>("Primary", &component.Primary);

                RuntimeCamera::ProjectionType projection = camera.GetProjectionType();
                constexpr auto projectionTypeStrings = std::array { "PERSPECTIVE", "ORTHOGRAPHIC" };
                if(EditorUI::TComboBox("Projection", projection, projectionTypeStrings))
                    camera.SetProjectionType(projection);

                if(camera.GetProjectionType() == RuntimeCamera::ProjectionType::Perspective)
                {
                    float verticalFOV = camera.GetPerspectiveVerticalFOV();
                    if(EditorUI::TProperty<float>("Vertical FOV", &verticalFOV)) // In degree
                        camera.SetPerspectiveVerticalFOV(verticalFOV);
                    EditorUI::TSlider<float>("First Person FOV", &component.FirstPersonFOV, 20.0f, 120.0f, "%.0f deg");
                    EditorUI::THint("The field of view of meshes with First Person ticked (hands, weapon). Narrower than the world's, so they don't stretch",
                                    Colors::TextMuted, 14.0f, "Hint");

                    float nearClip = camera.GetPerspectiveNearClip();
                    if(EditorUI::TProperty<float>("Near Clip", &nearClip))
                        camera.SetPerspectiveNearClip(nearClip);

                    float farClip = camera.GetPerspectiveFarClip();
                    if(EditorUI::TProperty<float>("Far Clip", &farClip))
                        camera.SetPerspectiveFarClip(farClip);
                }
                else
                {
                    float orthoSize = camera.GetOrthographicSize();
                    if(EditorUI::TProperty<float>("Size", &orthoSize))
                        camera.SetOrthographicSize(orthoSize);

                    float nearClip = camera.GetOrthographicNearClip();
                    if(EditorUI::TProperty<float>("Near Clip", &nearClip))
                        camera.SetOrthographicNearClip(nearClip);

                    float farClip = camera.GetOrthographicFarClip();
                    if(EditorUI::TProperty<float>("Far Clip", &farClip))
                        camera.SetOrthographicFarClip(farClip);
                }

                EditorUI::TSeparator("Aspect");
                EditorUI::TProperty<bool>("Fixed Aspect Ratio", &component.FixedAspectRatio);
                if(component.FixedAspectRatio)
                {
                    glm::vec2 aspectRatio = camera.GetAspectRatio();
                    if(EditorUI::TProperty<glm::vec2>("Aspect Ratio", &aspectRatio))
                        camera.SetAspectRatio(aspectRatio);
                }
            });
        }

        if(entity.HasComponent<SpriteRendererComponent>())
        {
            SpriteRendererComponent& component = entity.GetComponent<SpriteRendererComponent>();
            DrawComponent<SpriteRendererComponent>(entity, "Sprite Renderer", [&component]() {
                DrawAssetDropSlot<Texture2D>("Texture", component.TextureAsset, AssetType::TEXTURE2D, "None (Texture2D)");
                EditorUI::TProperty<glm::vec4, EditorUI::CustomPropertyFlag::Color4>("Color", &component.Color);
                EditorUI::TProperty<bool>("Billboard", &component.Billboard);
            });
        }

        if(entity.HasComponent<MeshComponent>())
        {
            MeshComponent& component = entity.GetComponent<MeshComponent>();
            DrawComponent<MeshComponent>(entity, "Mesh", [&component, &entity]() {
                DrawAssetDropSlot<Mesh>("Mesh", component.MeshAsset, AssetType::MESH, "None (Mesh)");
                if(!component.MeshAsset)
                    return;

                ImGui::BeginDisabled(component.FirstPerson);
                EditorUI::TProperty<bool>("Drop Shadow", &component.DropShadow);
                ImGui::EndDisabled();
                EditorUI::TProperty<bool>("First Person", &component.FirstPerson);
                EditorUI::THint("For the player's own hands and weapon. The Game view draws them in front of the world with the camera's First Person FOV, steady while it shakes, "
                                "never culled and without a shadow. Scene views show them like any mesh. Turn them off (MeshC.Active) while another camera is on screen",
                                Colors::TextMuted, 14.0f, "Hint");
                const Mesh* mesh = component.MeshAsset.As<Mesh>().Raw();
                const bool tracedByGI = mesh && !mesh->IsSkinned() && !component.FirstPerson;
                ImGui::BeginDisabled(!tracedByGI);
                EditorUI::TProperty<bool>("Affects GI", &component.AffectsGI);
                ImGui::EndDisabled();
                DrawMeshLods(entity, component);
                DrawMaterialSlots(component.MeshAsset.As<Mesh>());
            });
        }

        if(entity.HasComponent<LightComponent>())
        {
            LightComponent& component = entity.GetComponent<LightComponent>();
            DrawComponent<LightComponent>(entity, "Light", [&component]() {
                constexpr auto lightTypeStrings = std::array { "DIRECTIONAL", "POINT", "SPOT" };
                EditorUI::TComboBox("Type", component.Type, lightTypeStrings);
                EditorUI::TProperty<glm::vec3, EditorUI::CustomPropertyFlag::Color3>("Color", &component.Color);
                EditorUI::TProperty<float>("Intensity", &component.Intensity, 0.0f, 1000.0f);

                if(component.Type != LightType::DIRECTIONAL)
                {
                    EditorUI::TProperty<float>("Radius", &component.Radius, 0.0f, 10000.0f);
                    EditorUI::TSlider<float>("Falloff", &component.Falloff, 0.1f, 2.0f);
                    if(component.Type == LightType::SPOT)
                    {
                        EditorUI::TSlider<float>("Outer Angle", &component.OuterAngle, 1.0f, 89.0f, "%.1f deg");
                        EditorUI::TSlider<float>("Inner Angle", &component.InnerAngle, 0.0f, component.OuterAngle, "%.1f deg");
                        EditorUI::THint("Half angles of the cone, it shines along the entity's +Z (blue axis). Full light inside Inner, none past Outer", Colors::TextMuted, 14.0f, "Hint");
                    }

                    EditorUI::TSeparator("Settings");
                    EditorUI::TProperty<bool>("Affects GI", &component.AffectsGI);
                    EditorUI::TProperty<bool>("Cast Shadows", &component.CastShadows);
                    ImGui::BeginDisabled(!component.CastShadows);
                    EditorUI::TSlider<float>("Shadow Bias", &component.ShadowBias, 0.0f, 4.0f, "%.2f");
                    ImGui::EndDisabled();
                    EditorUI::THint("Desktop + Full PBR only (mobile never draws local shadows). Renderer Settings > Local Shadows caps how many lights get one: the largest on screen first. A shadow is only redrawn when the light or an object in its range moves", Colors::TextMuted, 14.0f, "Hint");
                }
                else
                {
                    EditorUI::TProperty<bool>("Follow Sun", &component.FollowSun);
                    EditorUI::THint(component.FollowSun ? "Shines from the Environment's sun (Azimuth/Elevation), the entity's rotation is ignored"
                                                        : "Direction follows the entity's rotation", Colors::TextMuted, 14.0f, "Hint");
                }
            });
        }

        if(entity.HasComponent<EnvironmentComponent>())
        {
            EnvironmentComponent& component = entity.GetComponent<EnvironmentComponent>();
            DrawComponent<EnvironmentComponent>(entity, "Environment", [&entity, &component]() {
                EnvironmentInspector::Draw(entity, component);
            });
        }

        if(entity.HasComponent<RendererSettingsComponent>())
        {
            RendererSettingsComponent& component = entity.GetComponent<RendererSettingsComponent>();
            DrawComponent<RendererSettingsComponent>(entity, "Renderer Settings", [&component, &entity, this]() {
                mRendererSettings.Draw(entity, component);
            });
        }

        if(entity.HasComponent<GIVolumeComponent>())
        {
            GIVolumeComponent& component = entity.GetComponent<GIVolumeComponent>();
            DrawComponent<GIVolumeComponent>(entity, "GI Volume", [&component, &entity]() {
                EditorUI::TDragVec("Size", component.Size, 0.1f, 0.1f, 10000.0f, "%.1f m");
                EditorUI::TRowHelp("The box the light probes fill, in meters, centered on this entity (its rotation and scale are ignored). Fit it around the level, "
                                   "a little bigger than where the player can go: outside it surfaces get the sky's flat light again. A bigger box at the same "
                                   "quality spreads the probes further apart. Lua: GIVolumeC.Size",
                                   component.Size, glm::vec3(24.0f, 8.0f, 24.0f));
                component.Size = glm::max(component.Size, glm::vec3(0.1f));
                EditorUI::TDragFloat("Intensity", &component.Intensity, 0.01f, 0.0f, 8.0f);
                EditorUI::TRowHelp("How strong the bounced light is on surfaces. 1 is physically right, more gives a brighter, stylized look. "
                                   "Direct light and shadows don't change. Lua: GIVolumeC.Intensity",
                                   component.Intensity, 1.0f);

                // Why the probes don't run, or what they are
                const Renderer* renderer = Core::GetRenderer();
                const RenderSettings& settings = renderer->GetRenderGraphBlackBoard().Settings;
                const GIStats& stats = renderer->GetGIStats();
                if(renderer->GetRenderProfile() == RenderProfile::MOBILE)
                    EditorUI::THint("The Mobile profile has no GI: phones keep the sky's light. Preview the Desktop profile (Renderer Settings) to see it", Colors::TextMuted, 14.0f, "Hint");
                else if(ResolveShadingModel(settings.Lighting.Shading) != ShadingModel::FULL_PBR)
                    EditorUI::THint("GI needs Full PBR shading (Renderer Settings > Lighting)", Colors::Warning, 14.0f, "Hint");
                else if(!settings.GI.Enable)
                    EditorUI::THint("Global Illumination is off in this scene's Renderer Settings", Colors::Warning, 14.0f, "Hint");
                else if(renderer->GetGIQuality() == GIQuality::OFF)
                    EditorUI::THint("This computer's GI quality is Off (an integrated GPU). Pick one in Renderer Settings > Global Illumination to preview it", Colors::Warning, 14.0f, "Hint");
                else if(stats.Active && component.Active)
                {
                    const String text = std::format("{} x {} x {} probes ({}), {:.2f} m apart. One volume at a time: the scene's first active one. Turning another on "
                                                    "(Lua: GIVolumeC.Active) moves the GI there, its probes start over and settle in a second or two",
                                                    stats.ProbeCounts.x, stats.ProbeCounts.y, stats.ProbeCounts.z, stats.ProbeCount,
                                                    std::min(stats.ProbeSpacing.x, std::min(stats.ProbeSpacing.y, stats.ProbeSpacing.z)));
                    EditorUI::THint(text.c_str(), Colors::TextMuted, 14.0f, "Probes");
                }

                // The scene's Renderer Settings debug view (never saved), here too: the volume is where one looks for its probes
                if(RenderSettings* profile = RendererSettingsInspector::FindActiveSettings(*entity.GetScene()))
                {
                    ImGui::BeginDisabled(!stats.Active);
                    EditorUI::TCheckbox("Show Probes", &profile->GI.ShowProbes);
                    EditorUI::TRowHelp("Draws the light probes as small balls. Each side of a ball shows the light its probe learned arrives from that direction: "
                                       "a probe next to a red wall is red on that side, one in a dark room is black. Pink balls are inside walls or floors "
                                       "(surfaces ignore them), black ones haven't been traced yet.\n\nThe same switch as Renderer Settings > Debug Views > "
                                       "Show GI Probes, never saved. Lua: GI.ShowProbes");
                    ImGui::EndDisabled();
                }
            });
        }

        if(entity.HasComponent<RigidbodyComponent>())
        {
            RigidbodyComponent& component = entity.GetComponent<RigidbodyComponent>();
            DrawComponent<RigidbodyComponent>(entity, "Rigidbody", [&entity, &component]() {
                if(entity.HasComponent<CharacterControllerComponent>())
                    EditorUI::THint("A Character Controller can't share an entity with a Rigidbody: the character is not created", Colors::Error, 14.0f, "Hint");

                bool changed = false;
                constexpr auto rbTypeStrings = std::array { "STATIC", "DYNAMIC", "KINEMATIC" };
                changed |= EditorUI::TComboBox("Type", component.Type, rbTypeStrings);
                changed |= LayerCombo(component.Layer);
                const bool moving = component.Type != RigidbodyType::STATIC;
                if(component.Type == RigidbodyType::DYNAMIC)
                    changed |= EditorUI::TProperty<float>("Mass", &component.Mass, 0.001f, 100000.0f);

                EditorUI::TSeparator("Simulation");
                EditorUI::TProperty<bool>("Interpolate", &component.Interpolate);
                EditorUI::ItemTooltip("Blends the rendered pose between the last two fixed steps: smooth motion at any frame rate");
                changed |= EditorUI::TProperty<bool>("Use Gravity", &component.UseGravity);
                if(component.UseGravity && moving)
                    changed |= EditorUI::TProperty<float>("Gravity Scale", &component.GravityScale, -10.0f, 10.0f);
                changed |= EditorUI::TProperty<bool>("Is Sensor", &component.IsSensor);
                EditorUI::ItemTooltip("Detects overlaps (OnTriggerEnter/Exit) without colliding");
                if(moving)
                {
                    changed |= EditorUI::TProperty<bool>("Continuous (CCD)", &component.ContinuousCollision);
                    EditorUI::ItemTooltip("Fast bodies don't tunnel through thin walls, costs a cast per step");
                    changed |= EditorUI::TProperty<bool>("Allow Sleeping", &component.AllowSleeping);
                    EditorUI::ItemTooltip("Resting bodies stop simulating until something touches them: keep it on for performance");
                }

                EditorUI::TSeparator("Surface");
                changed |= EditorUI::TProperty<float>("Friction", &component.Friction, 0.0f, 10.0f);
                changed |= EditorUI::TProperty<float>("Bounciness", &component.Bounciness, 0.0f, 1.0f);

                if(moving)
                {
                    EditorUI::TSeparator("Damping");
                    changed |= EditorUI::TProperty<float>("Linear", &component.LinearDamping, 0.0f, 100.0f);
                    changed |= EditorUI::TProperty<float>("Angular", &component.AngularDamping, 0.0f, 100.0f);
                    changed |= EditorUI::TProperty<float>("Max Linear Speed", &component.MaxLinearVelocity, 0.0f, 10000.0f);
                    changed |= EditorUI::TProperty<float>("Max Angular Speed", &component.MaxAngularVelocity, 0.0f, 1000.0f);
                    EditorUI::ItemTooltip("Radians per second");
                }

                if(component.Type == RigidbodyType::DYNAMIC)
                {
                    EditorUI::TSeparator("Freeze Position");
                    ImGui::PushID("PositionRB");
                    changed |= EditorUI::TProperty<bool>("X Axis", &component.FreezePositionX);
                    changed |= EditorUI::TProperty<bool>("Y Axis", &component.FreezePositionY);
                    changed |= EditorUI::TProperty<bool>("Z Axis", &component.FreezePositionZ);
                    ImGui::PopID();
                    ImGui::PushID("RotationRB");
                    EditorUI::TSeparator("Freeze Rotation");
                    changed |= EditorUI::TProperty<bool>("X Axis", &component.FreezeRotationX);
                    changed |= EditorUI::TProperty<bool>("Y Axis", &component.FreezeRotationY);
                    changed |= EditorUI::TProperty<bool>("Z Axis", &component.FreezeRotationZ);
                    ImGui::PopID();
                }

                if(changed)
                    ApplyRigidbodyEdit(component);
            });
        }

        if(entity.HasComponent<BoxColliderComponent>())
        {
            BoxColliderComponent& component = entity.GetComponent<BoxColliderComponent>();
            DrawComponent<BoxColliderComponent>(entity, "Box Collider", [&component]() {
                bool changed = EditorUI::TProperty<glm::vec3>("Half Extents", &component.HalfExtents, 0.0f, 10000.0f);
                changed |= EditorUI::TProperty<glm::vec3>("Offset", &component.Offset);
                changed |= EditorUI::TProperty<glm::vec3>("Rotation", &component.Rotation);
                EditorUI::TProperty<bool>("Show Collider", &component.ShowCollider);
                if(changed)
                    MarkColliderDirty(component);
            });
        }

        if(entity.HasComponent<SphereColliderComponent>())
        {
            SphereColliderComponent& component = entity.GetComponent<SphereColliderComponent>();
            DrawComponent<SphereColliderComponent>(entity, "Sphere Collider", [&component]() {
                bool changed = EditorUI::TProperty<float>("Radius", &component.Radius, 0.0f, 10000.0f);
                changed |= EditorUI::TProperty<glm::vec3>("Offset", &component.Offset);
                EditorUI::TProperty<bool>("Show Collider", &component.ShowCollider);
                if(changed)
                    MarkColliderDirty(component);
            });
        }

        if(entity.HasComponent<CapsuleColliderComponent>())
        {
            CapsuleColliderComponent& component = entity.GetComponent<CapsuleColliderComponent>();
            DrawComponent<CapsuleColliderComponent>(entity, "Capsule Collider", [&component]() {
                bool changed = EditorUI::TProperty<float>("Radius", &component.Radius, 0.0f, 10000.0f);
                changed |= EditorUI::TProperty<float>("Height", &component.Height, 0.0f, 10000.0f);
                EditorUI::ItemTooltip("Total height, caps included");
                changed |= EditorUI::TProperty<glm::vec3>("Offset", &component.Offset);
                changed |= EditorUI::TProperty<glm::vec3>("Rotation", &component.Rotation);
                EditorUI::TProperty<bool>("Show Collider", &component.ShowCollider);
                if(changed)
                    MarkColliderDirty(component);
            });
        }

        if(entity.HasComponent<CylinderColliderComponent>())
        {
            CylinderColliderComponent& component = entity.GetComponent<CylinderColliderComponent>();
            DrawComponent<CylinderColliderComponent>(entity, "Cylinder Collider", [&component]() {
                bool changed = EditorUI::TProperty<float>("Radius", &component.Radius, 0.0f, 10000.0f);
                changed |= EditorUI::TProperty<float>("Height", &component.Height, 0.0f, 10000.0f);
                changed |= EditorUI::TProperty<glm::vec3>("Offset", &component.Offset);
                changed |= EditorUI::TProperty<glm::vec3>("Rotation", &component.Rotation);
                EditorUI::TProperty<bool>("Show Collider", &component.ShowCollider);
                if(changed)
                    MarkColliderDirty(component);
            });
        }

        if(entity.HasComponent<ConvexColliderComponent>())
        {
            ConvexColliderComponent& component = entity.GetComponent<ConvexColliderComponent>();
            DrawComponent<ConvexColliderComponent>(entity, "Convex Collider", [&component, &entity]() {
                if(entity.HasComponent<MeshComponent>())
                {
                    bool changed = EditorUI::TProperty<glm::vec3>("Local Offset", &component.LocalOffset);
                    changed |= EditorUI::TProperty<glm::vec3>("Local Rotation", &component.LocalRotation);
                    if(changed)
                    {
                        component.IsDirty = true;
                        MarkColliderDirty(component);
                    }
                }
                else
                    EditorUI::THint("The hull is built from the Mesh component, add one to this entity", Colors::Warning, 14.0f, "Hint");
                EditorUI::TProperty<bool>("Show Collider", &component.ShowCollider);
            });
        }

        if(entity.HasComponent<MeshColliderComponent>())
        {
            MeshColliderComponent& component = entity.GetComponent<MeshColliderComponent>();
            DrawComponent<MeshColliderComponent>(entity, "Mesh Collider", [&component, &entity]() {
                if(entity.HasComponent<RigidbodyComponent>() && entity.GetComponent<RigidbodyComponent>().Type != RigidbodyType::DYNAMIC)
                {
                    if(entity.HasComponent<MeshComponent>())
                    {
                        bool changed = EditorUI::TProperty<glm::vec3>("Local Offset", &component.LocalOffset);
                        changed |= EditorUI::TProperty<glm::vec3>("Local Rotation", &component.LocalRotation);
                        if(changed)
                            MarkColliderDirty(component);
                    }
                    EditorUI::TProperty<bool>("Show Collider", &component.ShowCollider);
                    EditorUI::THint("Generated from the mesh triangles, expensive to visualize: turn Show Collider off when done", Colors::TextMuted, 14.0f, "Hint");
                }
                else
                    EditorUI::THint("Invalid setup: needs a STATIC or KINEMATIC Rigidbody on this entity", Colors::Error, 14.0f, "Hint");
            });
        }

        if(entity.HasComponent<CharacterControllerComponent>())
        {
            CharacterControllerComponent& component = entity.GetComponent<CharacterControllerComponent>();
            DrawComponent<CharacterControllerComponent>(entity, "Character Controller", [&entity, &component]() {
                if(entity.HasComponent<RigidbodyComponent>())
                    EditorUI::THint("Remove the Rigidbody: a character moves itself (CharacterControllerC:Move/Jump) and is not created next to one", Colors::Error, 14.0f, "Hint");

                bool shapeChanged = false;
                bool settingsChanged = false;
                EditorUI::TSeparator("Capsule");
                shapeChanged |= EditorUI::TProperty<float>("Radius", &component.Radius, 0.01f, 100.0f);
                shapeChanged |= EditorUI::TProperty<float>("Height", &component.Height, 0.02f, 100.0f);
                EditorUI::ItemTooltip("Total height, caps included");
                shapeChanged |= EditorUI::TProperty<glm::vec3>("Center", &component.Center);
                EditorUI::ItemTooltip("Capsule center from the entity origin. Height / 2 puts the origin at the feet");
                shapeChanged |= EditorUI::TProperty<float>("Skin Width", &component.SkinWidth, 0.001f, 0.5f);
                EditorUI::ItemTooltip("Distance kept from the world, avoids getting stuck in it");

                EditorUI::TSeparator("Movement");
                settingsChanged |= EditorUI::TSlider<float>("Max Slope", &component.MaxSlopeAngle, 0.0f, 89.0f, "%.0f deg");
                EditorUI::TProperty<float>("Step Height", &component.StepHeight, 0.0f, 5.0f);
                EditorUI::ItemTooltip("Stairs and ledges up to this height are walked up");
                EditorUI::TProperty<float>("Stick To Ground", &component.StickToGround, 0.0f, 5.0f);
                EditorUI::ItemTooltip("Snaps down this far when walking off a step or down a slope, instead of flying off");
                EditorUI::TProperty<float>("Gravity Scale", &component.GravityScale, -10.0f, 10.0f);

                EditorUI::TSeparator("Physics");
                settingsChanged |= LayerCombo(component.Layer);
                settingsChanged |= EditorUI::TProperty<float>("Mass", &component.Mass, 0.01f, 10000.0f);
                settingsChanged |= EditorUI::TProperty<float>("Push Strength", &component.PushStrength, 0.0f, 100000.0f);
                EditorUI::ItemTooltip("Max force (N) it pushes dynamic bodies with");
                ImGui::BeginDisabled(component.Runtime.IsValid());
                EditorUI::TProperty<bool>("Inner Body", &component.InnerBody);
                ImGui::EndDisabled();
                EditorUI::ItemTooltip("A body follows the character: raycasts, triggers and other characters see it. Set when the character is created");
                EditorUI::TProperty<bool>("Interpolate", &component.Interpolate);
                EditorUI::TProperty<bool>("Show Collider", &component.ShowCollider);

                if(component.Runtime.IsValid())
                {
                    EditorUI::TSeparator("Live");
                    constexpr std::array GROUND_STATES = { "GROUNDED", "STEEP", "AIR" };
                    const glm::vec3 velocity = Core::GetPhysics()->GetCharacterVelocity(component.Runtime);
                    EditorUI::TString("Ground", "%s", GROUND_STATES[static_cast<size_t>(component.Runtime.GroundState)]);
                    EditorUI::TString("Velocity", "%.2f, %.2f, %.2f", velocity.x, velocity.y, velocity.z);
                }

                if(shapeChanged)
                    component.Runtime.ShapeDirty = true;
                if(settingsChanged)
                    Core::GetPhysics()->ApplyCharacterSettings(component);
            });
        }

        if(entity.HasComponent<JointComponent>())
        {
            JointComponent& component = entity.GetComponent<JointComponent>();
            DrawComponent<JointComponent>(entity, "Joints", [&entity, &component]() {
                if(!entity.HasComponent<RigidbodyComponent>())
                    EditorUI::THint("Joints hold this entity's Rigidbody: add one (and a collider)", Colors::Warning, 14.0f, "Hint");

                const bool playing = static_cast<Editor*>(Core::GetClient())->IsPlaying();
                int removeIndex = -1;
                for(size_t i = 0; i < component.Joints.size(); i++)
                {
                    JointEntry& joint = component.Joints[i];
                    ImGui::PushID(static_cast<int>(i));
                    if(DrawJointEntry(entity, joint, playing))
                        removeIndex = static_cast<int>(i);
                    ImGui::PopID();
                }

                if(!playing)
                {
                    ImGui::TableNextColumn();
                    ImGui::TableNextColumn();
                    if(EditorUI::Button("ADD JOINT"))
                    {
                        JointEntry& joint = component.Joints.emplace_back();
                        joint.Name = std::format("Joint {}", component.Joints.size());
                    }
                }
                if(removeIndex >= 0)
                    component.Joints.erase(component.Joints.begin() + removeIndex);
            });
        }

        if(entity.HasComponent<ClothComponent>())
        {
            ClothComponent& component = entity.GetComponent<ClothComponent>();
            DrawComponent<ClothComponent>(entity, "Cloth", [&entity, &component]() {
                const MeshComponent* meshComponent = entity.TryGetComponent<MeshComponent>();
                if(!meshComponent || !meshComponent->MeshAsset)
                {
                    EditorUI::THint("Needs a Mesh on this entity", Colors::Error, 14.0f, "Hint");
                    return;
                }
                const Mesh& mesh = *static_cast<const Mesh*>(meshComponent->MeshAsset.Raw());

                ClothSlotCombo(component, mesh);
                constexpr std::array PIN_MODES = { "TOP EDGE", "BOTTOM EDGE", "LEFT EDGE", "RIGHT EDGE", "VERTEX COLOR", "NONE" };
                static_assert(PIN_MODES.size() == static_cast<size_t>(ClothPinMode::COUNT));
                EditorUI::TSeparator("Pins");
                EditorUI::TComboBox("Pin", component.PinMode, PIN_MODES);
                EditorUI::ItemTooltip("What holds the cloth: an edge of the mesh, or the red of its vertex colors (0 = pinned, 1 = free, painted in Blender).\n"
                                      "Pinned vertices follow the entity and its animation. Select the entity to see them in the Scene view");
                const ClothPinMode pinMode = component.GetPinMode();
                if(pinMode != ClothPinMode::VERTEX_COLOR && pinMode != ClothPinMode::NONE)
                {
                    EditorUI::TSlider<float>("Pin Amount", &component.PinAmount, 0.0f, 1.0f, "%.3f");
                    EditorUI::ItemTooltip("The part of the mesh that is held, measured from the edge");
                }
                EditorUI::TProperty<float>("Max Distance", &component.MaxDistance, 0.0f, 100.0f);
                EditorUI::ItemTooltip("Meters a vertex may move away from the mesh, 0 = no limit. Vertex colors scale it");
                EditorUI::TProperty<float>("Back Stop", &component.BackStop, 0.0f, 10.0f);
                EditorUI::ItemTooltip("Meters a vertex may move against the mesh's normals, 0 = off. Keeps a cape out of its character's back:\nthe character wearing it doesn't collide with it");

                EditorUI::TSeparator("Fabric");
                EditorUI::TSlider<float>("Stretch", &component.Stretch, 0.01f, 1.0f);
                EditorUI::ItemTooltip("Stiffness against getting longer, 1 = not at all");
                EditorUI::TSlider<float>("Shear", &component.Shear, 0.0f, 1.0f);
                EditorUI::TSlider<float>("Bend", &component.Bend, 0.0f, 1.0f);
                EditorUI::ItemTooltip("0 = silk, 1 = cardboard");
                EditorUI::TProperty<float>("Mass", &component.Mass, 0.01f, 1000.0f);
                EditorUI::ItemTooltip("Kilograms, the whole cloth. Wind moves light cloth more");
                EditorUI::TProperty<float>("Damping", &component.Damping, 0.0f, 10.0f);
                EditorUI::TProperty<float>("Gravity Scale", &component.GravityScale, -10.0f, 10.0f);

                EditorUI::TSeparator("Wind");
                EditorUI::TProperty<glm::vec3>("Wind", &component.Wind);
                EditorUI::ItemTooltip("Meters per second in world space. Cloth in the wind never sleeps");
                EditorUI::TProperty<float>("Turbulence", &component.Turbulence, 0.0f, 5.0f);
                EditorUI::ItemTooltip("Gusts, relative to the wind's speed");

                EditorUI::TSeparator("Simulation");
                LayerCombo(component.Layer);
                EditorUI::TProperty<float>("Friction", &component.Friction, 0.0f, 2.0f);
                EditorUI::TProperty<float>("Thickness", &component.Thickness, 0.0f, 1.0f);
                EditorUI::ItemTooltip("Meters kept from what it touches: raise it when the cloth cuts into things");
                EditorUI::TSlider<int>("Iterations", &component.Iterations, 1, 20);
                EditorUI::ItemTooltip("Solver iterations per physics step: more is stiffer and costs more");
                EditorUI::TProperty<bool>("Pushes Bodies", &component.PushesBodies);
                EditorUI::ItemTooltip("It also pushes the dynamic bodies it touches, off it only reacts to them");

                const PhysicsSettings& settings = static_cast<Editor*>(Core::GetClient())->GetPhysicsSettings();
                const ClothPreview& preview = ClothPreview::Get(component, mesh);
                const int vertexCount = static_cast<int>(preview.Geometry.GetVertexCount());
                const int budget = std::min(settings.MobileClothVertices, settings.DesktopClothVertices);
                if(!preview.Valid)
                {
                    EditorUI::THint("This slot has no triangles: nothing to simulate", Colors::Error, 14.0f, "Hint");
                    return;
                }
                EditorUI::TString("Vertices", "%d simulated, %u pinned (mobile budget %d)", vertexCount, preview.Geometry.PinnedCount, settings.MobileClothVertices);
                EditorUI::ItemTooltip("After merging the vertices at the same position. The budgets are for every cloth together (Project Settings > Physics)");
                if(vertexCount > budget)
                    EditorUI::THint(vertexCount > settings.DesktopClothVertices ? "Over the cloth budget on its own: drawn as a plain mesh" : "Over the mobile cloth budget on its own: drawn as a plain mesh on phones",
                                    Colors::Warning, 14.0f, "Hint");
                if(pinMode == ClothPinMode::VERTEX_COLOR && mesh.GetVertexColors().empty())
                    EditorUI::THint("The mesh has no vertex colors: nothing holds the cloth. Export them with the model (glTF COLOR_0)", Colors::Warning, 14.0f, "Hint");
                else if(preview.Geometry.PinnedCount == preview.Geometry.GetVertexCount())
                    EditorUI::THint("Every vertex is pinned: nothing moves", Colors::Warning, 14.0f, "Hint");
                for(const Submesh& submesh : mesh.GetSubmeshes())
                {
                    if((component.MaterialSlot < 0 || submesh.MaterialIndex == static_cast<Uint>(component.MaterialSlot)) && !mesh.GetMaterialPtrAtIndex(submesh.MaterialIndex)->IsDoubleSided())
                    {
                        EditorUI::THint("Its material is single sided: the back of the cloth is invisible (Material Editor > Double Sided)", Colors::Warning, 14.0f, "Hint");
                        break;
                    }
                }

                if(component.Runtime.IsValid())
                {
                    EditorUI::TSeparator("Live");
                    EditorUI::TString("State", "%s", Core::GetPhysics()->IsClothSleeping(*component.Runtime.Instance) ? "Sleeping" : "Simulating");
                }
                else if(component.Runtime.IsRejected())
                    EditorUI::THint("Not simulated, the Console has the reason", Colors::Warning, 14.0f, "Hint");
            });
        }

        if(entity.HasComponent<ScriptComponent>())
        {
            ScriptComponent& component = entity.GetComponent<ScriptComponent>();
            DrawComponent<ScriptComponent>(entity, "Scripts", [&component, &entity]() {
                const bool playing = static_cast<Editor*>(Core::GetClient())->IsPlaying();
                int removeIndex = -1;
                for(size_t i = 0; i < component.Scripts.size(); i++)
                {
                    ScriptEntry& entry = component.Scripts[i];
                    ImGui::PushID(static_cast<int>(i));

                    const String title = entry.ScriptAsset ? ScriptEngine::GetScriptName(entry.ScriptAsset) : String("Empty slot");
                    EditorUI::TSeparator(title.c_str());

                    // Enabled toggles OnEnable/OnDisable while playing; scripts are only added/removed in edit mode
                    ImGui::TableNextColumn();
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextUnformatted("Enabled");
                    ImGui::TableNextColumn();
                    ImGui::Checkbox("##Active", &entry.Active);
                    if(!playing)
                    {
                        const float removeWidth = ImGui::CalcTextSize("Remove").x + ImGui::GetStyle().FramePadding.x * 2.0f;
                        ImGui::SameLine(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - removeWidth);
                        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Colors::ErrorDark);
                        if(ImGui::Button("Remove"))
                            removeIndex = static_cast<int>(i);
                        ImGui::PopStyleColor();
                    }

                    DrawAssetDropSlot<Script>("Script", entry.ScriptAsset, AssetType::SCRIPT, "None (Script)");
                    const bool live = playing && entry.IsInstantiated;
                    ScriptFields::DrawInspector(entry.ScriptAsset, entry.Fields, live ? &entry.Instance : nullptr, entity.GetScene());
                    ImGui::PopID();
                }
                if(removeIndex >= 0)
                    component.Scripts.erase(component.Scripts.begin() + removeIndex);

                if(!playing)
                {
                    ImGui::TableNextColumn();
                    ImGui::TableNextColumn();
                    if(ImGui::Button("+ Add Script", ImVec2(-FLT_MIN, 0.0f)))
                        component.Scripts.emplace_back();
                    EditorUI::ItemTooltip("Adds an empty slot. Drop a SCRIPT from the Content Browser anywhere on the Inspector to add it");
                    if(ImGui::BeginDragDropTarget())
                    {
                        if(const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(CONTENT_BROWSER_PAYLOAD))
                        {
                            const AssetID dropped = *static_cast<const AssetID*>(payload->Data);
                            if(Core::GetAssetManager()->GetMetadata(dropped).Type == AssetType::SCRIPT)
                                AddDroppedScript(entity, dropped);
                            else
                                EditorStatusBar::Get().Notify(Severity::Warn, "Only SCRIPT assets can be added to a Script component");
                        }
                        ImGui::EndDragDropTarget();
                    }
                }
            });
        }

        if(entity.HasComponent<TextComponent>())
        {
            TextComponent& component = entity.GetComponent<TextComponent>();
            DrawComponent<TextComponent>(entity, "Text", [&component]() {
                DrawAssetDropSlot<Font>("Font", component.FontAsset, AssetType::FONT, "None (Font)");
                if(!component.FontAsset)
                    return;

                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted("Text");
                ImGui::TableNextColumn();
                ImGui::InputTextMultiline("##Text", &component.Text, ImVec2(-FLT_MIN, ImGui::GetTextLineHeight() * 3.5f));
                EditorUI::TProperty<glm::vec4, EditorUI::CustomPropertyFlag::Color4>("Color", &component.Color);
                EditorUI::TProperty<float>("Max Width", &component.MaxWidth, 0.0f, 100000.0f);

                EditorUI::TSeparator("Layout");
                EditorUI::TProperty<float>("Letter Spacing", &component.LetterSpacing);
                EditorUI::TProperty<float>("Line Spacing", &component.LineSpacing);
                constexpr auto alignTypeStrings = std::array { "LEFT", "CENTER", "RIGHT" };
                EditorUI::TComboBox("Horizontal Align", component.Alignment, alignTypeStrings);
                constexpr auto verticalAlignTypeStrings = std::array { "TOP", "CENTER", "BASELINE", "BOTTOM" };
                EditorUI::TComboBox("Vertical Align", component.VerticalAlignment, verticalAlignTypeStrings);

                EditorUI::TSeparator("Style");
                EditorUI::TProperty<bool>("Underline", &component.Underline);
                EditorUI::TProperty<bool>("Italic", &component.Italic);
                EditorUI::TProperty<bool>("Billboard", &component.Billboard);

                EditorUI::TSeparator("Shadow");
                ImGui::PushID("Shadow");
                EditorUI::TProperty<bool>("Enabled", &component.ShadowEnabled);
                if(component.ShadowEnabled)
                {
                    EditorUI::TProperty<glm::vec4, EditorUI::CustomPropertyFlag::Color4>("Color", &component.ShadowColor);
                    EditorUI::TProperty<glm::vec2>("Offset", &component.ShadowOffset);
                }
                ImGui::PopID();
            });
        }

        if(entity.HasComponent<ParticleSystemComponent>())
        {
            ParticleSystemComponent& component = entity.GetComponent<ParticleSystemComponent>();
            DrawComponent<ParticleSystemComponent>(entity, "Particle System", [&component, &entity]() {
                DrawAssetDropSlot<ParticleEffect>("Effect", component.Effect, AssetType::PARTICLE_EFFECT, "None (Particle Effect)");

                ImGui::TableNextColumn();
                ImGui::TableNextColumn();
                ParticleEditorPanel* particleEditor = static_cast<Editor*>(Core::GetClient())->GetPanelManager().GetPanel<ParticleEditorPanel>();
                if(component.Effect)
                {
                    if(ImGui::Button("Edit Effect", ImVec2(-FLT_MIN, 0.0f)))
                        particleEditor->OpenEffect(component.Effect->GetID());
                }
                else if(ImGui::Button("Create New Effect", ImVec2(-FLT_MIN, 0.0f)))
                {
                    // Assets/Effects/<EntityName>.spfx, assigned and opened in the Particle Editor right away
                    AssetManager* am = Core::GetAssetManager();
                    const String name = entity.HasComponent<NameComponent>() ? entity.GetComponent<NameComponent>().Name : String("ParticleEffect");
                    const AssetID effectID = ParticleEditorPanel::CreateEffectAsset(std::filesystem::path(am->GetAssetsDirectory()) / "Effects", name);
                    if(effectID)
                    {
                        component.Effect = am->Load<ParticleEffect>(effectID);
                        particleEditor->OpenEffect(effectID);
                    }
                }

                // Edit mode previews the effect in the Scene views, Play mode drives the running one
                ParticleRuntime& runtime = component.Runtime;
                EditorUI::TSeparator("Playback");
                ImGui::TableNextColumn();
                ImGui::TableNextColumn();
                {
                    const float buttonSize = ImGui::GetFrameHeight();
                    const ImVec4 glyphColor = ImGui::GetStyleColorVec4(ImGuiCol_Text);
                    ImGui::BeginDisabled(!component.Effect);
                    if(GizmoIcons::IconButton("##PlayPause", runtime.IsPlaying() ? GizmoIcon::PAUSE : GizmoIcon::PLAY, ImVec2(buttonSize, buttonSize), glyphColor))
                    {
                        if(runtime.IsPlaying())
                            runtime.Pause();
                        else
                            runtime.Play();
                    }
                    EditorUI::DelayedToolTip(runtime.IsPlaying() ? "Pause" : "Play");
                    ImGui::SameLine(0.0f, 2.0f);
                    if(GizmoIcons::IconButton("##Restart", GizmoIcon::STEP, ImVec2(buttonSize, buttonSize), glyphColor))
                        runtime.Restart();
                    EditorUI::DelayedToolTip("Restart");
                    ImGui::SameLine(0.0f, 2.0f);
                    if(GizmoIcons::IconButton("##Stop", GizmoIcon::STOP, ImVec2(buttonSize, buttonSize), glyphColor))
                        runtime.Stop(true);
                    EditorUI::DelayedToolTip("Stop and clear");
                    ImGui::EndDisabled();

                    ImGui::SameLine();
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextDisabled("%.2f s  |  %u particles", runtime.GetTime(), runtime.GetParticleCount());
                }

                EditorUI::TSeparator("Settings");
                EditorUI::TProperty<bool>("Auto Play", &component.AutoPlay);
                EditorUI::TProperty<bool>("Auto Destroy", &component.AutoDestroy);
                EditorUI::TSlider<float>("Simulation Speed", &component.SimulationSpeed, 0.0f, 4.0f, "%.2f");
                EditorUI::TProperty<float>("Emission Multiplier", &component.EmissionMultiplier, 0.0f, 100.0f);
                EditorUI::TProperty<int>("Seed", &component.Seed);
                constexpr auto cullingModeStrings = std::array { "ALWAYS_SIMULATE", "PAUSE_OFFSCREEN", "PAUSE_AND_CATCH_UP" };
                EditorUI::TComboBox("Culling", component.Culling, cullingModeStrings);
                EditorUI::THint("Seed 0 = a different sequence every play. Culling: what the effect does outside the camera (Player only)", Colors::TextMuted, 14.0f, "Hint");
            });
        }

        if(entity.HasComponent<AnimatorComponent>())
        {
            AnimatorComponent& component = entity.GetComponent<AnimatorComponent>();
            DrawComponent<AnimatorComponent>(entity, "Animator", [&component, &entity]() {
                const MeshComponent* meshComponent = entity.TryGetComponent<MeshComponent>();
                const Ref<Mesh> mesh = meshComponent && meshComponent->MeshAsset ? meshComponent->MeshAsset.As<Mesh>() : nullptr;
                if(!mesh || !mesh->IsSkinned())
                {
                    EditorUI::THint("Needs a Mesh component with an animated glTF (a skin or animated nodes). Re-import the model if it was imported before animation support.", Colors::TextMuted, 14.0f, "Hint");
                    return;
                }

                AnimatorRuntime& runtime = component.Runtime;
                const bool running = entity.GetScene()->IsRunning();

                // Clip: every clip the runtime knows (the mesh's + the clip sources'), filled once it updated
                ImGui::TableNextColumn();
                ImGui::TextUnformatted("Start Clip");
                ImGui::TableNextColumn();
                ImGui::PushItemWidth(-1);
                if(ImGui::BeginCombo("##Clip", component.Clip.empty() ? "None (rest pose)" : component.Clip.c_str()))
                {
                    if(ImGui::Selectable("None (rest pose)", component.Clip.empty()))
                        component.Clip.clear();
                    for(Uint i = 0; i < runtime.GetClipCount(); i++)
                    {
                        const String& name = runtime.GetClipNameAt(i);
                        ImGui::PushID(static_cast<int>(i));
                        if(ImGui::Selectable(name.c_str(), name == component.Clip))
                            component.Clip = name;
                        ImGui::PopID();
                    }
                    ImGui::EndCombo();
                }
                ImGui::PopItemWidth();

                // Edit mode previews in the Scene views (not saved), Play mode drives the running animator
                EditorUI::TSeparator("Playback");
                EditorUI::TLabel("Show");
                ImGui::SetNextItemWidth(-FLT_MIN);
                if(ImGui::BeginCombo("##Show", runtime.GetClipName().empty() ? "Rest pose" : runtime.GetClipName().c_str()))
                {
                    for(Uint i = 0; i < runtime.GetClipCount(); i++)
                    {
                        const String& name = runtime.GetClipNameAt(i);
                        ImGui::PushID(static_cast<int>(i));
                        if(ImGui::Selectable(name.c_str(), name == runtime.GetClipName()))
                            runtime.Play(name, { .Restart = true });
                        ImGui::PopID();
                    }
                    ImGui::EndCombo();
                }
                EditorUI::ItemHelp("The clip you see right now, to look at it or to place its events. Not saved: the game starts with Start Clip");
                ImGui::TableNextColumn();
                ImGui::TableNextColumn();
                {
                    const float buttonSize = ImGui::GetFrameHeight();
                    const ImVec4 glyphColor = ImGui::GetStyleColorVec4(ImGuiCol_Text);
                    const bool playing = running ? !runtime.IsPaused() : runtime.IsPreviewing();
                    ImGui::BeginDisabled(runtime.GetClipName().empty());
                    if(GizmoIcons::IconButton("##PlayPause", playing ? GizmoIcon::PAUSE : GizmoIcon::PLAY, ImVec2(buttonSize, buttonSize), glyphColor))
                    {
                        if(running)
                            runtime.SetPaused(playing);
                        else
                            runtime.SetPreview(!playing);
                    }
                    EditorUI::DelayedToolTip(playing ? "Pause" : (running ? "Resume" : "Preview"));
                    ImGui::SameLine(0.0f, 2.0f);
                    if(GizmoIcons::IconButton("##Restart", GizmoIcon::STEP, ImVec2(buttonSize, buttonSize), glyphColor))
                        runtime.SetTime(0.0f);
                    EditorUI::DelayedToolTip("Back to the first frame");
                    ImGui::EndDisabled();

                    ImGui::SameLine();
                    ImGui::AlignTextToFramePadding();
                    if(runtime.GetClipName().empty())
                        ImGui::TextDisabled("Rest pose");
                    else
                        ImGui::TextDisabled("%s  |  %.2f / %.2f s", runtime.GetClipName().c_str(), runtime.GetTime(), runtime.GetDuration());
                }
                if(!runtime.GetClipName().empty())
                {
                    float time = runtime.GetTime();
                    if(EditorUI::TSlider<float>("Time", &time, 0.0f, runtime.GetDuration(), "%.2f s"))
                        runtime.SetTime(time);
                }
                DrawAnimationEvents(component, running);

                EditorUI::TSeparator("Settings");
                EditorUI::TProperty<bool>("Play On Awake", &component.PlayOnAwake);
                EditorUI::TProperty<bool>("Loop", &component.Loop);
                EditorUI::TSlider<float>("Speed", &component.Speed, -2.0f, 3.0f, "%.2f");
                EditorUI::TProperty<bool>("Animate Offscreen", &component.AnimateOffscreen);

                EditorUI::TSeparator("Clip Sources");
                DrawAssetDropSlot<Mesh>("Source 1", component.ClipSource1, AssetType::MESH, "None (Mesh)");
                DrawAssetDropSlot<Mesh>("Source 2", component.ClipSource2, AssetType::MESH, "None (Mesh)");
                DrawAssetDropSlot<Mesh>("Source 3", component.ClipSource3, AssetType::MESH, "None (Mesh)");
                DrawAssetDropSlot<Mesh>("Source 4", component.ClipSource4, AssetType::MESH, "None (Mesh)");

                const Skeleton& skeleton = mesh->GetSkeleton();
                EditorUI::TString("Skeleton", "%u nodes, %u joints, %u clips (%u own)", skeleton.GetNodeCount(), skeleton.GetPaletteSize(), runtime.GetClipCount(), static_cast<Uint>(mesh->GetClips().size()));
                EditorUI::THint("Clip sources: other animated glTFs whose joint names match (one animation per file, Mixamo style). Animate Offscreen: Player only, otherwise only the time advances outside the camera (not while something is held to its bones)", Colors::TextMuted, 14.0f, "Hint");
            });
        }

        if(entity.HasComponent<BoneAttachmentComponent>())
        {
            BoneAttachmentComponent& component = entity.GetComponent<BoneAttachmentComponent>();
            DrawComponent<BoneAttachmentComponent>(entity, "Bone Attachment", [&component, &entity]() {
                const Entity parent = SceneEditUtils::GetParent(entity);
                const MeshComponent* meshComponent = parent ? parent.TryGetComponent<MeshComponent>() : nullptr;
                const Ref<Mesh> mesh = meshComponent && meshComponent->MeshAsset ? meshComponent->MeshAsset.As<Mesh>() : nullptr;
                if(!mesh || !mesh->IsSkinned() || !parent.HasComponent<AnimatorComponent>())
                {
                    EditorUI::THint("Drag this entity onto the animated model in the Hierarchy: its parent needs a Mesh and an Animator", Colors::Warning, 14.0f, "Hint");
                    return;
                }

                const Skeleton& skeleton = mesh->GetSkeleton();
                DrawBonePicker(component, skeleton);
                EditorUI::TRowHelp("The bone of the parent's model this entity is held to, a hand for a sword. It moves and turns with it");
                if(!component.Bone.empty() && skeleton.FindNode(component.Bone) < 0)
                    EditorUI::THint("The parent's model has no bone with this name", Colors::Error, 14.0f, "Hint");
                else
                    EditorUI::THint("Position and Rotation are now measured from the bone: move the entity with the gizmo until it sits right", Colors::TextMuted, 14.0f, "Hint");
                if(entity.HasComponent<RigidbodyComponent>())
                    EditorUI::THint("The Rigidbody doesn't follow the bone. To hit things, check around the weapon in OnAnimationEvent (Physics.OverlapSphere)", Colors::Warning, 14.0f, "Hint");
            });
        }

        if(entity.HasComponent<UICanvasComponent>())
        {
            UICanvasComponent& component = entity.GetComponent<UICanvasComponent>();
            DrawComponent<UICanvasComponent>(entity, "UI Canvas", [&component, &entity]() {
                EditorUI::TProperty<bool>("Show Canvas", &component.ShowCanvas);
                EditorUI::TProperty<int>("Sort Order", &component.SortOrder, -1000.0f, 1000.0f);
                DrawAssetDropSlot<UILayout>("Layout", component.Layout, AssetType::UI_LAYOUT, "None (UI Layout)");

                ImGui::TableNextColumn();
                ImGui::TableNextColumn();
                UIEditorPanel* uiEditor = static_cast<Editor*>(Core::GetClient())->GetPanelManager().GetPanel<UIEditorPanel>();
                if(component.Layout)
                {
                    if(ImGui::Button("Edit Layout", ImVec2(-FLT_MIN, 0.0f)))
                        uiEditor->OpenLayout(component.Layout->GetID());
                }
                else if(ImGui::Button("Create New Layout", ImVec2(-FLT_MIN, 0.0f)))
                {
                    // Assets/UI/<EntityName>.sui, assigned and opened in the UI Editor right away
                    AssetManager* am = Core::GetAssetManager();
                    const String name = entity.HasComponent<NameComponent>() ? entity.GetComponent<NameComponent>().Name : String("UICanvas");
                    const AssetID layoutID = UIEditorPanel::CreateLayoutAsset(std::filesystem::path(am->GetAssetsDirectory()) / "UI", name);
                    if(layoutID)
                    {
                        component.Layout = am->Load<UILayout>(layoutID);
                        uiEditor->OpenLayout(layoutID);
                    }
                }

                EditorUI::TSeparator("Script");
                DrawAssetDropSlot<Script>("Script", component.ScriptAsset, AssetType::SCRIPT, "None (Script)");
                const bool live = static_cast<Editor*>(Core::GetClient())->IsPlaying() && component.IsInstantiated;
                ScriptFields::DrawInspector(component.ScriptAsset, component.Fields, live ? &component.Instance : nullptr, entity.GetScene());
            });
        }

        if(entity.HasComponent<AudioSourceComponent>())
        {
            AudioSourceComponent& component = entity.GetComponent<AudioSourceComponent>();
            DrawComponent<AudioSourceComponent>(entity, "Audio Source", [&component]() {
                AudioEngine* audioEngine = Core::GetAudioEngine();
                Editor* editor = static_cast<Editor*>(Core::GetClient());

                DrawAssetDropSlot<Audio>("Audio Clip", component.AudioClip, AssetType::AUDIO, "None (Audio)");
                if(!component.AudioClip)
                    return;

                // Preview on the Editor's own bus (outside the mixer, never paused)
                {
                    const Audio* clip = component.AudioClip->GetAssetType() == AssetType::AUDIO ? static_cast<const Audio*>(component.AudioClip.Raw()) : nullptr;
                    const bool previewing = clip && audioEngine->GetPreviewClip() == clip;
                    EditorUI::TLabel("Preview", "Listen to the clip (Editor only, outside the mixer)");
                    if(EditorUI::Button(previewing ? "STOP##AudioPreview" : "PLAY##AudioPreview", ImVec2(-1.0f, 0.0f)) && clip)
                    {
                        if(previewing)
                            audioEngine->StopPreview();
                        else
                            audioEngine->PlayPreview(component.AudioClip.As<Audio>());
                    }
                }

                EditorUI::TSlider<float>("Volume", &component.Volume, 0.0f, 2.0f, "%.2f");
                EditorUI::TSlider<float>("Pitch", &component.Pitch, 0.1f, 3.0f, "%.2f");
                EditorUI::TProperty<bool>("Loop", &component.Loop);
                EditorUI::TProperty<bool>("Play On Awake", &component.PlayOnAwake);
                EditorUI::TSlider<float>("Fade In (s)", &component.FadeInSeconds, 0.0f, 10.0f, "%.2f");
                EditorUI::ItemTooltip("Play On Awake and AudioSourceC:Play() without a fade argument ramp up over this long");
                EditorUI::TProperty<bool>("Streaming", &component.IsStreaming);

                // Bus: stored by ID, so renaming a bus in the mixer keeps every source on it
                const AudioSettings& audioSettings = editor->GetAudioSettings();
                const int busIndex = audioSettings.FindBusByID(static_cast<uint16_t>(std::clamp(component.Bus, 0, 0xFFFF)));
                EditorUI::TLabel("Bus", "Mixer bus it plays on (Audio Mixer panel)");
                ImGui::SetNextItemWidth(-1.0f);
                if(ImGui::BeginCombo("##Bus", busIndex >= 0 ? audioSettings.Buses[static_cast<size_t>(busIndex)].Name.c_str() : "SFX (MISSING BUS!)"))
                {
                    for(const AudioBusSettings& bus : audioSettings.Buses)
                        if(ImGui::Selectable(bus.Name.c_str(), bus.ID == component.Bus))
                            component.Bus = bus.ID;
                    ImGui::EndCombo();
                }
                EditorUI::TSlider<int>("Priority", &component.Priority, 0, 255);
                EditorUI::ItemTooltip("At the voice limit (Project Settings > Audio) the lowest priority sound gives its voice up first.\n"
                                      "Higher = more important: 255 for dialogue/music stingers, 128 default, low for ambience details");

                EditorUI::TSeparator("3D Sound");
                EditorUI::TProperty<bool>("Spatialized", &component.IsSpatialized);
                if(component.IsSpatialized)
                {
                    constexpr auto attenuationModelStrings = std::array { "NONE", "INVERSE_DISTANCE", "LINEAR_DISTANCE", "EXPONENTIAL_DISTANCE" };
                    EditorUI::TComboBox("Attenuation", component.Attenuation, attenuationModelStrings);
                    EditorUI::TProperty<float>("Min Distance", &component.MinDistance, 0.0f, 100000.0f);
                    EditorUI::TProperty<float>("Max Distance", &component.MaxDistance, 0.0f, 100000.0f);
                }
                else
                    EditorUI::TSlider<float>("Pan", &component.Pan, -1.0f, 1.0f, "%.2f");

                // What the engine does with it right now
                if(editor->IsPlaying())
                {
                    const AudioSoundState state = audioEngine->GetState(component.Runtime.Sound);
                    constexpr std::array<const char*, 4> STATE_NAMES = { "Stopped", "Playing", "Virtual (no voice, keeps time)", "Paused" };
                    const char* stateName = component.Runtime.Sound.IsValid() ? STATE_NAMES[static_cast<size_t>(state)] : (component.Active ? "No sound (clip not decodable?)" : "Inactive");
                    EditorUI::TString("State", "%s  %.1f / %.1f s", stateName, audioEngine->GetCursor(component.Runtime.Sound), audioEngine->GetLength(component.Runtime.Sound));
                }
                EditorUI::THint("Music and long ambience: use OGG with Streaming on. That keeps about 1 MB per minute in memory and no PCM.\n\n"
                        "Short SFX : leave Streaming off.They decode once and every source shares the PCM, so there’s no decoding while playing.\n"
                        "Avoid WAV for music.The encoded WAV already sits in RAM, and a non - streamed WAV adds its full PCM copy on top.", Colors::TextMuted, 14.0f, "Hint");
            });
        }

        if(entity.HasComponent<AudioListenerComponent>())
        {
            DrawComponent<AudioListenerComponent>(entity, "Audio Listener", [&entity]() {
                // Only the first active one hears: a second one is a silent mistake
                Uint active = 0;
                for(const auto [listenerEntity, listener] : entity.GetScene()->GetRegistry().view<AudioListenerComponent>().each())
                    active += listener.Active ? 1u : 0u;
                if(active > 1)
                    EditorUI::THint("More than one active Audio Listener in this scene: only the first one is used", Colors::Warning, 14.0f, "Warning");
                EditorUI::THint("Hears the scene's 3D sounds from this entity (position + facing). Without one, the primary camera listens", Colors::TextMuted, 14.0f, "Hint");
            });
        }

        if(entity.HasComponent<CameraFollowComponent>())
        {
            CameraFollowComponent& component = entity.GetComponent<CameraFollowComponent>();
            DrawComponent<CameraFollowComponent>(entity, "Camera Follow", [&component, &entity]() {
                DrawEntityReference(entity, "Target", component.Target, "None (drop an entity)", "The followed entity (the player)", "No target");
                EditorUI::TDragFloat("Distance", &component.Distance, 0.05f, 0.0f, 1000.0f);
                EditorUI::TDragFloat("Yaw", &component.Yaw, 0.5f, -360.0f, 360.0f, "%.1f deg");
                EditorUI::ItemTooltip(component.FollowTargetYaw ? "Added to the target's heading: 0 = behind it" : "Degrees around world up, scripts feed input with CameraFollowC:Orbit");
                EditorUI::TDragFloat("Pitch", &component.Pitch, 0.5f, -89.0f, 89.0f, "%.1f deg");
                EditorUI::TDragFloat("Min Pitch", &component.MinPitch, 0.5f, -89.0f, 89.0f, "%.1f deg");
                EditorUI::TDragFloat("Max Pitch", &component.MaxPitch, 0.5f, -89.0f, 89.0f, "%.1f deg");

                EditorUI::TSeparator("Framing");
                EditorUI::TProperty<glm::vec3>("Pivot Offset", &component.PivotOffset);
                EditorUI::ItemTooltip("From the target's origin to the orbited point (world space, roughly the head)");
                EditorUI::TProperty<glm::vec3>("Framing Offset", &component.FramingOffset);
                EditorUI::ItemTooltip("Camera space shift of the orbit, the view stays parallel: x 0.6 = over the right shoulder");
                EditorUI::TProperty<bool>("Follow Target Yaw", &component.FollowTargetYaw);
                EditorUI::TDragFloat("Position Smooth Time", &component.PositionSmoothTime, 0.005f, 0.0f, 5.0f, "%.3f s");
                EditorUI::TDragFloat("Rotation Smooth Time", &component.RotationSmoothTime, 0.005f, 0.0f, 5.0f, "%.3f s");

                EditorUI::TSeparator("Collision");
                EditorUI::TProperty<bool>("Avoid Obstacles", &component.AvoidObstacles);
                ImGui::BeginDisabled(!component.AvoidObstacles);
                EditorUI::TDragFloat("Radius", &component.CollisionRadius, 0.005f, 0.01f, 5.0f);
                EditorUI::TDragFloat("Min Distance", &component.MinDistance, 0.01f, 0.0f, 100.0f);
                LayerMaskCombo("Hits Layers", component.CollisionLayers);
                ImGui::EndDisabled();
                EditorUI::THint("Moves this camera while the game runs. Give the target's collider a layer the cast skips, or the target is ignored by its body", Colors::TextMuted, 14.0f, "Hint");
            });
        }

        if(entity.HasComponent<CameraPathComponent>())
        {
            CameraPathComponent& component = entity.GetComponent<CameraPathComponent>();
            DrawComponent<CameraPathComponent>(entity, "Camera Path", [&component, &entity]() {
                EditorUI::TProperty<bool>("Closed", &component.Closed);
                EditorUI::TProperty<bool>("Show Path", &component.ShowPath);
                EditorUI::ItemTooltip("Draw the curve in the Scene view when not selected too");

                Uint points = 0;
                for(Uint child = entity.GetComponent<RelationshipComponent>().FirstChild; child != RELATIONSHIP_NULL;
                    child = entity.GetScene()->GetRegistry().get<RelationshipComponent>(static_cast<entt::entity>(child)).NextSibling)
                    points++;
                if(points < 2)
                    EditorUI::THint("A path needs 2 or more child entities: they are its points, in hierarchy order", Colors::Warning, 14.0f, "Warning");
                else
                    EditorUI::THint(std::format("{} points (the children, in hierarchy order). Move them with the gizmos, their rotations are the shot directions", points).c_str(),
                                    Colors::TextMuted, 14.0f, "Hint");

                ImGui::TableNextColumn();
                ImGui::TableNextColumn();
                ImGui::BeginDisabled(static_cast<Editor*>(Core::GetClient())->IsPlaying());
                const bool addPoint = EditorUI::Button("ADD POINT");
                ImGui::EndDisabled();
                if(addPoint)
                {
                    // After the last point, a step further along the last segment
                    Scene* scene = entity.GetScene();
                    glm::vec3 position = glm::vec3(0.0f);
                    const Uint first = entity.GetComponent<RelationshipComponent>().FirstChild;
                    Uint last = first;
                    Uint previous = RELATIONSHIP_NULL;
                    while(last != RELATIONSHIP_NULL)
                    {
                        const Uint next = scene->GetRegistry().get<RelationshipComponent>(static_cast<entt::entity>(last)).NextSibling;
                        if(next == RELATIONSHIP_NULL)
                            break;
                        previous = last;
                        last = next;
                    }
                    if(last != RELATIONSHIP_NULL)
                    {
                        const glm::vec3 end = scene->GetRegistry().get<TransformComponent>(static_cast<entt::entity>(last)).Position;
                        const glm::vec3 before = previous != RELATIONSHIP_NULL ? scene->GetRegistry().get<TransformComponent>(static_cast<entt::entity>(previous)).Position : end - glm::vec3(4.0f, 0.0f, 0.0f);
                        position = end + (end - before);
                    }
                    Entity point;
                    scene->CreateEntity(point, std::format("Point {}", points));
                    scene->SetParent(point, entity);
                    TransformComponent& transform = point.GetComponent<TransformComponent>();
                    transform.Position = position; // Local to the path, like its siblings
                    transform.MarkDirty();
                    static_cast<Editor*>(Core::GetClient())->OnEntityCreated(point); // Undoable "Create", selected to be moved right away
                }
            });
        }

        if(entity.HasComponent<CameraDollyComponent>())
        {
            CameraDollyComponent& component = entity.GetComponent<CameraDollyComponent>();
            DrawComponent<CameraDollyComponent>(entity, "Camera Dolly", [&component, &entity]() {
                constexpr std::array LOOK_MODES = { "PATH ROTATIONS", "AT TARGET", "ALONG PATH" };
                static_assert(LOOK_MODES.size() == static_cast<size_t>(CameraLookMode::COUNT));

                DrawEntityReference(entity, "Path", component.Path, "None (drop a Camera Path)", "The entity with the Camera Path component", "No path");
                const Entity path = component.Path.Get() != 0 ? entity.GetScene()->FindEntityByUUID(component.Path) : Entity();
                if(component.Path.Get() != 0 && (!path || !path.HasComponent<CameraPathComponent>()))
                    EditorUI::THint("This entity has no Camera Path component", Colors::Warning, 14.0f, "Warning");
                EditorUI::TDragFloat("Duration", &component.Duration, 0.05f, 0.01f, 3600.0f, "%.2f s");
                EasingCombo("Easing", component.Easing);
                EditorUI::TProperty<bool>("Play On Start", &component.PlayOnStart);
                EditorUI::TProperty<bool>("Loop", &component.Loop);

                EditorUI::TSeparator("Aim");
                int lookMode = component.LookMode >= 0 && component.LookMode < static_cast<int>(CameraLookMode::COUNT) ? component.LookMode : 0;
                if(EditorUI::TComboBox("Look Mode", lookMode, LOOK_MODES))
                    component.LookMode = lookMode;
                if(lookMode == static_cast<int>(CameraLookMode::TARGET))
                {
                    DrawEntityReference(entity, "Look At", component.LookAt, "None (drop an entity)", "What the camera keeps in frame", "No target");
                    EditorUI::TProperty<glm::vec3>("Look At Offset", &component.LookAtOffset);
                }
                EditorUI::THint("Plays with CameraDollyC:Play() or Play On Start. Overrides a Camera Follow on this camera while it plays", Colors::TextMuted, 14.0f, "Hint");
            });
        }

        if(entity.HasComponent<CameraZoneComponent>())
        {
            CameraZoneComponent& component = entity.GetComponent<CameraZoneComponent>();
            DrawComponent<CameraZoneComponent>(entity, "Camera Zone", [&component, &entity]() {
                DrawEntityReference(entity, "Camera", component.Camera, "None (drop a camera)", "The camera shown while the activator is inside", "No camera", true);
                const Entity camera = component.Camera.Get() != 0 ? entity.GetScene()->FindEntityByUUID(component.Camera) : Entity();
                if(component.Camera.Get() != 0 && (!camera || !camera.HasComponent<CameraComponent>()))
                    EditorUI::THint("This entity has no Camera component", Colors::Warning, 14.0f, "Warning");
                EditorUI::TProperty<glm::vec3>("Size", &component.Size);
                EditorUI::TDragFloat("Blend Time", &component.BlendTime, 0.01f, 0.0f, 30.0f, "%.2f s");
                EasingCombo("Easing", component.Easing);
                EditorUI::TDragInt("Priority", &component.Priority, 0.1f);
                EditorUI::ItemTooltip("Overlapping zones: the highest wins");
                DrawEntityReference(entity, "Activator", component.Activator, "Player (first Character Controller)", "Who switches the camera by walking in", "Back to the player");
                EditorUI::THint("Leaving every zone goes back to the camera from before the first one", Colors::TextMuted, 14.0f, "Hint");
            });
        }

        if(entity.HasComponent<DontDestroyOnLoadComponent>())
        {
            DrawComponent<DontDestroyOnLoadComponent>(entity, "Dont Destroy On Load", [&entity]() {
                if(entity.GetComponent<RelationshipComponent>().Parent != RELATIONSHIP_NULL)
                    EditorUI::THint("Add DontDestroyOnLoad to the Root entity! DontDestroyOnLoadComponent is ignored otherwise!", Colors::Warning, 14.0f, "WARNING");
                else
                    EditorUI::THint("Doing Scene.Load in Lua keeps this entity and its children: scripts keep running with their state, bodies, sounds and its UI canvas stay. "
                                "Loading this scene again skips its copy of the entity. Its camera, listener or environment is only used when the loaded scene has none",
                                Colors::TextMuted, 15.0f, "Hint");
            });
        }
    }

} // namespace Surge
