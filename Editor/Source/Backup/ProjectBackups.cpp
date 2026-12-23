// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Backup/ProjectBackups.hpp"
#include "Surge/Core/Logger/Logger.hpp"
#include "Surge/Utility/Filesystem.hpp"
#include <algorithm>
#include <chrono>
#include <ctime>

namespace fs = std::filesystem;

namespace Surge
{
    namespace
    {
        constexpr const char* TEMPORARY_EXTENSION = ".tmp"; // Filesystem::WriteBinaryFile, left behind when the PC went down while it wrote
        constexpr const char* UNSAVED_SUFFIX = " unsaved";

        Path GetBackupsFolder(const Path& projectDirectory) { return projectDirectory / "Backups"; }
        Path GetRecoveryFolder(const Path& projectDirectory) { return GetBackupsFolder(projectDirectory) / "Recovery"; }
        Path GetSourcePath(const Path& projectDirectory, const String& relativePath) { return projectDirectory / "Assets" / relativePath; }

        // Local time. The version files' name format sorts by time (':' can't be in a file name)
        String FormatTime(fs::file_time_type time, const char* format)
        {
            const std::time_t seconds = std::chrono::system_clock::to_time_t(std::chrono::clock_cast<std::chrono::system_clock>(time));
            std::tm local = {};
            localtime_s(&local, &seconds);
            char buffer[32];
            return std::strftime(buffer, sizeof(buffer), format, &local) > 0 ? String(buffer) : String();
        }

        void EnsureFolder(const Path& projectDirectory, const Path& folder)
        {
            Filesystem::CreateOrEnsureDirectories(folder);
            const Path ignoreFile = GetBackupsFolder(projectDirectory) / ".gitignore"; // Backups don't belong into the project's repository
            if(!Filesystem::Exists(ignoreFile))
                Filesystem::WriteTextFile(ignoreFile, "*\n");
        }

        // Newest first: the names are times (compared without the extension, "<time> (2)" is newer than "<time>")
        Vector<Path> ListVersionFiles(const Path& folder)
        {
            Vector<Path> files = Filesystem::GetFilesInDirectory(folder);
            std::sort(files.begin(), files.end(), [](const Path& a, const Path& b) { return a.stem() > b.stem(); });
            return files;
        }

        // Copies 'file' to the versions of relativePath, named after its write time, then drops the oldest ones past MAX_VERSIONS
        void AddVersion(const Path& projectDirectory, const String& relativePath, const Path& file, const char* suffix)
        {
            std::error_code error;
            const fs::file_time_type time = fs::last_write_time(file, error);
            if(error)
                return;

            const Path folder = ProjectBackups::GetVersionsFolder(projectDirectory, relativePath);
            EnsureFolder(projectDirectory, folder);

            const String name = FormatTime(time, "%Y-%m-%d %H-%M-%S") + suffix;
            const String extension = file.extension().string();
            Path target = folder / (name + extension);
            for(int i = 2; Filesystem::Exists(target); i++) // Two versions saved in the same second
            {
                if(fs::last_write_time(target, error) == time)
                    return; // This one is kept already
                target = folder / std::format("{} ({}){}", name, i, extension);
            }
            if(!Filesystem::CopyFile(file, target))
                return;
            fs::last_write_time(target, time, error); // When the version was saved, not when it was copied

            const Vector<Path> versions = ListVersionFiles(folder);
            for(size_t i = ProjectBackups::MAX_VERSIONS; i < versions.size(); i++)
                Filesystem::RemoveFile(versions[i]);
        }

        // Every file below the Recovery folder, relative to it: the paths of the source files they are copies of
        Vector<String> ListRecoveryFiles(const Path& projectDirectory)
        {
            const Path folder = GetRecoveryFolder(projectDirectory);
            Vector<String> files;
            std::error_code error;
            for(fs::recursive_directory_iterator it(folder, error), end; !error && it != end; it.increment(error))
            {
                if(it->is_regular_file(error) && it->path().extension() != TEMPORARY_EXTENSION)
                    files.push_back(it->path().lexically_relative(folder).generic_string());
            }
            return files;
        }

        void RemoveRecoveryFolder(const Path& projectDirectory)
        {
            std::error_code error;
            fs::remove_all(GetRecoveryFolder(projectDirectory), error);
            if(error)
                Log<Severity::Warn>("[Backups] Could not empty {}: {}", GetRecoveryFolder(projectDirectory).string(), error.message());
        }
    } // namespace

    //////////////////////////////////////////////////////////////////////////
    // Versions
    //////////////////////////////////////////////////////////////////////////

    Path ProjectBackups::GetVersionsFolder(const Path& projectDirectory, const String& relativePath)
    {
        return GetBackupsFolder(projectDirectory) / "Versions" / relativePath;
    }

    void ProjectBackups::KeepVersion(const Path& projectDirectory, const String& relativePath, bool always)
    {
        const Path source = GetSourcePath(projectDirectory, relativePath);
        std::error_code error;
        const fs::file_time_type saved = fs::last_write_time(source, error);
        if(error)
            return; // Never saved before

        if(!always)
        {
            const Vector<Path> versions = ListVersionFiles(GetVersionsFolder(projectDirectory, relativePath));
            if(!versions.empty())
            {
                // A negative age (an old file copied over the source from outside) is a version of its own
                const fs::file_time_type::duration age = saved - fs::last_write_time(versions.front(), error);
                if(!error && age >= fs::file_time_type::duration::zero() && age < std::chrono::minutes(MIN_MINUTES_BETWEEN_VERSIONS))
                    return;
            }
        }
        AddVersion(projectDirectory, relativePath, source, "");
    }

