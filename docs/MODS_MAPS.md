# Mods: map mods and new objects

Status: PC map mods' IDE and text IPL files are rewritten to the PS2 model ids by model NAME, and PC mods that add NEW OBJECTS
(models the disc has no name for) are placed by their own IPL. Both on by default (`SA_MAPMODS=0` turns everything here off,
`SA_MAPMODS_OBJECTS=0` only the new objects). The switches and control commands are listed at the end.

## Why ids are rewritten

A PC map mod's IDE and IPL files use the PC game's model ids. The PS2 game numbers its models in its own order (LAe's
`laeskateparkLA` is 5390 on the PC and 5310 on the PS2), so a PC `inst` line would place another model. The model NAMES are the
same. The mods layer rewrites the id of every `objs` / `tobj` / `anim` / `2dfx` / `hier` IDE line and every text IPL `inst` line
by the name (`src/game/sa_mapmods.cpp`): a name the disc has gets the disc's id, so a mod IDE line changes that model's
draw distance and flags as the mod meant, and an IPL line places that model. A binary (`bnry`) stream IPL has no names; its ids are
translated through the mod's own IDE lines (see "Binary stream IPLs" below).

## New objects

A mod IDE `objs` line for a name the disc does not have adds an object when the mod ships a model the game can load:

1. **Id.** The mod's own id when the disc leaves it free (below 15080), else the lowest free slot (the PS2 table has 394 free
   slots, the default build 6294 with its 5900 wide ids; ids a new vehicle took are kept; `SA_WIDE_IDS=0` or a build with `SA_ID_EXTRA=0` keeps to the disc's 394). The merged IDE and every IPL get the PS2 id. Log: `newids notes` ("object NAME (MOD):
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

