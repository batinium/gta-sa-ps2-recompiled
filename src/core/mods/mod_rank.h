// Which of two mods' copies of one file is used, beyond the load order. A mod that brings a whole archive of the game (gta3.img ...)
// replaces that archive; a file another mod has on its own wins over the archive's entry of that name, whichever of the two loads
// later, as in the PC game's Mod Loader (docs/MODS.md "A single file and a whole game archive"). Files of the same kind go by the load
// order. The player turns a pair of mods round on the launcher's Mods page ("Which one wins?"): modmanager.ini [wins] WINNER=LOSER.
// Header-only standard C++: San Andreas' loader (sa_mods.cpp) and the launcher's list (mods_native.cpp); tools/mods.py has the same rule.
#pragma once

#include "util/bytes.h"
#include "util/str.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace core::modrank
{
    // The archives of San Andreas a mod can stand in for: told by the name, never by the size (another game has none of these names)
    inline const char *const kGameArchives[] = {"gta3.img", "gta_int.img", "player.img", "cutscene.img", "cuts.img"};
    inline bool isGameArchive(const std::string &lowerName)
    {
        return std::any_of(std::begin(kGameArchives), std::end(kGameArchives), [&](const char *a) { return lowerName == a; });
    }
    // A mod's file as the loader names it (path inside the mod): "models/_unpacked_gta3/cheetah.dff" is an entry of its gta3.img
    inline bool inGameArchive(const std::string &rel)
    {
        const size_t leaf = rel.rfind('/');
        if (leaf == std::string::npos)
            return false;
        const std::string dirs = rel.substr(0, leaf), folder = sa_util::lowerAscii(dirs.substr(dirs.rfind('/') + 1)); // (npos + 1 is 0)
        return folder.rfind("_unpacked_", 0) == 0 && isGameArchive(folder.substr(10) + ".img");
    }

    using Choices = std::set<std::pair<std::string, std::string>>; // (winner, loser), lower case
    // From the [wins] lines; of two lines about the same pair the later one counts
    inline Choices choicesOf(const std::vector<std::pair<std::string, std::string>> &lines)
    {
        Choices c;
        for (const auto &[winner, loser] : lines)
        {
            const std::string w = sa_util::lowerAscii(winner), l = sa_util::lowerAscii(loser);
            if (w.empty() || l.empty() || w == l)
                continue;
            c.erase({l, w});
            c.insert({w, l});
        }
        return c;
    }
    // The lines with `winner` over `loser` in them, and nothing else about these two
    inline void setWinner(std::vector<std::pair<std::string, std::string>> &lines, const std::string &winner, const std::string &loser)
    {
        const std::string w = sa_util::lowerAscii(winner), l = sa_util::lowerAscii(loser);
        lines.erase(std::remove_if(lines.begin(), lines.end(),
                                   [&](const auto &kv) {
                                       const std::string a = sa_util::lowerAscii(kv.first), b = sa_util::lowerAscii(kv.second);
                                       return (a == w && b == l) || (a == l && b == w);
                                   }),
                    lines.end());
        lines.emplace_back(winner, loser);
    }
    // A mod is gone: the lines that name it go too
    inline void dropMod(std::vector<std::pair<std::string, std::string>> &lines, const std::string &mod)
    {
        const std::string m = sa_util::lowerAscii(mod);
        lines.erase(std::remove_if(lines.begin(), lines.end(), [&](const auto &kv) { return sa_util::lowerAscii(kv.first) == m || sa_util::lowerAscii(kv.second) == m; }),
                    lines.end());
    }

    // `loose` has the file on its own, `packed` has it in a game archive: does the loose one win?
    inline bool looseWins(const std::string &loose, const std::string &packed, const Choices &choices)
    {
        return !choices.count({sa_util::lowerAscii(packed), sa_util::lowerAscii(loose)});
    }

    // The mods that have one file, in load order: the index of the one whose copy is used (0 for an empty list)
    struct Holder
    {
        std::string mod;
        bool packed = false; // in a whole game archive
    };
    inline size_t firstInLine(const std::vector<Holder> &inLoadOrder, const Choices &choices)
    {
        size_t best = 0;
        for (size_t i = 1; i < inLoadOrder.size(); ++i)
        {
            const Holder &a = inLoadOrder[best], &b = inLoadOrder[i];
            if (a.packed == b.packed || looseWins(b.packed ? a.mod : b.mod, b.packed ? b.mod : a.mod, choices) != b.packed)
                best = i;
        }
        return best;
    }

    // The model, texture and collision names (lower case) in a mod's game archive. Empty when it is no VER2 archive, and when it holds more
    // than `most` entries (a copy of the whole game's archive, used only with img_full=1 in the mod.ini).
    constexpr uint32_t kWholeCopy = 2000, kMostEntries = 40000;
    inline std::set<std::string> archiveNames(const std::filesystem::path &img, uint32_t most)
    {
        std::set<std::string> names;
        std::ifstream in(img, std::ios::binary);
        uint8_t head[8] = {};
        if (!in.read(reinterpret_cast<char *>(head), 8) || std::memcmp(head, "VER2", 4) != 0)
            return names;
        const uint32_t count = sa_util::le32(head + 4);
        if (count > most || count > kMostEntries)
            return names;
        std::vector<char> dir(static_cast<size_t>(count) * 32);
        if (!in.read(dir.data(), static_cast<std::streamsize>(dir.size())))
            return names;
        for (size_t i = 0; i < count; ++i)
        {
            const char *n = dir.data() + i * 32 + 8;
            const std::string name = sa_util::lowerAscii(std::string(n, strnlen(n, 24)));
            const std::string ext = name.size() > 4 ? name.substr(name.size() - 4) : std::string();
            if (ext == ".dff" || ext == ".txd" || ext == ".col")
                names.insert(name);
        }
        return names;
    }
}
