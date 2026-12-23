// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Asset/AssetMetadata.hpp"
#include "Surge/Asset/Format/CookedFile.hpp"
#include "Surge/Core/String.hpp"
#include "Asset/ImportSettings.hpp"
#include <atomic>
#include <memory>
#include <type_traits>

namespace Rapt0R
{
    class Writer;
}

namespace Surge
{
    class CookQueue;

    struct CookResult
    {
        bool Success = false;
        bool UpToDate = false;     // A check job found the cooked file fresh: nothing was written (Success is true)
        bool Cancelled = false;    // Abandoned (project closed, asset deleted): not a failure
        uint64_t InputModTime = 0; // The inputs' write time the cooked file is fresh for (AssetDatabase's cheap check of cached loads)
        String OutputPath;
        float InputMegaBytes = 0;
        float OutputMegaBytes = 0;
    };

    // Everything a cooker gets from the AssetDatabase for one asset
    struct CookContext
    {
        AssetID ID;
        AssetMetadata Metadata; // A copy: cooking can register other assets (a model's textures)
        Path AssetsDirectory;   // The project's Assets folder (absolute or relative to the working directory)
        Path SourcePath;        // Absolute
        Path OutputPath;        // The cooked file, Internal/<TYPE>/<id>.r<TYPE>
        ImportSettings Settings;
        CookedHeader Header;    // Type, CookerVersion and the freshness of the inputs, filled in

        const std::atomic<bool>* Cancel = nullptr; // Set when the cook is abandoned: long steps stop early (Process::Run's cancel)
        CookQueue* Queue = nullptr;                // The queue whose worker runs this cook, null on the main thread

        // Writes Header + payload to OutputPath, the payload built by the format's own Write (MeshBinary::Write & co)
        bool Write(uint16_t formatVersion, const Rapt0R::Writer& payload) const;

        bool IsCancelled() const { return Cancel && Cancel->load(std::memory_order_relaxed); }

        // Runs fn on the main thread and waits for it: the registry, the Renderer, loaded assets and Lua are main thread only. On a worker the main
        // thread runs it in its next AssetDatabase::Update (or while it waits for a cook), at most a frame later; inline on the main thread.
        // @return  false when the cook was cancelled before fn could run (fn did not run)
        template<typename F>
        bool RunOnMainThread(F&& fn) const
        {
            if(!Queue)
            {
                fn();
                return true;
            }
            using Fn = std::remove_reference_t<F>;
            void* user = const_cast<void*>(static_cast<const void*>(std::addressof(fn))); // The worker waits in the call: fn outlives it
            return CallOnMainThread(Queue, [](void* data) { (*static_cast<Fn*>(data))(); }, user, Cancel);
        }

    private:
        static bool CallOnMainThread(CookQueue* queue, void (*fn)(void*), void* user, const std::atomic<bool>* cancel);
    };

    // Turns one source file type into the engine's cooked format. Owned and driven by the AssetDatabase, which decides when to cook
    class AssetCooker
    {
    public:
        virtual ~AssetCooker() = default;

        virtual bool Cook(const CookContext& context) const = 0;
        virtual AssetType GetAssetType() const = 0;
        virtual Uint GetCookerVersion() const = 0;

        // true: queued cooks (AssetDatabase::CookAsync) run on a cook worker. Cook then touches nothing of the main thread (registry, Renderer,
        // loaded assets, Lua) except through CookContext::RunOnMainThread, and only files of its own asset. false: they run on the main thread
        virtual bool RunsOnWorker() const { return false; }

        // Inputs besides the source file and its .import, hashed into CookedHeader::InputHash (scripts: their asset path, baked into chunk names)
        virtual String GetExtraInputs([[maybe_unused]] const AssetMetadata& metadata) const { return {}; }

    protected:
        // Runs a command line tool of Editor/Tools (no shell, below normal priority, killed when *cancel is set) and returns its exit code,
        // -1 when it could not start or was cancelled. A failure logs the end of its output
        static int RunTool(const String& commandLine, const std::atomic<bool>* cancel);
        // Editor/Tools/<name> as an absolute path, empty (logged) when it's missing
        static String FindTool(const char* name);
    };
}
