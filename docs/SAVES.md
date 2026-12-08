# Saves: bring yours in, take them out

The game keeps its saves on a virtual PS2 memory card, a plain folder per card in the game's data folder. The launcher's
**Saves** page (every platform: Mac, Windows, Linux, Android, iPhone / iPad) imports a PS2 save into it and exports the card
as a zip. It is one C++ implementation (`launcher/model/saves_native.cpp`), so a phone does the same as a computer.

## Where the saves are

| Platform | The card (`mc0/BASLUS-20946GTA50000/`) is in |
|---|---|
| macOS | `~/Library/Application Support/GTASARecomp/SA/` (or `data/` of the data home, `docs/LAUNCHER.md` "The data home") |
| Windows | `%LOCALAPPDATA%\GTASARecomp\SA\` |
| Linux | `$XDG_DATA_HOME/GTASARecomp/SA/` (`~/.local/share/...`) |
| Android | the app's private `files/userdata/` |
| iPhone / iPad | `Library/Application Support/GTASARecomp/SA/` in the app's container |

`SA_DATA_DIR` moves it. Backups are `backups/saves-<date>.zip` next to `mc0/`.

## What can be imported

**Import a save file** takes any of these; **Import a save folder** takes a folder.

- a **PS2 save file** of the USA version: `1  Into the Country.b`, 202,752 bytes starting with `BLOCK` and the game's
  version word. **PC saves (`GTASAsf8.b`) cannot be used**: they have the same size and header, but another version word and
  other block layouts, and the game answers them with "Save game is not compatible with this version". They are refused with
  that reason, as are saves of other releases;
- the **save folder** of an emulator or of this game (`BASLUS-20946GTA50000`: `icon.sys`, the `.icn` icons, `GALLERY.DAT`,
  the `.b` files, `.ps2x-order`), or the whole `mc0` folder, or a folder holding one;
- a **.zip** of any of those (macOS `__MACOSX` junk and unsafe paths are skipped / refused);
- a **PS2 memory card image** (PCSX2's `Mcd001.ps2`, with or without the spare bytes): the game's folder is read out of
  the card's file system. Other games' folders on the card are left alone. A card that was never formatted (all `FF`) is
  refused with that reason.

Only the game's own files are copied (the saves, `icon.sys`, icons, `GALLERY.DAT`, the folder's data file): a file in the
source that is none of those is ignored, and a file in a folder of the card that already exists is kept as it is.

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

## Export

**Export my saves (zip)** writes `GTASA-saves-<date>.zip` holding `BASLUS-20946GTA50000/` with every file of the folder and
`.ps2x-order`. A computer asks for the folder to put it in; a phone shows its share sheet (Android: `files/share/`).
Importing that zip, on any platform, gives the same saves back in the same order.

## Checks

`python3 tools/saves_native_check.py` (the import / export / backup / restore on scratch folders, a made-up memory card image
included, and that `tools/backup.py` reads and restores the launcher's backups and the other way round) and
`python3 tools/saves_launcher_check.py` (the buttons in the real launcher). Neither uses game data.
