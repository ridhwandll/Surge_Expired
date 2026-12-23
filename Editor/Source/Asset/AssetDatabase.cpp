// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Asset/AssetDatabase.hpp"
#include "Asset/Cookers/AudioCooker.hpp"
#include "Asset/Cookers/FontCooker.hpp"
#include "Asset/Cookers/MaterialCooker.hpp"
#include "Asset/Cookers/MeshCooker.hpp"
#include "Asset/Cookers/ParticleEffectCooker.hpp"
#include "Asset/Cookers/PrefabCooker.hpp"
#include "Asset/Cookers/SceneCooker.hpp"
#include "Asset/Cookers/ScriptCooker.hpp"
#include "Asset/Cookers/Texture2DCooker.hpp"
#include "Asset/Cookers/UILayoutCooker.hpp"
#include "Asset/SourceIO/MaterialSourceWriter.hpp"
#include "Asset/SourceIO/ParticleEffectSourceIO.hpp"
#include "Asset/SourceIO/PrefabSourceIO.hpp"
#include "Asset/SourceIO/SceneSourceIO.hpp"
#include "Asset/SourceIO/UILayoutSourceIO.hpp"
#include "Backup/ProjectBackups.hpp"
#include "Export/ExportUtils.hpp"
#include "StatusBar/EditorStatusBar.hpp"

#include "Surge/Asset/Format/BinarySerialization.hpp"
#include "Surge/Asset/Format/Registry/RegistryFormat.hpp"
#include "Surge/ECS/Scene.hpp"
#include "Surge/ECS/Prefab.hpp"
#include "Surge/Graphics/HighLevel/Mesh.hpp"
#include "Surge/Graphics/Particles/ParticleEffect.hpp"
#include "Surge/Graphics/UISystem/UILayout.hpp"
#include "Surge/Core/Profiler.hpp"
#include "Surge/Utility/Filesystem.hpp"

#include <algorithm>
#include <chrono>
#include <format>
#include <fstream>
#include <iterator>
#include <sstream>
#include <thread>

namespace Surge
{
    static constexpr const char* REGISTRY_FILENAME = "AssetRegistry.surge";
    static constexpr const char* REGISTRY_DELIMITER = "|";
    static constexpr const char* COOK_STATUS_TASK_KEY = "AssetCooking";
    static constexpr float MAIN_THREAD_COOK_BUDGET_MS = 8.0f; // Queued main thread cooks per frame (scenes, prefabs, materials...), at least one

    class EditorCookHook final : public AssetCookHook
    {
    public:
        virtual bool OnLoad(AssetID id, const AssetMetadata& metadata, bool cached) override
        {
            return AssetDatabase::Get().EnsureCooked(id, metadata, cached);
        }
    };

    AssetDatabase& AssetDatabase::Get()
    {
        static AssetDatabase sInstance;
        return sInstance;
    }

    void AssetDatabase::Initialize(AssetManager* assetManager)
    {
        mAssetManager = assetManager;
        RegisterCooker(CreateScope<Texture2DCooker>());
        RegisterCooker(CreateScope<MaterialCooker>());
        RegisterCooker(CreateScope<MeshCooker>());
        RegisterCooker(CreateScope<ScriptCooker>());
        RegisterCooker(CreateScope<FontCooker>());
        RegisterCooker(CreateScope<AudioCooker>());
        RegisterCooker(CreateScope<SceneCooker>());
        RegisterCooker(CreateScope<ParticleEffectCooker>());
        RegisterCooker(CreateScope<UILayoutCooker>());
        RegisterCooker(CreateScope<PrefabCooker>());
        mAssetManager->SetCookHook(CreateScope<EditorCookHook>());
        mAssetManager->SetEditorDataEnabled(true); // Prefab links and overrides of the scenes it loads

        // Half the cores at most: basisu and the mesh optimizer use whole cores, the Editor keeps the rest. Below normal priority, so the
        // frame always comes first
        const Uint workers = std::clamp(std::thread::hardware_concurrency() / 2, 1u, 6u);
        mQueue.Start(workers);
        mInitialized = true;
    }

