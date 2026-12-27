// [sa] Keyed merge of text data files for the mods folder (docs/MODS.md "Data files").
//
// Several mods that change the same text file (handling.cfg, vehicles.ide, carcols.dat, weapon.dat ...) are combined line by
// line instead of the last one replacing the whole file: every line gets a key (a vehicle's handling identifier, an IDE id,
// a carcols car name ...); for each key the value that differs from the disc's wins, and among mods that both change it the
// one later in the load order wins (reported as a conflict). Keys a mod adds are inserted next to the lines of their kind.
// Lines a mod leaves out are kept. A file of a kind that is not known here is not merged (the last mod's copy is used).
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace gtasa::mods::merge
{
    enum class Kind
    {
        None,     // not mergeable: whole-file replacement
        Handling, // handling.cfg: cars by identifier, % boats, ! bikes, $ planes, ^ animation groups
        Ide,      // *.ide: sections (objs, tobj, cars, peds, weap, hier, anim, txdp ...) keyed by id; other sections line union
        CarCols,  // carcols.dat: col by index, car / car4 by vehicle name
        CarMods,  // carmods.dat: link / mods / wheel by their first field
        Weapon,   // weapon.dat: weapon lines by marker + name + n-th occurrence (skill levels)
        GtaDat,   // gta.dat: line union (IMG / IDE / IPL ... lines a mod adds)
        DataFile, // [sa] timecyc.dat, ped.dat, melee.dat, object.dat ... (sa_mod_datafiles.h): converted / keyed / refused per file; needs Context::discPath
    };

    // By the disc path (normalized, e.g. "DATA/HANDLING.CFG").
    Kind kindOf(const std::string &discPath);
    const char *kindName(Kind kind);

    struct Source
    {
        std::string mod;
        const std::vector<uint8_t> *bytes = nullptr;
    };

    struct Result
    {
        std::vector<uint8_t> bytes;
        size_t changed = 0, added = 0, conflicts = 0, misfits = 0; // misfits: lines with the wrong column count, never applied
        // [sa] each mod's own part of `changed`, `added` and `misfits`, in the order of `mods`: a mod is not blamed for another's lines
        struct Share
        {
            size_t changed = 0, added = 0, misfits = 0;
        };
        std::vector<Share> shares;
        size_t guarded = 0; // [sa] mod lines the PS2 guards rewrote or refused (see Context)
        std::vector<std::string> notes; // one line each: conflicts ("KEY: a and b; b wins")
        std::vector<std::string> guardNotes; // one line each: what a guard did
    };

    // [sa] Guards for PC data the PS2 game would misread (MOD_FORMAT_PARITY section 4), applied to mod lines only:
    //  vehicles.ide cars: the disc's vehicle type is kept for disc ids (the game still loads the disc model: cement 524 as
    //    `mtruck` looks up monster-truck frames the disc model does not have); lines with a non-integer in an integer column
    //    (id, frequency, flags, wheel model, upgrade class, e.g. "--1") are refused (the game's sscanf stops there); a
    //    negative frequency / wheel model below -1 keeps the disc's value. Lines with an id the disc does not have go to
    //    Context::newVehicle (refused without it).
    //  handling.cfg: lines with an identifier the disc does not have are refused when Context::handlingNames is set (but for newHandling).
    //  carcols.dat: `col` entries past 128 are refused (the colour table is 128 entries; a 129th overwrites the wheel table).
    //  carmods.dat `mods`: at most 62 parts a line (16 with SA_CARMODS_WIDE=0 or a build without the wide table; the model info
    //    holds the parts + 2 appended) and at most 500 characters a line (the game's line reader takes 512 bytes: whole trailing
    //    parts are dropped, one note per model); lines for a vehicle name not in `vehicles` are refused (the game writes through a NULL model info).
    //  *.ide objs / tobj: txd `vehshare` is rewritten to `vehicle` (vehshare has no archive entry on the disc: the streamer
    //    would wait for it).
    // SA_MODS_GUARDS=0 (env) or guards=false: lines as the mods ship them.
    struct Context
    {
        bool guards = true;
        const std::vector<std::string> *vehicles = nullptr; // vehicle model names (lower case) the merged vehicles.ide knows
        // [sa] new vehicles (docs/MODS_IDS.md "New vehicles"): a vehicles.ide `cars` line with an id the disc does not have. The
        // callback may rewrite the fields (the id, when the mod's id is taken or out of the PS2's range; the handling name, when
        // the disc has no handling line of that name) and returns false to refuse the line (`why` says why). Not set: such lines
        // are refused (the PS2 game's vehicle model store holds the disc's 212 vehicles only).
        std::function<bool(std::vector<std::string> &fields, std::string &why)> newVehicle;
        // [sa] handling.cfg identifiers of the disc (upper case): a mod's car line with another identifier is refused (the
        // game's handling table has a fixed list of names)
        const std::vector<std::string> *handlingNames = nullptr;
        // [sa] names of new vehicles that get a handling row of their own (sa_owncars.h, upper case): lines for them are taken too
        const std::vector<std::string> *newHandling = nullptr;
        // [sa] new people (docs/MODS_IDS.md): as newVehicle, for a `peds` line with an id the disc does not have (not set: taken as it is),
        // and their names (lower case), which pedgrp.dat may use
        std::function<bool(std::vector<std::string> &fields, std::string &why)> newPed;
        const std::vector<std::string> *newPeds = nullptr;
        // [sa] Kind::DataFile: the disc path of the file ("DATA/TIMECYC.DAT") and a reader of other disc files (the model names of
        // peds.ide for pedgrp.dat). Empty / unset: the file is not merged.
        std::string discPath;
        std::function<bool(const std::string &path, std::vector<uint8_t> &out)> readDisc;
        // [sa] *.ide `weap` (WEAPIDE): CModelInfo::AddWeaponModel 0x28BB40 has no bound check and its store (0x797720, 0x28 bytes an
        // entry) holds 51 weapon models, 50 of them the disc's: every `weap` line makes a NEW entry (also for an id the disc already
        // has), the 52nd is written past the store and the next model info call jumps through a NULL vtable at boot.
        //  - weaponFree >= 0: at most that many `weap` lines with an id the disc does not have are added, the rest are refused
        //    (-1: not checked, pure-text callers);
        //  - animBlocks set: a `weap` line's animation file (column 4) must be `null` or one of these names (the disc's .ifp
        //    archive entries, lower case, no extension; the PS2 game has no others): else the disc's value is kept (a new id
        //    is refused). A disc id's model / texture names stay the disc's (the streaming entry is the disc model's).
        //  - newWeapon set: called for a `weap` line with an id the disc does not have. It may rewrite the fields (the id) and
        //    returns false to refuse the line (`why` says why).
        //  - weaponModel set: weapon.dat. The id a mod's model id stands for: a disc weapon's own, the one its new weapon got, -1
        //    unknown (the disc's value stays: the game writes into the weapon's model info by that id without a check). A weapon
        //    NAME the disc's file does not have is refused (the game's list of names is fixed; such a line overwrites UNARMED).
        std::function<bool(const std::string &mod, std::vector<std::string> &fields, std::string &why)> newWeapon;
        std::function<int(const std::string &mod, int id)> weaponModel;
        // [sa] weapon.dat: a line with a name the game does not have (sa_newweapons.h); `base` is the disc weapon it is most like. false: refused, `why` says it
        std::function<bool(const std::string &mod, const std::string &name, const std::string &base, std::string &why)> newWeaponType;
        std::function<void(int from, int to)> weaponSwap; // [sa] a line of a disc weapon names another model than the disc's
        const std::vector<std::vector<std::string>> *weaponNames = nullptr; // set by run() from the base file: the fields of its weapon lines
        int weaponFree = -1;
        const std::vector<std::string> *animBlocks = nullptr;
    };

    // base: the disc's file (or a mod's file that replaces it whole); mods: in load order (later wins).
    Result run(Kind kind, const std::vector<uint8_t> &base, const std::vector<Source> &mods, const Context &ctx = {});

    // [sa] The model names of the `cars` section of a vehicles.ide (lower case), for Context::vehicles.
    void vehicleNames(const std::vector<uint8_t> &ide, std::vector<std::string> &out);
    // [sa] The records of an IDE file's sections of one name (WEAPIDE: `weap`) go to `out` (as a `weap` ... `end` file, for the merge of the
    // disc's file), every other line (other sections, comments, section words) to `keep`; `lines` = records moved (0: `out` stays empty)
    void splitSection(const std::vector<uint8_t> &in, const std::string &name, std::vector<uint8_t> &keep, std::vector<uint8_t> &moved, size_t &lines);
}
