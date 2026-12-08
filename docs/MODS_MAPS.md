# Mods: map mods and new objects

Status: PC map mods' IDE and text IPL files are rewritten to the PS2 model ids by model NAME, and PC mods that add NEW OBJECTS
(models the disc has no name for) are placed by their own IPL. Both on by default (`SA_MAPMODS=0` turns everything here off,
`SA_MAPMODS_OBJECTS=0` only the new objects). The switches and control commands are listed at the end.

## Why ids are rewritten

A PC map mod's IDE and IPL files use the PC game's model ids. The PS2 game numbers its models in its own order (LAe's
`laeskateparkLA` is 5390 on the PC and 5310 on the PS2), so a PC `inst` line would place another model. The model NAMES are the
same. The mods layer rewrites the id of every `objs` / `tobj` / `anim` / `2dfx` / `hier` IDE line and every text IPL `inst` line
by the name (`src/game/sa_mapmods.cpp`): a name the disc has gets the disc's id, so a mod IDE line changes that model's
draw distance and flags as the mod meant, and an IPL line places that model. A binary (`bnry`) IPL cannot be rewritten (no names) and is left out (see below).

## New objects

A mod IDE `objs` line for a name the disc does not have adds an object when the mod ships a model the game can load:

1. **Id.** The mod's own id when the disc leaves it free (below 15080), else the lowest free slot (the PS2 table has 394 free
   slots; ids a new vehicle took are kept). The merged IDE and every IPL get the PS2 id. Log: `newids notes` ("object NAME (MOD):
   id 19200 -> slot 3136").
2. **Model file.** A `.dff` of the name, loose or in a mod archive (`.img`), PC or PS2 format, not a skinned (ped) model. A PC
   `.dff` gets a console **stand-in**: a one-atomic map object of the disc (donor `kmb_ramp.dff`, `SA_MAPMODS_OBJECT_DONOR=dff[:txd]`
   for another), mesh packets tagged with a hash of the new name, put into `MODELS/MODADD.IMG` under the new name. The host
   drawer draws the PC model wherever the game draws the stand-in, as a map object ("MODS.md" PC-format files, `worldobj list`).
3. **Dictionary.** The IDE line's texture dictionary must be on the disc, or a `.txd` of that name must be in the mod (loose or
   archive). A PC dictionary gets a console stand-in dictionary (the donor's) in `MODADD.IMG`; the PC dictionary itself is what the
   host drawer reads textures from (offered under each object's own name too, so the object's own dictionary comes first).
   A PC dictionary named like a disc dictionary is used by the host drawer only (the game keeps its dictionary).
4. **Store.** The game's model-info store for `objs` lines (`CModelInfo::AddAtomicModel` 0x28B9C0) holds 13980 entries and the
   disc's IDE files use 13899. Past 13980 the entries come from a block of the game heap (`kExtraAtomicModels` = `max(512, W + 512)`,
   `SA_NEWIDS_ATOMS_MAX` overrides), built with the game's constructor, as for new vehicles ("MODS_IDS.md").
5. **Name lookup.** Collision files bind to models by name (`CModelInfo::GetModelInfo(name)`); the game's precomputed name table
   (0x28B910) does not know new names, so the lookup falls back to the new vehicles' and new objects' names
   (`modelInfoByTableHook` in `sa_newids.cpp`). `newids objects` lists each new object's id and model info address.

Not supported: `tobj` (timed) and `anim` lines of new names (the game's stores for them have 9 and 16 free entries), skinned models
as objects, binary IPLs, ids above 15079 (they are remapped), more than 394 new models in all (the table). A line that cannot be
added is left out of the IDE and its `inst` lines out of the IPL (the LOD indices of the lines after it are corrected).

## The mod's own data files

A mod's `.ide`, `.ipl` or `.col` that no disc file of that name matches (`Fr_kl.IDE`, `ProjectProps.ide`, a placement `.ipl`,
`cc_fr.col`) is served as a **new disc file** `DATA/MAPS/MODnnn.IDE` / `.IPL` / `.COL`, the way `MODADD.IMG` is, and the merged
`gta.dat` gets a line for it: `IDE` lines after the last IDE line (before the IPLs), `COLFILE 0` lines after them, `IPL` lines
after the last IPL line. COL3 / COL4 files become COL2 (`sa_modconv`); the ids of IDE and IPL lines are rewritten as above.
`.col` entries of a mod's own archive (Project Props' `Pp.col`) are served and loaded the same way.

