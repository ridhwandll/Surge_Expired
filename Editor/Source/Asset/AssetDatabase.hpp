// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Asset/AssetManager.hpp"
#include "Surge/Core/Scope.hpp"
#include "Asset/Cookers/AssetCooker.hpp"
#include "Asset/CookQueue.hpp"
#include "Asset/ImportSettings.hpp"
#include <unordered_map>

namespace Surge
{
    // The authoring side of the asset pipeline (Editor only): the project's sources, the text registry (Assets/AssetRegistry.surge),
    // import settings, cooking and saving. It's the only code that writes into a project's Assets folder. The engine's AssetManager
    // only reads cooked files: this keeps its in-memory registry in sync (Register/SetPath/Unregister) and its cache fresh (Invalidate,
    // the cook hook installed by Initialize). Cooks are queued (CookAsync, CookQueue) and run on worker threads while the Editor keeps
    // running; a Load that needs an asset now settles its queued cook first (cooks it itself, or waits for the worker)
    class AssetDatabase
    {
    public:
        static AssetDatabase& Get();

        void Initialize(AssetManager* assetManager); // Registers the cookers, installs the cook hook
        void Shutdown();                             // Writes the text registry of the open project

        // Points the AssetManager at a project's Assets folder: text registry -> AssetManager::Register
        void OpenProject(const Path& assetsDirectory);

        String GetAbsolutePath(const String& relativePath) const;
        AssetManager* GetAssetManager() const { return mAssetManager; }

        // Text registry (AssetRegistry.surge), written after every change by the functions below unless saveRegistry is false (batches)
        void SaveRegistry() const;
        // Cooked registry of every registered asset (exported games read it instead of the text one)
        bool WriteCookedRegistry(const Path& path) const;

        // Import
        // Registers a source file (relative to the Assets folder) or a built-in "Engine://" asset. Returns the existing ID if already imported
        // @return  Stable AssetID, or UUID::INVALID on failure
        AssetID Import(const String& relativePath, AssetType type, bool saveRegistry = true);

        // Create
        // Instantiates a new asset of type T at the given path, saves its source and cooked file, and registers it
        template<IsAssetConcept T, typename... Args>
        Ref<T> Create(const String& relativePath, Args&&... args)
        {
            if(mAssetManager->GetIDFromPath(relativePath).IsValid())
            {
                Log<Severity::Warn>("[AssetDatabase] Create: Asset already exists at path '{}'", relativePath);
                return nullptr;
            }

            AssetMetadata meta;
            meta.ID = AssetID();
            meta.Type = T::GetStaticType();
            meta.RelativePath = relativePath;
            meta.Flags = AssetFlags::VALID;
            if(!mAssetManager->Register(meta))
                return nullptr;

            Ref<T> asset = T::Create(std::forward<Args>(args)...);
            mAssetManager->Adopt(meta.ID, asset);
            Save(meta.ID);
            SaveRegistry();

            Log<Severity::Info>("[AssetDatabase] Created & Saved new asset: {}", relativePath);
            return asset;
        }

        // Save
        // Writes a loaded asset's source (or its import settings) and its cooked file with a fresh header. Scene, Prefab, ParticleEffect, UILayout and
        // Material write their source + the cooked file from memory, Mesh writes its material overrides to its .import and re-cooks
        // @return  false if the asset is not loaded, can't be saved (Texture, Audio, Font, Script) or a write failed
        bool Save(AssetID id);
        // Script Editor: writes a script's source text as is (line endings included), then re-cooks it. A script that doesn't compile keeps
        // its old cooked file (the ScriptCooker logs the error). @return false if id is not a registered script or the write failed
        bool SaveScriptSource(AssetID id, const String& source);

        // SetPath
        // Its source was renamed/moved. Scripts are re-cooked (their chunk name is their path)
        bool SetPath(AssetID id, const String& newRelativePath, bool saveRegistry = true);
        void Unregister(AssetID id, bool saveRegistry = true);

