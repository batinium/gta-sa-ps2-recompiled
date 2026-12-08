// [sa] PC data files a mod may ship that the PS2 game reads in its own, slightly different format (docs/MODS.md "Data files").
//
// handling.cfg / *.ide / carcols.dat / carmods.dat / weapon.dat / gta.dat are merged by sa_mods_merge.cpp. The files here
// (timecyc.dat, ped.dat, pedgrp.dat, pedstats.dat, melee.dat, object.dat, surface*.dat, popcycle.dat, plants.dat, procobj.dat,
// shopping.dat, statdisp.dat, animgrp.dat, cargrp.dat and the compiled water / decision files) used to replace the disc's file
// whole, which breaks the game when the mod's copy is the PC game's. Each one is now one of
//   CONVERT  a PC line that has more columns is cut to the PS2 columns (timecyc.dat: the PC's Amb_bl / Amb_Obj_bl),
//   MERGE    by a key (a weather and hour, a ped type, a combo, a surface name ...) so a mod ships only what it changes, or
//   REFUSE   what the PS2 reader cannot take: the line / block / file is not applied and the report says why. The disc's value stays.
// A refusal counts as a `misfit` in the merge result, so the Mod Bay's Warnings tab and `mods report` show it.
//
// No dependency on the game or the disc: the disc's file comes in as bytes (Context::readDisc reaches other disc files, for
// the model-name checks of pedgrp.dat). tools/datafiles_check.py builds tests/datafiles/ against this file.
#pragma once

#include "game/sa_mods_merge.h"

#include <string>
#include <vector>

namespace gtasa::mods::datafiles
{
    // True for a disc path (normalized, "DATA/TIMECYC.DAT") this module merges / checks. SA_MODS_DATAFILES=0: never (old behaviour,
    // the last mod's file replaces the disc's whole).
    bool handles(const std::string &discPath);
    // The short name shown in the mods report ("timecyc", "ped groups" ...), "" when not handled.
    const char *label(const std::string &discPath);

    // base: the disc's file (or a mod's file that replaces it whole); mods in load order (later wins).
    // ctx.guards == false: the last mod's file as it is (like SA_MODS_GUARDS=0 everywhere).
    merge::Result run(const std::string &discPath, const std::vector<uint8_t> &base, const std::vector<merge::Source> &mods, const merge::Context &ctx);
}
