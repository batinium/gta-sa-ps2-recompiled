// Whole-file reads the launcher's model shares (header-only, standard C++). One copy here instead of one per file
// readFile / readTail are the shared copies of src/util/file_io.h, forwarded here.
#pragma once

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "util/file_io.h" // readFile / readTail: the shared copies

namespace core
{
    using sa_util::readFile; // the whole file as bytes; "" when it can't be read
    using sa_util::readTail; // the file's last `limit` bytes (all of it when smaller)

    // a path's last part (the file or folder name) as UTF-8 text
    inline std::string pathLeaf(const std::filesystem::path &p)
    {
        const auto u = p.filename().u8string();
        return std::string(u.begin(), u.end());
    }
}
