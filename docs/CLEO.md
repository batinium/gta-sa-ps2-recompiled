# CLEO scripts

PC CLEO scripts (`.cs`, `.cs3`, `.cs4`) are compiled script bytecode: the same instruction encoding as the game's own `main.scm`, plus a
set of extra commands that the CLEO library adds to the PC game. This build runs them without a converter: drop the file
into a mod folder and it starts with the game.

## Where scripts go

Any `.cs`, `.csa`, `.cs3` or `.cs4` file anywhere inside an enabled mod folder (Mod Loader style: `mods/<mod>/whatever/x.cs`, or a
`cleo/` subfolder) starts once a game is running (new game or loaded save). `.cs3` and `.cs4` are the script files of CLEO 3 and
CLEO 4: the same bytecode as `.cs`, so they go through the same loader; `cleo list` and the log name the flavour (`[CLEO4 script]`,
`kind=CLEO4 script`). CLEO 3 / 4 scripts that use a command the CLEO layer here does not have stop at that command with the reason
(see "Commands CLEO 4 has that are not here" below), never a crash. `.cm` files are custom missions: they do not start with the game
(see "Custom missions"). `.csi` files start only when asked: from
the **CLEO** tab of the trainer menu (F5 > CLEO: a switch per script, plus *Reload all scripts* and *Stop all running scripts*; Up / Down, Enter starts or stops, Esc closes; gamepad D-pad, Cross, Circle), with
`cleo start MOD/FILE`, or from another script with `0A92`. The list shows the file name without its extension, with
`_` and `.` as spaces. When a mod ships the same script as `foo.cs` and `foo.csa`
(PC and mobile builds of one mod), only `foo.cs` runs; of `foo.cs3` / `foo.cs4` next to a `foo.cs` or each other, the
newest flavour runs (`.cs`, then `.cs4`, then `.cs3`). `mods report` lists each script as "CLEO script".

Scripts are reloaded when a script file of a mod changes, when mods are enabled or disabled, and after `mods reload`.

**Loading a saved game.** When a game is loaded (from the boot menu or the pause menu) or a new game starts after the scripts
were running, every CLEO script is stopped and started again from the beginning, its audio streams removed: the same as CLEO
on the PC, which starts its scripts again on every load. A load is noticed when the player disappears and comes back, or
when the game clock jumps (it moves at most 300 ms per frame; a load puts the clock of the saved game in its place, which
also catches a pause-menu load that brings the player back at the same address). Scripts are not saved with the game.
`SA_CLEO_RESTART_ON_LOAD=0` keeps them running instead (their handles of peds and vehicles are stale after a load).

## How they run

Each script is a thread kept by the host: its instruction pointer, 32 local variables plus `TIMERA` / `TIMERB`, the
GOSUB stack and the condition state. Once per game frame, on the game thread, every thread whose `WAIT` is over runs
until it waits again:

- A command of the game itself is executed by the game's own script engine
  (`CRunningScript::ProcessOneCommand`) on a copy of the thread: the result is exactly what the game's scripts get.
- CLEO's extra commands and the thread control CLEO adds run in the host.

The script is never copied into game memory and never joins the game's own script list, so it cannot disturb the
missions, the save game or the game's 96 script slots.

## Safety

- **Known commands only.** The operand list of every game command (`0000`-`0A49`) is read from the game's own code when
  scripts first start (about 0.1 s; `tools/cleo_arity.py` does the same from an ELF file): each command handler is run
  in a small MIPS interpreter that counts its operand reads and follows the values into handle and model lookups. The
  table `src/game/sa_cleo_opcodes.inc` adds names, details and refusals and lists CLEO's own commands. Commands whose
  handler reads the instruction stream itself (value lists, jumps; 27 of them) must be in the table. Any other command
  stops that script, with one log line that names the mod, the file and the opcode (`cleo log`). The game keeps running.
- **Checks before a game command runs.** Ped / vehicle / object handles must be live (a stale handle is passed on only
  to the commands whose code checks the pool lookup for null, found by running each handler once more with every lookup
  failing: 173 commands), model ids must exist, special characters (`023C`) must be models of this game, the player
  number must be 0 or 1, local variables must be 0-33, array indices inside the array, jump targets inside the file,
  GOSUB depth at most 8. Weapon types that do not exist are skipped (logged).
- **After a game command** the number of operand bytes the game read is compared with the table: a mismatch stops the
  script (a table error can never make the thread run off into operand bytes).
