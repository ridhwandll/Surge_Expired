// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Surge/Core/Logger/LogFile.hpp"
#include "Surge/Core/Defines.hpp"
#include <cstdio>
#include <system_error>

namespace Surge::LogFile
{
    static FILE* sFile = nullptr;

    static const char* SeverityLabel(Severity severity)
    {
        switch(severity)
        {
            case Severity::Trace: return "TRACE";
            case Severity::Info:  return "INFO ";
            case Severity::Debug: return "DEBUG";
            case Severity::Warn:  return "WARN ";
            case Severity::Error: return "ERROR";
            case Severity::Fatal: return "FATAL";
        }
        return "[LogFile.cpp] Undefined Severity Level";
    }

    // Runs under the log lock: must not Log()
    static void OnLog(Severity severity, const String& message, const std::tm& localTime, void*)
    {
        SG_ASSERT_NOMSG(sFile);
        std::fprintf(sFile, "[%02d:%02d:%02d] %s %.*s\n", localTime.tm_hour, localTime.tm_min, localTime.tm_sec, SeverityLabel(severity), static_cast<int>(message.size()), message.data());
        std::fflush(sFile); // Into the OS cache: survives the process dying
    }

    bool Open(const Path& directory, const Path& fileName)
    {
        SG_ASSERT(!sFile, "[LogFile] Already open");

        std::error_code error;
        std::filesystem::create_directories(directory, error);

        const Path path = directory / fileName;
        if(std::filesystem::exists(path, error))
        {
            const Path previous = directory / (fileName.stem().native() + Path("-prev").native() + fileName.extension().native());
            std::filesystem::rename(path, previous, error); // Replaces the older one
        }

#ifdef SURGE_PLATFORM_WINDOWS
        sFile = _wfopen(path.c_str(), L"wb");
#else
        sFile = std::fopen(path.c_str(), "wb");
#endif
        if(!sFile)
        {
            Log<Severity::Warn>("[LogFile] Could not open {}, logging to the console(console is not visible in Runtime lol) only", path.string());
            return false;
        }

        const std::time_t now = std::time(nullptr);
        std::tm ltm{};
#ifdef SURGE_PLATFORM_WINDOWS
        localtime_s(&ltm, &now);
#else
        localtime_r(&now, &ltm);
#endif
        std::fprintf(sFile, "Session started %04d-%02d-%02d %02d:%02d:%02d\n", ltm.tm_year + 1900, ltm.tm_mon + 1, ltm.tm_mday, ltm.tm_hour, ltm.tm_min, ltm.tm_sec);
        std::fflush(sFile);

        SetLogSink(&OnLog, nullptr);
        return true;
    }

    void Close()
    {
        if(!sFile)
            return;

        SetLogSink(nullptr, nullptr);
        std::fputs("Runtime Session ended successfully. Heil RIDT.\n", sFile);
        std::fclose(sFile);
        sFile = nullptr;
    }

} // namespace Surge::LogFile
