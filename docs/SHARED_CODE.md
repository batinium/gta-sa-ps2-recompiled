# Shared code: one copy for every game

This repository builds San Andreas, Bully and GTA Stories (Liberty City Stories and Vice City Stories) from one code base. They share the recompiler, the runtime, the
renderer, the menus, the settings, the recorder and the launcher. The rule that keeps it that way:

**Code that does not depend on one game is written once, lives in a shared folder, and every game uses it.** A fix or a new
feature there reaches every game the same day. No game keeps its own copy of something another one has.

So before you write something for one game, look whether another game has it. If it does, use that code. If that code
sits in another game's folder, move its neutral part to a shared folder first, then call it from every game.

## Where things go

| Folder | Holds | Rule |
|---|---|---|
| `src/ui/`, `src/settings/`, `src/render/`, `src/rhi/`, `src/platform/`, `src/util/`, `src/debug/`, `src/disc/`, `src/net/`, `src/sound/` | menus, settings registry, renderer, window and input, helpers, reports | shared: no game's addresses, no game's files, no "which game is this" test |
| `src/core/` | what used to be San Andreas' own but serves every game: guest memory and hooks, RenderWare files and pacing, recording and captures, input and prompts, display and upscaling settings, timing, models of another version of the game drawn in place of the console's (`src/core/models/`: Gamebryo `.nif` meshes, found by the geometry the VU1 gets); and modules a game takes when it has the feature (the launcher uses them for its pages): the mod manager's files (`src/core/mods/`), RetroAchievements (`src/core/achievements/`) and multiplayer (`src/core/net/`: hosting, joining, codes and the Multiplayer page over `src/net/`; a game defines `core::host::net` and `ui::host::mppage` and adds `SA_CORE_NET_SOURCES`: San Andreas, Bully and GTA Stories do), which `src/core/core.cmake` leaves out of `RECOMP_CORE_SOURCES` (a game takes them in with `recomp_core_achievements()` and its own list of mod files: San Andreas and Bully do) | shared, like the folders above. Names without `sa_`; namespaces `core::...` |
| `launcher/` | the launcher of every game | shared; a game's descriptor (`launcher/core/game_sa.h`, `launcher.h`, `game.h`) names it and lists its titles, one or several; what only one game has plugs in through `launcher/model/game_part.h` from its own folder; no launcher file includes one of `src/game/` (a page only one game has is switched by `launcher/model/caps.h`) |
| `tools/` | build, checks, hidden runs | shared; a tool that knows one game takes the game as an argument |
| `src/ios/` | the iPhone / iPad app: its bundle, start-up, launcher, game pack (`docs/IOS.md`) | shared; what a game adds is `src/ios/ios_game.h`, its `ios.cmake` and its `ios_pack.json`. San Andreas' own there: `ios.cmake`, `ios_game_sa.mm`, `pack_abi_sa.h` |
| `src/android/`, `android/app/` | the Android app of San Andreas and Bully: start-up, game pack, the launcher's Java side (`docs/ANDROID.md`, "One app project, three games"). `android/shared/` is also in Stories' app | shared; what a game adds is `src/android/android_game.h`, its `android.cmake` and `phone` in `tools/games/<game>.json`. San Andreas' own there: `android_game_sa.cpp`, `pack_entry.cpp`, `pack_overlays_sa.cpp`, `https_android.*`, and the Java classes behind `BuildConfig.HAS_MODS` and `HAS_ACHIEVEMENTS` |
| `src/game/`, `src/main.cpp` | San Andreas: its addresses, hooks, trainer, mods, HUD | San Andreas' own (one day `games/sa/`) |
| `games/<name>/` | one game: its addresses, hooks, function map, its host file, its settings and touch layout, its build (`game.cmake`) | that game's own; it may use every shared folder, never another game's folder |

