// Scratch-file helpers the headless C++ checks share (header-only, standard C++): ONE copy here instead of one per check.
// Reading a file back is sa_util::readFile (src/util/file_io.h).
#pragma once

#include "util/bytes.h"   // sa_util::putLe32
#include "util/file_io.h" // sa_util::writeFile

namespace sa_test
{
    // writes `bytes` to `path` (binary), creating the parent folders first (the shared sa_util::writeFile; the checks
    // ignore its bool result)
    using sa_util::writeFile;

    inline void setWord(std::string &bytes, size_t at, uint32_t value) // little-endian, over what is there
    {
        std::string word;
        sa_util::putLe32(word, value);
        bytes.replace(at, 4, word);
    }
}