    void AssetDatabase::Shutdown()
    {
        if(!mInitialized)
            return;

        CancelAllCooks();
        mQueue.Stop(); // Before the cookers go: the workers hold them
        mInitialized = false;
        if(mProjectOpen)
            SaveRegistry();
        mProjectOpen = false;
        mCookers.clear();
        mVerifiedModTimes.clear();
        mRecooked.clear();
    }

    void AssetDatabase::OpenProject(const Path& assetsDirectory)
    {
        const AssetContext context = mAssetManager->GetContext(); // Set up by Core, stays the same across projects
        if(mProjectOpen)
            SaveRegistry();

        CancelAllCooks(); // The last project's cooks must not finish into the new registry
        mAssetManager->Shutdown();
        mAssetManager->Initialize(assetsDirectory, context, false); // AssetRegistry.surge only: an export's Internal/Registry.rREG may be stale
        mVerifiedModTimes.clear();
        mRecooked.clear();
        LoadRegistry();
        mProjectOpen = true;
        QueueBackgroundChecks();
    }

    String AssetDatabase::GetAbsolutePath(const String& relativePath) const
    {
        return mAssetManager->GetAssetsDirectory() + '/' + relativePath;
    }

    //////////////////////////////////////////////////////////////////////////
    // Registry
    //////////////////////////////////////////////////////////////////////////

    // Format (AssetRegistry.surge):
    //    comment lines start with //
    //    <UUID>|<TypeString>|<Relative/path/to/asset.ext OR MemoryString>
    void AssetDatabase::SaveRegistry() const
    {
        const String registryPath = GetAbsolutePath(REGISTRY_FILENAME);
        String text = "// Surge Asset Registry v1\n// Format: UUID|Type|RelativePath\n";
        for(const auto& [id, meta] : mAssetManager->GetRegistryMap())
            std::format_to(std::back_inserter(text), "{}{}{}{}{}\n", id.Get(), REGISTRY_DELIMITER, SurgeReflect::EnumToString(meta.Type), REGISTRY_DELIMITER, meta.RelativePath);

        if(!Filesystem::WriteTextFile(registryPath, text)) // Losing this file would lose every asset's ID
        {
            Log<Severity::Error>("[AssetDatabase] SaveRegistry: Failed to write '{}'.", registryPath);
            return;
        }
        Log<Severity::Info>("[AssetDatabase] Registry saved ({} entries) -> '{}'.", mAssetManager->GetRegistryMap().size(), registryPath);
    }

    void AssetDatabase::LoadRegistry()
    {
        const String registryPath = GetAbsolutePath(REGISTRY_FILENAME);
        String fileContents;
        if(!Filesystem::ReadTextFile(registryPath, fileContents) || fileContents.empty())
        {
            Log<Severity::Warn>("[AssetDatabase] No asset registry at {} (a new project?)", registryPath);
            return;
        }

        std::istringstream stream(fileContents);
        String line;
        Uint count = 0;
        while(std::getline(stream, line))
        {
            if(!line.empty() && line.back() == '\r')
                line.pop_back();

            // Ignore the lines starting with "//"
            if(line.empty() || (line.size() >= 2 && line[0] == '/' && line[1] == '/'))
                continue;

            // Parse: UUID|Type|RelativePath
            const size_t d1 = line.find(REGISTRY_DELIMITER);
            const size_t d2 = line.find(REGISTRY_DELIMITER, d1 + 1);
            if(d1 == String::npos || d2 == String::npos)
            {
                Log<Severity::Warn>("[AssetDatabase] LoadRegistry: Malformed line skipped!");
                continue;
            }

            const String uuidStr = line.substr(0, d1);
            char* endPtr = nullptr;
            errno = 0;
            const uint64_t rawID = strtoull(uuidStr.c_str(), &endPtr, 10);
            if(endPtr == uuidStr.c_str() || errno == ERANGE || rawID == 0)
                continue;

            AssetMetadata meta;
            meta.ID = AssetID(rawID);
            meta.Type = AssetTypeFromString(line.substr(d1 + 1, d2 - d1 - 1).c_str());
            meta.RelativePath = line.substr(d2 + 1);
            if(meta.Type == AssetType::NONE || meta.RelativePath.empty())
                continue;

            if(meta.RelativePath.starts_with(SURGE_MEMORY_ASSET_PREFIX))
                meta.Flags = AssetFlags::VALID | AssetFlags::MEMORY;
            else
            {
                // Without its source the cooked file can still load, until something needs a re-cook
                const bool exists = Filesystem::Exists(GetAbsolutePath(meta.RelativePath)) || Filesystem::Exists(mAssetManager->GetSidecarPath(meta.ID, meta.Type));
                meta.Flags = exists ? AssetFlags::VALID : AssetFlags::MISSING;
                if(!exists)
                    Log<Severity::Warn>("[AssetDatabase] LoadRegistry: Asset Source & Sidecar is missing for {}", meta.RelativePath);
            }

            if(mAssetManager->Register(meta))
                count++;
        }
        Log<Severity::Info>("[AssetDatabase] Registry loaded ({} entries).", count);
    }

