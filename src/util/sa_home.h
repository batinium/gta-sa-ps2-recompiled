// The data home: one folder per user, outside the source folder, with the built game, its sa.ini, the saves, mods,
// logs, captures, screenshots, recordings, the recompiled code and the phone pack. tools/sa_paths.py is the same
// resolver in Python (its text explains the layout); the launcher's self-test checks that the two agree.
//
// Header-only and standard C++ only: the game (src/main.cpp) and the launcher (launcher/model/tasks.cpp) include it.
//
//   resolve(root, env)   which folder, first match wins: SA_HOME; the "data home" setting (location.txt in the default
//                        place); the default place once set up (sa-home.json); the source folder's build/ when it was
//                        set up before the data home (or is a git checkout); else the default place (new).
//   gameHome(exeDir)     the game's view: SA_HOME, else the folder of the game when it holds sa-home.json, else none
//                        (the layout from before: sa.ini next to the game, saves in GTASARecomp/SA).
#pragma once

#include "env.h" // sa_env: the one environment parser
#include "str.h" // sa_util::trimEnds

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>

namespace sa_home
{
    namespace fs = std::filesystem;

    inline constexpr const char *kMarker = "sa-home.json";
    inline constexpr const char *kLocation = "location.txt";

    // the variable's text, "" when unset (src/util/env.h: sa_env::strOr)
    inline std::string env(const char *name) { return sa_env::strOr(name); }

    inline fs::path fromUtf8(const std::string &s)
    {
#if defined(__cpp_char8_t)
        return fs::path(std::u8string(s.begin(), s.end()));
#else
        return fs::u8path(s);
#endif
    }

    // the platform's place (SA_HOME_DEFAULT replaces it: tests, never the player's real one)
    inline fs::path defaultHome()
    {
        if (const std::string d = env("SA_HOME_DEFAULT"); !d.empty())
            return fromUtf8(d);
#if defined(_WIN32)
        if (const std::string local = env("LOCALAPPDATA"); !local.empty())
            return fromUtf8(local) / "GTASARecompiled";
        return fromUtf8(env("USERPROFILE")) / "AppData" / "Local" / "GTASARecompiled";
#elif defined(__APPLE__)
        return fromUtf8(env("HOME")) / "Library" / "Application Support" / "GTASARecompiled";
#else
        if (const std::string xdg = env("XDG_DATA_HOME"); !xdg.empty() && xdg[0] == '/')
            return fromUtf8(xdg) / "gta-sa-recompiled";
        return fromUtf8(env("HOME")) / ".local" / "share" / "gta-sa-recompiled";
#endif
    }

    inline std::string readTrimmed(const fs::path &p)
    {
        std::ifstream in(p, std::ios::binary);
        std::string s((std::istreambuf_iterator<char>(in)), {});
        return sa_util::trimEnds(std::move(s), "\n\r \t", " \t");
    }

    inline bool isHome(const fs::path &dir)
    {
        std::error_code ec;
        return !dir.empty() && fs::is_regular_file(dir / kMarker, ec);
    }

    // a source folder set up before the data home: a game, settings or CMake tree in build/, or .sa-build-dir
    inline bool legacyPresent(const fs::path &root)
    {
        std::error_code ec;
        if (root.empty())
            return false;
        if (fs::exists(root / ".sa-build-dir", ec))
            return true;
        const fs::path b = root / "build";
        for (const char *m : {"sa.ini", "build_info.json", "sa", "sa.exe"})
            if (fs::exists(b / m, ec))
                return true;
        return fs::exists(b / "release" / "CMakeCache.txt", ec);
    }

    struct Paths
    {
        std::string mode; // env, setting, home, legacy, new
        fs::path home, build, data, generated, android, disc, source;
        bool homeMode() const { return mode != "legacy"; }
    };

    inline Paths resolve(const fs::path &root)
    {
        Paths p;
        const fs::path def = defaultHome();
        const std::string pointer = readTrimmed(def / kLocation);
        std::error_code ec;
        if (const std::string e = env("SA_HOME"); !e.empty())
            p.mode = "env", p.home = fromUtf8(e);
        else if (!pointer.empty())
            p.mode = "setting", p.home = fromUtf8(pointer);
        else if (isHome(def))
            p.mode = "home", p.home = def;
        else if (legacyPresent(root) || (!root.empty() && fs::exists(root / ".git", ec)))
            p.mode = "legacy", p.home = def;
        else
            p.mode = "new", p.home = def;
        if (p.mode == "legacy")
        {
            const std::string chosen = readTrimmed(root / ".sa-build-dir");
            p.build = chosen.empty() ? root / "build" : fromUtf8(chosen);
            p.data = fs::path(); // the game's own default (GTASARecomp/SA) unless SA_DATA_DIR
            p.generated = root / "generated-sa";
            p.android = root / "build" / "android";
        }
        else
        {
            p.build = p.home;
            p.data = p.home / "data";
            p.generated = p.home / "generated-sa";
            p.android = p.home / "android";
        }
        if (const std::string b = env("SA_BUILD_DIR"); !b.empty())
            p.build = fromUtf8(b);
        if (const std::string d = env("SA_DATA_DIR"); !d.empty())
            p.data = fromUtf8(d);
        p.disc = p.home / "disc";
        p.source = p.home / "source";
        return p;
    }

    // The game's own view (it knows no source folder): SA_HOME, else its folder when that is a data home.
    // SA_HOME_LEGACY=1: the layout from before (sa.ini next to the game, saves in GTASARecomp/SA), whatever else says.
    inline fs::path gameHome(const fs::path &exeDir)
    {
        if (env("SA_HOME_LEGACY") == "1")
            return {};
        if (const std::string e = env("SA_HOME"); !e.empty())
            return fromUtf8(e);
        if (isHome(exeDir))
            return exeDir;
        return {};
    }
}
