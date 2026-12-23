// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Export/ExportManager.hpp"
#include "Prefab/PrefabEditing.hpp"
#include "Export/ExportSettingsIO.hpp"
#include "Export/ExportUtils.hpp"
#include "Export/Platforms/Android/AndroidExporter.hpp"
#include "Export/Platforms/Apple/IOSExporter.hpp"
#include "Export/Platforms/Apple/MacOSExporter.hpp"
#include "Export/Platforms/Windows/WindowsExporter.hpp"
#include "Shader/ShaderCompiler.hpp"
#include "Surge/Core/Core.hpp"
#include "Surge/Utility/Platform.hpp"
#include "StatusBar/EditorStatusBar.hpp"
#include "Editor.hpp"

#include <json/json.hpp>
#include <algorithm>
#include <format>
#include <fstream>

namespace Surge
{
    static constexpr const char* STATUS_TASK_KEY = "Export";

    ExportManager::ExportManager()
    {
        Register<WindowsExporter>();
        Register<AndroidExporter>();
        Register<IOSExporter>();
        Register<MacOSExporter>();
    }

    ExportManager::~ExportManager()
    {
        Shutdown();
    }

    template <typename T>
    void ExportManager::Register()
    {
        static_assert(std::is_base_of_v<PlatformExporter, T>, "T must derive from PlatformExporter!");
        SG_ASSERT(GetExporter(T::GetStaticPlatform()) == nullptr, "Export platform registered twice!");
        mExporters.push_back(CreateScope<T>());
    }

    PlatformExporter* ExportManager::GetExporter(ExportPlatform platform) const
    {
        for(const Scope<PlatformExporter>& exporter : mExporters)
            if(exporter->GetPlatform() == platform)
                return exporter.get();
        return nullptr;
    }

    void ExportManager::Update()
    {
        mFrame++;
        for(const Scope<PlatformExporter>& exporter : mExporters)
            exporter->Update();

        const Path projectDir = ExportUtils::GetProjectDir();
        if(!IsBusy() && projectDir != mSettingsProjectDir)
        {
            SaveSettings(); // Settings are per project, swap them when the project changes
            LoadSettings(projectDir);
        }

        const ExportState state = mSession.GetState();

        // Cooks are queued at the end of a later frame (scenes are saved first), the Editor keeps running while the workers cook them
        if(state == ExportState::COOKING && !mCookScheduled && mFrame > mCookRequestFrame + 1)
        {
            mCookScheduled = true;
            Core::AddFrameEndCallback([this]() { BeginCooking(); });
        }
        if(mWaitingForCooks)
            UpdateCooking();

        if(IsExportBusy(state))
        {
            const ExportStatus status = mSession.GetStatus();
            String detail = status.CancelRequested ? "Cancelling..." : status.StepName;
            if(!status.CancelRequested && !status.StepDetail.empty())
                detail += ": " + status.StepDetail;
            EditorStatusBar::Get().SetTask(STATUS_TASK_KEY, std::format("Exporting for {}", GetExporter(mRunPlatform)->GetDisplayName()), status.Progress, detail);
        }

        if(!mFinishHandled && IsExportFinished(state))
            OnFinished(state);
    }

    void ExportManager::Shutdown()
    {
        // The worker (and Gradle) must never outlive the editor
        mSession.RequestCancel();
        JoinWorker();
        mTask.reset();
        for(const Scope<PlatformExporter>& exporter : mExporters)
            exporter->Shutdown();
        SaveSettings();
    }

    Vector<String> ExportManager::CollectIssues(ExportPlatform platform)
    {
        Vector<String> issues;
        PlatformExporter* exporter = GetExporter(platform);
        if(!exporter)
            return { "Unknown platform" };

        if(exporter->IsSupported())
        {
            if(!mCommon.StartScene.IsValid())
                issues.push_back("Select a start scene");
            if(mCommon.Branding.AppName.empty())
                issues.push_back("Enter an application name");
        }
        exporter->CollectIssues(issues);
        return issues;
    }

    bool ExportManager::WillCleanOutput(ExportPlatform platform)
    {
        PlatformExporter* exporter = GetExporter(platform);
        return exporter && exporter->GetBaseSettings().CleanOutput;
    }