Which files load follows the PC game's Mod Loader: a mod with a `gtadat.txt` or `loader.txt` (`IDE path`, `IPL path`,
`COLFILE 0 path`, `IMG path` lines) loads only the files it names (Project Props' optional `Graffiti.ipl` is commented out
there, so it stays off); a mod without such a list gets all its IDE, IPL and COL files. `mods report` lists them as Loaded.

## What the game's own loaders needed

- **COLFILE entry buffer.** `fileload.nm` 0x8923a0 (the `COLFILE` line) reads each collision entry's body into a static 32768-byte
  buffer (0x89BB80, address baked into the overlay code) with no bound check; the game heap follows it, so an entry over about 32 KB
  overwrote the heap and the load stopped at "Loading MODnnn.COL". The mods layer now hooks the loader's file read (0x233250, called from
  0x892434) and its collision parsers (0x3C7B20 COL2 / 0x3C7D70 COL1): an entry body larger than the static buffer is read into a 1 MB block
  of the game heap (operator new 0x101700, made once, logged `COLFILE big-entry buffer`) and the parser gets that address (it copies the
  data into its own allocations). Entries up to about 1 MB are kept (`SA_MAPMODS_COL_MAX=n`), so Franklin House's shell (parts up to
  about 160 KB) and the 22 big Project Props entries are solid. `SA_MAPMODS_COL_BIG=0` = the old behaviour: no hooks, entries over 32000
  bytes taken out of the file and listed in `newids notes`.
- **No collision model yet.** The same loader, for a model info without a collision model, allocates one but leaves the register
  that should hold it as the caller had it (the path in the `gta.dat` text): the entry's data went into the text buffer and the
  model stayed empty. A new object with an entry in a mod's `.col` gets an empty collision model when its model info is made
  (`addAtomicModelHook`: operator new 0x12BF50, constructor 0x12BE60, `SetColModel` 0x290420, as the loader does it), and the loader
  fills it.
- **Free ids.** New models take free slots from 612 up (below are peds, weapons and the vehicle range 400-611); the disc's IDE
  files leave 394 free slots in all.
- **Pools.** A mod that replaces the city's text IPLs wholesale (LS Property Pack replaces LAn, LAn2, LAhills, LAe2 ... with about 2150 `inst`
  lines) puts every building and LOD of the area in the world at boot (the disc keeps them in stream IPLs); each entity takes a node of
  the sector lists it overlaps, a hill road or LOD dozens. The game's `CPtrNodeDouble` pool (6000 raised, 2800 on the PS2) was full
  (`[sa-limits] ptr nodes (double) pool full`, thousands of lines, then a crash). LAhills.IPL alone needs about 30000 nodes; the pack
  33600 in all (and the single pool grows from 48600 to 71600, with Franklin House 110300). The pools now get 48 double and 24 single
  nodes (16 bytes each) per mod `inst` line on top of the level's size (`sa_limits.cpp`; the pack: about 4 MB of the heap's 35 MB
  free). `SA_LIMITS_MODS=0` turns it off, `SA_LIMITS_PTR_DOUBLE=n` sets the double pool.
