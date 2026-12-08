# Mod profiles, names and snapshots

Group, rename, order and snapshot your mods without touching the mod folders. Everything lives in one file of your
own, `mods_meta.json`. A mod folder is never renamed, moved or created; a profile only flips the on / off switches and
the load order that the game already reads from `modmanager.ini` (the same file the in-game Mod Manager, F5 > Mods, and
`tools/mods.py enable / disable / earlier / later` write). Stage 1 is the data format and the command line
(`tools/mods.py`, code in `tools/mod_profiles.py`); the launcher's page for it is stage 2 ([below](#stage-2-the-launcher)).

## Where the files are

Next to the mods folder. For the default mods folder that is the game's data folder:

| | macOS | Windows | Linux |
|---|---|---|---|
| data folder | `~/Library/Application Support/GTASARecomp/SA/` | `%LOCALAPPDATA%\GTASARecomp\SA\` | `~/.local/share/GTASARecomp/SA/` |

(with a data home, its `data/` folder; `SA_DATA_DIR` overrides it, as for the game: `tools/backup.py` `data_dir`).

- `mods_meta.json`: names, categories, tags, notes, load order, profiles.
- `mods_snapshots/<time>.json`: the switches and load order before every profile switch, import and restore; the newest 20 are kept.
- `SA_MODS_META=<file>` puts `mods_meta.json` (and `mods_snapshots/` beside it) somewhere else. A mods folder set with
  `SA_MODS_DIR` or `mods_dir=` gets its own `mods_meta.json` next to it, so a scratch mods folder never touches yours.

## Commands

All of them take `--json` (one JSON document on stdout) and `--progress json` (events for the launcher), before or after
the command. Changes to the switches apply at the next start of the game (or press R in the Mod Manager).

```
python3 tools/mods.py meta list [--category C] [--tag T]   every mod: on/off, category, display name, [folder]
python3 tools/mods.py meta show FOLDER
python3 tools/mods.py meta set FOLDER [--name N] [--category C] [--tag T]... [--untag T]... [--clear-tags]
                                      [--note TEXT] [--order 1..100]       an empty value clears a field; --order 0 clears it
python3 tools/mods.py meta categories                      the fixed list, then your own

python3 tools/mods.py profile list                         * marks the active profile
python3 tools/mods.py profile show NAME                    its mods in load order, on / off, and the folders that are gone
python3 tools/mods.py profile new NAME [--empty] [--activate]   the mods that are on now (--empty: none)
python3 tools/mods.py profile save [NAME]                  the mods that are on now into it (default: the active profile)
python3 tools/mods.py profile switch NAME [--dry-run]      snapshot, then the profile's mods on, every other mod off
python3 tools/mods.py profile rename NAME NEW
python3 tools/mods.py profile delete NAME                  the mods are not changed

python3 tools/mods.py snapshot list
python3 tools/mods.py snapshot take [--reason TEXT]
python3 tools/mods.py snapshot restore ID [--dry-run] [--with-meta]   --with-meta: also the names and profiles of then