**Damageable and timed objects.** The game's stores for them have no bound check either: 70 damageable objects and 169 timed ones
(`CModelInfo::AddDamageAtomicModel` 0x28BA40, `AddTimedModel` 0x28BAC0; the disc uses 69 and 160). A map pack that gives more of its `objs` / `tobj`
lines to them (Proper Fixes with the PC game's whole map) made the 71st call jump to address 0 and ended the game a few seconds after
start. Past the disc's entries they now come from a block of the game heap (512 each, as for objects); when that is full too, the model is
skipped and `mods report` ends with a line `limit: N damageable objects skipped, no room ...` (the same for objects, peds, vehicles).

**Dictionary files the game does not have.** A PC map pack's `txdp` lines give dictionaries of the disc a parent that is only in the
mod, as a PC `.txd` (`dynsigns, properf_dynamic`), and some of its `objs` lines move a disc model to such a dictionary. The game makes
an empty slot for the name and, when the area is loaded, asks the disc for it: archive 0, sector 0, no sectors. That read fails and is
tried again for ever, behind "Error reading the disc". Such names are taken out before the game sees the file: the dictionary keeps its
disc parent (or none), the model its disc dictionary (a new one gets `generic`), and `mods report` says `N lines use texture
dictionaries the game has no file for (...)` at the mod's file. An object drawn by the game itself does not show textures that are only
in those PC parents; the host drawer reads them.

**Whose textures an object gets.** The host drawer follows the PC game: the dictionary the object's IDE line names (the line of the mod that
brings the model, else the disc's), then that dictionary's `txdp` parents; for each of them the mods' file, then the disc's. Only a texture
that is in none of them is looked for by its name in every dictionary of the mods. Many names stand for several pictures (`ws_goldengate2` is a
girder with holes for the Gant Bridge and a closed plate elsewhere), so the name alone is not enough.
Checks: `python3 tools/mods_txdfile_check.py` (no disc), `tools/mods_txdfile_live.py` (hidden game, a mod made from your disc's names).

## Animated objects

An `anim` line of a new name (`id, model, dictionary, animation file, distance, flags`) adds a moving object: a fan, a sign that turns, an oil
pump. The game has room for 92 animated models and its disc uses 89; since 0.1.3 up to 512 more are kept in a block of the game heap.

- The object plays the animation that has the MODEL's name, out of the `.ifp` the line names; its tracks move the model's parts by their frame
  names, as on the PC. The `.ifp` comes with the mod under a name of its own. An animation added to a file the disc has too is not read.
- The console stand-in gets the PC file's frames and one mesh for each part (32 parts at most); the host drawer draws the PC parts where the game
  moves them.
- A line whose `.ifp` neither the disc nor a mod has: the object is placed and stands still (`newids notes` says so).
- With all 512 places taken, the next models are skipped and `mods report` says how many.

### Animated objects without a moving part

An `anim` line may name a model of the disc that is a plain object there: Proper Fixes makes the airport's radar (`ap_radar1_01`) turn, and the
disc's model has one frame and no part below it. The game then keeps 0 bones for it and still writes a bit into "bone 0": into the size of the
next block of its memory. Moving past the airport very fast broke the game within a minute (a freeze, or a call of address 0). Such a model now gets room
for one bone and stands still, whichever model it is and whatever made it; the log names it once (`[sa-list] animated model 1682 has no moving
part`). A model with fewer parts than its animation has tracks is no fault: the game leaves such tracks out.
`SA_ANIM_NOBONES=0` = the game's own code. Check: `tools/mods_nobones_live.py` (hidden game, a mod of one made-up IDE line).

## 2dfx effects

`2dfx` lines give a model lights, smoke, fire and the like. The game has room for 100 (the disc uses 97) and wrote over its model table with
the 101st. From there on the effects now live in a block for 2048. Left out: lines past that, lines of a model that does not
exist, and more than 255 for one model. `newids stores` shows the use of this and the other small stores.

Not supported: skinned models
as objects, binary IPLs, ids above 15079 (they are remapped), more new models than there are free ids (6294 in a default build, 394 with `SA_ID_EXTRA=0`). A line that cannot be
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
  files leave 394 free slots, and the default build's wide ids 5900 more (6294 in all; 394 with `SA_ID_EXTRA=0`).
- **Pools.** A mod that replaces the city's text IPLs wholesale (LS Property Pack replaces LAn, LAn2, LAhills, LAe2 ... with about 2150 `inst`
  lines) puts every building and LOD of the area in the world at boot (the disc keeps them in stream IPLs); each entity takes a node of
  the sector lists it overlaps, a hill road or LOD dozens. The game's `CPtrNodeDouble` pool (6000 raised, 2800 on the PS2) was full
  (`[sa-limits] ptr nodes (double) pool full`, thousands of lines, then a crash). LAhills.IPL alone needs about 30000 nodes; the pack
  33600 in all (and the single pool grows from 48600 to 71600, with Franklin House 110300). The pools now get 48 double and 24 single
  nodes (16 bytes each) per mod `inst` line on top of the level's size (`sa_limits.cpp`; the pack: about 4 MB of the heap's 35 MB
  free). `SA_LIMITS_MODS=0` turns it off, `SA_LIMITS_PTR_DOUBLE=n` sets the double pool.
