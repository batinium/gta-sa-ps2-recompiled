# Modding: a map for AI assistants (and people in a hurry)

Pointers for an AI assistant helping someone make or port a mod for this game. Everything here is a link or a command; the
facts live in the pages linked. The game runs PC and PS2 formats through a compatibility layer, so check what a mod really
does with `mods report` (below) instead of guessing.

## Start here: what kind of mod is it?

| The mod is | Do this | Read |
|---|---|---|
| **Models, textures, sounds, animations** (`.dff`, `.txd`, `.ifp`, `.wav`) | One folder under `mods/`, files named like the disc's files they replace (PC or PS2 format). No Lua. | [MODS.md](MODS.md) "Layout", "File types"; [MODS_QUICKSTART.md](MODS_QUICKSTART.md) |
| **Data tweak** (`handling.cfg`, `weapon.dat`, `carcols.dat`, `timecyc.dat`, `.fxt` ...) | Put the file in the mod folder; it is merged line by line with other mods. A changed line keeps the disc line's column count. | [MODS.md](MODS.md) "Data files", [MODS_COMPAT.md](MODS_COMPAT.md) "PC data files" |
| **New vehicles, peds, objects** | Give them new names; the host assigns ids. | [MODS_IDS.md](MODS_IDS.md) |
| **Map** (`.ide` / `.ipl`) | PC ids are rewritten to the game's ids by model name (text files; binary stream IPLs too when a mod ships whole areas with the IDE lines that name the ids). | [MODS_MAPS.md](MODS_MAPS.md) |
| **PC CLEO script** (`.cs`, `.cs3`, `.cs4`) | Drop it in the mod folder; it runs through the checked CLEO layer. A command the layer lacks stops the script with the reason. | [CLEO.md](CLEO.md) |
| **ASI / DLL plug-in** | Never runs. Rewrite its idea as a Lua script (`scripts/main.lua`) on the Lua API. What cannot be done yet: the ranked list below. | [MODS.md](MODS.md) "Scripts", [MODS_PORTING.md](MODS_PORTING.md) |
| **A new gameplay idea** | Lua. | the API table in [MODS.md](MODS.md) "Scripts" |
| **Options for a mod** (a switch, a number, a choice, a hotkey) | Declare them, do not write a menu: a `[settings]` block in `mod.ini`, a `settings.json`, or `settings.register{...}` in Lua (`game.api` 0.4 or later). The game builds the page (F5 > Mods > the mod > Settings), saves `settings.ini` in the mod's folder, sends `on_setting_changed`, and lists key settings on the Mod keys page. An ini-driven CLEO mod keeps its own ini: add `file` + `ini_key` to the setting. | [MODS.md](MODS.md) "Per-mod settings"; `examples/mods/settings-gauge`, `examples/mods/settings-for-ini` |

Related pages: [MODS_COMPAT.md](MODS_COMPAT.md) (what 24 popular mods did, and what is missing),
[MODS_QUICKSTART.md](MODS_QUICKSTART.md), [MODS_IDS.md](MODS_IDS.md), [MODS_MAPS.md](MODS_MAPS.md), [CLEO.md](CLEO.md),
[MOD_PROFILES.md](MOD_PROFILES.md) (names, categories, load order, profiles), [MOD_INDEX.md](MOD_INDEX.md) (what is known per
mod), [MODS_PORTING.md](MODS_PORTING.md), [MODS_SUBMIT.md](MODS_SUBMIT.md) (sharing through a catalog).

## Commands an assistant needs

Offline, no game running:

```
python3 tools/mods.py where                 # the mods folder the game reads
python3 tools/mods.py install PATH... [--one]  # a .zip, folder or file, laid out like the game's installer does
python3 tools/mods.py list                  # mods, state, kind (--progress json for tools)
python3 tools/mods.py enable NAME | disable NAME | earlier NAME | later NAME
python3 tools/mods.py profile list|show|new|save|switch    # sets of mods that are on
```

Against a running game (control channel, `tools/gamectl.py`; a windowed or hidden run):

