// [sa] Mod manager: installing mods (drag and drop of a folder or zip, `mods install`), the in-game manager page (F5 > Mods > Card view) and the
// control commands that drive both. The loader itself is sa_mods.h; what file types it accepts is sa_mod_formats.h.
// See docs/MODS.md.
#pragma once

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace gtasa::modmgr
{
    struct InstallResult
    {
        bool ok = false;
        std::string message;            // one or two sentences for the user
        std::vector<std::string> mods;  // folder names created under the mods folder
        std::vector<std::string> notes; // what was skipped on the way
    };

    // Installs a dropped folder, .zip or single mod file into `modsRoot` (new folder per mod, an existing name gets "-2").
    // Safe by construction: zip entries with absolute paths, "..", drive letters or links are refused, sizes and entry counts are
    // limited, nothing is written outside a staging folder inside `modsRoot` until the layout has been checked. Blocking: call from
    // a worker thread. Does not rescan the loader.
    // `packName` (not empty): every mod this install makes gets pack=<packName> in its mod.ini, so the lists show them as one group
    // (a drop of several archives the player chose to keep together).
    InstallResult install(const std::filesystem::path &source, const std::filesystem::path &modsRoot, bool onePack = false, const std::string &packName = {});

    // Main thread, once per host frame: takes the paths dropped on the window (platform::takeDroppedPaths), runs installs in the
    // background, rescans the loader when one finishes, shows the result as a toast, draws the manager page when it is open.
    void draw();
    // The manager page is open (or its keys are still held): the game gets no input.
    bool blocksInput();
    bool isOpen();
    void setOpen(bool open);
    void queueDrop(const std::string &path, bool onePack, const std::string &packName); // [sa] installs a path like a drop on the window (the Mods tab's "Install from a path")
    bool installsRunning();                                // [sa] an install is running or waiting
    bool available();                  // [sa] the manager is on (SA_MODMGR is not 0)
    void openInstallPrompt();          // [sa] the card page with its install prompt up (the unified menu's "Install a mod...")
    void openModsFolder();             // [sa] the mods folder in the system's file browser (or its path as a message)

    // [sa] The mods inbox (sa_mod_install.h): archives put in the mods folder / mods/_install are found every 2 s, announced once
    // with a toast, and installed by installInbox() ("Install all"). SA_MODS_INBOX=0: off.
    struct InboxEntry
    {
        std::string name;
        uint64_t bytes = 0;
        bool folder = false;
        bool failed = false; // an install of it failed: it stays until the player removes it
        bool gaveUp = false; // [sa] failed on a phone / tablet, remembered: only a .zip of it can be installed
    };
    std::vector<InboxEntry> inboxItems(); // waiting items (main thread)
    std::string inboxPath();              // the inbox folder, for the "put files here" line
    void installInbox(bool askPack); // queues every waiting item; two or more: offers "keep them together as a pack" first (askPack)
    // [sa] Several archives at once (a drop of many files, a folder of archives, the inbox with 2+ items): ONE prompt "keep them together as
    // a pack?" with a name field (a text form over the game), then each is installed with pack=<name>. Cancel installs them apart.
    // One item: it is just queued. The Mods tab's "Install from a path" and the control channel's `mods drop A|B` use it too.
    void offerPack(const std::vector<std::string> &paths, const std::string &hint, bool ask);
    // [sa] Boot-time install: called by main before the mods are scanned. Everything waiting in the inbox (mods folder /
    // _install) is unpacked and installed right then, so mods dropped while the game was closed are active on this very start
    // (enabled / disabled state is read from modmanager.ini by the scan that follows). The result cards are shown as a toast once
    // the game is up. SA_MODS_BOOTINSTALL=0: off.
    void bootInstall(const std::filesystem::path &modsRoot);
    // [sa] Switches several mods at once (a pack's group switch in F5 > Mods and on the card page): one rescan at the end, the data mods
    // that need a restart are noted (the RESTART mark and the "Restart now" row). Returns the sentence for a toast / message
    // ("5 mods switched on: data files apply at the next start").
    std::string setManyEnabled(const std::vector<std::string> &folders, bool on);
    // [sa] A switch written to modmanager.ini by something other than ModDisc::setEnabled (a profile switch, a snapshot restore): the
    // restart answer is taken for `folders` before `write` runs, the loader rescans after it, and the mods that need a restart are noted.
    // Returns how many do.
    int rescanAfterWrite(const std::vector<std::string> &folders, const std::function<void()> &write);
    // Changes made in the game that only apply after a restart (data files, new ids, switches of such mods): the Mod Bay's
    // "Restart to apply (N changes)" banner and "Restart now" button.
    int restartChanges();
    void noteRestartChange();

    // `mods <verb> ...` of the control channel for the verbs the manager adds; false = not one of them.
    bool command(const std::string &verb, const std::string &rest, std::string &reply);
}
