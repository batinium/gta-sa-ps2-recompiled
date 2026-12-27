// The Mods page's "Mod packs": what the launcher knows about a pack the player downloads from its author (docs/MOD_PACKS.md).
// The recipes are data (each game's own: tools/games/<game>.json "catalogue", made into its header by tools/mod_packs.py header): no code, no
// commands, links https only. This file reads them, says which one a .zip or folder is (by the names inside, never a hash alone),
// finds a candidate in the Downloads folder by file NAME only, and works out the arguments of the `mods install` command.
// The rules are tools/mod_packs.py's; tools/mod_packs_check.py runs both on the same vectors. Standard C++ and launcher/model/json.h,
// so a phone has it too and the parity test builds it on its own.
#pragma once

#include "../../src/core/mods/mod_install.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace launcher::modpacks
{
    struct Part
    {
        std::string match; // "" for "everything else"
        bool main = false;
        std::string status; // works, partly, not_yet, untested
        bool leaveOff = false;
        int priority = -1;
        std::string note;
        std::string onlyWith;                 // the other mod this add-on is for ("" none): off at first although it works
        bool choice = false;                  // the page asks whether to install it (a part of many GB)
        long unpackedMb = -1, memoryMb = -1;  // a choice: what it takes on the disk, the memory a computer should have for it
    };

    struct Recipe
    {
        std::string id, name, version, page, pageNote, summary, performanceNote, credits; // version "": any
        std::string category; // as written: the section of the page (model/catalogue_view.h categoryOf); an unknown one is no error
        std::string tag; // shown in a chip on the card ("" none)
        bool mod = false;                  // one mod (Mods > Catalogue, launcher/data/mods), not a pack
        std::vector<std::string> knownIssues, leaveOut, inside; // shown on the card; step leave_out; files that make a match sure
        bool wholeArchive = false;         // step whole_archive: the mod's own gta3.img ... is used (mod.ini img_full=1)
        std::vector<std::string> archiveOf; // the same step with a "part": only of the parts whose name holds this
        bool authorPage = true;            // `page` is the author's own, else a page about the mod
        std::vector<std::string> replaces; // an installed mod of another pack with this in its name is the same thing
        std::vector<std::string> authors;
        long downloadMb = -1, unpackedMb = -1, minMemoryMb = -1; // -1: not known (never a guess)
        std::string layout;                                      // game_folder, any, single (nothing but this pack)
        std::vector<std::string> folderNames, fileNames;
        int minNames = 1;
        long sizeMbMin = -1, sizeMbMax = -1;
        std::vector<std::pair<std::string, std::string>> platforms; // windows macos linux android ios -> works works_in_part not_yet untested limited
        std::vector<Part> parts;
        std::vector<std::pair<std::string, std::string>> never; // what is never installed, and why
        std::vector<std::string> titles;   // [stories] the games of a launcher with several it is for (core::Title::id); none: all
    };

    // An entry whose "needs_launcher" is newer than this launcher: not in recipes() (nothing of it is read or installed), only
    // named on the page with a line that says to update.
    struct Waiting
    {
        std::string id, name, needs;
        bool mod = false;
        std::vector<std::string> titles; // as Recipe::titles
    };
    const std::vector<Waiting> &newerEntries();

    // the host of an https link ("" when it is none): the only one a fetch of the catalogue may reach (core::Game::catalogueUrl)
    std::string linkHost(const std::string &url);

    // DiscTailor supplies project-keyed lists in one response. Direct launches keep their own endpoint.
    inline constexpr char sharedCatalogueUrl[] = "https://raw.githubusercontent.com/batinium/DiscTailor/unified/mods.json";

    // The list "Refresh catalogue" fetches ("site" in tools/games/<game>.json; core::Game::catalogueUrl). "game" in it must be this
    // launcher's (core::Game::catalogueNamed), and no entry at all is fine only in a list that says so ("recipes": []). Its text is used only when its
    // serial is higher than the built-in one: then it replaces the built-in list, so an entry taken out online goes away too. An
    // entry this build cannot read keeps the built-in one of that id. `why` says why a text was not used ("" = it is just not newer).
    // false: nothing changed. Main thread only: recipes() pointers do not outlive it.
    bool useFetchedCatalogue(const std::string &text, std::string *why = nullptr);
    long serial(); // of the list in use

    // The recipes in use (a recipe that breaks the rules is left out, with the reason in `problems`).
    const std::vector<Recipe> &recipes();
    const std::vector<std::string> &problems();
    const Recipe *recipeById(const std::string &id);

    // [stories] an entry with these `titles` is for the open game (App::gameId): its list, a drop and an install only know those
    bool forTitle(const std::vector<std::string> &titles, const std::string &open);

    // works, works_in_part, not_yet, untested: from the parts (a pack with a part that does not work is never "works")
    std::string recipeBadge(const Recipe &r);
    // an add-on nobody has tried: off at first, the player's to switch on
    inline bool untestedAddon(const Part &p) { return p.leaveOff && p.status == "untested" && !p.match.empty(); }
    // any add-on with a line of its own on the card: that, or one that is only for use beside another mod
    inline bool addonPart(const Part &p) { return untestedAddon(p) || !p.onlyWith.empty(); }
    // the part an installed folder came from (its name holds the part's `match`); null: "everything else", or not in the recipe
    const Part *partOfFolder(const Recipe &r, const std::string &folder);
    // https link with a plain host, nothing else
    bool linkOk(const std::string &url);

    enum class Match { No, Likely, Sure };
    // `names`: file paths inside a zip or folder ('/'); fileName: what the player's file is called. `why` gets a short reason.
    Match match(const Recipe &r, const std::vector<std::string> &names, int64_t sizeBytes, const std::string &fileName, std::string *why = nullptr);
    // the names inside a .zip (its central directory), a folder (a walk, links not followed) or a .7z / .rar (modinstall::packedFiles), and
    // what each file is unpacked (`sizes`, same order); false when it cannot be read here (`why`: what is wrong with a .7z / .rar)
    bool packFileNames(const std::filesystem::path &source, std::vector<std::string> &names, int64_t &sizeBytes, std::vector<uint64_t> *sizes = nullptr, std::string *why = nullptr);

    // archives in `folder` (not below it) whose NAME holds one of the recipe's file names, newest first. Content is never read.
    std::vector<std::filesystem::path> findInDownloads(const std::filesystem::path &folder, const Recipe &r);
    // SA_MODS_DOWNLOADS (tests, a fake folder), else the OS's Downloads folder of the home folder
    std::filesystem::path downloadsFolder();

    // every file of recognise.inside is among `names`
    bool holdsAll(const Recipe &r, const std::vector<std::string> &names);
    // the flags `mods install` takes for this pack (tools/mod_packs.py install_args)
    std::vector<std::string> recipeInstallArgs(const Recipe &r);
    // what an install of these files (packFileNames) writes, by part of a PC game folder; `total` is all of it, and the whole source
    // when it is not a game folder (then no part is listed)
    std::vector<core::modinstall::GamePart> packParts(const std::vector<std::string> &names, const std::vector<uint64_t> &sizes, uint64_t &total);
    // the part(s) of `parts` a recipe's `match` names, in bytes; 0 when the pack does not hold it
    uint64_t partBytes(const std::vector<core::modinstall::GamePart> &parts, const std::string &match);

    // MB, "1.5 GB"
    std::string recipeMbText(long mb);
}
