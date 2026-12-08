# Mods guide

Mods made for the PC version of San Andreas run through a compatibility layer, so support is experimental. Some work
fully, some partly and some not at all.

## What works

Models, textures, sounds, animations, data files, new vehicles and pedestrians, CLEO scripts and Lua scripts. Map mods
often don't work yet. PC plugins and programs (`.asi`, `.dll`, `.exe`) never run.

[MODS_COMPAT.md](MODS_COMPAT.md) lists the mods that have been tried.

## Add a mod

1. Download it as a `.zip`, `.7z` or `.rar` and leave it packed.
2. Add it on the launcher's **Mods** page, or copy it into the mods folder.
3. If the mod asks for script access, allow it only if you trust where it came from.
4. Restart the game if it asks you to.

The folder for each system, and answers to common problems, are in the [quick start](MODS_QUICKSTART.md).

## Order, conflicts and profiles

When two mods change the same file, the one loaded later wins. You can change the order on the Mods page, or switch one
of them off. [Profiles](MOD_PROFILES.md) keep separate sets of mods you can swap between.

## If the game crashes

Switch off the mod you added last and try again. If you report the problem, include the mod's name and link, what you
expected and what happened, and attach a report from the launcher ([REPORTING.md](REPORTING.md)).

## Making mods

[MODS.md](MODS.md) is the full reference. [CLEO.md](CLEO.md) covers scripts and [MODS_PORTING.md](MODS_PORTING.md)
covers bringing a PC mod over.
