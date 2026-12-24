// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Export/ProjectCheck.hpp"
#include "Asset/AssetDatabase.hpp"
#include "Backup/UnsavedDocument.hpp"
#include "History/SceneCommands.hpp"
#include "Scripting/ScriptChecker.hpp"
#include "Scripting/ScriptFields.hpp"
#include "Surge/Asset/Format/Scene/SerializableComponents.hpp"
#include "Surge/Core/Core.hpp"
#include "Surge/ScriptEngine/ScriptAsset.hpp"
#include "Surge/Utility/Filesystem.hpp"
#include "Editor.hpp"

#include <json/json.hpp>
#include <algorithm>
#include <chrono>
#include <format>
#include <span>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace Surge
{
    namespace
    {
        // Values of a saved component, read without throwing: a missing key or another type gives the fallback
        uint64_t ReadID(const nlohmann::json& object, const String& key)
        {
            const auto it = object.find(key);
            return it != object.end() && it->is_number_integer() ? it->get<uint64_t>() : 0;
        }

        bool ReadBool(const nlohmann::json& object, const String& key, bool fallback)
        {
            const auto it = object.find(key);
            return it != object.end() && it->is_boolean() ? it->get<bool>() : fallback;
        }

        int ReadInt(const nlohmann::json& object, const String& key, int fallback)
        {
            const auto it = object.find(key);
            return it != object.end() && it->is_number_integer() ? it->get<int>() : fallback;
        }

        String ReadString(const nlohmann::json& object, const String& key)
        {
            const auto it = object.find(key);
            return it != object.end() && it->is_string() ? it->get<String>() : String();
        }

        template <typename T>
        const nlohmann::json* FindComponent(const nlohmann::json& entity)
        {
            const auto it = entity.find(SurgeReflect::GetReflection<T>()->GetName());
            return it != entity.end() && it->is_object() ? &*it : nullptr;
        }

        template <typename T>
        String Label()
        {
            return SceneEditUtils::GetComponentLabel(SurgeReflect::GetReflection<T>()->GetName());
        }

        class Checker
        {
        public:
            Checker(AssetManager& assets, ProjectCheckReport& report)
                : mAssets(assets), mReport(report) {}

            void CheckScripts(ScriptChecker& scriptChecker)
            {
                scriptChecker.CheckNow(); // A script saved this frame counts too
                if(!scriptChecker.HasProblems())
                    return;

                const size_t problems = scriptChecker.GetProblemCount();
                const size_t scripts = scriptChecker.GetScriptsWithProblems();
                ProjectProblem& problem = AddToProjectProblems(Severity::Error, String(), std::format("{} problem{} in {} script{}: the Console lists them",
                                                                                             problems, problems == 1 ? "" : "s", scripts, scripts == 1 ? "" : "s"));
                problem.ScriptProblems = true;
            }

            void CheckUnsaved(const Vector<UnsavedDocument>& documents)
            {
                for(const UnsavedDocument& document : documents)
                    AddToProjectProblems(Severity::Warn, document.RelativePath, std::format("{} with unsaved changes: the export uses the saved file", document.Kind));
            }

            void CheckSources(std::span<const AssetMetadata* const> assets)
            {
                const AssetDatabase& database = AssetDatabase::Get();
                for(const AssetMetadata* metadata : assets)
                {
                    if(HasFlag(metadata->Flags, AssetFlags::MEMORY) || metadata->RelativePath.starts_with(SURGE_MEMORY_ASSET_PREFIX))
                        continue; // Built in ("Engine://"), made in code
                    if(!Filesystem::Exists(database.GetAbsolutePath(metadata->RelativePath)))
                        AddToProjectProblems(Severity::Error, metadata->RelativePath, "The source file is missing, so the export can't cook it: restore the file or delete/stop using the asset");
                }
            }

            // A scene or a prefab: both keep their entities in SceneSourceIO's format under "Scene"
            void CheckDocument(const AssetMetadata& metadata, bool startScene)
            {
                SG_ASSERT(metadata.Type == AssetType::SCENE || metadata.Type == AssetType::PREFAB, "[ProjectCheck] Only scenes and prefabs have entities");
                String text;
                if(!Filesystem::ReadTextFile(AssetDatabase::Get().GetAbsolutePath(metadata.RelativePath), text))
                    return; // CheckSources reported it

                mDocument = metadata.ID;
                mDocumentPath = &metadata.RelativePath;
                mEntity = UUID(UUID::INVALID);
                mEntityIDs.clear();
                mInScene = metadata.Type == AssetType::SCENE;
                (mInScene ? mReport.Scenes : mReport.Prefabs)++;

                const nlohmann::json json = nlohmann::json::parse(text, nullptr, false);
                const auto scene = json.is_discarded() ? json.end() : json.find("Scene");
                if(scene == json.end() || !scene->is_object())
                {
                    Add(Severity::Error, "The file can't be read (broken JSON), so the export can't cook it");
                    return;
                }

                // Every entity first: a reference to anything else points to a deleted entity
                Vector<const nlohmann::json*> entities;
                entities.reserve(scene->size());
                for(const nlohmann::json& entity : *scene)
                {
                    if(!entity.is_object())
                        continue; // "Size"
                    entities.push_back(&entity);
                    if(const nlohmann::json* id = FindComponent<IDComponent>(entity))
                        mEntityIDs.insert(ReadID(*id, "ID"));
                }

                size_t primaryCameras = 0;
                for(const nlohmann::json* entity : entities)
                {
                    const nlohmann::json* id = FindComponent<IDComponent>(*entity);
                    const nlohmann::json* name = FindComponent<NameComponent>(*entity);
                    mEntity = UUID(id ? ReadID(*id, "ID") : UUID::INVALID);
                    mEntityName = name ? ReadString(*name, "Name") : String();
                    if(mEntityName.empty())
                        mEntityName = "Entity";
                    CheckEntity(*entity);

                    const nlohmann::json* camera = FindComponent<CameraComponent>(*entity);
                    if(camera && ReadBool(*camera, "Active", true) && ReadBool(*camera, "Primary", true))
                        primaryCameras++;
                }

                mEntity = UUID(UUID::INVALID);
                if(mInScene && primaryCameras > 1)
                    Add(Severity::Warn, std::format("{} active primary cameras: the game shows only one of them", primaryCameras));
                else if(startScene && primaryCameras == 0)
                    Add(Severity::Warn, "The start scene has no active primary camera: the game shows nothing until a script switches to one");
            }

        private:
            // About the entity being checked (the document itself when there is none)
            void Add(Severity level, String message)
            {
                SG_ASSERT(mDocumentPath, "[ProjectCheck] A document problem outside CheckDocument");
                ProjectProblem& problem = mReport.Problems.emplace_back();
                problem.Level = level;
                problem.Location = mEntity.IsValid() ? std::format("{} > {}", *mDocumentPath, mEntityName) : *mDocumentPath;
                problem.Message = std::move(message);
                problem.Document = mDocument;
                problem.EntityID = mEntity;
            }

            ProjectProblem& AddToProjectProblems(Severity level, String location, String message)
            {
                ProjectProblem& problem = mReport.Problems.emplace_back();
                problem.Level = level;
                problem.Location = std::move(location);
                problem.Message = std::move(message);
                return problem;
            }

            bool IsDeletedAsset(uint64_t id) const { return id != 0 && !mAssets.IsRegistered(AssetID(id)); }
            bool IsDeletedEntity(uint64_t id) const { return id != 0 && !mEntityIDs.contains(id); }
            bool IsScript(uint64_t id) const { return id != 0 && mAssets.IsRegistered(AssetID(id)) && mAssets.GetMetadata(AssetID(id)).Type == AssetType::SCRIPT; }

            void CheckEntity(const nlohmann::json& entity)
            {
                CheckAssetFields<SERIALIZABLE_COMPONENTS>(entity);

                if(const nlohmann::json* instance = FindComponent<PrefabInstanceComponent>(entity); instance && IsDeletedAsset(ReadID(*instance, "Prefab")))
                    Add(Severity::Warn, "Its prefab was deleted: the instance keeps its content but can't be updated from it anymore");

                // Scripts and their properties
                if(const nlohmann::json* scripts = FindComponent<ScriptComponent>(entity))
                    CheckScriptComponent(*scripts);
                if(const nlohmann::json* canvas = FindComponent<UICanvasComponent>(entity))
                {
                    const uint64_t script = ReadID(*canvas, "ScriptAsset"); // A deleted one is reported by CheckAssetFields
                    if(IsScript(script))
                        CheckScriptFields(*canvas, AssetID(script), ReadBool(*canvas, "Active", true));
                }

                // References to other entities: the fields Prefab.cpp's VisitEntityReferences remaps
                if(const nlohmann::json* joints = FindComponent<JointComponent>(entity))
                {
                    const auto list = joints->find("Joints");
                    if(list != joints->end() && list->is_array())
                    {
                        for(const nlohmann::json& joint : *list)
                        {
                            if(IsDeletedEntity(ReadID(joint, "ConnectedEntity")))
                                Add(Severity::Error, std::format("{}: joint '{}' is connected to a deleted entity", Label<JointComponent>(), ReadString(joint, "Name")));
                        }
                    }
                }
                if(const nlohmann::json* follow = FindComponent<CameraFollowComponent>(entity))
                    CheckEntityReference<CameraFollowComponent>(*follow, "Target", "it has no Target, so it follows nothing");
                if(const nlohmann::json* dolly = FindComponent<CameraDollyComponent>(entity))
                {
                    CheckEntityReference<CameraDollyComponent>(*dolly, "Path", "it has no Path to move along");
                    const bool looksAtTarget = ReadInt(*dolly, "LookMode", 0) == static_cast<int>(CameraLookMode::TARGET);
                    CheckEntityReference<CameraDollyComponent>(*dolly, "LookAt", looksAtTarget ? "it looks at its LookAt entity, which is empty" : nullptr);
                }
                if(const nlohmann::json* zone = FindComponent<CameraZoneComponent>(entity))
                {
                    CheckEntityReference<CameraZoneComponent>(*zone, "Camera", "it has no Camera to switch to");
                    CheckEntityReference<CameraZoneComponent>(*zone, "Activator", nullptr); // Empty: the first Character Controller
                }

                // Components that do nothing without their asset
                const nlohmann::json* mesh = FindComponent<MeshComponent>(entity);
                const bool hasMesh = mesh && ReadID(*mesh, "MeshAsset") != 0;
                if(mesh && !hasMesh && ReadBool(*mesh, "Active", true))
                    Add(Severity::Warn, std::format("{}: no mesh is set", Label<MeshComponent>()));

                WarnWithoutAsset<AudioSourceComponent>(entity, "AudioClip", "No clip is set");
                WarnWithoutAsset<ParticleSystemComponent>(entity, "Effect", "No effect is set");
                WarnWithoutMesh<ConvexColliderComponent>(entity, hasMesh);
                WarnWithoutMesh<MeshColliderComponent>(entity, hasMesh);
                WarnWithoutMesh<ClothComponent>(entity, hasMesh);
                WarnWithoutMesh<AnimatorComponent>(entity, hasMesh);
                if(const nlohmann::json* attachment = FindComponent<BoneAttachmentComponent>(entity); attachment && ReadBool(*attachment, "Active", true) && ReadString(*attachment, "Bone").empty())
                    Add(Severity::Warn, std::format("{}: no bone is picked, so it is held by nothing", Label<BoneAttachmentComponent>()));
            }

            // Every Ref<Asset> field of every saved component (SerializedFieldKind::ASSET_REF), so a new component is checked with no change here
            template <typename... Components>
            void CheckAssetFields(const nlohmann::json& entity)
            {
                (CheckAssetFieldsOf<Components>(entity), ...);
            }

            template <typename T>
            void CheckAssetFieldsOf(const nlohmann::json& entity)
            {
                const nlohmann::json* component = FindComponent<T>(entity);
                if(!component)
                    return;
                for(const SerializedVariable& variable : GetSerializedVariables<T>())
                {
                    if(variable.Kind == SerializedFieldKind::ASSET_REF && IsDeletedAsset(ReadID(*component, *variable.Name)))
                        Add(Severity::Error, std::format("{}: '{}' uses a deleted asset", Label<T>(), *variable.Name));
                }
            }

            // 'whenEmpty': why an empty reference is a problem, null when empty is fine. Inactive components and prefabs (an instance sets it)
            // are only checked for deleted entities
            template <typename T>
            void CheckEntityReference(const nlohmann::json& component, const String& key, const char* whenEmpty)
            {
                const uint64_t id = ReadID(component, key);
                if(IsDeletedEntity(id))
                    Add(Severity::Error, std::format("{}: '{}' points to a deleted entity", Label<T>(), key));
                else if(id == 0 && whenEmpty && mInScene && ReadBool(component, "Active", true))
                    Add(Severity::Warn, std::format("{}: {}", Label<T>(), whenEmpty));
            }

            template <typename T>
            void WarnWithoutAsset(const nlohmann::json& entity, const String& key, const char* message)
            {
                const nlohmann::json* component = FindComponent<T>(entity);
                if(component && ReadID(*component, key) == 0 && ReadBool(*component, "Active", true))
                    Add(Severity::Warn, std::format("{}: {}", Label<T>(), message));
            }

            // Colliders built from the mesh, cloth and animators all use the entity's Mesh component
            template <typename T>
            void WarnWithoutMesh(const nlohmann::json& entity, bool hasMesh)
            {
                const nlohmann::json* component = FindComponent<T>(entity);
                if(component && !hasMesh && ReadBool(*component, "Active", true))
                    Add(Severity::Warn, std::format("{} needs a mesh: add one to the entity's Mesh component", Label<T>()));
            }

            void CheckScriptComponent(const nlohmann::json& component)
            {
                const bool active = ReadBool(component, "Active", true);
                const auto scripts = component.find("Scripts");
                if(scripts != component.end() && scripts->is_array())
                {
                    for(const nlohmann::json& entry : *scripts)
                        CheckScriptEntry(entry, active && ReadBool(entry, "Active", true));
                }
                else if(component.contains("ScriptAsset")) // Saved before an entity could have several scripts: one, its fields next to it
                    CheckScriptEntry(component, active);
            }

            void CheckScriptEntry(const nlohmann::json& entry, bool active)
            {
                const uint64_t script = ReadID(entry, "ScriptAsset");
                if(script == 0)
                {
                    if(active)
                        Add(Severity::Warn, std::format("{}: a script slot is empty", Label<ScriptComponent>()));
                }
                else if(IsDeletedAsset(script))
                    Add(Severity::Error, std::format("{}: a slot uses a deleted script", Label<ScriptComponent>()));
                else if(!IsScript(script))
                    Add(Severity::Error, std::format("{}: a slot uses '{}', which is not a script", Label<ScriptComponent>(), mAssets.GetMetadata(AssetID(script)).RelativePath));
                else
                    CheckScriptFields(entry, AssetID(script), active);
            }

            // The values set in the Inspector ("Fields", sparse: a value equal to the script's default isn't saved), then the Entity and
            // Asset properties left empty. Inactive scripts and prefabs (each instance sets its own) are only checked for deleted references
            void CheckScriptFields(const nlohmann::json& owner, AssetID script, bool active)
            {
                const String scriptName = Path(mAssets.GetMetadata(script).RelativePath).filename().string();
                Vector<std::pair<std::string_view, uint64_t>> references; // Entity/Asset values set in the Inspector, by property name

                const auto checkReference = [&](std::string_view name, ScriptFieldType type, const nlohmann::json& value) {
                    const uint64_t id = value.is_number_integer() ? value.get<uint64_t>() : 0;
                    if(type == ScriptFieldType::ENTITY && IsDeletedEntity(id))
                        Add(Severity::Error, std::format("{}: property '{}' points to a deleted entity", scriptName, name));
                    else if(type == ScriptFieldType::ASSET && IsDeletedAsset(id))
                        Add(Severity::Error, std::format("{}: property '{}' uses a deleted asset", scriptName, name));
                    return id;
                };

                const auto fields = owner.find("Fields");
                if(fields != owner.end() && fields->is_array())
                {
                    for(const nlohmann::json& field : *fields)
                    {
                        const auto name = field.find("Name");
                        const auto value = field.find("Value");
                        ScriptFieldType type = ScriptFieldType::COUNT;
                        if(name == field.end() || !name->is_string() || value == field.end() || !ScriptFieldTypeFromString(ReadString(field, "Type").c_str(), type))
                            continue;

                        const std::string_view fieldName = name->get_ref<const String&>();
                        if(type == ScriptFieldType::ENTITY || type == ScriptFieldType::ASSET)
                            references.emplace_back(fieldName, checkReference(fieldName, type, *value));
                        else if(type == ScriptFieldType::ARRAY && value->is_array())
                        {
                            ScriptFieldType elementType = ScriptFieldType::COUNT;
                            if(!ScriptFieldTypeFromString(ReadString(field, "ElementType").c_str(), elementType))
                                continue;
                            for(const nlohmann::json& element : *value)
                                checkReference(fieldName, elementType, element);
                        }
                    }
                }

                const ScriptFieldSchema* schema = active && mInScene ? GetSchema(script) : nullptr;
                if(!schema)
                    return;
                for(const ScriptFieldInfo& info : schema->Fields)
                {
                    if(info.Type != ScriptFieldType::ENTITY && info.Type != ScriptFieldType::ASSET)
                        continue;
                    const auto set = std::find_if(references.begin(), references.end(), [&info](const auto& reference) { return reference.first == info.Name; });
                    const uint64_t value = set != references.end() ? set->second : (info.Type == ScriptFieldType::ENTITY ? info.Default.EntityID : info.Default.AssetID);
                    if(value == 0)
                        Add(Severity::Warn, std::format("{}: property '{}' is empty", scriptName, info.Name));
                }
            }

            // The script's Properties (ScriptFields runs it once, cached), null when it can't be loaded or run: the Script Checker reports why
            const ScriptFieldSchema* GetSchema(AssetID script)
            {
                const auto [it, inserted] = mSchemas.try_emplace(script.Get(), nullptr);
                if(inserted)
                {
                    if(const Ref<Script> asset = mAssets.Load<Script>(script))
                    {
                        const ScriptFieldSchema& schema = ScriptFields::GetSchema(asset);
                        it->second = schema.Error.empty() ? &schema : nullptr;
                    }
                }
                return it->second;
            }

        private:
            AssetManager& mAssets;
            ProjectCheckReport& mReport;

            // The document being checked
            AssetID mDocument = AssetID(AssetID::INVALID);
            const String* mDocumentPath = nullptr;
            bool mInScene = false;                   // A prefab's template leaves per instance values empty
            std::unordered_set<uint64_t> mEntityIDs; // Its entities' UUIDs, reused by every document
            UUID mEntity = UUID(UUID::INVALID);
            String mEntityName;

            std::unordered_map<uint64_t, const ScriptFieldSchema*> mSchemas; // By script AssetID, across documents
        };
    } // namespace

    ProjectCheckReport ProjectCheck::Run(AssetID startScene)
    {
        const auto start = std::chrono::steady_clock::now();
        AssetManager& assets = *Core::GetAssetManager();
        Editor& editor = *static_cast<Editor*>(Core::GetClient());

        // By path, so every run lists the same problems in the same order
        Vector<const AssetMetadata*> sorted;
        sorted.reserve(assets.GetRegistryMap().size());
        for(const auto& [id, metadata] : assets.GetRegistryMap())
            sorted.push_back(&metadata);
        std::sort(sorted.begin(), sorted.end(), [](const AssetMetadata* a, const AssetMetadata* b) { return a->RelativePath < b->RelativePath; });

        ProjectCheckReport report;
        Checker checker(assets, report);
        checker.CheckScripts(editor.GetScriptChecker());
        checker.CheckUnsaved(editor.CollectUnsaved());
        checker.CheckSources(sorted);
        for(const AssetMetadata* metadata : sorted)
        {
            if(metadata->Type == AssetType::SCENE || metadata->Type == AssetType::PREFAB)
                checker.CheckDocument(*metadata, metadata->ID == startScene);
        }

        // Errors first, each keeping its order
        const auto firstWarning = std::stable_partition(report.Problems.begin(), report.Problems.end(), [](const ProjectProblem& problem) { return problem.Level == Severity::Error; });
        report.Errors = static_cast<size_t>(firstWarning - report.Problems.begin());
        report.Warnings = report.Problems.size() - report.Errors;
        report.Seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        return report;
    }

} // namespace Surge