    const String& ExportManager::GetOutputPath(ExportPlatform platform)
    {
        static const String sEmpty;
        PlatformExporter* exporter = GetExporter(platform);
        return exporter ? exporter->GetBaseSettings().OutputPath : sEmpty;
    }

    void ExportManager::CheckProject()
    {
        mCheckReport = ProjectCheck::Run(mCommon.StartScene);
        const ProjectCheckReport& report = *mCheckReport;
        const String summary = std::format("[Project Check] {} error{}, {} warning{} in {} scene{} and {} prefab{} ({:.2f} s)", report.Errors, report.Errors == 1 ? "" : "s",
                                           report.Warnings, report.Warnings == 1 ? "" : "s", report.Scenes, report.Scenes == 1 ? "" : "s", report.Prefabs,
                                           report.Prefabs == 1 ? "" : "s", report.Seconds);
        if(report.Errors > 0)
            Log<Severity::Error>("{}", summary);
        else if(report.Warnings > 0)
            Log<Severity::Warn>("{}", summary);
        else
            Log<Severity::Info>("{}", summary);
    }

    bool ExportManager::CheckBeforeBuild(ExportPlatform platform)
    {
        if(IsBusy())
            return false;

        CheckProject();
        const size_t errors = mCheckReport->Errors;
        if(errors > 0)
            FailBeforeStart(platform, std::format("The project check found {} error{}: fix {} (PROJECT CHECK lists them), then build again", errors, errors == 1 ? "" : "s", errors == 1 ? "it" : "them"));
        return errors == 0;
    }

    void ExportManager::FailBeforeStart(ExportPlatform platform, const String& reason)
    {
        mSession.Reset();
        mSession.Error(reason);
        mSession.SetState(ExportState::FAILED);
        mRunPlatform = platform;
        mFinishHandled = true; // Shown in the panel, nothing else to do
    }

    bool ExportManager::Preflight(ExportPlatform platform)
    {
        PlatformExporter* exporter = GetExporter(platform);
        String reason;

        bool ok = true;
        if(!exporter || !exporter->IsSupported())
        {
            reason = std::format("{} export is not supported yet.", exporter ? exporter->GetDisplayName() : "This platform's");
            ok = false;
        }
        else
        {
            const ExportPlatformSettings& settings = exporter->GetBaseSettings();
            ok = ExportUtils::ValidateOutputFolder(settings.OutputPath, settings.CleanOutput, reason);
        }

        if(!ok)
            FailBeforeStart(platform, reason);
        return ok;
    }

    void ExportManager::Launch(ExportPlatform platform)
    {
        if(IsBusy())
            return;

        JoinWorker();

        if(!Preflight(platform))
            return;

        mSession.Reset();
        mRunPlatform = platform;
        mCookRequestFrame = mFrame;
        mCookScheduled = false;
        mWaitingForCooks = false;
        mFinishHandled = false;
        mFailurePending = false;
        mSession.Start("Cooking assets");

        mSession.Log(Severity::Info, std::format("Exporting '{}' {} for {}", mCommon.Branding.AppName, ExportUtils::VersionString(mCommon.Branding, true), GetExporter(platform)->GetDisplayName()));
        SaveSettings();
    }

    bool ExportManager::ConsumeFailure()
    {
        const bool failed = mFailurePending;
        mFailurePending = false;
        return failed;
    }

    void ExportManager::BeginCooking()
    {
        if(mSession.IsCancelled())
        {
            mSession.Finish(false);
            return;
        }

        mSession.Log(Severity::Info, "> Cooking assets");
        PrefabEditing::SyncScenesOnDisk(); // Scenes whose prefab instances are older than the prefab (changed outside the Editor) are saved first
        AssetDatabase::Get().CookAllOutdatedAsync();
        mWaitingForCooks = true;
        mCooksLeft = 0;
    }

    void ExportManager::UpdateCooking()
    {
        // Cancelling leaves the cooks running: the Editor wants them anyway
        if(mSession.IsCancelled())
        {
            mWaitingForCooks = false;
            mSession.Finish(false);
            return;
        }

        const Uint left = AssetDatabase::Get().GetPendingCookCount();
        if(left > 0)
        {
            if(left != mCooksLeft)
                mSession.SetDetail(std::format("{} asset{} left", left, left == 1 ? "" : "s"));
            mCooksLeft = left;
            return;
        }

        mWaitingForCooks = false;
        Core::AddFrameEndCallback([this]() { StartWorker(); });
    }

