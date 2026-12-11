# Saves: bring yours in, take them out

The game keeps its saves on a virtual PS2 memory card, a plain folder per card in the game's data folder. The launcher's
**Saves** page (every platform: Mac, Windows, Linux, Android, iPhone / iPad) imports a PS2 save into it and exports one save or the
whole card. It is one C++ implementation (`launcher/model/saves_native.cpp`), so a phone does the same as a computer.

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
- a **.zip** of any of those (macOS `__MACOSX` junk and unsafe paths are skipped / refused);
- a **PS2 memory card image** (PCSX2's `Mcd001.ps2`, with or without the spare bytes): the game's folder is read out of
  the card's file system. Other games' folders on the card are left alone. A card that was never formatted (all `FF`) is
  refused with that reason.

Only the game's own files are copied (the saves, `icon.sys`, icons, `GALLERY.DAT`, the folder's data file): a file in the
source that is none of those is ignored, and a file in a folder of the card that already exists is kept as it is.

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

## Export

| What | Button | File | Holds | Opens in |
|---|---|---|---|---|
| the whole card, as a folder | **Export my saves (zip)** | `GTASA-saves-<date>.zip` | `BASLUS-20946GTA50000/` with every file of the folder and `.ps2x-order` | this launcher on any platform (import it again) |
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
- `.cbs`, `.xps`, `.sps`, `.npo` and other cheat-device containers; PS1 / PS3 saves.
- A memory card image **with the spare bytes** (the 8.65 MB form with error-correction bytes after each page) is read, never
  written: PCSX2 takes the raw 8 MB form.
- PC saves (see above).
- The card image and the .psu were checked with a second, independent reader (`tools/ps2card_parse.py`; `tools/ps2max_parse.py` for .max) and by importing
  them again, not by opening them in PCSX2 or on a console.

## Checks

`python3 tools/saves_native_check.py` (the import / export / backup / restore on scratch folders, a made-up memory card image
included, the .psu and memory card image writers read back by `tools/ps2card_parse.py` and imported again, and that
`tools/backup.py` reads and restores the launcher's backups and the other way round) and
`python3 tools/saves_launcher_check.py` (the buttons in the real launcher). Neither uses game data.
