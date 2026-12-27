# Mods guide

Mods made for the PC version of San Andreas run through a compatibility layer, so support is experimental. Some work
fully, some partly and some not at all.

## What works

Models, textures, sounds, animations, data files, new vehicles and pedestrians, CLEO scripts and Lua scripts. Map mods
often don't work yet. PC plugins and programs (`.asi`, `.dll`, `.exe`) never run.

[MODS_COMPAT.md](MODS_COMPAT.md) lists the mods that have been tried.

## Add a mod

1. Download it as a `.zip`, `.7z` or `.rar` and leave it packed.
2. On the launcher's **Mods** page press **Add mod**, or copy it into the mods folder. An archive with a password asks for it
   (the launcher on a computer).
3. Restart the game if it asks you to.

The Mods page has two parts: **My mods**, what you have installed, and the **Catalogue**, mods we have tried, how much of each
works and where to download it. Install a catalogue mod from its card, or with Add mod: the launcher knows it either way. Each mod
has a **Settings** button with its keys.

A mod may be as big as your disk allows. Its scripts run without asking and stay inside the game; if you don't trust them, open the mod
and press **Revoke script access**.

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
