// [sa] Mod profiles in the game (F5 > Mods > Profile): named sets of enabled mods with their load order, and the snapshots taken before
// every switch. NOT a second format: this is the launcher's C++ model of tools/mod_profiles.py (launcher/model/mod_meta.cpp: the same
// mods_meta.json, the same modmanager.ini [enabled] / [priority], [allow] kept, snapshots in mods_snapshots/, newest 20), checked
// against the Python tool by tools/mod_meta_check.py and, through this layer, by tools/modprofiles_check.py. This file only turns its
// answers into what the menu says. Plain std C++ (no game, no UI): headless-testable. docs/MOD_PROFILES.md.
//
// Everything works on the mods folder (`root`); a switch writes modmanager.ini, so the caller rescans the loader afterwards
// (ModDisc::reload) and notes the restarts (modmgr::setManyEnabled does both for the switches it makes itself).
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace gtasa::modprofiles
{
    struct ProfileInfo
    {
        std::string name, updated;
        bool active = false;
        int mods = 0;    // how many of its mods are folders here
        int missing = 0; // its folders that are not
    };
    struct SnapshotInfo
    {
        std::string id, time, reason; // id: the file name stem ("20261128-201500-123456"), time: "2026-11-28 20:15"
        int mods = 0;                 // mods that were on
    };
    struct Overview
    {
        bool usable = false;   // the mods folder exists and the file could be read
        bool writable = true;  // false: mods_meta.json is from a newer version (never written)
        std::string warning;   // "" or what the file said (moved aside, newer version)
        std::string active;    // "" when none
        std::vector<ProfileInfo> profiles;
        std::vector<SnapshotInfo> snapshots; // newest first
    };
    Overview overview(const std::filesystem::path &root);

    // What an action did (or, for `preview`, would do): the sentence for a toast, the folders whose switch or load order changes (the caller
    // asks the loader about restarts BEFORE a switch and rescans AFTER it), how many turn on / off / move.
    struct Outcome
    {
        bool ok = false;
        std::string message;
        std::vector<std::string> folders;
        int turnOn = 0, turnOff = 0, moved = 0;
        std::vector<std::string> missing; // folders the profile names that are not in the mods folder
        std::string snapshot;             // the snapshot taken first ("" for a preview)
    };
    Outcome preview(const std::filesystem::path &root, const std::string &profile); // what switching would change; writes nothing
    Outcome switchTo(const std::filesystem::path &root, const std::string &profile);
    Outcome createFromCurrent(const std::filesystem::path &root, const std::string &name); // the mods that are on now; becomes the active one
    Outcome saveCurrent(const std::filesystem::path &root, const std::string &profile);     // the mods that are on now into it
    Outcome renameProfile(const std::filesystem::path &root, const std::string &profile, const std::string &newName);
    Outcome deleteProfile(const std::filesystem::path &root, const std::string &profile); // the mods are not changed
    Outcome restoreSnapshot(const std::filesystem::path &root, const std::string &snapshotId, bool preview); // switches and load order of then

    // "3 on, 1 off, 2 move" ("nothing changes" when it is none)
    std::string changeText(const Outcome &o);
}
