// Copyright (c) - SurgeTechnologies - All rights reserved
#include "AssetCooker.hpp"
#include "Surge/Asset/Format/BinarySerialization.hpp"
#include "Surge/Core/Process.hpp"
#include "Surge/Utility/Filesystem.hpp"
#include "Asset/CookQueue.hpp"

namespace Surge
{
    bool CookContext::CallOnMainThread(CookQueue* queue, void (*fn)(void*), void* user, const std::atomic<bool>* cancel)
    {
        return queue->CallOnMainThread(fn, user, cancel);
    }

    bool CookContext::Write(uint16_t formatVersion, const Rapt0R::Writer& payload) const
    {
        if(payload.HasError())
        {
            Log<Severity::Error>("[AssetCooker] Could not build the cooked data of {}", Metadata.RelativePath);
            return false;
        }
        if(!CookedFileIO::Write(OutputPath, Header, formatVersion, payload.WrittenSpan()))
        {
            Log<Severity::Error>("[AssetCooker] Failed to write {}", OutputPath.string());
            return false;
        }
        return true;
    }

    int AssetCooker::RunTool(const String& commandLine, const std::atomic<bool>* cancel)
    {
        // The whole output is kept (a few KB), only its end is logged when the tool fails
        String output;
        auto append = [](const char* data, size_t size, void* user) { static_cast<String*>(user)->append(data, size); };
        const int exitCode = Process::Run(commandLine, String(), append, &output, cancel, Process::ProcessFlags::NO_SHELL | Process::ProcessFlags::BELOW_NORMAL_PRIORITY);

        const bool cancelled = cancel && cancel->load();
        if(exitCode != 0 && !cancelled)
        {
            constexpr size_t MAX_LOGGED = 2048;
            const size_t start = output.size() > MAX_LOGGED ? output.size() - MAX_LOGGED : 0;
            Log<Severity::Error>("[AssetCooker] Tool failed (exit code {}): {}\n{}", exitCode, commandLine, std::string_view(output).substr(start));
        }
        return exitCode;
    }

    String AssetCooker::FindTool(const char* name)
    {
        const Path path = Path("Editor/Tools") / name; // Relative to the working directory, the repository root
        std::error_code error;
        if(!std::filesystem::exists(path, error))
        {
            Log<Severity::Error>("[AssetCooker] {} not found in Editor/Tools", name);
            return {};
        }
        return std::filesystem::absolute(path, error).make_preferred().string();
    }
}
