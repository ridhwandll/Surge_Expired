// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Defines.hpp"
#include "Surge/Core/String.hpp"
#include <atomic>

namespace Surge::Process
{
    // Receives raw chunks of the child's combined stdout/stderr (not split into lines), on the thread that called Run()
    using OutputCallback = void (*)(const char* data, size_t size, void* userData);

    enum class ProcessFlags : uint8_t
    {
        NONE = 0,
        NO_SHELL = BIT(0),             // Starts the program directly instead of through the shell: no cmd.exe, nothing in the line is expanded (% in file names)
        BELOW_NORMAL_PRIORITY = BIT(1) // Background tools (the Editor's cookers): a busy child never slows the app that waits for it
    };
    MAKE_BIT_ENUM(ProcessFlags, uint8_t);

    int ResultOf(const String& commandLine);
    String OutputOf(const String& commandLine, int& result);
    String OutputOf(const String& commandLine);

    // Runs commandLine through the system shell (unless NO_SHELL) in workDir (empty = current), streaming its output while it runs. Safe to call
    // from several threads at once. Setting *cancel terminates the whole process tree. Returns the exit code, -1 if it could not start or was cancelled
    int Run(const String& commandLine, const String& workDir, OutputCallback onOutput, void* userData, const std::atomic<bool>* cancel = nullptr,
            ProcessFlags flags = ProcessFlags::NONE);

} // namespace Surge::Process
