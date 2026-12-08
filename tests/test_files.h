// Scratch-file helpers the headless C++ checks share (header-only, standard C++): ONE copy here instead of one per check.
// Reading a file back is sa_util::readFile (src/util/file_io.h).
#pragma once

#include "util/file_io.h" // sa_util::writeFile

namespace sa_test
{
    // writes `bytes` to `path` (binary), creating the parent folders first (the shared sa_util::writeFile; the checks
    // ignore its bool result)
    using sa_util::writeFile;
}