`src/core/` (without those two modules), `src/ui/`, `src/settings/`, `src/util/`, `src/debug/` and `src/disc/` are built once per game
as the object library `recomp_core` (`src/core/core.cmake`: `RECOMP_CORE_SOURCES`; the runtime makes it from `PS2X_RUNNER_CORE_SOURCES`
with the runner's flags and links it into the game, on the desktop, Android's libmain.so and the iOS app alike). Every file there
links into every game: a new file in those folders is in every game at once, so it may only ask its game through a host function.
San Andreas takes these files out of its `src/*.cpp` list; a game's `game.cmake` lists only its own files.

What belongs to a game: addresses and struct offsets, hooks of its functions, its scripts and mission logic, its trainer
pages, what its pad buttons mean in each situation, its texts and data files. Everything around that is shared: how a key
setting is stored and shown, how a video is written, how a frame is timed, how a texture file is read, how the menus look.

The shared keyboard defaults in `src/core/input/modern_keys.h` define physical keys for movement, common actions,
camera directions and vehicle lean. Each game maps them to its own actions and contexts. Saved bindings and fixed legacy layouts
remain game-owned.

## How a game plugs in

Shared code never asks which game it runs in. The game hands in what differs, in one of three ways:

1. **A host interface.** A header in a shared folder declares a few functions; each game defines them once, in a host file
   of its own. The menus work this way today: `src/ui/menu_host.h` declares `ui::host::say`, `drawOthers`, `sessionRows` ...,
   San Andreas defines them in `src/game/sa_menu_host.cpp`, Bully in `menu_host.cpp` (`returnToTab`: the F5 menu a page goes back to). The code in `src/core/`
   asks through `src/core/host.h` (`core::host::keyboardInUse`, `sayFor`, `promptKeyName`, `problemState`, `upscaleJitters`, ...): San Andreas defines it in
   `src/game/sa_core_host.cpp`, Bully in `menu_host.cpp`. A game that forgets one does not link, which is what
   we want. Use this for questions the shared code asks while running ("what is the player doing", "what goes into a
   problem report about the game"). A new `core::host` function is defined in every game in the same change.
   `core::host::game()` returns what the game is (`src/core/game_info.h`: data folder and its variable, file prefix, control port, settings file); the constants are `gtasa::kGameInfo` (`src/util/sa_game_info.h`) and `bully::kGameInfo` (`game.h`), and the launcher's descriptors read the same ones.
2. **Values handed to install().** Addresses and other numbers go in as arguments: the shared RenderWare pacing gets the
   addresses of its functions from the game that installs it, in a small struct; the write watch (`debug/watch.h`) gets the
   game's code range, the crash handler (`debug/crash.h`) the game's report hooks. The shared code holds no address.
   The start of every game's `main` is `src/core/boot/start.h`: the program's folder, finding the disc image (first argument,
   a variable, `iso=` in an ini, the first image in given folders), the disc image with a layer of replaced files over it
   (`MappedDisc`, `DiscLayer`), copying out and checking the executable (`stageElf`, with the game's name, file name and
   sha1 in a `Disc`), the window's last place and `--dump-settings-json`. Moving the runtime's own heap and RPC pools out of
   the game's heap, and the game's EndOfHeap ceiling, is `src/core/guest/heap.h`: each game hands in its addresses and its
   memory top in a `Layout` (San Andreas, Bully, both Stories games). The data folder stays each game's own.
   A host-side allocator over guest memory, for a game that takes over one of its allocators (Bully's Lua for script mods), is
   `src/core/guest/arena.h`: the game hands it a function that gets more guest memory.
   The limit adjuster's neutral part (Game memory and the pool level, with rows in F2 where the game offers a choice, the pools counted, full-pool and heap-low reports, the
   `limits` command) is `src/core/limits/limits.h`: the game hands in its pools, its heap's place and free-list shape and its words in
   a `core::limits::Game`, and keeps the hooks that make its heaps and pools bigger (San Andreas, Bully).
   The in-game Mods tab is `src/core/mods/menu/mods_menu.h`: the game hands in a `core::modsmenu::Host`. Bully gives it the package manager
   (`mods_folder.h`); GTA Stories has a loader of its own and gives its list and its switch (`own`, `switchOwn`), no manager.
   The menus' languages are built in with `recomp_core_languages(<list of sources> [<folder>])` (`src/core/core.cmake`); the folder is the
   game's own, for texts no other game has (`games/stories/lang`).
3. **The settings registry.** Each game adds its settings with `settings::add` (`src/settings/settings.h`); shared features
   register their own rows. The menu, the file, the environment switches and the profiles then work the same in every game.

The game's names, its disc, its data folder and the start of its file names come from its descriptor (`game.h`
for Bully; the launcher's descriptors use them).

Do not use `#ifdef` per game, `if (game == ...)`, or a game's environment prefix (`BULLY_...`) inside a shared folder.

## The second screen in a game

What it is for the player: docs/ANDROID.md "A second screen". The page, its settings, its test display and its film are shared
(`src/ui/second_screen_page.h`: every field is explained there). A game fills in one `ui::secondpage::Game`. To copy from:
`stories_second.cpp`. The Android app needs nothing: its Java part is the same for every game.

1. **Describe.** `setGameParts(game)`, then `registerSettings()`, before the settings are loaded. `parts`: one for each part of the HUD your
   classifier can tell, 16 at most; group 0 is the large one (the radar), the parts of another group keep their arrangement, and
   16 groups are allowed, so parts that stand far apart each get their own. `box` is in the 640 x 448 picture; `now()` can change it each
   frame (a HUD that moves) and give the pixel aspect. **A part that comes and goes** (an item that fades in and out): `shown = false` while
   the game does not draw it, with the same box as when it does. Its room is kept by the player's switch, so nothing else moves or
   changes size. No room at all is kept for a part whose box is empty (`{}`): for one that cannot come in this game mode. The box of the
   radar may hold more than the map. `hudUp()`: false while the HUD is a page, a film, a class; then nothing is taken. `buttons`: a menu by
   its overlay id, or `run()`. `overlays`: every menu drawn there. Keys only your game has get their row through `setGameRows`
   (Display > Second screen HUD); the known ones are in `src/settings/settings_layout.cpp`.
2. **Call.** `install()` once at start. `frame()` on the main thread each host frame, before the HUD is placed and before the menus.
   Put `platform::second::Scope there(ui::secondpage::menusThere());` round the drawing of each menu in `overlays`, and return
   `menusThere()` from `ui::host::onSecondScreen()`. Notices and questions stay on the main screen, outside the Scope.
3. **Take the parts.** In the HUD classifier, in a frame with 3D: `if (ui::secondpage::sendPart(part)) return GSHwAnchorStretch;` before
   anything that moves or squeezes. The renderer then keeps the primitive out of the picture and draws it there from its raw PS2
   position. `taken(parts)` tells when it changes: keep the classifier on while it is not 0, also when nothing else needs it.
4. **Free the place.** Whoever asks "is this spot taken" (a frame rate counter, notices, touch buttons) skips a part while
   `ui::secondpage::partThere(part)` is true.
5. **What you draw over a part yourself** goes in `drawOver(part, view)`: `view.x()` and `view.y()` turn a place in the 640 x 448 picture
   into one on the second screen. Do not draw it on the main one while `partThere(part)`.
6. **Test**, hidden: `SA_SECOND_SCREEN=1240x1080@300`, or `screen2 plug 1240x1080@300` in a running game; `screen2 state | buttons |
   parts | touch | shot FILE | record FILE.mp4 | unplug`. Add the game to `tools/screen2_check.py` (its `every_game()`) and its boxes
   to `tools/tests/screen2_layout_test.cpp`. Try 1240x1080, a 16:9 and a tall size, and look at both pictures.

**What is kept of each primitive.** All of its own state: texture and its clamping, colour, blending, alpha test, scissor (moved and scaled with
the part) and Z test, in the order the game drew them. What it finds in the target is not the game's:

- Depth is a buffer of the second screen's own, cleared to the far end before the HUD each time. A round radar cut with Z works (all our
  GTA radars are) when the primitives that write the mask are handed over with the same part, also the invisible ones: a corner left
  behind in the main picture leaves the radar square there. So take by place and order, not by texture.