    bool AssetDatabase::WriteCookedRegistry(const Path& path) const
    {
        return RegistryBinary::Write(path, mAssetManager->GetRegistryMap());
    }

    //////////////////////////////////////////////////////////////////////////
    // Authoring
    //////////////////////////////////////////////////////////////////////////

    AssetID AssetDatabase::Import(const String& relativePath, AssetType type, bool saveRegistry)
    {
        SG_ASSERT(type != AssetType::NONE, "[AssetDatabase] Cannot import with AssetType::NONE");
        if(relativePath.empty())
            return UUID::INVALID;

        // Built-ins are registered like files: scenes store their ID
        if(relativePath.starts_with(SURGE_MEMORY_ASSET_PREFIX))
        {
            const bool isNew = !mAssetManager->GetIDFromPath(relativePath).IsValid();
            const AssetID id = mAssetManager->GetBuiltin(relativePath, type);
            if(isNew && id && saveRegistry && mProjectOpen)
                SaveRegistry();
            return id;
        }

        const AssetID existing = mAssetManager->GetIDFromPath(relativePath);
        if(existing.IsValid())
            return existing;

        const String absPath = GetAbsolutePath(relativePath);
        if(!Filesystem::Exists(absPath))
        {
            Log<Severity::Warn>("[AssetDatabase] Import failed: file not found: {}!", absPath);
            return UUID::INVALID;
        }

        AssetMetadata meta;
        meta.ID = AssetID();
        meta.Type = type;
        meta.Flags = AssetFlags::VALID;
        meta.RelativePath = relativePath;
        if(!mAssetManager->Register(meta))
            return UUID::INVALID;

        if(saveRegistry)
            SaveRegistry();
        Log<Severity::Info>("[AssetDatabase] Imported '{}' | ID: {} | Type: {}", relativePath, meta.ID.Get(), SurgeReflect::EnumToString(type).data());

        // Worker cooked types (textures, models, fonts, audio) are cooked in the background right away, ready by the time they're used. The
        // others (scenes, prefabs...) load what they reference while they cook: on their first Load, as before
        if(const AssetCooker* cooker = GetCooker(type); cooker && cooker->RunsOnWorker())
            CookAsync(meta.ID, CookPriority::LOW, true);
        return meta.ID;
    }