- **Binary IPLs.** A `bnry` IPL (the pack's 14 `*_stream*.ipl` laid over gta3.img / gta_int.img entries) carries PC model ids and no names.
  The pack ships one or two of an area's stream files only, so too few of the area's placements can be translated: they are left out
  (reported as "binary IPL with PC model ids", the disc's streams stay); the text IPLs and IDE / COL files of the pack are used. See
  "Binary stream IPLs" below: the mods that ship whole areas get theirs translated. `SA_MAPMODS_BNRY=1` serves them as they are (old behaviour).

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

A mod's version of one of those files is served in the disc file's place and is often shorter (the shadow meshes are left out). The
loader reads zeros behind the last entry: 2 KB of them or more mean "not loaded yet" to it, so it read the file again every frame, with new
memory for every model each time, until the game's memory was full (Proper Fixes' `gen_int5_2` and `int_veg_1`, about 15 s after a casino's
door). The rest is now filled with one entry that belongs to no model (`SA_MODS_COLPAD=0`: zeros, as before), and a model that is read again
gives its old data back first (`SA_COL_RELOAD_FREE=0`: as before). `drawdist` shows `colparse=read/over old data/on`.

**Bounds before the model enters the world.** The game files every map entity into the world's 50 m sectors by its model's bounding
box, and tests collision only for what is filed where you are. While the level loads, a model whose collision is in an area file still
has the disc's box. A mod that gives a small disc model a large shape (The Dark Knight Begins turns `tiny_rock`, 1 m wide, into a
170 m cave) was therefore solid only around its origin. Now the box of the mod's own collision entry is put on such a model before the
entity is added (`SA_MAPCOL_BOUNDS=0`: as before; `mapcol` shows `bounds_set`). Hidden run, 3007 downward probes over that cave and the
manor: 1349 missed the mesh before, 1 after (at an edge).

## A mod IPL that replaces a disc IPL keeps the disc's order

The disc's stream IPLs name a building's LOD by its index in the area's text IPL (`LAE.IPL` ...). A PC copy of that file (a retexture such as
JeffersonRetextured ships `Data/LAe.IPL`) has other entries inserted, so the indices move and buildings were paired with other buildings'
LODs. When at least half of the disc's `inst` lines are in the mod's file (same name, within 0.5 m), the mod's file is written with the disc's
lines at the disc's indices and the mod's other lines after them (LOD indices of the mod's lines follow). An object the mod moved further
than that takes the place of the nearest unmatched disc line of the same name, up to 10 m away (before, it stood there twice: at the old
place and at the new one). `SA_MAPMODS_IPLALIGN=0` = as shipped.

## Binary stream IPLs

Most of the city's buildings are in the stream IPLs inside gta3.img (`lae_stream0.ipl` ...), binary files (`bnry`) of 40 bytes a placement:
position, rotation, model id, area and flags, LOD index. The PS2's files have the PC's layout; only the model ids differ, and the LOD
index counts the `inst` lines of the area's text IPL (`LAE.IPL`), whose order a mod changes. A mod that ships its own gta3.img with these
files (Proper Fixes: 164 of them, 36696 placements) gets them translated (`src/game/sa_mapmods.cpp`, `Remapper::translateBinary`):
- the model id by name: the mod's own IDE lines name each PC id (then the other mods' lines), the name gives the PS2 id or the new object's
  slot. A PC id no IDE line names, or a name without a slot, is left out and counted.
- the LOD index: from its place in the mod's text IPL to the place of that line in the file the game is served (after the id rewrite and
  the disc-order pass above); a LOD farther than 600 m from the building is dropped (none), so a wrong pairing cannot hide a building.
- the files: the disc cuts an area into more, smaller files than the PC (`lae_stream0..6` against `0..5`), and the game keeps the
  rectangle in which it loads each file from the disc (it does not work it out again from a served file: a first try that spread the
  placements evenly left Santa Maria Beach without ground). The mod's placements of an area replace the disc's whole area, each in the
  disc file whose own placements' box holds it (the smallest such box), else in the nearest; the mod's order is kept inside each file.
  Proper Fixes: the files end up with about the disc's counts (at most 314 placements, the disc's largest has 264); 80 of 36671
  placements lie outside every box and go to the nearest file.
- an area whose translated placements are fewer than 80% of the disc's (a mod that ships one of five files, or lacks the IDE files) stays
  the disc's, as before.
- parked cars in the PC files are not used: the PS2's stream files carry none.
- the pools for buildings and their links grow by the placements the mods add over the disc's; the placements get collision near them as
  the text IPL ones do (`SA_MAPCOL`).

The game log and `mods report` have a line `map mods: binary stream IPLs: ...` with the counts.

