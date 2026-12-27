# In-game trainer menu (F5 / Insert)

## One menu: Trainer, Mods and CLEO

The trainer, the Mod Bay and the CLEO script list are **one menu** with tabs, opened with F5 (docs/UX_MENUS.md). A rail on the left lists the tabs, the
tab's page is in the middle and the help line under the rows says what the selected entry does (the ABOUT panel on the right: General > Interface > *Help panel*, off by default). Every page uses the same
theme, rows, switches, focus, toasts and touch rules.

| Tab | Holds | Key |
|---|---|---|
| **Game** | | |
| Player | god mode, infinite armour, regen, no-clip, health, armour, money, wanted level, unstick, eject, speed, nearest vehicle | F5 / Insert |
| Vehicle | spawn list, driver's seat switch, model id, Tuning garage, Vehicle tools | |
| Weapons | ammo, ammo set, weapon list | |
| World | Weather, Pedestrians, People (nearest / aimed), Camera / cheats / debug (free camera, original cheats, status, screen fading), the clock, Clear the area | |
| Teleport | your position, save here, saved places, recent places, the map marker, places by region, all places, Mod places, mark / return to a spot | |
| Local 2 players | pads, start / end co-op, controller mode, two-player markers | |
| Experimental | Missions (replay mode); only when `SA_TRAINER_EXPERIMENTAL` is not 0 | |
| **Add-ons** | | |
| Mods | every mod with a switch and what it changes (counts by kind); Enter opens the mod's page (what it replaces, who wins, keys, Rename); Find, Install all, Install from a path, Rescan, Open the mods folder, Conflicts, Load order, Card view (the full-page Mod Bay) | |
| CLEO | scripts on request and running ones, each with a start / stop switch, Reload all scripts, Stop all running scripts | |
| **More** | | |
| Settings | All settings (F2), Controls (keys, mouse, pad: rebinding and the pad remap, `SA_CONTROLS_PAGE=0` off), toast messages, trainer beep, panel opacity and size, Quit the game (asks first; `SA_F5_QUIT=0` off) | F2 (rebindable) |
| Reports | opens the report page | no key on a new install (bind one in F2 > Controls > Menu and tool keys; the Tool keys mode is in Controls > Advanced; an old sa.ini keeps F10) |

