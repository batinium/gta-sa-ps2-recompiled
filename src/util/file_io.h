// [sa] Whole-file reads and writes the game, the launcher and the headless tests share (header-only, standard C++). ONE copy here
// instead of one per file (docs/HELPERS.md); launcher/core/files.h forwards to it.
#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <vector>

#include "u8path.h" // pathOf (same folder: includers need no -I src)

namespace sa_util
{
    // root / name, else root / "name-2", "name-3" ...: the first that does not exist yet and that `taken` (when given)
    // does not refuse; name is UTF-8 (a new folder for a mod / an install)
    inline std::filesystem::path uniqueDir(const std::filesystem::path &root, const std::string &name,
                                           const std::function<bool(const std::filesystem::path &)> &taken = nullptr)
    {
        std::error_code ec;
        std::filesystem::path p = root / pathOf(name);
        for (int i = 2; std::filesystem::exists(p, ec) || (taken && taken(p)); ++i)
            p = root / pathOf(name + "-" + std::to_string(i));
        return p;
    }

    // the whole file as bytes; "" when it can't be read
    inline std::string readFile(const std::filesystem::path &path)
    {
        std::ifstream in(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    }

    // the whole file into `out` as bytes; false (out untouched) when it can't be opened
    inline bool readFile(const std::filesystem::path &path, std::string &out)
    {
        std::ifstream in(path, std::ios::binary);
        if (!in)
            return false;
        out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        return true;
    }

    // the whole file as a byte vector; empty when it can't be read
    inline std::vector<uint8_t> readBytes(const std::filesystem::path &path)
    {
        std::ifstream in(path, std::ios::binary);
        return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), {});
    }

    // `n` bytes at `data` as the whole of `path` (truncated, written in place: not atomic, see writeFileAtomic); the
    // parent folders are made when missing. false when the file can't be opened or written.
    inline bool writeFile(const std::filesystem::path &path, const void *data, size_t n)
    {
        std::error_code ec;
        if (path.has_parent_path())
            std::filesystem::create_directories(path.parent_path(), ec);
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        if (!out)
            return false;
        if (n && !out.write(static_cast<const char *>(data), static_cast<std::streamsize>(n)))
            return false;
        out.close();
        return static_cast<bool>(out);
    }
    inline bool writeFile(const std::filesystem::path &path, const std::string &bytes) { return writeFile(path, bytes.data(), bytes.size()); }
    inline bool writeFile(const std::filesystem::path &path, const std::vector<uint8_t> &bytes) { return writeFile(path, bytes.data(), bytes.size()); }

    // the file's last `limit` bytes (all of it when smaller): the end of a log is what matters; "" when it can't be read
    inline std::string readTail(const std::filesystem::path &path, size_t limit)
    {
        std::ifstream in(path, std::ios::binary);
        if (!in)
            return {};
        std::string s((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (s.size() > limit)
            s.erase(0, s.size() - limit);
        return s;
    }

    // `bytes` as the whole of `path`, through a temporary file in the same folder renamed over it (a crash leaves the old
    // file or the new one, never half of one); the folder is made when missing. false (the old file untouched) on a failure.
    inline bool writeFileAtomic(const std::filesystem::path &path, const std::string &bytes)
    {
        std::error_code ec;
        if (path.has_parent_path())
            std::filesystem::create_directories(path.parent_path(), ec);
        std::filesystem::path tmp = path;
        tmp += ".tmp-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
        bool ok;
        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            out.flush();
            ok = static_cast<bool>(out);
        }
        if (ok)
        {
            std::filesystem::rename(tmp, path, ec);
            ok = !ec;
        }
        if (!ok)
            std::filesystem::remove(tmp, ec);
        return ok;
    }
}