- The target's alpha is not kept, neither here nor in the main picture's HUD layer: blending by it (C = Ad) counts as fully covered and the GS's
  destination alpha test does not exist in this renderer. A game that cuts with it must draw that part over itself (`drawOver`), or
  send its shape as a texture's alpha.
- A texture that is a render target is read as it is when the second screen is drawn, at the end of the frame.

The frame rate line (`ui/stats_bar.h`) can be there too; a game does nothing for it.

The parts stand on a light panel, seen where they are translucent: do not draw a ground of your own.

Watch for: a part must be on exactly one screen, also in a menu, a film, the pause map and when the display goes while you play. A primitive
that belongs to two parts goes to neither. A box too small cuts nothing, it only lets the drawing reach over its neighbour; one too large makes
the part small there: give what the game draws, not the room it may take. Without a second
display it must cost one relaxed load a frame and show no row. The log must never say "the renderer still had the surface".

Bully (`second_screen.cpp`, `hud.cpp`) is the example of a HUD the game squeezes itself, whose radar may stand in any corner:
`now()` gives the box of this frame and the aspect. Sprites of the world (lamps, dust) lie in a part's box too: find out where in the
frame the HUD begins (`hudprobe on`, `hudprobe frame`) and leave out what comes before.

## Moving a file to core