- **Global variables.** A script may read the game's global variables (`$PLAYER_CHAR`, `$PLAYER_ACTOR` ...). Writing
  one stops the script unless the mod allows it: `permissions=cleo_globals` in `mod.ini` (or `SA_CLEO_GLOBALS=1`).
- **Instruction budget.** A thread runs at most 4000 instructions per frame (`SA_CLEO_STEPS`); a loop without `WAIT`
  is continued next frame instead of freezing the game (logged once). All CLEO threads together get 4 ms of a frame
  (`SA_CLEO_FRAME_MS`). At most 64 threads alive at once (`SA_CLEO_MAX_THREADS`); scripts that find no free
  thread wait and start when others end (ended threads do not count). Scripts of mods without models or textures (CLEO
  packs) start before scripts bundled with model packs. The log names the waiting scripts.
- **Peds, vehicles and objects.** The peds / vehicles / objects scripts create are counted. All CLEO scripts together
  may have about 2/7 of the ped pool (40 of 140), 1/7 of the vehicles (20) and 1/6 of the objects
  (`SA_CLEO_MAX_PEDS`, `_VEHICLES`, `_OBJECTS`), and a creation never takes the last free slots of a pool (20 peds,
  10 vehicles, 60 objects stay for the game). A creation command that would pass either stops its script with a log line
  and a toast instead: the game's own creation code would use the NULL of a full pool and stop the game thread.
  `SA_CLEO_ENTITY_GUARD=0` turns this off.
- **Cleanup.** When a script ends or is stopped, what it created and did not delete is marked as no longer needed (as a
  mission's cleanup does): it stays in the world and the game removes it later like its own peds and cars.
  `SA_CLEO_RELEASE=0` keeps it for ever (the old behaviour; a pack that spawns helpers again and again fills the pools).
- **Pads.** The console game has pads 0 and 1. A script that reads another pad (CLEO for Android uses pad 3 for its
  touch zones, e.g. the CALL PED scripts of CLEO Pack V2, "2+6") made the game read memory past its pads, so random
  memory could fire all such scripts at once. `IS_BUTTON_PRESSED` on such a pad is now false (logged once per script),
  `GET_PAD_STATE` / `GET_POSITION_OF_ANALOGUE_STICKS` stop the script. `SA_CLEO_PAD_CHECK=0`: off. Pad 3's buttons 1-9 (the Android touch zones) read the digit keys 1-9 here: hold `2` and `6` to fire the CALL PED scripts of
  CLEO Pack V2 ("2+6"); `SA_CLEO_PAD3_KEYS=0`: pad 3 stays false. Those scripts all share the one trigger, so install one at a time
  (the CLEO tab has a switch per script): with all 38 on, "2+6" starts every one and the entity cap stops most of them.
- **Texture dictionaries.** `LOAD_TXD_DICTIONARY` (0390) of a `models\txd\<name>.txd` the disc does not have stops the script
  with a log line: the game's CD file open would wait for the file for ever and the game would hang on its first frame (PC
  CLEO mods bring their own PC .txd, which the console game cannot load anyway). `SA_CLEO_TXD_CHECK=0`: the command runs.
  Any other file a script or mod names that the disc lacks (a .txd through another command, a .dat / .ide / .img line ...)
  no longer hangs either: the game's file open fails with a `[sa-cdfile] ... is not on the disc` line (`SA_CD_MISSING_CHECK=0`: old).
- **Files.** File commands only reach files inside the mod folder (1 MB per file, 16 open files per script).

### PC memory compatibility

PC scripts often read the PC game's memory: `0A8D READ_MEMORY` at a PC address (`0xC81320` the weather, `0xB74494` the
vehicle pool, `0xB6F5F0` the player ped) or at a ped pointer from `0A96 GET_PED_POINTER` plus a PC structure offset
(`+0x540` health, `+0x484` "created by"). Those addresses do not exist in the console game. A small translation layer
(`src/game/sa_cleo_memshim.cpp`, on by default, `SA_CLEO_MEMSHIM=0` refuses these commands as before) maps them through
an explicit table:

- `0A96` / `0A97` / `0A98` give the console's own pointer of the ped / vehicle / object (0 for a handle that is not live);
  `0AEA` / `0AEB` / `0AEC` turn such a pointer back into a handle (-1 when it is not the start of a live entity).
- An address inside a live ped / vehicle / object is a field of it: the PC offset is looked up in the table and read at the
  console offset (CPed fields move by +0x38 / +0x40 on the console, CVehicle fields by +8). Tabled: position, matrix
  pointer, model, ped flags word, created-by, health, max health, armour, vehicle, weapon slots, active slot; vehicle
  colours, driver, passengers, health, door lock. The rows of an entity's matrix (read through `+0x14` first) and the
  pool structures (`objects`, `flags`, `size`) with their flag bytes read 1:1 (same layout).
