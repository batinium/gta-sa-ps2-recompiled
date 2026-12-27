# Mods: files and scripts from a folder

> **PC mods work here experimentally.** They run through a compatibility layer, so some work, some only in part, some not
> (`.asi` / `.dll` plug-ins never run). If one doesn't work, report it as a GitHub issue with a report attached
> (`docs/REPORTING.md`); to ask for a feature that replaces a plug-in, open an issue too. What was tried: `MODS_COMPAT.md`.
>
> **Making, porting or sharing a mod?** [MODS_PORTING.md](MODS_PORTING.md) (a PC mod to this game), [MODS_SUBMIT.md](MODS_SUBMIT.md)
> (offering a mod to the community catalog), [AGENT_MODDING.md](AGENT_MODDING.md) (a short map for an AI assistant helping you).

Put a mod in a folder under `mods/` and it works: no install step, no archive editing. Files in a mod folder take the place of
files on the disc image, matched by name; text data files from several mods are merged line by line; Lua scripts in a mod run
inside the game. Nothing is changed on the disc and nothing happens without such files. Models and textures may be
**PS2-format** files (a PS2 `infernus.dff` / `.txd`, loaded by the game) or **PC-format** ones (the `.dff` / `.txd` PC mods
ship), which the host draws in place of the disc's model (see "PC-format files"). No program code from mods is ever run.

The in-game **Mod Manager** (F5 > Mods, "MOD BAY") lists every mod as a card with its status, an on / off switch, priority, what it
replaces, conflicts and warnings, and you can drop a `.zip`, `.7z`, `.rar` or a folder on the game window to install it.

## Install a mod (the same on every platform)

Short version: [MODS_QUICKSTART.md](MODS_QUICKSTART.md). **Zip / 7z / rar is the recommended form** (the installer detects the layout and
removes wrapper folders); an unpacked folder also works, one folder per mod, never unpacked into the middle of another mod.

`python3 tools/mods.py` does the same from a terminal: `list`, `install`, `enable` / `disable`, `earlier` / `later`, `remove`, `where`.
The launcher's Mods page runs the same commands in C++ (`launcher/model/mods_native.*`, on top of the phone installer) when it has no
Python: on a phone, or on a computer with `--native-mods`. `python3 tools/mods_parity_check.py` runs both on identical folders and
compares the answers and the folder trees; the intended differences (the installer drops a leading download number from a name,
skips PC programs and unknown file types, files a finished inbox item under `mods/.installed`) are listed in its header.
`remove` never deletes: the mod moves to a `mods-removed` folder next to the mods folder (with the default location that is
`<data>/mods-removed`; with `SA_MODS_DIR=/some/dir/mods` it is `/some/dir/mods-removed`). `--progress json` can go before or after the command.

**Put the file in the Mods folder, then press Install.** That is all.

The launcher has a page for this (title bar > Mods): drop several files on it, or press *Open inbox folder*, put the zips in and press
*Install all*. Its *Boot log* section keeps one log per game start (the mods loaded in order, what the game said about them,
how it ended) with Copy and Export, for bug reports (`docs/LAUNCHER.md`, Mods).

1. Put the mod (a `.zip`, `.7z` or `.rar`, or an unpacked folder) in the **mods folder** (archives directly in it, or anything in
   its `_install` sub folder). The game finds it by itself (when it starts, and every two seconds while it runs; a file that is
   still being copied waits until it stops changing) and says so: "Found 1 new mod: Misterix 3.rar. Open F5 > Mods (Mod Bay) and press I".
2. Open the Mod Bay (F5 > Mods) and press **I** (or click "Install all"; in the unified menu: Mods > "Install all (inbox)").
3. The result card says what was installed, whether a restart is needed and what else the mod needs.

The installed archive moves to `mods/.installed/` and its hash is remembered, so the same archive is never installed twice.
Dropping a file on the game window still works on a computer, and `mods install PATH` / `mods inbox install` are for tests.
`SA_MODS_INBOX=0` switches the inbox off.

