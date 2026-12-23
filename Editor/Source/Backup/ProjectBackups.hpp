// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Backup/UnsavedDocument.hpp"
#include "Surge/Core/Path.hpp"
#include "Surge/Core/Vector.hpp"
#include <span>

namespace Surge
{
    /*
    * The project's safety net: <ProjectDir>/Backups, next to the Assets folder. Editor only, never exported, safe to delete
    *   Recovery/<asset path>              Unsaved work, written every few minutes and before Play. A copy goes as soon as its document is saved or
    *                                      discarded, so what is left when a project opens is what a crash (or a power cut) would have cost
    *   Versions/<asset path>/<time>.<ext> Earlier versions of a source file, named after the time they were saved. The newest MAX_VERSIONS stay
    */
    namespace ProjectBackups
    {
        static constexpr size_t MAX_VERSIONS = 10;
        static constexpr int MIN_MINUTES_BETWEEN_VERSIONS = 5; // Saving every few seconds must not push the older versions out

        struct Version
        {
            Path File;
            String Label; // "2026-12-21 14:30:05", "... (unsaved)" for a recovery copy the user didn't want
        };

        Path GetVersionsFolder(const Path& projectDirectory, const String& relativePath);

        // Copies the source file as it is on disk to its versions, call it before overwriting the file. Skipped (unless always) when the newest version
        // is less than MIN_MINUTES_BETWEEN_VERSIONS older. Does nothing without a file (an asset's first save)
        void KeepVersion(const Path& projectDirectory, const String& relativePath, bool always = false);
        Vector<Version> GetVersions(const Path& projectDirectory, const String& relativePath); // Newest first

        struct RecoveryCopy
        {
            String RelativePath; // Of the source file, in the Assets folder
            String Time;         // When it was written
        };
        // The unsaved work the last session left behind, newer than the saved files
        Vector<RecoveryCopy> FindRecoveryCopies(const Path& projectDirectory);
        // Before the project opens: the copies become the source files, the files they replace are kept as versions. false when one could not be
        // written, the copies stay then
        bool Recover(const Path& projectDirectory, std::span<const RecoveryCopy> copies);
    } // namespace ProjectBackups

    // Keeps the open project's Recovery folder in step with its unsaved documents
    class RecoveryStore
    {
    public:
        void Open(const Path& projectDirectory); // Copies that were not recovered move to the versions
        void Close();                            // The project is left on purpose, everything was saved or discarded

        // About once a second, documents = everything unsaved right now: drops the copies of the others, writes theirs every 'minutes' (0 = never)
        void Update(std::span<const UnsavedDocument> documents, int minutes, double now);
        void Write(std::span<const UnsavedDocument> documents);

    private:
        struct Copy
        {
            String RelativePath;
            uint64_t Revision = 0;
        };

        Path mProjectDirectory; // Empty: no project
        Vector<Copy> mCopies;   // Files in the Recovery folder
        double mNextWrite = 0.0; // 0: nothing is unsaved
    };

} // namespace Surge
