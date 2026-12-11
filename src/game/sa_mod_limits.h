// [sa] The size rules of the mod installers (docs/MODS.md "Size limits") and the copy of a folder that can be gigabytes: shared by
// the game's installer (sa_modmgr.cpp) and the launcher's / phone one (sa_mod_install.cpp); tools/mods.py has the same numbers and
// tools/imgtxd_check.py compares them. Header-only, standard C++ and the OS.
//
//   one file                256 MB: what the loader reads (a loose .txd / .dff)
//   an .img archive         1 GB out of a .zip / .7z / .rar, 8 GB in a folder: the loader reads its entries one at a time
//   everything in one mod   2 GB out of an archive (a small zip can unpack to anything). A folder is what it looks like: over 2 GB
//                           the installer asks first (bigFolder), then only the free disk space counts
//   a phone or tablet       256 MB / 2 GB for everything, nothing is asked
#pragma once

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <system_error>

#if defined(__APPLE__)
#include <sys/clonefile.h>
#endif
#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif
#ifndef SA_MODEXT_RUNS // (a test may define it as 0 to check the phone behaviour on a computer)
#if defined(__ANDROID__) || (defined(__APPLE__) && TARGET_OS_IPHONE)
#define SA_MODEXT_RUNS 0
#else
#define SA_MODEXT_RUNS 1
#endif
#endif

namespace gtasa::modinstall
{
    constexpr uint64_t kMaxFileBytes = 256ull << 20;
    constexpr uint64_t kMaxTotalBytes = 2048ull << 20;
    constexpr uint64_t kMaxImgArchived = SA_MODEXT_RUNS ? 1024ull << 20 : kMaxFileBytes;
    constexpr uint64_t kMaxImgFolder = SA_MODEXT_RUNS ? 8192ull << 20 : kMaxFileBytes;
    constexpr uint64_t kDiskReserve = 1024ull << 20; // left free after a big copy

    // "8.5 GB", "340 MB"
    inline std::string gbText(uint64_t bytes)
    {
        char t[32];
        if (bytes >= (1000ull << 20))
            std::snprintf(t, sizeof(t), "%.1f GB", double(bytes) / double(1ull << 30));
        else
            std::snprintf(t, sizeof(t), "%llu MB", static_cast<unsigned long long>((bytes + (1ull << 20) - 1) >> 20));
        return t;
    }

    inline std::string bigQuestion(const std::string &name, uint64_t bytes)
    {
        return name + " is " + gbText(bytes) + ". Big mods take disk space and memory. Install it anyway?";
    }

    // Copies the files of one folder, `total` bytes in all. Where the file system can share a file's blocks (APFS) a copy takes no
    // space; else the free space is checked before the first real copy, so a full disk is said at once instead of after 6 GB.
    class FolderCopy
    {
    public:
        explicit FolderCopy(uint64_t total) : m_left(total) {}
        // "" or an error
        std::string copy(const std::filesystem::path &from, const std::filesystem::path &to, uint64_t bytes)
        {
            std::error_code ec;
#if defined(__APPLE__)
            if (bytes >= (16ull << 20) && ::clonefile(from.c_str(), to.c_str(), 0) == 0)
            {
                m_left -= bytes < m_left ? bytes : m_left;
                return {};
            }
#endif
            if (!m_checked && m_left > kMaxFileBytes)
            {
                m_checked = true;
                const std::filesystem::space_info s = std::filesystem::space(to.parent_path(), ec);
                if (!ec && s.available < m_left + kDiskReserve)
                    return "not enough disk space: it needs " + gbText(m_left + kDiskReserve) + ", " + gbText(s.available) + " is free";
                ec.clear();
            }
            std::filesystem::copy_file(from, to, std::filesystem::copy_options::overwrite_existing, ec);
            m_left -= bytes < m_left ? bytes : m_left;
            return ec ? "cannot copy " + from.filename().string() + ": " + ec.message() : std::string();
        }

    private:
        uint64_t m_left;
        bool m_checked = false;
    };
}
