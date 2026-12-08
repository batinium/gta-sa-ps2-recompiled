// [sa] std::filesystem::path <-> UTF-8 std::string (cleanup stage 3; was a file-local `u8` / `pathOf` in about 10 files):
// the bytes of path::u8string() as a plain std::string, and back.
// Header only, standard library only.
#pragma once

#include <filesystem>
#include <string>

namespace sa_util
{
    // the path as UTF-8 text
    inline std::string u8(const std::filesystem::path &p)
    {
        const auto s = p.u8string();
        return std::string(s.begin(), s.end());
    }

    // UTF-8 text as a path
    inline std::filesystem::path pathOf(const std::string &utf8)
    {
#if defined(__cpp_char8_t)
        return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
#else // C++17 (the headless checks build some game files so): u8path is the same conversion there, not deprecated yet
        return std::filesystem::u8path(utf8);
#endif
    }
}
