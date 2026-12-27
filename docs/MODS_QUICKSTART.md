# Mods quick start

One page. The full reference is [MODS.md](MODS.md).

## PC mods work here, experimentally

Mods made for **PC** San Andreas run through a compatibility layer. Some work fully, some partly, some not at all.
What is supported:

- **Models and textures** (`.dff`, `.txd`, PC or PS2 format): cars, helicopters, peds, weapons, objects. Skinned or very
  detailed models may not look right.
- **Sounds** (replacement sound banks as `.wav`), **animations** (`.ifp`).
- **Data files** (`handling.cfg`, `vehicles.ide`, `carcols.dat`, `weapon.dat`, ...), merged line by line with other mods.
- **New vehicles and pedestrians** (they get their own ids).
- **CLEO scripts** (`.cs`) through a checked layer (not every PC CLEO command exists) and **Lua scripts**.
- **Map mods** (`.ide` / `.ipl`) only in part: PC and PS2 number models differently, so many map mods do not work yet.

Never run: `.asi`, `.dll`, `.exe`, `.cleo` plug-ins (native code for the PC game). A mod that depends on one will install
without its plug-in part.

## How do I change a mod's keys?

Some mods have their own keys (a menu on F7, a cheat typed in). To see them: **F5 > Mods > the mod > Keys**. To change one:

1. Open the mod's **Keys** page. A key that is also used by the game or another mod says so ("Also used by: Horn").
2. Select the key and press Enter, then **Choose another key** and press the key you want. Esc cancels. On a pad, hold the buttons you
   want together and let go.
3. Done: the mod now reacts to your key, and its old key is free for the game. The mod's files are not changed, and your choice stays when
   the mod is updated or switched off and on.
4. No keyboard (pad or phone)? Give the key a pad combination, or open the key and choose **Press F7 now**: the menu closes and the game
   presses the key for that mod for a moment.
5. **Reset** on the key (or **Reset all keys of this mod** on the Keys page) brings back the mod's own keys.

More: [MODS.md](MODS.md) "Changing a mod's keys".

**If a mod doesn't work, report it**: open a GitHub issue with the mod's name and link, what you expected and what
happened, and attach a report (Launcher: Logs > Make a report; the Mods page's Boot log shows what loaded). **Missing
something a plug-in did** (a speedometer, a GPS, a first-person camera)? Open a GitHub issue to request it as a feature.
The list of mods tried so far is [MODS_COMPAT.md](MODS_COMPAT.md).

## Install a mod in 5 lines

1. Get the mod as a **.zip, .7z or .rar**. Keep it packed: the installer finds the layout itself and removes wrapper folders.
   (An unpacked mod folder works too: one folder per mod. Never unpack one mod into the middle of another.)
2. Put it in the **mods folder** (below). A file you copy there is found by itself, a few seconds after the copy ends.
3. The game says "Found 1 new mod". Open the Mod Bay (**F5 > Mods**) and press **I** (Install all).
4. Read the result card. If it says **restart needed**, press **X** (Restart now) or close the game and start it again.
   Data files (handling, vehicles.ide, carcols, weapon.dat) and new model ids are read once at start. Scripts, sounds, text and
   models of existing ids apply at once.

Scripts run without asking. If you don't trust a mod's scripts, open the mod and press **Revoke script access**.

**Before or while playing.** Drop the mod into the mods folder with the game closed: it is unpacked and installed at the very
start, before the game reads its data, so it is active on that launch (a toast says what was installed; the enabled / disabled
state of every mod is read from `modmanager.ini` at the same moment). Dropped while playing: Install all (I), then the mod's
card says **live** (models, textures, sounds, scripts apply at once) or **restart needed** (data files, new vehicles / peds).
Only a mod that ships such files asks for the restart: switching a script mod never does. The Mod Bay then shows "Restart to apply (N changes)" with **X** / "Restart now" (it starts the game again by itself; on a
phone or tablet close and reopen the app).

## Where is the mods folder?

| Platform | Folder |
|---|---|
| Windows / Linux | the game's data folder, `mods/` (Mod Bay: **O** opens it) |
| macOS | the game's data folder, `mods/` (**O** opens it in Finder) |
| Android | the launcher's Mods page installs them; or put them in `Android/data/<app id>/files/mods` (USB cable or `adb push`) |
| iPad / iPhone | Files app > On My iPad > GTA SA Recomp > `mods` |

Archives can sit directly in it or in its `_install` sub folder. Installed archives move to `.installed/`.

## Turn a mod off, remove it

Mod Bay (F5 > Mods): select it, **Enter** switches it on / off (no restart for most things), **[ ]** change the priority (the mod loaded
last wins a conflict). To remove: delete its folder from the mods folder. Your saves and the game files are never changed.

## What never works

- `.asi`, `.dll`, `.exe`, `.so`, `.dylib` (PC plug-ins and programs): never installed, never run.
- A total conversion's own `main.scm`, `script.img`, `carrec.img` (Misterix 3 and the like) DO work: they share the console's
  layout and replace the disc's files, as long as they fit the PS2 game's script limits (if not, the Mod Bay says which limit and the
  disc's script stays). The mod gets its own save folder. A mod's CLEO scripts (`.cs`) run too.
- Text tables (`.fxt`, PC `.gxt`) are merged by key into the game's text (docs/MODS.md "Text"); sound banks and other formats the console reads differently: listed as "unsupported". Data files made for the PC game
  (`timecyc.dat`, `ped.dat`, `melee.dat`, `object.dat` ...) are converted or merged where the layouts allow it; what cannot be read is refused
  with a reason (see [MODS.md](MODS.md) "PC data files the console reads differently").

## Five common problems

| Problem | What to do |
|---|---|
| "Found" toast never appears | The file is still being copied, or it is not a .zip / .7z / .rar. Wait a few seconds; or press **R** (rescan). |
| "damaged archive" | The download is broken: download it again. An archive with a password: add it with the launcher's **Add mod** on a computer, which asks for it, or repack it as a `.zip` without one. |
| A CLEO script mod does nothing | If you revoked its script access, the mod says **SCRIPT ACCESS OFF**: allow it again. Some scripts need commands the console game lacks (`cleo list` and F5 > CLEO show why one stopped). |
| The game crashes after installing | Switch the newest mod off (F5 > Mods). The crash report lists the enabled mods, newest first, with the likely suspect marked. |
| Two mods change the same file | Details show who wins. Move one up with **]**, or switch one off. |

More: [MODS.md](MODS.md) (formats, limits, new vehicles and peds), [CLEO.md](CLEO.md) (scripts).