**On by default** (`SA_MAPMODS_BNRYIDS=0` leaves them out and keeps the disc's streams, as up to 0.1.2). Two faults of the first try
are fixed for every mod:
- the game reads up to 16 entries of gta3.img in one read, from the first one's place, following "the next file on the disc" that it
  noted at boot from the archive's directory. It does not check that the next entry starts where the last one ends. A mod's entry that is
  bigger than the disc's is served behind the archive, so a read that reached it through its neighbour got other bytes: some stream files
  of an area came out empty and their buildings were missing, with only their low-detail models drawn (the house at Verona Beach,
  780,-1700). Before each stream request, every such link to an entry that is not right behind is now cut: that entry is read alone
  (`SA_IMG_CHAIN=0`: the game's links as they are). This holds for any grown gta3.img entry, models and textures too.
- the game keeps the pool places of a stream file's buildings as 16-bit numbers. With a mod that adds many objects the building pool
  passes 32767 places; a stream file whose buildings land above that would get a wrong range, and the game unloads a stream file's
  buildings by that range. Stream file buildings now start below it
  (`SA_IPL_RANGE=0`: as before).

## More IPL files than the disc has

The disc's `gta.dat` names 52 IPL files, 30 of them with `inst` lines, and two tables of the game's loader have room for little more.
`MODELS/CINFO.BIN` holds a list of small model fixes per file, taken by a running file number: for a mod's file the game read a range nobody
wrote and applied it through any pointer (Proper Fixes + Urbanize add 14 files: "guest fault ... JALR target 0x0" in the first game frame; six
more files happened to work). Files past the disc's 52 now get no such list. The table with the placed entities of each file has 40 places;
places past it are kept outside the game's memory, so a set of mods can add any number of IPL files with placements. `SA_IPL_FILES=0` = the
game's own code. Check: `tools/mods_iplfiles_live.py` (hidden game, 20 made-up IPL files).

## Saves and map mods

A save has the PS2 format with and without mods. It has no names for things of the map: a script's hidden or swapped building is its place
in the building table, a spray tag its running number, and both follow the order of the text IPL lines. So a map mod could shift them, and
one more tag was worse: the tags' block has one byte per tag, the game reads as many as the map has now, every later block then starts at
the wrong byte, and the game drops the save and starts a **new game without a word**. Proper Fixes did this with one tag lowered by 0.58 m,
counted twice (101 tags, a save has 100).

Now the disc's placements keep the disc's places, and the mods' own lines (marked while the mods' files are read) go to the far end of the
tables. A save made without a map mod loads with it on, and the other way round (`src/game/sa_mapsave.cpp`):

- Spray tags a mod adds are scenery: they cannot be sprayed and are not saved (one log line says so).
- The number of tags is read from the save itself, so a save with another number of them loads: what has no match is skipped, with one log
  line. Saves made up to 0.1.1 with such a mod on are matched tag by tag while the mod is on; with it off the tags are taken in order, so
  those after the added one are one off. Hidden and swapped buildings of such a save can be other buildings than before.
- A mod's file that is not the disc's file with changes (less than half of the disc's lines, or `SA_MAPMODS_IPLALIGN=0`) has all its lines
  at the far end; the disc's places stay empty, so what a save says about them does nothing.
- Not covered: a mod that changes the order or the number of the entrances (`enex`), garages (`grge`) or pickups in a disc file.

The log says what became of every save: `[mapsave] SAVE LOADED: all 28 blocks read`, or `[mapsave] SAVE REFUSED in block N of 28`.
`SA_MAPSAVE=0` = the old order (the two log lines stay). Checks: `tools/mods_mapsave_check.py` (the lines, no game),
`tools/mods_mapsave_live.py` (hidden game, a made-up mod with one tag lower).

## Switches

| Switch | Effect |
|---|---|
| `SA_MAPMODS=0` | no id rewrite, no new objects (the mods' files as they are) |
| `SA_MAPMODS_OBJECTS=0` | no new objects: new names get no slot (IDE lines and placements left out), a mod's own IDE / IPL / COL files are not served, the object store hook and the name fallback for objects are off |
| `SA_MAPMODS_COL_MAX=n` | largest collision entry (bytes, header included) kept in a COLFILE file (default 1040000, 32000 with `SA_MAPMODS_COL_BIG=0`) |
| `SA_MAPMODS_COL_BIG=0` | the loader's own 32 KB buffer: no big-entry hooks, entries over 32000 bytes left out |
| `SA_MAPMODS_IPLALIGN=0` | a mod's text IPL that replaces a disc IPL keeps the mod's own entry order (LOD indices of the disc's stream IPLs then point at other entries) |
| `SA_MODDRAW_IDETXD=0` | an object's textures by name from any dictionary of the mods, whichever comes first (wrong pictures: closed girders on the Gant Bridge with Proper Fixes) |
| `SA_MODS_TXD_GUARD=0` | `txdp` / `objs` lines that name a dictionary the game has no file for stay as shipped (the game can stop on "Error reading the disc") |
| `SA_IPL_FILES=0` | the game's own tables for IPL files past the disc's (it can crash at the start with many of them) |
| `SA_MAPSAVE=0` | the mods' lines mix with the disc's in the game's tables (a save can be refused, or hide other buildings) |
| `SA_MAPMODS_BNRY=1` | serve a mod's binary stream IPLs over the disc's (PC ids: wrong models) |
| `SA_MAPMODS_BNRYIDS=0` | a mod's binary stream IPLs are left out, the disc's streams stay (on by default they are translated and served: see "Binary stream IPLs") |
| `SA_IMG_CHAIN=0` | the game's one-read chains of gta3.img entries stay as they are, also to a grown entry served elsewhere |
| `SA_IPL_RANGE=0` | stream IPL buildings may get pool places above 32767 (as before) |
| `SA_MAPMODS_TOBJ=0` | a mod's new timed objects (`tobj` lines: neon signs) are left out, as before |
| `SA_MAPMODS_ANIM=0` | a mod's new animated objects (`anim` lines) are left out, as before |
| `SA_ANIM_NOBONES=0` | the game's own code for an animated model without a moving part (it breaks the game's memory) |
| `SA_NEWIDS_ANIM_MAX=n` | room for new animated objects past the game's 92 (default 512) |
| `SA_2DFX_STORE=0` | the 2dfx effects stay in the game's 100 places; lines past them are left out |
| `SA_2DFX_MAX=n` | places of the bigger 2dfx store (100 to 16384, default 2048) |
| `SA_MAPSAVE_PICKUPS=0` | pickups of a model that is gone (its mod was taken out) stay in a loaded save: the game can crash when it shows one |
| `SA_MAPCOL=0` | no extra collision slots near a map mod's placements (the old behaviour: models whose collision file is far away have none) |
| `SA_MAPCOL_BOUNDS=0` | a model keeps the disc's bounding box until its collision file is read (a mod's much larger shape is solid only near its origin) |
| `SA_MODS_COLPAD=0` | a shorter collision file of a mod is followed by zeros (the game can read it for ever and fill its memory) |
| `SA_COL_RELOAD_FREE=0` | a model's old collision data stays in memory when its file is read again |
| `SA_LIMITS_MODS=0` | no extra ptr node pool size for the mods' IPL lines |
| `SA_MAPMODS_OBJECT_DONOR=dff[:txd]` | the disc model that stands in for PC objects (default `kmb_ramp`, then four others) |

Control commands: `modplaces list` (the areas each map mod places things in, see TRAINER.md "Mod places"), `newids objects` (store use, each new object: id, mod id, donor, model info), `newids notes` (what the scan did), `mapcol` (the collision slots kept loaded near placements).
