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
                   (f.ext == ".asi" || f.ext == ".dll" || f.ext == ".exe" || f.ext == ".cleo" || startsWith(sa_util::lower(f.rel), "cleo/") || contains(f.detail, "CLEO folder"));
        }
        bool docOrPicture(const std::string &ext)
        {
            static const std::set<std::string> k = {".txt", ".md", ".nfo", ".rtf", ".doc", ".docx", ".pdf", ".url", ".html", ".htm", ".ini", ".json",
                                                    ".jpg", ".jpeg", ".png", ".gif", ".bmp", ".ico", ".lnk", ".db"};
            return k.count(ext) != 0;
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
    const char *verdictName(VerdictKind k)
    {
        switch (k)
        {
        case VerdictKind::Works: return "WORKS";
        case VerdictKind::Partly: return "PARTLY";
        case VerdictKind::NotSupported: return "NOT SUPPORTED";
        case VerdictKind::NeedsPermission: return "NEEDS PERMISSION";
        case VerdictKind::Check: return "CHECK";
        case VerdictKind::Off: return "OFF";
        }
        return "";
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
        Verdict v;
        v.total = static_cast<int>(m.entries.size());
        Collector col;
        std::map<std::string, std::pair<int, std::vector<std::string>>> appliedBy; // kind -> count, examples
        int pcOnly = 0, unsupportedHard = 0, unmatched = 0, overridden = 0, harmlessNotes = 0, cleoCount = 0;
        bool remapped = false, newModels = false, storyScript = false;
        std::vector<std::string> innerArchives; // judged after the loop: it matters whether anything else applies
        std::vector<std::string> cleoNames;

        for (const Disc::FileReport &f : m.entries)
        {
            const std::string leaf = leafName(f.rel);
            switch (f.status)
            {
            case FS::Loaded:
            case FS::Merged:
            case FS::Script:
                break;
            case FS::PcFormat:
                if (!contains(f.detail, "loaded by"))
                {
                    col.add(WhyGroup::LeftOut, false, std::string("PC-format ") + (f.ext == ".txd" ? "textures" : "models") + " the model drawer did not take, so the disc's file stays", leaf);
                    ++v.leftOut;
                    continue;
                }
                break;
            case FS::Disabled: continue;
            case FS::Duplicate:
                col.add(WhyGroup::Note, true, "same file twice in this mod, the last one is used (not a conflict)", leaf);
                ++harmlessNotes;
                continue;
            case FS::Overridden:
                col.add(WhyGroup::LeftOut, false, "another mod with a higher priority replaces it" + (f.by.empty() ? std::string() : " (" + f.by + ")"), leaf);
                ++overridden, ++v.leftOut;
                continue;
            case FS::Planned:
                col.add(WhyGroup::LeftOut, false, firstClause(f.detail.empty() ? std::string("a kind of mod the game cannot use yet") : f.detail), leaf);
                ++v.leftOut;
                continue;
            case FS::Unsupported:
                if (pcPlugin(f))
                {
                    ++pcOnly;
                    if (f.ext == ".asi" || f.ext == ".dll" || f.ext == ".exe" || f.ext == ".cleo")
                        col.add(WhyGroup::NotSupported, true, "PC plug-ins (.asi / .dll / .exe) are native PC code (Windows): they cannot run on this PS2 version", leaf);
                    else
                        col.add(WhyGroup::Note, true, "CLEO script data files: not installed by the loader, a CLEO script reads them itself if it runs", leaf);
                    continue;
                }
                if (f.ext == ".zip" || f.ext == ".7z" || f.ext == ".rar") // the loader never unpacks one inside a mod
                {
                    innerArchives.push_back(leaf);
                    continue;
                }
                ++unsupportedHard, ++v.leftOut;
                col.add(WhyGroup::NotSupported, false, firstClause(f.detail.empty() ? std::string("a format the game cannot read") : f.detail), leaf);
                continue;
            case FS::Unmatched:
                if (f.ext == ".ggm" || f.ext == ".tmm") // the same files again, packed for a PC installer tool
                {
                    col.add(WhyGroup::Note, true, "packages for PC mod installers: not needed, the files themselves are used", leaf);
                    ++harmlessNotes;
                    continue;
                }
                if (docOrPicture(f.ext))
                {
                    col.add(WhyGroup::Note, true, "readme, pictures and info files: not game files", leaf);
                    ++harmlessNotes;
                    continue;
                }
                ++unmatched, ++v.leftOut;
                col.add(WhyGroup::LeftOut, false, firstClause(f.detail.empty() ? std::string("it matches no file of this game") : f.detail), leaf);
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
                    ++harmlessNotes;
                    continue;
                }
                col.add(WhyGroup::LeftOut, false, firstClause(f.detail.empty() ? std::string("the loader refused it") : f.detail), leaf);
                ++v.leftOut;
                continue;
            }
            // applied (Loaded / Merged / Script / a PC model drawn by the host)
            ++v.applied;
            const std::string k = kindOf(f);
            auto &slot = appliedBy[k];
            ++slot.first;
            if (slot.second.size() < 3)
                slot.second.push_back(leaf);
            if (f.status == FS::Script && startsWith(f.detail, "CLEO script"))
            {
                ++cleoCount;
                if (cleoNames.size() < 3)
                    cleoNames.push_back(leaf);
            }
            if (contains(f.detail, "new model entry in MODELS/MODADD.IMG"))
                newModels = true;
            if (k == "map" && f.status == FS::Merged)
                remapped = true;
            const std::string tl = sa_util::lower(f.target);
            if (tl.size() >= 8 && tl.compare(tl.size() - 8, 8, "main.scm") == 0)
                storyScript = true;
            if (contains(f.detail, "misfit"))
            {
                col.add(WhyGroup::LeftOut, false, "some lines have the wrong column count for the PS2 format and were not applied", leaf);
                ++v.leftOut;
            }
        }

        // an archive left inside a mod that works is nearly always screenshots or extras; alone, it is the mod itself
        for (const std::string &leaf : innerArchives)
        {
            if (v.applied > 0)
            {
                col.add(WhyGroup::Note, true, "an archive inside the mod is not unpacked (usually pictures or optional extras)", leaf);
                ++harmlessNotes;
                continue;
            }
            ++unsupportedHard, ++v.leftOut;
            col.add(WhyGroup::NotSupported, false, "an archive inside the mod, not unpacked: unpack it and install its content", leaf);
        }

        // applied lines (fixed kind order) and the secondary chips
        for (const char *k : {"models", "sounds", "scripts", "map", "animations", "text", "data"})
            if (auto it = appliedBy.find(k); it != appliedBy.end())
            {
                Why w;
                w.group = WhyGroup::Applied, w.count = it->second.first, w.text = appliedText(k), w.examples = it->second.second;
                v.why.push_back(w);
                v.kinds.push_back(k);
            }

        // needs your OK: scripts held until script access is allowed; mods this one needs
        bool permissionPending = false;
        for (const std::string &want : m.wants)
            if (std::find(m.allowed.begin(), m.allowed.end(), want) == m.allowed.end() && std::find(m.allowed.begin(), m.allowed.end(), "cleo_any") == m.allowed.end())
            {
                permissionPending = true;
                Why w;
                w.group = WhyGroup::NeedsOk, w.count = cleoCount, w.examples = cleoNames;
                w.text = "its CLEO scripts write the game's script variables (big script packs do). They stay stopped until you allow script access: press A on the mod, or set permissions=cleo_globals in mod.ini";
                v.why.push_back(w);
                break;
            }
        for (const std::string &need : m.missing)
        {
            Why w;
            w.group = WhyGroup::NeedsOk;
            w.text = "needs the mod \"" + need + "\" (not installed, or switched off)";
            v.why.push_back(w);
            ++v.leftOut;
        }

        // what only the running game knows
        if (!ex.cleoStopped.empty())
        {
            Why w;
            w.group = WhyGroup::NotSupported, w.count = static_cast<int>(ex.cleoStopped.size());
            w.text = "these CLEO scripts were stopped: they poke PC memory addresses the PS2 game does not have";
            for (size_t i = 0; i < ex.cleoStopped.size() && i < 3; ++i)
                w.examples.push_back(ex.cleoStopped[i].substr(0, ex.cleoStopped[i].find(':')));
            v.why.push_back(w);
            v.leftOut += w.count;
        }
        for (const std::string &n : ex.notes)
        {
            if (contains(n, "ids rewritten by model name"))
                remapped = true;
            else if (contains(n, ": not added"))
            {
                Why w;
                w.group = WhyGroup::LeftOut, w.text = n;
                v.why.push_back(w);
                ++v.leftOut;
            }
        }

        // information that never lowers the verdict
        auto note = [&](const char *text) {
            Why w;
            w.group = WhyGroup::Note, w.harmless = true, w.text = text;
            v.why.push_back(w);
        };
        if (remapped)
            note("PC map files: model ids are remapped to the PS2 ids by model name");
        if (newModels)
            note("adds new models (new ids). They go into the archive directory the game reads at start: restart needed");
        if (storyScript)
            note(permissionPending ? "replaces main.scm (a total conversion). Its scripts need your OK first (see above). Old saves may not fit"
                                   : "replaces main.scm (a total conversion). Old saves may not fit");

        // the collected lines, in report order
        std::vector<Bucket> rest;
        for (auto &kv : col.m)
            rest.push_back(kv.second);
        std::sort(rest.begin(), rest.end(), [](const Bucket &a, const Bucket &b) { return a.order < b.order; });
        for (const Bucket &b : rest)
        {
            Why w;
            w.group = b.group, w.harmless = b.harmless, w.count = b.count, w.text = b.text, w.examples = b.examples;
            v.why.push_back(w);
        }
        // the page's order: Applied, Needs your OK, Left out, Not supported, Good to know
        std::stable_sort(v.why.begin(), v.why.end(), [](const Why &a, const Why &b) {
            auto rank = [](WhyGroup g) { return g == WhyGroup::Applied ? 0 : g == WhyGroup::NeedsOk ? 1 : g == WhyGroup::LeftOut ? 2 : g == WhyGroup::NotSupported ? 3 : 4; };
            return rank(a.group) < rank(b.group);
        });

        // ---- the verdict ----
        if (!m.enabled)
        {
            v.kind = VerdictKind::Off;
            v.chip = "OFF";
            v.headline = m.reason.empty() ? "This mod is switched off." : "This mod is switched off (" + m.reason + ").";
            v.kinds.clear();
            return v;
        }
        if (v.applied == 0)
        {
            if (overridden > 0 && unsupportedHard == 0 && unmatched == 0 && v.leftOut == overridden)
            {
                v.kind = VerdictKind::Check;
                v.chip = "CHECK";
                v.headline = "Another mod with higher priority replaces every file of this one. Move it later in the load order.";
                return v;
            }
            if (ex.settings > 0 && unsupportedHard == 0 && unmatched == 0 && pcOnly == 0 && overridden == 0)
            {
                // [sa] a settings page for another mod's own ini (examples/mods/settings-for-ini): it has no game files by design
                v.kind = VerdictKind::Works;
                v.chip = "SETTINGS ONLY";
                v.headline = "No game files: this mod is a settings page (" + std::to_string(ex.settings) + (ex.settings == 1 ? " setting" : " settings") + ").";
                return v;
            }
            v.kind = VerdictKind::NotSupported;
            v.chip = "NOT SUPPORTED";
            if (pcOnly > 0 && unsupportedHard == 0 && unmatched == 0)
                v.headline = "Only PC plug-ins (.asi / .dll) in here. They never run on this game.";
            else if (unmatched > 0 && unsupportedHard == 0)
            {
                v.headline = "No file matches this game. Probably made for another game, or it uses PC-only ids.";
                Why w;
                w.group = WhyGroup::NotSupported, w.text = "no file or model in the mod matches this game (another game, or PC-only ids)";
                v.why.push_back(w);
            }
            else if (v.total == harmlessNotes)
                v.headline = "No game files in this mod's folder: only readme or pictures, or an archive that would not open.";
            else
                v.headline = "Nothing in this mod can be applied. Reasons below.";
            return v;
        }
        const int partial = v.leftOut;
        if (permissionPending)
        {
            v.kind = VerdictKind::NeedsPermission;
            v.chip = "NEEDS PERMISSION";
            v.headline = "Press A to allow script access so its " + std::to_string(cleoCount) + " CLEO script(s) run. " + std::to_string(v.applied) + " files are already applied" +
                         (partial ? ", " + std::to_string(partial) + " left out." : ".");
        }
        else if (partial > 0)
        {
            v.kind = VerdictKind::Partly;
            v.chip = "PARTLY: " + std::to_string(partial) + " LEFT OUT";
            v.headline = std::to_string(v.applied) + (v.applied == 1 ? " file applies, " : " files apply, ") + std::to_string(partial) +
                         (partial == 1 ? " is left out or does not run (see why below)." : " are left out or do not run (see why below).");
        }
        else if (remapped || newModels || storyScript)
        {
            v.kind = VerdictKind::Check;
            v.chip = "CHECK";
            v.headline = std::to_string(v.applied) + " files apply. " + (storyScript ? "It replaces the story script" : newModels ? "It adds new models" : "Its map ids were remapped") +
                         ": check it in game.";
        }
        else
        {
            v.kind = VerdictKind::Works;
            v.chip = "WORKS";
            v.headline = "All " + std::to_string(v.applied) + " recognised files are applied" + (pcOnly ? ". Its PC-only / CLEO data files are not installed." : ".");
        }
        return v;
    }
}
