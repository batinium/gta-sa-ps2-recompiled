// Small text helpers every layer of the launcher shares (header-only, standard C++): ASCII case, suffixes, UTF-8 out, a
// size or a time as the player reads it, the last part of a path written as text. One copy here instead of one per file
// The ones the game shares live in src/util/str.h (namespace sa_util) and are
// forwarded here, so launcher code keeps writing core::lowerAscii etc.
#pragma once

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <string>
#include <vector>

#include "util/str.h" // lowerAscii / endsWith / appendUtf8 / leafName: the shared copies

namespace core
{
    using sa_util::appendUtf8; // a code point appended as UTF-8
    using sa_util::endsWith;   // s ends with suffix
    using sa_util::leafName;   // the part of a path (as text, either separator) after the last slash
    using sa_util::lowerAscii; // a copy in lower case, ASCII letters only
    using sa_util::splitParts; // the parts between separators (the option parsers: --touch-script, --viewport-script)

    // a size for people: "1.4 GB", "12.0 MB", "3 KB" (never under 1 KB, so a tiny file is not "0 KB")
    // dup-ok: the launcher's one home for it; the game's copies move to src/util/str.h (cleanup stage 5)
    inline std::string sizeText(double bytes)
    {
        char t[32];
        if (bytes >= double(1 << 30))
            std::snprintf(t, sizeof(t), "%.1f GB", bytes / double(1 << 30));
        else if (bytes >= double(1 << 20))
            std::snprintf(t, sizeof(t), "%.1f MB", bytes / double(1 << 20));
        else
            std::snprintf(t, sizeof(t), "%.0f KB", std::max(1.0, bytes / 1024.0));
        return t;
    }

    // a time in the computer's time zone, strftime's format ("%Y-%m-%d %H:%M", "%Y%m%d-%H%M%S"); "" when it can't
    inline std::string localTime(std::time_t t, const char *format)
    {
        char text[64] = {};
        if (const std::tm *tm = std::localtime(&t))
            std::strftime(text, sizeof(text), format, tm);
        return text;
    }
}