- **F5 / Insert** opens the menu on the tab list with the cursor on the tab you used last (never Mods / CLEO), nothing entered, and closes it.
  F5 is **the one menu key**: Mods, CLEO, the tuning garage, teleports, Settings (F2) and Reports are all reachable from it.
  F6 and F7 are quick save and quick load ([SAVES.md](SAVES.md#quick-saves-and-autosaves)). The F2 key, the report page's key (if set) and their rebinding in F2 > Controls stay as they were,
  and the rail shows them.
- **Switching the menu off** (F2 > General > Interface > *Trainer menu (F5)*, `ui.trainer_menu`, `SA_TRAINER_MENU=0`; on by default): the
  menu cannot be opened by the player any more - F5 (or the key you chose), Insert, the pad chord (Select + Start) and the touch screen's
  trainer button do nothing, the button leaves the top row, and the Mods, CLEO and Tools pages (they live inside the menu) go with it:
  manage mods and CLEO scripts from the launcher. F2 has no way into the menu either. What keeps working: F2, the report key
  (the report key, if you set one), the toasts, mod scripts (Lua and CLEO) and their keys, mod settings, vehicle and mod hotkeys, co-op, and
  Select + R3 (Capture now). Only the menu is switched off, not the trainer's hook (that is `SA_TRAINER=0`, which also stops the scripts,
  the toasts and everything that runs on the game thread). A menu that is open when you switch it off closes and gives the game its
  input back. No-clip and the free camera end with it, because only the
  menu can end them and they take the movement keys. Other cheats already on (god mode ...) stay on: switch the menu back on to
  change them. The trainer has no
  hotkeys of its own beyond the menu: no-clip and the free camera take the movement keys only while they are on. The control
  channel's `trainer ...` commands (tests) still work: they are not player input.
- Focus: the **tab list has it when you open the menu with F5 / Insert** (`trainer open TAB` goes straight into a page).
  Up / Down (D-pad, wheel) change the tab, Enter / Right / Cross enter it (Reports and Settings > All settings open their windows).
  Inside a page, **Left / D-pad left** on a first page with nothing to adjust, or **Backspace / Esc / Circle**, goes back to the
  tab list; on the tab list Backspace / Esc / Circle close the menu. A click or tap on a rail entry switches to it. On a narrow screen the rail and the page take turns (the
  page's back button at its first level opens the rail) and the description moves off the screen; on a medium one it is
  hidden and only the rail and the page show.
  **Compact pages** (default): inside a page the rail is hidden too, and the page and the description panel start at the left edge, so more of the
  game shows; the page's back button (its header), Backspace / Esc / Circle or Left bring the rail back. `SA_MENU_COMPACT=0` keeps the rail beside the page.
- **Layout** (docs/UX_MENUS.md): the page is as wide as its rows (General > Interface > *Menu row height*: Compact by default or
  Roomy; `SA_MENU_FIT=2|1`), and on a phone or tablet held upright it is a bottom sheet under the
  game picture (*Bottom sheet on phones*, `SA_MENU_SHEET=0` = the left column). In the tuning garage the camera puts the car in
  the middle of what the panel leaves free.
- The help line (and the ABOUT panel when it is on) shows the text for the selected row (written once, in the entry registry
  `src/game/sa_menu_entries.cpp`; mods and scripts describe themselves). The footer lines keep the key hints.
- Toasts are the trainer's: a mod switched on or off, a script started or stopped, a rescan all use the same popups (and the
  trainer beep).
- The earlier separate windows (the trainer's own main list and window, the F7 CLEO list, the F6 key for the card page) are gone; the
  Mods tab's *Mod Bay (card view)* row still opens the full-page Mod Bay. `SA_TRAINER_UI`, `SA_UNIFIED_MENU` and `SA_KEYS_LEGACY` are ignored, and
  `ui.unified_menu` / `controls.legacy_menu_keys` lines in an old sa.ini are left alone.
- The old window's typed x / y / z teleport and its Status debug lines (ped and vehicle pointers, hook ticks, frontend sound count) are
  not in the menu (it has no text entry that works on a pad or a phone); the control channel still has `trainer tp X Y Z [INTERIOR]`,
  `trainer status` and `trainer ticks`.

Where entries used to live (the audit behind this layout): the old main list's *Pedestrians*, *People*, *Weather* and *Misc /
Debug* are now on the World tab; *Tuning garage* is only on the Vehicle tab (it was on the main list as well); the *Mod Bay*
and *CLEO scripts* actions of Misc / Debug became the Mods and CLEO tabs; the trainer's *Settings* page is the Settings tab
and gained the link to F2; the old *Status* readout and *Original cheats* stay under World > Camera, cheats and debug. F2 has no Mods page any more
(mods live on the Mods tab). Control channel: `trainer open [TAB]`, `trainer tab TAB|rail|content|next|prev`,
`trainer menu` (tab, focus, layout, the description) for hidden checks; `python3 tools/unified_menu_check.py` is the plain C++ test of the
tab and key rules, `tools/unified_menu_live.py` the hidden-run check.

A keyboard menu for testing, drawn as a panel on the left of the screen. **It does not block the game**: the character still walks, drives and looks around with the usual keys and mouse while the panel is open, and the mouse stays captured. `SA_TRAINER=0` disables the trainer.

| Key | Does |
|---|---|
| F5 or Insert | open / close the menu |
| Up / Down | move the selection (wraps; holding repeats), PageUp / PageDown jump a page |
| Enter | open a submenu, apply, toggle, spawn / pick the highlighted list entry |
| Left / Right | change a number or choice (health, ammo, hour, model id, wanted level ...) or flip a switch |
| Backspace / Esc | back one level; from the first level it goes to the tab list, and from there it closes the menu (Left does the first step in one key) |
| Tab / Shift+Tab, L1 / R1 on a pad | in the vehicle, pedestrian and weapon lists: next / previous category (see below) |

There is no text input in the trainer: no search box, no favourites, no recent list, so no key is ever captured by a text field.

### Vehicle, pedestrian and weapon lists

These three lists are sorted by name and split into category chips: **All**, then the categories. Vehicles: Sports cars, Lowriders, Muscle / Classic, Sedans, Compact, Wagons / Vans, SUVs / Off-road, Trucks / Heavy, Buses, Emergency, Service, Bikes, Boats, Planes, Helicopters, RC vehicles, Trains / Trams, Trailers, Special / Novelty (every id 400-611 is in one). Pedestrians (by the game's own model names, gangs labelled with their gang): Gangs, Mafia & criminals, Police & military, Medics & fire, Workers & service, Civilian men, Civilian women, Prostitutes, Special / Novelty. Weapons: Melee, Novelty, Thrown, Handguns, Shotguns, Submachine guns, Assault rifles, Rifles, Heavy, Equipment. Weather and the Teleport places are sorted by name too.

Key map inside these lists:

| Input | Does |
|---|---|
| Left / Right, or L1 / R1 on a pad | previous / next category, from any row (on the Model id and Ammo rows Left / Right change the number instead; use Tab there) |
| Tab / Shift+Tab | next / previous category from any row, also when a category is empty; the categories wrap around |
| Up / Down (D-pad), mouse wheel | move the selection; PageUp / PageDown jump a page |
| Enter, or South (Cross / A) | spawn / give the highlighted entry |
| Backspace, or East (Circle / B) | back out of the list (from the first level it closes the panel); F5 / Insert closes the panel from anywhere |

The panel remembers the last category per list in `trainer.ini` next to `sa.ini` (`SA_TRAINER_INI=path` uses another file; the file is plain text and safe to edit or delete; lines from older versions, such as favourites and recent picks, are ignored). The first time, the first category opens instead of the whole list. The vehicle page keeps the spawn by model id ("Model id" row on the Vehicle menu, Enter spawns it), the pedestrian page keeps its Model id row at the top. While the panel is open the pad's D-pad, Cross, Circle, Triangle, L1 and R1 and the mouse wheel go to the panel and not to the game.

While the panel is open the game does not receive Up, Down, Left, Right, Enter, Backspace or Tab (they would otherwise drive the D-pad and the pause menu); every other key and the mouse still go to the game. The panel hides itself while the pause menu or the F2 settings menu is up. The counter at the bottom right is the position in the list (for example 6 / 34).

Menus: Player (god mode, no-clip, health, armour, money), Vehicle (spawn list, "Sit in the driver's seat" switch, spawn by model id), Pedestrians (spawn list, model id), People (nearest / aimed ped), Wanted, Weapons (ammo, ammo set, list), Teleport (places by region incl. 20 interiors, all places, saved places, remember / go back to a position), World / Time (clock, freeze, clear area), Weather (lock), Misc / Debug (free camera, original cheats, status, screen fading), Settings (toast messages, panel opacity and size). The world tools are described below.
Menus: Player (god mode, no-clip, health, armour, money, wanted level and the player options below), Vehicle (spawn list, "Sit in the driver's seat" switch, spawn by model id), Pedestrians (spawn list, model id), Weapons (ammo, list), Teleport (places by region incl. a few interiors, all places, remember / go back to a position), World / Time (clock, freeze), Weather, Misc / Debug (free camera, original cheats, status), Settings (toast messages, panel opacity and size).

### Skin (player model)

Player > **Skin (player model)** changes who you play: **Reset to CJ**, a **Model id** row (Left / Right change the number, Enter applies
it; 0 is CJ), **Mod peds (new ids)** (the new peds mods add, by name) and the stock pedestrians with the same category chips as the
Pedestrians page (Enter on one). The game's own script commands do it (REQUEST_MODEL, LOAD_ALL_MODELS_NOW, SET_PLAYER_MODEL, and
BUILD_PLAYER_MODEL for CJ), so streaming and the animation group follow. Not in a vehicle: the menu says "Get out of the vehicle
first". Control channel: `trainer skin ID | NAME | cj` (`trainer skin` alone says the current model). `SA_TRAINER_SKIN=0` removes the page.
New clothes, a haircut, fat or muscles show once you are CJ again (`SA_TRAINER_SKIN_CLOTHES=0`: the game's own way, which breaks the skin's
model). In multiplayer the others see the skin you picked. It changes the looks and the walk only: you are as strong and as easily hurt
as CJ (`SA_SKIN_STATS=0`: with the numbers of that person, as the game does it).

### Wardrobe (clothes, haircut, tattoos)

Player > **Wardrobe (clothes)** changes what CJ wears from anywhere, not only in a shop or at the wardrobe in a safe house. The pieces are the
ones the game's own price list sells (DATA/SHOPPING.DAT, as the game reads it, so a mod's list counts), with the names the shop signs show.
The page has a row for each body part: **Haircut**, **Torso**, **Legs**, **Shoes**, **Hat**, **Glasses and masks**, **Necklace**, **Watch** and
**Costume** (the cop, pimp, valet suits and the others), then **Tattoos** (nine rows, one for each part of the body), **Outfits** and **Take
everything off**. On a row Left / Right put the next piece on at once, Enter opens the whole list of that part (a tap does too): Enter on a piece
wears it, the first row of a list takes the piece off (the torso, haircut, legs and shoes have no "off": they go back to the plain piece in the list).

Under the hood it is what the shops do: GIVE_PLAYER_CLOTHES (0784) with the keys of the texture and the model name, then BUILD_PLAYER_MODEL
(070D). Several changes in a row make one rebuild, which waits while CJ is in a vehicle or a cutscene runs. The clothes are CJ's own
(CPedClothesDesc), so the game saves them with the game as for bought clothes, and the cutscenes use them. While you wear another skin the
clothes change but show when you are CJ again. **Outfits** keeps how CJ looks now in one of five slots (`outfits.ini` next to `sa.ini`,
`SA_TRAINER_OUTFITS=path` uses another file) and puts it on again later. The trainer changes the first player only; in multiplayer the others
see the clothes ([how](MULTIPLAYER.md#what-you-share)). Control channel: `trainer wardrobe state | items PART | wear PART TEXTURE|none | cycle PART +1|-1 | strip | save N | outfit N | rebuild`
(PART 0 torso, 1 haircut, 2 legs, 3 shoes, 4 to 12 tattoos, 13 necklace, 14 watch, 15 glasses, 16 hat, 17 costume). `SA_TRAINER_WARDROBE=0` removes the page.

### Player options

The Player page holds, besides god mode, no-clip, health, armour and money:

God mode keeps CJ's health full every frame and makes him proof against bullets, fire, explosions, falls / collisions and
melee (the game's own proof flags, as missions set them; his own flags come back when it is turned off). The two kills
the proof flags do not stop, a vehicle blowing up with CJ inside and a script setting his health to 0, are skipped for
him while it is on. `SA_TRAINER_GOD_PROOFS=0`: the health top-up only; `SA_TRAINER_GOD_KILLS=0`: those two kills still
kill him.

| Row | Does |
|---|---|
| Infinite armour | armour kept at 100 every frame (`trainer infarmour 0/1`) |
| Health and armour regen | +4 health and +2 armour per second up to the maximum, only while alive (`trainer regen 0/1`) |
| Never wanted | the game's maximum wanted level is 0 while it is on, and any level that still shows up is cleared (CLEAR_WANTED_LEVEL): no stars, no police. Off: the story's maximum again, also when the story raised it meanwhile; every save holds that one. A save made with it on by 0.1.2 or older holds a maximum of 0, so no police come in it even with the switch off: switch it on and off once, then six stars are possible, and save. Saved in `sa.ini` (`trainer.never_wanted`) and applied again after a restart or a loaded game (`trainer neverwanted 0/1`) |
| Wanted level now / Set the wanted level / Clear the wanted level | the level 0-6 through ALTER_WANTED_LEVEL / CLEAR_WANTED_LEVEL (Left / Right choose, Enter applies); setting a level above 0 switches "Never wanted" off first (`trainer wanted N`). The game allows four stars at first and more as the story goes on; the trainer gives five and six at any time. The story's own maximum comes back when the stars are gone and is what a save holds (`SA_TRAINER_STARS=0`: stops at the story's maximum) |
| Unstick (clear tasks) | CLEAR_CHAR_TASKS_IMMEDIATELY on the player: ends a stuck animation or task. In a vehicle it also puts the player out of it (`trainer unstick`) |
| Eject from the vehicle | out at once, 2.5 m to the vehicle's left (WARP_CHAR_FROM_CAR_TO_COORD) (`trainer eject`) |
| Instant stop | the vehicle's (or the character's) movement and spin set to zero (`trainer stop`) |
| Instant speed-up | the vehicle gets +54 km/h along its heading, at most 288 km/h (`trainer boost`) |
| Teleport to the map marker | (Teleport page) to the marker set on the pause menu map (Circle: TARGET ON/OFF; with the mouse a click, see docs/CONTROLS.md "Map screen"), outside, with the vehicle. With no marker it says so. The ground height is not guessed: the map around the marker is streamed in, CJ (or the vehicle) is held at 700 m above it, and the game is asked (GET_GROUND_Z_FOR_3D_COORD from 1000 m, after REQUEST_COLLISION) every 8 frames until three answers agree; then CJ is put 1 m above that surface (a hilltop or a roof included) and let go. Open sea has nothing to hit: after 7 s CJ goes to the sea surface. Refused inside an interior. `trainer marker` runs it, `trainer player` shows the last result; `SA_TRAINER_MARKER_OLD=1` is the earlier version |
| Nearest vehicle: drive it / as passenger | the nearest vehicle within 150 m (not trains or trailers; for driving, one with nobody at the wheel), entered at once (WARP_CHAR_INTO_CAR / WARP_CHAR_INTO_CAR_AS_PASSENGER, first free seat); from another vehicle the player leaves it first (`trainer nearveh`, `trainer nearveh pass`) |

`trainer player` shows the state of these options (never wanted, cleared levels, wanted level and chaos points, marker position). `SA_TRAINER_PLAYER=0` hides them (the wanted rows stay): the old behaviour.
Menus: Player (god mode, no-clip, health, armour, money), Vehicle (spawn list, "Sit in the driver's seat" switch, spawn by model id, Tuning garage, Vehicle tools), Tuning garage (see below), Pedestrians (spawn list, model id), Wanted, Weapons (ammo, list), Teleport (places by region incl. a few interiors, all places, remember / go back to a position), World / Time (clock, freeze), Weather, Misc / Debug (free camera, original cheats, status), Settings (toast messages, panel opacity and size).

A teleport selects the target interior first (0 = outside, so leaving a house or shop by teleport loads the street again; `SA_TRAINER_TP_INTERIOR=0` leaves the interior untouched, the old behaviour). Leaving an interior also turns off the extra colour set the story switches on inside many of them, as walking out would; otherwise the street stays dim and grey (`SA_TRAINER_TP_EXTRACOLOUR=0` keeps the old behaviour). Entering an interior does not set one: the light there is the street's.

The place regions of the Teleport page: Los Santos, San Fierro, Las Venturas, Countryside / desert (Mount Chiliad summit, Sherman Dam, Hunter Quarry,
Lil' Probe Inn, Big Ear ...), Airports (the four airports, the runways, Verdant Meadows, Area 69), Safehouses (the exteriors), Interiors and the two-player
markers; "All places" lists every one by name. Each region is a scrolling list (Up / Down, mouse wheel, touch drag). Places marked "approx." are map coordinates that were
not checked by eye; the safe teleport below settles on the ground at whatever height they were given.

Every teleport (coordinates, places, saved places, the map marker, mod scripts) is a safe teleport: a vehicle arrives flat, upright and at rest; the map and the collision around the target are asked for (the game's LoadScene and REQUEST_COLLISION); then you (or your vehicle) are held still at the target until the game finds the ground there, and put on top of it if the target was inside it (4 s at most). Teleports asked for faster than they can run collapse: only the newest one runs (holding Enter on a place, clicking saved places in a row). Before, a car teleported into a spot whose collision had not loaded yet fell through the floor and was thrown off when the ground arrived; a speed that ends up not a number then hung the game (see `physguard` in docs/REPORTING.md). `trainer tpstat` counts collapsed, held, grounded and lifted teleports; `SA_TRAINER_TP_SAFE=0` is the old teleport.

Free camera: detached camera flown with the movement keys, Space/C for up/down, Shift for speed, mouse or I J K L to look; the player gets an idle pad. Turning it off restores the follow camera. Toast popups at the right edge confirm actions (spawn, cheat, weapon, teleport, ...).

Trainer beep: every toast (trainer action or F2 setting change) also plays the game's own menu sound through its audio engine: the "select" sound for on / done, the "back" sound for off, another one for an error. It is the same frontend sound the pause menu uses, so it follows the volume settings. Setting "Trainer beep" (F2 Sound page, F5 Settings), on by default; not played while loading or on the title screen. `trainer audio` shows the frontend sound counters, `trainer beep N` plays frontend sound N.

The "Sit in the driver's seat" switch is on by default; the choice is kept in `sa.ini` (`trainer.drive_in`, a missing key means on).

Switches: `SA_TRAINER_EXPERIMENTAL=0` (no Experimental page), `SA_TRAINER_QUEST_PLACE=0` (a mission starts where you stand), `SA_TRAINER_FREECAM=0`, `SA_TRAINER_TOASTS=0`, `SA_TRAINER_DRIVE_IN=0`, `SA_TRAINER_DRIVE_CLEAR=0` (spawn into the seat without ending what CJ was doing), `SA_TRAINER_DRIVE_CAM=0` (no camera restore after swapping vehicles; fixes the camera staying on a bicycle / bike), `SA_TRAINER_BEEP=0`.

The seat of a car or bike is taken a few game frames after the vehicle appears (`SA_TRAINER_SPAWN_SETTLE=0`: at once): a bike needs its first frames alone to get its handling right, else it lifts its front wheel too easily. From one vehicle into the next, aircraft and boats wait as well, else the new engine's sound does not follow the gas.

Spawning a vehicle with the driver switch on while already driving another one moves the player into the new vehicle (`SA_TRAINER_DRIVE_SWAP=0` keeps the old behaviour: the player stays in the old one).

Known limits: the panel needs the PC key layout (with `SA_KEYMAP=legacy` the arrows still reach the pad); teleport places marked "approx." are not checked in-game; the 20 places under Teleport > Interiors were checked by sight; ped names come from the disc's `PEDS.IDE`.

Remote testing without a window: `tools/gamectl.py trainer ...` (status, god, health, armour, money, wanted, neverwanted, player, infarmour, regen, unstick, eject, stop, boost, marker, nearveh [pass], time, weather, tp, weapon, cheat, veh, ped, noclip, place NAME|#INDEX|list, tp X Y Z [INTERIOR], area, drivein 1, pick LIST QUERY, items LIST [CHIP] (names of a category), pad up|down|left|right|south|east|north|l1|r1|none (injected pad buttons for the panel), modreload NAME|ID: see docs/MODS.md). `SA_TRAINER_DEBUG=1` adds peek/poke.

## World tools: saved places, interiors, clear area, locks, People, ammo set

These pages and rows are added to the Field Kit panel; `SA_TRAINER_WORLD=0` removes all of them (and the locks below are then not applied).

**Teleport > School places.** Driving School has an interior destination and Flying School has a destination near the
Verdant Meadows hangar. Driving, Bike and Boat map-marker entries appear when the game has added their markers.
Map-marker and hangar destinations are approximate. Teleporting does not start a lesson or unlock a school.

**The Teleport page** reads top to bottom: *You are at* (x, y, height; "(inside)" in an interior), *Save this position*, your saved places (the newest six, Enter goes there; the value column says "saved"), *Edit saved places* (all of them), the places you picked lately (up to three, "recent"), *Teleport to the map marker*, the regions (Los Santos, San Fierro, Las Venturas, Countryside / desert, Airports, Safehouses, Interiors, Two-player markers, each with its place count), *All places* (A to Z), *Mod places* (when mods are on), and last *Mark this spot* / *Return to the marked spot*. Every row has a one-line help. Keyboard, pad and touch use the same rows: Enter / Cross / a tap on the Go button runs a place. The menu has no text entry, so there is no search box: the regions and *All places* (sorted by name, drag or wheel to scroll) take its place. Earlier names: *Saved places* is now *Edit saved places* (the saved places themselves are on the page), *Remember this position* is *Mark this spot*, *Go back to the remembered position* is *Return to the marked spot*; the region list used to come first, in the order the places were written (Airports sat between Los Santos and San Fierro).

**Teleport > Edit saved places.** "Save this position" stores where you are (the vehicle's position when driving), the heading and the interior. There is no hard limit. Entries are named automatically ("#3 near Grove Street (home)", "#1 interior 9"); open one for Go there, Replace with this position and Delete. They live in `saved_places.ini` next to `sa.ini` (`SA_TRAINER_PLACES=path` uses another file): plain text, one `[place]` block per entry with `name=`, `pos=x y z`, `heading=` (degrees) and `interior=`; rename an entry by editing its `name=` line. Going to a place selects its interior first, like every trainer teleport, and turns you to the saved heading when on foot.

**Teleport > Mod places** (for testing mods: where did this mod put things?). The page has one row per mod, named by the mod's display name (`name=` in `mod.ini`, else its folder name; the value column counts its areas and spawns), in a fixed order: display name without regard to case, then folder name. Enter opens the mod's group (Back returns to the list): its map areas, then what its scripts spawned, sorted by script, kind, model and position, so the same mods always list the same way (a mod that only has scripts gets a group too; spawns count for the mod whose folder the script is in, `lua/<mod>` for Lua). The group works like every other page (arrows, pad, mouse and touch drag-scroll). Each entry has *Teleport here* and *Set map waypoint*. `SA_MODPLACES_GROUPS=0` brings back the old single list (every mod's header and areas, then every spawn, newest first). Inside a group:
- *Map mods*: for every enabled mod with text IPL files, the areas its `inst` lines place things in. The rule is fixed, so the same mods give the same list: placements sorted by x, y, z; one within 150 m of an area's first placement joins that area; the 12 busiest areas per mod are listed (the rest are counted as "smaller spots"). Each area shows the nearest named city or county of a coarse built-in table (or its coordinates), the number of placements and how wide it is. The spot is a real placement near the area's centre, 3 m up; the safe teleport then settles on the ground. The mod's header row counts how many lines were left out (a model name the game has no slot for), how many are indoors (not listed) and how many binary IPL files were skipped (they carry PC model ids, no names).
- *Spawned by scripts (seen this session)*: what CLEO scripts (`CREATE_CHAR`, `CREATE_CAR`, `CREATE_OBJECT`) and Lua mod scripts (`world.spawnPed` / `spawnVehicle` / `spawnObject`) created, newest first, 200 at most, with the script's name, the model and the position; the same script making the same model within 8 m counts once ("x3"). Not seen: things the game's own main script creates, and creation commands without a position (CLEO's *inside car*, *as passenger*, random-char variants). A position of z -100 (find the ground) is teleported to at z 20.

*Set map waypoint* puts a waypoint blip (radar sprite 41, `ADD_SPRITE_BLIP_FOR_COORD`) on the pause menu map and radar; the Teleport page's map marker row finds it too. A marker you set with Circle on the map is separate (setting a new one here removes only this page's earlier one). Control commands: `modplaces list`, `groups` (the page's order: groups, their areas and spawns, without times, to compare two boots), `goto N`, `mark N`, `spawns`, `gospawn N`, `markspawn N` (numbers as listed, from 1). `SA_MODPLACES=0` removes the page. Check: `python3 tools/modplaces_live.py` and `python3 tools/modplaces_groups_live.py` (hidden runs, synthetic mods; the second starts the game twice and compares the order).

**Teleport > Interiors.** 20 interiors, each checked in a run (the interior loads, the player stands inside): Ammu-Nation, 24/7, Burger Shot, Well Stacked Pizza, Cluckin' Bell, Zero's RC Shop, the three gyms (Ganton, Cobra in San Fierro, Below the Belt in Las Venturas), Pig Pen, the brothel, Caligula's and Four Dragons casinos, CJ's house on Grove Street, Madd Dogg's mansion, Binco, the Idlewood barber, Alhambra, the Los Santos police station and the 8-Track stadium.

**World / Time > Clear the area.** One row per radius (5, 10, 25, 50, 100, 250 m); the value column counts the peds and cars in that radius right now. Enter runs the game's own CLEAR_AREA around you: pedestrians (not you), vehicles (not the one you sit in), temporary objects, fires and projectiles go; the toast says how many of each. Mission characters and vehicles are kept by the game.

**World / Time > Freeze the clock** holds the hour and minute (as before); the frozen time is now kept in `sa.ini` (`trainer.lock_time`, minutes after midnight, -1 = running) and applied again at the next start. "Let the clock run again" clears it.

**Weather > Lock the weather.** While on, the weather chosen in "Lock to" (Left / Right) is held: when a script, a mission or a loaded save changes the weather, it is forced back within a few frames. Picking a weather from the list while locked moves the lock to it; "Normal weather cycle" ends the lock. Kept in `sa.ini` (`trainer.lock_weather`, -1 = off).

**People (nearest / aimed).** Acts on one pedestrian: Target "Nearest" (the closest living ped within 60 m) or "Aimed at" (the ped you hold a lock-on on; the panel does not block aiming). The second row shows who it is, how far and its health. Actions: Heal (100), Kill, Remove, Give weapon (Left / Right picks 9mm, Desert Eagle, shotgun, Micro SMG, MP5, AK-47, M4, sniper rifle, rocket launcher, bat or knife; 500 rounds, held at once), Make friendly (clears its tasks, likes you), Make angry (hates you and attacks you on foot), Follow me (joins your group), Freeze in place, Unfreeze. The target is looked up again when the action runs, so a ped that walked away is replaced by the nearest one at that moment.

**Weapons > Ammo set (your weapons).** Sets the ammo of every weapon you carry that takes ammo (guns, thrown weapons, satchels, spray can, extinguisher, camera) to 100, 500, 1000 or 9999; "Only the weapon in hand" limits it to the held one. The last row shows the weapon in hand and its ammo. The weapon list's own "Ammo" number (for new weapons) is unchanged.

**Misc / Debug > Disable screen fading.** Gradual fades to and from black (mission starts, deaths, interiors, scripted cuts with a fade time) are not drawn: the game still runs its fade (scripts that wait for it go on as usual), only the black overlay stays transparent. An instant cut to black (a fade with time 0) is not covered. Kept in `sa.ini` (`trainer.no_fade`), off by default.

Not included: saved vehicles and a cutscene viewer.

Remote testing: `trainer places` (list), `trainer saveplace [NAME]`, `trainer goplace N`, `trainer delplace N` (N as listed, from 1), `trainer clear RADIUS`, `trainer near RADIUS` (counts only), `trainer lockweather ID|-1`, `trainer weatherstate`, `trainer people [aim] info|heal|kill|remove|weapon [N]|friendly|angry|follow|freeze|unfreeze`, `trainer ammoset N [hand]`, `trainer ammo` (the weapon slots), `trainer nofade 0|1`.

## Experimental (last entry on the main page)

Home of risky tools. Entering it shows a warning first (these features can change or break your save; a backup is made automatically); Enter confirms, Backspace leaves. The confirmation is remembered until the game closes, not across restarts. The first entry is **Missions (replay mode)**; `SA_TRAINER_EXPERIMENTAL=0` removes the page.

### Missions (replay mode)

Lists the story missions by the game's own titles (Los Santos, Badlands, San Fierro, Desert, Las Venturas, Back to Los Santos, plus a few side jobs marked untested); Enter starts one. Zero’s RC Shop missions, including Supply Lines..., are in **San Fierro**.
How the game does it: the main script (`MAIN.SCM`, loaded from the disc) sets its ONMISSION variable and runs command 0417 `LOAD_AND_LAUNCH_MISSION_INTERNAL <index>`; the mission is a thread read from the same file, and it passes or fails by writing the main script's global variables (story flow, counters, unlocks). The page does the same call, and protects the save around it:

| Step | What it does |
|---|---|
| Refuse | no start while ONMISSION is set, a mission thread exists, or a trainer mission is active |
| Backup | the memory card folder is copied to `<data>/backups/trainer-missions/<date>-<time>-<hash8>/` (toast shows the name). If the card is byte-identical (SHA-256) to an existing backup, that one is reused ("Backup unchanged, reused ..."): ten starts from one save make one backup. At most the newest 5 distinct backups (and 512 MB in total) are kept, oldest deleted first |
| Snapshot | the main script's global variable block (story flow, mission counters, unlocks, triggers), the player's money, health, armour, wanted level, weapons, position and interior |
| Save block | while a trainer mission runs or its state is being put back, the memory card refuses writes (open for writing, mkdir, delete, rename): saving from the pause menu or a safehouse fails with the game's own error and a toast explains why. Reading (loading) is not affected |
| Restore | when the mission thread ends (passed, failed, died) or on **Abort mission & restore**: the global variables go back, so progression, counters and triggers are as before; money, health, armour, weapons and the position come back too. "Keep rewards" keeps money and weapons; "Return to my position after" can be switched off. Abort takes a running cutscene down and sends the mission to its own cleanup, as after a death (remote control, counters on the screen, the entities it created), then the thread ends |
| Start place | the player is taken to the mission's own marker first (out of the vehicle, the map and its ground loaded; indoors for the few markers that are inside), then the mission starts there. The place is read from the mission's trigger in the loaded script, for every story mission. "High Stakes, Low-rider" also needs the player in a lowrider: you get a Blade. "Return to my position after" brings you back to where you were. A mission without a known marker (Courier) starts where you stand. A city the story has not opened yet gives no wanted level while the mission runs. `SA_TRAINER_QUEST_PLACE=0`: every mission does |
| Hint | each mission's own trigger in the main script (`IF $flow == N` before 0417) is read from the loaded script; when your save's flag differs, the row says "flag differs" and the first Enter only warns, the second starts it anyway |

**Replay vs advance.** Only replay mode exists. "Advance story (marks as passed)" is not offered: keeping what a mission wrote, for a mission that is out of order in your save, leaves story flags no real playthrough can reach (triggers that never fire, cutscenes that never play); there is no safe way to do that on the user's only save. Copy the save first if you want to experiment by hand.

**Limits.** The restore is the script variable block plus the player's numbers. Not restored: things outside the script variables (respect and other stats, gang territory, car generators, garages, blips and objects the main thread made while the mission ran, the weather and clock, clothes, vehicles the player owned and left elsewhere, radio / audio state). A mission that was started with the player far from its place usually moves him itself; the position goes back afterwards. Aborting during a cutscene is not covered. Missions that need setup the main script does before 0417 (races, vehicle side jobs with parameters) are not listed; "Side jobs" is untested. Stale handles stored in globals (an entity the mission removed) are the game's own risk. Do not save with the page open on a mission; it is blocked anyway.

Remote testing: `trainer quest list|start N|abort|keep 0/1|status|hash|var OFS|prereq N|backup`.

## Tuning garage

The **Tuning garage** entry (on the main page, and on the Vehicle page together with **Vehicle tools**) turns the car the player sits in into a mod shop: the car stops and is held in place, the HUD is hidden (switch on the garage page), and the camera leaves the follow view for an orbit camera around the car. Going back out of the garage page (Backspace / Circle-B), closing the panel (F5) or leaving the car ends it: the car is released, the HUD comes back and the follow camera starts behind the car again. On foot the page only says to get in a car; the session starts as soon as the player sits in one.

The page lists only what the car accepts, from the game's own lists (the parts each model takes in the original mod shops): Wheels (17 rims, any car), Spoiler, Hood, Vents, Roof, Sideskirts, Front / Rear bumper, Exhaust, Lights, Front / Rear bullbar, Misc, then Paint, Paintjob (cars that have them, 1-3), Nitro (2x, 5x, 10x), Hydraulics and Stereo. Each submenu shows the fitted part; Enter fits the highlighted part (the one already in the same slot is replaced, left and right parts go on together), Enter on a fitted part or on "None (stock)" takes it off. "Remove all parts" clears the car. Paint: four colour rows (body, trim, 3 and 4 for the cars that use them); Left / Right step through the game's 127 car colours and show the change at once, the grid under the panel shows the palette with each colour slot marked. The changes stay on the car after the garage is left (they are stored in the car like the mod shops' work); saving the game with them is not covered.

**Categories** (default, General > Advanced > *Tuning categories*, `SA_TUNE_CHIPS=0` = the one list above): chips under the page's header show one group at a time: **Body** (the body slots), **Wheels** (the rims themselves, one tap fits one), **Paint** (Paint, Paintjob), **Performance** (Nitro, Hydraulics), **Extras** (Stereo, Remove all parts, Vehicle tools, Hide the HUD, Reset the view). Only the groups the car has are shown; a group with one slot lists its parts in place. Tap a chip, or Left / Right, Tab / Shift+Tab, L1 / R1; the last one is remembered (`trainer.ini` `[tuning]`). docs/UX_MENUS.md "Tuning categories".

Camera: it turns to the part being chosen, smoothly: the front for bumpers, hood, vents, lights and bullbars, the rear for spoilers, exhausts and rear bumpers, the side for sideskirts, low at a front wheel for wheels and hydraulics, above for roofs, a three-quarter view for paint. On top of that:

| Input | Does |
|---|---|
| Mouse | turn round the car / up and down |
| A / D, W / S | turn round the car, up / down |
| Q / E | zoom out / in |
| Left / Right on a part row (a slot's page) | turn round the car in steps (on the garage page with chips they change the chip) |
| Right stick, L2 / R2 on a pad | turn, zoom out / in |
| "Reset the view" | back to the part's own view |

The panel keys stay as everywhere else (Up / Down, Enter, Backspace, D-pad, Cross / A, Circle / B). The game gets no input while the garage is open; Escape still opens the pause menu.

**Vehicle tools** (works in any vehicle, also outside the garage): Repair (the game's own repair, health 1000), Set upright (puts a car on its wheels, facing the same way), Nitro charges (1-10, Enter gives the car that much nitro), Lights (automatic / off / on), Doors locked.

Not done: custom number plate text, paintjobs or parts that the disc does not have, bikes (no parts in the game's lists, Paint and the tools work). Other cars standing close to the tuned one can block the orbit camera's view (there is no empty garage bay).

Remote testing: `tools/gamectl.py tuning on|off|status|parts [MODEL]|part ID|remove ID|removeall|colour SLOT INDEX|paintjob N|focus ZONE|orbit DYAW DPITCH DZOOM|reset|repair|flip|nitro N|lights 0-2|lock 0/1|hud 0/1`. `SA_TUNING=0` turns the garage off.

# Script commands (`native`)

`python tools/gamectl.py native [!]OPCODE ARG...` runs one SCM script command on the game thread, as if a script had executed it. The opcode is hex (`!` = the NOT form), operands are ints, floats (`1.5f`), text labels (`CHEAT1`) or `$` for an output; `native list` shows the commands with a name table (operand kinds, handle checks). Examples: `native 00BC CHEAT1 3000 1` (text on screen), `native 0247 411` then `native 038B` then `native 00A5 411 2256f -1255f 25f` (request, load and create a car; the answer is its handle), `native 00BF` (clock). Commands that yield or jump (WAIT, GOSUB, mission start) are refused; ids above 0A49 do not exist on this build. Commands outside the table are passed through as given and the answer carries a warning when the game read a different number of operands. `SA_SCRIPT=0` turns it off.

# Starting the game for testing

`tools/play_sa.sh` runs the LTO build windowed (the native drawing paths are always on). `--build` rebuilds first, `--quick` uses the quick build.

## Help line and help panel

Every row of the trainer has a help line under the list (what Enter or Left / Right does there) and, with Settings >
General > Interface > Help panel on (`ui.help_panel`, off by default since 2026-11-29: one place for the help), the ABOUT panel / a card beside the panel (below it on a narrow window) that names the row
in full and says it in more words. Texts: `src/game/sa_trainer_help_table.inc` (by label), a sentence from the row's kind
otherwise. `python3 tools/ui_audit.py` walks every page at several window and Menu sizes and fails on a row without help
or a text that had to be cut.

## Typed cheat codes

Type a cheat word of the PC game while you play, on foot or in a vehicle: HESOYAM gives health, armour and money. Each word runs the PS2 game's
own cheat with the same effect, as its button code would: the game shows its message, most cheats switch off when you type them again, and the
save is marked as after a button code. Letters count as they are printed on your keyboard's keys. Keys keep their usual jobs while you type (W walks).

- **Switch:** F2 > General > Interface > Typed cheat codes (`game.typed_cheats`, `SA_TYPED_CHEATS=0`), on by default. No word can come from walking,
  driving, aiming and changing weapons alone.
- **M opens the map** by default. As the third or a later letter of a word it does not. The words with an M before that
  (MROEMZH, MGHXYRM, MANFROMATLANTIS, MUNASEF, BMTPWHR, AMOMHRER, MONSTERMASH) open the map: close it with M and type
  on, or give the map another key.
- Nothing is read while a menu, a text box, F2, F5 or the pause menu is open. In a cutscene the game takes no cheats.
- **Multiplayer:** the host's rule for the trainer counts for these too. **Achievements** stop until the next start, as with every cheat.
- CLEO scripts that wait for a typed word (`0ADC`) hear the same letters; before, a word with an M in it never reached them.
- A phone or tablet needs a keyboard connected.
- Two cheats of the PS2 game have no word: cars that drive on water, and the police boat. They are in F5 > World.
- Tests: `cheatword` tells the letters and the last cheat, `cheatword run N` runs cheat N; `python3 tools/typed_cheats_check.py`.

| Words | Effect |
|---|---|
| LXGIWYL, THUGSARMOURY | weapon set 1 |
| KJKSZPJ, PROFESSIONALSKIT | weapon set 2 |
| UZUMYMW, NUTTERSTOYS | weapon set 3 |
| HESOYAM, INEEDSOMEHELP | health, armour, $250,000 |
| OSRBLHH, TURNUPTHEHEAT | two wanted stars more |
| ASNAEB, TURNDOWNTHEHEAT | no wanted stars |
| AFZLLQLL, PLEASANTLYWARM | sunny |
| ICIKPYH, TOODAMNHOT | very sunny |
| ALNSFMZO, DULLDULLDAY | overcast |
| AUIFRVQS, STAYINANDWATCHTV | rain |
| CFVFGMJ, CANTSEEWHEREIMGOING | fog |
| YSOHNUL, TIMEJUSTFLIESBY | the clock runs faster |
| PPGWJHT, SPEEDITUP | faster game |
| LIYOAAY, SLOWITDOWN | slower game |
| AJLOJYQY, ROUGHNEIGHBOURHOOD | people fight each other |
| BAGOWPG, STOPPICKINGONME | everybody is after CJ |
| FOOOXFT, SURROUNDEDBYNUTTERS | everybody is armed |
| AIWPRTON, TIMETOKICKASS | Rhino |
| CQZIJMB, OLDSPEEDDEMON | Bloodring Banger |
| JQNTDMH | Rancher |
| PDNEJOH, NOTFORPUBLICROADS, VROCKPOKEY | Hotring Racer A |
| VPJTQWV, JUSTTRYANDSTOPME | Hotring Racer B |
| AQTBCODX, WHERESTHEFUNERAL | Romero |
| KRIJEBR, CELEBRITYSTATUS | Stretch |
| UBHYZHQ, TRUEGRIME | Trashmaster |
| RZHSUEW, 18HOLES | Caddy |
| CPKTNWT, ALLCARSGOBOOM | all cars blow up |
| XICWMD, WHEELSONLYPLEASE | only the wheels are drawn |
| PGGOMOY, STICKLIKEGLUE | perfect handling |
| SZCMAWO, GOODBYECRUELWORLD | CJ dies |
| ZEIIVG, DONTTRYANDSTOPME | all traffic lights green |
| YLTEICZ, ALLDRIVERSARECRIMINALS | aggressive drivers |
| LLQPFBN, PINKISTHENEWCOOL | pink traffic |
| IOWDLAC, SOLONGASITSBLACK | black traffic |
| AFSNMSMW, FLYINGFISH | boats fly |
| BTCDBCB, WHOATEALLTHEPIES | fat |
| JYSDSOD, BUFFMEUP | muscles |
| KVGYZQK, LEANANDMEAN | skinny |
| ASBHGRB, BLUESUEDESHOES | Elvis everywhere |
| BGLUAWML, ATTACKOFTHEVILLAGEPEOPLE | the peds are armed and after CJ |
| CIKGCGX, LIFESABEACH | beach party |
| MROEMZH, ONLYHOMIESALLOWED | gangs only |
| BIFBUZZ, BETTERSTAYINDOORS | gangs rule the streets |
| AFPHULTL, NINJATOWN | ninja theme |
| BEKKNQV, LOVECONQUERSALL | love theme |
| BGKGTJH, EVERYONEISPOOR | cheap cars |
| GUSNHDE, EVERYONEISRICH | expensive cars |
| RIPAZHA, CHITTYCHITTYBANGBANG | cars fly |
| JHJOECW, CJPHONEHOME | huge bunny hops |
| JUMPJET | Hydra |
| KGGGDKP, IWANTTOHOVER | Vortex |
| JCNRUAD, TOUCHMYCARYOUDIE | cars that you hit float away |
| COXEFGU, SPEEDFREAK | all cars have nitro |
| BSXSGGC, BUBBLECARS | cars float like bubbles |
| XJVSNAJ, NIGHTPROWLER | always midnight |
| OFVIAC, DONTBRINGONTHENIGHT | always an orange evening |
| MGHXYRM, SCOTTISHSUMMER | thunderstorm |
| CWJXUOC, SANDINMYEARS | sandstorm |
| LFGMHAL, KANGAROO | mega jump |
| BAGUVIX, NOONECANHURTME | endless health (bullets, falls) |
| CVWKXAM, MANFROMATLANTIS | endless breath |
| AIYPWZQP, LETSGOBASEJUMPING | parachute |
| YECGAA, ROCKETMAN | jetpack |
| AEZAKMI, IDOASIPLEASE | never wanted |
| LJSPQK, BRINGITON | six stars |
| IAVENJQ, STINGLIKEABEE | mega punch |
| AEDUWNV, IAMNEVERHUNGRY | never hungry |
| IOJUFZN, STATEOFEMERGENCY | riot |
| PRIEBJ, CRAZYTOWN | funhouse theme |
| MUNASEF, TAKEACHILLPILL | adrenaline |
| WANRLTW, FULLCLIP | endless ammo, no reload |
| OUIQDMW, IWANNADRIVEBY | full aiming while driving |
| THGLOJ, GHOSTTOWN | less traffic |
| FVTMNBZ, HICKSVILLE | country traffic |
| SJMAHPE, WANNABEINMYGANG | recruit anyone (pistol) |
| BMTPWHR, NOONECANSTOPUS | recruit anyone (AK-47) |
| ZSOXFSQ, ROCKETMAYHEM | recruit anyone (rockets) |
| OGXSDAG, WORSHIPME | full respect |
| EHIBXQS, HELLOLADIES | full sex appeal |
| VKYPQCF, ICANGOALLNIGHT | taxis hop and have nitro |
| NCSGDAG, PROFESSIONALKILLER | hitman in all weapons |
| VQIMAHA, NATURALTALENT | full driving skills |
| OHDUDE | Hunter |
| AKJJYGLC, FOURWHEELFUN | Quad |
| AMOMHRER, HITTHEROADJACK | Tanker |
| EEGCYXT, ITSALLBULL | Dozer |
| URKQSRK, FLYINGTOSTUNT | Stunt Plane |
| AGBDLCID, MONSTERMASH | Monster |