    void ExportManager::StartWorker()
    {
        if(mSession.IsCancelled())
        {
            mSession.Finish(false);
            return;
        }

        Editor* editor = static_cast<Editor*>(Core::GetClient());

        Vector<String> failedShaders;
        if(!ShaderCompiler::CookLoadedShaders(failedShaders))
        {
            for(const String& path : failedShaders)
                mSession.Log(Severity::Error, "Shader failed to compile: " + path);
            mSession.Error(std::format("{} engine shader(s) failed to compile, see the Console", failedShaders.size()));
            mSession.Finish(false);
            return;
        }

        mTask = GetExporter(mRunPlatform)->CreateTask();
        if(!mTask)
        {
            mSession.Error(std::format("{} export is not supported yet.", GetExporter(mRunPlatform)->GetDisplayName()));
            mSession.Finish(false);
            return;
        }

        mJob = {};
        mJob.Branding = mCommon.Branding;
        mJob.Proj = editor->GetCurrentProject();
        mJob.Proj.StartScene = mCommon.StartScene;
        mJob.ProjectDir = ExportUtils::GetProjectDir();

        // Builds ship cooked data only: an asset that failed to cook fails the export instead of missing at runtime
        Vector<String> missing;
        if(!ExportUtils::CollectCookedContent(mJob, missing))
        {
            for(const String& path : missing)
                mSession.Log(Severity::Error, "Not cooked: " + path);
            mSession.Error(std::format("{} asset(s) could not be cooked, see the Console", missing.size()));
            mTask.reset();
            mSession.Finish(false);
            return;
        }

        mSession.SetState(ExportState::RUNNING);
        mWorker = std::thread([this]() {
            bool ok = false;
            try
            {
                ok = mTask->Run(mJob, mSession);
            }
            catch(const std::exception& e)
            {
                mSession.Error(String("Unhandled exception: ") + e.what());
            }
            mSession.Finish(ok);
        });
    }

    void ExportManager::JoinWorker()
    {
        if(mWorker.joinable())
            mWorker.join();
    }

    void ExportManager::OnFinished(ExportState state)
    {
        mFinishHandled = true;
        JoinWorker(); // Already done, the state is its last write
        mTask.reset();

        const ExportStatus status = mSession.GetStatus();
        GetExporter(mRunPlatform)->OnRunFinished(status);
        const char* platformName = GetExporter(mRunPlatform)->GetDisplayName();
        EditorStatusBar& statusBar = EditorStatusBar::Get();
        statusBar.EndTask(STATUS_TASK_KEY);
        switch(state)
        {
            case ExportState::SUCCEEDED:
                if(!status.ResultWarning.empty())
                    statusBar.Notify(Severity::Warn, std::format("{} export finished, but: {}", platformName, status.ResultWarning), 8.0f);
                else
                    statusBar.Notify(Severity::Info, std::format("{} export finished in {}: {}", platformName, ExportUtils::FormatDuration(status.ElapsedSeconds), status.ArtifactPath), 8.0f);
                break;
            case ExportState::FAILED:
                statusBar.Notify(Severity::Error, std::format("{} export failed: {}", platformName, status.FailureSummary.empty() ? "see the Console" : status.FailureSummary), 10.0f);
                break;
            case ExportState::CANCELLED: statusBar.Notify(Severity::Warn, std::format("{} export cancelled", platformName)); break;
            default: break;
        }

        if(state == ExportState::SUCCEEDED)
        {
            if(mCommon.Options.AutoIncrementBuild)
                mCommon.Branding.Build = std::clamp(std::max(mCommon.Branding.Build, mJob.Branding.Build + 1), 1, 65535);
            if(mCommon.Options.OpenFolderWhenDone)
                Platform::OpenInExplorer(mSession.GetStatus().ArtifactPath); // Opens the folder with the artifact selected
        }
        else if(state == ExportState::FAILED)
            mFailurePending = true;

        SaveSettings();
    }

