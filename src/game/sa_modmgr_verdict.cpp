// [sa] Mod Bay verdict (sa_modmgr_verdict.h): pure function of a ModReport. See the header for the rules.
#include "game/sa_modmgr_verdict.h"
#include "util/str.h" // lower / leafName / startsWith / contains: the shared string helpers

#include <algorithm>
#include <cctype>
#include <map>
#include <set>

namespace gtasa::modmgr
{
    namespace
    {
        using Disc = mods::ModDisc;
        using FS = Disc::FileStatus;

        using sa_util::leafName;
        using sa_util::contains; // part occurs in the text (util/str.h)
        using sa_util::startsWith;

        bool pcPlugin(const Disc::FileReport &f)
        {
            return f.status == FS::Unsupported &&
                   (f.ext == ".asi" || f.ext == ".dll" || f.ext == ".exe" || f.ext == ".cleo" || f.ext == ".cm" || startsWith(sa_util::lower(f.rel), "cleo/") || contains(f.detail, "CLEO folder"));
        }
        using sa_util::isOneOf;
        bool pictureExt(const std::string &ext) { return isOneOf(ext, {".png", ".bmp", ".tga", ".dds", ".jpg", ".jpeg", ".gif"}); }
        // a file the game could load by its kind: a readme, a settings file or a script's saved state is none
        bool gameFile(const std::string &ext) { return core::modstatus::countsForChange("a" + ext); }
        // a model, collision, animation, map, sound or text file: left out, a player can miss it (a spare texture dictionary or data file is not seen)
        bool missable(const std::string &ext) { return gameFile(ext) && !isOneOf(ext, {".txd", ".dat", ".cfg"}); }
        bool movieExt(const std::string &ext) { return isOneOf(ext, {".mpg", ".mpeg", ".pss", ".bik", ".avi", ".mp4", ".wmv"}); }
        // the kinds a player misses when a mod brings some and none of them is used, whatever their share of its files ("" for the rest)
        std::string wholeKind(const std::string &ext)
        {
            if (movieExt(ext)) return "movies";
            if (isOneOf(ext, {".wav", ".mp3", ".ogg"})) return "sounds";
            if (isOneOf(ext, {".dff", ".ifp"})) return ext;
            return std::string();
        }
        // what a file is, for the secondary chips and the "applied" lines
        std::string kindOf(const Disc::FileReport &f)
        {
            if (f.status == FS::Script)
                return "scripts";
            if (f.ext == ".dff" || f.ext == ".txd" || f.ext == ".col")
                return "models";
            if (f.ext == ".wav" || f.ext == ".mp3" || f.ext == ".ogg" || f.ext == ".sf")
                return "sounds";
            if (f.ext == ".fxt" || f.ext == ".gxt")
                return "text";
            if (f.ext == ".ide" || f.ext == ".ipl" || f.ext == ".zon")
                return "map";
            if (f.ext == ".ifp")
                return "animations";
            return "data";
        }
        const char *appliedText(const std::string &kind)
        {
            if (kind == "models") return "models, textures and collision applied";
            if (kind == "sounds") return "sound files applied";
            if (kind == "scripts") return "script files will run (CLEO / Lua)";
            if (kind == "text") return "text tables applied";
            if (kind == "map") return "map files applied (ids rewritten by model name where needed)";
            if (kind == "animations") return "animation files applied";
            return "data files applied";
        }

        struct Bucket
        {
            WhyGroup group = WhyGroup::Note;
            bool harmless = false;
            int count = 0;
            std::string text;
            std::vector<std::string> examples;
            int order = 0;
        };
        // one line per (group, text); examples are the first 3 distinct file names in report order
        struct Collector
        {
            std::map<std::string, Bucket> m;
            int next = 0;
            void add(WhyGroup g, bool harmless, const std::string &text, const std::string &file)
            {
                Bucket &b = m[std::to_string(static_cast<int>(g)) + "|" + text];
                if (b.count == 0)
                    b.group = g, b.harmless = harmless, b.text = text, b.order = next++;
                ++b.count;
                if (!file.empty() && b.examples.size() < 3 && std::find(b.examples.begin(), b.examples.end(), file) == b.examples.end())
                    b.examples.push_back(file);
            }
        };

