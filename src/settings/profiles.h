// Settings that survive a reinstall or an update, and named profiles (docs/SETTINGS.md, "Profiles and updates").
//
// Everything the player makes lives in the data home, never in the app: sa.ini (every setting, key bindings, the
// trainer's state), touch_controls.json (the touch layouts), launcher.ini (the launcher's own choices) and
// trainer.ini (when present). This module keeps those safe:
//
//   startup()   once per start, before settings::load(): versioned settings. A newer build or a settings schema bump
//               first makes a backup, then migrates sa.ini by text (renamed keys move, removed keys are kept as
//               comments, every unknown key and comment is kept, nothing is reset to defaults silently). A missing
//               sa.ini (a clean reinstall) is filled from the default profile when there is one.
//   profiles    named snapshots of those files: save the current settings, load, rename, delete, set the default,
//               export to / import from ONE json file. A profile never holds the disc path, folders, the window's
//               place or anything else that identifies the player or this computer, and never the saves.
//   backups     the settings before every update, migration and profile load (the last kBackupsKept are kept).
//
// Standard C++ and touch::json only (no SDL, no game): the game, the launcher and the desktop test (tests/profiles) all
// build it. Every function reports a failure in `error` / the return value; none throws.
#pragma once

#include <cstdlib>
#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace settings::profiles
{
    namespace fs = std::filesystem;

    inline constexpr int kSchema = 1;      // the settings schema this build writes (bump with a migration step)
    inline constexpr int kBackupsKept = 10; // backups() keeps this many, newest first
    // [sa] the sa.ini mark `defaults.version` this build writes (settings.cpp): a file without it is an install from before
    // the first-install defaults. Anything that creates an sa.ini by hand (the launcher's game-language choice) writes it
    // too, or the game would read a file that only holds one key as an old install and hand it the old defaults.
    inline constexpr int kDefaultsVersion = 7; // 5: tool keys; 6: Model memory; 7: Modern gamepad layout on new installs
    inline constexpr const char *kDefaultsVersionKey = "defaults.version";
    // Classify the original file before migrations can remove evidence of an existing install.
    class DefaultsFile
    {
    public:
        void noteDefaultsKey(const std::string &key, const std::string &value)
        {
            if (key == kDefaultsVersionKey)
            {
                marked = true;
                fileVersion = std::atoi(value.c_str());
                // The launcher first wrote the mark with its language choice in version 3.
                validMark = fileVersion >= 3 && value.find_first_not_of("0123456789") == std::string::npos;
                return;
            }
            if (key == "iso")
                return;
            discOnly = false;
            // The launcher writes iso.<title> on shared phones. An unmarked key of that form was also used by older installs.
            const bool titleDisc = key.size() > 4 && key.rfind("iso.", 0) == 0;
            if (!titleDisc && key != "game.language" && key != "display.renderer" && key != "display.upscaler")
                setupOnly = false;
        }
        bool firstInstall() const { return marked ? validMark && setupOnly : discOnly; }
        int legacyVersion() const // -1: use current defaults; else keep defaults that changed after this version
        {
            return firstInstall() || fileVersion >= kDefaultsVersion ? -1 : fileVersion;
        }
        int defaultsVersion() const { return fileVersion; }
        bool needsMark() const { return !marked && discOnly; }

    private:
        int fileVersion = 0;
        bool marked = false;
        bool validMark = false;
        bool discOnly = true; // unmarked, the only harmless key is iso
        bool setupOnly = true; // the launcher wrote only a disc path or an initial display/language choice
    };
    inline constexpr int kFormat = 1;     // the profile file's own format version
    inline constexpr const char *kFormatTag = "sa-recomp-profile";

    // Where the files live. `settings` holds sa.ini, launcher.ini, trainer.ini, the profiles and the backups (the data
    // home, or the build folder of a clone set up before it); `data` holds touch_controls.json (the game's data folder).
    struct Roots
    {
        fs::path settings;
        fs::path data;
    };

    struct Member
    {
        const char *name;  // the file's name, also its key inside a profile file
        bool dataRoot;     // in Roots::data (else Roots::settings)
        bool ini;          // key=value text, filtered / merged by key (else kept whole)
    };
    const std::vector<Member> &members();
    // Another game's files (Bully: settings.json kept whole, touch_controls.json): replaces the list above for this process. Before
    // anything else here is called; the names are string literals. A game that never calls it has San Andreas' files. The start-up
    // migration (startup) is for sa.ini; a game with other files does not call it (core/settings/profiles_page.h `migrate`).
    void useMembers(std::vector<Member> files);

    // --- ini text ----------------------------------------------------------------------------------------------
    // A key that names the player or this computer (a path, the disc, the window's place, an account); never in a
    // profile and never changed by loading or importing one.
    bool isPersonalKey(const std::string &key, const std::string &value);
    // the lines of `text` without personal keys, comments and blank lines (what a profile stores)
    std::string filterIni(const std::string &text);
    // `current` with the keys of `incoming` set (in place, or appended); every other line of `current` stays as it
    // is. Personal keys of `incoming` are ignored. `resetKnown` (optional): a key of `current` the profile does not
    // hold that this returns true for goes back to its default (the line is dropped); unknown keys always stay.
    std::string mergeIni(const std::string &current, const std::string &incoming,
                         const std::function<bool(const std::string &)> &resetKnown = {});
    // `text` with these keys set (in place, or appended), every other line kept as it is; no filtering (the launcher's own
    // file: it may hold a path of its own)
    std::string setKeys(const std::string &text, const std::vector<std::pair<std::string, std::string>> &values);
    // every non-comment key = value, in order
    std::vector<std::pair<std::string, std::string>> parseIni(const std::string &text);
    DefaultsFile classifyDefaults(const std::vector<std::pair<std::string, std::string>> &keys);
    // The launcher adds the version when it writes the first choice into an empty or generic-disc-only file.
    bool needsDefaultsMark(const std::string &iniText);
    // [sa] A setting without a line in an sa.ini of defaults.version `fileVersion` (0: no mark; not a new install) keeps the
    // default it had before `changedIn` (Spec::legacyDefault, -1: it never changed). settings.cpp load and look.cpp fromIni.
    inline bool keepsLegacyDefault(int legacyDefault, int changedIn, int fileVersion)
    {
        return legacyDefault >= 0 && fileVersion < changedIn;
    }

    // --- migration ---------------------------------------------------------------------------------------------
    struct Step
    {
        int from = 0; // takes settings of schema `from` to from + 1
        std::vector<std::pair<std::string, std::string>> renames; // old key -> new key (kept when the new one exists)
        std::vector<std::string> removes; // dropped keys: kept in the file as "# removed in schema N: key=value"
    };
    const std::vector<Step> &builtinSteps();
    // `text` taken from schema `from` to `to` with `steps`; returns the new text, `log` gets one line per change
    std::string migrateIni(const std::string &text, int from, int to, const std::vector<Step> &steps,
                           std::vector<std::string> &log);

    // --- backups -----------------------------------------------------------------------------------------------
    // Copies the present member files into <settings>/backups/<UTC time>-<reason>/ and prunes to `keep`. Returns the
    // folder ("" when there was nothing to copy or it failed).
    fs::path makeBackup(const Roots &r, const std::string &reason, int keep = kBackupsKept);
    std::vector<std::string> listBackups(const Roots &r); // folder names, newest first
    // puts a backup's files back (the current ones are backed up first as "before-restore")
    bool restoreBackup(const Roots &r, const std::string &name, std::string &error);

    // --- start-up ----------------------------------------------------------------------------------------------
    struct Report
    {
        bool firstRun = false;        // no record of an earlier start
        bool updated = false;         // the app version differs from the recorded one
        bool migrated = false;        // a migration step ran
        bool downgrade = false;       // settings are newer than this build: nothing touched, kept as they are
        bool appliedDefault = false;  // sa.ini was missing and the default profile filled it
        int fromSchema = 0, toSchema = 0;
        fs::path backup;              // the backup made (empty: none needed)
        std::vector<std::string> log; // what happened, one line each
    };
    // Call before settings::load(). `appVersion`: this build's version ("0.1.0"). `steps`: builtinSteps() or a test's.
    Report startup(const Roots &r, const std::string &appVersion, const std::vector<Step> &steps,
                   int schema = kSchema);
    Report startup(const Roots &r, const std::string &appVersion);

    // --- profiles ----------------------------------------------------------------------------------------------
    struct Info
    {
        std::string name;    // as the player typed it
        std::string slug;    // the file's name
        std::string saved;   // UTC time
        std::string appVersion;
        bool isDefault = false;
        bool active = false; // the one last loaded or saved
        std::vector<std::string> files;
    };
    std::string slugFor(const std::string &name); // "My Pad!" -> "my-pad"; "" when nothing is left
    std::vector<Info> list(const Roots &r);
    bool save(const Roots &r, const std::string &name, const std::string &appVersion, std::string &error);
    // Applies a profile to the files (a backup first). `resetKnown` as in mergeIni. The caller reloads the settings.
    bool load(const Roots &r, const std::string &name, std::string &error,
              const std::function<bool(const std::string &)> &resetKnown = {});
    bool rename(const Roots &r, const std::string &name, const std::string &newName, std::string &error);
    bool remove(const Roots &r, const std::string &name, std::string &error);
    bool setDefault(const Roots &r, const std::string &name, std::string &error); // "" clears it
    std::string defaultName(const Roots &r);
    std::string activeName(const Roots &r);
    // One file: the profile's JSON text, written to / read from `file`. Import stores it under its own name (a number
    // is added when taken) and returns the name used; a profile file that is malformed or of a newer format is refused.
    bool exportTo(const Roots &r, const std::string &name, const fs::path &file, std::string &error);
    bool importFrom(const Roots &r, const fs::path &file, std::string &usedName, std::string &error);
    // the folders a player (or a phone's file manager) drops files in / finds exports in, next to the profiles
    fs::path exportsDir(const Roots &r);
    fs::path importsDir(const Roots &r);

    // ONE short text for the menu / launcher: "Profiles: 2 (active: Pad, default: Pad), backups: 3"
    std::string summary(const Roots &r);
}
