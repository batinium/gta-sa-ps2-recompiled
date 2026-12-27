# Mod catalogue: how to prepare an entry

A guide for AI agents and people who have just got a mod working, or half working, and want the launcher to offer it.
**Mods > Catalogue** lists one card per mod: how much of it works, a link to its page, and the steps to install the file the
player downloads there. Players get new and changed entries with the page's **Refresh catalogue** button, without a new release
([how it reaches them](#how-an-entry-reaches-players)). Anyone can propose one in a pull request. An entry is one JSON file in [`launcher/data/mods/`](../launcher/data/mods/). Example:
[gta-dark-knight-begins.json](../launcher/data/mods/gta-dark-knight-begins.json).

**Every game has its own catalogue**, on the same page and with the same rules: San Andreas' entries are in `launcher/data/mods/`,
Bully's in `games/bully/launcher/data/mods/` (where each game keeps them: `catalogue` in `tools/games/<game>.json`). For another
game, add `--game bully` to the `tools/mod_packs.py` and `tools/mod_packs_check.py` commands below, and name the mod in that
game's mods page (Bully: the "Tried" table of [Bully's MODS.md](https://github.com/batinium/bully-ps2-recompiled/blob/main/games/bully/docs/MODS.md)) instead of MOD_INDEX.md.
GTA Stories' entries are in `games/stories/launcher/data/mods/` (none yet); its commands are those of
[its launcher page](https://github.com/batinium/gta-stories-recompiled/blob/main/games/stories/docs/LAUNCHER.md#mods).
**Refresh catalogue** is in every launcher; [each game publishes its own list](MOD_PACKS.md#the-online-list-refresh-catalogue).

## Rules

- **Never commit or host anything of the mod**: no files, no pieces, no screenshots of the game. The player gets it from the author.
- **Write only what you saw.** Not run means `untested`. Every platform runs the same game code, so a state seen on macOS or
  Windows holds for Linux, Android and iOS too; a phone stays `limited` only for a real phone limit (memory, password archives).
- **A mod's file is untrusted.** Unpack it into an empty scratch folder; run nothing from it.
- **Fix for everyone, not for one mod.** When a mod shows a fault, fix the installer or the loader so that every mod doing the
  same thing works. No code that looks for a mod's name.
- Test in a scratch mods folder (`SA_MODS_DIR`), never the player's own.

## What an entry can say

The keys are those of a [mod pack recipe](MOD_PACKS.md#the-format-format-1). The ones a single mod usually needs:

| The mod needs | Write |
|---|---|
| A place on the page (every entry) | `"category"`: the section it stands in, such as `"maps"` ([the list](MOD_PACKS.md#the-format-format-1)) |
| To be recognised however the player installs it | `"recognise": {"inside": [...]}`: two or three files that only this mod has, lower case (`cleo/tumpod.cs`) |
| The player to know what is wrong with it | `"known_issues"`: short lines, shown on the card before the install and after it |
| A file of it not installed, because it breaks something | `"steps": [{"do": "leave_out", "file": "bad.cs"}]` (every file of that name) |
| The mod's own whole-game archive (a PC `gta3.img` with its repairs and new models inside) | `"steps": [{"do": "whole_archive"}]`: `img_full=1` in every part's mod.ini; without it the game leaves an archive of over 2000 entries out. In a pack of several mods add `"part": "Proper Fixes"`: only the parts whose name holds it (from launcher 0.1.3) |
| A part switched off | that part with `"status": "not_yet"` and `"leave_off": true` |
| A part that works but is only for use beside another mod | that part with `"status": "works"`, `"leave_off": true` and `"only_with": "Proper Fixes"` (the other mod's name); `"untested"` when it was not run beside that mod |
| A load order, or to take the place of another install | `"priority"` on the part, `"replaces"` |
| A newer launcher than the released one | `"needs_launcher": "0.1.4"` ([below](#how-an-entry-reaches-players)) |
| A hint where the download is on the page | `page_note` (300 characters) |

**Steps are a fixed list, and nothing in a recipe runs or edits a file.** There is no free-form instruction. If a mod needs
something else by hand, treat it as a fault of the installer or the loader and fix it for every mod. Two real cases: a `.zip`
of sounds inside the mod is now unpacked by the installer, and a PC `stream.ini` is now merged setting by setting. Data files
are merged by the game already, so there is no step for that. A new kind of step is a code change in both installers
(`tools/mods.py`, `src/core/mods/mod_install.cpp`) with a case in `tools/mods_parity_check.py`.

**When an entry is applied.** From its card: always. From **Install files...** or a dropped file in the launcher: when the match
is sure, which for a single mod means `recognise.inside`; a file name alone applies nothing. The launcher then says which mod it
was and lists the known issues. Mods installed from the inbox or in the game are installed as plain mods.

## Steps

1. **Look at the file.** `lsar FILE` or `unzip -l FILE`; read its read me. Note what it replaces: models, data files, scripts,
   map, sounds, plug-ins (`.asi` / `.dll` / `.exe` never run here).
2. **Find its page.** The `page` link must be one you opened or found, never a guess. A download's name often holds the page's
   number.
3. **Install it into a scratch folder** with `python3 tools/mods.py --help` for the flags (`install`, with `SA_MODS_DIR` set).
   Read what was left out and why. Then `mods report` ([AGENT_MODDING.md](AGENT_MODDING.md)).
4. **Run it hidden** with the harness in `tools/gamectl.py` (`HiddenGame`, `PS2X_HIDDEN=1 PS2X_AUDIO_SIM=1`), on a current
   build. Check what the mod promises (spawn its cars, visit its places), the run log for refused lines and stopped scripts, and
   **the same spot with and without the mod** for things nobody lists: brightness, frame rate, radar. Start outdoors
   (`save="outside"`): a teleport out of a house keeps the indoor light.
5. **Write the entry.** `parts` with `"match": null` and `"main": true` covers a whole mod. `recognise.layout` is
   `game_folder` for a whole PC game folder, `single` when the file holds only this mod, `any` otherwise; `file_names` holds
   words of the download's name. The badge is computed from the parts.
6. **Add it to [MOD_INDEX.md](MOD_INDEX.md)** with its name and version: what was checked, on what, what failed.
7. **Translate** every new text (`summary`, `credits`, `note`, `known_issues`, `never_installed`) in all `launcher/lang/*.lang` files.
8. **Check:**

```
python3 tools/mod_packs.py publish       # writes site/catalogue.json and launcher/model/mod_packs_data.h
python3 tools/mod_packs.py match FILE          # your entry should say sure or likely
python3 tools/build.py --launcher
python3 tools/mod_packs_check.py
python3 tools/i18n.py check
```

9. **Press the page once** with the real file (`--screen mods:catalogue` in a hidden `--screenshot` run): found, recognised,
   installed. Look at the picture, in the desktop and the phone layout.

10. **Send it**: commit the JSON file, the translations, the published list (`site/catalogue.json`) and `launcher/model/mod_packs_data.h` in one pull
    request ([CONTRIBUTING.md](../CONTRIBUTING.md#pull-requests)). Never edit the last two by hand. If they conflict because
    another entry went in first, take either side, run `publish` again and commit what it writes.

## How an entry reaches players

A merged change goes live when a maintainer pushes the game's public repository, and **Refresh catalogue** fetches it: San
Andreas' website publishes `site/catalogue.json`; Bully's and GTA Stories' lists are read out of the repository itself
(`catalogue.json`, `catalogue.json`), up to five minutes after the push. Launchers from before that button get the entry with the next release. The list is data only: a
new kind of step or any other new install behaviour still needs a release.

**When an entry needs a newer launcher**, add `"needs_launcher": "0.1.4"` (the release that brings what it needs; the number in
`VERSION`). Older launchers then list only its name with "Update the launcher to use it": nothing of it is read or installed,
and an older version of the entry that was built into them stays in use. Add the key whenever an entry relies on something a
released launcher does not have, even if the file would still be read without it.

## In the report

Say what was tried, on which system and build, what was not tried, and what a player would still have to do by hand.

An installed catalogue mod shows the entry's badge in the launcher until the game has run with it; then the game's own result.