| Command | Does |
|---|---|
| `mods report [MOD]` | what the loader did with every file: loaded / merged / overridden / pc-format / unsupported / planned. The first thing to read |
| `mods list`, `mods conflicts`, `mods reload` | the mods and their files, conflicts, rescan |
| `mods install PATH [one]` | install now (blocking) |
| `mods allow NAME`, `mods deny NAME` | give or take back script access (on for every mod until the player revokes it) |
| `lua list`, `lua log [MOD]`, `lua reload [MOD]` | script mods, their log, restart |
| `lua exec MOD CODE` | run Lua inside a running mod: `lua exec my-mod return player.position()` |
| `native list`, `native OPCODE ARG...` | the game commands `game.native` knows |
| `cleo list` | CLEO scripts and why one stopped |

Without a running game (the mods folder only; an agent can do all of this from a shell):

```bash
python3 tools/mods.py list
```

`enable NAME`, `disable NAME`, `install FILE`, `allow NAME`, `revoke NAME` work the same way (`python3 tools/mods.py --help`);
`python3 tools/mod_packs.py list` prints the catalogue's recipes.

Hidden-run recipe (no window, a scratch copy of the data, nothing in your real folders): see the docstring of
`tools/gamectl.py` (`HiddenGame`) and for the whole harness `python3 tools/find_helper.py gamectl`. In short:

```python
import gamectl
with gamectl.HiddenGame(exe, iso, data, port, mods=["path/to/my-mod"]) as g:   # mods are copied into the scratch mods/
    g.boot()
    print(g.send("mods report my-mod"))
    print(g.send("lua list"))
```

A mod may be as big as the disk allows; what the game's own tables hold is in [MODS.md](MODS.md) "Limits".

Run one game at a time, give the boot a long timeout (a run can queue behind others), and keep `SA_LUA_WATCHDOG_MS` /
`SA_LUA_MEM_MB` at their defaults when you test a script. Before writing a helper or using a game address, search for an
existing one: [HELPERS.md](HELPERS.md) (`python3 tools/find_helper.py WORDS`).

## Got a mod working? Offer it in the launcher

Add it to **Mods > Catalogue**: follow [MOD_CATALOGUE.md](MOD_CATALOGUE.md), also when it only works in part.

## Public rules for a mod and a pull request

- No game files, no disc contents, no screenshots of the game and nothing from Rockstar (models, textures, sounds, text,
  scripts) in a mod you publish or a pull request. A mod holds your own work, or work you have the right to share, with its
  license named.
- No `.asi`, `.dll`, `.exe` or `.cleo` plug-in, in a mod or as a download. They are native PC code and never run here.
- PC model ids go through the name remap: write models by name, do not assume a PC id is the same model on this game (the
  same model has different ids in the two games). See [MODS_IDS.md](MODS_IDS.md) and [MODS_MAPS.md](MODS_MAPS.md).
- A Lua script touches only what the API gives it: no `io`, no `os`, no files outside its mod folder. `game.native` with a
  numeric opcode outside `native list` is not checked: use one only when the mod cannot work without it, and say why in the README.
- Every mod states what it replaces, the `game.api` version it needs, and the game build it was tried on.

## Checklist before you submit or hand a mod back

1. The folder has, for Lua, `scripts/main.lua` (and `mod.ini` only when it needs `priority`, `merge` or a permission); no wrapper folders, no stray `.asi` / `.dll`.
2. `python3 tools/mods.py install` of the packed `.zip` works, and the layout is what you meant.
3. `mods report MOD` shows every file loaded, merged or overridden as intended; nothing "unsupported" you did not expect.
4. For Lua: `lua list` shows it running with `errors=0`; `lua log MOD` is clean; a hot reload (edit a file) restarts it.
5. A PC data file keeps the disc line's column count; new model names do not collide with disc names.
6. The README says what the mod does, what it replaces, what it needs (`game.api`, game build, other mods) and the license.
7. No game data or screenshots of the game in the folder; no secrets or personal paths.
8. For a catalog submission: the manifest validates against [mod-catalog/manifest.schema.json](mod-catalog/manifest.schema.json)
   and the rest of [MODS_SUBMIT.md](MODS_SUBMIT.md) holds.