        // the loader's sentences are long; the first clause is what the player needs
        std::string firstClause(const std::string &d)
        {
            std::string s = d;
            for (const char *sep : {"; the disc", "; not loaded", ". "})
            {
                const size_t p = s.find(sep);
                if (p != std::string::npos && p > 12)
                    s = s.substr(0, p);
            }
            if (s.size() > 200)
                s = s.substr(0, 197) + "...";
            return s;
        }
    }

    const char *groupTitle(WhyGroup g)
    {
        switch (g)
        {
        case WhyGroup::Applied: return "Applied";
        case WhyGroup::LeftOut: return "Left out because";
        case WhyGroup::NotSupported: return "Not supported because";
        case WhyGroup::NeedsOk: return "Needs your OK";
        case WhyGroup::Note: return "Good to know";
        }
        return "";
    }
    void setStatus(Verdict &v, const core::modstatus::Status &st)
    {
        v.status = st;
        v.kind = st.chip;
        v.chip = core::modstatus::chipText(st.chip);
        v.headline = core::modstatus::reasonText(st.why);
        const std::string values[2] = {std::to_string(st.n), st.name};
        for (int i = 0; i < 2; ++i)
        {
            const std::string mark = "{" + std::to_string(i) + "}";
            if (const size_t at = v.headline.find(mark); at != std::string::npos)
                v.headline.replace(at, mark.size(), values[i]);
        }
    }
    std::string whyExamples(const Why &w)
    {
        if (w.count <= 0)
            return std::string();
        std::string s = std::to_string(w.count) + (w.count == 1 ? " file" : " files");
        for (size_t i = 0; i < w.examples.size(); ++i)
            s += (i ? ", " : ", e.g. ") + w.examples[i];
        if (w.count > static_cast<int>(w.examples.size()) && !w.examples.empty())
            s += " ...";
        return s;
    }