    bool AssetDatabase::Save(AssetID id)
    {
        const AssetMetadata metadata = mAssetManager->GetMetadata(id);
        if(!metadata.IsValid() || !mAssetManager->IsLoaded(id))
        {
            Log<Severity::Error>("[AssetDatabase] Save: AssetID {} is not loaded!", id.Get());
            return false;
        }

        const Path sourcePath = GetAbsolutePath(metadata.RelativePath);
        switch(metadata.Type)
        {
            case AssetType::SCENE:
            {
                Ref<Scene> scene = mAssetManager->GetLoaded<Scene>(id);
                ProjectBackups::KeepVersion(ExportUtils::GetProjectDir(), metadata.RelativePath);
                return SceneSourceIO::Write(*scene, sourcePath) && WriteCookedFromMemory(id, metadata, *scene);
            }
            case AssetType::PARTICLE_EFFECT:
            {
                Ref<ParticleEffect> effect = mAssetManager->GetLoaded<ParticleEffect>(id);
                return ParticleEffectSourceIO::Write(*effect, sourcePath) && WriteCookedFromMemory(id, metadata, *effect);
            }
            case AssetType::PREFAB:
            {
                Ref<Prefab> prefab = mAssetManager->GetLoaded<Prefab>(id);
                return PrefabSourceIO::Write(*prefab, sourcePath) && WriteCookedFromMemory(id, metadata, *prefab);
            }
            case AssetType::UI_LAYOUT:
            {
                Ref<UILayout> layout = mAssetManager->GetLoaded<UILayout>(id);
                return UILayoutSourceIO::Write(*layout, sourcePath) && WriteCookedFromMemory(id, metadata, *layout);
            }
            case AssetType::MATERIAL:
            {
                Ref<Material> material = mAssetManager->GetLoaded<Material>(id);
                return MaterialSourceWriter::Write(material, sourcePath.generic_string()) && WriteCookedFromMemory(id, metadata, *material);
            }
            case AssetType::MESH:
            {
                // Overrides are the model's import settings: written there, then baked into the cooked mesh. The live mesh already shows them
                Ref<Mesh> mesh = mAssetManager->GetLoaded<Mesh>(id);
                ImportSettings settings = GetImportSettings(id);
                settings.MaterialOverrides.clear();
                const Vector<Ref<Material>>& overrides = mesh->GetMaterialOverrides();
                for(Uint slot = 0; slot < static_cast<Uint>(overrides.size()); slot++)
                {
                    if(overrides[slot] && overrides[slot]->GetID().IsValid())
                        settings.MaterialOverrides[slot] = overrides[slot]->GetID();
                }
                return ImportSettings::Save(sourcePath, settings) && CookInternal(id).Success;
            }
            default:
                Log<Severity::Warn>("[AssetDatabase] Save: {} assets are cooked from their source file only ({})", SurgeReflect::EnumToString(metadata.Type).data(), metadata.RelativePath);
                return false;
        }
    }

    bool AssetDatabase::SaveScriptSource(AssetID id, const String& source)
    {
        const AssetMetadata metadata = mAssetManager->GetMetadata(id);
        if(!metadata.IsValid() || metadata.Type != AssetType::SCRIPT)
        {
            Log<Severity::Error>("[AssetDatabase] SaveScriptSource: AssetID {} is not a registered script", id.Get());
            return false;
        }

        const Path sourcePath = GetAbsolutePath(metadata.RelativePath);
        if(!Filesystem::WriteTextFile(sourcePath, source))
        {
            Log<Severity::Error>("[AssetDatabase] Failed to write {}", sourcePath.string());
            return false;
        }
        Cook(id); // Running instances keep their code, the next Load (Play) reads the new one
        return true;
    }

    bool AssetDatabase::WriteCookedFromMemory(AssetID id, const AssetMetadata& metadata, const Asset& asset)
    {
        const AssetFormat* format = mAssetManager->GetFormat(metadata.Type);
        Rapt0R::Writer payload(64 * 1024);
        if(!format || !format->Write(payload, asset) || payload.HasError())
        {
            Log<Severity::Error>("[AssetDatabase] Could not build the cooked data of {}", metadata.RelativePath);
            return false;
        }

        // The source was just written: the header's input time and hash match it, so the next Load doesn't re-cook
        const CookedHeader header = BuildHeader(metadata, GetCooker(metadata.Type), GetAbsolutePath(metadata.RelativePath));
        const String sidecarPath = mAssetManager->GetSidecarPath(id);
        if(!CookedFileIO::Write(sidecarPath, header, format->GetFormatVersion(), payload.WrittenSpan()))
        {
            Log<Severity::Error>("[AssetDatabase] Failed to write {}", sidecarPath);
            return false;
        }
        mVerifiedModTimes[id] = header.SourceModTime;
        return true;
    }

    bool AssetDatabase::SetPath(AssetID id, const String& newRelativePath, bool saveRegistry)
    {
        // A cook in progress reads the old path: cancelled, queued again from the new one
        const bool cooking = IsCooking(id);
        CancelCook(id);
        const bool moved = mAssetManager->SetPath(id, newRelativePath);
        if(!moved)
        {
            if(cooking)
                CookAsync(id, CookPriority::HIGH, true);
            return false;
        }

        mVerifiedModTimes.erase(id);
        if(mAssetManager->GetMetadata(id).Type == AssetType::SCRIPT)
            Cook(id);
        else if(cooking)
            CookAsync(id, CookPriority::HIGH, true);
        if(saveRegistry)
            SaveRegistry();
        return true;
    }

