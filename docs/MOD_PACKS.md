# Mod packs: recipes

The launcher's **Mods > Catalogue** page installs big packs: download the file, choose it, install it. What the page knows about a
pack is a **recipe**: one small JSON file in [`launcher/data/mod_packs/`](../launcher/data/mod_packs/). Anyone can propose one.

| Pack | Its page | Size on the disk | Memory (RAM) |
|---|---|---|---|
| RoSA Project Evolved: HD textures for the whole map | [the author's Patreon](https://www.patreon.com/jessica_natalia/posts/rosa-september-169173678) (version 1.4, September 2026), or the older version on [MixMods](https://www.mixmods.com.br/2023/07/rosa-project-evolved-remaster-texturas-hd/) | 8 to 14 GB, depending on the version | 16 GB |
| True Definitive Edition (20th Anniversary): cars, characters, weapons, menus, sounds, map fixes | [the author's page](https://gist.github.com/Lethality5001/07b3c2ab2e955db2e5dfeb1c9e7a91d6) (the link is under DOWNLOAD, far down) | 3 GB, with RoSA 14 GB | 8 GB, with RoSA 16 GB |

Keep 1 GB of the disk free on top of that, and room for the download itself. With less memory the game keeps fewer HD textures at a
time: you see its own textures for a moment more often.

## The catalogue: single mods

**Mods > Catalogue** is the same thing for one mod: a searchable list, each entry with how much of it works, a link to its page
and the same three steps. An entry is a recipe in [`launcher/data/mods/`](../launcher/data/mods/) with the same keys as a pack's. Only mods somebody ran get an
entry, and the badge comes from its parts. Nothing of a mod is hosted: the player gets the file from the author.
How to prepare one: [MOD_CATALOGUE.md](MOD_CATALOGUE.md).

Open a card to read its known problems, parts that are off at first, and files the launcher skips. **Not tried yet** means the
part has not been tested. When you choose an archive, the card also lists matching folders where available. A mod's full game
archive is identified on the card when the recipe uses it.

## How to install a pack

1. Open the launcher, go to **Mods**, then **Catalogue**, and press the pack's row.
2. Press **Open the author's page** (or **Open the mod's page**) and download the file. Leave it packed.
3. Press **Choose a file...** and pick it, or drop it on the window. An unpacked folder works too.
4. The True Definitive Edition has a switch, **Include RoSA**.
5. Press **Install**. **Cancel** takes away what was half installed.
6. The page lists what was installed and what was left out. Press **Start the game**.

**Any version of RoSA** installs: the one with the folders Exterior, Interior and Cutscene, the 2021 one with everything in one
folder, loose `.txd` files. If the launcher does not know the layout it installs it like any other mod and says what it used.

**RoSA from both:** the True Definitive Edition comes with a copy of RoSA. The launcher keeps one: installing RoSA by itself takes the
place of that copy, and the switch **Include RoSA** starts off when you already have it.

**.7z and .rar files** work like a `.zip`: there is nothing to install. If the page says it cannot open the file, it says why (a
password, one part of several, a damaged download). You can always unpack it yourself and choose the folder.

**What does not work**

- Phones and tablets: nobody has tried these packs there yet. Nothing stops you, but they need a lot of free space (the app copies
  the file before it unpacks it) and memory: the game can become slow or close by itself.
- PC plug-ins (`.asi`, `.dll`, `.exe`, `.cleo`).
- Urbanize works by itself but was not tried with the rest of the big pack, so it is installed switched off. **Details** on the card lists every part.

**Switch parts off, or remove it**

- One part: **Mods > All mods**, the switch on that mod. It counts from the next start of the game.
- All of it: the pack's switch in **Mods > All mods** (a press on the row shows its parts), or **Switch the pack off** and
  **Remove the pack** on its card. On again, the parts that were off before stay off.
- Removed mods go to the folder `mods-removed` next to `mods`. Delete that folder to get the space back.

**When it says no**

| It says | What to do |
|---|---|
| Takes 14 GB and 1 GB to spare. Only ... is free | Free some space, or switch **Include RoSA** off |
| It can't be read | The download did not finish: download it again |
| Can't open it | The line says why. Download it again, or unpack it yourself and choose the folder |
| PARTLY for a part of RoSA (in the mods menu) | Normal: its textures are used, some of its models are not. Version 0.1.1 says NOT SUPPORTED and does not show RoSA's textures: update the game |
| Roads and walls look blurry with HD textures | F2 > Graphics > Quality and speed: set **Texture detail** to 8x or 16x, then raise **Render scale** (this one costs more speed) |
| The game is slow with RoSA on | Switch RoSA off. It takes 10 GB of memory and more; a computer with a lot of memory gives it more |
| The True Definitive Edition closes the game in a casino or a house, shows rocks over Las Venturas, or stops at the full loading bar | Faults of the game before it knew these parts of Proper Fixes; RoSA has no part in them, so switching it off does not help. Update the game |

## What the launcher does

- It opens the page in your browser and you download the file there. We host and copy nothing of a pack: the parts belong to their
  authors, and several forbid it. RoSA's author asks that it is not put into mod packs or posted again.
- A mod of the catalogue that is put in the mods folder's inbox (`_install`) and installed with **Install all** is installed with its entry's
  steps too, so its `leave_off` parts stay off: in the launcher and in a game's own F5 > Mods page (Bully), through one piece of code
  (`mod_packs.cpp` hands its recipes to `launcher/model/mods_native.cpp`, `setPackResolver`).
- **Look in Downloads** compares the names of the files in your Downloads folder. It opens none of them.
- Of a whole PC game folder it installs what is in `modloader/` and `CLEO/` (docs/MODS.md, "A whole PC game folder"). A script set in a
  folder of its own inside `CLEO/` is a part of its own: `leave_off` with the set's name (`Urbanize`) switches its scripts off
  together with its maps and models.

## The page

Every pack is a closed row: its name, its author, how much of it works, and whether it is installed. A press (or Enter) opens the
card, another closes it. A card opens by itself when its file is dropped on the window, and stays open while its install runs. The
last row, **Another pack**, takes any other pack or PC game folder.

1. **Download it**: the button opens the page; its address is written under it.
2. **Choose the file**: a file, a folder, a drop, or **Look in Downloads**. The page says whether it recognised the pack.
3. **Install**, once a file is chosen: what it takes on the disk and what is free, the memory it needs when the computer has less, a
   switch for a part marked `choice`. Then the stages (check the file, check the free space, unpack and sort, put the mods in place,
   finish), MB of MB, "mod 3 of 12", the part's name and **Cancel**, which stays in one place. On Windows Cancel ends the installer
   outright (there is no SIGTERM), so the launcher runs `cleanup` right after it, and again at its first read of the mods when a
   stopped install (a journal or a staging folder) is still there (`python3 tools/launcher_mods_recover_check.py`).
4. **The result**: the mods that were installed, what was left out and why, what is switched off, and what was replaced (kept in
   `mods-removed`). Installing a pack again replaces its older parts; the player's own switches on them stay.

The badge on the card is computed from the parts, never written by hand: **Works** only when every part marked `main` works
and nothing is never installed, **Works in part** when something works but not everything, **Does not work** when nothing does, **Not
tried yet** when nobody has looked.

**GTA Stories** has the same page for Liberty City and Vice City, over its own mods tool (`mods.py`, on Android
`ModStore.java`; `GamePart::ownModsTool`). That tool takes `install FILE` with the id, name and version, `leave_off`, `leave_out` and
`replaces`; it knows no `priority` and no `whole_archive`, so an entry with those is an error
(`python3 games/stories/tools/mods_catalogue_check.py`). There is no **Another pack** row: any other mod is added under **My mods**. Its
list is empty for now ("may_be_empty" in `stories.json`), and the page says so.

**Finding something.** The entries stand in one section per category, by name, with their number; a press on a section's name folds
it, and what was folded stays so (`folded_categories` in `launcher.ini`). The search looks in the name, the authors, the summary, the
category and the older names (`replaces`): several words in any order, capitals and accents do not matter. While something is
searched for every section is open. The filter button opens *Works on this device*, *Installed*, *Not installed* and *Update
available* (one that would change nothing is not offered), the order (*Name* or *Download size*, unknown sizes last) and *Fold all
categories*. With a filter on, a line says how many entries it hides, with **Clear**. An open card stays whatever is filtered. A list
whose entries have no category at all is shown as one plain list in its own order, without the filter button.
The rules are in `launcher/model/catalogue_view.*` (`python3 tools/catalogue_view_check.py`); the page is pressed by
`python3 tools/launcher_catalogue_check.py`, also with a made-up list of 300 entries.

## The format (`format`: 1)

A recipe is data. Any key that is not listed here is refused, as is code, markup, a command or a path in a text. The checker is
`python3 tools/mod_packs.py check` (also run by `python3 tools/mod_packs_check.py`); the file name is `<id>.json`.

| Key | Meaning |
|---|---|
| `format` | `1` |
| `id` | lower-case letters, digits and `-`; written to `mod.ini` of every installed part as `pack_id=` |
| `name`, `version` | shown on the card; written as `pack=` and `pack_version=`. `version` is `null` when any version will do |
| `category` | the section of the page the entry stands in: `vehicles`, `weapons`, `peds`, `maps`, `audio`, `scripts`, `ui`, `missions` (missions, or tools that play or make them), `whole_game` (a total conversion, or a pack that changes most of the game) or `other`; the categories of **My mods** ([MODS.md](MODS.md), "Categories"). Every entry has one. A launcher never refuses an entry for it: without one, or with one it does not know, the entry stands under **Other** |
| `authors` | a list of names |
| `page` | the author's page, `https://` only, a plain host (no user name, no spaces), or `null` while it is not confirmed |
| `page_is` | `author` (when it is left out) or `mod`: what the button calls that page |
| `tag` | a short name (16 characters) shown in a chip on the card, such as `DYOM` (optional) |
| `replaces` | names of mods that are the same thing from another pack: when this install brings one, theirs goes to `mods-removed` (optional) |
| `page_note` | with a `page`: where the download is on it (optional). When `page` is `null`: what to search for |
| `titles` | only in a launcher of several games (GTA Stories: `lcs`, `vcs`): which of them the entry is for (optional; without it all). Its list, a dropped file and an install only know the open game's entries. The ids come from `titles` in the game's `tools/games/<game>.json`; any other launcher's entry with the key is refused. A mod that behaves differently in the two games gets one entry for each |
| `summary`, `credits` | what it is; who owns the parts (`null` when `authors` says it) |
| `download_mb`, `unpacked_mb`, `min_memory_mb` | whole numbers, or `null` when not known. Never a guess. `unpacked_mb` is what is written here, without the parts that are a `choice` |
| `recognise` | how to tell the file: `layout` (`game_folder`, `any`, or `single`: the file holds this mod and nothing else, in whatever folders), `folder_names` (lower-case; parts of the names of the folders inside `modloader/`; for `single` whole words in any folder or file name), `min_names` (how many must be found), `file_names` (lower-case; words in the downloaded file's name, for "Look in Downloads" and a second chance), `size_mb_min` / `size_mb_max` or `null`, `inside` (lower-case paths of files in the archive: all present is a sure match). Names inside the archive, never a hash alone: versions change |
| `platforms` | `windows`, `macos`, `linux`, `android`, `ios`: `works`, `works_in_part`, `not_yet`, `untested` or `limited` (phones: the memory and space limit is shown instead of a promise) |
| `parts` | one line each: `match` (a part's name, matched in the folder names; `null` for everything else), `main` (does the pack stand or fall with it), `status` (`works`, `partly`, `not_yet`, `untested`), `leave_off` (installed but switched off at first), `priority` (0 to 100, load order), `note` (one short sentence about what is missing, or `null`: the page lists such parts by name under their status), `choice` (`true`: a part of many gigabytes the player can leave out on the page; needs `unpacked_mb`, what it takes on the disk; `memory_mb` is the memory a computer should have for it). A choice starts on where there is room for it, else off. `alternative` (`true`: another version of the mod, as a slower or faster clock, that works but only one at a time; it is installed left off, and the player switches versions on the mod's page. `only_with` (the name of another mod: the part is an add-on for use beside it): it is `leave_off` and not `main`, its status is `works` or `untested`, and the card lists it as "Works, only with ...". An older launcher that does not know the key reads the entry all the same and shows the part's status and `note`, so it needs no `needs_launcher` |
| `never_installed` | `what` and `note`: what is never installed (plug-ins) |
| `known_issues` | short lines about what is wrong, shown on the card (optional) |
| `steps` | fixed things the launcher does (optional): `{"do": "leave_out", "file": "name"}`, `{"do": "whole_archive"}` (the pack's own whole-game archive, a PC `gta3.img`, is used: `img_full=1` in every part; for a pack that ships its fixes inside it; with `"part": "text"` only in the parts whose name holds the text) ([MOD_CATALOGUE.md](MOD_CATALOGUE.md)) |
| `performance_note` | one sentence or `null` |
| `source` | where the statuses come from |

Rules the checker enforces: a part that is `not_yet` and has a `match` must be `leave_off`; a part that `works` is not, unless it is an `alternative` or has `only_with`; a pack with a part that does not
work is never "Works" (an add-on that is `leave_off` does not count when it is `untested`, or when it is `not_yet` and `known_issues` says what is missing: it keeps its own mark); at least one folder name or file name to recognise it by; links https only.

**Statuses come from [MOD_INDEX.md](MOD_INDEX.md)** ("Packs"). When a part is fixed, change its one line (`status`, and
`leave_off` to `false`), update MOD_INDEX, and run `python3 tools/mod_packs.py header` to refresh the launcher's copy
(`launcher/model/mod_packs_data.h`). To propose a new pack: add `<id>.json`, run the two checks, and open an issue or a pull
request with what you tested (platform, build, what loaded, what did not).

## For tools

`python3 tools/mods.py install FILE --pack-id ID --pack-name NAME --pack-version V [--leave-off PART]... [--priority PART=N]... [--skip PART]... [--replace NAME]...`
installs with the recipe's side of it (`python3 tools/mod_packs.py args ID` prints the flags); `remove-pack ID_OR_NAME` moves a
whole pack away; `cleanup` undoes a stopped install. With `--progress json` the install prints `@sa` events: `stage` (`check`,
`space`, `unpack`, `sort`, `finish`) and `progress` with `bytes_done`, `bytes_total`, `mods_done`, `mods_total`, `mod`.
`python3 tools/launcher_packs_check.py` presses the page's buttons in a hidden launcher with a made-up pack that holds an `.img` over
1 GB (both installers: install, the RoSA switch, a small computer, a full disk, Cancel in the middle), and with RoSA by itself in
every shape it comes in.
`python3 tools/mods_pack_check.py` tests all of it with made-up packs (a full disk, a cancel in the middle, a broken zip, paths
that escape, installing twice, an update).

## The online list (Refresh catalogue)

Mods > Catalogue has a refresh button (**Refresh catalogue**). It fetches the game's published list, so a new entry reaches
players without a new release. Each game has its own, in its own public repository:

| Game | The file (`site` in `tools/games/<game>.json`) | Where the launcher reads it |
|---|---|---|
| San Andreas | `site/catalogue.json` | the website, `https://batinium.github.io/gta-sa-ps2-recompiled/catalogue.json` |
| Bully | `catalogue.json` | `https://raw.githubusercontent.com/batinium/bully-ps2-recompiled/main/games/bully/catalogue.json` |
| GTA Stories | `catalogue.json` | `https://raw.githubusercontent.com/batinium/gta-stories-recompiled/main/games/stories/catalogue.json` |

To add or change an entry (the full guide for a single mod: [MOD_CATALOGUE.md](MOD_CATALOGUE.md); another game than San
Andreas: its own folder, and `--game bully` or `--game stories` behind the command):

1. Add or edit the JSON file in `launcher/data/mods/` (one mod) or `launcher/data/mod_packs/` (a pack).
2. `python3 tools/mod_packs.py publish` (checks the recipes, writes the published list, with a new serial when an entry changed, and
   the launcher's built-in copy).
3. Commit, and push the public repository. San Andreas' site workflow publishes the file; the others are live with the push (GitHub
   may hand out the older file for about five minutes).

The launcher uses a fetched list only when its serial is higher than the built-in one. It then replaces the built-in list, so a
removed entry disappears too. `"game"` in the list says whose it is (`sa`, `bully`, `stories`): a launcher refuses another game's
list. Only San Andreas' launcher also takes a list without the key, as its older lists are; its launchers up to 0.1.3 do not look at it.
GTA Stories' list has no entry yet (`"recipes": []`, allowed by `may_be_empty` in its `stories.json`): the page says "Nothing here yet", and the
first entry that is published appears with the next press. When the file is not there (404), the page says that there is no newer
list and keeps the one it has. An entry it cannot read (written for a newer launcher) keeps the built-in version. New install
behaviour still needs a release: the list is data only.