9. For a change to the project itself: `python3 tools/check_docs.py` passes.

## Host calls PC mods need that are missing

The Lua API (`game.api` "0.9", [MODS.md](MODS.md)) covers spawning, the player, vehicles, peds, objects, time, weather,
text (the game's boxes and free text), drawing on the HUD (text, boxes, list menus), a basic camera, keys, the pad's buttons,
events, timers, multiplayer (the other players, messages between games), the map (the marker, roads and routes, blips, race checkpoints) and a few state queries (`vehicle.isInAir`, `ped.vehicle`, `player.isOnFoot`, `world.distance`). What popular PC ASI / CLEO mods use beyond that, ranked by how many of the mods tried in
[MODS_COMPAT.md](MODS_COMPAT.md) ("What is missing") and by how often they turn up on PC mod sites. None of these exists yet
(the part of a row that 0.3 / 0.4 / 0.5 did is named in its note); a request for one is a feature request (a GitHub issue naming the mod).

| Rank | Missing call | Needed by | Note |
|---|---|---|---|
| 1 | **HUD sprites**: images from a mod `.txd` / loose image file, icons on the radar | fuel and speed mods with art, minimap add-ons, kill counters | 0.3 has `hud.text`, `hud.rect` and `ui.menu` (gauges from boxes); 0.9 `hud.textSize`; no images |
| 2 | **Camera control, the rest**: field of view, first person, free position and rotation each frame, camera shake | first person camera, cinematic and photo mods, vehicle cameras | 0.3 has `camera.setFixed` / `pointAt` / `restore` (the game's fixed-camera commands) |
| 3 | **Route line**: a GPS line on the map / radar | GPS mods | 0.7 has the way itself (`map.route`), blips (`map.addBlip`), the marker and race checkpoints; no line is drawn |
| 4 | **Function hooks**: run Lua before / after a game function (damage, vehicle enter, ped created, render) | most ASI mods; gravity gun, auto-aim, "on every damage" mods | derived events (`vehicle_enter`, `money_change` ...) cover only a few cases |
| 5 | **Runtime model and texture swap**: change a ped's, car's or object's model / texture while playing, from a script | clothes and skin switchers, paint and body-kit mods, damage models | files in the mod folder replace models at load only |
| 6 | **Handling and vehicle edits at runtime**: read and set handling values, suspension, tyres, lights, doors, components | realistic handling, tuning mods, nitro / hydraulics | `handling.cfg` merging covers the static case |
| 7 | **World queries**: nearest ped / vehicle, ray cast / line of sight, pools walk, ground and water height, ped / vehicle lists | gravity gun, auto-aim, aggro and crowd mods | 0.5 added `world.distance` and the ped / vehicle state queries; `world.groundZ` is still the only lookup in the world (no nearest-ped or ray cast) |
| 8 | **Input beyond keys and buttons**: sticks, mouse position and wheel, blocking one control | first person, drive-by, custom controls | 0.3 has `pad.down` (buttons of the first pad, L2 / R2 / L3 / R3 from 0.9) and `keys.onUp`; no sticks, no mouse |
| 9 | **Player and ped tasks**: tasks, animations by name, clothes, relationships, gang and group control | companions, gang mods, animation menus | |
| 10 | **Sound**: play a file of the mod, 3D positioned sound, radio control | music players, custom sirens, radio mods | |
| 11 | **Text**: adding text (GXT) entries the game itself shows | any mod with its own messages | 0.4 did the per-mod settings (`settings.*`, a page, `settings.ini`); `fs.write` below `save/` covers any other file; 0.3 free text is drawn by the port, not a game text entry |
| 12 | **Mission and script state**: read the story's globals and flags safely | cheat menus, mission skippers | the CLEO layer translates a table of PC memory reads and a few writes ([CLEO.md](CLEO.md) "PC memory compatibility"); any other address stops the script on purpose; a script may write the main script's globals |

Out of scope on purpose: reading and writing the PC game's memory beyond the compatibility table ([CLEO.md](CLEO.md) "PC memory compatibility"), calling PC addresses, loading native code.