    void AssetDatabase::Unregister(AssetID id, bool saveRegistry)
    {
        CancelCook(id);
        mAssetManager->Unregister(id);
        mVerifiedModTimes.erase(id);
        if(saveRegistry)
            SaveRegistry();
    }

    ImportSettings AssetDatabase::GetImportSettings(AssetID id) const
    {
        const AssetMetadata& metadata = mAssetManager->GetMetadata(id);
        if(!metadata.IsValid() || HasFlag(metadata.Flags, AssetFlags::MEMORY))
            return {};
        return ImportSettings::Load(GetAbsolutePath(metadata.RelativePath));
    }

    bool AssetDatabase::SetImportSettings(AssetID id, const ImportSettings& settings)
    {
        const AssetMetadata& metadata = mAssetManager->GetMetadata(id);
        if(!metadata.IsValid() || HasFlag(metadata.Flags, AssetFlags::MEMORY) || !ImportSettings::Save(GetAbsolutePath(metadata.RelativePath), settings))
            return false;
        CookAsync(id); // A model's LODs take seconds: the Editor keeps running, the scene's meshes move to the new one when it's done (TakeRecooked)
        return true;
    }

    //////////////////////////////////////////////////////////////////////////
    // Cooking
    //////////////////////////////////////////////////////////////////////////

