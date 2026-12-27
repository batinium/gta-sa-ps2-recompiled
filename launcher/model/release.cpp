// See release.h. The same lists are in cmake/check_bundle.cmake.
#include "release.h"

#include "core/game.h"
#include "core/text.h"
#include "system.h"

#include <algorithm>
#include <cctype>

namespace fs = std::filesystem;

namespace launcher
{
    namespace
    {
        std::string lower(std::string s)
        {
            for (char &c : s)
                c = char(std::tolower(static_cast<unsigned char>(c)));
            std::replace(s.begin(), s.end(), '\\', '/');
            return s;
        }

        // disc images and the files the game's disc holds (archives, models, textures, data, audio, movies, text)
        constexpr const char *kExtensions[] = {".iso", ".bin", ".cue", ".chd", ".cso", ".zso", ".mdf", ".nrg", ".img",
                                               ".dff", ".txd", ".col", ".ifp", ".ipl", ".ide", ".gxt", ".fxt", ".dat",
                                               ".cfg", ".zon", ".scm", ".pss", ".vag", ".bnk", ".rsl", ".nm", ".elf",
                                               ".irx", ".mcd", ".ps2", ".ps2x-order"};
        // folder names that only ever hold game-derived content here
        constexpr const char *kFolders[] = {"generated", "mc0", "mc1", "elf", "overlays_recomp", "iso", "gamefiles",
                                            "disc", "models", "anim", "audio", "movies", "save_shots", "cache"};
        // file names from the disc (the executables, its boot file)
        constexpr const char *kPrefixes[] = {"slus_", "sles_", "scus_", "slpm_", "slps_", "system.cnf", "ioprp"};
    }

    bool isGameDerived(const std::string &pathIn)
    {
        const std::string path = lower(pathIn);
        std::vector<std::string> parts;
        for (size_t start = 0; start <= path.size();)
        {
            const size_t slash = path.find('/', start);
            const std::string part = path.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
            if (!part.empty() && part != ".")
                parts.push_back(part);
            if (slash == std::string::npos)
                break;
            start = slash + 1;
        }
        if (parts.empty())
            return false;
        const std::string &name = parts.back();
        for (size_t i = 0; i + 1 < parts.size(); ++i)
        {
            const std::string &dir = parts[i];
            if (dir.rfind("generated", 0) == 0) // generated/, generated-sa/: code translated from the disc
                return true;
            for (const char *f : kFolders)
                if (dir == f)
                    return true;
        }
        for (const char *p : kPrefixes)
            if (name.rfind(p, 0) == 0)
                return true;
        for (const char *e : kExtensions)
            if (core::endsWith(name, e))
                return true;
        // the built game itself (it is the recompiled code)
        if (std::find(parts.begin(), parts.end() - 1, "build") != parts.end() - 1)
            for (const core::Title &t : core::kTitles)
                if (name == t.program || name == std::string(t.program) + ".exe")
                    return true;
        return false;
    }

    // The project's source inside the app (tools/build.py --bundle-source: git-tracked files only): code and docs may
    // sit in folders named disc/ or audio/ and hold .cfg / .dat files of their own, so the source copy gets the rule
    // for what can only come from a disc - images, executables, generated code, memory cards
    bool isGameDerivedSource(const std::string &pathIn)
    {
        const std::string path = lower(pathIn);
        const std::string name = path.substr(path.rfind('/') == std::string::npos ? 0 : path.rfind('/') + 1);
        // Match generated directories only. The source also contains tools/generated_command.txt, a
        // project-owned list of compiler flags, which is not translated game code.
        const std::string rooted = "/" + path;
        const size_t generated = rooted.find("/generated");
        if (generated != std::string::npos && rooted.find('/', generated + 1) != std::string::npos)
            return true;
        for (const char *dir : {"/mc0/", "/mc1/", "/gamefiles/", "/overlays_recomp/"})
            if (("/" + path).find(dir) != std::string::npos)
                return true;
        for (const char *p : kPrefixes)
            if (name.rfind(p, 0) == 0)
                return true;
        for (const char *e : {".iso", ".bin", ".cue", ".chd", ".cso", ".zso", ".mdf", ".nrg", ".img", ".elf", ".irx", ".mcd",
                              ".ps2", ".pss", ".vag", ".scm", ".gxt"})
            if (core::endsWith(name, e))
                return true;
        return false;
    }

    fs::path bundleRoot(const fs::path &exe)
    {
        // GTASALauncher.app/Contents/MacOS/GTASALauncher
        const fs::path app = exe.parent_path().parent_path().parent_path();
        if (exe.parent_path().filename() == "MacOS" && app.extension() == ".app")
            return app;
        return exe;
    }

    bool bundleIsClean(const fs::path &exe, std::vector<std::string> &offenders)
    {
        const fs::path root = bundleRoot(exe);
        std::error_code ec;
        if (!fs::is_directory(root, ec))
            return !isGameDerived(pathText(root.filename()));
        for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
             !ec && it != end; it.increment(ec))
        {
            if (!it->is_regular_file(ec))
                continue;
            const std::string rel = pathText(it->path().lexically_relative(root));
            const bool source = rel.rfind("Contents/Resources/source/", 0) == 0 || rel.rfind("source/", 0) == 0;
            if ((source ? isGameDerivedSource(rel) : isGameDerived(rel)) && offenders.size() < 5)
                offenders.push_back(rel);
        }
        return offenders.empty();
    }
}
