// [sa] Mod Bay verdict: ONE primary chip per mod (does it work, partly, not at all, does it need your OK, is it worth a look) and
// the reasons behind it in plain words, computed only from what the loader reported (sa_mods.h ModReport: every file's
// FileStatus and detail, the permissions a mod wants and has). No ImGui, no file access, no clock: the same report always gives
// the same verdict, so tools/modmgr_verdict_check.py can test it on canned reports.
//
//   WORKS             everything the loader recognised was applied
//   PARTLY            some files applied, some left out (the chip says how many)
//   SETTINGS ONLY     (a WORKS verdict) no game files, but the mod declares a settings page (an ini mod's options): it does its job
//   NOT SUPPORTED     nothing of the mod can apply here (PC plug-ins only, files for another game, formats we cannot read)
//   NEEDS PERMISSION  CLEO scripts are held until script access is allowed (A key / Allow)
//   CHECK             applied, but ids were remapped by model name, new models were added or the story script was replaced
//   OFF               the mod is switched off
// Files that are not a defect (PC plug-ins the game does not need, binary IPL streams of a map mod, a second copy inside one
// mod, readme / pictures) are listed as notes and never lower the verdict.
#pragma once

#include "game/sa_mods.h"

#include <string>
#include <vector>

namespace gtasa::modmgr
{
    enum class VerdictKind { Works, Partly, NotSupported, NeedsPermission, Check, Off };
    enum class WhyGroup { Applied, LeftOut, NotSupported, NeedsOk, Note };
    const char *groupTitle(WhyGroup g); // "Applied", "Left out because", "Not supported because", "Needs your OK", "Good to know"

    struct Why
    {
        WhyGroup group = WhyGroup::Note;
        int count = 0;                     // files this line is about (0 = not about files)
        std::string text;                  // the reason, one plain sentence
        std::vector<std::string> examples; // up to 3 file names
        bool harmless = false;             // listed, but does not lower the verdict
    };
    struct Verdict
    {
        VerdictKind kind = VerdictKind::Works;
        std::string chip;                // "WORKS", "PARTLY: 3 LEFT OUT", ...
        std::string headline;            // one sentence under the chip
        std::vector<std::string> kinds;  // secondary chips: "models", "sounds", "scripts", "map", "text", "animations", "data"
        std::vector<Why> why;            // ordered: Applied, Needs your OK, Left out, Not supported, Good to know
        int applied = 0, leftOut = 0, total = 0; // files: took effect / not applied (harmless ones excluded) / all in the folder
    };
    // What only the running game knows (the loader's report has no room for it); both optional.
    struct Extras
    {
        std::vector<std::string> notes;       // the scan's notes: "map mods: ids rewritten by model name ...", "vehicle X: not added"
        std::vector<std::string> cleoStopped; // "script.cs: reason" of CLEO scripts that stopped (PC memory / addresses)
        int settings = 0;                     // settings the mod's own page declares (settings.json, [settings], Lua): a mod that is only a page works
    };
    Verdict judgeMod(const mods::ModDisc::ModReport &mod, const Extras &extras = Extras());
    // "3 files, e.g. a.dff, b.dff, c.dff" for a Why line (the sentence itself is Why::text); "" when the line is not about files
    std::string whyExamples(const Why &w);
    const char *verdictName(VerdictKind k);
}
