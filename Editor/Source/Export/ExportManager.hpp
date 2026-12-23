// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Export/ExportSession.hpp"
#include "Export/PlatformExporter.hpp"
#include "Export/ProjectCheck.hpp"
#include <optional>
#include <thread>

namespace Surge
{
    // Owns the platform exporters, the per-project export settings (ExportSettings.json next to the .surgeproj) and the
    // lifetime of a run: queued cooks (the AssetDatabase's workers, the Editor keeps running) -> ExportTask on a worker thread -> result handling back on the main thread.
    // Everything here is main thread only, the worker only sees its ExportTask and the ExportSession
    class ExportManager
    {
    public:
        static constexpr const char* SETTINGS_FILE_NAME = "ExportSettings.json";

        ExportManager();
        ~ExportManager();
        SURGE_DISABLE_COPY_AND_MOVE(ExportManager);

        // Every frame, also while the panel is hidden: swaps settings when the project changes, starts cooking, finishes runs
        void Update();

        // Cancels a running export, waits for it and saves the settings
        void Shutdown();

        ExportCommonSettings& GetCommonSettings() { return mCommon; }
        const Vector<Scope<PlatformExporter>>& GetExporters() const { return mExporters; }
        PlatformExporter* GetExporter(ExportPlatform platform) const;

        template <typename T>
        T* GetExporter() const { return static_cast<T*>(GetExporter(T::GetStaticPlatform())); }

        // Common + platform problems that block the build, empty when it can start
        Vector<String> CollectIssues(ExportPlatform platform);

        // Every saved scene and prefab checked (ProjectCheck), shown in the panel until the next check
        void CheckProject();
        const std::optional<ProjectCheckReport>& GetCheckReport() const { return mCheckReport; }

        // Build flow: CheckBeforeBuild() -> Preflight() -> (confirm when WillCleanOutput()) -> Launch()
        bool CheckBeforeBuild(ExportPlatform platform); // CheckProject: an error fails the run before it starts
        bool Preflight(ExportPlatform platform);        // Output folder safety
        bool WillCleanOutput(ExportPlatform platform);
        const String& GetOutputPath(ExportPlatform platform);
        void Launch(ExportPlatform platform);
        void Cancel() { mSession.RequestCancel(); }

        bool IsBusy() const { return IsExportBusy(mSession.GetState()); }
        ExportStatus GetStatus() const { return mSession.GetStatus(); }
        ExportPlatform GetRunPlatform() const { return mRunPlatform; }
        bool ConsumeFailure(); // true once after a run failed

        void SaveSettings();

    private:
        template <typename T>
        void Register();

        void FailBeforeStart(ExportPlatform platform, const String& reason); // Shown as the run's result in the panel
        void BeginCooking();  // Frame end: saves stale scenes, queues a check of every asset
        void UpdateCooking(); // Every frame until no cook is left
        void StartWorker();   // Frame end, every asset cooked: shaders, collect, then the ExportTask on the worker
        void JoinWorker();
        void OnFinished(ExportState state);
        void LoadSettings(const Path& projectDir);
        String SettingsToString() const;

    private:
        Vector<Scope<PlatformExporter>> mExporters;
        ExportCommonSettings mCommon;

        ExportSession mSession;
        std::optional<ProjectCheckReport> mCheckReport;
        std::thread mWorker;
        Scope<ExportTask> mTask;
        ExportJobInfo mJob;

        ExportPlatform mRunPlatform = ExportPlatform::WINDOWS;
        uint64_t mFrame = 0;
        uint64_t mCookRequestFrame = 0;
        bool mCookScheduled = false;
        bool mWaitingForCooks = false;
        Uint mCooksLeft = 0;
        bool mFinishHandled = true;
        bool mFailurePending = false;

        Path mSettingsProjectDir;
        String mLastSavedSettings;
    };

} // namespace Surge