    // Settings persistence (per project, secrets are never written)
    String ExportManager::SettingsToString() const
    {
        const ExportBranding& b = mCommon.Branding;

        nlohmann::json j;
        j["INFO"] = "Export settings, generated by the Surge Editor. Passwords are never stored.";
        j["StartScene"] = mCommon.StartScene.Get();
        j["Platform"] = static_cast<int>(mCommon.SelectedPlatform);
        j["Branding"] = {
            {"AppName", b.AppName}, {"Company", b.Company}, {"Description", b.Description}, {"Copyright", b.Copyright},
            {"Major", b.Major}, {"Minor", b.Minor}, {"Patch", b.Patch}, {"Build", b.Build},
        };
        j["Options"] = {
            {"OpenFolderWhenDone", mCommon.Options.OpenFolderWhenDone}, {"AutoIncrementBuild", mCommon.Options.AutoIncrementBuild},
        };

        for(const Scope<PlatformExporter>& exporter : mExporters)
        {
            nlohmann::json section;
            exporter->SerializeSettings(section);
            if(!section.empty())
                j[exporter->GetDisplayName()] = std::move(section);
        }
        return j.dump(4);
    }

    void ExportManager::SaveSettings()
    {
        if(mSettingsProjectDir.empty())
            return;

        const String text = SettingsToString();
        if(text == mLastSavedSettings)
            return; // Don't touch the file (or its VCS status) when nothing changed

        if(Filesystem::WriteTextFile(mSettingsProjectDir / SETTINGS_FILE_NAME, text))
            mLastSavedSettings = text;
    }

    void ExportManager::LoadSettings(const Path& projectDir)
    {
        // Fresh defaults per project, this also drops the previous project's passwords
        const Project& project = static_cast<Editor*>(Core::GetClient())->GetCurrentProject();
        mCommon = {};
        mCommon.Branding.AppName = project.Name;
        mCommon.StartScene = project.StartScene;
        for(const Scope<PlatformExporter>& exporter : mExporters)
            exporter->ResetSettings();
        mSettingsProjectDir = projectDir;

        std::ifstream file(projectDir / SETTINGS_FILE_NAME);
        if(file)
        {
            try
            {
                nlohmann::json j;
                file >> j;

                uint64_t startScene = mCommon.StartScene.Get();
                ExportSettingsIO::Read(j, "StartScene", startScene);
                mCommon.StartScene = AssetID(startScene);

                int platform = static_cast<int>(mCommon.SelectedPlatform);
                ExportSettingsIO::Read(j, "Platform", platform);
                mCommon.SelectedPlatform = static_cast<ExportPlatform>(std::clamp(platform, 0, static_cast<int>(ExportPlatform::COUNT) - 1));

                if(const auto it = j.find("Branding"); it != j.end())
                {
                    ExportBranding& b = mCommon.Branding;
                    ExportSettingsIO::Read(*it, "AppName", b.AppName);
                    ExportSettingsIO::Read(*it, "Company", b.Company);
                    ExportSettingsIO::Read(*it, "Description", b.Description);
                    ExportSettingsIO::Read(*it, "Copyright", b.Copyright);
                    ExportSettingsIO::Read(*it, "Major", b.Major);
                    ExportSettingsIO::Read(*it, "Minor", b.Minor);
                    ExportSettingsIO::Read(*it, "Patch", b.Patch);
                    ExportSettingsIO::Read(*it, "Build", b.Build);
                }
                if(const auto it = j.find("Options"); it != j.end())
                {
                    ExportSettingsIO::Read(*it, "OpenFolderWhenDone", mCommon.Options.OpenFolderWhenDone);
                    ExportSettingsIO::Read(*it, "AutoIncrementBuild", mCommon.Options.AutoIncrementBuild);
                }

                for(const Scope<PlatformExporter>& exporter : mExporters)
                    if(const auto it = j.find(exporter->GetDisplayName()); it != j.end())
                        exporter->DeserializeSettings(*it);
            }
            catch(const nlohmann::json::exception& e)
            {
                Log<Severity::Warn>("{} Could not read {}: {}", ExportSession::LOG_TAG, SETTINGS_FILE_NAME, e.what());
            }
        }

        mCommon.Branding.Build = std::clamp(mCommon.Branding.Build, 1, 65535);
        mLastSavedSettings = SettingsToString();
    }

} // namespace Surge