| Platform | The mods folder |
|---|---|
| Windows | `%LOCALAPPDATA%\GTASARecomp\SA\mods` (Mod Bay: O opens it) |
| macOS | `~/Library/Application Support/GTASARecomp/SA/mods` (Mod Bay: O opens it in Finder) |
| Linux | `~/.local/share/GTASARecomp/SA/mods` (`$XDG_DATA_HOME/GTASARecomp/SA/mods` when set) |
| Android | The game's own `files/userdata/mods` is **private** to the app (not reachable without root). Drop archives in `Android/data/<app id>/files/mods` (USB cable, `adb push`, a file manager that can open `Android/data`) or use the launcher's Mods page (Add mod > "Install files..." or "Install a folder..."), or the in-game Mods tab's "Choose mods folder..." (Downloads, a `SAMods` folder; little tested). Files from the drop folder and the chosen folder go to the app's inbox and are installed from the game's Mods tab or from the launcher's Mods page (Install all; .zip files and folders, a .7z / .rar waits for the game) |
| iPad / iPhone | **On My iPad > GTA SA Recomp > mods** in the Files app (`Documents/mods`; put archives in its `_install` folder, installed when the game starts, or use the launcher's Mods page). |

With a data home set (`src/util/sa_home.h`) the desktop folder is that home's `data/mods`; `SA_MODS_DIR` / `mods_dir=` override everywhere.

**Mod packs and the progress of a big install.** The launcher's **Mods > Catalogue** page walks through a big pack: get it from the
author's page (we never host or download it), choose the file, install. **Mods > Catalogue** does the same for single mods. What it knows about a pack is a small recipe
([MOD_PACKS.md](MOD_PACKS.md)). `python3 tools/mods.py install FILE --progress json` prints `@sa` lines with real numbers: a
`stage` (`check`, `space`, `unpack`, `sort`, `finish`) and `progress` lines with `bytes_done` / `bytes_total`, `mods_done` /
`mods_total` and the `mod` being written; an install of several files (a drop, the inbox) sends an `item` line (`item`, `items`, `name`)
before each file. The launcher shows all of it in one card at the top of the Mods page, outside the list's scroll: the stage, a bar with
the percent and the megabytes, "File 2 of 6", Cancel, then one line with what was installed or why not, until it is closed or the next
mods command starts (`launcher/screens/mods.cpp` installCard; `SA_MODS_TEST_SLOW_MS` slows the C++ installer down for pictures). The free space is checked before anything is written (`no_space`, and `SA_MODS_FREE_BYTES`
fakes a full disk in a test); a damaged zip is `mod_bad_archive`, a path that escapes `mod_unsafe`. The install is all or nothing:
it keeps a journal (`mods/.install-journal.json`) and a stop (Cancel, SIGTERM, an error) undoes what was moved. Once the last new mod
is in place the journal says `committed`: from then on nothing is undone, only the older parts still go to `mods-removed` (if that folder
cannot be made they stay in `mods` as `.replaced-NAME`, which nothing loads). `python3 tools/mods_crash_check.py` stops both installers
at every step and looks at what is left. So the mods the
player had before are never changed; `python3 tools/mods.py cleanup` does the same after a hard kill (Windows Cancel). Flags for a
pack: `--pack-id ID --pack-name NAME --pack-version V` (written to each part's `mod.ini` as `pack_id=`, `pack=`, `pack_version=`),
`--leave-off PART` (a part installed but switched off, unless the player already switched it), `--priority PART=N`. Installing
the same pack again, or a newer version, replaces its older parts (they go to `mods-removed`). `python3 tools/mods.py remove-pack
ID_OR_NAME` moves every part of a pack to `mods-removed`. The same rules run in C++ for phones (`src/core/mods/mod_install.cpp`,
`launcher/model/mods_native.cpp`, with a progress callback and a cancel flag); `python3 tools/mods_parity_check.py` runs both on the
same vectors (`tools/mods_bigzip_check.py`, run by it, has the zips with files of gigabytes). `--skip PART` leaves a part of a PC game
folder out (its folder's name holds the text); the result lists it as "not chosen". The size rules are the
same on a phone or tablet, which also needs room for its own copy of the chosen file (deleted once it is installed).

**A whole PC game folder (a "definitive edition" zip such as the GTA SA 20th Anniversary packs).** Such a zip or folder holds the PC game
itself (`audio/`, `models/`, `data/`, `anim/`, the `.exe`, many `.asi` / `.dll`) next to `modloader/` and `CLEO/`, which are the
mods. `python3 tools/mods.py install` (the launcher's Mods page) takes **only** the folders of `modloader/` (one mod each, grouped
as a pack) and `CLEO/` (one mod, "CLEO scripts"; a sub folder with starting scripts of its own, such as `CLEO/Urbanize/`, becomes a second mod, "Urbanize -
CLEO scripts" of the pack "Urbanize", so it has its own switch; it stays with the rest when the two name each other's files or nothing else is in `CLEO/`); the PC game's own files, Mod Loader's own `modloader/.data` and every `.asi` / `.dll` /
`.exe` / `.cleo` are never copied, and the result line says what was left out, how big it was and why. The priorities of
`modloader.ini` (its default profile) are written to each part's `mod.ini` (`priority=`; any pack, not only game folders). A part
that is damaged is left out whole with the reason. It is a game folder when `modloader/` stands next to two of the game's folders or an `.exe`,
at the top or one or two wrapper folders down. A folder of a pack that holds its own `.img` next to sub folders stays one mod. The
in-game installer and the phone installer (C++) follow the same rules (`python3 tools/mods_parity_check.py`). Test: `python3 tools/mods_gamefolder_check.py`. What the pack's parts do here: [MOD_INDEX.md](MOD_INDEX.md) "Packs".

**Script access:** scripts run without asking. They reach the game's own memory (never the computer's) and the files of their own mod folder, nothing else. If you don't trust a mod's scripts, take the access away: open the mod, then **Settings**, and press **Revoke script access** (in the game: the mod's details, **A**; `mods deny NAME`; `python3 tools/mods.py revoke NAME`). `modmanager.ini [allow]` then holds `no_globals` for it, and a script of that mod stops at the first thing that needs the access: writing the game's script variables or memory, or a game command the CLEO and Lua layers do not check. **Allow script access** gives it back. A `permissions=` line in an old `mod.ini` does no harm and does nothing.

## How SA modding normally works, and how this differs

| On the PC game | Here |
|---|---|
| **IMG Tool**: open `gta3.img`, replace entries, rebuild the archive | Not needed. Put `infernus.dff` in a mod folder; the loader serves it in place of the archive entry, in memory. The disc image is never changed. |
| **Mod Loader** (`modloader/<mod>/` with original file names, `modloader.ini` priorities) | The primary format here. One folder per mod under `mods/` (a folder called `modloader` is accepted as an alias, so a Mod Loader archive unpacks as it is). See "If you know Mod Loader" below. |
| Classic mod zips that mirror the game tree (`models/`, `data/`, `anim/`, `cleo/`, `text/`) | Detected and used as they are: a file is matched by its path on the disc, then by its name in `gta3.img`, then by being the only file of that name on the disc. |
| **CLEO** scripts (`.cs`) | Run, through a checked CLEO layer (see [CLEO.md](CLEO.md)): the same instruction encoding as the game's own script engine, with the CLEO commands implemented by the host. Lua scripts are the other way to script this game. |
| **ASI** plug-ins / `.dll` | Never loaded (native code for the PC executable). |
| `handling.cfg`, `vehicles.ide`, `carcols.dat`, `weapon.dat` edits | Merged line by line with other mods, see "Data files". A line with a different column count than the PS2 game's format is not applied. |

## Install a mod (quick guide)

1. **Drag and drop** the mod (`.zip`, `.7z`, `.rar`, or a folder) onto the game window. It is unpacked in the background and a
   toast says what happened. Or open F5 > Mods, then press **I**, paste the path of the file and press Enter. Or copy the folder into
   the mods folder yourself and press **R** in the manager.
2. Archives that hold several mods (a `modloader/` folder with one folder per mod, or a pack whose sub folders each hold mod files)
   are split into one mod per part, each with its own switch (`pack=` in its `mod.ini`) and listed as one group row (see
   "Packs" below). Hold the parts together with "Tab: keep a pack together" in the install prompt, or `mods install <path> one`.
   Several archives dropped at once offer "keep these together as a pack" with a name.
3. Wrapper folders (`GTA San Andreas/`, `modloader/`, one folder around everything) are removed, PC-only plug-in files and folders
   (`.asi .dll .exe .eml .md .url`, `Necessary Plugins/`) are skipped with a note, and text tables (`.fxt`, `.gxt`) are merged
   into the game's text (see "Text"). Sound files in the PC bank layout are used (see "Sounds").
4. Models and textures are picked up when the game next loads them. Handling, weapon and ped stats files are read again at once
   (see "Changing mods while playing"). The other data files (ide, ipl, carcols ...) and new model ids are read once at start-up, so
   restart the game after installing one (the manager tells you). Only a mod that ships such files asks for it: scripts, sounds,
   text, handling / weapon / ped stats and models of existing ids never do.

**Unpacking .7z and .rar.** Nothing has to be installed. A phone or tablet uses the built-in reader below. On a computer the game
first tries **libarchive** when the system has it (BSD licence; opened at run time, not bundled and not linked), then an unpacker
that is **already installed**, the first it finds of `unar`, `7zz`, `7z`, `7za`, `unrar`, `bsdtar` (and `tar` on macOS / Windows,
which is bsdtar), then the built-in reader. The launcher does the same without libarchive. `SA_MODS_EXTERNAL=0` turns the installed
unpackers off.

- An installed unpacker is looked up in `PATH` and the usual install folders, started with an argument list (never through a shell),
  reads nothing from the keyboard, and unpacks into a `.sa-ext` folder inside the staging folder. The tree is then checked (unsafe names refuse the archive, links dropped, PC plug-ins and `.md` / `.url` files left out), and a tool that writes
  more than the archive says, or that eats into the disk's reserve, is stopped.
- Safety, whatever unpacks it: absolute paths, `..`, drive letters, links and devices are refused, what it needs must fit on the disk, and everything is unpacked into `mods/.staging` first
  and only then moved into place.
- `tools/mods.py install` on the command line has no reader of its own: without an installed unpacker it puts the archive in the
  inbox, and the launcher or the game installs it from there.

**The built-in reader** (`src/util/unarc.h`) is our own code: no library, nothing to download.

| | Opens | Says no, with the reason |
|---|---|---|
| `.7z` | LZMA, LZMA2, PPMd, Deflate, Deflate64, BZip2, stored; the filters x86 (BCJ, BCJ2), ARM, ARM Thumb, ARM64, PowerPC, SPARC and Delta; solid archives | a password, an archive split into parts (`.7z.001`), Zstandard / Brotli and other methods of special 7-Zip versions |
| `.rar` | RAR 3 / 4 and RAR 5: normal and PPMd compression, stored, solid archives, the filters WinRAR uses (x86, ARM, Delta, RGB, audio) | a password, one part of several (`.part1.rar`), files made by WinRAR 2 or older, a filter that is not WinRAR's own, dictionaries over 4 GB (WinRAR 7) |

An archive that needs more memory to unpack than the computer can give (three quarters of it) is refused with the number. A
big dictionary over a small archive is fine: only what the files need is used. Every file's checksum is compared, and a damaged
archive installs nothing. `tools/unarc_check.py` makes archives with every method and checks each file; `--fuzz N` feeds it broken ones.

**Install Creator installers (`.exe`).** Some old PC mods come as a setup program made with Clickteam Install Creator. The game and
the launcher read such a file as an archive: **it is never run**. Drop it on the window or on the Mods page like a zip, or put it in
the mods folder. Only the files in its own list are written, with the rules and limits of a zip: PC programs and plug-ins are left
out, and an unsafe path, a wrong size, a wrong checksum or damaged data refuses the whole installer. Other kinds of installer (Inno
Setup, NSIS ...) are not read. `tools/mods.py install` on the command line puts one in the inbox. Code:
`src/core/mods/mod_clickteam.{h,cpp}`; test: `tools/mod_install_check.py`, which makes its own installers.

## On Android and iPad

Mods work on the phone and tablet apps too: the same loader, the same mods folder layout, the same Mod Bay (F5 > Mods > Mod Bay (card view)). **This is experimental.** A phone has far less memory than a
PC, and some mods that run on a computer will crash the game or look wrong there.

**Install a mod**

- **Android**: the launcher's **Mods** page > **Add mod** > **Install files...** (a `.zip`, `.7z`, `.rar` or a single mod file: `.dff`, `.txd`,
  `.cs`, `.lua` ...) or **Install a folder...**, in the system's file picker. Installed mods are listed with an on / off
  switch per mod; a mod's page has **Remove** (asks first; the folder moves to `mods-removed`). The mods folder is inside
  the app's private storage (`files/userdata/mods`), so other apps can't reach it; removing the app removes it. Files for
  later: `Android/data/<app id>/files/mods` (see the table above).
- **iPad / iPhone**: the same Mods page and buttons, with the Files picker (iCloud Drive, On My iPad or a USB drive). The
  mods folder is `Documents/mods`, visible in the Files app under **On My iPad > GTA SA Recomp > mods**: a mod folder
  copied there with the Files app works the same as an installed one.

A first install shows a short warning. What the installer does, on both (one shared implementation,
`src/core/mods/mod_install.h`):

- It lays the mod out as the desktop does (see the quick guide above: wrapper folders stripped, a pack split into one mod
  per part, `mod.ini` gets `installed_from=`), unpacks into `mods/.staging` first and moves each mod folder into place in
  one step. An existing mod is never overwritten (a second copy becomes `name-2`); saves, settings and the disc are never
  touched.
- It refuses the whole mod for: paths that leave the mods folder (absolute, `..`, drive letters), links, password-protected
  archives (a computer's launcher asks for the password instead, see "Archives with a password"), and a file that does not unpack to
  the size or the checksum the archive says.
- **Size limits:** none but your disk. Any number of files, a file or an archive of any size, on a computer, a phone and a tablet alike,
  in the launcher and in the game. The sizes an archive lists are compared with the free space before a byte is written, no file gets more bytes than it
  says, and at least 1 GB stays free (16 MB for a mod under 256 MB). An archive that lists no sizes is watched while it unpacks and stopped when the disk
  gets that full. Files are written piece by piece, so an `.img` of 3 GB needs no memory, and a zip over 4 GB (zip64) is read. Everything goes
  to `mods/.staging` first, which a stop, an error or a full disk removes; the system's temp folder is never used
  (`tools/mods_space_check.py`). The one rule lives in `src/core/mods/mod_limits.h` and `tools/mods.py`. What the game can then load: "Limits" below.
- It leaves out, with a note in the result: programs and plug-ins of a computer or a phone (`.asi`, `.dll`, `.exe`, `.cleo`, `.bat`, `.so`, `.dex`,
  `.apk`, `.jar`, `.dylib` ..., or a file that starts like an executable whatever its name), the
  `__MACOSX` folder and other system files, and file types the game does not use (PDFs, web links ...).
- A single CLEO script (`.cs`, `.csa`, `.csi`, `.cs3`, `.cs4`, `.cm`) becomes a mod of its own with the script in its `cleo/` folder; a single Lua
  script becomes `scripts/main.lua`.
- `.zip`, `.7z` and `.rar` are unpacked on the phone or tablet itself, with the same checks for all three (see "The built-in
  reader"). One with a password or in several parts is refused: unpack it on a computer (the launcher there asks for the password)
  or repack it as a `.zip` without one.
- A file the game could not install stays in the inbox: the game says so once and does not try it again, and the launcher's
  Mods page shows it with the reason and a Remove button (it moves to `mods-removed`). Adding the same file again gives it
  another try. The record is `mods/.installed/failed.txt`.

The switches write `mods/modmanager.ini`, the file the Mod Bay writes, so the launcher and the game always agree. A change
made in the launcher applies the next time the game starts; in the Mod Bay a switch applies at once, except the data files the game
cannot read again while playing (ide, ipl, carcols, map files ...), which are read at start (the Mod Bay says so). Handling, weapon
and ped stats files apply at once too.

**Limits on a phone or tablet**

- Size: none of its own. A phone or tablet installs what fits on its storage, with the same rules as a computer ("What the installer
  does"). The app copies a chosen file first, so keep room for the file and for what it unpacks to; Android deletes its copy after the install.
- Memory: every PC-format model or texture a mod adds is held and drawn by the app beside the game's own data. Big
  vehicle packs and texture packs can use up the memory the system gives the app, and then the system ends the game
  without a message. Start with one or two mods.
- PC-format models are drawn by the host renderer in place of the console's, as on the desktop (see "PC-format files"):
  skinned or very detailed models may not look right, and each one costs some speed.
- CLEO scripts run through the checked CLEO layer ([CLEO.md](CLEO.md)), which is experimental: many PC scripts need
  commands it does not have and are stopped with a message.
- No ASI plug-ins, no `.dll` / `.so` code, nothing that runs as a program: never installed, never run.
- If the game stops starting after a mod: switch it off on the launcher's Mods page or
  remove it.

## Mod Manager (F5 > Mods)

F5 > Mods opens the **Mods** tab of the trainer menu (docs/TRAINER.md). Each mod is a row with a switch and a plain line of what it
changes by kind (`3 vehicles, 1 ped, 2 Lua scripts`, then the author), small marks (`CONFLICT 2`, `WINS 1`, `RESTART`, `NEEDS x`, and
the other kinds it touches: `+Scripts / CLEO`) and a state stripe. Left / Right (or a tap on the switch) flip the mod; **Enter, a tap on the
row or its chevron open the mod's page**. The list also has **Find a mod...**, **Install all (inbox)**, **Install from a path...**,
**Rescan the mods folder**, **Profile: <name>** (named sets of mods: switch, save, rename, delete, restore a snapshot; docs/MOD_PROFILES.md),
**Restart now** (when a change needs it), **Open the mods folder**, **Conflicts**, **Load order**, **Mod keys**
and **Mod Bay (card view)** (the first row of the tab), which opens the full-page card grid described below. The card page is kept: it is the picture view of the
same data.

**A mod's page** (F5 > Mods > a mod) tells what it does: *What it does* (counts and the first names of each kind), *Status* (the
verdict and why: applied, left out, needs your OK), **Settings** (only when the mod declares some: see "Per-mod settings"), one row per kind with the things themselves (**Vehicles**, **Peds / skins**,
**Weapons**, **Maps (IDE / IPL)**, **Textures**, **Sounds**, **Animations**, **Lua scripts**, **CLEO scripts**, **Data files**,
**Text**, **PC plug-ins**; each thing with its game asset, `replaces the game's cadrona.dff (vehicle 527)` or `adds a new model`, and
`WINS` / `LOSES` / `MERGED` against the other mods that change the same asset), **Conflicts** (this mod's, who wins), **Keys it uses**,
**Load order**, **Script access**, **Rename...**, **Edit author and description...**, the category, the folder and the read me.
**Rename** changes only the title shown in the menus (`name=` in the mod's own `mod.ini`, noted in `edited=`); **the folder is never
renamed**: its name is the mod's identity for the load order, `modmanager.ini`, saves and scripts that name its path. The model is
`src/game/sa_modmgr_detail.{h,cpp}` (pure C++: `tools/modmgr_detail_check.py`); the card page's **What it does** tab reads the same
model. Rename, Find and Install from a path use a small text form (`src/ui/text_form.*`): real text fields on a keyboard or a phone, a
letter picker on a pad (D-pad left / right pick, up / down change the set, Cross adds, Circle erases, Square adds a blank, L1 / R1 change
the field, Start saves, Select cancels).

**Scrolling.** Long lists scroll with the wheel and a drag, Up / Down, PgUp / PgDn and the D-pad; the description panel's *card*
(Tab / Triangle on a cut help) scrolls with the wheel, a drag, Up / Down, PgUp / PgDn and the right stick. The card page's details scroll
with the wheel and a drag, PgUp / PgDn, Shift+Up / Down, the right stick and L2 / R2, with a scroll bar.

A card grid: picture (the mod's `preview.png`, or `icon=` in its `mod.ini`; otherwise an icon for its category), name, author and
version, a status badge and an on / off switch. Select a card for the details: what it replaces (file names resolved to
vehicle and weapon names), the files with format and size, conflicts (who wins), warnings.

**Card page layout (rows and cards).** Each mod shows its name, its **category** (the launcher's: `Vehicles +1` means files of one more
kind too), author and version, **one line of its description** (from `mod.ini`, else the readme the installer kept, else the
generated summary; shortened with "..." when it does not fit, the page on the right has the whole text), the verdict chip, **status
marks** and a state colour down the card's left edge (green works, amber partly or script access off, red does not work,
grey nothing known, replaced or off). Status marks: `CONFLICT n` (the mod loses n files to a mod loaded after it, the details name
the winner), `WINS n` (it wins n files against other mods), `RESTART` (switched this session, its data files apply at the next start),
`NEEDS x` (a mod it requires is missing). The details list the category and file counts per category, size, files in use, and the
conflicts. The footer has the actions with their keys (on / off, load earlier / later, edit info ...) and the hint bar for the device
in use. A switch is one press (Enter, Cross / A, a tap on the card's switch): no page has to be opened first.

**Category chips.** The top row has **All** and one chip per category some mod belongs to (`Vehicles 3`, `Weapons 2`, `Peds / Skins 1`,
`Maps / World 1`, `Audio 1`, `Scripts / CLEO 2`, `UI / Textures 2`, `Other 1`; the same classification as the launcher, see
*Categories* below; a mod with several kinds counts under each). Tap a chip, drag the strip sideways, or press T / Y (Triangle) for
the next category, Shift+T for the previous one; the strip scrolls to the active chip. `/` (or R3 > Search on a pad) types a search
over name, folder, author, category and what the mod replaces. `SA_MODMGR_NEWUI=0` brings back the earlier card page (the
loader's own types: vehicle, weapon, script, data, texture, animation; no description line, no status marks).

**The Mods tab of the menu (F5 > Mods, the default place to manage mods)** has the same upgrade: the chip row (All and the categories that
exist, with counts) above the list, and every mod row has two lines: the name with its switch, and below it the category, author and
one line of the description (shortened with "..."), with the same status marks (`CONFLICT n`, `WINS n`, `RESTART`, `NEEDS x`) at the end
of that line and the same state colour on the row's left edge. The install / reload / Conflicts / Load order rows stay above the mods.
A tap on a chip, T / Triangle (Shift+T backwards), Tab / Shift+Tab or L1 / R1 pick the category (the cursor jumps to its first mod); Left / Right
still switch the mod under the cursor or go back to the tab list. The hint bar reads the same as the card page: "on / off", "category".
Both screens share one piece of code (`src/game/sa_modmgr_view.*`), so the marks and counts cannot differ. `SA_MODMGR_NEWUI=0`
also brings back the plain rows of this tab (no chips, no second line).

**Does it work? The chip.** Each mod carries ONE chip, the same word in the game's menus and on the launcher's Mods page
(`src/core/mods/mod_status.h` is the one list of chips and reasons), and the mod's page says why in one line:

| Chip | Colour | What it means |
|---|---|---|
| **WORKS** | green | everything that matters in the mod is used |
| **PARTLY** | amber | it works, but something you would miss is left out, or a script of it stopped, or a mod it needs is missing |
| **SCRIPT ACCESS OFF** | amber | its script stopped because you took its script access away: *Allow script access* gives it back |
| **NOT SUPPORTED** | red | nothing in it can work here: only PC plug-ins, a script that needs the PC game, files for another game, a format the game can't read |
| **REPLACED** | grey | other mods replace every file of it: load order, not a fault |
| **NOT TRIED YET** | grey | nothing is known: the game has not loaded it since it was installed or changed, or its script has not started |
| **NO GAME FILES** | grey | a readme or pictures only |
| **OFF** | grey | switched off |

What counts (`judgeMod` in `src/game/sa_modmgr_verdict.cpp`, from what the loader did with each file and what the scripts did):

- never against a mod: readmes, pictures, settings and saved files, a second copy of a file, a map mod's binary IPL streams, files
  another mod replaces ("It works. Files that another mod replaces: 34"), a PC plug-in beside content that works ("Its PC
  plug-in is left out"), a data file that is the same as the disc's, and scripts of a mod that its running script has not started yet;
- a data file none of whose lines fit the console's format is not in use: it counts as left out;
- a refused model, collision, animation, sound or map file: PARTLY when more than 1 in 20 of the mod's files are refused, else a note;
- a texture dictionary or data file nothing here uses: PARTLY when there are as many of them as files in use;
- always PARTLY: a kind of content of which nothing is used (all its movies, sounds, models or animations; the game plays the disc's
  movies), a script that did not start and needs commands this version lacks, an archive of the whole game's files that is not unpacked, a refused `main.scm`, a missing mod it needs, one of
  several scripts that stopped;
- a script that stops within a minute of play at something only the PC game has (memory addresses, a `.dll`) and nothing else in the
  mod: NOT SUPPORTED. One that stops later, or by a fault: PARTLY.

**`modresults.ini`.** The game writes each mod's chip and reason to `<mods folder>/modresults.ini` when an answer changes (a helper
thread, at most once a second; never a file inside a mod's folder), with a print of the mod's files (names, sizes, times; not
readmes, `.ini` and saved files, which scripts write themselves). The launcher shows that answer while the print, the script access and
the mod it lost to are the same; otherwise NOT TRIED YET. Without an answer it only guesses from the file names, and a guess is never
green: NOT TRIED YET, or red / grey when nothing in the folder can be for the game. Deleting the file is safe. `SA_MODS_RESULTS=0`:
not written, not read. `mods chips` (control channel) prints `mod | chip | reason | count | name` for every mod.

The mod's page lists the kinds it holds ("contains: models, sounds, scripts, map") and its **Why** tab (formerly Warnings) gives all
the reasons in plain words, grouped as Applied / Needs your OK / Left out because / Not supported because / Good to know, each with a
file count and up to three example file names. Checks: `python3 tools/modmgr_verdict_check.py` (canned reports) and
`python3 tools/mods_parity_check.py` (the launcher's two lists, `tools/mod_status.py` and C++, on made-up mods; both are merge gates).
`SA_MODBAY_VERDICT=0` brings back the older file-status badges below in the Mod Bay.

Older file-status badges (used with `SA_MODBAY_VERDICT=0`): **LOADED**, **LOADED, N SKIPPED**, **NEEDS DRAWER** (PC-format models and textures, waiting for the host drawer),
**PLANNED** (new animation packs: listed, not loadable yet), **UNSUPPORTED**, **REFUSED** (the loader did not apply the files it
refused: for example a `main.scm` over the PS2 limits; the Why tab says which limit), **PC PLUG-IN ONLY** (the mod holds
nothing but `.asi` / `.dll` files), **OVERRIDDEN** (a different mod with a higher priority wins every file; two copies of one file inside the same mod are only a "duplicate, last copy kept" note, never a conflict), **NOTHING LOADS**, **OFF**.
PC plug-in files (`.asi`, `.dll`, `.exe`, `.cleo`) and PC CLEO's own data folders are listed as "PC ONLY" and do not count as
skipped: the game does not need them, and a mod that works (a total conversion such as Misterix 3 with its scripts and
`main.scm`) shows plain **LOADED**. A map mod's binary IPL streams cannot be remapped (they carry PC ids and no names) and stay out; this is shown as a note, not as a skip, because the text IDE / IPL files are remapped by model name.

### Phone and narrow layout
On a touch screen, or in a window narrower than about 70 text heights, the Mod Bay is one pane: a list of mods (picture, name,
author, status pill, switch; one tap on a row opens the mod's page, the switch only turns it on or off), and the page of one mod
with a back button: picture, name, author, kind and status (nothing is cut to one line; long text wraps, pills wrap inside
themselves), tabs **Replaces / Files / Conflicts / Why / Read me** and a scrolling body with the facts, the description and
what it changes. The category chips scroll sideways with a finger. The footer's buttons wrap onto more lines. The CLEO tab
shows each script's whole name with its mod under it. Wide windows keep the two panes (cards left, details right), with the
same wrapping.

### Packs: one row for the mods of one install

Mods that came from one install (`pack=` in their `mod.ini`: an archive that holds several mods, a `modloader/` folder, or several archives you chose to keep together) are
shown as **one group row** in F5 > Mods and on the card page: the pack's name, how many parts, `N on, M off` (or `all 5 on`), the
category most of its parts have, the conflicts summed up (`CONFLICT n`: game files a part shares with a mod outside the pack,
amber when a part loses one; `INSIDE n`: files two parts of the pack both change) and **one switch for all of them**. The switch
is on while any part is on. It turns the whole pack off; on again, the parts that were on come back and the ones you or the installer
had left off stay off (kept in `<mods folder>/modpacks.ini`, the same in the launcher). Each part keeps its own switch. **Enter, a tap on the row or its chevron
open and close the group**; its parts then stand under it, indented, with their own page (Enter) and switch. A pack with one mod
is just that mod. On the card page the group is a cell in the grid or a row on a phone; Space (or the switch, or R3 > the pack
actions on a pad) does the same, Right / Left on a one-pane list open / close it, and the right pane lists the parts.

Names are for the screen only, no folder is renamed (`src/core/mods/mod_pack.h`, shared with the launcher): parts that came from one
folder of the pack (`Bonus - HQ VC Fire`, `Bonus - HQ VC PCJ`) belong together, and a name said twice is said once (`RoSA Project
Evolved v1.2 - RoSA Project Evolved -  Exterior` is *RoSA Project Evolved - Exterior*). When only one such set of a bigger pack is in the
mods folder, the group is called after the set, not after the pack it came out of.

Filters work on the mods: a category chip or a search shows a group when any part matches, with `N of M match` on its second
line (a search also opens the groups that have a hit). Which groups are open is kept for the session. The model is
`src/game/sa_modmgr_group.*` (pure C++, `tools/modmgr_group_check.py`).

**Several archives at once.** Drop two or more archives on the window together, drop a folder that holds only archives, or press
Install all with two or more waiting in the inbox: the game asks **once** "keep these N mods together?" with a name field (the
folder's name, or what the archives' names share, or `Mod pack`). **Keep together** installs each with `pack=<name>` in its
`mod.ini`; **Cancel** installs them as separate mods, as before. Archives that hold several mods keep their own pack name when you
do not name one. The control channel's `mods drop A|B` drops two files at once (the question appears; `mods inbox install` asks
nothing).

### Mod keys (F5 > Mods > Mod keys)
A list of the keys the **enabled** mods' scripts react to, so you can see which hotkeys a mod uses and where one is also a key of
the game. Each row: the key, the mod and the file under it, and marks: **clash** (red: the same key as one of this port's own: Esc,
F2 settings, F5 / Insert trainer, and, only with *Tool keys* = Plain F-keys, F3 debug overlay, F4 performance log, F8 screenshot, F9
bug capture, F10 report, F12 recording), **game key** (amber: a control binding of Settings > Controls, or Esc: CJ reacts too, a mod may
mean that), **N mods** (purple: more than one mod uses it), **seen** (the script tested it while the game ran: exact), **guess**
(found in the files only) or **setting** (a key the mod's Settings page binds, "Settings: <label>": exact, see "Per-mod settings"). Rows with a clash come first. *The game's own keys* lists every key the port and the controls use (read
from the current settings, so a rebound F8 shows its new key), with the mods that also use it; *Scan again* reads the files again.
The page is ordinary rows of the menu: Compact layout, the bottom sheet on an upright phone, one help line per row.

**Which keys are yours.** On a new install the port's tools are **Ctrl+Shift** chords (*Tool keys* = Chord: Ctrl+Shift+F3 / F4 / F8 / F9 / F12,
and no key at all for the report page), so the plain **F1, F3, F4, F8 - F12** are the mods'. The port keeps **Esc, F2 (settings), F5 and
Insert** (the hub), **F6** (quick save) and **F7** (quick load; both can be moved or cleared in F2 > Controls > Menu and tool keys): those are never handed to a CLEO or Lua script (`0AB0`, `keys.down`, `keys.on` read them as not pressed), in
every mode, and while a tool's chord is held (Ctrl+Shift+F9) a script does not see F9 either, so a mod on plain F9 and the bug capture
never fire together. With *Tool keys* = Plain F-keys (an sa.ini from before `defaults.version` 5, `SA_TOOL_KEYS=2`) the tool keys are the
port's again and both react, as before; Off frees them all. The page and the control command `modkeys reserved` read this one table
(`src/game/sa_portkeys.cpp`, over the tool keys of `src/core/input/tool_keys.h`), so a rebound F8 shows its new key and F6 / F7 are never listed.

Where the keys come from, and how sure each one is:

| Source | How | Exact? |
|---|---|---|
| CLEO script, run time | every key a script tests with `0AB0` (IS_KEY_PRESSED), and pad 3 buttons 1-9 (read as digit keys), while the game runs | exact (only keys the script has tested so far) |
| CLEO script file (`.cs .csa .cs3 .cs4 .csi .cm`) | the bytes are searched for `0AB0` / `8AB0` with a number operand (a key code this port knows), `00E1` pad 3 button 1-9, and `0ADC` TEST_CHEAT with its text (listed as *Type HESOYAM*) | best-effort: the file is not decoded command by command, so a match inside data is possible; a key held in a variable shows as *Key set at run time* until the script tests it |
| Lua script (`.lua`) | `keys.on("X"` / `keys.down("X"` with a literal name; `events.on("key"` is *Any key* | exact for the text; a name built at run time is not seen |
| `keys =` in the mod's `mod.ini` | `keys = F7:Open the garage menu, K` claims keys on purpose, each with an optional reason after a colon; they show on this page, on the keymap page and in F5 > Tools > Keys with the mod as owner, and clash with the game's keys like any other | exact (the mod says it) |
| ini file of a mod that has scripts | `name = value` where the name says key (HotKey, ActivationKey, key_menu ...) and the value reads as a key (`0x4B`, `75`, `F7`, `K`, `VK_F7`) | best-effort; an ini of a mod without scripts belongs to a PC plug-in (.asi) that does not run here, so it is not listed |

Nothing is blocked: a mod key never acts while a menu is open (the menus take the keyboard), and outside the menus
both the mod and the game react to a clashing key. To move the mod off a key, change it (next section); the game's key is in F2 > Controls. The run-time log is not saved (it starts empty each session). Control command: `modkeys` (the list: `key;mod;file;how;source;tier[;game key]`),
`modkeys reserved`, `modkeys rescan`. `SA_MODKEYS=0`: no page and no run-time log, as before. Check: `python3 tools/modkeys_check.py`
(the scanner on synthetic bytes, headless).

### Changing a mod's keys (F5 > Mods > the mod > Keys)
Some mods have their own keys. **You can pick another key** (or pad buttons) for any of them, per mod, without touching the mod's files.

**What you do.** F5 > Mods > the mod > **Keys** (also listed for every mod on **Mod keys**; on the Mod Bay card page: **K**, or R3 > **Keys** on a controller). Each row is a key a script of the mod asks for:
the key as the script names it, a line with what the mod itself says about it (its `mod.ini` `keys =` text, an ini setting, a line of its
readme that names the key; otherwise "not named by the mod"), and marks: **CHANGED**, **clash** / **game key** / **2 mods** (in words on the key's
page: "Also used by: Horn"), **seen** / **guess**. A key that clashes has a **Choose another key** row right under it: press Enter, then the key you
want (Esc cancels). On a pad hold the buttons you want together and let go (a combination). Open a key (Enter on the row) for the rest: **Used now**,
**Also used by**, **Choose another key**, **Press F7 now** and **Reset**; the Keys page also has **Reset all keys of this mod**. The first time a
newly installed mod with keys asks for one, a notice says "This mod uses F7. Change it in F5 > Mods > NAME > Keys" (once per mod).

**What it does.** The game's own script hosts answer a script's key test, so the change is made there and nothing in the mod changes: the rule is
"when script S of mod M asks for key X, answer with your key Y (or pad buttons)". It covers

- CLEO `0AB0` IS_KEY_PRESSED, including a key held in a variable (the value the script asks for at run time is looked up, so a key read from the
  mod's ini works), per script file when a mod has several;
- pad 3 buttons 1-9 (CLEO for Android's touch zones, read as the digit keys): choose another key for "2", say;
- `0ADC` TEST_CHEAT, a typed word ("Type HESOYAM"): you give that script one key or one pad combination that fires the word once per press, for that
  script only (typing the word still works too);
- Lua `keys.down`, `keys.on`, `keys.onUp` and `events.on("key" / "key_up")` of that mod (the mod's handlers get the key it asked for when your key goes down);
- a mod's own **Settings** keys (a `key` setting, see "Per-mod settings"): they already have a place, so they show in the same list and are changed in the same
  way, but the value is stored where the settings always were (the mod's `settings.ini`).

Two keys pressed together in a script (Ctrl+X, 2+6) keep working: every ask is answered on its own, so changing one key leaves the other as it was. The old key
is free for the game, and the mod no longer sees it. A key you give a script is read only while no menu is open (like any mod key), and Esc, F5 / Insert and
the other keys of the port cannot be chosen (the game says why).

**Press now** (for a pad or a phone, or a mod that needs a keyboard key): on the key's page, closes the menu and presses the asked key for that script for
about a third of a second (a word: once), as if you had pressed it. Nothing else sees it.

**Where it is saved.** `modkeys.ini` next to `sa.ini` (the settings home): one `modkey.<mod>|<file>|<k|w|l>|<ask>.t = <your key>` line per change. It is
a member of the settings **profiles** (F2 > General > Profiles), so a profile carries it; a mod update, or switching the mod off and on, does not touch it;
a damaged line is skipped and the rest still works. The format is read and written by one module (`src/core/mods/mod_keymap_core.*`), shared with the
launcher.

**In the launcher.** Mods > the mod > **Settings** has one row per key: what it does when the mod says so, and the key in use on a key cap. Click
the cap, it says *Press a key*; press the key you want. Esc or a click elsewhere leaves it as it was. The small controller beside it opens the pad's
buttons: choose the ones to hold together, then *Use these buttons* (on a phone the cap opens them at once). A key of the port itself is refused
("F5 is taken: Trainer menu"); a key that a control of the game or another mod uses is taken, with a line that names it. A changed key has a
small arrow that brings back the mod's own.
`SA_MODKEYMAP=0`: no changing (the old read-only list). Cost: nothing per frame while no change exists (one atomic read in each script host).
Control command: `modkeymap` (`list`, `set mod;file;k|w|l;ask;target`, `reset`, `resetmod`, `press`). Checks: `python3 tools/modkeymap_check.py` (the stored
part, headless) and `tools/modkeymap_live.py` (synthetic CLEO and Lua scripts, hidden runs).

### What a mod is about (description, summary, readme)
Done **once, when the mod is installed** (the game's installer, the launcher's native installer and `mods describe` use the same
code, `src/core/mods/mod_meta.h`; the Mod Bay only reads the result): a file `readme_modbay.txt` in the mod's folder holds a
**summary** generated from file names only ("Changes 3 models (copcarla, ...), 33 CLEO scripts, replaces the story script
(main.scm). Also holds 2 PC plug-in files ..."), the name of the mod's **readme** and its whole text. The readme is chosen by file
name (Read Me / readme / Leeme / Lisez-moi / info / about first, other `.txt` / `.md` / `.nfo` next, install / setup / changelog /
license / credits files last or never; only the top folder and its direct sub folders, never `data/` or `models/`), read at most
64 KB, decoded from UTF-8, UTF-16 or Windows-1252 and cleaned. When `mod.ini` (or `mod.json`) has no `description=`, the first
paragraph that says what the mod is (not a heading, not "install: copy the files") is written there as `description=` with
`description_source=`; with no readme the summary is used. The same folder always gives the same bytes (sorted files, fixed rules and
limits, no network, no clock). Mods installed before get it once, on their first view, or with `mods describe [NAME|all] [force]`
(it never changes a description the author or the player wrote). The **Read me** tab shows the full text, wrapped and scrollable.
`tools/modmgr_meta_check.py` checks all of this headless, including that the same fake mod described twice (files created in a
different order) is byte-identical.

### Categories (Vehicles, Weapons, Peds / Skins, Maps / World, Audio, Scripts / CLEO, UI / Textures, Missions, Whole game, Other)
A mod's categories come from its file names alone (no archive is opened, no game table is read, so the same folder always gives the
same answer; `classifyFolder` in `src/core/mods/mod_meta.h`, pure functions with no UI). Each file votes once: a `cleo/` or
`scripts/` folder, `.cs .csa .csi .cleo .lua .asi .dll .fxt .scm` and `script.img` are *Scripts / CLEO*; `.wav .mp3 .ogg .flac .adf`
and `audio/`, `sfx/` folders *Audio*; `handling.cfg`, `vehicles.ide`, `carcols.dat`, `carmods.dat`, a model or texture named like one of
the game's cars (`infernus.dff`) or in a `vehicles/` folder *Vehicles*; `weapon.dat`, `melee.dat` and the weapon models *Weapons*;
`ped.dat`, `pedgrp.dat`, `peds.ide`, `.ifp`, skin models (`player`, `wmyst`) or a `peds/` / `skins/` folder *Peds / Skins*;
`hud`, `font`, `menu`, `radar` textures *UI / Textures*; `.ipl .zon .col .ide`, other `.img`, `gta.dat`, `timecyc.dat` and a `maps/` or
`world/` folder *Maps / World*; any other model, texture or data file is *Other*. Readmes, pictures and `mod.ini` count for nothing.
A mod may touch several kinds (a total conversion: maps, audio, scripts) but has **one primary category**: the one with the most files
("Other" only when nothing else is there; a tie goes to the first in the list above). The filter chips use the primary category only, so
a mod is in one list and the counts add up; the other kinds are small `+Scripts` marks on the row and an *also touches* line in the
details. *Also match mods that only touch it* (a row on the list, the *also touches* chip / G on the card page; off by default) lets a
chip match the other kinds too. *Missions* and *Whole game* (a total conversion) are never guessed from
file names: a `mod.ini` or an entry of the catalogue says them. `category=vehicles` (a key: `vehicles weapons peds maps audio scripts ui
missions whole_game other`, or the label) in the mod's `mod.ini` replaces the primary one and adds it to the set; an unknown value is ignored. The launcher's Mods
page shows the primary category on each row (`Vehicles +1`: one more), all of them in the details, and filter chips (*All* and the
categories that exist, with counts; the launcher still counts a mod under every kind it touches); the in-game card page (F5 > Mods > Mod Bay (card view)) shows the same chips, category per card and category line in
the details (it classifies from the file list the loader reported, so it needs no second walk of the folder).
`tools/modmgr_category_check.py` classifies a handful of fake mod folders headless.

### Edit info (title, author, version, description)
**Edit info** (E, or the button) opens a form with real text fields (on a phone they bring up the on-screen keyboard) for title,
author, version and description. Save writes only the fields you changed into the mod's own `mod.ini` (never into the archive it came
from) and notes them in `edited=`; a later `mods describe` or re-install of the description never overwrites an edited or an
author-written field. Emptying a field removes your text and gives it back to the automatic one. `mods meta NAME|FIELD|TEXT` does
the same from the control channel.

Keys (also a gamepad: D-pad, A, B, L1 / R1, X, Y): arrows move, Enter / Space switches the mod, `[` / `]` (L1 / R1) load it earlier / later,
Tab or 1-6 changes the view (What it does, Replaces, Files, Conflicts, Why, Read me), G also matches the mods that only touch a category, E edits the mod's title / author / description, T (Triangle) picks the next category, `/` searches, R rescans, O opens the mods folder, I installs from a path,
Esc closes; the mouse clicks cards, switches, chips and tabs. The state (on / off, order) is saved in `mods/modmanager.ini`
and wins over every other source. A picture is a PNG (8 or 16 bit, not interlaced); JPEG is not read.

### Mod information, dependencies, updates

A mod may describe itself in `mod.ini` or in a small flat `mod.json` next to it (`mod.ini` wins where both say something;
`SA_MODS_META=0` reads `mod.ini` only). Nothing here is required; a mod without it works as before.

```ini
; mod.ini                                 // mod.json: {"id": "tvr.sagaris", "requires": ["HD vehicles"], ...}
id=tvr.sagaris                             a name other mods can refer to
name=TVR Sagaris
version=1.2
author=someone
requires=HD Universe GTA Vehicles - HD vehiclestxd, other.mod.id
update_url=https://example.org/sagaris     shown in the manager; the game never downloads anything
homepage=https://example.org
```

- **requires** lists other mods by `id`, folder name or `name`. A mod whose need is not installed, or is switched off, shows a
  **NEEDS** line in its details and in the install result (`mods report` prints it as well); it still loads, nothing is blocked.
- **Install result.** After a drop the toast and the manager's message list say what the mod does: files active, PC-format files,
  unsupported / unmatched / overridden files, what it needs, how many conflicts it wins or loses (`SA_MODS_CARD=0`: the
  shorter message of before).
- **Crash attribution.** A crash or freeze report (`crash.txt`, see [REPORTING.md](REPORTING.md)) lists the enabled mods,
  most recently installed or changed first, with the first three marked as likely suspects; a mod with a missing dependency is
  flagged (`SA_DIAG_MODS=0`: no list).
- Load order and priorities are the manager's (`[` / `]`), conflicts and per-mod state are in its list; a mod's own settings
  belong in its folder (Lua mods have a `save/` folder, see "Scripts").

## File types

| Type | Status |
|---|---|
| `.dff` model, `.txd` textures (PS2 format) | Replaces the archive entry of that name. Supported. |
| `.dff` / `.txd` (PC format) | Drawn by the host model drawer (see "PC-format files"); a PC `.txd` named after a disc dictionary also replaces that dictionary's textures by name (see "Textures"). Plug-in point: `formats::registerHandler` in `sa_mod_formats.h` (`hostDrawable`, `acceptPc`, `acceptLoose`). |
| `.ifp` animations named after a disc animation file (`ped.ifp`, `car_chat.ifp` ...) | Checked and merged by animation name into the disc's file (see "Animations and collision"). An `.ifp` name the disc does not have is a new animation file: scripts ask for it by its name. |
| `.col` collision named after a disc collision file | Checked; PC `COL3` / `COL4` entries are converted to the console's `COL2` (see "Animations and collision"). |
| `handling.cfg`, `weapon.dat`, `pedstats.dat` | Merged. **Read again while the game plays**, no restart (see "Changing mods while playing"). |
| `*.ide`, `*.ipl`, `carcols.dat`, `carmods.dat`, `gta.dat` | Merged. Restart to apply. |
| `timecyc.dat`, `timecycp.dat` (weather and sky colours), `ped.dat`, `pedgrp.dat`, `pedstats.dat`, `melee.dat`, `object.dat`, `surface.dat`, `surfinfo.dat`, `surfaud.dat`, `popcycle.dat`, `plants.dat`, `procobj.dat`, `shopping.dat`, `statdisp.dat`, `animgrp.dat`, `cargrp.dat` | Merged by key, converted from the PC layout where it differs, or refused with a reason (see "Data files", second table). `water.dat`, `water1.dat` and `decision/allowed/*.ped|.grp` are kept as the disc has them unless the mod's copy has the console's layout. Other data files replace the disc's file whole. |
| `.lua` scripts (`scripts/main.lua`) | Run in the game. |
| `.cs` `.csa` `.csi` (compiled CLEO scripts) | Run through the checked CLEO layer, see [CLEO.md](CLEO.md). |
| `.cs3` `.cs4` (CLEO 3 / CLEO 4 scripts) | The same bytecode and loader as `.cs`, started with the game and listed with their flavour (`cleo list`). A command CLEO 4 added that the layer does not have stops that script with the reason (see [CLEO.md](CLEO.md)). |
| `.cm` (CLEO custom mission) | Started by a CLEO script's `0A94`, as one more CLEO thread (not a game mission); never at start-up. `0A94` from a `main.scm` thread is not supported. See [CLEO.md](CLEO.md) "Custom missions" and "CLEO commands in main.scm". |
| `.asi` `.dll` `.exe` `.cleo` (native plug-ins) | Never loaded (skipped when installing). |
| `.wav` `.ogg` `.mp3` sound effects in the PC bank layout (`GENRL/Bank_096/sound_001.wav`) | Replace that sound of the game's sound banks, mixed by the host (see "Sounds"). |
| `.fxt` text files, PC `.gxt` text tables | Merged by key into the game's text, the disc's file is never changed (see "Text"). |
| `.png` `.dds` `.tga` loose textures named after a texture | Replace that texture wherever the game uses it (see "Textures"). |
| `.img` inside a mod | A PC `gta3.img` / `player.img` / `gta_int.img` / `cutscene.img` / `cuts.img` (VER2) is read where it is, with no copy on the disk, and its entries are matched like loose files (PC-format models, priority, conflicts). Collision (`.col`), animation (`.ifp`) and path-node entries that equal the disc's are left out. An archive of over 2000 entries is a copy of a whole game archive and is not used until you say so: Mod Bay > the mod > **Use whole archive** (W; it writes `img_full=1` to the mod's `mod.ini`), then restart. A PC model cannot be compared with the disc's, so unchanged PC models of such a copy are used too. `SA_MODS_IMG_INPLACE=0` = unpacked once into `_unpacked_<name>/` beside it, as before; `SA_MODS_UNPACK_IMG=0` = archives are not looked into. An archive the disc does not have (`models/myths.img`) is a new archive ("New models"). Its PC `.txd` entries that have the name of a disc dictionary (all of them when it holds only `.txd` files or is over 512 MB) are texture replacements, read straight out of the archive, with no unpacking; `txdp` lines of the mod's `.ide` that name a dictionary only the mod has are followed by the host and take no dictionary slot. This is how whole-map retextures (RoSA Project Evolved) work. `SA_MODS_IMGTXD=0`: as before; `SA_TEXMOD_INTERIORS=0`: `gta_int.img` textures are not matched. |
| `preview.png`, `mod.ini`, `readme*` | The mod's own files; not game files. |

## If you know Mod Loader you already know this

| Mod Loader | Here |
|---|---|
| `modloader/<mod>/` folders | `mods/<mod>/` (a `mods/modloader/` folder is accepted too) |
| original game file names at any depth | the same; matched by disc path, then archive entry name, then unique file name |
| `modloader.ini` `[Profiles.<name>.Priority]`, `[Folder.Config] Profile=` | read (in `mods/` or `mods/modloader/`) |
| `IgnoreMods`, `ExcludeMods`, `IgnoreFiles` | read (also `ignore_files=` in a mod's `mod.ini` and in `mods.ini`) |
| priority 1-100, higher wins, 0 = off | the same |
| a single file wins over a replaced `gta3.img`, whatever the priority | the same ("A single file and a whole game archive") |
| a `.disabled` suffix or a leading `#` on a folder | the mod is off |
| `[p70]` in a folder name | ours: priority 70 |
| a mod's own `mod.ini` | optional extras: `priority`, `enabled`, `merge=0`, `name`, `author`, `version`, `description`, `icon`, `category` |

**Not supported:** ASI plug-ins and CLEO library plug-ins (`.cleo`; native code, never run), Mod Loader's executable-patch handlers (`.asi`-style hooks, exe
patches), whole sound-bank files (`*.sf`; loose `.wav` / `.ogg` / `.mp3` sounds in `Bank_N` folders are supported, see
"Sounds"), the `.img` merge handler (entries are served in place instead).

## Where

`<data folder>/mods` (the folder with `cache` and `mc0`; on Windows `%LOCALAPPDATA%/GTASARecomp/SA`; on Android the app's private
`files/userdata/mods`; on iPad / iPhone `Documents/mods`, see "On Android and iPad"). Another folder:
`SA_MODS_DIR=<folder>` or `mods_dir=<folder>` in `sa.ini`. `SA_MODS=0` switches the feature off. Without a mods
folder, or with an empty one, the game reads the disc exactly as before.

## Layout

The layout follows the usual PC mod-folder convention (one folder per mod, files found by name at any depth), so most
mods unpack as they are:

```
mods/
  mods.ini              optional: load order, priorities, disabled mods, ignored files
  modmanager.ini        written by the in-game manager and the launcher: on / off, priorities, chosen winners (wins over the rest)
  modresults.ini        written by the game: what each mod did at its last start (the launcher's chips)
  modpacks.ini          written by the launcher and the game: the parts of a pack that stay off when it is switched on again
  modloader.ini         optional: a PC modloader.ini; its priorities and ignore lists are read
  my-handling/
    data/handling.cfg   a loose disc file, by its path on the disc
  fast-car/
    mod.ini             optional: enabled=0, priority=N, merge=0
    any/sub/folder/infernus.dff   an entry of models/gta3.img, by name (any sub folder)
    infernus.txd
  hello-lua/
    scripts/main.lua    a script (see "Scripts")
```

Matching, per file, case-insensitive:

1. the path inside the mod folder equals a path on the disc (`data/handling.cfg`, `data/vehicles.ide`, `data/weapon.dat`);
2. otherwise the file name equals an entry of `MODELS/GTA3.IMG` (`infernus.dff`, `ak47.txd`), else an entry of
   `MODELS/CUTSCENE.IMG`, `MODELS/PLAYER.IMG`, `MODELS/GTA_INT.IMG` or `ANIM/CUTS.IMG` (`csbravura.dff`, `prolog1.cut`);
   an entry of those four archives is replaced in place, so the file must not be bigger than the disc's entry (it is
   refused otherwise; `SA_MODS_OTHERIMG=0`: these archives are not matched, as before);
3. otherwise the file name is the only one of its name on the disc (`handling.cfg` at the top of the mod folder works).

Files that match nothing are listed in the log and ignored. Not treated as game files: `mod.ini`, `mod.toml`,
`readme*`, `*.lua`, and the `scripts/` and `save/` folders of a mod. Files directly in `mods/` and folders whose name
starts with `.` are not mods (a folder named `modloader` is an alias: its sub folders are mods) (`.cache` is used by the game, see below).

**A mod's letters can be switched off.** Settings (F2) > Gameplay > Advanced > Mods > **Mod fonts** (on by default; applies at the
next start): off, no mod replaces `fonts.txd` and the game's own text stays. The rest of each mod loads as before. A mod's
own `data/fonts.dat` (letter widths) still applies.

## Load order and priorities

Every mod has a priority from 1 to 100 (default 50); a higher priority wins over a lower one, 0 turns the mod off.
You do not need the numbers: in the launcher's Mods page click which of two mods wins, or drag a mod in the list (docs/LAUNCHER.md).
Mods of equal priority load in name order, except those named in `order=` of `mods.ini`, which come after the others
in the listed order. "Later wins" below means "higher priority, then later in this order".

```ini
; mods.ini
order=fast-car,my-handling      ; later in the list wins
disable=old-mod,test-*          ; off (wildcards allowed)
ignore_files=*.bak,docs/*       ; never used, in any mod (wildcards; a path inside the mod or a file name)

[priority]
my-handling=80
```

Where a priority comes from (later overrides earlier): the mod's own `mod.ini` (`priority=`), a `modloader.ini` in the
mods folder (`[Profiles.<profile>.Priority]`, the profile named by `[Folder.Config] Profile=`, default `Default`; its
`IgnoreMods` and `IgnoreFiles` sections are read too), then the `[priority]` section of `mods.ini`. A mod's own
`mod.ini` may also say `enabled=0`.

### A single file and a whole game archive

A mod that brings a `gta3.img`, `gta_int.img`, `player.img`, `cutscene.img` or `cuts.img` (Proper Fixes) replaces that archive of the game. A
file another mod has on its own (`cheetah.dff` of a car mod) wins over the entry of that name in it, whichever of the two mods loads
later. That is how the PC game's Mod Loader works: it reads the archives first and lays the single files over them, without comparing
priorities. So a car mod shows beside Proper Fixes with no ordering by hand.

- Only the name counts, not the size. A mod's archive with a name of its own (`models/myths.img`, RoSA's `rosa_a.img`) goes by the load order.
- Each file goes by its own name, as on the PC: a car mod with a `.dff` and no `.txd` gets the `.txd` of the archive.
- A texture that the model needs and the winning `.txd` does not have comes from the `.txd` of that name that lost: the next mod in line, then the
  disc. A mod's `taxi.txd` without a taxi's textures no longer leaves Proper Fixes' taxi with a blank sign and wheels. A texture the winner has
  is never replaced. This goes further than the PC game. `SA_MODS_TXDFILL=0`: such textures stay blank.
- Two single files, or two archives, still go by the load order. So do merged data files, new models, and the binary map streams (`.ipl`) of an area.
- To turn it round, pick the other mod under **Which one wins?** on the launcher's Mods page. The choice is kept in `modmanager.ini` as a
  `[wins]` line, `WINNER=LOSER`. A file without that section works as before. A launcher from before this rule ignores the section, and
  drops it the next time it writes the file.
- `SA_MODS_LOOSE_FIRST=0`: only the load order counts, as before.

## Data files

Text data files that several mods change are **merged** instead of the last one replacing the whole file. That covers:

| File | Merged by |
|---|---|
| `handling.cfg` | vehicle identifier (cars), `%` boats, `!` bikes, `$` planes, `^` animation groups by id |
| `*.ide` (`vehicles.ide`, `peds.ide`, map IDEs) | `objs`, `tobj`, `anim`, `cars`, `peds`, `weap`, `hier`, `txdp` lines by model id; other sections (`2dfx`, `path` ...) keep every distinct line |
| `carcols.dat` | `col` by position, `car` / `car4` by vehicle name |
| `carmods.dat` | `link`, `mods`, `wheel` by their first field |
| `weapon.dat` | gun lines (`$`) by name and skill level, so a mod may ship only the STD line; other weapon lines by name and position |
| `gta.dat` | every distinct line is kept (a mod adds its `IDE` / `IPL` / `IMG` lines) |

Rules, per line key: a mod's line only counts where it **differs from the disc's** line (numbers are compared by value,
so `0.70` equals `0.7`); if several mods change the same line, the later one wins and the log reports a conflict. Lines a
mod adds (a new car's handling line) are inserted after the last line of the same kind. Lines a mod leaves out are kept,
so a mod may ship only the lines it changes (see `examples/mods/white-infernus`). A mod whose `mod.ini` says `merge=0`
replaces these files whole (later mods are still merged on top). A line whose column count differs from the PS2 game's line (PC data
made for another version) is **not applied** and the mod's status says so (`misfit`). Other text files are replaced whole by the last mod.

### PC data files the console reads differently

The files below (the ones popular mods change most: sky colours, ped behaviour, fighting, objects) used to be replaced whole, so a
PC mod's copy was read by the console's parser in the wrong layout. Each is now merged against the disc's file by a key, so a mod may ship
its whole PC file and only what differs from the disc counts; a line, block or file the console cannot read is **refused**: the disc's
value stays, the Mod Bay's Warnings tab shows the mod's file as `misfit` and `mods report` has a `guard` line saying why. The disc's
file is always the base (`merge=0` does not apply to these). `SA_MODS_DATAFILES=0` brings the old whole-file replacement back
(`SA_MODS_GUARDS=0`: the last mod's file as it is). Code: `src/game/sa_mod_datafiles.cpp`; check: `python3 tools/datafiles_check.py`.

| File | Key | PS2 vs PC | What the loader does |
|---|---|---|---|
| `timecyc.dat`, `timecycp.dat` | weather x hour (row n = weather n/8, hour n%8) | console row: 52 values; PC row: 58 (`Amb_bl` and `Amb_Obj_bl`, 3 values each after `Amb` and `Amb_Obj`, are PC only). 23 weathers x 8 hours both | 58 columns: the 6 PC-only values are dropped, the row is merged; 52: as it is; 51 (the last value, `DirMult`, left out): the disc row's is added; other counts: refused. Integer columns are rounded and limited to 0-255 (the console reads them with `%d`, a `22.0` would shift the rest of the row), a non-number refuses the row. A file with fewer rows is matched by its `//// WEATHER_NAME` headers (8 rows each); without headers, or with the 24-hour layout (552 rows, needs a PC plug-in), refused as a whole. Both tables are the same layout. The screen filter strengths (Alpha1, Alpha2) above 128 are halved: full is 255 on PC, 127 on the PS2 |
| `ped.dat` | ped type | same layout | a type's `Hate / Dislike / Like / Respect` lines replace the disc's when they differ; a relation to a type the disc's file does not name, or a new type, is refused (the game reads a fixed list in order) |
| `pedgrp.dat`, `cargrp.dat` | the group's `# POPCYCLE_GROUP_...` comment (position if a line has none) | same layout; the PC game has the same groups | names that are no model of the game (`peds.ide` / `vehicles.ide` of the disc and what the mods add) are left out, a group with none left is refused, at most 32 names a group |
| `pedstats.dat` | `STAT_` name | same: name + 10 values | other column count refused, new names refused |
| `melee.dat` | `START_COMBO` name, `START_LEVELS` | same layout | the block replaces the disc's when it differs; a block whose lines or number of columns differ from the disc's is refused |
| `object.dat` | object name (the lines before the first `*` line, which ends the table) | same columns (17, or 24 with the breakable columns) | changed lines replace the disc's; at most 64 new objects are added (the game's table size is not known), a non-number or other column count is refused. PC defaults that differ from the PS2's (a `0` where the PS2 has the breakable `200` ...) count as changes |
| `surface.dat`, `surfinfo.dat`, `surfaud.dat` | surface name | same layout | other column count refused, new surfaces refused |
| `popcycle.dat` | zone, Weekday / Weekend, row | same layout | rows replace the disc's; 22-25 numbers a row accepted, other counts / non-numbers refused |
| `plants.dat`, `procobj.dat`, `shopping.dat`, `statdisp.dat` | surface + plant definition; surface + object; section path + item; stat + condition + occurrence | same layout | changed lines replace the disc's, other column counts and new lines refused |
| `animgrp.dat` | group name | same layout | the animation names of a group replace the disc's; another file name, type or animation count refused |
| `stream.ini` (in the disc's root) | setting name | the PC game's copy holds PC tuning under the same names | a changed setting counts only in range: `pe_lightchangerate` 0 to 0.01, `pe_lightingbasecap` and `pe_lightingbasemult` 0 to 1 (disc 0.35 and 0.4; a pack's 10.35 and 10.5 turned the outdoor world white), border sizes 0 to 8 (disc 8; the PC game's 16 doubles the blur offset), `pe_bRadiosity` 0 or 1, `def_brightness_*` 0 to 512. `memory`, `devkit_memory` and `vehicles` always stay the disc's (the port has its own model memory setting) |
| `water.dat`, `water1.dat`, `decision/allowed/*.ped|.grp` | whole file | the console's `water.dat` / decision files are compiled tables (`data values2:`); the PC `water.dat` is a text quad table (`processed`) | the mod's file is used only when it starts like the disc's; the PC `water.dat` is refused (not converted) |

Not on the disc, so a mod's copy matches no file and is listed as unmatched ("matches no file of the disc"): `particle.cfg`,
`fistfite.dat`, `waterpro.dat` (binary, PC only), the PC audio tables (`AudioEvents.txt`, `BankLkup.dat`, `PakFiles.dat` ...; the console
plays its own banks) and `*.fxp` / `effects` data. `decision/pedevent.txt` is a `.txt` and is never read as data.

PC data files read by the PS2 game's parsers can do harm the PC game does not suffer, so the merge **guards** mod lines
(the log and `mods report` list each one as `guard`; `SA_MODS_GUARDS=0` applies the lines as shipped):

| File | Guard | Why |
|---|---|---|
| `vehicles.ide` `cars` | the disc's vehicle type stays for the disc's ids (`cement` stays `car`, `monster` stays `mtruck`) | the game still loads the disc's model; a cement truck as `mtruck` looks up monster-truck parts the model has not got |
| `vehicles.ide` `cars` | a line with a non-number in a number column (`--1`) is not applied | the game's reader stops at it and leaves the rest of the line's values stale |
| `vehicles.ide` `cars` | a negative frequency or a wheel model below -1 keeps the disc's value | untested values on the PS2 |
| `carcols.dat` | `col` entries past the 128th are not applied | the colour table holds 128; the next one overwrites the wheel table |
| `carmods.dat` `mods` | at most 62 parts a line (16 with `SA_CARMODS_WIDE=0`) and at most 500 characters a line (whole trailing parts are dropped, logged once per model); lines for a vehicle `vehicles.ide` does not know are not applied | the game reads 512 bytes a line: a longer line is split and a cut part name repeats the previous id; parts past the table overwrite the next field of the car's model info; an unknown car makes the game write near address 0 |
| `*.ide` `objs` / `tobj` | texture dictionary `vehshare` becomes `vehicle` | the disc has no `vehshare` dictionary: the streamer would wait for it |
| `*.ide` `weap` | the `weap` lines of a mod's other IDE files (`Weapons.ide`, `wpanims.ide` of PC weapon packs) are merged into `DEFAULT.IDE` by id instead of being loaded as a file of their own; a disc weapon keeps its model and texture names; an animation file the disc has no `.ifp` for (`ar15`, `twobar` ... of PC animation add-ons) keeps the disc's (a new weapon id with one is refused); new weapon ids: up to 257, see [MODS_IDS.md](MODS_IDS.md) "New weapons". `SA_MODS_WEAPIDE=0`: as shipped | every `weap` line makes a new weapon model info and the store has no bound check: the second extra one was written past it and the game stopped at boot |

The merged result is written to `mods/.cache/merged/<disc path>` so it can be checked. `handling.cfg`, `weapon.dat` and
`pedstats.dat` are read again while the game plays (see "Changing mods while playing"); the other data files are read once when the
game starts: a change needs a restart (`mods reload` only prepares it).

### Effects (Effects Loader layout)

The PC plug-in *Effects Loader* adds particle effects from `models/effects/<folder>/*.fxs`, one effect a file, with its
pictures (`.png`, `.dds`, `.tga`) beside it. This version does that itself: when the game reads `models/effects.fxp`, the
mods' effects are added to the disc's list (an effect of a disc name takes its place), and the pictures they name go into
`models/effects.txd` as console textures, at most 128 x 128 (bigger ones are scaled down). The plug-in's own `.asi` is not
needed. A change shows after a restart. `SA_MODS_FX=0` switches it off. An archive with `models/effects/` next to
`modloader/` installs that folder as one more part of the pack, "<pack> - Effects". That part is switched on like the others (up to 0.1.2 it was
installed switched off, so such a pack's effects, the snow of SA Snow Conversion, did not show until it was switched on).

### A script's own texture dictionary (models/txd)

A PC CLEO script may load a dictionary of its own with `LOAD_TXD_DICTIONARY` and draw its pictures on the screen (Cold Water
of SA Snow Conversion: a frost picture over the screen while the player swims in icy water). A mod's
`models/txd/<name>.txd` that the disc does not have is served to the game as `models/txd/<name>.txd`: a PC dictionary is
made a console one on the way (32 bits a pixel, at most 256 x 256; bigger pictures are scaled down), so the game's own
commands load and draw it. Read at start: a change shows after a restart. `SA_MODS_SCRIPT_TXD=0` switches it off.

## PC-format files

A model (`.dff`, RenderWare 3.6 with vertex arrays) or texture dictionary (`.txd`, Direct3D 8 / 9: DXT1 / 3 / 5, 8888, 888,
565, 1555, 4444, 555, luminance, 8 and 4 bit palettes) made for the PC game, named after a model of the disc
(`cadrona.dff` + `cadrona.txd`, `mp5lng.dff` + `mp5lng.txd`), is **drawn by the host model drawer**. The game itself never
reads the PC file: it keeps loading, animating, colliding and damaging the disc's model, and when it draws one of that
model's parts the drawer draws the PC part of the same frame name instead, with the game's own lights and colours:

- Loading is lazy. A scan only checks the PC files' headers; a worker thread then works out which disc meshes each PC
  model replaces (the 368 models of a large vehicle pack: about half a second, while the game runs). A model's meshes and
  textures are read the first time the game draws that model (a few to ~60 ms on a worker; up to min(4, threads - 2) workers load at once, the most wanted model per triangle first, `SA_MODDRAW_WORKERS=1` = one worker as before; `moddraw status` shows `ready_ms`); until then the disc's model
  is drawn. Models not drawn for a while are dropped again when the loaded ones pass `SA_MODDRAW_BUDGET_MB` (768 MB; on a computer it is a third of the RAM, `SA_MODDRAW_BUDGET_AUTO=0` keeps 768) and never a model drawn in the last 10 s.
- Live: `mods reload`, the mod manager's switches and installs change the drawn models while playing, with no restart. A
  model switched off while its car is on screen goes back to the disc's model with the next frame; its textures and meshes
  are released.
- A model with a moving texture (the file begins with a UV animation dictionary: neon signs, running water, light chains) is drawn
  with its texture moving, as on the PC: each material with the UV transform effect follows its animation, looped on the clock.
  `SA_MODDRAW_UVANIM=0` / `moddraw uvanim off` make them stand still (as up to 0.1.2); `moddraw uvanim` counts the moved draws.
  A PS2-format file of this kind goes to the game as it is, which moves it.
- Placement: each part is placed against the car's chassis. The game's motion of the disc part from its rest pose (a
  door's swing, a wheel's spin, steer and suspension) is applied to the PC part's own rest pose, so a PC car of other
  proportions keeps its own wheel positions and hinges (`SA_MODDRAW_PLACE=0`: each PC part on its disc part instead).
- Part names: `body` / `body_vlo` stand for `chassis` / `chassis_vlo`, `bonnet_hi_ok` for `bonnet_ok`. Where the PC file has
  no frame of the disc part's name, the part is found the way the PC game finds it, by the frame tree: the body may be called
  `chassis_ok`, `body_hi_ok` or anything below `chassis_dummy` (its biggest mesh that is no door, bumper, bonnet, boot,
  windscreen or wheel), a wheel anything below `wheel_rf_dummy`. Every other PC mesh is drawn on its nearest matched parent
  (else on the body), and the disc car's parts the PC file lacks are hidden. Lamp glows come from lamp dummies only, not from
  meshes that carry a lamp's name. `SA_MODDRAW_CARPARTS=0` / `moddraw carparts off`: names only, as before.
- A disc part with no PC part of its name takes the nearest PC part of the same kind (door, bonnet, boot, bumper,
  windscreen ...), never one of another kind (`SA_MODDRAW_HINGEKIND=0` / `moddraw hingekind off`: any part, as before).
- Paint: PC parts painted in the secondary colour (rims of many mods) take the car's secondary colour, also when the disc
  car itself is one colour (`SA_MODDRAW_SECPAINT=0` / `moddraw secpaint off`: the primary colour, as before).
- Damage: a damaged disc part (`door_lf_dam`) of a PC car with no damaged variant of it keeps the PC car's intact part, as the
  PC game does, instead of disappearing (`SA_MODDRAW_DAMOK=0` / `moddraw damok off`).
- Glass and other see-through parts: the "Car mods look" reflection follows the material's own reflection texture (a dark one
  keeps the glass dark) and the reflection and highlight show at the material's transparency (`SA_MODDRAW_ENVOWN=0`,
  `SA_MODDRAW_PASSALPHA=0`: as before).
- Far away: a PC car with no `_vlo` part shows the disc car's low-detail model beyond about 80 m (the PC game shows only its wheels
  there).
- Damage: the game switches a part from `_ok` to `_dam`; the PC file's `_dam` part is drawn where its `_ok` part is (PC
  files often keep the damaged variant a few metres beside the car; `SA_MODDRAW_DAMREST=0`: the file's own place). A
  `_dam` part the disc car has no part for is never shown. A part the game knocks off (a door, a bumper) is no longer drawn
  on the car. A wrecked car takes the game's burnt colour.
- Waiting for the chassis: the game draws some parts of all nearby cars in one run (the wheels of every car, then the
  bodies); each car's parts wait for its own chassis (`SA_MODDRAW_WAITALL=0`, `moddraw waitall off`: a part of another car
  drew what waited at the disc car's places, e.g. wheels outside the arches). Parts that come after other cars' chassis
  (the game draws parts with glass - doors, windows - in a later pass) are placed against the car drawn lately that they
  sit on (`SA_MODDRAW_RECENT=0`, `moddraw recent off`: drawn unplaced, as before).
- Frame sync: the parts of a PC car wait for their chassis within the same game frame (a chain's frame is the game's frame
  counter when the chain was kicked), a part is drawn once per car, and parts whose chassis never comes (a far car, drawn
  as its low-detail chassis) are drawn at the start of the next frame, every frame. Before, they waited 20 ms of host time,
  which at 100+ fps piled several frames up and drew them in one frame out of four or five (far cars flickered), and parts
  drawn before a chassis took the previous frame's chassis (`SA_MODDRAW_FRAMESYNC=0`, `moddraw framesync off`: as before).
  `moddraw trace N` lists each drawn part with its frame, path (chassis / direct / waited-placed / recent / UNPLACED) and
  placement; `moddraw sigs NAME` lists a model's console meshes with the models that share their signature.
- Car identity: the wheels of a dozen cars (and some doors, bumpers) are one console mesh, which its signature cannot attribute
  to a model. The chain names every mesh packet by its guest address, and each address belongs to exactly one loaded vehicle
  model: the game's vehicle model infos lead (clump, atomics, geometry, mesh records) to each packet's address. A part is now
  drawn as its owner's PC part, never another car's (no more fire truck wheels on a Willard), and as the console part when the
  owner has no PC model. `SA_MODDRAW_CARID=0`, `moddraw carid on|off`: the first model of the signature, as before.
  `moddraw` status shows `id_changed` (marks given to the owner instead of the first model), `id_no_pc`, `id_unresolved`
  and `wrong_model_parts` (parts drawn for a car, found by its matrix, whose model differs); `moddraw idreset` zeroes them.
- Door and bonnet spelling: a PC file that spells a frame another way than the disc (`bonet_ok` for `bonnet_ok`, as in the
  Tofas) gets that part drawn on its hinge; any other unmatched `_ok` / `_dam` part is taken as the part of the same state
  whose hinge sits nearest (within 0.9 m), so it no longer hangs open in front of the car on the chassis' rest pose
  (`SA_MODDRAW_HINGE=0`, `moddraw hinge off|on|generic`: as before; models are made again when it changes; `moddraw reload`
  makes them again by hand). `moddraw notes NAME` says which parts were matched this way.
- Bright light: the vehicle light scale (`litk`, default 3, made for dark HD textures) pushed a white or pale paint past full
  white in a bright scene, a flat near-white body. Above a knee the total light is now compressed towards just under white,
  every channel by the same factor; at the usual light nothing changes (`SA_MODDRAW_KNEE=0`, `moddraw knee off`: as before).
  `moddraw lightlog N` prints the game's vehicle light of the next N draws; `moddraw notes NAME` shows each texture's mean
  luminance (`lum`).
- Vehicle found for a chassis: the vehicle object (colours, lights, damage) is looked up by the chassis' camera depth; only a
  vehicle of the chassis' own model is accepted now (`SA_VEHFEAT_MODELCHECK=0`, `moddraw modelcheck off`: any model, as
  before). `moddraw` shows `veh_model_rejects` and `knee_draws`.
- Shared disc meshes: several disc cars use the very same mesh for some parts (a taxi's doors and bonnet are a police
  car's). Such a part is drawn as the part of the car it sits on, and hidden only if that car's PC model has none
  (`SA_MODDRAW_SHARED=0`, `moddraw shared off`: the first model found, which could leave a taxi without its bonnet).
- Car colours: PC materials with the standard colour tags (primary 60,255,0; secondary 255,0,175; tertiary 0,255,255;
  quaternary 255,0,255; the four light tags) take the colour the game gives the disc car (the chassis' tags for every
  part; a secondary tag the disc car does not have takes the primary colour; the tertiary and quaternary tags, which PC
  cars put on tyres and window glass, stay neutral). HD vehicle packs: the environment-map shine is capped at 0.35 of the
  material's coefficient (such packs give every material 1.0) and follows the scene's ambient light, and `extra1..N`
  variation parts or rust / scratch layers of a damaged panel that the disc car has no part for are not drawn
  (`SA_MODDRAW_CARFIX=0`, `moddraw carfix off` for colours and shine: the old behaviour). `moddraw notes NAME` lists how a
  model's parts were matched and the PC materials.
  A disc car whose only wheel part is named `wheel2` (Buccaneer) is treated as the disc's shared wheel, so the PC wheel is drawn
  at every wheel dummy and the disc wheel no longer shows beside it as black blobs (`SA_MODDRAW_WHEELN=0`, `moddraw wheeln off`:
  the old behaviour, read at model load).
  A PC car with a wheel of its own at each dummy (`wheel_lf` ...: the Peugeot 405) rolls all four wheels the same way as the car
  travels; the left wheels, which the disc car draws half turned, used to roll backwards (`SA_MODDRAW_WHEELSPIN=0`,
  `moddraw wheelspin off`: as before). `moddraw trace` lists each such wheel's spin angle (`wheel spin:` lines).
  The light on a PC car is scaled by `litk` (default 3; the game's car light is ambient only by day and was written for the disc
  textures, so HD cars came out far darker than the disc car; `SA_MODDRAW_LITK=1`, `moddraw litk 1`: as before). A car part
  whose packet carries no light (bus, fire truck) takes the last light another car part had instead of being drawn black
  (`SA_MODDRAW_AMBFB=0`, `moddraw ambfb off`).
- The car's physics, hitbox and wheel positions stay the disc car's; the PC model is only drawn on it. A PC car whose wheel
  dummies sit higher or lower than the disc's is lowered / raised by the mean difference so its wheels stand on the road
  instead of hovering (visual only; `SA_MODDRAW_FIT=0`, `moddraw fit off`: the model's own origin). Length, width and
  wheelbase are not changed: an HD car with a shorter wheelbase than the disc car has an invisible hitbox beyond its bumpers.
  `moddraw bounds NAME|all` prints, per model, the PC body box, the box of the PC file's collision chunk (COL3, which the
  game does not use), the disc chassis sphere and each wheel dummy in both models, to see how far they differ.
- Cost of a big vehicle pack (hundreds of PC cars, 60-130 meshes and 20k-100k triangles each): a rescan (every mod switch in
  the manager, `mods reload`) no longer reads the pack's models again. PC models and dictionaries the host drawer already
  accepted are remembered by path, size and modification time (`SA_MODS_PCCACHE=0`: read every scan, as before), and when
  a rescan leaves every PC file as it was (a script mod switched, a setting changed) the model registry is kept as it is
  instead of being made again (`SA_MODDRAW_KEEPREG=0`: made again every time). A changed, added or removed PC file still
  remakes the registry; the models that did not change stay loaded. Each scan's time is in the log
  (`scan: ... [scan N ms, adopt N ms]`).
- Distance LOD of PC vehicles: a mesh of a PC car that is farther than 12 m and whose bounding sphere is smaller than
  0.4 % of its distance (about 4 pixels of radius at 1080p) is not drawn; lamps and the steering wheel always are, cars
  nearer than 12 m are drawn in full. `SA_MODDRAW_LOD=0` / `moddraw lod off`: every mesh is drawn (as before);
  `SA_MODDRAW_LOD_K`, `SA_MODDRAW_LOD_NEAR` or `moddraw lod K [NEAR]` change the two numbers; `moddraw status` shows
  `lod_seen` / `lod_skipped`.
- Texture memory: a model's textures from a PC dictionary live on the GPU only; the CPU copy is dropped once the renderer
  has uploaded it, and decoded again from the file (that one texture, on its own thread) if the GPU needs it again, for
  example when anisotropic filtering is switched. `SA_HOST_TEX_DROP=0` keeps the CPU copy; `moddraw status` shows
  `host_tex_cpu_mb`, `host_tex_dropped`, `reloads_*`. Nothing is downscaled or evicted for memory by default.
- Disc parts the PC car does not have are hidden when the PC car has its own chassis (bumpers, doors, exhaust, plates,
  extras ...), except wheels, the low-detail chassis and moving parts of special vehicles (rotors, propellers, `misc_`
  arms, boats' moving parts), which the disc model keeps drawing (`SA_MODDRAW_HIDE=0`: keep them all). PC parts with no
  counterpart on the disc model (`interior`, extra glass, hubs) are drawn with the part their frame hangs below (else the
  chassis).
- Cutscene cars: PC `cs*.dff` / `cs*.txd` (`cstaxi92`, `cscopcarla92`, `csgreenwood` ...: the cars of `CUTSCENE.IMG`) are
  drawn in cutscenes like the game's cars: the parts the cutscene animates (doors, wheels, the bonnet) follow it. Some of
  them are drawn by the cars' own programs, the others by the game's object program (`moddraw progs` lists which;
  `SA_MODDRAW_CUTPROG=0`, `moddraw cutprog off`: the object program not told apart, as before). Their textures come
  from the shared vehicle textures as well, so install a PC `vehicle.txd` with them. A cutscene car whose disc parts are
  the very same meshes as a game vehicle's (the cutscene police car's wheels and doors are `copcarla`'s) is also used for
  those parts of that game vehicle when no PC model of the game vehicle is installed.
  A PC car mod of a game vehicle reaches its cutscene car too: with `copcarla.dff` installed and no
  `cscopcarla92.dff`, the police car of the opening cutscene is drawn with the PC `copcarla`. The cutscene car is found by
  its name: `cs` + the vehicle's name, with a number behind it left out (`cstaxi92` is `taxi`) or the vehicle's name as its
  start (`csgreenwood` is `greenwoo`). A PC `cs*.dff` of its own wins. The other cutscene models are known to the car
  identity too, so a mesh a cutscene car shares with another vehicle (the cutscene police car's wheels are `feltzer`'s) is
  no longer drawn as that vehicle's PC part. `SA_MODDRAW_CUTCAR=0`, `moddraw cutcar off` then `moddraw reload`: as before;
  the `moddraw` line shows `cutcar=` and `cut_aliases=` (cutscene cars drawn with a PC car).
- Muzzle flash: a PC weapon's `gunflash` atomic (also `muzzle*`, `flash`) is drawn with the game's flash: the game draws
  the disc weapon's `gunflash` part every frame with alpha 0 and raises the alpha at a shot (fading out over ~15 frames),
  so the PC flash takes that alpha and is skipped at 0 (before, the PC material's opaque alpha showed the flash all the
  time, as if CJ held a firing gun). A PC flash below a disc part that is not a flash is not drawn.
  `SA_MODDRAW_MUZZLE=0` / `moddraw muzzle off`: as before; `moddraw muzzle`: the switch and the flash meshes drawn / skipped.
- A one-part PC model (a weapon) replaces the disc model's biggest part whatever their frame names (the muzzle flash
  stays); a two-part upgrade (`fbmp_a_f` with its `_dam`) whose frames carry another part's name maps intact to intact.
- Textures come from the model's own `.txd`, then from a PC `vehicle.txd` in the mods (the shared vehicle textures:
  lights, plates, tyres; a loose PC `models/generic/vehicle.txd` is given to the drawer, never to the game), then from any
  other PC `.txd` in the mods. What no PC `vehicle.txd` brings of the shared vehicle textures comes
  from your own disc's dictionary of that name (`SA_MODDRAW_DISCVEH=0`: small made-up pictures, as before).
- Shine: materials with the PC environment-map effect get an additive environment pass (`vehicleenvmap128`), 0.15 times the
  material's coefficient (`moddraw env 0.3` changes it while playing, `SA_MODDRAW_ENV=0` turns it off).
  Weapons, held items and other models that are not cars (a one-part weapon pack such as black metal with a flat blue sky
  reflection) use the environment texture named in the material (their own `.txd`, then the shared one, then
  `vehicleenvmap128`) and the coefficient as given, without the car cap and ambient dimming
  (`SA_MODDRAW_ENVOBJ=0`, `moddraw envobj off`: the car's shine for them too).

Peds (skinned models: a PC `fam1.dff` + `fam1.txd`, any ped of `peds.ide`):

- The game keeps its own ped (collision, animations, ids, the console skin); the drawer skips the console ped's meshes and
  draws the PC mesh skinned with the bones the game computed for that ped this frame (the console skin's bone matrices, as
  uploaded for the draw). Each PC bone is matched to the console bone of the same HAnim node id (1 pelvis, 5 head, 24 right
  hand ...: the PC and the console skeletons of SA share them). A PC bone the console ped does not animate (an extra bone,
  the root) keeps its rest pose under its parent.
- Where the bones are read: the console uploads the matrix of HAnim node k (in the console skin's node order) into VU1 palette
  slot k + 1; slot 0 is not a bone. Until 2026-11-28 the drawer read node k at slot k, so every bone took the matrix of the
  node before it: harmless where that node is its parent and does not turn (spine, arm, leg chains), wrong where it is not
  (right clavicle took the left index finger, right thigh the left toe, the breasts the right finger, the left clavicle and
  the face bones the head / brows, the jaw never opened or closed with its own animation). That was the "broken PC peds"
  (bent limbs, hunched posture, mouths stuck open) seen with every PC ped pack, e.g. *Originals skins* (296 skins of the disc
  peds, same skeleton as the disc's: same node ids, order and bone offsets). `SA_MODDRAW_PED_PALBASE` / `moddraw palbase N`:
  `1` (default), `0` the old reading (A/B). `moddraw pedcheck NAME` (twice) prints, per base 0 / 1 / 2, the mean distance error
  of each bone from its parent bone against the rest skeleton: the right base reads about 1 mm, a wrong one decimetres on
  the bones listed. Animation packs (YK22 and other `ped.ifp` replacements) are not involved: they drive the game's
  skeleton, which the console peds and CJ draw correctly with or without them.
- Disc peds whose skin does not use the pelvis (`omori`, `hfori`, `hmori`, `ofost`, `pulaski`, `sbfori`, `swmori`: the console
  uploads no pelvis slot for them) have three bones with no posed bone above them: the spine and both thighs. Each is posed
  from its own console matrix, and the root / pelvis follow the spine. Until 2026-12-04 only the first of them in the PC
  file's frame order was posed and the other two stayed in the bind pose with everything below them: *Originals skins* lists
  its frames breadth-first (right thigh first), so these 7 skins walked in the T-pose with only the right leg moving (a PC
  file listing the spine first would have walked with stiff legs). `SA_MODDRAW_PED_TOPS=0` / `moddraw pedtops off`: the old
  way (A/B).
- Bone matrices that do not hold the ped's bone: bones are rigid, so a matrix that puts its bone at another distance from its
  parent bone than the console's rest skeleton (or squashes it to nothing) is not used. With the palette base above such
  reads should no longer happen (the cases seen before, the Misterix peds' clavicles, right thigh and face bones, were the
  base); the check stays as a guard: the bone keeps its rest pose under its parent and is turned toward its child
  bone, instead of throwing its vertices into long strips and spikes. `SA_MODDRAW_PED_FIX` / `moddraw pedfix` while playing:
  `1` / `on` (default) this check, the console bones' matrices otherwise; `2` / `own` also poses the PC skeleton as the PC
  game does (the console bone's rotation under its parent at the PC model's own bone offsets: arm length, shoulder width,
  spine; keeps the shape of a PC model of other proportions, but a matrix that reads rigid while holding another pose then
  moves the whole limb below it); `0` / `off` the console bones' matrices used whole, as before (a PC bone with no console
  bone up its hierarchy stops the PC ped from being drawn). `python3 tools/ped_pose_check.py` checks the posing on synthetic
  skeletons (`--dff PC.dff CONSOLE.dff`: two real skeletons' bone offsets side by side).
- Up to 4 weights per vertex, any number of materials (face, hair, clothing parts of one skin), several skinned atomics,
  and rigid parts (a hat, glasses) hanging below a bone frame, which move with that bone. Skinning runs on the CPU (a
  20,000-triangle ped: well under a millisecond); lighting is the game's (sun, ambient, the ped's darkness and fade).
- Falls back to the console ped: when the bone mapping is incomplete (a PC bone with no console bone up its hierarchy),
  when the PC file has no skin or no HAnim hierarchy, when a PC model without skin is named after a ped, or when the game's
  bone matrices never read sane for that model. The log says which.
- `moddraw peds off` / `on` switches between the PC and the console peds while playing; `moddraw peds` lists the PC peds
  (bones, draws); `moddraw pedcheck` (twice) reports how the game's bone matrices sit against the rest skeleton and how far the
  skinned vertices reach (`moddraw pedcheck NAME`: that model). A ped's later mesh packets that upload palette slots are merged into the snapshot
  (`SA_MODDRAW_PED_PALMERGE=0` / `moddraw palmerge off`: the first mesh's palette only); `moddraw palettelog N` lists the slots each mark changed.
  `SA_MODDRAW_PEDS=0`: skinned PC models are mapped as before this feature (one rigid part in its rest pose).
- Limits: CJ is built by the game from clothing pieces, so a PC `player.dff` is not drawn (CJ stays the console model);
  special characters loaded by name into the special slots are drawn only when their name is a disc model; point and spot
  lights (night street lamps on peds), the environment map and PC-only shading are not applied to PC peds; no level of
  detail beyond the PC file.

Map objects and buildings (a PC `lamppost3.dff`, `carlshou1_lae2.dff`, `veg_palm04.dff`: any model of the map's IDE files,
as Mod Loader replaces them):

- The game keeps the disc's object (collision, its place in the map, breaking, effects such as lights and particles of its
  2D effects); the drawer skips the disc object's meshes and draws the PC model at the same place, with the game's own
  lighting of buildings: the PC file's prelit colours (its day colours and, when it has them, SA's night colours) blended by
  the game's time of day as the disc's buildings are, the game's brightness, fog and fade-in. A PC model without prelit
  colours gets a plain light from above.
- Which disc models count as map objects: those the game draws with its building programs (static buildings, dynamic
  objects such as lamp posts, fences, doors, trees and other plants); the drawer tells them apart by the disc model's
  compressed vertex positions. `worldobj list` shows the matched ones.
- Several atomics: a disc object of one part (nearly all of them) takes the whole PC file (its biggest atomic in the disc
  part's place, the others where they are in the file); `_vlo` parts and damaged variants with an intact sibling are left
  out.
- Textures: the textures a map object's PC model names are looked up in a PC `.txd` named after the model
  (`lamppost3.txd`, used by the drawer only), then in any PC dictionary of the mods, e.g. one named after the object's disc
  dictionary (`dynsigns.txd`, which also replaces that dictionary's textures on the disc models by name). Alpha textures and
  materials with alpha are drawn blended; the game's alpha test for the object's material stays as the game set it.
  When no mod has one of the textures (a mod that brings the model alone and counts on the PC game's own textures), the
  disc's object is drawn with the disc's textures; the log says `the disc's object is drawn` and names the textures.
  `SA_MODDRAW_WORLD_NOTEX=1` draws the mod's model in plain colours instead. A new object (no such name on the disc) is
  always drawn as it is.
- Level of detail: the low-detail models of the map (`lod*`) are models of their own; a PC `lod*.dff` replaces the distant
  model, otherwise the disc's low-detail model is drawn at a distance.
- `worldobj off` / `on` switches between the PC and the disc objects while playing; `SA_MODDRAW_WORLD=0` leaves every map
  object to the disc (the PC files of map objects are not drawn, a PC `.txd` named after a model is not used).
- Limits: environment-map (shiny) and UV-animated materials of the PC file are drawn plain; a disc object drawn by another
  program than the building ones is drawn with the vehicle lighting (`worldobj list`: "other programs"). New map objects (models
  the disc has no name for) are supported: a free PS2 id, a console stand-in the drawer replaces, the mod's own IDE / IPL / COL
  served as new disc files ([MODS_MAPS.md](MODS_MAPS.md) "New objects"); timed (`tobj`) and animated
  (`anim`) ones too; not supported are skinned models as objects.

### Paintjobs

The game's own paintjobs (the garage, a script's `GIVE_VEHICLE_PAINTJOB`, F5 Vehicle > Tuning > Paintjob) give a car one of its remap
dictionaries (the disc's `sultan1.txd` .. `sultan3.txd`; a model has up to 4). A PC car's body material uses a texture whose name
starts with `remap` (`remapsultanbody256`); a PC mod gives the paintjobs as dictionaries beside the car:

```
sultan.dff  sultan.txd         the car; its txd holds remapsultanbody256 (the unpainted look)
sultan1.txd sultan2.txd ...    paintjob 1, 2 ...: each holds the texture that replaces every remap texture of the car
sultanpaintjob4.txd            the same, the other usual spelling (also sultan_paintjob4.txd, sultan_4.txd)
```

- A car with a paintjob drawn by the host takes the texture of the dictionary of that number (n = the game's paintjob + 1). The
  texture is picked by name (`sultan2body256`, then the material's name without `remap`), else the dictionary's only or first
  texture. Paintjob 0 (none) keeps the car's own remap texture. The car's colours still tint it, as the PC game does.
- Paintjobs the disc car has no slot for (`sultan4.txd`, `sultanpaintjob5.txd`): they work too, on the host side only. F5 > Vehicle >
  Tuning > Paintjob lists them after the game's (for a car the drawer has drawn); choosing one removes the game's own paint and
  keeps the choice for that vehicle until it is gone.
- These files used to report "matches no file of the disc"; they are now "PC-format texture dictionary: loaded by the host drawer".
- Only PC cars drawn by the host have it; a disc car with a PC `sultan1.txd` keeps its own paint (use a PC `sultan.dff`), and
  vehicle features must be on (`SA_VEHFEAT=0` leaves the car unknown to the drawer). Peds, boats' and bikes' remaps are as any car's.
- `paintjobs` on the control channel: the switch, the PC paintjob files seen, the models learned; `tuning paintjob N` sets the
  player's car's paintjob (0-based, -1 none). `SA_PAINTJOBS=0`: off (as before).

### Vehicle features

PC cars drawn by the host get the features of the PC game's vehicle plugins (ImVehFt-style), driven by the game's own
vehicle state. All are on by default; F2 Gameplay > Vehicles > Vehicle features switches each, `SA_VEHFEAT=0` turns them all off.

- Steering wheel: a part named `movsteer` or `movsteer_<factor>` (`movsteer_2.0`) turns about its frame's y axis (the
  steering column) by the front wheels' angle times the factor.
- Wheels, doors, bonnet, boot, bumpers, suspension: they follow the disc car's own frames (steer, spin, travel, swing,
  damage) as described above; nothing extra is needed.
- Lamps, by material colour: head lamps (255,175,0 / 0,255,200) light when the game turns the car's lights on; tail lamps
  (185,255,0 / 255,60,0) with the lights, and brighter when braking if the car has no brake lamps of its own; brake lamps
  (184,255,0 / 255,59,0) when the game lights its own cars' brake lamps (a driver braking, handbrake off; a parked empty
  car stays dark, `SA_VEHFEAT_BRAKE_OLD=1`: lit by the pedal or the handbrake as before); reverse lamps (255,173,0 / 0,255,198) when reversing; turn
  signals (front 183,255,0 / 255,58,0, side 182,255,0 / 255,57,0, rear 181,255,0 / 255,56,0); fog lamps (255,174,0 /
  0,255,199, with the headlights when "Fog lights" is on). The first colour of each pair is the left lamp. A lit lamp is
  drawn at full brightness whatever the lighting, with the `...lightson` texture where there is one; an unlit lamp of the
  extra colours is drawn in a plain lens colour. Lamps the game counts as broken (crash damage) stay dark.
- Taxi sign: a "taxi" texture (`taxi_detail`, not the body's remap paint) on the sign part or the extras lights up while
  the game has the taxi's light on (free for hire).
- Emergency lights: a model with several (255 - n, 0, 0) segments (n = 0..15) or `light_em` dummies flashes them while
  the siren is on, left side red, right side blue (ambulance and fire trucks: red and white).
- Glow: lit brake, reverse, turn signal and emergency lamps get a soft additive glow sprite (no depth writes) at the
  lamp's centre; cars without such materials get it at their lamp dummies (`breaklight_l`, `revlight_r`, `indicator_lf`,
  `turnl_*`, `light_em*` ...). Head and tail lamps keep the game's own coronas.
- Turn signals: traffic signals while its wheels are turned into a corner and a second after. Your car: Controls >
  Vehicle keys (default `,` left, `.` right, `/` hazard lights); a left / right signal cancels itself once the wheel has
  turned that way and come back. Only PC car models have signal lamps to light (the colours above): the disc's own cars and
  bikes without such materials show nothing, though the signal itself (`vehfeat`) is on.
- Which vehicle a draw belongs to: the drawer only sees the game's matrices, so at each chassis it compares the camera
  depth row of the chassis matrix with each vehicle of the pool (read once a frame) and takes the one that fits.

`vehfeat` on the control channel shows the switches and how many chassis were matched; `vehfeat cars` lists the cars
drawn in the last second with their state (steer, brake, reverse, lights, siren, signals, broken lamps); `vehfeat steer
off` (`lights`, `indicators`, `sirens`, `glow`, `fog`) switches one while playing; `vehfeat ind left|right|hazard|off`
sets your car's signal. Limits: two cars of the same model side
by side at the same distance and heading can swap states for a frame; the light colours of the extra tags follow the
common PC mod convention and a model using other colours shows its lamps unlit.

`mods list` / the mod manager show such files as "PC-format ...: loaded by the host drawer"; one that is not a PC file
stays refused. `moddraw` on the control channel shows the drawer's counters (models, loaded, MB, loads, placed parts);
`moddraw off` / `on`, `env on|off|F`, `hide on|off`, `place on|off` switch while playing, `moddraw models` lists the loaded
models, `moddraw trace N` the next N parts drawn, `moddraw progs` the parts drawn since its first call by the program that
drew them and model. `SA_MODDRAW=0` turns the drawer off (PC files are refused as before).
`SA_MODDRAW_LOG=1` logs every model's mapping (parts replaced, hidden, kept).

Limits: collision, handling and the wheel radius the physics uses stay the disc model's; Transfender parts are not drawn from PC files yet (paint jobs: see "Paintjobs"); no level of detail beyond the PC file's own `chassis_vlo` (most PC cars
have one; the HD pack's heaviest models are 50,000-200,000 triangles, drawn in full up to the game's LOD distance);
PC-only effects (specular maps, dirt levels) are not drawn; number plates carry the text the game gave the car (on the city's
plate back when a PC `vehicle.txd` is installed; all cars of one model share one plate, as on the console); vehicles whose disc model has no
counterpart part in the PC file (the HD pack's `tram.dff`) stay the disc's model.

## Animations and collision

PC and console San Andreas read the same animation format (`ANP3`, the same compressed frames and bone ids) and the same
`COL2` collision, so these files need no conversion beyond what is described here. Both are checked from the first byte to
the last before the game sees them; a file that fails is not used (the disc's file stays) and `mods report` says why, e.g.
`animation file not used: animation run_civi, bone Spine: frame type 7 (1-4 exist); the disc's file stays`.

**Animations** (`.ifp` named after a disc file: the loose `ped.ifp`, or an archive entry such as `car_chat.ifp`, `bikeh.ifp`):

- Checked: the `ANP3` header, every animation and sequence inside the file, frame types 1-4, names, and that the frame data
  fits the size each animation header gives (the game reads the frames into a buffer of that size). Bone ids outside the
  San Andreas skeleton are allowed (they are not used).
- Merged by name: the game reads the disc file's list of animations, in the disc's order, and each animation the mod
  has (by name, without case) is the mod's. Animations the mod lacks stay the disc's; animations only the mod has are
  dropped (no animation group on the console game names them). A file the disc does not have is added whole; a script
  that asks for its name (`04ED`) gets it. The game sizes an animation block by the first file it
  reads and writes later loads into the same slots, so a file with more animations than the disc's would overwrite the
  next block's; merging keeps the disc's count. The report line says what happened, e.g. `replaces ANIM/PED.IFP; 294
  animations from the mod (61 differ from the disc)` or `... 42 missing in the mod kept from the disc (abseil, ATM, ...),
  25 not in the disc file dropped (...)`.
- A file that has none of the disc file's animations is not used. Uncompressed animations (frame types 1 / 2) are taken as
  they are (the console game reads them; they use about twice the memory).

**Collision** (`.col` named after a disc collision file, e.g. a map mod's `countn2_1.col`):

- Every entry is checked (counts, offsets, face indices against the vertices, face groups).
- The console game reads `COLL` and `COL2` entries only: the first `COL3` entry ends the file and every model after it has
  no collision. `COL3` / `COL4` entries (most PC map and object mods) are rewritten as `COL2` - the same spheres, boxes,
  vertices, face groups and faces, without the PC shadow mesh. `COLL` / `COL2` entries are kept as they are. The report:
  `23 of 23 entries converted from COL3 to COL2 (shadow mesh dropped)`.
- Every face has a light value that lights what stands on it. Map editors often leave it 0 on every face, and CJ is then drawn
  almost black there. An entry whose faces are **all** 0 gets a normal value (day 15, night 2); an entry with any lit face is
  left as written. `SA_MODS_COL_LIGHT=0`: as written.
- Loose vehicle collision files (`hunter.col`, `rcbaron.col` in vehicle packs) match no disc file: the game takes a
  vehicle's collision from its model, on PC as on the console, so they are listed as unmatched.

Switches: `SA_MODS_IFP=0` (animations: only the header is checked and the file is used as it is), `SA_MODS_IFP_MERGE=0`
(checked, not merged), `SA_MODS_COL=0` (collision used as it is, `COL3` included). Tests without game data:
`tools/tests/modconv_test.cpp` (animation checks and merge) and `tools/tests/col3_test.py` (synthetic `COL3` / `COL4`
files converted and compared; `--upgrade` writes a `COL3` copy of a collision file of your own disc for an in-game test).

## Textures

Any texture of the game's texture dictionaries - roads, buildings, vehicles, peds, effects, the HUD - can be replaced by
name, without touching the dictionary:

```
mods/
  hd-roads/
    backalley1_lae.png          replaces the texture backalley1_lae in every dictionary that has one
    lae2roads.txd/
      dt_road.dds               only in lae2roads.txd (a folder named after the dictionary, with .txd)
  hd-vehicle-textures/
    models/generic/vehicle.txd  a PC-format dictionary: its textures replace those of the same names in the disc's vehicle.txd
```

- **Loose images**: `.png` (8 / 16 bit, grey, palette, RGB, RGBA; not interlaced), `.dds` (DXT1 / 3 / 5, BC1-3, 8888 / 888 /
  565-style masks; the top level is used, the mip chain is made here), `.tga` (true colour, grey, colour-mapped, plain or
  RLE). The file name without its extension is the texture's name (case does not matter). A folder named
  `<dictionary>.txd` keeps the images inside it to that dictionary; otherwise every dictionary with a texture of that name
  gets it (`vehiclegeneric256.png` changes every vehicle).
- **Documentation pictures are not textures.** An image inside a folder named like `help`, `doc(s)`, `img`, `images`,
  `screenshots`, `preview`, `tool(s)`, `web` (any level inside the mod), next to a web page (`.html`), or named
  `preview*`, `screenshot*`, `readme*`, `logo*`, `banner*`, `cover*`, `thumb*` is skipped (the mod report says why).
  CLEO Pack V2's help pictures (`tool/img/weapon/fist.png`, `tool/img/tatoo/*.png`) had replaced the HUD fist and CJ's
  tattoos. A `<dictionary>.txd` folder always means textures. `SA_TEXMOD_DOCS=1`: every image counts (old).
- **Same data, other palette.** A disc texture that is not replaced but has the same index data as a replaced one (a
  different palette: Savanna's body shares Tornado's, the flowers icon its pair) keeps its own look; before, it was drawn
  with the replacement. The log lists such pairs. `SA_TEXMOD_CLUT_GUARD=0`: old matching.
  The palette the game sent decides at every draw; when it cannot be told, the texture keeps the picture it had. `texmod pick`
  counts such draws and the pictures that changed. `SA_TEXMOD_PICK=0`: the old choice, which made some textures flicker.
- **Same data, same palette.** Some pictures are in many disc dictionaries and cannot be told apart when they are drawn. When
  the mods have different pictures for them, all get the one most of those dictionaries have (`SA_TEXMOD_VOTE=0`: the first
  dictionary's).
- **PC dictionaries**: a PC-format `.txd` whose name is a disc dictionary (`vehicle.txd`, `particle.txd`, `infernus.txd`,
  `lae2roads.txd`) replaces the textures of the same names in it. A PC `.txd` that comes with a PC `.dff` of the same name is
  the host drawer's (the PC model is drawn with it; the disc's model, if drawn, keeps its own textures).
  One exception: the weapon's HUD picture. A weapon pack keeps `<weapon>icon` (the icon next to the ammo, e.g. `ak47icon` in
  `ak47.txd`) and the sniper's `snipercrosshair` inside the model's txd; the game draws those from the same txd by the same
  names, so they replace the HUD icon and the scope (any size, alpha as made). `SA_TEXMOD_WEAPONICONS=0`: the whole model
  dictionary is left to the drawer (old behaviour).
- **Button icons**: pictures for `ps2btns` (`cross`, `circle`, `l1` ...) and the arrows of a PC `pcbtns.txd` stand in the game's texts in
  place of the disc's icons and of ours (CONTROLS.md "Button prompts").
- **Ground grass**: a PC `models/grass/plant1.txd` changes the grass that grows on the ground. The PS2 game has the same eight
  pictures as two sheets in `particle.txd`; they are put together from the mod's (`SA_TEXMOD_GRASS=0`: off).
- **Shared dictionaries.** The PC game keeps a road's textures in every dictionary that uses them; the PS2 disc keeps one copy in
  a parent dictionary (`genroads_sfse` is empty, its textures are in `sanfranroads`). The parent's texture takes the picture
  most of its users' dictionaries have in the mods, if that mod covers at least half of them. `SA_TEXMOD_PARENT=0`: off.
- A replacement may have any size and need not be square: the game's texture coordinates are mapped onto it. Its alpha is
  used as it is (the game decides whether a texture is drawn with alpha). Loose images win over a PC dictionary's texture of
  the same name; between mods the usual priorities apply.
- **Font sheets** (`font1`, `font2` of `fonts.txd`): many PC packs draw only the letters. A cell the mod leaves blank keeps
  the game's own glyph, so digits, punctuation and accents do not go missing (`SA_FONT_FILL=0`: the sheet as it is). Glyph
  widths stay the game's, except where a mod's letter is clearly wider than the game's: that width follows the letter on the sheet
  (`SA_FONT_WIDTH=0`: the game's widths; not when a mod brings `data/fonts.dat`). More in [LANGUAGES.md](LANGUAGES.md).
- A loose image without any see-through pixel is not used for a disc texture that has see-through parts (more than 2 % of
  its pixels, e.g. HUD icons, tattoos, fences): such files are pictures that only share a texture's name (a CLEO pack's
  tool folder has `fist.png`, `m4icon.png` ... with a white background, which drew opaque squares behind the HUD weapon
  icon). `texmod list` shows them as failed with the reason; `SA_TEXMOD_ALPHA_CHECK=0` uses them anyway. PC dictionaries
  are not checked.
- Live: `mods reload` (and the mod manager's switches) apply a change while playing. A changed file is read again; a
  removed or switched-off one goes back to the game's texture with the next frame. A replacement is read the first time the
  game draws its texture (a few ms, on a worker thread, never on the game's thread; the game's own texture is drawn until
  then).
- **Memory.** A replacement is not dropped to save memory while the mods' textures fit the device (below for when they do not). A 4K picture takes about 85 MB once it is held (pixels and mip
  levels), a 2K one 21 MB; only textures the game has drawn are held, once, on the graphics chip's side (`SA_HOST_TEX_DROP=0` keeps a second copy in memory). At every load and reload the mods' replacements are
  counted (from the file headers; PC dictionaries from their size): the Mod Bay's detail page of a texture mod shows
  "Texture memory: N textures, about X MB if all are drawn", and `texmod mem` lists it per mod. When the total is more than the
  device can take (a safe share of its memory: 60 % of what iOS gives the app, 25 % of a phone's RAM, 40 % of a computer's but
  never the last 6 GB, so 9.6 GB of 24, 6.4 GB of 16 and 2 GB of 8; on a graphics card with its own memory also never more than 60% of that memory, so 4.8 GB on an 8 GB card; `SA_TEXMOD_DEVICE_MB` sets it by hand), at most three quarters of that share are kept: textures not drawn for 10 s are
  dropped, oldest first, and read again when they are drawn (the log says so; `texmod` shows `budget_mb` and `evictions`).
  With `SA_TEXMOD_AUTOCAP=0` nothing is dropped and a warning names the biggest mods in the log, as a toast and in the Reports page:
  switch the biggest one off in the Mod Bay, use a smaller pack, or start with `SA_TEXMOD_MAX_DIM=2048` (the longest side of a
  replacement is shrunk to that when it is loaded; default off). A second warning comes when the memory held after play
  passes the same limit. `SA_TEXMOD_BUDGET_MB=N` sets the cap by hand, for any pack. Measured with RoSA
  Project Evolved (the whole map in HD, 67 GB if all of it were drawn) on a 24 GB Mac: cap 7.4 GB, the game as a whole 8.3 to 10.2 GB
  for as long as it ran (15 minutes, 20 places); with the cap an 8 GB computer gets (1.5 GB) 4.6 GB. 16 GB of memory is the sensible
  least for such a pack; on a graphics card with its own memory the textures are in that memory, which is not looked at.
- **A replacement that cannot be loaded** (file gone, damaged, a format not supported, out of memory)
  never stops the game: the game's own texture is drawn, and `texmod list` shows the file as FAILED with the reason.
  `texmod reload` tries the failures again. A picture with a side longer than the graphics chip takes (16384 px on nearly all) is made smaller.

**CJ's clothes** (a PC mod's `player.img`, or loose PC `.txd` files with the names of its entries): the game builds CJ's
textures itself from skin, clothes and tattoos, so they are not replaced by name. Instead each PC picture is written into
the console dictionary as the game reads it from `PLAYER.IMG` (console size, 256 colours). A texture takes the PC texture of
its name; a dictionary with one texture takes the only PC texture whatever it is called. CJ changes when the game next
builds him (a new start, or a change of clothes). `SA_TEXMOD_CLOTHES=0` turns it
off, shapes included. Loose images (`.png` ...) are not applied to CJ's clothes.

The *shapes* (`.dff`) of a `player.img` replace the disc's piece of the same name, in every slot (hair, hats, glasses, chains, watches, tops, trousers,
shoes). The game mixes and joins them itself, so they follow CJ's movements, his clothes and his saves as the disc's do. A PC piece has three
shapes, Normal, Fat and Ripped, which the game mixes with CJ's fat and muscle; a file with one shape looks the same on a thin, fat or muscular CJ.
The disc's piece stays, and `texmod clothes` says why, when a file has no bone weights, uses bones CJ does not have, or is too big for the
game to stream (about 430 KB once converted, some 2,200 vertices for one piece). A piece with a name the disc does not have is not added: it
has no place in the shops. A clothing mod switched on or off while you play shows at the next change of clothes. `SA_CLOTHES_MESHES=0` keeps the disc's shapes and applies the pictures only.

How it works: the textures of the disc's dictionaries reach the graphics chip exactly as they are stored in the
dictionaries. The game is not changed; when a texture mod is there, the disc's dictionaries are read once (about half a
second, in the background) and each texture's data is remembered by its content, so when the game sends that texture the
renderer recognises it and draws the replacement instead.

Not replaced: textures the game writes itself (number plates: `carplate`, `carpback`), pictures drawn by the game into a
texture (reflections, the radar's map, mirrors, effects that copy the screen), textures of `CUTSCENE.IMG`
(not indexed yet; `PLAYER.IMG`: see "CJ's clothes" above), dictionaries a PS2-format mod replaces (the mod's own textures are drawn), and textures the game does not
send as one piece. A texture whose pixels are identical to another texture's (same data, same palette) is replaced in both
places. A replacement for a texture the game uses as a mask (the radar disc) must keep the mask's shape in its alpha.
Palettes: a PS2 texture is 4 or 8 bit with a palette; a few textures share their pixel data with others under another
palette, and those are told apart by the palette. Mip levels the game sends for distant surfaces are replaced by the
replacement's own chain.

`texmod` on the control channel: counters (replacement files, disc textures they match, decoded, MB, the estimate for all of them, the device's limit, binds drawn with a
replacement); `texmod mem` the estimate per mod; `texmod list` every replacement with where it comes from, how many disc textures it matches, its state
(waiting until drawn, decoded size and time, or why it failed); `texmod hits` which replacements were drawn since the last
call; `texmod find NAME` the disc's textures of that name or dictionary (size, format) - the names to give files;
`texmod probe on` then `texmod probe` the dictionaries the game drew since (`texmod probe DICT`: their textures);
`texmod off` / `on` switches replacing while playing; `texmod reload` rebuilds now. `SA_TEXMOD=0` turns the feature off
(loose images are listed as "planned" again). `tools/tests/make_texmod_test.py` writes test pictures named after textures.

Thumbnails: a later step can draw a picture of a PC model itself (an offscreen turntable) for mods without a `preview.png`:
`registerThumbnailProvider` in `sa_modmgr_catalog.h` takes a function that returns RGBA pixels for a mod; the manager asks it once
per card (and again after `invalidateThumbnail(folder)`).

## Sounds

**A zip of sounds inside a mod.** Some PC mods ship their sounds as a second `.zip` (`SoundFX.zip`) to import with a PC tool. When that
zip holds only `Bank_N/` sound files (and text files), installing the mod unpacks it into the mod; there is nothing to do by hand.
Any other zip inside a mod is not opened.

Sound effects - engines, horns, gunshots, doors, anything in the game's sound banks - can be replaced by `.wav` (PCM 8 / 16 /
24 / 32 bit, float, ADPCM; any rate, mono or stereo), `.ogg` (Vorbis) or `.mp3` files, in the layout PC sound mods use:

```
mods/
  hd-vehicle-sounds/
    GENRL/
      Cars bikes sounds/          any folders in between
        Bank_096/
          sound_001.wav           bank 96, sound 1 (PC numbering) of the GENRL sound pack
          sound_002.wav
    bank_033_sound_005.ogg        the same without folders: bank 33, sound 5
    FEET/Bank_002/sound_003.wav   a folder named after another pack (FEET, PAIN_A, SCRIPT, SPC_EA ...) selects it
```

- Numbering is the PC game's: `Bank_N` and `sound_M` count from 1 and name the same sounds as on the PC (the console's banks
  are in the same order). In a `Bank_N` folder the last number in a file's name is the sound (`sound_001.wav`, `001.wav`,
  `1.wav`); outside one, a name made only of a pack's name, `bank`, `sound`, `snd`, `sfx` and two
  numbers is bank and sound (`bank_033_sound_005`, `genrl_096_001`); any other name, such as a mod's own `X2A001.wav`, is not a sound
  of the game (`SA_SFXMOD_ANYNAME=1`: any name with two numbers, as before). GENRL unless a folder or the name's start names another pack.
- The game keeps playing its own sound for timing: when it starts a replaced sound, the replacement is played in its place
  with the game's pitch, volume, envelope and panning. Pitch is relative to the sound's original rate, so an engine revs over
  the replacement exactly as over the original, and a file's own sample rate is kept (no conversion to the console's format,
  nothing resampled down to fit sound memory).
- Loops: a sound that loops on the disc (engines, sirens, idle loops) loops the file: from its `smpl` loop if the wave has one
  (the file is cut at the loop's end), otherwise from the same point in time as the disc's loop (most loop the whole sound).
  A one-shot that is longer than the disc's sound plays to its end (the game already sees the sound finished; a key-off or a
  new sound on that voice stops it; `SA_SFXMOD_TAIL=0` cuts it where the disc's sound ends instead).
- Level: PC sound packs are mastered much hotter than the console's sounds (a replacement 6 to 8 dB RMS above the disc
  sound is common), and the game's own volumes sit on top. A replacement is therefore turned down when its RMS is more
  than 3 dB above the disc sound's (`sfxmod cap DB|off`, `SA_SFXMOD_CAP_DB=6`, `off` for none); a file quieter than that
  keeps its own level and nothing is ever boosted. `sfxmod match on` (`SA_SFXMOD_MATCH=1`) scales each replacement to the
  loudness of the disc sound it replaces (the cap then has nothing left to do); `SA_SFXMOD_GAIN=0.7` scales all of them.
- A file is decoded the first time its sound plays (in the background, a few ms; that first play is still the game's own
  sound, a looping sound switches over at its next loop), together with the rest of its bank. Decoded sounds are kept up to
  `SA_SFXMOD_BUDGET_MB` (96); past that, those played longest ago are dropped and decoded again when needed.
  `SA_SFXMOD_PRELOAD=1` (`sfxmod preload`) decodes all of them at start.
- Live: `mods reload` and the manager's switches apply while playing; a voice that plays an old file finishes it.

`sfxmod` on the control channel: counters (replacement files, decoded, memory, key-ons seen / identified / replaced, voices
playing a replacement now); `sfxmod list` every replacement with its target, file format, length, loop, level against the
disc sound and how often it played; `sfxmod hits` those that played, most first; `sfxmod unmapped` the files that name a sound the console's bank does not have
(each is also counted as a refusal in `mods report`); `sfxmod keys [N]` the last sounds the game
started (bank / sound, whether replaced) - the way to find which bank a car or weapon uses; `sfxmod off` / `on` switches
replacing while playing (sounds playing switch at once); `sfxmod tail on|off`, `sfxmod match on|off`, `sfxmod cap DB|off`, `sfxmod log on|off`
(one line per key-on of a known sound), `sfxmod reload`, `sfxmod preload`. `SA_SFXMOD=0` turns the feature off (sound files
are listed as unsupported again).
`audio dump FILE.wav` / `audio dump stop` records the sound chip's output (replaced sounds included, before the player's volume) as
a 48 kHz stereo wave file for a stretch of a running game: the way to check the level of a replacement in a run nobody listens
to (`PS2X_AUDIO_DUMP=FILE.wav` does the same from the start).

How it works: the console game loads its sound banks into the sound chip's memory and starts each sound on one of 48
voices. When the emulated sound chip starts a voice, the first bytes at its start address are looked up in an index of the
disc's banks (`AUDIO/CONFIG/BANKLKUP.DAT` and the `AUDIO/SFX/*.PAK` packs; GENRL, 641 sounds, is indexed whole, other packs
only for the banks mods replace; about 50 ms in the background). The game starts some sounds from the middle of their data
(tyre, skid and gravel loops at a random point): a replaced sound is indexed at every 16-byte block, and the file starts at
the same point in time. A replaced sound's voice then takes its samples from the decoded file. Not replaced: the streamed
audio (radio, ambience, speech, mission audio, cutscenes: the game streams those through voices too, from a ring buffer
that matches no bank).

### What the sound layer does not cover

- **Radio and user tracks: not replaceable.** `audio/streams/<station>` files, a `User Tracks` folder of mp3s and
  `radio_station=` lines in a `mod.ini` are not used, and `mods report` says so for every such file. The console has no
  User Track Player. Its radio is not a sound bank: the 11 stations are `AUDIO/STREAMS/{CH,CO,CR,DS,HC,MH,MR,NJ,RE,RG,TK}.PAK`
  (the other packs there are `AA`, `ADVERTS`, `AMBIENCE`, `BEATS`, `CUTSCENE`; which station is which pack was not checked), each a run of tracks (songs, DJ, ads)
  listed in `AUDIO/CONFIG/TRAKLKUP.DAT` (12 bytes each: pack number, offset, length; the pack names are in `STRMPAKS.DAT`).
  A track is an 8068-byte header plus SPU ADPCM data, read by the sound IOP (`IOPAUDIO.IRX`) and fed to the sound
  chip through ring buffers, so a replacement means writing that exact container (interleave, headers, lengths the game
  checks) and then verifying it by ear; that was not done. A whole `AUDIO/STREAMS/<station>.PAK` (with its
  `TRAKLKUP.DAT`) in a mod folder is a loose disc file like any other and should replace the disc's, for a tool that
  writes the console's format (not tried).
- **Vehicle audio by car name** (a folder per car, `vehaudio`, `engine.wav` / `horn.wav` / `siren.wav` files): no such
  convention exists in the PC game, which sets a car's sounds by the bank numbers in `vehicles.ide` / `handling.cfg` plus
  the sound banks, and the console does the same. Engines, horns and sirens are sound-bank sounds: ship them as
  `GENRL/Bank_N/sound_M` (the Nissan Skyline pack is `bank_1/sound_1.wav` ... `bank_2/sound_3.wav`, five files, all
  mapped). `sfxmod keys` shows which bank a car plays; the car-to-bank link (`vehicles.ide`) is a data file and merges as one.
- **Whole bank files** (`.sf` / SAAT output, `SFX*.raw`) and the PC's `BankLkup` / `PakFiles` tables: not read.
- **Ambience, speech, mission audio, cutscene speech**: streamed like the radio, not replaceable. CLEO scripts may play
  their own audio files meanwhile ([CLEO.md](CLEO.md)); the files under `CLEO/CLEO_AUDIO` are reported as such.
- **The PC's numbering differs from the console's in four GENRL banks**, and a file there is mapped to the console sound it
  is, not to the one with its number (`SA_SFXMOD_REMAP=0`: by number, the old behaviour). The map was found by decoding every
  sound of both games' GENRL packs and lining each bank up by length and loudness envelope; the other 133 banks are one to
  one. `Bank_137` (weapons) has 89 sounds on the PC and 85 on the disc: the console lacks PC `sound_055` and `sound_079` to
  `sound_081`, so PC 56 to 78 are the console's 55 to 77 and PC 82 to 89 its 78 to 85. `Bank_053` has one console-only sound
  in front (PC 1 to 8 are the console's 2 to 9) and lacks PC 9, 21 to 23, 30 and 31; `Bank_068` lacks PC 13 and 14; in
  `Bank_132` PC 20 and 21 are the other way round. Files for a PC sound the console lacks are not played (nothing else is
  replaced in their place) and are listed with their reason by `sfxmod unmapped` and `mods report`; `sfxmod list` shows both
  numbers (`genrl bank 136 sound 77 (Bank_137/sound_082)`). The Real Weapon Sounds pack: 77 of its 81 `Bank_137` files and
  its 4 for `Bank_046` play; PC 55 and 79 to 81 are refused (the pack has no `sound_037` to `sound_044`). Before this map,
  its PC 56 to 85 each replaced the console sound one or four numbers further on (another weapon's sound).
  The Nissan pack's 5 files map one to one.
  All are mono 16-bit PCM at 16 to 44.1 kHz without loop points, so loops follow the disc sound's loop point in time.

## Text

A mod's text goes into the game's text by key; nothing is laid over the disc's `TEXT/*.GXT`. Whenever the game looks a string up
(`CText::Get`: the menus, help boxes, subtitles, vehicle names, mission texts and the text commands of scripts, CLEO's too) the
mods' text for that key is used when there is one, else the disc's. Later mods (higher priority) win, a mission table is looked at first,
as in the game.

A whole text table of a European disc or of the PC version (`TEXT/FRENCH.GXT` ...) is not a mod: it goes in the `languages` folder instead and gives the
game a language the USA disc lacks (docs/SETTINGS.md "Game language"). A mod's `.gxt` is still merged on top of the active language.

| File | What it does |
|---|---|
| `*.fxt` anywhere in a mod (`cleo/cleo_text/IM.fxt`, `infernus/PegassiInfernus.fxt`) | Lines `KEY  text` (key, spaces, text), `#` / `;` / `//` comments, `[TABLE]` headers for a mission table (lines before one are the MAIN table). A key the game does not have is added; one it has (`INFERNU` = a vehicle's name) is changed. |
| `text/american.gxt`, `english.gxt`, `french.gxt`, `german.gxt`, `italian.gxt`, `spanish.gxt` | A PC GXT (version 4, 8-bit; the PS2 game's file has the same layout, key hash and character set). Merged by key, tables by name (MAIN and the mission tables), only for the language the game runs in (`english.gxt` is American). A key that is the disc's own text is dropped (`textmod`'s `same_as_disc`). A 16-bit GXT (older games' layout) is converted; a GXT of another version or of a language the console game does not have (`russian.gxt`, `polish.gxt`) is listed as not used, with the reason. |

**Characters.** A `.fxt` may be UTF-8 (BOM or valid), UTF-16 with a BOM, CP1252 or CP1251 (guessed: long runs of high bytes = Cyrillic).
The console font has the Latin accents of Spanish, French, German and Italian (`À-Ü ß à-ü Ñ ñ ¿`; `¡` is drawn by `^`, as the game's own text does).
Other letters are written as plain Latin where that reads well (`å` as `a`, `š` as `s`, `€` as `EUR`), Cyrillic is written in Latin letters
(transliterated: the PS2 font has no Cyrillic glyphs, a Russian pack cannot be shown in Cyrillic here), and anything else shows as `?`.
The mod's report line counts each of these. **PC control tokens** `~k~~PED_SPRINT~` (the PC key names) become the console's button tokens
(`~x~`), which the button-prompt layer then names for the device in use; a PC action without a console button is written as `(name)`.

`textmod` (control channel): `textmod` (state), `textmod list` (every file, its encoding, entries and tables), `textmod get KEY [TABLE]` (the
mods' text, hash and the disc's text for that key), `textmod reload` (read the files again), `textmod on|off`. `mods reload`, a switch in the
Mod Bay and an install re-read the text at once (no restart). CLEO's text commands `0ACA`-`0ACD` look a key up in the `.fxt` text too.
`SA_TEXTMOD=0`: off (text tables are listed as unsupported again). Keys over 7 characters cannot be asked for by the game itself (its keys
are 7 characters); only CLEO commands reach them.

## Changing mods while playing

Switching a mod on or off, installing one or `mods reload` changes the game at once for models of existing ids, textures, sounds, text,
scripts, **and for three data files: `handling.cfg`, `weapon.dat` and `pedstats.dat`**. After the rescan the game reads that file
again (about 2 ms; nothing freezes), so a car's handling, a weapon's numbers or a ped type's stats change while you play, and go back
exactly when the mod goes off. No restart is asked for these files.

What changes at once, and what does not:

- The table changes at once (checked in a hidden run). A car already on the street may keep values the game copied into it when it was
  created (weight, centre of mass); a car that spawns after the change uses the new numbers fully. This part was not checked on a car
  in the world.
- Weapon and ped stats tables change at once as well; whether a weapon in CJ's hands or a ped already walking picks the new line up
  at once was not checked.
- A weapon or ped stats mod that needs a **new** weapon or ped id still needs a restart (the id comes from an `ide` file).

How it works, for modders: the game reads these files in loader functions that sit in `INIT.NM`, a code overlay that is only in memory
while the game starts. A reload lays that overlay over its place for the length of one call, runs the loader (it opens the file by name
like at start, the mods layer gives it the mod's merged file), and puts the place back; nothing else runs in between. The game's own
list of known files and the runtime's file search cache are pointed at the file served now.

If the reload cannot be done (the loader does not come back within 25 s, the overlay cannot be read) the file falls back to "restart
needed" with the usual marks, and a hang turns the live reload off for the rest of the run. Settings: F2 > Gameplay > Advanced > Mods > *Reload data
mods while playing* (`mods.hot_reload_world`, default on; `SA_MODS_HOTRELOAD_WORLD=0` off): off, every data file asks for a restart
as before. Control channel: `hotreload` (state), `hotreload run NAME|all [diff]` (read a file again now, `diff` lists the memory it
changed), `hotreload probe`, `hotreload fail NAME` / `clear NAME` (test the fallback), `hotreload hash ADDR LEN`.

**What a reload leaves alone.** Some files the game keeps reading through a table it made at the start: the main script by its
mission offsets, an archive by its directory (new models, streamed scripts, car recordings), the map's `*.ide` / `*.ipl` files
and streamed placements by their model ids, `weapon.dat` when the set of new weapon models changes. For these the running game keeps the set it started with, also when their mod goes
off or another map mod comes on; the mod is marked "restart" and the change takes effect at the next start. Until 0.1.2 they changed under
the running game, which could stop it (a mod with its own `main.scm` switched off; a map mod with new objects switched on).
`SA_MODS_BOOTSET=0`: as in 0.1.2.

Not read again yet, and why (each asks for a restart):

| Kind | Why |
|---|---|
| `*.ide`, `*.ipl`, `gta.dat` (map objects, placements, new models) | The loaders build model infos and place buildings once; nothing removes them again. A map mod that only moves placed objects of the disc needs a restart. |
| New model ids (new cars, peds, objects) | The ids go into the archive directory and the model tables the game sized at start. |
| `carcols.dat`, `carmods.dat`, `object.dat` | Their loader is in the `FILELOAD.NM` overlay and appends to tables; reading it again would add the lines twice (not tried live). |
| `melee.dat`, `timecyc.dat`, `popcycle.dat` | The loaders run again without harm (a test run, nothing else changed), but a changed file was not checked live, so they stay off (`SA_HOTRELOAD_ALL=1` turns them on for testing). |
| `pedgrp.dat`, `cargrp.dat`, `animgrp.dat`, `plants.dat` | The loader adds to counters or tables that the code around it clears first; a reload does not run that code (not tried). |
| `main.scm` (the story script) | Read when a game starts; a running game keeps its script state. |

`tools/hotreload_check.py` (headless) and `tools/hotreload_live.py` (a hidden game, scratch data) check this.

## Sizes

A replacement may be smaller or bigger than the original. The game streams models from two copies of `gta3.img`
(`MODELS/GTA3.IMG` and the second-layer `MODELS/GTA3_1.IMG`); a replacement is laid over the entry in both. An entry the
file outgrows is moved behind the end of the archive instead: the archive directory the game reads at boot is patched,
and both archives are given a new location behind the end of the disc image (the game finds them through the ISO
directory, which is patched too). That is decided at startup. A file that grows past its entry while the game runs is
cut to the size the game knows about (the log says "TRUNCATED"; restart to apply). Loose files get a slot behind the
image; the game reads most of them once at startup, so they need a restart (handling, weapon and ped stats files are read again live).

## Scripts

Compiled CLEO scripts (`.cs`, `.csa`) in a mod folder run as well, through a checked CLEO layer: see [CLEO.md](CLEO.md).

Lua is the scripting layer for gameplay mods: it sits on top of the game's own script commands (`game.native`) and gives
them a small, checked API (spawn things, read and change the player and vehicles, react to events, hotkeys, timers). It is
meant to be safer and easier than patching memory: operands and handles are checked, a runaway script is stopped, nothing
can touch files outside its mod folder. Replacing a model, texture or data file does not need Lua; put the file in the mod
folder.

A mod with `scripts/main.lua` runs it in **Lua 5.4** once a game is running (new game or loaded save). Each mod has its
own Lua state. Scripts run on the game's own thread, between game frames, so everything they do happens at a safe point.

```lua
-- scripts/main.lua
hud.toast("my mod loaded")

keys.on("F1", function()
  local car, err = world.spawnVehicle(411)        -- in front of the player
  if not car then hud.toast("failed: " .. err) end
end)

thread(function()                                  -- a background thread
  while true do
    local x, y, z = player.position()
    log(string.format("at %.0f %.0f %.0f", x, y, z))
    wait(5000)                                     -- milliseconds; wait() = next frame
  end
end)
```

**Threads.** The main code, every event handler and every `thread(fn, ...)` runs as a thread of its own. `wait(ms)`
gives the frame back to the game; a game command (everything under `player`, `world`, `vehicle` ... and `game.native`)
also yields while the game runs it and returns its results, usually in the same frame. A thread that runs for more than
250 ms without yielding is stopped together with its mod (watchdog, `SA_LUA_WATCHDOG_MS`). Each mod may use a quarter of
the computer's memory, on a phone a sixteenth (`SA_LUA_MEM_MB` sets it). An error stops only the thread it happens in; it is shown as a toast and in the log.

**Hot reload.** When a `.lua` file of a running mod changes, the mod is unloaded (its `unload` handlers run, the vehicles
and peds it spawned are handed back to the game) and started again. A new mod folder needs `mods reload` + `lua reload`.

**Sandbox.** Available: the Lua base library (without `dofile`, `loadfile`; `load` takes text only), `string`, `table`,
`math`, `utf8`, `coroutine`, `os.clock`, `os.time`. Not available: `io`, `os` (otherwise), `package`, `debug`, binary
chunks. Files: `fs.read(path)` reads a file inside the mod folder, `fs.write(path, text)` writes only below
the mod's `save/` folder, `fs.exists(path)`, `fs.list(dir)`. `require("name")` loads `scripts/name.lua` of the same
mod (dots are folders), once; `require("lib/mode")` and the other files of `modes/lib` come with the game, and so do `lib/race`, `lib/fight`, `lib/track` and `lib/way` (`src/core/net/rules`).

### API (version `game.api` = "0.9")

`game.api` holds the version string; a script can test it (`if game.api < "0.5" then ... end`; every version only adds to the one before: 0.4 the `settings` calls and the `on_setting_changed` event, 0.5 the queries and timers marked 0.5 below, 0.6 the `multiplayer` calls, 0.7 the map: marker, roads, blips, checkpoints, 0.8 the calls for multiplayer modes, 0.9 L2 / R2 / L3 / R3, a vehicle's engine and siren, `hud.textSize`; nothing changed or was removed). The table below is the whole
public API as of this version (checked against `src/game/sa_lua.cpp` and `sa_lua_prelude.inc`); names that begin with an
underscore (`game._toast`, `game._keydown`, `game._track`) are internal. Functions that run a game command return `nil, message`
when it fails (a stale handle, an unknown model ...). Not in it yet (a route line on the radar, hooks, runtime
model swaps, handling, sprites): the ranked list is in [AGENT_MODDING.md](AGENT_MODDING.md#host-calls-pc-mods-need-that-are-missing).

| Call | Does |
|---|---|
| `wait([ms])` | pause this thread (no argument: until the next frame) |
| `thread(fn, ...)` | start a new thread |
| `log(...)`, `print(...)` | a line in the log (`lua log`) |
| `events.on(name, fn)` / `events.off(name, fn)` | `"frame"` every frame (not started again while the last call still waits), `"key"` (fn(keyName)) on every key press, `"key_up"` (fn(keyName), 0.3) when a key is let go, `"unload"` before the mod is unloaded (no game commands there). Derived events, checked every 100 ms while a handler exists:
`"vehicle_enter"` (fn(car)), `"vehicle_exit"` (fn(car)), `"weapon_change"` (fn(now, before)), `"wanted_change"` (fn(now, before)),
`"money_change"` (fn(now, delta)), `"player_died"` (). `on` returns a function that removes the handler |
| `keys.on(name, fn)`, `keys.onUp(name, fn)`, `keys.down(name)` | a handler for one key (`"F7"`, `"K"`, `"Space"`, `"Keypad 1"` ...), the same when it is let go (0.3), whether a key is held. Keys taken by the trainer menu or the settings menu do not count |
| `pad.down(button)` | 0.3: whether a button of the first controller is held: `"up"` `"down"` `"left"` `"right"` `"cross"` `"circle"` `"square"` `"triangle"` `"l1"` `"r1"` `"start"` `"select"`; 0.9: `"l2"` `"r2"` `"l3"` `"r3"` (the triggers count as held where the game takes them as pressed, L3 and R3 are the sticks pushed in). Touch controls count too. Another name is an error |
| `hud.toast(text)` | a short message at the right edge of the screen |
| `hud.print(text, ms)`, `hud.big(text, ms, style)`, `hud.help(text [, ms])` | a message in the place of the game's text boxes. A game text key (up to 8 of A-Z, 0-9, `_`: `PMENU1`) goes to the game's own text as before; any other string (lower case, spaces, longer) is free text drawn by the port (0.3, see "Drawing") |
| `hud.say(text [, ms [, kind]])`, `hud.clear()` | 0.3: free text always (`kind` is `"print"` (default), `"big"` or `"help"`), even when it looks like a key; `clear` removes this mod's free-text messages |
| `hud.text(x, y, text [, size [, colour [, opts]]])`, `hud.rect(x, y, w, h [, colour [, opts]])` | 0.3: draw on the HUD for this frame, see "Drawing" |
| `ui.menu(title, items, on_select [, opts])`, `ui.isOpen()` | 0.3: a list menu on the HUD with Up / Down / Enter / Backspace and the D-pad, see "Drawing" |
| `player.ped()` | the player's ped handle |
| `player.position()` / `player.teleport(x, y, z)` | x, y, z / move there (loads the area first) |
| `player.heading()` / `player.setHeading(deg)` | degrees |
| `player.health()` / `player.setHealth(n)` / `player.addArmour(n)` | |
| `player.money()` / `player.addMoney(n)` | |
| `player.setWanted(n)` | wanted level 0..6 |
| `player.giveWeapon(type, ammo)` | loads the weapon's model, gives and equips it (weapon type ids as in `weapon.dat`, e.g. 22 pistol, 31 M4) |
| `player.vehicle()` | handle of the vehicle the player is in, or nil |
| `player.setControl(on)` | |
| `player.armour()`, `player.weapon()`, `player.ammo(type)`, `player.wanted()`, `player.isPlaying()` | getters (`weapon` is 0 in a vehicle) |
| `player.isInVehicle()`, `player.isOnFoot()`, `player.isOnBike()` | 0.5: the same as the `ped` calls for the player's ped |
| `streaming.load(model)` / `streaming.release(model)` | make a model resident / let the game drop it again |
| `world.spawnVehicle(model [, x, y, z, heading])` | a vehicle, by default in front of the player facing the same way; returns its handle |
| `world.spawnPed(model [, pedType, x, y, z])` | a ped (default ped type 4, civilian) |
| `world.deleteVehicle(h)`, `world.deletePed(h)`, `world.releaseVehicle(h)`, `world.releasePed(h)` | remove now / hand back to the game |
| `world.offsetFromPlayer(dx, dy, dz)` | world position relative to the player (y = forward) |
| `world.groundZ(x, y [, z])`, `world.explosion(x, y, z, kind)` | |
| `world.distance(x1, y1, z1, x2, y2, z2)`, `world.distance2d(x1, y1, x2, y2)` | 0.5: metres between two points (plain maths, no game command, so no yield) |
| `timer.after(ms, fn, ...)`, `timer.every(ms, fn, ...)`, `timer.cancel(id)` | 0.5: call `fn(...)` once after `ms` milliseconds / again every `ms` (at least 16); each call is a thread of its own, so `fn` may `wait` and use game commands. Both return an id (or `nil, message` past 64 timers per mod); `cancel` returns whether it existed. A paused game fires an `every` timer once, not once for each missed beat. Timers end with the mod (stop, reload) |
| `vehicle.position(h)`, `vehicle.setPosition(h, x, y, z)`, `vehicle.heading(h)`, `vehicle.setHeading(h, deg)`, `vehicle.speed(h)`, `vehicle.setColours(h, a, b)`, `vehicle.colours(h)`, `vehicle.enter(h)` | `enter` puts the player in the driver's seat; `colours` (0.3) returns the primary and secondary colour index |
| `vehicle.health(h)`, `vehicle.setHealth(h, n)`, `vehicle.model(h)`, `vehicle.isDead(h)`, `vehicle.playerIsIn(h)` | |
| `vehicle.isInAir(h)`, `vehicle.isStopped(h)`, `vehicle.distanceTo(h, x, y, z)` | 0.5: `isInAir` is true while all four wheels are off the ground (a jump, a fall, a car dropped from the air), `isStopped` while the vehicle stands still; `distanceTo` is metres from the vehicle to a point. A stale handle gives `nil, message` as with every vehicle call |
| `ped.position(h)`, `ped.setPosition(h, x, y, z)`, `ped.heading(h)`, `ped.health(h)`, `ped.setHealth(h, n)`, `ped.armour(h)`, `ped.weapon(h)`, `ped.ammo(h, type)`, `ped.isDead(h)` | any ped handle (the player's or one from `world.spawnPed`) |
| `ped.isInVehicle(h)`, `ped.vehicle(h)`, `ped.isOnBike(h)`, `ped.distanceTo(h, x, y, z)` | 0.5: whether the ped sits in any vehicle, that vehicle's handle (or `nil`), whether the ped is on a motorcycle or bicycle, metres to a point |
| `world.spawnObject(model [, x, y, z])`, `world.deleteObject(h)` | an object (a prop); only handles this script created can be deleted |
| `clock.get()` / `clock.set(h, m)`, `clock.setScale(f)` | hour, minute / set the clock / game speed (1.0 normal, 0.2 slow motion; 0.3) |
| `weather.set(id)`, `weather.get()` | set the weather type / the type in effect (0.3) |
| `camera.setFixed(x, y, z, lookX, lookY, lookZ)`, `camera.pointAt(x, y, z [, smooth])`, `camera.restore([smooth])` | 0.3: a fixed camera at a position looking at a point / turn the camera to a point (cut, or `smooth` = move there) / give the camera back to the game (behind the player) |
| `game.native(NAME, ...)` | run a game script command by its name (below); outputs are returned in order, then `true` / `false` for commands that test something |
| `settings.register(def)`, `settings.get(key)`, `settings.set(key, value)` | 0.4: the mod's own settings page, see "Per-mod settings". `register{ key, label, type, ... }` (one setting or a list) adds a setting; `get` returns a boolean (toggle), a number, or the text (choice, key; `nil` for an unknown key); `set` changes it (`true`, or `nil, why`) |
| `events.on("on_setting_changed", fn)` | 0.4: `fn(key, value)` when the player changes one of the mod's settings on its page, or `settings.set` does; `value` as `settings.get` returns it |
| `game.frame()`, `game.ms()`, `game.asfloat(i)` | frame counter, milliseconds since start, reinterpret an integer output as a float |
| `game.OUT`, `game.api` | the marker for an output operand in `game.native`, the API version string |
| `fs.read(path)`, `fs.write(path, text)`, `fs.exists(path)`, `fs.list([dir])` | files inside the mod folder (`write` only below `save/`), `list` (0.3) gives the sorted names in a folder, a folder's name ends with `/`; see "Sandbox" |
| `require(name)`, `os.clock()`, `os.time()` | load `scripts/name.lua` of the same mod; the only `os` functions |
| `multiplayer.*`, events `player_joined`, `player_left`, `multiplayer_started`, `multiplayer_ended` | 0.6: the other players, and messages between games; see [Multiplayer](#multiplayer-06) |
| `map.marker()` | 0.7: x, y of the target the player has put on the pause menu's map, `nil` without one |
| `map.road(x, y [, z])` | 0.7: the nearest place on a street, anywhere on the map: x, y, z and the heading of the street in degrees. An alley or a driveway only when no street is near. `z` picks a level where streets cross above each other |
| `map.route(x1, y1, z1, x2, y2 [, z2])` | 0.7: the way by car between two places: a list of `{ x =, y =, z = }`, a few metres to about 60 m apart, or `nil` and why. Any `z` may be `nil`. It keeps to the direction of one-way streets where it can. See "Roads and checkpoints" |
| `map.addBlip(x, y, z [, colour [, size]])`, `map.removeBlip(h)` | 0.7: a dot on the radar and the map, `colour` as `0xRRGGBB`, size 1 to 4 (3) |
| `world.addCheckpoint(x, y, z [, radius [, nx, ny, nz]])`, `world.removeCheckpoint(h)` | 0.7: the red column of the game's races, with an arrow to the next one at nx, ny, nz; without it a finish. It is only drawn: whether somebody drives through is for the script to see |
| `player.onMission()` | 0.7: whether a mission or a side job runs. Multiplayer itself keeps missions away; that does not count |
| `game.language()` | 0.7: the language the in-game menus use now, as a code: `"en"`, `"de"`, `"es"`, `"fr"`, `"pt-BR"`, `"tr"`, or one the player added. Ask when you draw: it can change at any time. The texts are yours to translate; `examples/mods/multiplayer-race/scripts/words.lua` is a small way to do it |
| `pad.device()`, `pad.label(button)` | 0.7: what the player uses now: `"keyboard"`, `"pad"` or `"touch"` / what a button is called on the controller in use (`"L1"`, `"LB"`; `"chord"`: the button to hold for `pad.chord`), for your texts |
| `pad.chord(button)` | 0.7: whether `"up"` `"down"` `"left"` `"right"` of the D-pad is held together with Select (or the button the player chose for the menu chord). While a script asks in every frame, the game does not get the two, so nothing else happens: L1 would aim, and the D-pad alone changes the radio |
| `hud.button(x, y, w, h, label, on_tap [, opts])` | 0.7: a button to tap, drawn for this frame as `hud.rect`; a free mouse works too. See "Drawing" |
| `hud.mark(x, y, z, text [, colour [, opts]])` | 0.8: a sign at a place in the world (metres) for this frame: a small triangle above it, or with `opts = { flag = true }` a flag; below it the text and the distance. Seen through walls; nothing while the place is behind the camera |
| `hud.tint(colour)`, `hud.tapAnywhere(on_tap [, id])` | 0.7: a colour over the whole picture of the game for this frame / a tap anywhere on it. See "Drawing" |
| `hud.finger()`, `hud.covered(x, y, w, h [, anchor])` | 0.7: how large a button must be for a finger (9 mm on this screen) and where the touch controls' top row ends, both in HUD units (0, 0 without a touch screen) / whether a touch control lies in that place |
| `player.interior()` | 0.7: 0 outside, else the number of the interior |
| `vehicle.freeze(h, on)`, `vehicle.repair(h)` | 0.7: hold a vehicle where it is / like new |
| `vehicle.setEngine(h, on)` | 0.9: the engine on or off. A broken engine stays off. The game may switch it again itself, when somebody gets in for example: set it again if it has to stay. `nil` and a message when the vehicle is gone. In multiplayer the others do not see it |
| `vehicle.setSiren(h, on)` | 0.9: the siren on or off, for vehicles that have one. Otherwise as `vehicle.setEngine` |
| `mod.name` | the mod's folder name (`mod` has no other field) |

`game.native` knows the commands listed by `native list` on the control channel (`REQUEST_MODEL`, `CREATE_CAR`,
`GET_CHAR_COORDINATES`, `SET_WEATHER`, `PRINT_HELP` ... 110 at the time of writing). Their operands are checked, and ped / vehicle handles
are checked against the game's pools before the command runs. A mod may
also pass a numeric opcode outside that list (`game.native(0x01C0, ...)`, `game.OUT` marks an output operand); such
commands are not checked and a wrong operand can crash the game, so use the ones in the list where you can.

### Per-mod settings (F5 > Mods > a mod > Settings, API 0.4)

A mod declares its settings and the game builds the page, stores the values and tells the mod: a settings page without menu code (the
idea of SleekConfig on PC, which is an ASI plug-in and cannot run here). On a mod's page in F5 > Mods a **Settings** row appears when the
mod has any; it opens a page of the usual rows: a switch (toggle), a stepper (number), a choice, a key picker (Enter, then press a key;
Left / Right pick one from a list for a pad or a phone), and **Restore the defaults**. A changed value shows `CHANGED`. Declare them in any of:

- **`mod.ini`**, a `[settings]` block with one `<key>.<field> = value` line per field:

  ```ini
  [settings]
  speed.label = Speed
  speed.type = number          ; toggle (default) | number | choice | key
  speed.min = 1
  speed.max = 10
  speed.step = 1
  speed.default = 5
  speed.help = What it does (the description panel shows it)
  mode.type = choice
  mode.options = Slow, Normal, Fast
  mode.default = Normal
  menu.type = key
  menu.default = F7
  glow.type = toggle
  glow.file = GlowMod.ini      ; an ini-driven mod: the value is read and written in the mod's OWN file ...
  glow.ini_key = Visual:Glow   ; ... Section:Key (or just Key for a line outside any section)
  ```

- **`settings.json`** in the mod folder: `{"settings": [{"key": "speed", "label": "Speed", "type": "number", "min": 1, "max": 10, "step": 1, "default": 5,
  "help": "...", "options": ["a", "b"], "file": "GlowMod.ini", "ini_key": "Visual:Glow"}]}`.
- **Lua**: `settings.register{ key = "speed", label = "Speed", type = "number", min = 1, max = 10, step = 1, default = 5, help = "..." }` (or a list of such tables;
  `options = {"a", "b"}`, `file` / `ini_key` as above).

A key is letters, digits, `_` or `-` (up to 40). The same key declared twice: Lua beats `settings.json`, which beats `mod.ini`. A number is
clamped to `min` .. `max` and snapped to `step`, a toggle takes 1 / 0 / on / off / yes / no / true / false, a choice one of its options (any case), a key
a key name (`F7`, `K`, `Numpad 4`; empty = none). A wrong value falls back to the default; a declaration the game cannot use is listed as
a *Declaration problem* row and the rest still works.

**Where values live.** In `settings.ini` in the mod's folder (one `key=value` per line; your own lines and comments in it are kept), never in
`sa.ini`; it travels with the mod. A setting with `file` + `ini_key` is not stored there: the game reads it from, and writes a change back into,
that file in the mod's folder (below it only: no `..`, no absolute path), changing that one line and leaving the rest of the file (comments,
other keys, CRLF line ends) as it was. A script that reads its ini at start sees the new value at its next read. A mod's `settings.ini`
also holds the values of Lua-declared settings, so a script sees them again at the next start.

**Keys.** A key setting is claimed through the Mod keys machinery (`src/game/sa_modkeys.*`, `setClaims`): it is listed on the **Mod keys**
page and the keyboard map with the mod's name, and a clash with a game key (Esc, F2, F5, a control) or another mod's key shows there like the keys scripts use.
Read it in Lua with `settings.get("hotkey")` (the key's name) and compare it with the `key` event's name, as `examples/mods/settings-gauge` does.

Examples: `examples/mods/settings-gauge` (mod.ini block + Lua register + `on_setting_changed`), `examples/mods/settings-for-ini` (`settings.json` mapped to a mod's own ini).
Model and checks: `src/game/sa_modsettings.*` (pure C++, `tools/modsettings_check.py`), the Lua side in `tools/lua_hud_check.py`.

### Multiplayer (0.6)

When people play together ([MULTIPLAYER.md](MULTIPLAYER.md)), a mod can see the other players and talk to the same mod in their games. Mods are not
sent over the network: everybody installs them. A mod cannot start, join or end a game.

| Call | Does |
|---|---|
| `multiplayer.active()` | whether this game is connected |
| `multiplayer.id()`, `multiplayer.isHost()` | this player's number, 1 to 8 (`nil`: not connected) / whether it is the host, who is always 1 |
| `multiplayer.players()`, `multiplayer.player(n)` | a list of everybody, yourself included / one player, `nil` for an empty place |
| `multiplayer.ped(n)`, `multiplayer.vehicle(n)` | the handle of another player's person / car in your world, for the `ped` and `vehicle` calls; `nil` when not shown here |
| `multiplayer.send(name, ...)` | a message to the same mod in all other games: up to 16 numbers or booleans. `true`, or `nil` and why |
| `multiplayer.sendTo(n, name, ...)` | the same to one player |
| `multiplayer.on(name, fn)` | `fn(from, ...)` when such a message arrives. Returns a function that removes the handler |
| `multiplayer.channel(text)` | `send`, `sendTo` and `on` under a name of your choice, for mods that want to hear each other, or whose folder name may differ |
| `multiplayer.ghost(on)` | 0.7: nobody else sees this player (no car, person, name or dot), and nothing between them touches or hurts; `false`: there again, solid, for two who stand in each other once they are apart. Meanwhile the player cannot get out of the car. Ends with the script or the connection |
| `multiplayer.emptyStreets(on)` | 0.7: no traffic, parked cars or people in this player's game; other players keep theirs. Vehicles of players, scripts and missions stay. `false`: the game fills the streets again as before. Ends with the script or the connection |
| `multiplayer.watch(n)`, `multiplayer.watch()` | 0.7: the view follows player `n` / comes back. The others do not see a watcher; the game gets no buttons. `true`, or `nil` and why. It comes back by itself when the script or the connection ends, or `n` is gone for 5 s |
| `multiplayer.watching()` | 0.7: who is watched; 0: on the way back; `nil`: nobody |
| `multiplayer.fight({ n, ... } [, { m, ... }])`, `multiplayer.fight()` | 0.7: this player is in a fight with players `n` (an empty list: with nobody yet) / it ends. Two who both list each other can hurt each other whatever the host's rule says; `m`: those who are protected now (grey name with a shield, nothing this player does touches them); nothing else hurts this player. They have 100 health and no armour; trainer, cheats and saving are off. At the end health and armour are as before. Ends with the script, and when another game is loaded; not with the connection. `true`, or `nil` and why |
| `multiplayer.fighting()` | 0.7: whether it is on |
| `multiplayer.fallen()` | 0.7: in a fight: the number of the player who has beaten this one, 0: not known, `nil`: still up. Nobody dies: no hospital, no bill, no weapon lost. The others see them dead until `revive` |
| `multiplayer.revive(ms)` | 0.7: up again with 100 health; for `ms` nobody can hurt them, or until they shoot, throw or hit somebody. Weapons and the place are up to your script |
| `multiplayer.protected()` | 0.7: ms left of that, 0: none |
| `multiplayer.getOut()` | 0.7: whether the button that gets in and out of cars is held (free for your script while a ghost), and its key on the keyboard |
| `multiplayer.begin()`, `multiplayer.done()` | 0.8: one game at a time. A script whose game begins takes the place: `true`, or `nil` and the name of the mod whose game goes on / gives it back. Ends with the script |
| `multiplayer.current()` | 0.8: the name of the mod whose game goes on (the races and fights: `"multiplayer-race"`), `nil`: nobody's |
| `multiplayer.setColour(n [, colour])` | 0.8: the colour of player `n`'s name and dot on this screen, a team's for example; without one their own again. Ends with the script |
| `multiplayer.key(what)` | 0.8: the key the player chose for `"menu"`, `"yes"` and `"no"` in races: every game uses the same three |
| `events.on("player_joined", fn)`, `"player_left"` | `fn(n)`; after joining, you hear it once for everybody who is already there |
| `events.on("multiplayer_started", fn)`, `"multiplayer_ended"` | connected (`fn(your number)`) / not any more |

A player is a table: `id`, `name`, `me`, `host`, `colour` (0.7: 0xRRGGBB, of the name and the dot), and as soon as it is known `x`, `y`, `z`, `heading` (degrees), `health`, `armour`, `weapon`, `interior`, `dead`,
`inVehicle`, `shooting`, `ghost`, `watching` (0.7; a watcher's place is above the one watched), in a vehicle also `model` and `seat` (0: at the wheel), and `ped` / `vehicle` while shown in your world.

```lua
-- everybody presses H to wave; the others see who it was
keys.on("H", function() multiplayer.send("wave") end)
multiplayer.on("wave", function(from)
  local p = multiplayer.player(from)
  if p then hud.toast(p.name .. " waves") end
end)
```

- Messages arrive once and in order, also over a bad line. 30 a second at most, 60 at once. `send` does not call your own handlers.
- Whole numbers travel as 32-bit integers, others as single floats (about 7 digits); booleans arrive as 1 and 0. Text cannot be sent: send a number
  and keep the texts in the mod.
- **Let one game decide.** When two games both decide who won, they will disagree. Let the host decide and tell the others, and ask
  `from == 1` before you believe it: any player can send any message.
- Check what arrives. A player may run a changed mod: look at the type and the range of every value before you use it.
- Another player's person is a copy that is moved every frame. Reading it is fine; moving, killing or deleting it does nothing useful.

The example [`multiplayer-tag`](../examples/mods/multiplayer-tag) does all of this in a few lines;
[`multiplayer-race`](../examples/mods/multiplayer-race) is a whole game: invitations, a start together, data that is too long for one message, results. The game has
it built in and runs it while somebody is connected, also without mods; a copy of the folder in your mods folder runs instead of it. It is never in the list of mods.

**A multiplayer mode** (0.8) is a mod with a line such as `players=2-8` in its `mod.ini`: *F2 > Multiplayer > Race, fight and more* lists it, and its script gets the event `mode_menu` when somebody picks it.
`mod.mode` holds its number and checksum, `min` and `max`. `require("lib/mode")` gives every mod the library in `modes/lib`: invitation, teams, points, results. How to make one, and how to get it into
the game: [Make a multiplayer mode](MULTIPLAYER_MODES.md).

### Roads and checkpoints (0.7)

```lua
-- a dot on every corner of the way to the map marker
keys.on("G", function()
  local x, y = map.marker()
  if not x then return hud.toast("Put a marker on the map first") end
  local px, py, pz = player.position()
  local way, why = map.route(px, py, pz, x, y)
  if not way then return hud.toast(why) end
  for i = 1, #way, 5 do map.addBlip(way[i].x, way[i].y, way[i].z, 0x40C0FF, 2) end
end)
```

- The roads come from the game's own map for traffic, read once from the disc. They work everywhere, also far from the player.
- Blips and checkpoints go away with the script that made them, and are never written into a saved game. The game has room for a limited number on the map
  (its own ones too): when it is full you get `nil` and why.
- `map.marker`, `map.road` and `map.route` are no game commands: they do not let other threads run.

### Drawing

`hud.text` and `hud.rect` draw on top of the game's HUD, with the port's own text, after the upscaler and the frame generation
(at the window's resolution, like the toasts and menus). They follow the HUD setting (F2 > Customize screen > HUD > HUD position: Keep 4:3,
Screen edges, Stretch), keep inside the safe area of a phone, and hide with the game's HUD (`hud_show` off).

- **Space.** x runs 0 to 640 and y 0 to 448, the console's picture, shown 4:3. `hud.width` and `hud.height` hold the numbers.
  With Keep 4:3 the space is a 4:3 box in the middle of the window; with Screen edges the box moves to the edge named by
  `opts.anchor` (`"left"`, `"center"` (default), `"right"`), so a gauge with `anchor = "right"` sits at the right edge of a wide
  window; with Stretch it fills the window. Sizes are in the same units (a size 18 text is 18/448 of the height).
- **Colour.** `0xRRGGBB` (opaque) or `{r, g, b [, a]}` (0 to 255, also `{r = .., g = .., b = .., a = ..}`). No colour: white.
- `hud.text(x, y, text [, size [, colour [, opts]]])`: size 18 by default. `opts`: `align` (`"left"` default, `"center"`,
  `"right"`: which side of x the text sits on), `anchor`, `wrap` (width in the 640 space; longer text goes to a new line),
  `shadow = false` (a dark shadow is on by default). Text is cut at 240 bytes.
- `hud.textSize(text [, size [, wrap]])` (0.9): the width and the height `hud.text` draws this text with on this screen, in the same
  units, for a box that fits or a column that lines up. `size` and `wrap` as above; line breaks, the cut at 240 bytes and the digits of one
  width count as they are drawn. It can be called anywhere, also for a text that is never drawn. `nil` and a message before the window's first
  picture. Ask again when you draw: the numbers change a little with the window's size.
- `hud.rect(x, y, w, h [, colour [, opts]])`: filled. `opts`: `outline = thickness` (an outline only), `round` (corner
  radius), `anchor`.
- `hud.tint(colour)` (0.7): a colour over the whole picture of the game: been hit, a fade. Give it an alpha (`{200, 20, 10, 70}`). A large `hud.rect` is not the same: it
  counts from the HUD's 4:3 box, which keeps inside the safe area and on an upright phone stands lower than the picture.
- `hud.map(x, y, w, h, points [, opts])` (0.7): a small map with north up, as large as the way fits: the streets in grey, over them the way through `points`, a list
  of `{ x =, y = }` (2 to 4000) such as `map.route` gives. Green is the start, red the end. `opts`: `colour`, `round`, `anchor`.
- **Every frame.** What a script draws stays on the screen for its frame only: call the drawing functions from an
  `events.on("frame", fn)` handler (one that does not `wait`) each frame. A mod that stops drawing shows nothing after three
  frames, and a stopped or reloaded mod shows nothing. A mod can submit 256 pieces per frame.
- **Free text.** `hud.print("Hello")`, `hud.help("Press X")`, `hud.big("Level 2", 4000)` show lower-case text without a `.fxt`:
  `print` at the bottom in the middle (3 s), `big` large in the middle (3 s), `help` as a box at the top left (7 s; a second
  argument sets the time). A string of up to 8 capital letters, digits and `_` is taken for a game text key (as in 0.2); use
  `hud.say` for free text that looks like a key. The text is drawn in the port's UI font: Latin letters and digits are safe, other scripts may show as a box.
- **`ui.menu(title, items, on_select [, opts])`.** Opens a list: Up / Down (Keypad 8 / 2, D-pad) move and wrap, Enter (Keypad
  Enter, Cross) picks, Backspace (Circle) cancels. `items` are strings, or tables with `text` and, shown on the right, `value`. `on_select(index, item)` runs on a pick and the menu closes
  unless the function returns `true`. `opts`: `on_cancel`, `x`, `y` (default 40, 90), `width`, `rows` (shown at once, 10; the
  list scrolls), `size` (18), `lock = false` (by default the player is frozen while the menu is open, so the arrow keys and the
  D-pad do not also move CJ; control is given back on close, reload and stop), `on_draw = fn(index, x, y, w, h)` (0.7: called every frame to draw something
  for the chosen row in the free place beside the menu, with touch controls below it), `parent = true` (with touch controls: a `<` that does what Backspace does; the X then
  closes without `on_cancel`). An item with `look = true` is only chosen by a tap, `on_draw` gets the place on the right of the list, and a button below that (`opts.go`,
  "Start") picks it. The menu looks like the game's own (F2, F5), and the touch controls go away while it is open. It returns `{ close = fn, index = n }`; opening
  another menu closes the open one. The keys are not the port's (F2, F5 to F12, Insert, Esc stay as they are). A key that is
  held when the menu opens does not pick. With touch controls (0.7) every row is a button of finger size, with an X to close and
  Up / Down when there are too many rows; your script does nothing for it.
- **`hud.button(x, y, w, h, label, on_tap [, opts])`** (0.7). A button for fingers, drawn every frame like the rest; `on_tap()` runs when it is tapped, in a
  thread of its own (it may `wait`). The finger is not given to the touch controls or the camera. `opts`: `id` (needed when two buttons have the same
  label), `size`, `colour`, `fill`, `line` (the colour of the edge, `false`: none), `align = "left"`, `round`, `anchor`. A button that has only just
  appeared cannot be tapped for 0.3 s. `hud.tapAnywhere(on_tap [, id])` (0.7) is the whole picture as a button with nothing to see; buttons drawn after it go first. Draw buttons when `pad.device() == "touch"`; with the keyboard or a controller name the key instead:

```lua
events.on("frame", function()
  local finger, top = hud.finger() -- 9 mm on this screen; below the small buttons at the top
  if pad.device() == "touch" then hud.button(320 - 60, top + 6, 120, finger, "Start", go)
  else hud.text(320, 40, pad.device() == "pad" and pad.label("chord") .. " + " .. pad.label("up") .. ": start" or "G: start", 16, nil, { align = "center" }) end
end)
```

```lua
-- a box as large as its text
local text = "Press O for the menu"
events.on("frame", function()
  local w, h = hud.textSize(text, 18)
  if not w then return end
  hud.rect(320 - w / 2 - 8, 396, w + 16, h + 8, {0, 0, 0, 160}, { round = 6 })
  hud.text(320, 400, text, 18, nil, { align = "center" })
end)
```

```lua
-- speed readout, drawn every frame
events.on("frame", function()
  local car = player.vehicle()
  if not car then return end
  hud.rect(500, 380, 120, 40, {0, 0, 0, 160}, { round = 6, anchor = "right" })
  hud.text(560, 386, string.format("%d km/h", vehicle.speed(car) * 3.6), 24, 0xFFFFFF, { align = "center", anchor = "right" })
end)
```

Not there: sprites and images (a texture from the mod folder), drawing before the game's HUD.
`SA_LUA_HUD=0` draws nothing from scripts.

Checks of the Lua API: `python3 tools/lua_hud_check.py` (the prelude in a plain Lua state, no game: drawing, menus, timers, queries; also compiles every example mod) and
`python3 tools/lua_api05_live.py --exe ... --iso ... --data ...` (one hidden run: the 0.5 queries and timers against the real game). The roads:
`python3 tools/roads_check.py` (no game). The map calls in the real game, with the race mod: `python3 tools/race_live_check.py`.

## Commands

Control channel (`tools/gamectl.py`, a hidden or windowed run):

- `mods list`: the mods (priority, file count), their files and what each replaces, the merged data files and conflicts.
- `mods reload`: rescans the folder (new, changed and removed files). Changed handling, weapon and ped stats files are read again about
  a second later (see "Changing mods while playing"; `hotreload` shows the state).
- `mods report [MOD]`: what the loader did with every file (loaded / merged / overridden / pc-format / unsupported / planned ...), `mods conflicts`.
- `mods chips`: each mod's chip and why ("Does it work? The chip").
- `mods enable NAME`, `mods disable NAME`, `mods up NAME`, `mods down NAME`: what the manager's switch and priority keys do (saved in `modmanager.ini`).
- `mods install PATH [one]`: installs a folder, archive or single file now (blocking, prints the time); `mods drop PATH` queues it
  the way a drop on the window does (background, `mods status` shows progress); `mods formats` lists the file type table
  (with what is checked or converted for each type);
  `mods ui open|close`.
- `trainer modreload NAME|ID`: after `mods reload`, evicts one vehicle or weapon model (and its texture dictionary if a mod
  replaced it) and streams it in again: `trainer modreload infernus`, `trainer modreload 411`, `trainer modreload "AK-47"`.
  Vehicles: the car the trainer spawned last is despawned first and a new one is placed in front of the player (the player
  must be out of it; other cars of that model, e.g. traffic, make it refuse). Weapons: unequipped, reloaded, equipped.
- `worldobj`: PC models of map objects and buildings (counters: models, loaded, disc meshes skipped, objects and meshes drawn,
  uploads, draws by other programs); `worldobj list` each matched model (state, disc meshes, triangles disc -> PC, times
  drawn, the program that drew it last: 5 = the day / night building program, 6 = the plain one); `worldobj off` / `on`;
  `worldobj trace N` then `worldobj trace` the game's lighting data of the next N objects drawn.
- `lua list`: the script mods, running or stopped (and why), threads, game commands run, errors, memory.
- `lua reload [MOD]`: restarts one or all script mods (and picks up mods that `mods reload` found).
- `lua log [MOD]`: the last lines each mod logged.
- `lua exec MOD CODE`: runs a piece of Lua inside a running mod, as a thread; answers with what it returns
  (`lua exec hello-lua return player.position()`).

The log carries `[sa-mods]` lines for every override and merge (`SA_MODS_TRACE=1` adds one line per served read) and
`[sa-lua]` lines for scripts. `SA_LUA=0` turns scripts off (files and data merging stay).

## Recording mod pictures (before / after)

`tools/mod_compare.py` makes mod-on / mod-off picture pairs of the same scene and camera, for before / after pictures or a bug report. It
starts the game **hidden** on its own control port with a scratch copy of the data (it never touches a running game), puts
CJ at a place, freezes the clock and weather, switches traffic and pedestrians off, parks the car you name, points a fixed
camera at it and takes one screenshot with the mods on and one with them off (`moddraw off` / `texmod off`: PC-format
models and loose textures; `--toggle restart` runs the game twice so disc replacements, handling and ide edits count too).

```
python3 tools/mod_compare.py --exe build/sa --iso <your iso> --data <dir with cache/ and mc0/> --mods <mods folder> \
    --out build/modshots --scene "car:527@glen" --scene "car:547@glen;time=21:30;weather=1" \
    --scene "view:grove:2490,-1700,16>2495,-1690,14"
```

Per scene it writes `<scene>_off.png`, `_on.png`, `_sbs.png` (side by side), `_diff.png`, `_slider.html` (a before / after
slider, open it in a browser), `_crop_*.png` (the changed region, enlarged) and `report.txt` / `report.json` with the changed
share of the picture, mean difference, RMSE, PSNR and the changed box; a pair with no difference is flagged (the mod did not
show: wrong model name, mod off, car out of view). `--selftest` checks the picture code without a game. Pictures stay out of
git. If the game faults in a spawn (a known, mod-independent fault a few seconds after a teleport) the tool starts it again and
retries the scene up to three times.

### Total conversions (Misterix 3 and the like)

A mod that ships the PC game's `main.scm`, `script.img` or `carrec.img` replaces the disc's files (they share the console's layout); It is refused with a reason
reason only when it would overflow the PS2 loader's tables (SA_MODS_SCM_LIMITS=0 off); otherwise it replaces the disc files and the game uses its own memory card folder (SA_MODS_SCM_CARD=0 off, SA_MODS_SCRIPTIMG=0 ignores script.img/carrec.img).
Its CLEO scripts still run, also the many that keep state in main-script globals that the PC `main.scm` set up. Checked with Misterix 3 v3.1: all 33 scripts
run and myth 2 creates its peds; with its script access revoked 20 of 33 stop at start-up. A `.rar` whose big entries libarchive 3.7 flags with a block checksum error is
now installed (all bytes arrived) with a note.

## Limits

- PS2-format models and textures only (same format as the disc's). A wrong-format file loads as garbage or crashes, as it
  would on a real console.
- Archive entries of `MODELS/GTA3.IMG` (and its copy) may grow; entries of `CUTSCENE.IMG`, `PLAYER.IMG`, `GTA_INT.IMG` and
  `CUTS.IMG` are replaced in place only (up to the disc entry's size).
- **Script sets** (a mod that replaces the story script, such as Misterix): `data/script/main.scm`, `data/script/script.img` and
  `data/Paths/carrec.img` of the PC game have the same layout and command ids as the disc's files and are used as they are (the PS2 game
  reads 200000 bytes of main.scm, up to 395 model names and 200 missions). `python3 tools/scm_convert.py main.scm` checks a file against
  these limits. The PS2 game's saves hold the state of the disc's script, so a mod that replaces main.scm gets its own memory card folder
  (`mc0_scm<id>` in the data folder, `SA_MODS_SCM_CARD=0`: one card); saves of the disc's script stay in `mc0` and are not offered.
  `SA_MODS_SCRIPTIMG=0` ignores `script.img` / `carrec.img`. A `main.scm` over those limits is refused with the reason in the log
  and the mods report (`SA_MODS_SCM_LIMITS=0` applies it anyway). Restart the game after installing one.
- The mod loader has no size limits of its own; what is left is what the game's formats and tables can hold:
  - a console-format archive entry: 4095 sectors (8 MB), a 12-bit number in the game's streaming table. PC-format models and textures do not go through it;
  - an archive: 2 GB (a 20-bit sector number), the disc's `gta3.img` with everything mods moved behind it included; a new archive is read entry by entry, so the PC file itself may be bigger;
  - a file the game reads itself: 2 GB; a PC `.txd`, `.dff` or picture: 4 GB. All of them also have to fit in memory when they are used;
  - `main.scm`: the numbers above, places in the game's program;
  - new vehicles 384, new peds 64, new animation files 25: rows of the game's tables (new vehicles have their own handling and sound lines, [MODS_IDS.md](MODS_IDS.md));
  - a car's collision mesh: 16 KB, the console's scratchpad.
  A file that is left out is listed in `mods report` with the reason.
- Models (`SA_MODS_EVICT=1`, off by default, not yet confirmed in a run with a replaced model): after a rescan the game evicts every loaded model whose archive entry a mod ever replaced and that nothing uses (reference
  count 0), and reads the new file when it needs the model again (`trainer modevict` runs it by hand).
  Models in use (buildings in view, cars on the road) keep the old file until they stream out; `trainer modreload` swaps one car or
  weapon at once. Texture dictionaries are not evicted, other models share them.
- A restart is asked for only when the mod itself ships a data file the game cannot read again while playing (not handling, weapon
  or ped stats), a new archive or new model ids. Switching a script mod
  never asks for one (`SA_MODS_RESTART_PER_MOD=0`: the old, global answer).
- Data files: handling, weapon and ped stats are read again while playing; the others are read once at startup (restart after a
  change). PC data files whose columns differ from the PS2 game's
  are merged as text all the same: the game reads them as it reads its own.
- Pools: how many peds, cars, objects, buildings and collision models the game holds at once is about three times
  the PS2's (see [SETTINGS.md](SETTINGS.md) "Limits"). When one is full the log says so
  (`[sa-limits] vehicles pool full ...`) and a toast shows it; `tools/gamectl.py limits` lists every pool's use.
- Text: only the strings the game looks up by key; text baked into models or textures stays. A key in both a mission table and MAIN
  is served from the MAIN override even when the disc's mission table also has it. The console font has no Cyrillic, Greek, Polish or other
  scripts (see "Text").
- Sounds: sound bank effects only (not radio, speech or other streamed audio: see "What the sound layer does not cover"). Resampling for pitch is 4-point Hermite
  without band limiting: a file at a high rate played much higher than recorded can alias. A voice the game switches to
  noise plays the noise. Packs other than GENRL are indexed by the same rule, but only GENRL's numbering
  was checked against a PC mod.
- Model ids: the PS2 game has model ids 0 to 15079 (15080 and up are texture dictionaries and other streamed files), 394 of
  them free on the disc; the default build adds 5900 wide ids (15080 to 20979), 6294 free in all (less, 394, in a build made with
  `SA_ID_EXTRA=0`: [MODS_IDS.md](MODS_IDS.md) "The id space"). PC map and object mods that use PC ids are remapped by model NAME (IDE and text IPL lines, `sa_mapmods.cpp`): a name
  the disc has gets the disc's id, a new name a free slot. What is not there: binary (`bnry`) IPLs (no names, left out; the disc's
  streams stay) and more new models than there are free ids (6294 in a default build, 394 with `SA_ID_EXTRA=0`) or than the stores hold (a map mod with ten thousand new objects does not fit). See
  [MODS_MAPS.md](MODS_MAPS.md).
- New models (names the disc does not have): a mod's own `.img` archive, loose new ped models, new vehicles (up to 384) and new
  map objects load through `MODELS/MODADD.IMG`; PC-format ones get a console stand-in that the host drawer replaces.
  Special-character peds (script command 023C) work. Not done: timed (`tobj`) and `anim` objects of new names, skinned
  models as objects, new models after `mods reload` (restart). See [MODS_IDS.md](MODS_IDS.md).
- Scripts: Lua has no memory access, no sprites or images (text, boxes and menus only). Game commands that
  wait, jump or start scripts or missions are refused. Scripts keep running across a loaded save (restart them with
  `lua reload` if a script keeps handles from before).

## Archives with a password

Many mod sites protect a download with a password and print it on the download page or in the archive's comment.

- **The launcher on a computer** (Mods > Add mod, or a drop): a `.zip`, `.7z` or `.rar` with a password makes a small box appear
  under the page's title. When the archive's comment holds a word like "Password: X" ("Пароль", "Passwort", "Şifre" ... too), the box
  starts with X filled in and says so; check it and press Install. A wrong password shows the box again.
- **The game and the phone's launcher** keep the plain refusal ("has a password. Repack it as a .zip without one"): they have no
  box, and the zip's AES encryption and the 7z / RAR ones are read by 7-Zip only.
- **How it works.** `tools/mods.py install` stops with the failure code `mod_password` (and `password_hint`, `password_wrong` in the
  event); the launcher runs the same command again with the password in the environment variable `SA_MOD_PASSWORD`. It is never an
  argument, never in a log, and `mods.py` removes it from its own environment before it starts an unpacker. A terminal run asks for it
  without echo. Old zips (ZipCrypto) are read by Python itself; AES zips, `.7z` and `.rar` need an installed 7-Zip (`7zz` / `7z` / `7za`) or
  `unrar`, which get the password on their standard input (`unar` and `bsdtar` can only take it as an argument, so they are not used for it).
  An archive in the inbox that has a password stays there and says so; Add mod asks.