    uint64_t AssetDatabase::GetFileModTime(const Path& path)
    {
        std::error_code ec;
        const auto time = std::filesystem::last_write_time(path, ec);
        if(ec)
            return 0;
        return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::seconds>(time.time_since_epoch()).count());
    }

    static void HashBytes(uint64_t& hash, const Byte* data, size_t size) // FNV-1a
    {
        for(size_t i = 0; i < size; i++)
            hash = (hash ^ data[i]) * 1099511628211ull;
    }

    void AssetDatabase::RegisterCooker(Scope<AssetCooker> cooker)
    {
        SG_ASSERT(!mInitialized || mQueue.IsEmpty(), "[AssetDatabase] RegisterCooker: cookers can't change while cooks are queued");
        const AssetType type = cooker->GetAssetType();
        mCookers[type] = std::move(cooker);
    }

    const AssetCooker* AssetDatabase::GetCooker(AssetType type) const
    {
        auto it = mCookers.find(type);
        return it != mCookers.end() ? it->second.get() : nullptr;
    }

    uint64_t AssetDatabase::GetInputModTime(const Path& sourcePath)
    {
        return std::max(GetFileModTime(sourcePath), GetFileModTime(ImportSettings::GetPath(sourcePath)));
    }

    uint64_t AssetDatabase::HashInputs(const AssetMetadata& metadata, const AssetCooker* cooker, const Path& sourcePath)
    {
        uint64_t hash = 14695981039346656037ull;
        Vector<Byte> bytes;
        if(Filesystem::ReadBinaryFile(sourcePath, bytes))
            HashBytes(hash, bytes.data(), bytes.size());

        const Path importPath = ImportSettings::GetPath(sourcePath);
        if(Filesystem::Exists(importPath) && Filesystem::ReadBinaryFile(importPath, bytes))
            HashBytes(hash, bytes.data(), bytes.size());

        if(cooker)
        {
            const String extras = cooker->GetExtraInputs(metadata);
            HashBytes(hash, reinterpret_cast<const Byte*>(extras.data()), extras.size());
        }
        return hash;
    }

    CookedHeader AssetDatabase::BuildHeader(const AssetMetadata& metadata, const AssetCooker* cooker, const Path& sourcePath)
    {
        CookedHeader header;
        header.Type = metadata.Type;
        header.CookerVersion = cooker ? cooker->GetCookerVersion() : 0;
        header.SourceModTime = GetInputModTime(sourcePath);
        header.InputHash = HashInputs(metadata, cooker, sourcePath);
        return header;
    }

    bool AssetDatabase::MakeCookContext(AssetID id, CookContext& outContext, const AssetCooker*& outCooker, uint16_t& outFormatVersion) const
    {
        const AssetMetadata& metadata = mAssetManager->GetMetadata(id);
        const AssetCooker* cooker = GetCooker(metadata.Type);
        const AssetFormat* format = mAssetManager->GetFormat(metadata.Type);
        if(!metadata.IsValid() || HasFlag(metadata.Flags, AssetFlags::MEMORY) || !cooker || !format)
            return false;

        outContext.ID = id;
        outContext.Metadata = metadata;
        outContext.AssetsDirectory = mAssetManager->GetAssetsDirectory();
        outContext.SourcePath = GetAbsolutePath(metadata.RelativePath);
        outContext.OutputPath = mAssetManager->GetSidecarPath(id);
        outCooker = cooker;
        outFormatVersion = format->GetFormatVersion();
        return true;
    }

    bool AssetDatabase::CheckNeedsCook(const CookContext& context, const AssetCooker& cooker, uint16_t formatVersion, uint64_t& outInputModTime)
    {
        outInputModTime = 0;
        const String sidecarPath = context.OutputPath.generic_string();
        CookedHeader header;
        if(!CookedFileIO::ReadHeader(sidecarPath, header) || header.Type != context.Metadata.Type || header.FormatVersion != formatVersion ||
           header.CookerVersion != cooker.GetCookerVersion())
            return true;

        // Fast path: no input was written since the cook
        outInputModTime = GetInputModTime(context.SourcePath);
        if(outInputModTime == header.SourceModTime)
            return false;

        // New write times, same content (a fresh clone, a branch switch): only the header's time is updated
        if(HashInputs(context.Metadata, &cooker, context.SourcePath) != header.InputHash)
        {
            Log<Severity::Debug>("[AssetDatabase] Asset {} needs cook, source modified!", context.Metadata.RelativePath);
            return true;
        }

        header.SourceModTime = outInputModTime;
        std::fstream file(sidecarPath, std::ios::in | std::ios::out | std::ios::binary);
        if(file.is_open())
            file.write(reinterpret_cast<const char*>(&header), sizeof(CookedHeader));
        return false;
    }

    CookResult AssetDatabase::RunCook(CookContext& context, const AssetCooker& cooker)
    {
        CookResult result;
        result.OutputPath = context.OutputPath.generic_string();
        context.Settings = ImportSettings::Load(context.SourcePath);
        context.Header = BuildHeader(context.Metadata, &cooker, context.SourcePath); // Before the cooker reads them: an edit during the cook re-cooks

        Filesystem::CreateOrEnsureDirectories(context.OutputPath.parent_path()); // Cookers write temporary files next to their output
        result.Success = cooker.Cook(context);
        if(!result.Success)
        {
            result.Cancelled = context.IsCancelled();
            if(!result.Cancelled)
                Log<Severity::Error>("[AssetDatabase] Cook failed: '{}'", context.Metadata.RelativePath);
            return result;
        }

        result.InputModTime = context.Header.SourceModTime;
        result.InputMegaBytes = Filesystem::FileSizeInMB(context.SourcePath);
        result.OutputMegaBytes = Filesystem::FileSizeInMB(context.OutputPath);
        return result;
    }

    bool AssetDatabase::NeedsCook(AssetID id)
    {
        CookContext context;
        const AssetCooker* cooker = nullptr;
        uint16_t formatVersion = 0;
        if(!MakeCookContext(id, context, cooker, formatVersion))
            return false;

        uint64_t inputModTime = 0;
        return CheckNeedsCook(context, *cooker, formatVersion, inputModTime);
    }

    CookResult AssetDatabase::CookInternal(AssetID id)
    {
        SettleCook(id); // Never two cooks writing one file

        CookContext context;
        const AssetCooker* cooker = nullptr;
        uint16_t formatVersion = 0;
        if(!MakeCookContext(id, context, cooker, formatVersion))
            return {};

        const CookResult result = RunCook(context, *cooker); // On this thread: its main thread calls run inline
        if(result.Success)
            mVerifiedModTimes[id] = result.InputModTime;
        return result;
    }

    CookResult AssetDatabase::Cook(AssetID id)
    {
        const CookResult result = CookInternal(id);
        if(result.Success)
            OnRecooked(id);
        return result;
    }

    void AssetDatabase::OnRecooked(AssetID id)
    {
        const bool loaded = mAssetManager->IsLoaded(id);
        mAssetManager->Invalidate(id);
        if(loaded && std::find(mRecooked.begin(), mRecooked.end(), id) == mRecooked.end())
            mRecooked.push_back(id);
    }

    void AssetDatabase::TakeRecooked(Vector<AssetID>& outIDs)
    {
        outIDs.clear();
        outIDs.swap(mRecooked);
    }

    void AssetDatabase::CookAsync(AssetID id, CookPriority priority, bool checkFirst)
    {
        if(!mInitialized)
            return;

        Scope<CookQueue::Job> job = CreateScope<CookQueue::Job>();
        if(!MakeCookContext(id, job->Context, job->Cooker, job->FormatVersion))
            return;

        job->CheckFirst = checkFirst;
        job->Priority = priority;
        if(mQueue.Add(std::move(job)))
            mBatch.Queued++;
    }

    void AssetDatabase::CookAllOutdatedAsync()
    {
        for(const auto& [id, meta] : mAssetManager->GetRegistryMap())
            CookAsync(id, CookPriority::HIGH, true); // Queuing registers nothing, the map can be walked
    }

    void AssetDatabase::QueueBackgroundChecks()
    {
        // Only the worker cooked types: a stale scene or prefab loads everything it references while it cooks, it waits for its first Load
        for(const auto& [id, meta] : mAssetManager->GetRegistryMap())
        {
            const AssetCooker* cooker = GetCooker(meta.Type);
            if(cooker && cooker->RunsOnWorker())
                CookAsync(id, CookPriority::LOW, true);
        }
    }

    void AssetDatabase::CancelCook(AssetID id)
    {
        if(mQueue.TakeQueued(id))
        {
            mBatch.Finished++;
            return;
        }

        mQueue.Cancel(id);
        if(Scope<CookQueue::Job> job = mQueue.TakeDone(id))
        {
            job->Again = false;
            FinishCook(std::move(job));
        }
    }

    void AssetDatabase::CancelAllCooks()
    {
        mQueue.CancelAll();
        mQueue.TakeAllDone(mDoneJobs);
        for(Scope<CookQueue::Job>& job : mDoneJobs)
        {
            job->Again = false;
            FinishCook(std::move(job));
        }
        mDoneJobs.clear();
        UpdateStatus(); // The queue is empty: ends the status bar task
    }

    bool AssetDatabase::SettleCook(AssetID id)
    {
        bool wrote = false;
        for(;;)
        {
            switch(mQueue.GetState(id))
            {
                case CookQueue::State::NONE:
                    return wrote;
                case CookQueue::State::QUEUED:
                    if(mQueue.TakeQueued(id)) // Not started: the caller cooks it on this thread instead of waiting for a worker
                    {
                        mBatch.Finished++;
                        return wrote;
                    }
                    break; // A worker took it meanwhile: look again
                case CookQueue::State::RUNNING:
                    mQueue.Wait(id);
                    if(mQueue.GetState(id) == CookQueue::State::RUNNING)
                        return wrote; // A main thread cook further up this stack
                    break;
                case CookQueue::State::DONE:
                {
                    Scope<CookQueue::Job> job = mQueue.TakeDone(id);
                    SG_ASSERT(job, "[AssetDatabase] SettleCook: a done job could not be taken out");
                    if(!job)
                        return wrote;
                    wrote |= FinishCook(std::move(job)); // A job asked for again comes back QUEUED, taken out above
                    break;
                }
            }
        }
    }

    bool AssetDatabase::FinishCook(Scope<CookQueue::Job> job)
    {
        SG_ASSERT(job && job->JobState == CookQueue::State::DONE, "[AssetDatabase] FinishCook: the job is not done");
        mBatch.Finished++;

        const AssetID id = job->Context.ID;
        const CookResult& result = job->Result;
        bool wrote = false;
        if(!result.Cancelled && mAssetManager->IsRegistered(id))
        {
            if(result.Success)
            {
                mVerifiedModTimes[id] = result.InputModTime;
                if(!result.UpToDate)
                {
                    wrote = true;
                    mBatch.Cooked++;
                    OnRecooked(id);
                }
            }
            else
                mBatch.Failed++;
        }

        if(job->Again)
            CookAsync(id, job->AgainPriority, job->AgainCheckFirst);
        return wrote;
    }

    void AssetDatabase::Update()
    {
        SURGE_PROFILE_FUNC("AssetDatabase::Update");
        if(mBatch.Queued == 0 && mQueue.IsEmpty())
            return;

        mQueue.RunMainThreadCalls();
        mQueue.RunMainJobs(MAIN_THREAD_COOK_BUDGET_MS);

        mQueue.TakeAllDone(mDoneJobs);
        for(Scope<CookQueue::Job>& job : mDoneJobs)
            FinishCook(std::move(job));
        mDoneJobs.clear();

        UpdateStatus();
    }

    void AssetDatabase::UpdateStatus()
    {
        EditorStatusBar& statusBar = EditorStatusBar::Get();
        if(mQueue.IsEmpty())
        {
            if(mBatch.Shown)
                statusBar.EndTask(COOK_STATUS_TASK_KEY);
            if(mBatch.Failed > 0)
                statusBar.Notify(Severity::Warn, std::format("Cooked {} asset{}, {} failed (see the Console)", mBatch.Cooked, mBatch.Cooked == 1 ? "" : "s", mBatch.Failed));
            else if(mBatch.Cooked > 0)
                statusBar.Notify(Severity::Info, std::format("Cooked {} asset{}", mBatch.Cooked, mBatch.Cooked == 1 ? "" : "s"));
            mBatch = {};
            return;
        }

        // Shown once something is really cooked: a check that finds every file fresh (a project that opens) stays quiet
        Uint cooking = 0;
        AssetID shownID = AssetID(AssetID::INVALID);
        mQueue.ForEachCooking([&cooking, &shownID](const CookQueue::Job& job) {
            if(cooking++ == 0)
                shownID = job.Context.ID;
        });
        if(cooking == 0 && !mBatch.Shown)
            return;
        mBatch.Shown = true;

        const Uint queued = std::max(mBatch.Queued, 1u);
        const Uint finished = std::min(mBatch.Finished, queued);
        const uint64_t key = (static_cast<uint64_t>(finished) << 40) ^ (static_cast<uint64_t>(queued) << 20) ^ cooking ^ (shownID.Get() * 31);
        if(key == mBatch.ShownKey)
            return;
        mBatch.ShownKey = key;

        String detail = std::format("{} of {}", finished, queued);
        if(shownID.IsValid())
        {
            detail += ": " + Filesystem::GetFilenameWithExt(mAssetManager->GetMetadata(shownID).RelativePath);
            if(cooking > 1)
                detail += std::format(" (+{} more)", cooking - 1);
        }
        statusBar.SetTask(COOK_STATUS_TASK_KEY, "Cooking assets", static_cast<float>(finished) / static_cast<float>(queued), detail);
    }

    bool AssetDatabase::EnsureCooked(AssetID id, const AssetMetadata& metadata, bool cached)
    {
        if(HasFlag(metadata.Flags, AssetFlags::MEMORY) || !GetCooker(metadata.Type))
            return false;

        // Cached and verified: one write time check of the source and its .import. A cook queued meanwhile is not waited for
        const Path sourcePath = GetAbsolutePath(metadata.RelativePath);
        if(cached)
        {
            auto it = mVerifiedModTimes.find(id);
            if(it != mVerifiedModTimes.end() && it->second == GetInputModTime(sourcePath))
                return false;
        }

        // Load needs the asset now: a queued cook of it is cooked here instead, a running one is waited for
        const bool settled = SettleCook(id);
        if(!NeedsCook(id))
        {
            mVerifiedModTimes[id] = GetInputModTime(sourcePath);
            return settled;
        }

        Log<Severity::Trace>("[AssetDatabase] Cooked file outdated/missing on Load, cooking now: {}", metadata.RelativePath);
        CookInternal(id);
        return true; // Read the asset from disk again after cooking
    }
}