    Vector<ProjectBackups::Version> ProjectBackups::GetVersions(const Path& projectDirectory, const String& relativePath)
    {
        Vector<Version> versions;
        for(Path& file : ListVersionFiles(GetVersionsFolder(projectDirectory, relativePath)))
        {
            std::error_code error;
            const fs::file_time_type time = fs::last_write_time(file, error);
            if(error)
                continue;

            String label = FormatTime(time, "%Y-%m-%d %H:%M:%S");
            if(file.stem().string().find(UNSAVED_SUFFIX) != String::npos)
                label += " (unsaved)";
            versions.push_back({ std::move(file), std::move(label) });
        }
        return versions;
    }

    //////////////////////////////////////////////////////////////////////////
    // Recovery
    //////////////////////////////////////////////////////////////////////////

    Vector<ProjectBackups::RecoveryCopy> ProjectBackups::FindRecoveryCopies(const Path& projectDirectory)
    {
        Vector<RecoveryCopy> copies;
        for(String& relativePath : ListRecoveryFiles(projectDirectory))
        {
            std::error_code error;
            const fs::file_time_type written = fs::last_write_time(GetRecoveryFolder(projectDirectory) / relativePath, error);
            if(error)
                continue;

            // Saved after the copy was written, the crash came before the copy was removed
            const fs::file_time_type saved = fs::last_write_time(GetSourcePath(projectDirectory, relativePath), error);
            if(!error && saved > written)
                continue;
            copies.push_back({ std::move(relativePath), FormatTime(written, "%Y-%m-%d %H:%M") });
        }
        std::sort(copies.begin(), copies.end(), [](const RecoveryCopy& a, const RecoveryCopy& b) { return a.RelativePath < b.RelativePath; });
        return copies;
    }

    bool ProjectBackups::Recover(const Path& projectDirectory, std::span<const RecoveryCopy> copies)
    {
        Vector<uint8_t> bytes;
        for(const RecoveryCopy& copy : copies)
        {
            KeepVersion(projectDirectory, copy.RelativePath, true);

            const Path source = GetSourcePath(projectDirectory, copy.RelativePath);
            Filesystem::CreateOrEnsureDirectories(source.parent_path());
            if(!Filesystem::ReadBinaryFile(GetRecoveryFolder(projectDirectory) / copy.RelativePath, bytes) || !Filesystem::WriteBinaryFile(source, bytes.data(), bytes.size()))
            {
                Log<Severity::Error>("[Backups] Could not recover {}", copy.RelativePath);
                return false;
            }
            Log<Severity::Info>("[Backups] Recovered {} ({})", copy.RelativePath, copy.Time);
        }
        RemoveRecoveryFolder(projectDirectory);
        return true;
    }

    void RecoveryStore::Open(const Path& projectDirectory)
    {
        mProjectDirectory = projectDirectory;
        mCopies.clear();
        mNextWrite = 0.0;

        for(const String& relativePath : ListRecoveryFiles(projectDirectory))
            AddVersion(projectDirectory, relativePath, GetRecoveryFolder(projectDirectory) / relativePath, UNSAVED_SUFFIX);
        RemoveRecoveryFolder(projectDirectory);
    }

    void RecoveryStore::Close()
    {
        if(!mProjectDirectory.empty())
            RemoveRecoveryFolder(mProjectDirectory);
        mProjectDirectory.clear();
        mCopies.clear();
        mNextWrite = 0.0;
    }

    void RecoveryStore::Update(std::span<const UnsavedDocument> documents, int minutes, double now)
    {
        SG_ASSERT(!mProjectDirectory.empty(), "[Backups] RecoveryStore::Update without an open project");

        // Saved or discarded since: after the next crash its copy would offer work that is saved already, or was thrown away
        std::erase_if(mCopies, [&](const Copy& copy) {
            if(std::any_of(documents.begin(), documents.end(), [&copy](const UnsavedDocument& document) { return document.RelativePath == copy.RelativePath; }))
                return false;
            Filesystem::RemoveFile(GetRecoveryFolder(mProjectDirectory) / copy.RelativePath);
            return true;
        });

        if(documents.empty() || minutes <= 0)
        {
            mNextWrite = 0.0;
            return;
        }

        const double interval = minutes * 60.0;
        if(mNextWrite == 0.0)
            mNextWrite = now + interval; // The first unsaved change starts the clock
        else if(now >= mNextWrite)
        {
            Write(documents);
            mNextWrite = now + interval;
        }
    }

    void RecoveryStore::Write(std::span<const UnsavedDocument> documents)
    {
        SG_ASSERT(!mProjectDirectory.empty(), "[Backups] RecoveryStore::Write without an open project");

        for(const UnsavedDocument& document : documents)
        {
            const auto copy = std::find_if(mCopies.begin(), mCopies.end(), [&document](const Copy& other) { return other.RelativePath == document.RelativePath; });
            if(copy != mCopies.end() && document.Revision != 0 && copy->Revision == document.Revision)
                continue; // Unchanged since the last copy

            const String text = document.GetSourceText();
            if(text.empty())
                continue;

            const Path path = GetRecoveryFolder(mProjectDirectory) / document.RelativePath;
            EnsureFolder(mProjectDirectory, path.parent_path());
            if(!Filesystem::WriteTextFile(path, text))
            {
                Log<Severity::Warn>("[Backups] Could not write the recovery copy {}", path.string());
                continue;
            }

            if(copy != mCopies.end())
                copy->Revision = document.Revision;
            else
                mCopies.push_back({ document.RelativePath, document.Revision });
        }
    }

} // namespace Surge
