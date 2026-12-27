// The mods folder without Python: the same operations as tools/mods.py (list, install, install-inbox, enable, disable,
// enable-all, disable-all, earlier, later, order, remove), in plain C++17 and the standard library, so a launcher that cannot
// start a process (a phone: model/caps.h runsTools off) has a working Mods page. The installing is
// src/core/mods/mod_install.cpp (the phone installer); the folder layout, modmanager.ini, the load order and the answers'
// JSON are tools/mods.py's. tools/mods_parity_check.py runs both on the same folders and compares.
//
// Nothing here uses the launcher's types, so the parity test builds it on its own (tests/mods_native/).
#pragma once

#include "core/mods/mod_install.h" // PackOptions

#include <atomic>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace launcher::modsnative
{
    struct Outcome
    {
        bool ok = false;
        std::string json;        // the answer, as tools/mods.py prints it in its `@sa {...}` event (ok: result/command/..., else empty)
        std::string errorCode;   // a failure's code (tools/mods.py's: not_found, no_mod, mod_empty ...)
        std::string errorMessage;
    };

    // The folder the game reads (src/game/sa_mods.cpp rootDirectory, tools/mods.py mods_root): SA_MODS_DIR, else mods_dir= in
    // `settingsIni` (sa.ini; SA_SETTINGS_INI replaces it), else `fallback`.
    std::filesystem::path root(const std::filesystem::path &settingsIni, const std::filesystem::path &fallback);

    // What a running command tells the launcher (tools/mods.py --progress json): `event` gets one JSON object per line, without the
    // `@sa ` prefix ({"stage": "unpack", "title": "Unpacking"}, {"progress": MB, "total": MB, "bytes_done": ..., "mods_done": ...,
    // "mod": ...}); `cancelled` is polled between steps: set, the install stops and undoes what it moved (error code "cancelled").
    struct Sink
    {
        std::function<void(const std::string &)> event;
        std::atomic<bool> *cancelled = nullptr;
    };

    // One command with tools/mods.py's arguments: {"list"}, {"install", PATH..., ["--one"]}, {"install-inbox"}, {"enable-all"},
    // {"disable-all"}, {"enable", NAME}, {"disable", NAME}, {"earlier", NAME}, {"later", NAME}, {"order", NAME...} (the named mods in this order, in the places they hold), {"allow", NAME}, {"revoke", NAME}, {"remove", NAME}, {"remove-inbox", NAME} (not in tools/mods.py: phones), {"remove-pack", ID_OR_NAME}, {"cleanup"};
    // install also takes tools/mods.py's --pack-id ID --pack-name N --pack-version V --leave-off PART --priority PART=N.
    // Blocking: call it off the UI thread. Never throws.
    // What an inbox item installs as: the recipe (docs/MOD_PACKS.md) of a mod the item surely is, so its parts to leave off are switched off,
    // as when the same file is installed from its card. Set once by whoever has the recipes (launcher/model/mod_packs.cpp registers itself);
    // false: no recipe, the item installs as it is. Without a resolver (a build without recipes) the inbox installs as it always did.
    using PackResolver = std::function<bool(const std::filesystem::path &item, core::modinstall::PackOptions &pack)>;
    void setPackResolver(PackResolver resolver);
    // [bully] An inbox item that is the game's own content, not a mod (a pack the game reads from its data folder): `claims` says it
    // is one (quick: the archive's directory), `take` puts it in its place, with `done` the sentence for the player. The item then
    // leaves the inbox as an installed mod does; a failure keeps it there. Set by the game's part (launcher and game); none: every
    // item is a mod. inboxClaimed: an item waiting now is one, so the native installer (this file) runs the inbox, not tools/mods.py.
    struct InboxTaker
    {
        std::function<bool(const std::filesystem::path &item)> claims;
        std::function<bool(const std::filesystem::path &item, std::string &done, std::string &error)> take;
    };
    void setInboxTaker(InboxTaker taker);
    bool inboxClaimed(const std::filesystem::path &modsRoot);
    Outcome run(const std::filesystem::path &modsRoot, const std::vector<std::string> &args, const Sink *sink = nullptr);
}
