// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Path.hpp"

namespace Surge::LogFile
{
    // Mirrors every log line into <directory>/<fileName> through the log sink, flushed per line so a crash loses nothing already logged. The previous run's file is kept as <stem>-prev<ext>: relaunching after a crash doesn't overwrite its log.
    // A file without the closing "Session ended" line is from a run that crashed or was killed. False when the file could not be opened
    bool Open(const Path& directory, const Path& fileName);
    void Close();

} // namespace Surge::LogFile
