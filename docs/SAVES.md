# Saves: bring yours in, take them out

The game keeps its saves on a virtual PS2 memory card, a plain folder per card in the game's data folder. The launcher's
**Saves** page (every platform: Mac, Windows, Linux, Android, iPhone / iPad) imports a PS2 save into it and exports one save or the
whole card. It is one C++ implementation (`launcher/model/saves_native.cpp`), so a phone does the same as a computer.

## Where the saves are

| Platform | The card (`mc0/BASLUS-20946GTA50000/`) is in |
|---|---|
| macOS | `~/Library/Application Support/GTASARecomp/SA/` |
| Windows | `%LOCALAPPDATA%\GTASARecomp\SA\` |
| Linux | `$XDG_DATA_HOME/GTASARecomp/SA/` (`~/.local/share/...`) |
| Android | the app's private `files/userdata/` |
| iPhone / iPad | `Library/Application Support/GTASARecomp/SA/` in the app's container |

On a computer set up from a release download, the card is in `data/` of the data home instead: `~/Library/Application Support/GTASARecompiled/data/`,
`%LOCALAPPDATA%\GTASARecompiled\data\` or `~/.local/share/gta-sa-recompiled/data/` ([The data home](LAUNCHER.md#the-data-home)). The folders in
the table are for a git clone and for older setups.

Multiplayer's free roam ([MULTIPLAYER.md](MULTIPLAYER.md#free-roam)) has a card of its own beside it, `mc0_freeroam/`, with the same folder in it. Single
player never reads it, and free roam never reads `mc0/`. A backup holds both; the launcher's list, import and export are for `mc0/` only.

`SA_DATA_DIR` moves it. Backups are `backups/saves-<date>.zip` next to `mc0/`.

## Quick saves and autosaves

(Bully has the same, with the same keys and page: [Bully's SAVES.md](https://github.com/batinium/bully-ps2-recompiled/blob/main/games/bully/docs/SAVES.md).)

Beside your eight saves the game keeps files of its own in `mc0/quicksaves/`: the three newest **quick saves** (F6, Select + L3 on a pad, or
F2 > Saves) and the three newest **autosaves** (every 10 minutes of play and after a mission you finish; Gameplay > Missions and saves). They never use or
replace one of the eight, and the game's own load screen does not show them. They are in F2 > Saves (also F5 > Saves), newest first, with the place, the date,
the last mission and the time played; press one twice to load it. F7 twice loads the newest quick save. The launcher's Saves page lists them too:
**Export** gives a plain save file that the import takes, **Delete** asks first. A backup and *Export my saves (zip)* hold them all; importing that
zip (or a memory card folder) puts the three newest of each kind beside those that are there, in none of the eight slots. A single exported one,
a .psu and a memory card image go the game's own way: they know only the eight slots.

**Your own eight saves** are on the same page: under *Load* after the quick saves, and under *Save in one of your eight slots*. A slot that is in
use asks for a second press and is then replaced; the file has the name the game gives it, so the pause menu and the save disks show it as usual.
It saves where you stand, at the same moments as a quick save.

**Try a mission again.** When you come within 30 m of a mission letter on the map, the game quietly keeps one more save, *Before the mission*
(Gameplay > Missions and saves > Save before a mission; on). If the mission then fails, a small card asks once CJ is free again: tap or click *Try again*, press **Y** (or Enter, or F7), or D-pad
right on a pad; **N** or Backspace (D-pad left) says no. While the card is up those keys are the card's, not the game's. It goes by itself after 10 seconds; the save stays in F2 > Saves, and F7 twice still loads it. You are back near the letter with the weapons, health and money you had, and in the car you sat in when that save was made (see "What comes back" below). The next letter you come near
replaces it, so load it before you drive back. At the icon of a driving, flying, bike or boat school it does the same (*Before the flying school*), and the
card comes when CJ dies in a test. Missions without a letter or icon (phone calls, side jobs) have no such save, and after some
long drives the game offers to skip them the second time: that offer is not in the save from before.

At the start the game still loads the newest of *your* saves. When a quick save or autosave is newer, a line says so; nothing is loaded instead.

**When.** Only on foot or in a car or on a bike on the road. Not during a mission, side job, cutscene or gang war, in the air, in water, in a
plane, boat or train, inside a building, or while CJ is dying or arrested: the quick save says why, the autosave waits. In a multiplayer game
none of this saves or loads (free roam's save disks work as always). A mod's game script and multiplayer's free roam have cards of their own, and so quick saves of their own.

**What comes back** is what the game's own save holds: place, health, armour, weapons and ammunition, money, clothes, stars, clock, weather,
garages, map markers, territories, statistics and every script; and what we add: the way CJ faces, and the car you sit in when you
drive it (not as a passenger): the same model, where and how it stood, colours, paintjob, mod shop parts, nitro, health and dirt. After the load a moment
passes while the world around CJ comes in, then the car is created there and CJ sits in it, not stopped by a police officer's eye (it is
yours). The car is kept next to the save (in the quick save's own file; for one of your eight slots in `quicksaves/slotN.car`, which a save the game later
writes over that slot does not get), and a car that cannot be put back (a model that does not load) leaves CJ on foot where it was, as before.
It stands still: its speed is not kept. `SA_QUICKSAVE_CAR=0` turns it off. **What does not**: other cars and people, and what mod scripts of CLEO and Lua keep for themselves. Saving in a house also lets six hours
pass and heals CJ; a quick save does neither.

**How.** The game's save function (0x88D900) runs on its own, without the save screen: about a millisecond between two frames. What it would
write to the card is taken instead and written by another thread: a new file, complete, then given its name, and only then the oldest goes.
A crash or a full disk costs that one save and no other. The file is the 202,752 bytes the game wrote, unchanged, with a few lines of text behind
them (`src/util/quicksave_file.h`). A load sets what the pause menu's *Load* sets and hands the game the file's bytes. It works in the middle of a mission or its
cutscene too; only while the picture is black it is refused, and one asked for while a cutscene still loads its people waits for them. Achievements: these are the
game's own saves, and only casual mode exists here, which allows them.

## What can be imported

**Import a PS2 or PC save** takes any of these; **Import a save folder** takes a folder. One button for every kind:
the launcher looks at what the file is, not at its name.

- a **PS2 save file** of the USA version: `1  Into the Country.b`, 202,752 bytes starting with `BLOCK` and the game's
  version word. **PC saves (`GTASAsf8.b`) cannot be used yet**: they have the same size and header, but another version word and
  other block layouts, and the game answers them with "Save game is not compatible with this version". They are refused with
  that reason, as are saves of other releases. The import has one place a PC-to-PS2 converter plugs in (`convertPcSave` in
  `saves_native.cpp`); until it exists the answer stays the refusal;
- the **save folder** of an emulator or of this game (`BASLUS-20946GTA50000`: `icon.sys`, the `.icn` icons, `GALLERY.DAT`,
  the `.b` files, `.ps2x-order`), or the whole `mc0` folder, or a folder holding one;
- a **.psu** file (the EMS / PSU format of PS2 save tools such as mymc and uLaunchELF: the save folder in one file). Only a
  folder of this game is taken; a .psu of another game is refused;
- a **.max** file (PS2 Max Drive / Action Replay Max, "Ps2PowerSave", LZARI-compressed): read, never written. Same rule as
  .psu: only this game's folder. Tried on two real community files;
- a **.cbs** file (CodeBreaker's save format: the folder's files packed with zlib and scrambled with CodeBreaker's fixed RC4
  table): read, never written. Same rule: only this game's folder. Tried on one real community file (Bully's);
- a **.psv** file (a PS2 save exported from a PlayStation 3's virtual memory card), **in GTA Stories only**: San Andreas and Bully do
  not take it until a real one was read (`psvSaves` in `launcher/core/game.h`). Read, never written; its signature is not checked.
  Same rule: only this game's folder; a PS1 save is refused. So is a damaged or cut file, one with two files of the same name,
  and one with a name no card can have (`../`, `/`, `\`, longer than 31 letters):
  nothing is written then. Tried on made-up files only;
- a **.zip** of any of those (macOS `__MACOSX` junk and unsafe paths are skipped / refused);
- a **PS2 memory card image** (PCSX2's `Mcd001.ps2`, with or without the spare bytes): the game's folder is read out of
  the card's file system. Other games' folders on the card are left alone. A card that was never formatted (all `FF`) is
  refused with that reason.

Only the game's own files are copied (the saves, `icon.sys`, icons, `GALLERY.DAT`, the folder's data file): a file in the
source that is none of those is ignored, and a file in a folder of the card that already exists is kept as it is.

A single save comes without the icons. The game makes them when you save the next time, and your imported save stays.

## Both games in one file (GTA Stories)

A launcher with several games (GTA Stories) has two more buttons, **Back up both games** and **Restore both games**. The file is a
.zip with `lcs/mc0/...` and `vcs/mc0/...` as on the disk, quick saves too: the form the old GTA Stories phone app (up to 0.3.4) wrote, so its
files can be restored. A restore replaces the folders that are in the file and leaves all others. It backs up each game's saves first
(`before-restore-<date>`, on that game's Saves page) and changes nothing when the file is damaged or a backup fails.

## PC saves

A PC save (`GTASAsf8.b`, Windows or Mac, version 1.0 US) cannot be imported yet, and the converter says so instead of
guessing. Both games write the same 202,752-byte file of 28 `BLOCK` blocks with a byte-sum checksum, but they differ in
the places that carry your progress:

- the version word (PC `0x35DA8175`, PS2 `0x641DDC4C`) and the header block (PC 317 bytes, PS2 333);
- the story script: each release has its own `main.scm`, so the global variables (mission progress, unlocks, property
  flags) sit at other offsets (43,808 bytes of variables on PC, 43,768 on the PS2) and the running script threads point
  into different code;
- the streaming block (PC 26,321 bytes, PS2 20,011) and four more blocks of another size (the object / pickup data,
  one of the ped-type tables, two of the late blocks). The other blocks have the same size but are not known to hold
  the same fields, and some contain pool handles that depend on the script.

Converting only the parts that map (money, stats, clothes, time) into a PS2 save would give a game whose story flags
and script threads do not match its stats, so nothing is written until the story state can be converted and checked in
the game. `launcher/model/save_convert.{h,cpp}` holds the shared code (`inspect`, the checksum, `pcToPs2`, `ps2ToPc`);
today both converters return a report that says what the save holds and why it was refused. `python3 tools/save_probe.py
SAVE.b [OTHER.b]` dumps the blocks of one save or compares a PC and a PS2 save, and `python3 tools/save_convert_check.py`
checks the recognition and the refusals on made-up saves.

## What the import does to the card

1. Every save is checked (size, header, version word). Anything that is not a save is listed in the answer and left out.
2. If the card has anything on it, it is **backed up first** (`backups/before-import-<date>.zip`, restorable on the same
   page). Nothing on the card is overwritten: a save already there (same bytes) is skipped, a new one goes into a **free
   slot**. A save from `1  Title.b` or `GTASAsf3.b` keeps its number when that slot is free; the file is named
   `<slot>  <last mission passed>.b` the way the game names its own. There are 8 slots; with all taken the import stops with a
   message and the card is untouched.
3. `.ps2x-order` is written (the card's listing order; `MemoryCard.cpp` reads it, `docs/PS2RECOMP_PATCHES.md`): the folder's
   icon files, the data file, the saves by slot, `GALLERY.DAT`.
4. The Saves page says what was imported, what was already there and where the backup is.

A save is not checked beyond that: the game itself accepts or refuses it when loading. The import button is off while the
game runs (it keeps the card open).

## Time played

Time played is cumulative for each game, with Liberty City Stories and Vice City Stories tracked separately. The game
uses a monotonic clock from game initialization until shutdown. Pauses and time in the background count while the game
process is alive. Launcher, setup and hidden test runs do not count. The game saves a checkpoint about every 30 seconds,
so an abrupt stop can lose the last interval. The launcher shows the total on Home and the Saves page.

On desktop the checkpoints live under `metadata/playtime/<title-id>` in the standard user-data folder. That folder is
`%LOCALAPPDATA%/GTASARecompiled` on Windows, `~/Library/Application Support/GTASARecompiled` on macOS, and
`$XDG_DATA_HOME/gta-sa-recompiled` (or `~/.local/share/gta-sa-recompiled`) on Linux. This location is independent of
the installation, build and selected game-data folders. On phones they live under `metadata/playtime/<title-id>` in the
app's private game-data folder. An older
`playtime.json` beside the memory cards is adopted once. Save exports carry the total, and imports keep the larger
time without adding it twice. This is local time and does not sync with Steam or RetroAchievements. Each save also
keeps the game's own playing-time statistics.

## Export

| What | Button | File | Holds | Opens in |
|---|---|---|---|---|
| the whole card, as a folder | **Export my saves (zip)** | `GTASA-saves-<date>.zip` | `BASLUS-20946GTA50000/` with every file of the folder and `.ps2x-order`, and `quicksaves/` with the quick saves and autosaves | this launcher on any platform (import it again) |
| the whole card, as a card | **Export as a memory card image (.ps2)** | `GTASA-memory-card-<date>.ps2` | a formatted 8 MB PS2 memory card (8,388,608 bytes, 512-byte pages, the raw form) with the game's folder: icons, data file, every save, the gallery | meant for PCSX2 (it takes the raw 8 MB form as a memory card file) and mymc-style tools; this launcher's import reads it back |
| one save, as a folder | **Export** on the save's row, **As a zip (the save folder)** | `GTASA-save-<slot>_<title>-<date>.zip` | `BASLUS-20946GTA50000/` with `icon.sys`, the icon files, the data file and that one save, and `.ps2x-order` | this launcher on any platform |
| one save, as a file | **Export** on the save's row, **As a .psu file** | `GTASA-save-<slot>_<title>-<date>.psu` | the same files in one EMS / PSU file: 512-byte directory entries (the folder, `.`, `..`, each file), each file's bytes padded to a multiple of 1024 | PS2 save tools (mymc, uLaunchELF, PS2 Save Builder ...), this launcher's import |

A computer asks for the folder to put the file in; a phone shows its share sheet (Android: `files/share/`). The row's
**Export** button opens the two formats under the row. The gallery (`GALLERY.DAT`) is part of the whole-card exports only. Importing
any of these, on any platform, gives the same saves back, byte for byte (the card image and the zips in the same order).

A name on a PS2 card is at most 31 characters. The game's own file names (`<slot>  <last mission>.b`) are inside that; a
file that is not (put there by hand) stops a .psu or card image export, with the name in the message.

### What is NOT supported

- **Writing `.max`**: reading works (the LZARI decoder was compared with an independent Python one on real files), but writing
  needs a compressor and the header's CRC, neither of which could be checked against a second implementation here. Export a
  .psu instead.
- **Writing `.cbs`**: export a .psu instead.
- `.xps`, `.sps`, `.npo` and other cheat-device containers; PS1 saves, saves of PS3 games.
- A memory card image **with the spare bytes** (the 8.65 MB form with error-correction bytes after each page) is read, never
  written: PCSX2 takes the raw 8 MB form.
- PC saves (see above).
- The card image and the .psu were checked with a second, independent reader (`tools/ps2card_parse.py`; `tools/ps2max_parse.py` for .max, `tools/ps2cbs_parse.py` for .cbs) and by importing
  them again, not by opening them in PCSX2 or on a console.

### Another game's card

A launcher for another game uses the same code with its own folder (`savesnative::CardGame`, filled from `launcher/core/game.h`). Bully's save files belong together, so
an import replaces the folder and there is no export of one. GTA Stories: [LAUNCHER.md](https://github.com/batinium/gta-stories-recompiled/blob/main/games/stories/docs/LAUNCHER.md) "Saves in and out".

## Checks

`python3 tools/saves_native_check.py` (the import / export / backup / restore on scratch folders, a made-up memory card image
included, the .psu and memory card image writers read back by `tools/ps2card_parse.py` and imported again, and that
`tools/backup.py` reads and restores the launcher's backups and the other way round) and
`python3 tools/saves_launcher_check.py` (the buttons in the real launcher). Neither uses game data.

`python3 tools/quicksave_check.py` (the quick saves' files: rotation, damaged and foreign saves, half a file, a disk that cannot be written) and,
with a game and a disc, `python3 tools/quicksave_live.py` (hidden runs: 14 places and states saved and loaded, refusals, playing on, autosaves, the process
ended while it saves).