python3 tools/mods.py export FILE.json | FILE.zip          mods_meta.json only: no mod files, no game data
python3 tools/mods.py import FILE [--dry-run]              merge it in (snapshot first)
```

Examples:

```
python3 tools/mods.py meta set "SKATE_SHIT - Other shit" --name "Skate park models" --tag glen-park
python3 tools/mods.py meta set sawa_cars --category cars --note "competes with HD GTA Vehicles" --order 40
python3 tools/mods.py profile new "Story, no HD" --activate
python3 tools/mods.py disable-all && python3 tools/mods.py profile new Vanilla
python3 tools/mods.py profile switch Vanilla --dry-run     what would change
python3 tools/mods.py profile switch "Story, no HD"
python3 tools/mods.py snapshot list && python3 tools/mods.py snapshot restore 20261128-201500-123456
python3 tools/mods.py export ~/mods-backup.zip
```

## What each command does to the game's switches

- **switch**: every mod folder is turned on when the profile names it and off when it does not (`[enabled]` in
  `modmanager.ini`). When the profile has an `order` and the mods are not already in that order, the `[priority]`
  values are rewritten: the folders the order leaves out keep their order and load first, then the profile's folders in
  its order, spread over 1..100 (distinct up to 100 mods; above that some share a value and the game goes by name). The
  `[allow]` permissions (e.g. `cleo_globals`) are kept as they are. A folder the profile names that is not in the mods
  folder is listed as missing; nothing is created.
- **restore** puts back the switches and priorities of the snapshot for the folders that still exist (the current
  `[allow]` permissions stay). It takes a snapshot of the current state first, so a restore can be undone too.
- **import** merges: per mod the imported fields win (the other fields stay), categories are joined, a profile of the
  same name is replaced. The active profile and the switches do not change. Folders the export names that are not here
  are listed as missing and kept in the file (in case you install them later); none is created.
- **meta set --order N** writes `N` as the mod's `[priority]` at once (1..100, higher loads later and wins the files it
  shares with other mods, as `earlier` / `later` do).
- **save / new** read the current state: on / off as the game decides it (`modmanager.ini`, else the mod's own
  `mod.ini enabled=`, else on) and the load order (`modmanager.ini` priority, else `mod.ini priority=`, else 50; same
  priority by name).

## Display names and categories

A mod shows the first of: your `display_name`; the `name=` in its `mod.ini` when you typed it in the Mod Bay
(`edited=` names it); the cleaned name from the mod index (`tools/mod_index_seed.json`, see [MOD_INDEX.md](MOD_INDEX.md));
the `name=` the author or the installer wrote in `mod.ini` (a pack part's name such as "Other shit"); the folder name.
The category is yours, else the index's mapped onto the fixed list, else `misc`. The fixed categories:

`cars`, `peds/skins`, `weapons`, `scripts/cleo`, `textures/hd`, `audio`, `maps`, `misc`, then any you add with
`meta set --category` (it is added to the file's `categories`).

| index category | category |
|---|---|
| vehicle, aircraft, bike | cars |
| ped/skin, player model | peds/skins |
| weapon | weapons |
| script (CLEO/.cs) | scripts/cleo |
| timecycle/weather, HUD/UI | textures/hd |
| sound | audio |
| map/interior | maps |
| animation, tool/misc, junk | misc |

## The file format (version 1)

```json
{
 "version": 1,
 "mods": {
  "SKATE_SHIT - Other shit": {"display_name": "Skate park models", "category": "maps", "tags": ["glen-park"],
                              "note": "part 2 of 2", "order": 60}
 },
 "categories": ["My stuff"],
 "profiles": [
  {"name": "Vanilla", "enabled": [], "order": ["Alpha", "Bravo"], "created": "2026-11-28T20:15:00+03:00",
   "updated": "2026-11-28T20:15:00+03:00"}
 ],
 "active": "Vanilla"
}
```

- `mods` is keyed by the folder name exactly as on disk (it is never renamed). Every field is optional: `display_name`
  (string), `category` (string), `tags` (strings), `note` (string), `order` (integer 1..100: the priority the tools last
  wrote for it; a switch / restore that rewrites the priorities updates the mods that have one).
- `profiles` keeps its order (the order to show them in). `enabled`: the folders that are on; `order`: the load order,
  first loads first, the last one wins (an empty `order` leaves the priorities alone). Folder names match without regard
  to case.
- `active`: the name of the profile last switched to, saved or made with `--activate`, or `null`.
- Unknown keys (at the top, in a mod, in a profile) are kept when the tools write the file. Known keys of the wrong type
  are ignored. Written through a temporary file and a rename, so a crash leaves the old file or the new one.
- A file that does not parse is moved aside as `mods_meta.json.corrupt-<time>` and an empty one is used. A file with a
  higher `version` is not written: the command stops with an error.

A snapshot (`mods_snapshots/<id>.json`): `{"version": 1, "id", "time", "reason", "root", "active", "enabled": [folders on],
"order": [load order], "priority": {folder: n}, "meta": <mods_meta.json as it was>}`.

An export (`.json`): `{"format": "sa-mods-meta-export", "version": 1, "exported": "<time>", "meta": <mods_meta.json>}`;
a `.zip` export holds that one document as `mods_meta.json` (import reads only that member). Import also takes a bare
`mods_meta.json`.

## In the game (F5 > Mods > Profile)

The Mods tab has a **Profile: <name>** row (the active profile, or `none`). It opens the page of profiles:

- **Save the mods that are on as a new profile...** (a name in the text form; the mods that are on now, with their load order; it
  becomes the active one),
- one row per profile (`ACTIVE`, `N MISSING` for folders it names that are not installed), which opens its page: **Switch to it**
  (the row says what changes, `3 on, 2 off, 4 move`), **Save the mods that are on into it**, **Rename...**, **Delete** (press twice; the
  mods are not touched),
- **Restore a snapshot**: the snapshots taken before every switch and restore (newest first, the newest 20). Enter puts the switches
  and load order of that moment back; a snapshot of now is taken first, so a restore can be undone too.

It is the same file and the same rules as `tools/mods.py profile ...` and the launcher: `mods_meta.json` beside the mods folder,
`[enabled]` / `[priority]` of `modmanager.ini` (`[allow]` kept), `mods_snapshots/`. The game does not carry a second implementation:
`src/game/sa_modprofiles.*` calls the launcher's C++ model (`launcher/model/mod_meta.cpp`), which `tools/mod_meta_check.py` compares
with the Python tool, and `tools/modprofiles_check.py` runs the game's layer against `tools/mods.py` on one scratch mods folder (same
`modmanager.ini` bytes after a switch, snapshots listed and restored both ways, a file of a newer version never written). After a
switch the loader rescans at once: scripts, sounds, text and models apply now; **a mod with data files** (handling, ide, new model ids)
shows `RESTART` and the Mods tab offers **Restart now**; switching back before restarting clears it. A file from a newer version is
shown read only.

## Stage 2: the launcher

The launcher's Mods page will run the same commands with `--json` (or read and write `mods_meta.json` itself following
the rules above) and needs no new game code: the game keeps reading only `modmanager.ini`.

- The list: `meta list --json` gives `{"result", "command", "root", "meta_file", "active", "categories", "mods": [...],
  "missing": [...]}`; each mod is `{"folder", "display_name", "display_source" ("meta" | "mod.ini" | "index" | "folder"),
  "category", "category_source" ("meta" | "index" | "default"), "tags", "note", "order" (or null), "enabled", "priority",
  "indexed", "status"}` in load order. `missing`: folder names in the file that are not in the mods folder.
- Rename / group: `meta set FOLDER --name / --category / --tag / --note --json` returns the mod as above.
- Profiles: `profile list --json` (`{"active", "profiles": [{"name", "active", "enabled" (count), "missing", "updated"}]}`),
  `profile switch NAME --dry-run --json` for a confirmation dialog (`"changes": [{"folder", "enabled": [old, new],
  "priority": [old, new]}], "missing"`), then without `--dry-run`.
- Undo: `snapshot list --json` (`{"snapshots": [{"id", "time", "reason", "enabled", "active"}]}`, oldest first) and
  `snapshot restore ID`.
- Errors: exit code 1, `error: <message>` on stderr; with `--progress json` also an `@sa {"error": code, "message"}` event.

### What the launcher does (stage 2)

The Mods page (desktop layout) reads and writes `mods_meta.json` itself, in C++ (`launcher/model/mod_meta.cpp`), so the
shipped launcher needs no Python. Same file, same rules as above: path, version 1, unknown keys kept, a newer version
never written (the page shows a warning and turns the profile buttons off), a corrupt file moved aside, a snapshot before
every switch / import / restore (newest 20), `[enabled]` / `[priority]` written as `tools/mods.py` writes them (`[allow]`
kept).

- **Profile bar** (above the search): the profiles (● marks the active one), **New profile** (the mods that are on now,
  made active), and for the picked one **Switch to it** (asks first, with how many mods change), **Save the mods that are
  on**, **Rename**, **Delete** (asks first; the mods are not changed), **Export...** / **Import...** (the system's file
  dialog; `.json` only: a `.zip` export or import is `tools/mods.py`'s). After a switch or an import, **Undo** restores
  the snapshot taken just before it (switches, priorities and the names / profiles of then).
- **Category filter**: the categories some mod has (yours, else the index's, else misc), with counts.
- **The list**: the display name (the fallback order above), the category as a chip, your note before the description.
- **A mod's details**: your category, tags and note, and **Edit name, category and note**: a sheet with the display name
  (empty: the mod's own), the category (one of the list, or a new one), tags (a comma between them) and the note. The
  folder is never renamed.
- The load order stays the **Earlier** / **Later** buttons of the details (`tools/mods.py earlier / later`).
- The phone layout is unchanged apart from the display names, the chips and the notes.

The check: `python3 tools/mod_meta_check.py` runs the C++ model (tests/mod_meta/) and `tools/mods.py` on the same scratch
mods folder and compares what each wrote and reads.
