# Mods: model ids and new models

Status: new ped models (special characters), new vehicles and new objects from a mod work, on by default (`SA_NEWIDS=0` turns
the layer off, `SA_MAPMODS_OBJECTS=0` only the new objects). New objects: [MODS_MAPS.md](MODS_MAPS.md) "New objects".

## The id space

The PS2 game has model slots 0 to 15079 (`CModelInfo` table); id 15080 and up are texture-dictionary slots and other
streamed files. The disc's IDE files use 14686 of the slots (highest 15063), **394 are free on the disc**. The default build has 5900 more model ids (wide ids, `SA_ID_EXTRA` = 5900, ids 15080 to 20979: "Wide ids" below), so **6294 are free in a default build**; a build made with `SA_RELOCATE_IDS=0` or `SA_ID_EXTRA=0` has the 394 only. `python tools/sa_free_ids.py
<iso>` lists the free runs of your disc image (longest: 3136-3166, 7393-7414, 3194-3213, 3222-3240, 13891-13908, 15064-15079).
The PC game runs to model id 18630, so PC map and object mods use ids the PS2 game does not have, and PC vanilla objects the
disc has no model for at all.

## New models: how a mod adds them

A model with a name the disc does not have reaches the game through an archive, the way the PC game's mods do it. All new
models of all mods go into one archive, `MODELS/MODADD.IMG`, a disc file only the mods layer has, which the game loads through
an `IMG MODELS\MODADD.IMG` line added to `data/gta.dat`. One archive, because the game's archive table has 8 entries and the
disc already uses 6 (gta3, gta_int, carrec, script, cutscene, player): a third new archive would push PLAYER.IMG out.

- **A mod's own archive** (`models/myths.img`, any `.img` the disc does not have): its `.dff` and `.txd` entries go into
  MODADD.IMG. The mod's own gta.dat line for it (`IMG MODELS\MYTHS.IMG`) is dropped from the merged gta.dat, as is any IMG
  line for an archive neither the disc nor the mods have (the game would read its directory from the start of the disc).
- **Loose files** (Mod Loader style, `mymodel.dff` + `mymodel.txd` next to each other): a `.dff` whose name no disc file has
  goes into MODADD.IMG when an IDE line of a mod names it, or when it is a skinned model (a ped); its `.txd` goes with it.
  Other unknown `.dff` / `.txd` files (paintjobs `sultan4.txd`, cutscene cars `cs*.dff`) stay "matches no file of the disc"
  as before.
- Two mods with an entry of the same name: the later one in the load order wins (`newids notes`).

The game reads every archive's directory at boot. A `.dff` whose name an IDE line has gets that model's streaming entry; a
`.dff` without one goes to the game's "extra objects" directory, which `CStreaming::RequestSpecialModel` searches by name:
that is what script command 023C `LOAD_SPECIAL_CHARACTER` uses for special characters (Misterix's `xmyth1` ... ). A `.txd`
gets a texture dictionary slot of its name, which a special character with the same name uses.

### PC-format models: console stand-ins

The game reads only PS2-format models. For a PC-format `.dff` / `.txd` the archive holds a console **stand-in** instead: the
bytes of a disc model of the same kind (the donor), and the host model drawer draws the mod's PC model wherever the game
draws the stand-in (as it does for PC replacements of disc models, [MODS.md](MODS.md) "PC-format files"). The game's
animation, collision and behaviour are the donor's; what you see is the mod's model.

| New model | Donor (stand-in) | Notes |
|---|---|---|
| skinned `.dff` (a ped) | `male01.dff` (`SA_NEWIDS_PED_DONOR=name` for another disc ped) | the drawer skins the PC model with the console ped's bones |
| its `.txd` | the donor's `.txd` (`male01.txd`) | the drawer takes the PC dictionary's textures |
| a `.txd` without a model of its name | `male01.txd` | |
| non-skinned `.dff` with a new `cars` line (vehicle) | the disc vehicle of the same type ("New vehicles") | the drawer places wheels and parts by frame name |
| other non-skinned `.dff` (an `objs` line of a mod's IDE names it) | a small one-atomic map object of the disc (`kmb_ramp.dff`, `SA_MAPMODS_OBJECT_DONOR`) | [MODS_MAPS.md](MODS_MAPS.md): the drawer draws it as a map object; the mod's `.col` gives the collision |
| the `.txd` an object's IDE line names | the donor's dictionary (`kmb_ramp_txd.txd`) under the IDE's name | the host drawer reads the PC dictionary |
| other non-skinned `.dff` (no IDE line, not a vehicle) | none: skipped, `newids notes` says so | |
| a PS2-format `.dff` / `.txd` | none: the mod's file as it is | |

Every stand-in mesh carries a tag: its first `NOP` VIF code (a code the console skips) gets a 24-bit hash of the new name in
its unused bits. The drawer recognises meshes by a hash over their DMA tags and VIF codes, so the stand-in and its donor look
different to it, and the donor's own peds in the street stay console peds (checked: `male01` spawned next to new peds is
drawn as itself).

### Using a new ped

- Script command 023C: `LOAD_SPECIAL_CHARACTER 1 'XMYTH1'`, `LOAD_ALL_MODELS_NOW`, then `CREATE_CHAR 4 #SPECIAL01 ...`, as
  CLEO scripts do (`tools/gamectl.py native 023C 1 'XMYTH1'`, `native 038B`, `native 009A 4 290 x y z $`).
