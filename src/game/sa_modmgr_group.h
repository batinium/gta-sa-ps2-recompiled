// [sa] Packs in the mod lists: mods that came from one install (`pack=` in mod.ini) are shown as ONE collapsible group row in F5 > Mods
// and on the Mod Bay card page: the pack name, how many parts, "N on, M off", one switch for all of them, the conflicts summed up, and the
// parts below it when it is open. Plain C++ on the cards (no Dear ImGui, no game): tests/modmgr_group, tools/modmgr_group_check.py.
// A pack with one mod is just that mod. The per-part switches stay; the filters work on the parts (a group shows when any part matches).
#pragma once

#include "game/sa_modmgr_catalog.h"
#include "game/sa_modmgr_view.h"

#include <functional>
#include <string>
#include <vector>

namespace gtasa::modmgr::group
{
    struct Pack
    {
        std::string key, name;    // key: trimmed, lower case (two spellings of one name are one pack); name: as the first part wrote it
        std::vector<int> parts;   // indexes into the cards, in card order
        int on = 0, off = 0;
        int category = 0;         // a meta::Category index: the most common primary category of the parts (a tie goes to the earlier one)
        std::vector<std::string> folders; // the parts' folders
    };
    // The packs of a card list: a pack name used by two or more mods.
    std::vector<Pack> packs(const std::vector<Card> &cards);
    // Which pack (index into `packs`) a card is a part of, -1 when none.
    int packOf(const std::vector<Pack> &packs, int card);

    // The conflicts of a pack: files two of its parts share (`inside`), files a part shares with a mod outside it (`outside`), and how many
    // parts lose a file to a mod outside (`losing`). Merged files are not conflicts.
    struct Conflicts
    {
        int inside = 0, outside = 0, losing = 0;
    };
    Conflicts conflictsOf(const Pack &p, const std::vector<mods::ModDisc::Conflict> &conflicts);
    // "3 on, 2 off" / "all 5 on" / "all 5 off"
    std::string onOffText(const Pack &p);
    // "CONFLICT 3" style marks for a group row (amber when parts lose to mods outside, teal otherwise), at most 2.
    std::vector<view::Mark> packMarks(const Pack &p, const Conflicts &c);
    // The group row's grey line: "5 parts  -  Vehicles  -  3 on, 2 off".
    std::string packSubLine(const Pack &p);
    // The long text: parts and what the group switch does, conflicts split inside / with other mods.
    std::string packHelp(const Pack &p, const Conflicts &c, int matching);
    // The switch of a group is on when every part is on; flipping it turns all parts on (when any is off) or all off.
    bool groupOn(const Pack &p);
    bool flipTarget(const Pack &p); // the state the group switch sets

    // ---- the list ----
    struct Entry
    {
        int card = -1;     // a mod (alone or a part of an open pack); -1 for a group row
        int pack = -1;     // the group (a group row, or the pack a part belongs to)
        int matching = 0;  // group row: parts that match the filters
        bool open = false; // group row: its parts follow
        bool header() const { return card < 0 && pack >= 0; }
    };
    // The visible list in card order: a pack's group row stands where its first matching part stands; its matching parts follow it when the
    // pack is open (`isPackOpen(key)`) or `expandAll` (a search in progress). `match`: the filters, on one card (null = every card).
    std::vector<Entry> groupLayout(const std::vector<Card> &cards, const std::vector<Pack> &packs, const std::function<bool(const Card &)> &match,
                              const std::function<bool(const std::string &key)> &isPackOpen, bool expandAll = false);

    // Which packs are open (shared by both lists, kept for the session).
    bool isPackOpen(const std::string &key);
    void setPackOpen(const std::string &key, bool open);
    void togglePackOpen(const std::string &key);
    void clearPackOpen();
}
