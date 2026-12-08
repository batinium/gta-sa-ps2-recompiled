// [sa] What the two mod lists share: the in-game Mod Bay card page (sa_modmgr_ui.cpp) and the unified menu's Mods tab
// (sa_menu_tabs.cpp). Per mod row: the shared category line, a one-line description, status marks (CONFLICT n, WINS n, RESTART,
// NEEDS x) and a state colour for the row's left edge; plus the category chips (All, then the categories some mod belongs to,
// with counts) and the filter. Plain C++ (no Dear ImGui): colours are tones, each screen maps them to its own palette.
// SA_MODMGR_NEWUI=0 brings back the earlier look of both screens.
#pragma once

#include "game/sa_modmgr_catalog.h"

#include <map>
#include <string>
#include <vector>

namespace gtasa::modmgr::view
{
    bool newUi(); // false: SA_MODMGR_NEWUI=0

    enum class Tone { Dim, Teal, Green, Amber, Red, Blue, Purple };
    Tone badgeTone(Badge b);

    // Per mod: files it wins / loses against other mods (merged lines are shared, nobody loses) and the first mod it loses to.
    struct RowStat
    {
        int wins = 0, loses = 0;
        std::string rival;
    };
    using RowStats = std::map<std::string, RowStat>; // by folder
    RowStats rowStats(const std::vector<mods::ModDisc::Conflict> &conflicts);

    // Mods switched this session whose data files apply at the next start (cleared when nothing is pending any more).
    void noteRestart(const std::string &folder);
    bool restartNoted(const std::string &folder);
    void clearRestartNotes();

    struct Mark
    {
        std::string text;
        Tone tone;
    };
    // `report`: the loader's report of the same mod (for a missing requirement), or null.
    std::vector<Mark> marks(const Card &c, const RowStats &stats, const mods::ModDisc::ModReport *report);
    // The row's left-edge colour: what the loader really did; amber when it loses files to another mod; faint when off.
    Tone stateTone(const Card &c, const RowStats &stats);

    std::string categoryLine(const Card &c);      // the ONE primary category: "Vehicles"
    std::string alsoLine(const Card &c);          // "also touches: Scripts / CLEO, Audio" ("" when the mod has one kind only)
    std::string oneLine(const std::string &text); // white space collapsed, at most 240 bytes
    // The grey line of a row: "Vehicles  -  Author   what it is" (the screen cuts it with "..." at the end).
    std::string subLine(const Card &c);

    // Category chips: All first, then the shared categories (launcher order) some mod belongs to, with their counts.
    struct Chip
    {
        int cat = -1; // -1 = All, else a meta::Category index
        std::string label;
        int count = 0;
    };
    std::vector<Chip> chips(const std::vector<Card> &cards);
    // A mod has ONE primary category (the dominant kind of its files, or mod.ini category=): the filter chips use it, so a mod that
    // touches many kinds is in one list. "Also match mods that only touch it" (touches(), off by default) lets a chip match the
    // other kinds too (the counts follow).
    bool touches();
    void setTouches(bool on);
    bool inCategory(const Card &c, int cat); // cat -1: every mod
    // The next / previous category that exists (wraps through All); `cur` is -1 or a category index.
    int stepCategory(const std::vector<Card> &cards, int cur, int dir);
}