When a game needs a file from another game's folder, or two games carry the same thing:

1. Split the file into the part that knows the game (addresses, hooks, the game's state) and the part that does not.
2. Put the neutral part into `src/core/<topic>/` without the `sa_` prefix and with a `core::` namespace. Keep its comment
   and its switches (a `SA_...` variable a player may already use keeps its name).
3. Turn what the neutral part asked of the game into a host function or an install() argument (above).
4. Change the first game to use it and keep its game part in its own folder. Then the second game. Remove the copy.
5. Build the games that use it and run the check each step names; they must behave as before.
6. Shrink the baseline (`python3 tools/check_shared_code.py --update`, by whoever merges) and say in the commit message
   which entries are gone.

One move per change: a reviewer must be able to see that nothing else changed.

## Before you commit

- [ ] I looked in every game for what I was about to write (`python3 tools/find_helper.py <words>` searches them all and says whose
      each place is).
- [ ] Nothing in my change copies code from another game; a fix in shared code is not made in only one game's copy.
- [ ] A new file more than one game can use is in a shared folder, not in a game folder.
- [ ] No shared file got an address, a game's include or a "which game" test.
- [ ] `sh tools/hooks/pre-merge-gates.sh` passes (the gate `shared_code` is part of it).
- [ ] If I changed shared code, the games that use it still build.

## Exceptions

Some things look alike and are not copies (two tables of different data, two games' different physics fixes with the same
name). The gate knows the ones that existed when it came in: `tools/shared_code_baseline.json`, every entry with its reason.
`python3 tools/check_shared_code.py --list` prints them; the ones marked "to migrate" are the work list, in the order of
the steps they name.

A new deliberate exception carries a marker on its line or one of the three lines above it:

```cpp
// shared-ok: Bully's dorm list is its own data; the table shape is all it has in common
```

The reason is a sentence. A marker without one fails the gate. The baseline only shrinks: a new entry needs
`--update --allow-growth --reason '<sentence>'`, run by the person who merges, after a look at the change.

## Parked paths

A game that joins the repository with its own copies of the shared code cannot move onto it in one change. GTA Stories
(Liberty City Stories and Vice City Stories) joined on 2026-12-21 that way: its code sits in `games/stories/`, as it
was in the Stories repository. It is **parked**: listed in
`tools/parked_paths.txt`, one folder per line, in brackets the gates that still leave it out, then the reason. All other
gates cover it: today Stories' folders are parked for `shared_code` only. Nothing in a parked folder is built into San Andreas or Bully.

Done so far: Stories builds on the shared runtime, recompiler, recompile tools and `src/platform`, `src/rhi`, `src/render`,
`src/util` (`game.cmake`, 2026-12-21); its `VCS_*` environment names reach the shared code as `SA_*`
(`env_alias.h`). On the desktop it also uses recomp_core: settings, F2 menu, trainer window, prompts,
captures, recorder, crash handler, debug and disc helpers, and the shared start (`src/core/boot/start.h`, 2026-12-22); its side of them is `stories_menus.cpp`,
`stories_trainer.cpp` and `stories_capture.cpp`. Its launcher is the shared one with a part of its own (`games/stories/launcher/`). On phones it uses the shared touch controls, the GPU driver
loader, the orientation setting and the iOS shell and game packs. The Android app is the shared one too (2026-12-21). Still its own: sound.

Stories is ported stage by stage, smallest risk first: each stage moves one part onto the shared code (or into `src/core/`),
makes the gates pass on it, and in the same change takes its paths off the list (or narrows a line to what is still left).
When the list is empty, Stories follows every rule on this page.

The list only shrinks. The gate `parked` (`python3 tools/parked.py`, commit set) fails on a line that is not in the list as
it was committed or names a gate more than before, unless its reason ends with `grow-ok: <why>`, and on a line that names a
folder no longer in the tree. `python3 tools/parked.py --list` prints the list.

## The gate

`python3 tools/check_shared_code.py` (gate `shared_code`, in the commit set of `sh tools/hooks/pre-merge-gates.sh`) fails on:

| Rule | What it means |
|---|---|
| `shared-clone` | code copied between `games/<name>/` and any other place (the clone rule of `tools/check_duplicates.py`) |
| `shared-name` | a helper in a game folder with the name of one outside it (one plain word such as `read` does not count) |
| `shared-body` | a function in a game folder with the same body as one outside it |
| `game-uses-sa` | a game folder includes, or its `game.cmake` builds, a file of `src/game/` |
| `shared-uses-game` | a shared file includes a file of `src/game/` or `games/` |
| `shared-game-check` | a shared file tests which game it is (`BULLY_...`, `== "bully"`) |
| `shared-address` | a game address on a guest-memory line of a shared file |
| `shared-reason`, `shared-ok-reason` | a baselined entry or a marker without a reason |

It takes about 3 seconds. Inside `src/` the older gate `tools/check_duplicates.py` still finds copies between San Andreas'
own files ([Search before you write](HELPERS.md)).

## Starting a private desktop port

From the repository root, inspect a local PS2 disc first.

```sh
python3 tools/new_game.py --id example --iso /path/to/disc.iso --inspect
python3 tools/new_game.py --id example --iso /path/to/disc.iso
```

Inspection reads SYSTEM.CNF and the boot executable. It reports the entry point, load regions, possible engines,
function counts and inline VIF uploads. For a stripped executable, supply reviewed hexadecimal ranges with
`--code START:END`, repeating for separate regions. Use `--data` for data and `--seeds` for pointer tables.
Supply the same ranges when creating the profile. Compare against a known local map with
`--reference ELF CSV` and captured VU1 memory with `--vu-dumps DIRECTORY` during inspection.
Treat matches as leads. Check each function, ABI and address on this revision before installing hooks.

Creation writes a private directory under `games/` and a descriptor under `tools/games/`. It refuses existing
names and occupied desktop profile ports. Review the ranges and upload list before running
`python3 tools/build.py --game example --recompile /path/to/disc.iso --opt lto`. For later native rebuilds
omit `--recompile` and its argument. Supply EXAMPLE_DATA_DIR and EXAMPLE_ISO at runtime.
The desktop driver shares disc validation, storage isolation, boot, keyboard bindings, F2 and F5 host tools.
The adapter owns revision-specific mapping, input actions, cheat effects and hooks.
The control command `portfeatures` returns declared states. Enabled, partial, experimental and unavailable
describe implementation coverage. Validate each against the game's checklist before advertising support.

Keep the simulation clock separate from presentation. Feed comparable gameplay intervals to
`python3 tools/port_motion_check.py --samples intervals.json` (format in the script). Compare movement,
collision outcomes and animation at each frame rate. Verify camera width and HUD layout independently.
Use the shared prompt helpers to resolve bindings and recognize known textures. Only translate validated
geometry layouts to native batches. Unrecognized VU programs retain the reference path. The native CPU
build alone does not establish rendering coverage, frame independence or correct gameplay.