- **Binary IPLs.** A `bnry` IPL (the pack's 14 `*_stream*.ipl` laid over gta3.img / gta_int.img entries) carries PC model ids and no names:
  nothing can translate them to the PS2 ids, and over the disc's streams they place other models. They are left out (reported as
  "binary IPL, PC model ids", the disc's stream stays); the text IPLs and IDE / COL files of the pack are used. `SA_MAPMODS_BNRY=1`
  serves them as they are (old behaviour).

## Checked with real mods (hidden runs, quick build)

| Mod | Result |
|---|---|
| Stunt map in Los Santos (`LAe` / `LAn2` ide + IPL replacing the disc's) | 293 of 293 IDE and 377 of 377 IPL names are on the disc: ids rewritten by name, no new slots. The PC map's ramps stand where the mod put them (e.g. 1664,-1230,235); the control run has nothing there. Solidity not checked. |
| The lost island (6 IPLs + its own `gta.dat`) | The mod's IPLs are new disc files; its `gta.dat` lines for files the disc lacks are dropped (they made the game search `\DATA\THE LOST.IPL` forever at boot). 1519 placements, all names on the disc: the island (mesa, trailers, houses, windmill) is drawn near Santa Maria beach (about -100,-1800 to 50,-2200). Collision: see "Collision of placed disc models" (without it half the placements had none). |
| Project Props, Franklin House | see "New objects" above |
| Skatepark Remastered (PC dff / txd replacing disc models, `lae_5.col`) | boots, goes through the PC model replacement path; not visually verified (dark scene) |

## Collision of placed disc models

The game streams collision by area: the disc's `gta3.img` holds about 200 collision files, each a collision slot with a rectangle of
the world, and a slot is requested only while the player is inside its rectangle (rectangles come from a table made for the disc's own
placements). A map mod that places disc models where the disc does not (the lost island puts desert rocks, jetties and stairs off the
Santa Maria beach) was drawn, but the slots of those models stayed unloaded there: the player walked through half of it (hidden test,
1320 outdoor placements: the ground height differed from the run without the mod at 680, 52 %; models of always-loaded files had
collision, those of area files such as `countn2_11` 1 of 19, `sfxref` 0 of 22, `laxref` 1 of 19 did not).

While the player is within 120 m (plus a 150 m margin around the placements, grouped by 250 m cells) of an enabled mod's placements
(`src/game/sa_mapcol.cpp`), the slots of the placed models get one more reference, which makes the game's own per-frame loop request and
keep them; the reference is given back 4 s after the player is farther than 260 m. After: 1320 of 1320 placements differ, a stair that
gave the seabed (-61 m, CJ swam under it) now gives its top (25.9 m, CJ stands on it). About 55 more collision files are loaded near the
island (24 slots loaded at the spawn, 79 at the island, 21 back in Los Santos) and the streaming memory runs fuller there: a sweep of the
whole island raised the model memory setting by 8 MB (`drawdist` message) on a 128 MB game. `SA_MAPCOL=0` = the old behaviour, `mapcol`
(control command) lists the groups and which are held.

## A mod IPL that replaces a disc IPL keeps the disc's order

The disc's stream IPLs name a building's LOD by its index in the area's text IPL (`LAE.IPL` ...). A PC copy of that file (a retexture such as
JeffersonRetextured ships `Data/LAe.IPL`) has other entries inserted, so the indices move and buildings were paired with other buildings'
LODs. When at least half of the disc's `inst` lines are in the mod's file (same name, within 0.5 m), the mod's file is written with the disc's
lines at the disc's indices and the mod's other lines after them (LOD indices of the mod's lines follow). `SA_MAPMODS_IPLALIGN=0` = as shipped.

## Switches

| Switch | Effect |
|---|---|
| `SA_MAPMODS=0` | no id rewrite, no new objects (the mods' files as they are) |
| `SA_MAPMODS_OBJECTS=0` | no new objects: new names get no slot (IDE lines and placements left out), a mod's own IDE / IPL / COL files are not served, the object store hook and the name fallback for objects are off |
| `SA_MAPMODS_COL_MAX=n` | largest collision entry (bytes, header included) kept in a COLFILE file (default 1040000, 32000 with `SA_MAPMODS_COL_BIG=0`) |
| `SA_MAPMODS_COL_BIG=0` | the loader's own 32 KB buffer: no big-entry hooks, entries over 32000 bytes left out |
| `SA_MAPMODS_IPLALIGN=0` | a mod's text IPL that replaces a disc IPL keeps the mod's own entry order (LOD indices of the disc's stream IPLs then point at other entries) |
| `SA_MAPMODS_BNRY=1` | serve a mod's binary stream IPLs over the disc's (PC ids: wrong models) |
| `SA_MAPCOL=0` | no extra collision slots near a map mod's placements (the old behaviour: models whose collision file is far away have none) |
| `SA_LIMITS_MODS=0` | no extra ptr node pool size for the mods' IPL lines |
| `SA_MAPMODS_OBJECT_DONOR=dff[:txd]` | the disc model that stands in for PC objects (default `kmb_ramp`, then four others) |

Control commands: `modplaces list` (the areas each map mod places things in, see TRAINER.md "Mod places"), `newids objects` (store use, each new object: id, mod id, donor, model info), `newids notes` (what the scan did), `mapcol` (the collision slots kept loaded near placements).