- Trainer: `newids` gives every new ped without an IDE line a trainer id from 20000 up; `trainer ped 20006` or
  `trainer newped xmyth1` loads it into one of the special-character slots 295-299 and spawns it. The slots go round: a
  sixth new ped reloads the first slot, and the game removes the peds of a slot it reloads.

### "Error reading the disc": the cause

The game's extra-objects directory (`CStreaming::ms_pExtraObjectsDir`, made by the streaming set-up with room for 390 entries)
is exactly full on the disc: 77 `.dff` of gta3.img without an IDE line (the story characters) plus 316 `.dff` of CUTSCENE.IMG
(read later). `CDirectory::AddItem` drops what does not fit ("Too many objects without modelinfo structures", a debug print
only). One more model pushed the last cutscene objects out; the intro cutscene then requested an object the directory did not
have, its streaming entry pointed nowhere, and the game showed "Error reading the disc". The directory is now made with 2048
entries (`SA_NEWIDS_EXTRA_DIR=n`, 390 = the PS2's; 64 KB of the game heap). With Misterix's 52 peds: 442 entries used.

A second problem made a new archive read from the start of the disc: `CStreaming::AddImageToList` takes an archive's start
sector from the game's own table of disc files (filled at boot for the disc's files), not from a disc search, so a new
archive got sector 0. The archive's sector is set from the mods layer when the table has none (log: `[sa-newids] archive 5
MODELS\MODADD.IMG: start sector ...`).

A third way to the same screen: a mod's IDE line names a texture dictionary no archive has ([MODS_MAPS.md](MODS_MAPS.md)
"Dictionary files the game does not have"; `SA_MODS_TXD_GUARD`).

### Control command `newids`

```
python tools/gamectl.py newids            # every new model: kind, archive, mod, IDE id / trainer id, stand-in donor
python tools/gamectl.py newids notes      # what the scan did: archives built, entries skipped and why, gta.dat lines
python tools/gamectl.py newids dir        # extra-objects directory: used / size
python tools/gamectl.py newids images     # the game's archive table (name, start sector)
python tools/gamectl.py newids find NAME  # an extra-objects directory entry (archive << 24 | sector, sectors)
python tools/gamectl.py newids info ID    # a streaming entry: load state, archive, sector, size
python tools/gamectl.py newids stores      # room and use of the stores for timed, damageable, animated objects, weapons, 2dfx
python tools/gamectl.py newids weapons     # new weapons: id, donor, dictionary slot, the weapon type weapon.dat gave each
python tools/gamectl.py newids cars        # new vehicles: store use, id, donor, model info address
```

### Switches

| Switch | Effect |
|---|---|
| `SA_NEWIDS=0` | the whole layer off: new names stay unmatched, mod `.img` files are reported as unsupported archives, the extra-objects directory keeps 390 entries |
| `SA_NEWIDS_EXTRA_DIR=n` | size of the extra-objects directory (390..8192, default 2048) |
| `SA_NEWIDS_PED_DONOR=name` | the disc ped the stand-ins of new PC peds copy (default `male01`) |
| `SA_NEWIDS_PED_TXD=1` | a console stand-in `.txd` per new PC ped (old behaviour). Default off: every `.txd` entry takes one of the game's 3610 texture dictionary slots (disc: 3604), 52 peds filled the store and the pause menu froze; the ped uses the default dictionary and the host drawer its PC one |
| `SA_NEWIDS_WHOLE_CALLS=0` | a game function that a hook of this layer asks may be interrupted before it answered (old behaviour: now and then a new model without a place in the streaming table). |
| `SA_NEWIDS_TXD_SHARE=0` | a console stand-in `.txd` (and a texture dictionary slot) per PC dictionary of the new objects (old behaviour). Default: such an object's IDE line names the donor object's dictionary, the host drawer reads the PC file by the model's name |
| `SA_TXD_DEDUPE=0` | `AddTxdSlot` always takes a new slot. Default: a name that has a slot already gets it |
| `SA_NEWIDS_CARS=0` | new vehicles off: their `cars` lines are refused (the PS2's 212-entry store), none of the vehicle hooks |
| `SA_NEWIDS_CARS_MAX=n` | at most n new vehicles (0..384, default 384 -> 596 total) |
| `SA_NEWIDS_CARIDS=0` | the ids of new vehicles are given out anew at every start (old) |
| `SA_NEWIDS_HANDLING=0` | new vehicles drive like their donor, handling lines of new names are refused (old) |
| `SA_NEWIDS_AUDIO=0` | new vehicles sound like their donor, the PC sound settings file is not read (old) |
| `SA_NEWIDS_IDEPEDS=0` | `peds` lines of new names are merged as they are (old) |
| `SA_SAVE_CARGUARD=0` | a garage or parked car of a save whose vehicle is not in the game is asked for all the same (old: the game stops) |
| `SA_NEWIDS_ATOMS_MAX=n` | at most n extra object entries beyond 13980 (0..16384, default `max(512, W + 512)`: 768 at W=256) |
| `SA_NEWIDS_PEDS=0` | enlarged ped store off (keeps the PS2's 278-entry store) |
| `SA_NEWIDS_PEDS_MAX=n` | at most n extra ped entries beyond 278 (0..64, default 64 -> 342 total) |
| `SA_NEWIDS_WEAPONS=0` | no new weapon models past the game's 51 places; unknown weapon names in `weapon.dat` go to the game as shipped |
| `SA_NEWIDS_WEAPON_TYPES=0` | a `weapon.dat` line with a weapon name the game does not have is refused |
| `SA_NEWIDS_WEAP_MAX=n` | at most n weapon models past the 51 (0..1024, default 256) |
| `SA_MODS_NEWENTRIES=1` | the older experiment instead: new entries appended to gta3.img's own directory (room for 12) |

## Earlier: a free id for a disc model

- A mod can add an `objs` / `tobj` / `cars` / `peds` line for a free id: a partial IDE (`data/maps/generic/dynamic.ide` with
  an `objs` section holding one line) is merged into the disc's file and the game creates the model-info slot (checked in a
  hidden run: slot 3140 holds a model-info object after boot).
  Every new model must also have a place in the streaming table: `newids` answers `no_place=0`
  (check: `python3 tools/newids_places_check.py`).
- Pointing that line at a model and texture dictionary that already exist on the disc works the same way a second id for an
  existing model would (no new files).

## New vehicles

A mod's `cars` line (in its `data/vehicles.ide`) with an id the disc's vehicles.ide does not have adds a vehicle, with a model
file of its name next to it (`mycar.dff` + `mycar.txd`, PC or PS2 format). On by default; `SA_NEWIDS_CARS=0` (or
`SA_NEWIDS=0`) refuses such lines as before.

- **Model id.** The mod's id when the disc leaves it free (below 15080 and not used by any disc IDE line or another mod's
  line), else the lowest free id from 612 up (PC add-on packs often use ids the PS2 disc gives to objects, or ids above
  15079). The merged vehicles.ide gets the PS2 id; `mods report` says "id 700 -> 612 (the disc uses it)". Garages and parked cars in
  a save name a vehicle by its id, so an id once given stays with that vehicle's name, also when other mods come and go
  (`mods/.cache/newids/car_ids.txt`; without that file ids are given out anew).
- **Donor.** The disc vehicle of the same type (`car`, `bike`, `boat` ...), the one with the mod line's handling name first,
  else the first of that type in vehicles.ide. Its `.dff` / `.txd` are the console stand-in (tagged as for peds), so the
  collision and the wheel and door positions are the donor's; the host drawer draws the mod's PC model on it. A PS2-format
  model is loaded as it is (its own collision).
- **Handling.** A handling name the disc does not have (`mycar ... MYCAR ...` in vehicles.ide and a `MYCAR` line in handling.cfg) gives
  the vehicle its own handling: weight, speed, brakes, suspension, seats, and whether the script takes it for a low rider or a street racer. The lines for motorbikes (`!`), boats (`%`) and
  aircraft (`$`) count too. Without a line for the name, or with a line that has the wrong number of columns, it drives like its
  donor. A handling line for a name that no vehicle has is refused. `newids cars` says which one a vehicle has.
- **Sound.** The donor's engine, horn and doors, or its own: a line for the vehicle in `gtasa_vehicleAudioSettings.cfg` (or
  `vehicleAudioSettings.cfg`), the file the PC game's limit adjuster reads: the model's name and 14 values. The engine sounds must be
  ones the disc has for that kind of vehicle; a line that does not fit is left out with a note. The disc's vehicles keep their sounds.
- **Traffic.** A vehicle drives around when a mod's `cargrp.dat` names it in a group.
- **Without the mod.** A save with the vehicle in a garage or as a parked car still loads: that car is left out, everything else is
  there. It stands in the garage again when the mod is back, unless the game has filled the garage anew in between.
- **carcols.dat / carmods.dat** lines for the new name work (the colours are the mod's).
- **Spawning.** `trainer newveh NAME [drive]`, `trainer veh ID`, and the trainer's vehicle list ("Mod vehicles", named by
  the model). `python tools/gamectl.py newids cars` lists the store use and each new vehicle's id, donor and model info.
- **Limit.** 384 new vehicles (`SA_NEWIDS_CARS_MAX=n` lowers it).

### What the game needed

- The handling rows of new names are in a block of the game heap whose distance from the game's own table is a whole number of rows, so
  the game's loader fills them with its own index arithmetic. A vehicle takes its row when it is made: the constructor runs with the
  donor's row holding the new vehicle's values for that moment (`src/game/sa_owncars.cpp`).
- `CModelInfo::AddVehicleModel` (0x28BC40) takes the next entry of a static store of 212 `CVehicleModelInfo` (count at
  0x798C20, 0xB8 bytes an entry, followed by the ped store) without a bound check. Past the 212 the entries now come from a
  block of the game heap (384 entries, 68 KB), each built with the game's constructor (0x28D260) and initialised as the
  original does. Nothing else addresses the store.
- The PS2 game finds a model by name through a precomputed name table (0x28B910, used when the table file is loaded): a new
  name was "no model", so the archive directory put the new `.dff` into the extra-objects directory and the vehicle's
  streaming entry stayed empty (the car never finished loading). The lookup now falls back to the new vehicles' names; the
  same lookup is what carcols.dat and carmods.dat lines use.
- Tables indexed by the vehicle's model id, found in the code: the audio settings (0x574D10: 0x20 bytes a model, ids
  400-611 only), the vehicle audio update (0x56FE60 keeps id - 400) and the kill statistics (`CDarkel`, 0x8014E0, 800 model
  ids, counted by 0x2D1D40 when the player blows a car up). The first two see the donor's id for a new vehicle; the settings come from
  the vehicle's own line when it has one, and the kill statistics have a place for every id.
- Car generators (`0x2967C0`, 400 slots at `0x7CC770`) accept new vehicle ids `>= 631` when `ms_modelInfoPtrs[id]` is populated
  (`SA_CARGEN_WIDE=0` restores the 400-630 bound). 

## New people

A mod's `peds` line (in its `data/peds.ide` or an IDE file of its own) with a name and an id the disc does not have adds a
pedestrian, with a skinned model of that name next to it (`myped.dff` + `myped.txd`, PC or PS2 format). On by default;
`SA_NEWIDS_IDEPEDS=0` merges such lines as they are, which is not enough for the game to find the model.

- **Model id.** The mod's id when it is free, else the lowest free one from 612 up. Pedestrians are not kept in saves.
- **Donor.** A disc pedestrian of the same type and animation group, else of the same type; its files are the console stand-in
  (`SA_NEWIDS_PED_DONOR=name` names another).
- **The line.** All 14 columns are needed. A type, statistic, animation group or voice that no pedestrian of the disc has is replaced
  by the donor's (`mods report` says which): the game would use an unset number for it.
- **On the street.** They walk around when a mod's `pedgrp.dat` names them in a group. `trainer newped NAME` puts one next to you;
  `newids peds` lists them.
- **Limit.** 64 (`SA_NEWIDS_PEDS_MAX=n` lowers it).

A skinned model without a `peds` line stays a special character that scripts load by name, as described above.

## New weapons

A `weap` line with a name the disc does not have adds a weapon MODEL when the mod ships its `.dff`. The game has room for 51 and uses 50; since
0.1.3 there are 256 more places in a block of the game heap. Past that, a line is refused with a note.

- **Id**: the mod's own when it is free, else the highest free one; `weapon.dat` lines that name the mod's id get the new one (`newids weapons` lists models and new weapon names).
- **weapon.dat**: a line of a weapon the game has (`M4`, `PISTOL`, ...) can name the new model, with its own damage, range and clip. A model id
  that nothing has keeps the disc's. Scripts that ask for the disc weapon's model before they give it get the new one loaded too.
- **HUD picture**: `<model>icon` in the weapon's own dictionary, as on the PC.
- **Animation**: the console stand-in is the disc weapon with the same animation file (else the Colt 45); its moving parts and muzzle flash are used.
- **Saves**: weapons are saved as type and ammunition, so a save works without the mod: the player has the disc's model again. Pickups are saved with a
  model id; those of a model that is gone are taken out when the save loads.

### A weapon.dat line with a name of its own

The game has 49 weapon types and no room for a 50th, but a `weapon.dat` line with a new name (`RAYGUN`) works: it becomes a **variant** of the disc weapon it
is most like (same slot, then fire type, animation group and flags; the log names it). In the player's hands it has its own model, HUD picture,
damage, range, clip, reload and accuracy, one line for each skill level if the mod has them (a level without a line uses the standard one's). Everybody else who carries the disc
weapon keeps the disc's. Up to 128, names of up to 23 characters.

- **Getting it**: the trainer's weapon list (category Mod weapons; `trainer weapon RAYGUN 100`), or a pickup of its model, also one a script places.
- **Saves**: the save keeps the variant. Loaded without the mod, or with the name gone, the player has the disc weapon it was made from, with the same ammunition.
- **Rampages, arrests, cutscenes** take the weapons away for a while. The code is written to give the variant back afterwards, but nobody has seen it in the game yet.
  If you get the disc weapon instead, please report it.

What stays: a variant shares the slot, sound, skill statistic and any special behaviour of its disc weapon, so the player carries one of the two at a time; people in the
street, gangs and the police never carry it; dropped at death it is the disc weapon; a script that gives a weapon by number gives the disc's. A line whose slot
(0, 10 to 12) or kind the disc has no weapon for is refused with a note. `SA_NEWIDS_WEAPON_TYPES=0` refuses all new names.

## New objects

Done, see [MODS_MAPS.md](MODS_MAPS.md): a mod IDE `objs` line for a name the disc does not have gets a free PS2 id (the id is
rewritten in the IDE and in every text IPL by the model's name), the model a console stand-in (a disc map object) the host drawer
replaces, the model-info store is enlarged past its 13980 entries, and the mod's own IDE / IPL / COL files become new disc
files with `gta.dat` lines. Checked with Project Props (317 objects): drawn and solid at Grove Street.

## Not done yet

- Skinned models as objects: see MODS_MAPS.md.
- Collision entries over 32000 bytes of a mod's `.col` are left out (the game's COLFILE loader has a 32 KB buffer): the largest
  pieces of a house or a wreck are not solid.
- Archives are read once at boot: `mods reload` does not add new models (restart).

## Design of the full remap layer (historical: steps 1-3 built, step 5 shipped as Wide ids below)

1. Allocate: every model id of a mod that is above 15079, or already used by a different disc model, gets a free slot
   from the 394 (list from `sa_free_ids`), recorded in `mods/.cache/ids.map` (mod, PC id, PS2 id) so it is stable
   between runs.
2. Rewrite at merge time (the merge layer already sees every line): `objs`, `tobj`, `anim`, `txdp`, `2dfx`, `hier` lines
   of IDE files; `inst` lines of text IPLs; the id field of binary IPL streams (`bnry` records) that the mod ships.
3. Scripts get `game.modelId(pcId)` for ids they know from PC lists.
4. Capacity is 394: small map mods and prop or vehicle packs fit, big map mods (thousands of objects) do not.
5. The expansion alternative (move the model table and streaming table into larger guest memory and shift the dictionary,
   collision, IPL and script bases in the ~60 functions that use 15080) was weeks of work and is what the Wide ids stages below shipped (default W = 5900, tables relocated by `tools/relocate_tables.py`).

## Wide ids (status)

The id space is still 15080 model slots. A wide model id cannot be reached through a hooked lookup: the game's model-info table and
streaming table are fixed arrays read by hundreds of functions, so more ids need those tables moved (a build-time rewrite of the
recompiled code). Peds do not need it (their wide number is a host label only).

Stage 0 (built, default on): `tools/relocate_tables.py apply <generated folder>` moves `CModelInfo::ms_modelInfoPtrs` (`0x09F00000`) and `CStreamingInfo` (`0x09F20000`) to their own 1 MB block in guest RAM just below the texture arena by shifting the one literal of every instruction that reaches them; `check` proves none is left. `tools/recompile.py` runs the pass by default (`SA_RELOCATE_IDS=1`, `SA_RELOCATE_TABLES=ptrs,stream`); `SA_RELOCATE_IDS=0` turns it off.

Stage 0b (default `W = 5900`; it was 256 first): `relocate_tables.py apply ... --shift W` widens the model id space to `15080 + W` (default `20980`) by moving every stream kind base up by `W`. `CMakeLists.txt` and `tools/recompile.py` default `SA_ID_EXTRA` to `5900` (overridden by `relocate_tables.json`'s `id_extra` when present), and `sa_mapmods.cpp` hands new objects the tail ids `15080..` first by default (`SA_WIDE_IDS=0` restores disc-gap allocation). Requires `PS2_RAM_SIZE >= 192 MB` (every build has a 256 MB guest RAM block, phones too). Every build's host code gets the numbers from `relocate_tables.json`: `tools/build.py` on a computer, `tools/android.py` / `tools/ios.py` through `tools/table_layout.py` (docs/ANDROID.md "The moved tables"); `src/game/sa_wideids.h` does not compile with extra ids and the old table addresses. Keep the old 15080-id behaviour with `SA_RELOCATE_IDS=0` (recompile) / `SA_ID_EXTRA=0` / `SA_WIDE_IDS=0`.

Memory-card saves keep the PS2 format with wide ids: the STREAMING block holds one byte per original streaming id (20006),
mapped to the shifted ids on save and load (`src/game/sa_savecompat.cpp`), so a save from a real PS2 (or PCSX2) loads and
plays at full speed, and the saves written by the 11-27 / 11-28 builds (one byte per wide id) are recognised and still load.
`SA_SAVE_STREAM_PS2=0` restores the wide block. Check: `python3 tools/save_load_check.py --exe build/sa --save <a PS2 .b>`
(hidden run: the save must load, not end in a new game, and run at about one flip per game frame). Map mods and saves:
[MODS_MAPS.md](MODS_MAPS.md) "Saves and map mods".

### Pool sizes follow the mods

The game's building, dummy, collision model, entry-info node and pointer node pools grow with the enabled mods' content: one
slot (plus a margin) per `inst` line of the mods' IPL files, one collision model per new model. The count is read once at
boot, so after turning a mod on or off restart the game; with no map mods the sizes stay as they are. Each pool
has a hard cap (buildings 100000, dummies 50000, collision models 50000, entry-info nodes 30000) and all of them together
may add a limited amount of heap (about 27 MB; 19 MB when the device could only give 128 MB of game memory); a pool that hits a limit logs it
(`[sa-limits] ... pool: ...`) and the pool-full report still shows if the game runs out. `SA_POOLS_SCALE=0` keeps the
content pools at the level's size; `SA_POOLS_BUILDINGS`, `_DUMMIES`, `_COLMODELS`, `_ENTRYINFO` set to `0` do that for one
pool; `SA_LIMITS_MODS=0` switches all mod scaling off.