- Known PC globals: the player ped pointers, money, the ped / vehicle / object pools, the weather types, the clock,
  `CTimer` time / step / scale / frame counter.
- `0AE1` / `0AE2` / `0AE3` (random ped / car / object in a sphere, "recursive") walk the console pools with a cursor per
  script: players are skipped, dead peds / wrecked vehicles when asked, the cursor starts over when nothing is left.
- Writes (`0A8C`) only to whole fields of a short list, with a range check: ped health and armour (0-1000), vehicle health
  (0-10000), money. Everything else is read-only.
- **Anything else stops the script**, with the address and the reason in `cleo log` (for example `0A8D READ_MEMORY refused:
  read of 0xC378D4 (4 bytes): PC address 0xC378D4 is not in the compatibility table`). Nothing outside the table is read or
  written, and native PC code (`0AA5`-`0AA8`, `0DDE`) is never called.

`cleo memshim` lists what was translated and refused (counts), `cleo memshim table` the table. Tests:
`tools/cleo_memshim_check.py` (no game) and `tools/cleo_memshim_live.py` (hidden run, `tests/cleo/memshim.txt`).
Scripts that walk a pool with the PC entry size (`objects + i * 0x7C4`), read PC code or data the table does not have, or call
PC functions stay refused.

`permissions=cleo_any` (or `SA_CLEO_ANY=1`) lets game commands that are not in the table run without the checks above
(the game reads the operands itself). Use it for testing scripts: a stale handle in such a command can crash the game.

## Supported commands

Game commands (`0000`-`0A49`): every command in the table, among them waits, jumps, GOSUB, conditions (`00D6`), all
variable maths and comparisons, players, peds, vehicles, objects, models, weapons, health / armour, blips, groups, car
driving, text with the game's labels, time, weather, camera basics.

CLEO commands run by the host:

| Opcode | Command | Notes |
|---|---|---|
| 0A8E-0A91 | integer add / sub / mul / div | division by 0 gives 0 |
| 0A92 | start another script of the same mod | arguments go to its locals |
| 0A93, 004E | end this script | |
| 0A94 | start a custom mission (a `.cm` file) | see "Custom missions" |
| 0A95, 0A99 | save this script, set directory | accepted, no effect |
| 0A9A-0A9E | open / close / size / read / write file | inside the mod folder |
| 0AA0, 0AA1 | gosub / return if false | |
| 0AA9 | game version is original | true |
| 0AAB | file exists | inside the mod folder |
| 0AB0 | key pressed | Windows virtual-key codes, mapped to the keyboard / mouse |
| 0AB1, 0AB2 | CLEO call / return | own locals per call, return values, 32 levels |
| 0AB3, 0AB4 | shared variables | 1024, shared by all scripts |
| 0ABA | end scripts by name | |
| 0ACA-0AD1 | print text / formatted text | shown as a toast at the screen edge |
| 0AD3 | format a string into a string variable | |
| 0ADC | test cheat | the last letters / digits typed |
| 0ADF, 0AE0 | add / remove a text label | the game's print commands show such labels as a toast |
| 0AEE, 0AEF | pow, log | |
| 0AAC-0AAF, 0AB9, 0ABB, 0ABC, 0AC0 | audio streams: load, play / pause / resume / stop, remove, length, state, volume, loop | `.mp3`, `.wav`, `.ogg` inside the mod folder (CLEO paths like `CLEO\x.mp3` are looked up next to the script and in the mod, ignoring case); mixed into the game's sound at the master volume |
| 0AC1-0AC5 | 3D audio streams at coordinates / an object / a ped / a vehicle | volume by distance to the player: full within 5 m, silent at 100 m |
| 00D8 | mission has finished | no effect on a CLEO script (logged once) |
| 0B10-0B1D | bit operations, modulo | |
| 0DD5-0DD7 | platform (2), game version (0), image base (0) | console / mobile CLEO commands |
| 0DD8, 0DD9 | read / write game memory | PS2 addresses, 32 MB bounds; writes need `permissions=cleo_memory` |
| 0DDC, 0DDD | mutex variables | |

