# Mod compatibility: 24 popular mods tried

Survey of 24 of the most downloaded San Andreas mods from a mod site (cars, maps, scripts, sounds, animations), installed
through the game's own installer (`mods install`) in a hidden run and checked in game where the result is visible.
Misterix 3 was tried separately and is not in the table. The fixes made during the survey are listed at the end.

Status note (2026-12-09): this table is the survey as it stood on 2026-11-24. Since then PC map mods are supported through an id remap by model name (docs/MODS_MAPS.md), so the map rows below marked NOT SUPPORTED because of PC ids (Project Props, stunt map, Franklin House) are historical; re-run `mods report` for the current verdict. The same holds for the CLEO rows that stopped at PC memory reads (Gravity Gun, Speedometer + gasoline): the PC memory compatibility layer came on 2026-11-28 (docs/CLEO.md "PC memory compatibility"), they were not run again, so their result reads "not checked again since 2026-11-28".

Results: **WORKS** = installs and shows / sounds / runs as intended. **PARTIAL** = installs, part of it works.
**NOT SUPPORTED** = installs or is refused cleanly, the mod's idea cannot work yet. **CRASH** = the game stops.
"not run" marks what was classified from the files and the docs only.

| Mod | Category | Result | Why | What would fix it |
|---|---|---|---|---|
| Peugeot 405 Mi16 | car (nebula) | WORKS | PC `nebula.dff/txd` drawn by the host drawer in place of the disc car | - |
| sa65 police pack | cars (copcarla / sf / vg / ru) | WORKS | LA and SF cars seen in game (Skoda, Mercedes police cars) | - |
| Reventon "Speed Enforcer" | car (copcarvg) | WORKS | Lamborghini police car drawn on the disc's `copcarvg` | - |
| Kamov Ka-50 | helicopter (hunter) | WORKS | drawn by the drawer (29 k triangles), screenshot too dark to judge the rotors | paint / specular, see AH-64 |
| AH-64D Longbow | helicopter (hunter) | PARTIAL | body drawn, rotor blades appear as flat tan triangles; `Israel.txd` paint skin unused (no paint-job support) | rotor material handling in the drawer; paint jobs |
| SRT8 Police | car (copcarsf) | INSTALLS (not driven yet) | the `.rar` uses a compression filter libarchive cannot read; the built-in reader opens it (2026-12-13). Its files are an ordinary PC car pair, so it should behave like the other police cars | - |
| Real Weapon Sounds (Sekiro) | sounds (GENRL banks 46, 137) | WORKS | 85 wav files replace the weapon sounds, 80 key-ons replaced in the first minute. **Before the fix the installer split the `Bank_N` folders into separate mods and 0 files were active** (fixed here). Rechecked 2026-11-25 with the guns: every shot of the pistols, shotguns, SMGs, rifles, M4, AK, sniper and the grenade's explosion started a replaced file (key-on log; not listened to by ear). 4 files (`Bank_137` sounds 86-89) match no disc sound; the pistol and Desert Eagle share a sound, so they sound alike | - |
| Nissan Skyline R34 engine sound | sounds (GENRL bank 1, 2) | WORKS (loaded, not heard) | `bank_1/bank_2` folders were split by the installer the same way (fixed here); 5 files active | - |
| Fulmicotone's Weapon Pack I | weapons (14 models: AK-47, M4, Desert Eagle, chromegun, sawn-off, spaz, silenced pistol, Uzi, MP5, Tec-9, country rifle, sniper, knife, grenade) | WORKS (models) | 28 PC `.dff` / `.txd` pairs, all loaded by the host drawer in place of the disc's weapon of that file name (`ak47`, `m4`, `cuntgun` ...); seen in the hand (aimed and firing M4, AK, MP5 and others) and as pickups, A/B against the disc model differs. The pack has no `weapon.dat`, so stats stay the disc's. The HUD icon (`ak47icon` and the like inside each `.txd`) is taken from the weapon `.txd` since 2026-11-26 (seen 2026-12-23 with another pack's weapon dictionaries and a synthetic one; this pack not run again). Muzzle flash is the disc's | - |
| Calico M950 | weapon (MP5 slot) | WORKS | `mp5lng.dff` / `.txd` drawn in place of the MP5 (2.4 k triangles). It shares the file name with the Fulmicotone MP5; the later in load order wins (M950 by name), and (new, compiled but not yet run) the Mod Bay should list the other one as OVERRIDDEN | - |
| yk22 animation pack | animations | WORKS (loaded, not seen) | `anim/ped.ifp` merged by name (294 animations, 98 differ), 25 more `.ifp` replace the disc's blocks; a "simplified falling animation" variant is overridden by the main one | - |
| SkatePark Remastered | map objects (Glen Park) | PARTIAL (not seen) | PC `.dff/.txd` of existing map objects, `lae_5.col` converted from COL3; loaded without errors, the park itself was not looked at (test scene too dark) | a screenshot pass |
| Random Hunter Vanilla | CLEO script | PARTIAL | script runs (9 k instructions, no stop); its F7 toggle key was also the trainer's CLEO tab key; F7 is free since 2026-11-29 (docs/UX_MENUS.md) | - |
| Gravity Gun | CLEO script | not checked again since 2026-11-28 | tried 2026-11-24, before the PC memory layer (`0A8D` at tabled PC addresses is translated since 2026-11-28; CLEO.md "PC memory compatibility"). Then: stopped at its first command: it checks a PC memory variable and then reads PC executable addresses (`0A8D`) | a Lua gravity gun (pick up with `world` / `vehicle` / `ped` calls) |
| Speedometer + gasoline (LinkinDark) | CLEO + hud textures | not checked again since 2026-11-28 | tried 2026-11-24, before the PC memory layer (CLEO.md "PC memory compatibility"). Then: `gasoline.cs` writes a global variable (stopped then, runs now), draws its gauge with PC sprite textures (`gasoline.txd`, `.bmp` radar icons are "planned" only) and uses PC memory | Lua speedometer reading `vehicle.speed`; `.bmp` loose textures |
| GPS no Radar | ASI | NOT SUPPORTED | a single `SA_GPS.asi`; refused with "no mod files found" | a Lua / host GPS route line on the map |
| FirstPerson v3 | ASI + dlls | NOT SUPPORTED | `Hooks.asi`, `*.dll`, `.cfg`, `.sp`; installs as an empty mod called "Paste in san root folder" (0 active) | a first person camera API in Lua / host |
| Iron Man Mod Pack | CLEO + peds + Hulk | PARTIAL | 36 PC models went into MODADD.IMG as new peds (trainer ids 20000+, `trainer newped hulk` spawns the Hulk), the Iron Man menu and Hulk scripts run; the armour `.im` files, `.fxt` text and 15 CLEO `.mp3` effects are not used | GXT / FXT text, the PC armour plugin (`.cleo`) has no equivalent |
| DBTransform v3.8 (Dragon Ball) | CLEO + peds + maps | CRASH (stuck on the loading screen) | with the mod's `gtaroot` enabled the game stays on the loading screen for minutes (not bisected; it brings a PC `default.dat`, 5 IDE / IPL map parts with PC ids, new models and 10 CLEO scripts). Without it, the rest ran | find the cause; PC id remap; `default.dat` should not be replaced whole |
| Project Props | map objects (626 models) | NOT SUPPORTED | boots; the `ProjectProps.img` is added as an archive (626 entries) but its IDE uses ids 19200-19516 (PC ids, above 15079), and `gtadat.txt` (Mod Loader's gta.dat additions) is not read, so nothing is registered or placed | id remap for new objects (317 ids, 394 free); read `gtadat.txt` |
| Gta San Andreas stunt map | map (IDE + IPL) | NOT SUPPORTED (was CRASH) | the PC `LAe.IPL` uses PC ids: boot stopped with a guest fault (a model id 18241 has no model info). With the new IPL guard it boots, then shows "Error reading the disc": PC and PS2 ids differ for the same model (PC 5390 `laeskateparkla` = PS2 5310) so the merged IDE gives one name two ids | PC to PS2 id remap by model name |
| JeffersonRetextured | map textures + models | not run (predicted: same as the stunt map) | replaces `LAe.IDE` / `LAe.IPL` with PC ids; 51 PC `LOD*.dff` and 17 `.txd` of existing models would be drawn by the drawer; 32 new-name models unmatched | id remap; then re-check |
| Franklin House Vinewood | interior / house + CLEO | not run (predicted NOT SUPPORTED) | new object ids 12498+ and ~40 new models (`Parts/Frank_*.dff`) without an id map; 2 CLEO scripts; the archive also carries ASI loader, limit adjuster, CLEO installer (all skipped) | new objects + remap |
| LS Property Pack | map + CLEO | not run (predicted NOT SUPPORTED) | 83 files; 259 of 5766 IPL instances use ids the PS2 game does not have (guard drops text ones, binary stream IPLs are not guarded); PC ids again; `.fxt` text | id remap + binary IPL guard |
| The lost island | map (IPL + gta.dat) | NOT SUPPORTED (not run) | 6 IPLs with 292 of 1519 instances on ids above 15079; its `gta.dat` names IPL files in `DATA\` that are not shipped as loose disc files; `images.rar` inside is only screenshots | read new IPL / IDE files named by `gta.dat` lines; id remap |
| Urbanize 12-25 (added 2026-12-20, not one of the 24) | map objects + CLEO (180 scripts) | PARTIAL | props, people and most scenes appear, alone and with Project Props; carried phones, cigarettes and boxes are drawn since 2026-12-22, and after 0.1.3 the mod's own loose props load and the gang meeting runs; the gas station and repair scripts run, a few scenes do not start (docs/MOD_INDEX.md, docs/CLEO.md "Urbanize") | basketball (`0E6F`), Area 69 (`0E33`), beach scenes that call PC code |
| Misterix 3 | - | not in this survey | tried separately | - |

Count (23 rows): WORKS 7 (two of them loaded but not heard / seen), PARTIAL 4, NOT SUPPORTED 8, CRASH 1, not run 3 (predicted not supported).

## Language pack: French, German, Italian and Spanish text (2026-12-06)

"Languages (Europe) (Fr, De, Es, It) for all versions (USA) of GTA - PS2": a community pack of four GXT text tables for the USA disc,
one per language (for San Andreas the PS2 table format, stored as `american.gxt`; the pack also has folders for other GTA games, not
used here). Its readme names no author and no web page, so it is listed by name only. **WORKS**, but it is not a mod folder: each
table goes in the `languages` folder as `FRENCH.GXT` / `GERMAN.GXT` / `ITALIAN.GXT` / `SPANISH.GXT` (launcher: Game language > Add a
language; docs/SETTINGS.md "Game language"), then the game runs in that language: menus, zone and vehicle names, mission text.
Checked in a hidden run in each of the four languages; the accents of the console font are drawn (`É Ü ó í Á`, the menu's tabs and prompts). The Spanish menu's longer tab names run into the prompt on the left at 4:3 (the table's own text, not the launcher)

**Update 2026-11-24: map mods work.** The PC to PS2 id remap by model name (`sa_mapmods`, `sa_newids`) is in: text IDE / IPL files are
rewritten by model name (the log says "ids rewritten by model name ... left out"), new objects get free slots. Verified in the game:
the stunt map, The Lost Island, Project Props and LS Property Pack. The NOT SUPPORTED / not run verdicts for those rows in the table
above are from before this and are stale. Binary stream IPLs (`bnry`) carry PC ids and no names: a mod that ships a whole area of
them with the IDE files that name its ids gets them translated (docs/MODS_MAPS.md, "Binary stream IPLs"); one that ships a few files
of an area keeps the disc's streams for that area, and the Mod Bay shows that as a note, not as a skip. Two copies of one file inside the same mod
(for example Misterix's `loading_screens_backup/...` next to `models/...`) are a "duplicate, last copy kept" note, not a conflict.

**Update 2026-11-25: weapon mods.** Fulmicotone's Weapon Pack I, the Calico M950 and the Sekiro sounds were tried together in one hidden
run (save loaded, weapon given with the trainer, aimed and fired). Models: the PC weapon `.dff` / `.txd` named like the disc's weapon files
are drawn by the host drawer; holding, firing, pickups all use them. Sounds: the shots started replaced files. Not done by these mods:
no `weapon.dat`, `.ifp` or effects file inside them, so nothing there to load. Only the HUD icon (inside the weapon `.txd`) was not used then (now it is, see the row above).
Not checked: how the textures compare with the PC game (the test scene is dim), knife and grenade models in the hand, reload sounds.

## PC data files of popular mod types (2026-11-25)

Checked against the disc's own files (read from the disc image) and the PC copies that were at hand (the object.dat of LS Property
Pack, the melee.dat of Misterix 3; no PC timecyc / ped / pedstats copy was available, their PC layout is from the community's format
descriptions and is untested against a real PC file). Code: `src/game/sa_mod_datafiles.cpp`; headless check: `python3 tools/datafiles_check.py`.

| File | Real format difference found | Result |
|---|---|---|
| `timecyc.dat` / `timecycp.dat` | disc: 23 weathers x 8 hours, 52 values a row; the PC game's row has 58 (Amb_bl, Amb_Obj_bl). The two disc tables differ in one row | CONVERTED (58 -> 52), merged by weather and hour; other counts, non-numbers, 24-hour layout: REFUSED |
| `ped.dat`, `pedstats.dat`, `pedgrp.dat`, `cargrp.dat`, `surface.dat`, `surfinfo.dat`, `surfaud.dat`, `popcycle.dat`, `plants.dat`, `procobj.dat`, `shopping.dat`, `statdisp.dat`, `animgrp.dat` | same text layout as the PC game's (the console's files are the PC's ancestors); only the content and the fixed table sizes differ | MERGED by key; a changed line must keep the disc line's column count, new keys are refused (fixed tables) except `object.dat` objects |
| `melee.dat` | identical layout to the PC's (Misterix 3's differs only in damage numbers and comments) | MERGED by combo (6 combos of Misterix 3 change) |
| `object.dat` | identical columns (17 / 24); the PC's vanilla values differ from the PS2's in some lines (breakable `200` vs `0`, special response `9` vs `2`), which count as the mod's changes | MERGED by name (LS Property Pack: 9 lines changed, 6 added) |
| `water.dat`, `water1.dat`, `decision/allowed/*` | the console's `water.dat` and decision files are compiled `data values2:` tables; the PC `water.dat` is a text quad table (`processed`) like the console's `water1.dat` but in a layout that was not checked | REFUSED unless the mod's file starts like the disc's |
| `particle.cfg`, `fistfite.dat`, `waterpro.dat`, PC audio tables | no counterpart on the disc | listed "matches no file of the disc" |
| 24-hour `timecyc` plug-ins, `.asi` data files | need PC code | not supported |

A PC mod that ships its whole PC file re-applies the PC game's own vanilla values where they differ from the console's (for example
`object.dat`); nothing here can tell those from the author's edits, because the PC game's files are not at hand to compare.

## What is missing, ranked by mods unlocked

1. **PC to PS2 model id remap by model name, in IDE and IPL (text and binary).** DONE for text files (see the update above) and for binary stream IPLs of mods that ship whole areas (MODS_MAPS.md). Blocks the stunt map, Jefferson, Franklin,
   LS Property, the lost island, DBTransform's map parts and part of Project Props: 6-7 mods. Discovered here: the
   PS2 and PC games number the same model differently (`laeskateparkla` PC 5390, PS2 5310; LAn2 is shifted by 2), so a
   PC IDE merged into the PS2 one gives a model two ids and the streamer stops with "Error reading the disc". The
   map-mods session owns this (note sent).
2. **New objects (ids above 15079 / new names)**: a stand-in or free slot per object (Project Props 317, Franklin ~40,
   lost island, LS Property, DBTransform): 5 mods. Needs 1 first.
3. **Lua / host equivalents of popular ASI plugins**: speedometer, GPS, first person camera, gravity gun (4 mods
   here). They are native PC code and can never run; each needs a Lua script plus a small host API (a HUD drawing call, a camera
   call, a route line).
4. **Text tables (`.fxt` / `.gxt`)**: now merged by key into the game's text (docs/MODS.md "Text"); Iron Man, LS Property, DBTransform, Misterix 3 and the HD Universe vehicle names use them.
5. **Install quality**: RAR with filters (done, see MODS.md "The built-in reader"), Mod Loader's `gtadat.txt`, mods installed live while the game runs
   (see below), a pack named "Paste in san root folder", `.mp3` CLEO effects reported as "skipped sound file".
6. **Vehicle look**: paint jobs and specular for PC cars, rotor blades of PC helicopters.

## Problems found while running

- **Installing a pack that adds new models while a game is running hangs the game** (one run installed 22 mods; the
  game froze right after the LS Property Pack, its extra-objects directory and archive table change). New-model packs
  need a restart: the installer should say so before touching the live game.
- **The test save starts inside CJ's house.** Teleporting out of an interior keeps the interior light and sky state, so
  everything is dim, and the sky is glitched (reported by the user). Car colours in these tests were judged against
  the disc car in the same scene (equal). Not a mod issue; the trainer teleport should reset the interior.
- **Swapping a PC model for another PC model of the same disc car while playing** (AH-64 to Kamov, both `hunter`)
  stopped the game in `moddraw::tagObserver`. A cache keyed by the registry's address is the likely cause and is fixed
  (below); the swap was not repeated.

## Fixes made for this survey

- Installer: sound mods are no longer split into packs (`Bank_046/`, `bank_1/`, `GENRL/`, `FEET/` ...). `SA_MODS_SPLIT_BANKS=1` = old.
- Mods layer: text IPL instances of models this game does not have are dropped (a PC IPL stopped the boot with a
  null model call). `SA_MODS_IPL_GUARD=0` = old.
- Drawer: the chain walk cache is keyed by a registry id, not its address.
- `tools/cleo_survey.py` no longer crashes on a global read it cannot resolve.

See `docs/SA_PATCHES.md` for the rows.
