// [shared] What a desktop launcher and the game it started tell each other, so that two programs look like one window
// (docs/LAUNCHER.md "The game's way back"). SA_LAUNCHER_LINK is the start of two file names: the launcher adds lines to <link>.l, the
// game to <link>.g; each side reads the other's. A line is a word, then what belongs to it; a word nobody knows is skipped, so either
// side may be older. Header-only, standard C++, for both programs (launcher/screens/game_window.cpp, src/platform/launcher_link.cpp).
#pragma once

#include "util/sa_home.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>

namespace launcher_link
{
    inline constexpr const char *kEnv = "SA_LAUNCHER_LINK";
    inline constexpr const char *kRestartEnv = "SA_LAUNCHER_LINK_AGAIN"; // the game started itself again: its window opens at once

    // A window's visible frame in the system's desktop units: pixels on Windows and X11, points on macOS (from the main screen's top
    // left corner). While maximized or in full screen: the frame it goes back to, or the screen's.
    struct Place
    {
        int x = 0, y = 0, w = 0, h = 0;
        bool maximized = false, fullscreen = false;

        bool valid() const { return w > 0 && h > 0; }
        bool operator==(const Place &) const = default;
    };

    inline std::string frameWords(const Place &p)
    {
        char out[96];
        std::snprintf(out, sizeof out, "%d %d %d %d %d %d", p.x, p.y, p.w, p.h, p.maximized ? 1 : 0, p.fullscreen ? 1 : 0);
        return out;
    }

    inline Place placeFrom(const std::string &text)
    {
        Place p;
        int maximized = 0, fullscreen = 0;
        if (std::sscanf(text.c_str(), "%d %d %d %d %d %d", &p.x, &p.y, &p.w, &p.h, &maximized, &fullscreen) < 4 || p.w > 100000 || p.h > 100000)
            return {};
        p.maximized = maximized != 0;
        p.fullscreen = fullscreen != 0;
        return p;
    }

    // both programs' logs: the system's clock, so their lines compare
    inline void logStep(const char *who, const std::string &what)
    {
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        std::fprintf(stderr, "[onewindow] %lld %s: %s\n", static_cast<long long>(ms), who, what.c_str());
        std::fflush(stderr);
    }

    // One side's own file, and the reading of the other's
    class End
    {
    public:
        void open(const std::string &link, bool launcher)
        {
            m_mine = link.empty() ? std::filesystem::path() : sa_home::fromUtf8(link + (launcher ? ".l" : ".g"));
            m_theirs = link.empty() ? std::filesystem::path() : sa_home::fromUtf8(link + (launcher ? ".g" : ".l"));
            m_read = 0;
        }
        bool active() const { return !m_mine.empty(); }

        void tell(const std::string &line)
        {
            if (active())
                std::ofstream(m_mine, std::ios::binary | std::ios::app) << line + "\n";
        }

        // every whole line the other side added since the last look: its first word, the rest
        void hear(const std::function<void(const std::string &word, const std::string &rest)> &on)
        {
            std::error_code ec;
            if (!active())
                return;
            const std::uintmax_t size = std::filesystem::file_size(m_theirs, ec);
            if (ec || size <= m_read)
                return;
            std::ifstream in(m_theirs, std::ios::binary);
            in.seekg(static_cast<std::streamoff>(m_read));
            std::string line;
            while (std::getline(in, line) && !in.eof()) // without its line end it is still being written
            {
                m_read += line.size() + 1;
                const size_t gap = line.find(' ');
                on(line.substr(0, gap), gap == std::string::npos ? std::string() : line.substr(gap + 1));
            }
        }

        void remove() // both files; the link is over
        {
            std::error_code ec;
            if (active())
            {
                std::filesystem::remove(m_mine, ec);
                std::filesystem::remove(m_theirs, ec);
            }
            m_mine.clear();
        }

    private:
        std::filesystem::path m_mine, m_theirs;
        std::uintmax_t m_read = 0;
    };
}