Translated by the PC memory compatibility layer (see "PC memory compatibility" above): `0A8C`, `0A8D` (tabled addresses
only), `0A96`-`0A98`, `0AEA`-`0AEC`, `0AE1`-`0AE3`.
Refused (the script stops with the reason): PC memory addresses outside that table, script / variable / label pointers
(`0A9F`, `0AC6`-`0AC9`), PC libraries and native calls (`0AA2`-`0AA8`, `0DDE`), starting game threads (`004F`,
`00D7`), switch tables (`0871`), `0AB5`. With `SA_CLEO_MEMSHIM=0` the translated commands are refused too (the old behaviour).

### Commands CLEO 4 has that are not here

An opcode that is not in the table (checked against the table: `0ABD`-`0ABF`, `0AD5`-`0ADA` string files and file seek,
`0AE4`-`0AE8` directory and file search, `0AED`, `0AF0`-`0B0F`, `0B1E` and up, plus CLEO 4.4 / 5 additions) stops that script
with one log line, for example `opcode 0AE4 is a CLEO command this build does not have (...): not supported`. The game keeps
running and the other scripts too. `tools/cleo_survey.py` lists such commands for a file before you install it.

### Custom missions

CLEO's `0A94` starts a custom mission, a `.cm` file (the same bytecode as `.cs`), by name (`0A94: "name"`) or number (`0A94: 1`),
with arguments that arrive in the mission's local variables like `0A92`'s. Here it works from a CLEO script (`.cs`, `.cs3`,
`.cs4`, `.csa`, `.csi`): the file `name.cm` is looked up next to the script, in the mod (`CLEO_Missions/name.cm`,
`cleo/CLEO_Missions/`) and then anywhere in the mod folder, case does not matter, and it runs as one more CLEO thread
(`cleo list`: `kind=custom_mission`). One custom mission runs at a time; a second `0A94` while one runs is logged and does
nothing. It is **not** a game mission: the game's mission state (`$ONMISSION`, the mission cleanup, the mission text, saving) is
not started, so a `.cm` that sets its own flags needs `permissions=cleo_globals` like any script that writes the main script's
globals; `00D8` (mission finished) has no effect, `004E` / `0A93` end the thread, and what it created is released like any CLEO
script's. `.cm` files are only started this way (or by hand with `cleo start MOD/FILE`). **Not supported**: `0A94` issued by the
game's own `main.scm` (the game's script engine does not know it: it needs a `main.scm` hook, which is not there) and CLEO's
mission launcher menu.

## Commands

- `cleo list`: every thread, running / waiting / ended / stopped (and why), instruction counts.
- `cleo log [N]`: the last N log lines (loads, stops, refused commands).
- `cleo reload [MOD]`: restart all scripts, or the scripts of one mod.
- `cleo start MOD/FILE`: start a script file (`.csi` scripts and `.cm` missions are started this way).
- `cleo stop MOD[/FILE]`: stop scripts.
- `cleo shared`: the CLEO shared variables that are not zero.

`SA_CLEO=0` turns the CLEO layer off (`.cs` files are then reported as not loaded). `SA_CLEO_ARITY=0`: only the
hand-written table (no operand lists from the game's code); `SA_CLEO_AUDIO=0`: audio streams stay silent;
`SA_CLEO_MENU=0`: no CLEO tab.

## Tools

- `tools/cleo_survey.py DIR...` reads compiled scripts and reports, per file, the commands it uses and whether it would
  run (`--opcodes` for a histogram, `--list` for the decoded instructions). Commands that are not in the table are
  skipped by guessing their operand count; the guess is printed.
- `tools/cleo_arity.py ELF OUT.txt` writes the operand table of the game's commands (what the game reads at start-up);
  `tools/cleo_survey.py --arity OUT.txt DIR` then decodes every game command as the game does.
- `tools/cleo_asm.py SOURCE OUT.cs` assembles a small text listing into bytecode (`--tone x.wav` writes a test sound);
  `tests/cleo/selftest.txt` is a self-test of the layer (results in `cleo shared`), `sandbox*.txt` check the refusals,
  `audio.txt` plays a sound file.

## Limits

- Custom models a script spawns (special characters, PC `.dff` skins) need PC-model support for peds, which is not there:
  such a script stops at `023C` with a log line.
- Many PC scripts write the main script's global variables (mission flags and the like): they run only with
  `permissions=cleo_globals`, and the PS2 game's main script may use a global for something else than the PC's.
- No drawing commands of CLEO plug-ins (CLEO+, SAMPFUNCS ...); `.cm` custom missions run as CLEO threads, not as game missions (see
  "Custom missions"). 3D audio has distance only, no panning.
- Scripts are not saved with the game (CLEO's 0A95 is accepted and ignored); they start again after a load.
