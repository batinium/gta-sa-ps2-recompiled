# Porting a PC mod

How to bring a San Andreas PC mod to this game, and what to do with the parts that cannot come along. First read the one-page
[MODS_QUICKSTART.md](MODS_QUICKSTART.md); what popular mods did is in [MODS_COMPAT.md](MODS_COMPAT.md). Offering the result to
other players: [MODS_SUBMIT.md](MODS_SUBMIT.md). Check the original's license first: porting is a copy.

## What ports as it is

Put the PC mod (the archive, unpacked or not) in the mods folder and read `mods report` ([AGENT_MODDING.md](AGENT_MODDING.md)).

| PC mod part | Here |
|---|---|
| `.dff` / `.txd` of cars, helicopters, weapons, peds, objects | drawn in place of the disc model of the same file name (PC format is read). Paint jobs and specular are limited ([MODS.md](MODS.md) "PC-format files") |
| `.wav` sound banks, `.ifp` animations | replace / merge by name |
| Data files (`handling.cfg`, `vehicles.ide`, `carcols.dat`, `weapon.dat`, `melee.dat`, `object.dat`, `timecyc.dat` ...) | merged line by line; `timecyc` is converted from the PC's 58 columns. See "PC data files" in [MODS_COMPAT.md](MODS_COMPAT.md) |
| New vehicles and peds | get their own ids ([MODS_IDS.md](MODS_IDS.md)) |
| Maps (`.ide` / `.ipl`) | text files are rewritten by model name; binary stream IPLs are not ([MODS_MAPS.md](MODS_MAPS.md)) |
| `.fxt` / `.gxt` text | merged by key into the game's text |
| CLEO scripts (`.cs`, `.cs3`, `.cs4`) | run through the checked CLEO layer; stopped with a reason at a command it lacks ([CLEO.md](CLEO.md)) |

## What needs Lua

A CLEO script that stops at a PC memory read, or an idea that needs a game call the CLEO layer lacks, becomes a Lua script:

1. Find what the script does in game terms (spawn, give, teleport, toggle, show a message), not in memory terms.
2. Write it against the Lua API ([MODS.md](MODS.md) "Scripts"): `player`, `world`, `vehicle`, `ped`, `events`, `keys`, `thread` /
   `wait`, `hud.toast`. For a game command the API lacks, use `game.native("NAME", ...)` with a name from `native list`.
3. Test with `lua exec MOD CODE` and `lua log MOD` while the game runs; a saved file hot-reloads.
4. A PC address read or write has no equivalent; replace it with the call that does the same thing in game terms, or list it
   as missing ([AGENT_MODDING.md](AGENT_MODDING.md#host-calls-pc-mods-need-that-are-missing)).

## Replacing an ASI plug-in

An `.asi` is native code for the PC game and never runs, so there is no conversion: you rewrite what it does.

1. Read its readme and watch what it does in the PC game. Write its features as a list.
2. Mark each feature as **possible** (spawning, player and vehicle values, time and weather, key handlers, events, the game's
   own text boxes), or **missing** (drawing on the HUD, camera, route lines, function hooks, runtime model swaps, handling at
   runtime, ray casts: ranked in [AGENT_MODDING.md](AGENT_MODDING.md#host-calls-pc-mods-need-that-are-missing)).
3. Build the possible part as a Lua mod and say in its README which features are left out and why.
4. For a missing call that many mods need, open an issue that names the call and one or two mods that want it.
5. Do not copy the plug-in's code or ship its `.asi` / `.dll`; the original's license applies to any logic you copy.

Examples from the survey: a speedometer can read `vehicle.speed` but cannot draw a gauge yet; a GPS needs a route line; a first
person camera needs camera control; a gravity gun needs world queries and hooks.

## Id remap tips

The PC and the PS2 game number the same model differently (`laeskateparkla` is 5390 on PC and 5310 on the console), so never
copy an id from a PC mod's text into a console file or a Lua call.

- Refer to models by name: in IDE and IPL text files the game rewrites ids by model name, and new objects get free slots.
- In Lua, spawn with the id the game uses for that vehicle or ped (`vehicle.model(car)` on a spawned one tells you); do not
  paste a PC id from a script.
- A map or a pack that adds many models needs a restart after installing, not a live install.
- A binary stream IPL carries PC ids and no names: it cannot be remapped, and the disc's stream stays.
- Two mods that ship the same file name compete for it; the later in load order wins (`mods report`, `mods conflicts`).
- `.asi`-only features and PC `default.dat` replacements do not carry over; leave `default.dat` out of the mod.