        // Cooking
        void RegisterCooker(Scope<AssetCooker> cooker);
        bool IsCookable(AssetType type) const { return mCookers.contains(type); }
        bool NeedsCook(AssetID id);
        // Cooks now, on the calling (main) thread, after settling a queued or running cook of the asset. Then the next Load reads the new file
        CookResult Cook(AssetID id);
        // Queues a cook and returns: a worker cooks it (the main thread for the types whose cooker doesn't RunsOnWorker, a slice per frame).
        // checkFirst: only when its cooked file is stale. Once done the next Load reads the new file, a loaded asset is listed by TakeRecooked
        void CookAsync(AssetID id, CookPriority priority = CookPriority::HIGH, bool checkFirst = false);
        void CookAllOutdatedAsync(); // A check of every registered asset (before an export): IsCooking() turns false once all are fresh
        bool IsCooking() const { return !mQueue.IsEmpty(); }
        bool IsCooking(AssetID id) const { return mQueue.GetState(id) != CookQueue::State::NONE; }
        Uint GetPendingCookCount() const { return mQueue.GetJobCount(); }
        void CancelCook(AssetID id); // Drops a queued cook of the asset, cancels a running one (its tool is killed) and waits for it
        void CancelAllCooks();       // The Editor leaves the project

        // Main thread, every frame: runs the workers' main thread steps and the main thread cooks, finishes the done ones, shows the progress
        void Update();
        // Loaded assets whose cooked file a cook rewrote since the last call (their holders still use the old version). outIDs is swapped with the list
        void TakeRecooked(Vector<AssetID>& outIDs);

        // Import settings of a registered source (defaults when it has no .import)
        ImportSettings GetImportSettings(AssetID id) const;
        bool SetImportSettings(AssetID id, const ImportSettings& settings); // Writes the .import and queues a re-cook. false when the write failed

        // Called by Load through the cook hook: cooks a stale asset, true when a cached one must be read again
        bool EnsureCooked(AssetID id, const AssetMetadata& metadata, bool cached);

        // Write time (seconds) of a file, 0 when it doesn't exist
        static uint64_t GetFileModTime(const Path& path);

        // Thread safe (cook workers). The cooked file's header against the inputs as they are now: true when it must be cooked. Inputs written
        // again with the same content only get the header's time updated. outInputModTime: the inputs' write time
        static bool CheckNeedsCook(const CookContext& context, const AssetCooker& cooker, uint16_t formatVersion, uint64_t& outInputModTime);
        // Thread safe (cook workers). Reads the import settings, builds the header from the inputs as they are now, then cooks
        static CookResult RunCook(CookContext& context, const AssetCooker& cooker);

    private:
        const AssetCooker* GetCooker(AssetType type) const;
        static CookedHeader BuildHeader(const AssetMetadata& metadata, const AssetCooker* cooker, const Path& sourcePath);
        static uint64_t GetInputModTime(const Path& sourcePath);
        static uint64_t HashInputs(const AssetMetadata& metadata, const AssetCooker* cooker, const Path& sourcePath);
        // A cook's context for a registered, cookable file asset. false (outContext untouched) otherwise
        bool MakeCookContext(AssetID id, CookContext& outContext, const AssetCooker*& outCooker, uint16_t& outFormatVersion) const;
        CookResult CookInternal(AssetID id);
        bool WriteCookedFromMemory(AssetID id, const AssetMetadata& metadata, const Asset& asset);

        // A queued, running or done cook of id is settled first: taken out when queued (the caller cooks), waited for when running, then finished.
        // true when it wrote a new cooked file
        bool SettleCook(AssetID id);
        bool FinishCook(Scope<CookQueue::Job> job); // true when it wrote a new cooked file
        void OnRecooked(AssetID id);
        void QueueBackgroundChecks(); // The worker cooked types of a project that opens: stale ones are cooked while the user works
        void UpdateStatus();

        void LoadRegistry();

    private:
        struct CookBatch // Counts since the queue was last empty, for the status bar
        {
            Uint Queued = 0;
            Uint Finished = 0;
            Uint Cooked = 0;
            Uint Failed = 0;
            bool Shown = false;    // Something was cooked: the task stays on the status bar until the queue is empty
            uint64_t ShownKey = 0; // What the task shows, so it is only set again when that changes
        };

        AssetManager* mAssetManager = nullptr;
        std::unordered_map<AssetType, Scope<AssetCooker>> mCookers;
        std::unordered_map<AssetID, uint64_t> mVerifiedModTimes; // Input write time when the cooked file was last known fresh, the cheap check of cached loads
        CookQueue mQueue;
        Vector<Scope<CookQueue::Job>> mDoneJobs; // Reused by Update
        Vector<AssetID> mRecooked;
        CookBatch mBatch;
        bool mProjectOpen = false;
        bool mInitialized = false;
    };
}
