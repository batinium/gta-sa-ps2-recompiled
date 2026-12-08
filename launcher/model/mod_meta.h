// Mod profiles in C++ (docs/MOD_PROFILES.md): the player's display names, categories, tags, notes and load order of the
// mods, named profiles and snapshots, in mods_meta.json beside the mods folder. The same file, rules and answers as
// tools/mod_profiles.py (stage 1), so the shipped launcher, which cannot start Python, reads and writes it itself:
//   - where: SA_MODS_META, else <the mods folder's parent>/mods_meta.json; snapshots in mods_snapshots/ beside it (newest 20)
//   - version 1; a newer file is never written; a file that does not parse is moved aside (.corrupt-<time>), an empty one used
//   - unknown keys are kept at every level, known keys of the wrong type ignored; written through a temporary file
//   - a profile switch / import / restore takes a snapshot first; switches write modmanager.ini [enabled] / [priority] the way
//     tools/mods.py does ([allow] kept); the mod folders are never renamed, moved or created
// Nothing here uses the launcher's UI or App, so the headless check (tests/mod_meta/, tools/mod_meta_check.py) builds it alone.
// Blocking work on small files (the Mods page calls it from a button press). Never throws.
#pragma once

#include "platform/touch/touch_json.h" // the JSON reader / writer that keeps key order (shared)

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace launcher::modmeta
{
    namespace fs = std::filesystem;
    using Value = touch::json::Value;

    // the fixed categories in display order; the player's own follow (the file's "categories")
    const std::vector<std::string> &fixedCategories();

    // where mods_meta.json is for the mods folder `modsRoot` (SA_MODS_META replaces it), and the snapshots folder beside it
    fs::path metaFilePath(const fs::path &modsRoot);
    fs::path snapshotDir(const fs::path &modsRoot);

    // one mod as the page shows it (tools/mod_profiles.py describe_mod): the player's values first, then mod.ini, the mod
    // index, the folder name
    struct Mod
    {
        std::string folder, displayName, displaySource; // source: meta | mod.ini | index | folder
        std::string category, categorySource;           // source: meta | index | default
        std::vector<std::string> tags;
        std::string note;
        int order = 0;      // the meta's "order" (1..100), 0: none
        bool enabled = false;
        int priority = 50;  // the live load-order priority (modmanager.ini, else mod.ini, else 50)
        bool indexed = false;
        std::string status; // the mod index's status line
    };

    struct Profile
    {
        std::string name, updated;
        bool active = false;
        int enabled = 0;                  // how many of its mods are folders here
        std::vector<std::string> missing; // its folders that are not
    };

    struct Snapshot
    {
        std::string id, time, reason, active;
        int enabled = 0;
    };

    struct Change
    {
        std::string folder;
        bool wasOn = false, on = false;
        int oldPriority = 50, newPriority = 50;
    };

    struct Result
    {
        bool ok = false;
        std::string code, message; // code: a failure's (tools/mod_profiles.py's: no_profile, profile_exists, bad_name, meta_version ...)
        std::string snapshot;      // the snapshot taken first ("" when none: a dry run)
        std::vector<Change> changes;
        std::vector<std::string> missing;
        int mods = 0, profilesAdded = 0, profilesReplaced = 0; // import: what it changed
    };

    // A field the edit sheet sets; nullopt leaves it. An empty text clears it, tags replace the list, order 0 clears it.
    struct Edit
    {
        std::optional<std::string> name, category, note;
        std::optional<std::vector<std::string>> tags;
        std::optional<int> order;
    };

    class Store
    {
    public:
        // `seedFile`: tools/mod_index_seed.json (the index's cleaned names and categories), empty or missing: none
        explicit Store(fs::path modsRoot = {}, fs::path seedFile = {});

        // (Re)reads mods_meta.json. False when it cannot be used for writing (a newer version: code meta_version); a file
        // that does not parse is moved aside and `warning()` says so.
        bool load();
        const std::string &warning() const { return m_warning; }
        bool writable() const { return m_writable; }
        const fs::path &root() const { return m_root; }
        fs::path metaFile() const { return metaFilePath(m_root); }
        const Value &document() const { return m_meta; }

        std::vector<std::string> categories() const; // fixed, then the player's
        std::string active() const;                  // "" when none
        std::vector<Mod> mods() const;               // every mod folder, in load order
        Mod describe(const std::string &folder) const;
        std::vector<Profile> profiles() const;
        std::vector<std::string> missing() const;    // folders the file names that are not in the mods folder
        std::vector<Snapshot> snapshots() const;     // oldest first

        Result setMeta(const std::string &folder, const Edit &edit);
        Result profileNew(const std::string &name, bool empty = false, bool activate = false);
        Result profileSave(const std::string &name = {}); // "" = the active profile
        Result profileSwitch(const std::string &name, bool dryRun = false);
        Result profileRename(const std::string &name, const std::string &newName);
        Result profileDelete(const std::string &name);
        Result snapshotTake(const std::string &reason);
        Result snapshotRestore(const std::string &id, bool withMeta = false, bool dryRun = false);
        Result exportTo(const fs::path &file) const; // .json only (a .zip export is tools/mods.py's)
        Result importFrom(const fs::path &file, bool dryRun = false);

    private:
        fs::path m_root, m_seedFile;
        Value m_meta;
        mutable std::optional<Value> m_seed;
        bool m_writable = true;
        std::string m_warning;

        const Value *seedEntry(const std::string &folder) const;
        Mod describeWith(const std::string &folder, bool enabled, int priority) const;
        bool save(Value &meta, Result &r);
        std::string takeSnapshot(const std::string &reason, Result &r);
    };
}
