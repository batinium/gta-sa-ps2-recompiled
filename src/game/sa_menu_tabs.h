// [sa] The unified menu's pages that are not the trainer's own: Mods (the Mod Bay's list, switches, install, reload, conflicts,
// load order) and CLEO (the script list: running / stopped, start / stop, reload), plus the entry registry (id, title, tab,
// help, widget) every page entry is described by. Rows are the trainer panel's own row type (trainer::world::Row) so they
// look and behave like every other page: the same focus, switches, touch rules and description panel.
// The card page (modmgr::setOpen) stays behind the Mods tab's "Mod Bay (card view)" row; both screens read the same detail model (sa_modmgr_detail.h).
#pragma once

#include "game/sa_trainer_world.h"

#include <functional>
#include <string>
#include <vector>

namespace gtasa::menu
{
    using Row = trainer::world::Row;

    // Mods tab pages
    // [sa] kModsSettings: the page of one mod's own settings (sa_modsettings.h), built from what the mod declares.
    // [sa] kModsProfiles..kModsSnapshots: the profiles (sets of mods that are on, with their load order), one profile's actions, the snapshots
    // taken before every switch (sa_modprofiles.h). kModsDetail..kModsMyKeys are one mod's own pages (what it does, the things of one kind, its conflicts, its keys); the page
    // argument above the low byte is the kind (detail::Kind) for kModsThings. The mod is the one picked on the first page.
    enum ModsPage { kModsHome = 0, kModsConflicts, kModsOrder, kModsKeys, kModsGameKeys, kModsDetail, kModsThings, kModsMyConflicts, kModsMyKeys, kModsProfiles, kModsProfile, kModsSnapshots, kModsSettings, kModsPageCount }; // [sa] Keys: sa_modkeys.h
    const char *modsTitle(int page);
    void modsRows(int page, std::vector<Row> &rows);
    // The Mods tab's category chips (the same ones as the Mod Bay card page): All, then the categories some mod belongs to. The chosen
    // one filters the mod rows of the first page.
    int modChipCount();
    std::string modChipLabel(int chip);
    int modChipIndex();
    void setModChip(int chip); // wraps
    // Tools tab (one page, sa_menu_tools.cpp): the port's tools with the keys they have, the tool-key choices, Keys, the keyboard map
    void toolsRows(std::vector<Row> &rows);
    void setToolsCloseHook(std::function<void()> closeMenu);
    // CLEO tab (one page)
    void cleoRows(std::vector<Row> &rows);

    // The menu asks the tabs to close it (an action opened another window).
    void setCloseHook(std::function<void()> closeMenu);
    // Registers the entries of every tab (ui/unified_nav.h registry). Once, from the trainer's start-up.
    void registerEntries();
    void registerSettings(); // the Menu layout settings (ui/menu_fit.h); with the other settings::add()s
    // Short state text for the control channel: "mods=3/5 cleo=2/4".
    std::string stateText();
}
