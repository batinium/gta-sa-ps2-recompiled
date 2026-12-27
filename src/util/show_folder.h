// [core] A folder in the system's file browser (Explorer, Finder, the desktop's file manager), from a game: the recordings folder
// (core/capture/record.cpp) and the mods folder (core/mods/menu). The launcher has its own (launcher/model/system.h openFolder).
// False where nothing can show it (a phone or tablet: the caller says its path instead). Made when it is missing. Never waits.
#pragma once

#include "util/u8path.h"

#include <cstdlib>
#include <filesystem>
#include <string>
#include <system_error>
#include <thread>

namespace sa_util
{
    inline bool showFolder(const std::filesystem::path &dir)
    {
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
#if defined(__ANDROID__) || defined(SA_IOS)
        return false;
#else
        const std::string p = u8(dir);
#if defined(_WIN32)
        const std::string cmd = "explorer \"" + p + "\"";
#else
        std::string q; // in single quotes: a quote of the name itself closes, escapes and opens again
        for (char c : p)
            q += c == '\'' ? std::string("'\\''") : std::string(1, c);
#if defined(__APPLE__)
        const std::string cmd = "open '" + q + "'";
#else
        const std::string cmd = "xdg-open '" + q + "' >/dev/null 2>&1";
#endif
#endif
        std::thread([cmd] { (void)std::system(cmd.c_str()); }).detach();
        return true;
#endif
    }
}