    Verdict judgeMod(const Disc::ModReport &m, const Extras &ex)
    {
        using core::modstatus::Chip;
        Verdict v;
        v.total = static_cast<int>(m.entries.size());
        if (!m.enabled)
        {
            setStatus(v, {Chip::Off, "off", 0, ""});
            if (!m.reason.empty())
                v.headline = "This mod is switched off (" + m.reason + ").";
            return v;
        }
        Collector col;
        std::map<std::string, std::pair<int, std::vector<std::string>>> appliedBy; // kind -> count, examples
        core::modstatus::Guess names;                                                    // what the file names alone say
        std::map<std::string, int> winners;                                        // mods that replace files of this one
        int missed = 0, spare = 0, pictures = 0, overridden = 0, cleo = 0, lua = 0, others = 0; // others: files in use that are no script and no text
        std::set<std::string> onRequest; // .csi scripts: the player starts them
        std::string firstMissed, firstSpare, plugin, archive, firstScript, firstLua;
        bool remapped = false, newModels = false, storyScript = false, mainRefused = false;
        std::map<std::string, std::pair<int, std::string>> refusedKinds; // wholeKind() -> files left out, the first of them
        std::set<std::string> usedKinds;                                  // wholeKind() of the files in use, or replaced by another mod's
        std::string firstScriptLeft; // the first of `lacking` that never started
        std::set<std::string> lacking; // scripts that hold a command this version does not have; what they really did counts once they ran
        std::vector<std::string> innerArchives; // judged after the loop: it matters whether anything else applies

        auto keep = [](std::string &first, const std::string &leaf) {
            if (first.empty())
                first = leaf;
        };
        // a file of the mod the game does not use, filed by what a player would notice
        auto leftOut = [&](const Disc::FileReport &f, const std::string &leaf, WhyGroup g, const std::string &text) {
            if (const std::string kind = wholeKind(f.ext); !kind.empty())
                if (auto &k = refusedKinds[kind]; !k.first++)
                    k.second = leaf;
            if (movieExt(f.ext)) // the disc's movies are played
            {
                ++missed, keep(firstMissed, leaf);
                return col.add(WhyGroup::NotSupported, false, "movies: the game plays the disc's own", leaf);
            }
            if (!gameFile(f.ext))
                return col.add(WhyGroup::Note, true, "readmes, settings and other files that are not the game's: a script reads its own", leaf);
            if (pictureExt(f.ext))
            {
                ++pictures;
                return col.add(WhyGroup::Note, true, "pictures no texture of the game has the name of", leaf);
            }
            if (missable(f.ext))
                ++missed, keep(firstMissed, leaf);
            else
                ++spare, keep(firstSpare, leaf);
            col.add(g, false, text, leaf);
        };

        for (const Disc::FileReport &f : m.entries)
        {
            const std::string leaf = leafName(f.rel), low = sa_util::lower(leaf);
            if (f.status != FS::Disabled)
                names.add(low);
            switch (f.status)
            {
            case FS::Loaded:
                if (low == "gtadat.txt" || low == "loader.txt") // names the data files to load; not a change of its own
                {
                    col.add(WhyGroup::Note, true, "the mod's list of data files", leaf);
                    continue;
                }
                if (pictureExt(f.ext) && ex.spareImages.count(sa_util::lower(f.rel)))
                {
                    leftOut(f, leaf, WhyGroup::Note, "");
                    continue;
                }
                break;
            case FS::Merged:
                if (contains(f.detail, "): 0 lines changed, 0 added")) // nothing of it is in use
                {
                    if (contains(f.detail, "misfit"))
                    {
                        ++spare, keep(firstSpare, leaf); // like a data file nothing here uses: often the PC's stock file with one PC-only line
                        col.add(WhyGroup::LeftOut, false, "none of its changes fit the PS2 format", leaf);
                    }
                    else
                        col.add(WhyGroup::Note, true, "the same as the disc's file: it changes nothing", leaf);
                    continue;
                }
                break;
            case FS::Script:
                break;
            case FS::PcFormat:
                if (!contains(f.detail, "loaded by"))
                {
                    leftOut(f, leaf, WhyGroup::LeftOut, std::string("PC-format ") + (f.ext == ".txd" ? "textures" : "models") + " the model drawer did not take, so the disc's file stays");
                    continue;
                }
                break;
            case FS::Disabled: continue;
            case FS::Duplicate:
                col.add(WhyGroup::Note, true, "same file twice in this mod, the last one is used (not a conflict)", leaf);
                continue;
            case FS::Overridden: // load order, not a fault: never lowers the chip
                col.add(WhyGroup::Note, true, "another mod with a higher priority replaces it" + (f.by.empty() ? std::string() : " (" + f.by + ")"), leaf);
                usedKinds.insert(wholeKind(f.ext));
                ++overridden;
                ++winners[f.by];
                continue;
            case FS::Planned:
                leftOut(f, leaf, WhyGroup::LeftOut, firstClause(f.detail.empty() ? std::string("a kind of mod the game cannot use yet") : f.detail));
                continue;
            case FS::Unsupported:
                if (pcPlugin(f))
                {
                    if (f.ext == ".asi" || f.ext == ".dll" || f.ext == ".exe" || f.ext == ".cleo")
                    {
                        keep(plugin, leaf);
                        col.add(WhyGroup::NotSupported, true, "PC plug-ins (.asi / .dll / .exe) are native PC code (Windows): they cannot run on this PS2 version", leaf);
                    }
                    else
                        col.add(WhyGroup::Note, true, "CLEO script data files: not installed by the loader, a CLEO script reads them itself if it runs", leaf);
                    continue;
                }
                if (f.ext == ".zip" || f.ext == ".7z" || f.ext == ".rar") // the loader never unpacks one inside a mod
                {
                    innerArchives.push_back(leaf);
                    continue;
                }
                // an .img whose entries are used one by one (sa_mods.cpp): the archive file's own row is not something left out
                if (startsWith(f.detail, "IMG archive of ") && !contains(f.detail, ": 0 used"))
                {
                    col.add(WhyGroup::Note, true, "an archive whose files are used one by one, as if they lay in the mod's folder", leaf);
                    continue;
                }
                if (f.ext == ".img")
                {
                    ++missed;
                    keep(archive, leaf);
                    col.add(WhyGroup::NotSupported, false, firstClause(f.detail.empty() ? std::string("an archive the game cannot read") : f.detail), leaf);
                    continue;
                }
                leftOut(f, leaf, WhyGroup::NotSupported, firstClause(f.detail.empty() ? std::string("a format the game cannot read") : f.detail));
                continue;
            case FS::Unmatched:
                if (f.ext == ".ggm" || f.ext == ".tmm") // the same files again, packed for a PC installer tool
                {
                    col.add(WhyGroup::Note, true, "packages for PC mod installers: not needed, the files themselves are used", leaf);
                    continue;
                }
                leftOut(f, leaf, WhyGroup::LeftOut, firstClause(f.detail.empty() ? std::string("it matches no file of this game") : f.detail));
                continue;
            case FS::Skipped:
                if (startsWith(f.detail, "binary IPL with PC model ids"))
                {
                    col.add(WhyGroup::LeftOut, true, "binary IPL streams use PC ids without names, so they can't be remapped. The disc's streams stay", leaf);
                    continue;
                }
                if (startsWith(f.detail, "named in an ignore list") || startsWith(f.detail, "not listed in the mod's gtadat"))
                {
                    col.add(WhyGroup::Note, true, startsWith(f.detail, "named") ? "named in an ignore list (the mod's or Mod Loader's)" : "not in the mod's own file list; the PC game would not load it either", leaf);
                    continue;
                }
                mainRefused = mainRefused || low == "main.scm";
                leftOut(f, leaf, WhyGroup::LeftOut, firstClause(f.detail.empty() ? std::string("the loader refused it") : f.detail));
                continue;
            }
            // in use (Loaded / Merged / a PC model drawn by the host), or a script: whether it runs is judged below
            const std::string k = kindOf(f);
            auto &slot = appliedBy[k];
            ++slot.first;
            if (slot.second.size() < 3)
                slot.second.push_back(leaf);
            if (f.status == FS::Script)
            {
                if (startsWith(f.detail, "CLEO script: started on request"))
                    onRequest.insert(leaf);
                else if (startsWith(f.detail, "CLEO script"))
                {
                    ++cleo, keep(firstScript, leaf);
                    if (contains(f.detail, "Needs commands this version does not have"))
                        lacking.insert(leaf);
                }
                else
                    ++lua, keep(firstLua, leaf);
                continue;
            }
            usedKinds.insert(wholeKind(f.ext));
            ++v.applied;
            others += k != "text";
            if (contains(f.detail, "new model entry in MODELS/MODADD.IMG"))
                newModels = true;
            if (k == "map" && f.status == FS::Merged)
                remapped = true;
            if (sa_util::endsWith(sa_util::lower(f.target), "main.scm"))
                storyScript = true;
            if (contains(f.detail, "misfit"))
            {
                col.add(WhyGroup::LeftOut, false, "some lines have the wrong column count for the PS2 format and were not applied", leaf);
                ++missed, keep(firstMissed, leaf);
            }
        }
        const auto line = [&v](WhyGroup g, int count, const std::string &text, std::vector<std::string> examples, bool harmless) {
            Why w;
            w.group = g, w.count = count, w.text = text, w.examples = std::move(examples), w.harmless = harmless;
            v.why.push_back(std::move(w));
        };

        // the scripts: what the game saw them do. Several threads of one file count once, by the worst of them
        std::map<std::string, ScriptFact> byFile;
        for (const ScriptFact &f : ex.scripts)
            if (const auto it = byFile.find(f.file); it == byFile.end() || it->second.state < f.state)
                byFile[f.file] = f;
        int cannot = 0, stopped = 0, waitsForAccess = 0, running = lua > 0 && ex.lua == Extras::LuaRuns ? lua : 0;
        std::string badScript;
        for (const auto &[file, f] : byFile)
        {
            onRequest.erase(file);
            lacking.erase(file);
            if (f.state == ScriptFact::Runs)
            {
                ++running;
                continue;
            }
            if (badScript.empty())
                badScript = file;
            if (f.state == ScriptFact::NeedsAccess && !m.scriptAccess)
            {
                if (!waitsForAccess++)
                    badScript = file;
            }
            else if (f.state == ScriptFact::Cannot)
                ++cannot;
            else
                ++stopped;
            line(f.state == ScriptFact::NeedsAccess && !m.scriptAccess ? WhyGroup::NeedsOk : WhyGroup::NotSupported, 1,
                 f.state == ScriptFact::NeedsAccess && !m.scriptAccess
                     ? std::string("it stopped because you took this mod's script access away. Allow script access gives it back")
                     : "the script stopped: " + f.why,
                 {file}, false);
        }
        if (lua > 0 && ex.lua == Extras::LuaStopped)
        {
            ++stopped;
            if (badScript.empty())
                badScript = firstLua;
            line(WhyGroup::NotSupported, 1, "the script stopped: " + ex.luaWhy, {firstLua}, false);
        }
        const int bad = cannot + stopped + waitsForAccess;
        const bool cleoWaits = cleo > 0 && byFile.empty(), luaWaits = lua > 0 && ex.lua == Extras::LuaWaiting;
        v.applied += cleoWaits ? cleo : running;

        // scripts another script starts (a streamed scene) and that did not start yet: part of the mod, nothing against it unless they need
        // a command this version does not have
        const int asleep = cleoWaits ? 0 : std::max(0, cleo - static_cast<int>(byFile.size()) - static_cast<int>(lacking.size()));
        if (!cleoWaits)
            for (const std::string &file : lacking)
            {
                ++missed, keep(firstMissed, file), keep(firstScriptLeft, file);
                line(WhyGroup::NotSupported, 1, "a script with commands this version does not have: it stops when it gets there", {file}, false);
            }

        // an archive left inside a mod that works is nearly always screenshots or extras; alone, it is the mod itself
        for (const std::string &leaf : innerArchives)
            if (v.applied > 0)
                col.add(WhyGroup::Note, true, "an archive inside the mod is not unpacked (usually pictures or optional extras)", leaf);
            else
                col.add(WhyGroup::NotSupported, false, "an archive inside the mod, not unpacked: unpack it and install its content", leaf);

        // applied lines (fixed kind order) and the secondary chips
        for (const char *k : {"models", "sounds", "scripts", "map", "animations", "text", "data"})
            if (auto it = appliedBy.find(k); it != appliedBy.end())
            {
                const bool scripts = std::string(k) == "scripts";
                v.kinds.push_back(k);
                if (!scripts || cleoWaits || luaWaits || running > 0 || !onRequest.empty())
                    line(WhyGroup::Applied, scripts && running > 0 ? running : it->second.first,
                         scripts && running > 0 ? "script files run (CLEO / Lua)" : appliedText(k), it->second.second, false);
            }

        for (const std::string &need : m.missing)
            line(WhyGroup::NeedsOk, 0, "needs the mod \"" + need + "\" (not installed, or switched off)", {}, false);
        for (const std::string &n : ex.notes)
        {
            if (contains(n, "ids rewritten by model name"))
                remapped = true;
            else if (contains(n, ": not added"))
            {
                line(WhyGroup::LeftOut, 0, n, {}, false);
                ++missed, keep(firstMissed, n.substr(0, n.find(": not added")));
            }
        }

        // information that never lowers the verdict
        if (remapped)
            line(WhyGroup::Note, 0, "PC map files: model ids are remapped to the PS2 ids by model name", {}, true);
        if (newModels)
            line(WhyGroup::Note, 0, "adds new models (new ids). They go into the archive directory the game reads at start: restart needed", {}, true);
        if (storyScript)
            line(WhyGroup::Note, 0, "replaces main.scm (a total conversion). Old saves may not fit", {}, true);

        // the collected lines, in report order
        std::vector<Bucket> rest;
        for (auto &kv : col.m)
            rest.push_back(kv.second);
        std::sort(rest.begin(), rest.end(), [](const Bucket &a, const Bucket &b) { return a.order < b.order; });
        for (const Bucket &b : rest)
            line(b.group, b.count, b.text, b.examples, b.harmless);
        // the page's order: Applied, Needs your OK, Left out, Not supported, Good to know
        std::stable_sort(v.why.begin(), v.why.end(), [](const Why &a, const Why &b) {
            auto rank = [](WhyGroup g) { return g == WhyGroup::Applied ? 0 : g == WhyGroup::NeedsOk ? 1 : g == WhyGroup::LeftOut ? 2 : g == WhyGroup::NotSupported ? 3 : 4; };
            return rank(a.group) < rank(b.group);
        });

        // ---- the verdict ----
        v.leftOut = missed + spare + bad;
        const auto say = [&v](Chip c, const char *why, int n = 0, const std::string &name = std::string()) {
            setStatus(v, {c, why, n, name});
            return v;
        };
        if (waitsForAccess)
            return say(Chip::NeedsAccess, "needs_access", waitsForAccess, badScript);
        if (cleoWaits || luaWaits)
            return say(Chip::NotTried, "scripts_wait");
        if (bad > 0 && running == 0 && others == 0 && onRequest.empty())
            return cannot == bad ? say(Chip::NotSupported, "scripts_cannot", cannot, badScript) : say(Chip::Partly, "script_late", stopped, badScript);
        if (bad > 0)
            return say(Chip::Partly, "scripts_some", bad, badScript);
        if (v.applied == 0)
        {
            if (!onRequest.empty())
                return say(Chip::NotTried, "on_request");
            if (overridden > 0)
            {
                const auto most = std::max_element(winners.begin(), winners.end(), [](const auto &a, const auto &b) { return a.second < b.second; });
                return say(Chip::Replaced, "all_replaced", overridden, most->first);
            }
            if (ex.settings > 0 && plugin.empty() && missed + spare == 0 && innerArchives.empty())
                return say(Chip::Works, "settings_only", ex.settings); // examples/mods/settings-for-ini: no game files by design
            if (pictures > 0 && missed + spare == 0 && plugin.empty() && innerArchives.empty())
                return say(Chip::NoFiles, "no_files");
            const core::modstatus::Status byName = names.status();
            if (byName.chip != Chip::NotTried)
            {
                setStatus(v, byName);
                return v;
            }
            return archive.empty() ? say(Chip::NotSupported, "no_match") : say(Chip::NotSupported, "unknown_format", 1, archive);
        }
        if (!archive.empty())
            return say(Chip::Partly, "archive_left", 1, archive);
        if (!m.missing.empty())
            return say(Chip::Partly, "needs_mod", static_cast<int>(m.missing.size()), m.missing.front());
        if (!firstScriptLeft.empty())
            return say(Chip::Partly, "files_left", missed + spare, firstScriptLeft);
        for (const auto &[kind, left] : refusedKinds)
            if (!usedKinds.count(kind)) // all its movies, all its sounds ...
                return say(Chip::Partly, "files_left", missed + spare, left.second);
        if (mainRefused || missed * 20 > v.applied + asleep + overridden + missed || spare >= v.applied + asleep)
            return say(Chip::Partly, "files_left", missed + spare, mainRefused ? "main.scm" : missed ? firstMissed : firstSpare);
        if (!plugin.empty())
            return say(Chip::Works, "plugin_left", 1, plugin);
        if (overridden > 0)
        {
            const auto most = std::max_element(winners.begin(), winners.end(), [](const auto &a, const auto &b) { return a.second < b.second; });
            return say(Chip::Works, "some_replaced", overridden, most->first);
        }
        if (missed + spare > 0)
            return say(Chip::Works, "few_left", missed + spare, missed ? firstMissed : firstSpare);
        return say(Chip::Works, "all_used");
    }
}
