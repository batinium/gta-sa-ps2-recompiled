# Releasing

Notes for whoever cuts a release. Nothing here is needed to build or play the game. The project ships tools, never the
game: no disc, no code recompiled from one, no saves. A release is therefore a **launcher** per desktop platform, the
**Android app** (an APK without game code) and the **source**; the iPhone / iPad app and the Android game pack are always
made by the player from their own disc.

Uploading and publishing are manual steps. No script here pushes, tags or uploads anything.

Since 0.1.2 a release has the files under "What the packages carry" below. The dmg and the launcher folders (sections 3 and 4) are
possible but not published: players start the launcher with the `Start setup` scripts or the AppImage.

## What a release contains

| Platform | Artifact | How it is made | What the player still does |
|---|---|---|---|
| macOS | `GTASALauncher-<version>.dmg` + `.sha256` | `tools/package_mac.py` | opens the launcher, gives it a disc; the game is built on their Mac |
| Windows | a folder to zip: `GTASALauncher.exe` + `source/` | `tools/build.py --launcher --bundle-source` | installs Python 3, gives the launcher a disc |
| Linux | a folder to zip: `GTASALauncher` + `source/` | the same, on Linux | installs the packages the launcher asks for, gives it a disc |
| Linux, no compiler (Steam Deck) | `GTA-SA-PS2-Recompiled-<version>-Linux-x64.AppImage` + `.sha256` | `tools/package_appimage.py` (below) | gives it a disc; nothing is installed. Not yet tried on a real Deck |
| Linux on 64-bit ARM, no compiler | `GTA-SA-PS2-Recompiled-<version>-Linux-arm64.AppImage` + `.sha256` | the same, on an ARM64 machine | the same. Not yet tried on a real device |
| Android | `GTA-SA-PS2-Recompiled-<version>-Android-arm64.apk` (optionally `.aab`) | `tools/android.py build --release` | installs it, makes the game pack from their disc, on the phone or a computer |
| iPhone / iPad | none | `tools/ios.py` (docs/IOS.md) | builds it themselves on a Mac with Xcode and their own Apple ID |
| Source | a git tag | `git tag` | everything above, from a clone |

## 1. Version bump

The version is one line in `VERSION` (`0.1.0`). Everything else reads it: the launcher (`--self-test` prints it, the
update check compares against it, the Windows exe's version information), the dmg's file name, the Android `versionName`
(and `versionCode`, derived as `major * 10000 + minor * 100 + patch`), and the bug-capture header of the game.

1. Edit `VERSION`; keep the three-number form (`0.2.0`). A preview for players to try is a GitHub pre-release, which the update
   check ignores unless the player turned them on, and has a **suffix**: `VERSION` and `NEWS` say `0.2.0-preview.1`, the tag is
   `v0.2.0-preview.1`. The launcher compares nothing but these numbers, so a preview that calls itself `0.2.0` is never
   offered the final 0.2.0 (the preview of 0.1.3 was built that way). With the suffix it is older than the final one, and
   `preview.10` is newer than `preview.9` (keep the dot).
2. Look through `README.md`, `docs/MACOS.md`, `docs/ANDROID.md` and `docs/IOS.md` for status sentences ("early test
   build", what was tested on which device) and make them say what is true for this release.
3. Commit as its own change (`release: 0.2.0`), tag it (`git tag -a v0.2.0`) once the checks below pass. The update check
   asks GitHub for the newest 30 releases and offers the highest `vX.Y.Z` among them (a tag of another kind, a draft or a
   pre-release does not count); the owner and repository are constants in `src/util/update_check.h`
   (`update::kRepoOwner`, `kRepoName`); change them there if the repository moves.
4. Publish the GitHub release for the tag (a draft or pre-release is not offered) and list the **checksum of the source
   tarball** in it (next section).

### What the release notes and `NEWS` must carry (the apps read them)

1. **`NEWS`** (repository root, next to `VERSION`): one line `X.Y.Z: one sentence` (8 to 130 characters, because it stands under the name on a phone; no `;`, `"` or backslash)
   for the version you are releasing. It is the "New in X.Y.Z" line players see once after updating, offline, and it ships with the
   build (the Android app compiles it in). Change it in the same commit as `VERSION`; `python3 tools/update_check.py` fails when it is
   for another version.
2. **The release notes start with a line `New in X.Y.Z: the same sentence`.** It is the banner's sentence (without it the banner
   shows the first line of the notes).
3. **Machine-readable lines** (anywhere in the notes; bullets, bold and back quotes are ignored, the key's case does not matter):
   - `APK: X.Y.Z` the version of the APK attached (its `versionName`). **Always write it when an APK is attached**, also when it is
     unchanged (`APK: 0.1.0`): the phone offers an update only when this version is newer than the installed app, and says
     nothing without the line. A release with no APK: leave the line out.
   - Include the APK's named checksum in the checksum list as `<64 hex>  <exact APK filename>`. Android uses this line to verify
     the download before offering installation. The `sha256: <64 hex>  <exact APK filename>` form also works.
   - `Pack interface: <id>` the 16 hex characters of `sa_pack_abi.txt` in the runtime build folder of the APK (`tools/phone.py` also reads it from the APK itself) (what the app compares to call a
     pack old; `pack_abi` of a pack's `pack.json`). With it phones with a pack are told whether it has to be made again; without it
     nothing is said. With it the update note says "Your game pack still works with this update" when the installed pack has the
     same interface id, and "has to be made again" when it has not (the commit never matters). `Pack revision: <N>` (optional; the
     higher of `MIN_REVISION` and `PACK_REVISION` in `tools/pack_content.py`) says that packs made with a lower revision have to be
     made again: leave it out when it is 0. State the interface id in every release that attaches an APK, also when it is unchanged.
   - the checksum line, below.

### The source checksum (what "Update" in the launcher checks)

The launcher updates a player's source from `https://api.github.com/repos/<owner>/<repo>/tarball/<tag>` and checks its SHA-256
against the release. Without one the player must tick "Install without a checksum". After tagging:

```sh
curl -sSL -A release https://api.github.com/repos/<owner>/<repo>/tarball/v0.2.0 | shasum -a 256
```

Put the digest in the release notes as one line of its own, any of these forms (case of the word and of the digits does not matter,
bullets, bold and back quotes around it are ignored):

```
sha256: 3a7bd3e2360a3d29eea436fcfb7e44c735d117c42d1c1835420b6b9942dd4f1b
- **SHA256** (source tarball): `3a7bd3e2360a3d29eea436fcfb7e44c735d117c42d1c1835420b6b9942dd4f1b`
```

A line that names another file after the digest (`sha256: ... app.dmg`) is that file's, not the tarball's, and so is a bare line with
the same digest. A line that says `(source tarball)` is always taken before a bare one. Or attach a
`source.tar.gz.sha256` file (first token: the digest; `shasum -a 256` output works) to the release: it is used when the notes have
no line (a `.sha256` asset whose name has "source" or "tarball" in it, or the only `.sha256` asset). Check it the way a player's
launcher will: `python3 tools/update_check.py` covers the parsing.

GitHub makes the tarball on request and does not promise the same bytes forever (a change in its compression changes the digest).
If a player reports "The download doesn't match its checksum" and the file is the right one, make the digest again and edit the
release notes. The launcher always downloads GitHub's tarball of the tag, so the digest must be of that one.
The tarball holds tracked files only: **`third_party/parallel-gs` (a submodule) is not in it**,
so an update keeps the player's copy; a release that needs a newer parallel-gs cannot be applied as an update until the project
bundles it (then the notes should say "reinstall").

An Android release must be signed with the same key as the one before it, or players must uninstall first (section 5).

## 2. Checks to run first

Run all of these on the machine that makes the release and fix anything red before building artifacts. Those marked
"needs the game" want a built game and your own disc and are not part of a clean-machine run.

| Command | What it proves |
|---|---|
| `python3 tools/check_docs.py` | every relative Markdown link, picture and `path/file.ext` mention in the docs points at something that exists, and `docs/README.md` links every page |
| `python3 tools/check_platform_rules.py` | the platform rules (`docs/PLATFORM_RULES.md`): gameplay stays in `src/`, platform folders stay thin shims |
| `python3 tools/generated_command_check.py` (after a Mac build) | the converted code's compile command has nothing new in it since the last release: else every player's update compiles the whole game again |
| `python3 tools/deploy_check.py` | `tools/deploy.py` (build folder into `build/play_release`, `.prev_` copies, `build_info.json` always copied, the exe the launcher runs per `launcher_state.json` updated and verified by sha1) on fake folders |
| `python3 tools/doctor.py` | this machine can build the game (compiler, CMake, disk space, Python); also runs the platform rules |
| `GTASALauncher --self-test` | the launcher's own checks: repository, tools, disc check, the packaging guard, renderer and fonts offscreen |
| `python3 tools/launcher_touch_check.py` | the phone layout: a drag scrolls and flicks, a tap opens a tab or a mod, the keyboard makes room, Home's cards fit every size |
| `python3 tools/launcher_mods_touch_check.py` | the phone's Mods page driven by a scripted finger: install, switch, remove, with results read from disk |
| `python3 tools/launcher_mods_mobile_check.py` | the phone's Mods page at 360 dp: the three tabs, one search row, the filter panel, packs as group rows (one switch for all parts), 48 dp targets, the list keeps its place after a mod's page |
| `python3 tools/playtime_check.py --exe build/sa --iso DISC --data DATA` | one hidden game: the time played is written while it runs and when it ends, never by a test run; the report's own commands answer |
| `python3 tools/launcher_catalogue_check.py` | Mods > Catalogue: sections that fold and stay folded, search, filters, order, keyboard, 300 made-up entries, phone and tablet sizes, every language |
| `python3 tools/launcher_mod_profiles_check.py` | the desktop Mods page's profile bar clicked in a real run: New, Switch, Undo, Save, Rename, Delete, Export, Import, with results read from disk |
| `python3 tools/launcher_rotate_check.py` | turning and resizing: portrait, landscape, tablet, fold open and closed; the frame of a change equals the settled picture, nothing is lost |
| `python3 tools/launcher_render_check.py` | the renderers: the offscreen picture is deterministic at any size; the Vulkan renderer compiles for Android, the Metal one for the iOS SDKs |
| `python3 tools/launcher_sdl3_check.py` | the SDL3 backend draws the same pictures as the native one, builds without warnings, and the phone files compile for Android and iOS |
| `python3 tools/pack_status_check.py` | the game pack's status, import and refusals on generated packs (streaming inflater included) |
| `python3 tools/pack_abi_check.py` | the pack interface id is still the released one: the phones' existing game packs open (also a gate) |
| `python3 tools/table_layout_check.py` | the app's host code is compiled with the addresses the recompiler moved the game's tables to: the numbers without generated code, `sa_wideids.h`, and the real compile commands of every tree in `build/` (Android runtime and pack, iOS, desktop). Run it after the phone builds |
| `python3 tools/android_arch_check.py` | every `.so` of the Android build (`build/android/jniLibs`, an `.apk`, a `.sapack`) disassembled with the NDK's `llvm-objdump`: no ARMv8.1+ instruction outside the outline-atomics helpers, so a Snapdragon 662 / 680 runs it (`--self-test` needs no build) |
| `python3 tools/mods_parity_check.py` | the launcher's C++ mod installer gives the same answers and folder trees as `tools/mods.py` |
| `python3 tools/saves_native_check.py` | the launcher's C++ saves code: import (raw save, folder, zip, .psu, .max when real samples are at `SA_MAX_SAMPLES`, memory card image), export (the card as a zip or a memory card image, one save as a zip or .psu; the card image is read back by `tools/ps2card_parse.py`), backup and restore on scratch folders; `tools/backup.py` reads the same backups |
| `python3 tools/saves_launcher_check.py` | the Saves page's import, per-save export and memory card image buttons in the real launcher (a screenshot run) |
| `python3 tools/mod_install_check.py` | the phone mod installer: zip slip, links, size limits, layouts, enable / disable, remove |
| `python3 tools/mods_crash_check.py` | both mod installers stopped, failed or cancelled at every step: no mod is lost, nothing half installed stays |
| `python3 tools/unarc_check.py --fuzz 20000` | the built-in `.7z` / `.rar` reader: every method, what it refuses, the phone's installer, broken archives |
| `python3 tools/mods_space_check.py` | `.7z` / `.rar` on a full disk (a small disk image on a Mac), names in other alphabets |
| `python3 tools/ios_launcher_check.py [--run --disc ISO]` | the launcher as the iOS static library builds and exports only its two C entry points; with `--run` it starts in a throwaway simulator, finds the disc and hands over |
| `python3 tools/android.py launcher-check` | `libsa_launcher.so` compiles and links for arm64 with the NDK |
| `python3 tools/android.py device-check` / `mods-check` / `touch-check` | the Android device check's verdicts, the mod installer and the touch layout, on the computer's JVM and compiler |
| `python3 tools/touch_check.py` | the on-screen touch controls' core: layout, hit test and state machine |
| `python3 tools/menu_touch_check.py`, `ui_theme_check.py`, `ui_prompts_check.py`, `unified_menu_check.py`, `menu_fit_check.py`, `stats_bar_check.py` | the overlay menus' touch rules, text-size rule, navigation and layout (docs/UX_MENUS.md); the frame rate strip's text, colours, size and place |
| `python3 tools/profile_check.py`, `profiles_check.py` | the performance profile pick, and settings profiles (migration, save / load, import / export) |
| `python3 tools/update_check.py` | the update check on canned release JSON (version order, every kind of answer, the daily schedule) and the updater's rules: SHA-256, the checksum line, URL and archive checks, the protected list, the swap and rollback on temp folders |
| `python3 tools/update_job_check.py` | the updater's real work (curl, tar, git, the swap) against a loopback server that plays GitHub: good update, wrong or missing checksum, unsafe archives, other hosts, rate limit, Latest main |
| `python3 tools/movie_check.py` (needs the game) | the boot movies decode and draw |
| `python3 tools/mapmenu_check.py`, `driveby_check.py`, `sniper_check.py`, `radar_gang_check.py`, `hudtext_check.py`, `idlecam_check.py`, `popwatch_check.py` (need the game) | hidden-run checks of one feature each, named in the file's header |
| `python3 tools/save_load_check.py --exe build/sa --save "<mc0>/BASLUS-20946GTA50000/<slot>.b"` (needs the game and a PS2 save) | a real PS2 memory-card save loads and runs at the cap: <= 1.3 flips per game frame, >= 85 % of the cap (a misread save re-runs the loading box three times a frame) |
| `python3 tools/camtrace_check.py FILE.csv` | not a gate: reads a camera trace for a shaking camera |

The mod and touch checks use only scratch folders. Nothing opens a window; the game checks run it hidden.

### The merge gates (one command)

`sh tools/hooks/pre-merge-gates.sh --set merge` runs every gate in parallel and prints one line per gate (the output of
a failing one). `--list` names them; `SA_GATES_SKIP="unittest shaders"` leaves some out, `SA_GATES_ONLY="docs i18n"` runs
only those. `python3 tools/install_hooks.py <checkout>` installs it as the pre-commit and pre-merge-commit hook. Run it
before every release step; all must pass (without `--set merge` only the fast commit set runs):

| Gate | Command | What it proves |
|---|---|---|
| duplicates | `tools/check_duplicates.py` | no new clone of existing code, no new copy of a helper, no hard-coded game address outside the address headers (`docs/HELPERS.md`) |
| platform_rules | `tools/check_platform_rules.py` | the platform rules (above) |
| docs | `tools/check_docs.py` | every link, picture and file mention in the docs exists, and the index names every page |
| offline_setup | `tools/gen_offline_setup.py --check` | the Manual setup manifest (what the project downloads) is current |
| features | `tools/gen_features.py --check` | the list of features is current; add what is new to `docs/features.json` before a release |
| i18n | `tools/i18n.py check` | the launcher's translations have every key, with matching placeholders |
| unittest | `python3 -m unittest discover -s tests/tools` | the Python tools' unit tests |
| old_python | `tools/py_compat_check.py` | the tools run on the oldest Python `start.sh` accepts (macOS' own) |
| env_switches | `tools/env_switch_check.py` | every environment switch is read through `src/util/env.h` with its documented rule |
| guest_reads | `tools/guest_read_check.py` | no file is read straight into guest RAM, which "Draw on a second core" write protects |
| new_functions | `tools/new_function_check.py` | a change adds no function, constant or address that already exists elsewhere |
| shaders | `tools/shaderc.py --check` | every shader compiles to SPIR-V and Metal (skipped without the compilers) |

### Checks added since 2026-11-24

All run without a window. Headless ones build a small C++ test with the computer's compiler (no game, no disc); "hidden"
ones start the game hidden and need a built game and your own disc.

| Command | What it proves |
|---|---|
| `tools/hotreload_check.py` (headless), `tools/hotreload_live.py` (hidden) | data mods (handling, weapon, ped stats) are read again while playing; which file kinds reload live |
| `tools/quicksave_check.py`, `stories_saves_check.py` (headless), `tools/quicksave_live.py` (hidden) | quick saves and autosaves: files, refusals, loads at many places, ended while saving |
| `tools/pad_nav_check.py`, `tools/keymap_check.py`, `tools/modkeys_check.py`, `tools/modkeys_live.py` | the one pad navigation layer, the keyboard map's rules, the keys a mod claims in `mod.ini` |
| `tools/menu_deadend_check.py`, `tools/overlay_exits_check.py`, `tools/overlay_exits_live.py`, `tools/pages_touch_live.py`, `tools/menu_ux_live.py` | no menu page without a way out by touch or controller; menu layouts at desktop and phone sizes (only `overlay_exits_check.py` runs without a game: the others talk to a running hidden one) |
| `tools/f2_layout_check.py`, `tools/menu_fit_check.py`, `tools/ui_audit.py` | every setting has a place in the F2 layout; menu rows fit; no clipped text or empty help |
| `tools/modmgr_meta_check.py`, `modmgr_category_check.py`, `modmgr_detail_check.py`, `modmgr_group_check.py`, `modmgr_verdict_check.py`, `modsettings_check.py`, `modprofiles_check.py`, `mod_meta_check.py` | the mod manager: categories, "what it does" page, pack groups, verdict chips, per-mod settings, profiles (the launcher's C++ model against `tools/mod_profiles.py`) |
| `tools/mods_phase2_live.py`, `modplaces_live.py`, `modplaces_groups_live.py`, `mods_hotswap_check.py`, `mods_livemove_check.py` | packs, in-game profiles and per-mod settings; the Mod places page; car mods turned on and off while playing |
| `tools/mods_txdfile_check.py`, `tools/mods_txdfile_live.py` | a map mod's IDE lines that name a texture dictionary the game has no file for do not stop the boot |
| `tools/mods_iplfiles_live.py` | map mods that add more IPL files than the game's tables hold do not break its memory |
| `tools/mods_nobones_live.py` | a map mod that calls a still object an animated one does not break the game's memory |
| `tools/datafiles_check.py`, `tools/datafiles_live.py`, `tools/cleo_memshim_check.py`, `tools/cleo_memshim_live.py`, `tools/cleo_holds_live.py`, `tools/lua_hud_check.py`, `tools/lua_api05_live.py` | PC data files a mod ships, the CLEO memory shim, the Lua HUD and Lua API 0.5 |
| `tools/roads_check.py`, `tools/race_mod_check.py`, `tools/race_live_check.py`, `tools/net_fight_check.py`, `tools/mode_check.py`, `tools/modes_live_check.py` | the other multiplayer modes without a game, and capture the flag in two hidden games; the road map of the Lua API 0.7; the races and fights without a game (up to eight made-up players); the races in one or two hidden games; the fights in two or four |
| `tools/framegen_pace_check.py`, `metalfx_framegen_check.py`, `interp_pair_check.py`, `framegen_check.py`, `motion_check.py`, `jitter_check.py` | frame generation pacing and pairing, MetalFX, the temporal upscaler's motion vectors and jitter sign (`docs/UPSCALING.md`) |
| `tools/feedback_runs_check.py` | draws that read their own render target: sprites that share a copy give the picture a copy each gives |
| `tools/vk_legacy_check.py` | headless, needs a configured build and a Vulkan device: the Vulkan 1.1 path draws the same pixels as the default one |
| `tools/guest_bounds_check.py`, `env_override_check.py`, `env_switch_check.py`, `carlogic_check.py`, `mousecap_check.py`, `still_time_check.py` | guest memory bounds never wrap, `env.txt` overrides, the environment rules, car logic, mouse capture, what counts as a freeze |
| `tools/launcher_disc_check.py`, `launcher_graphics_check.py`, `launcher_media_check.py`, `launcher_mobile_page_check.py`, `launcher_multiplayer_check.py`, `launcher_offline_check.py`, `launcher_packs_check.py`, `launcher_report_check.py`, `launcher_tasklog_check.py` | the launcher's disc, Graphics, Media, Mobile, Manual setup, Report and task-log pages, headless |
| `tools/debug_bundle_check.py`, `debug_platform_check.py`, `check_inputs_hash.py`, `android_tools_check.py` | the debug bundle and device report, the game input hash and the doctor's stale answer, the Android tools without a phone |
| `tools/aimbar_check.py`, `camfeel_check.py`, `dbgoverlay_check.py`, `glyphs_check.py`, `game_rotate_check.py`, `mem_soak.py` | hidden: the aim health bar, the mouse camera's feel, the F3 overlay pages, button prompts, live window rotation, memory plateau |
| `tools/interior_check.py`, `interior_walls_check.py` | hidden: in and out of the casinos, clubs, bars and the motel, the pedestrian cheats; no wall missing inside at 16:9, 21:9 and 32:9 (our drawing against the PS2's) |
| `tools/hookcut_live.py` | hidden: a hook that goes on after a game function finds it finished, with a checkpoint forced in every such call; `--old` shows the fault, `--natural` an ordinary run. `tools/hookcut.py` lists such calls from the code |
| `tools/newids_places_check.py` | hidden: every new model of a mod has its place in the streaming table, also when the look-up of its name is interrupted; `--old` shows the fault |
| `tools/dress_check.py` | hidden: every haircut, piece of clothing and tattoo put on CJ after casino, bar and cheats, with jumps across the map between; his model keeps its mark "stay in memory" |
| `tools/hudplace_check.py`, `screen2_layout_check.py`, `overlaymath_check.py`, `pad_assign_check.py`, `toolkeys_check.py`, `wheel_decode_check.py`, `ped_pose_check.py`, `sfxmod_remap_check.py` | headless: HUD block and minimap corners, the F3 target pick, which controller is player 1 / 2, the tool keys and menu input lock, the mouse wheel decode, PC ped posing, PC to console sound numbering |
| `tools/perf_check.py`, `upscale_check.py`, `framegen_window_check.py`, `heathaze_check.py`, `crt_check.py`, `weaponwheel_check.py`, `rig_gamethread_check.py`, `toolkeys_live.py`, `touch_menus_live.py`, `unified_menu_live.py` | hidden (`framegen_window_check.py` opens a window): render time against this machine's baseline, every upscaler, windowed frame generation, the heat haze, the CRT filter, the weapon wheel, the debug rig on the game thread, the tool keys, touch in the menus, the unified menu |
| `tools/cooling_check.py` | headless: the rules of "30 fps when hot" on Android |
| `tools/popsight_check.py` | headless: how often realistic spawning asks for the line of sight, at 20 to 120 fps |
| `tools/frame_limit_check.py` | headless: a limit of 30 fps never makes a slow device slower (a model with a made-up clock) |
| `tools/package_paths_check.py` | no CMake file needs a path that a package leaves out (`tests/`, most of `examples/`): such a package does not build (gate `package_paths`) |
| `tools/record_ffmpeg_check.py` | headless (needs ffmpeg): the recording's ffmpeg encoder, also when ffmpeg ends early or cannot join |
| `tools/radar_flight_check.py` | hidden: the minimap in a plane stays in one piece, its runway runs at the PS2's speed |
| `tools/gym_check.py` | hidden: the gym's bike, treadmill, bench, dumbbells and trainer from sitting down to walking away, at 30, 60, 144 fps and unlimited, by pad, keys or touch |
| `tools/mission_rates_check.py` | hidden: recorded cars, barriers, the magnet crane, hanging meat and Sweet's fall move as fast at 60, 142 and 500 fps as at 30; so do the bed of the dumper, the blade and the ramp |
| `tools/side_jobs_check.py` | hidden: taxi, paramedic, vigilante and firefighter by a script at 30 and 142 fps: levels, pay, clock and rewards; how far the fire truck's hose reaches |
| `tools/engine_tick_check.py` | headless: the engine sounds' 30-a-second step at every frame rate |
| `tools/net_check.py`, `tools/net_live_check.py` | multiplayer ([MULTIPLAYER.md](MULTIPLAYER.md)): the first headless (packets, sessions on 127.0.0.1, a bad line), the second with two to eight hidden games that must see each other move |
| `tools/net_fuzz_check.py` | headless: a hostile player who knows the join code, against host and guests, with the address checks on |
| `tools/net_parts_fuzz_check.py` | headless: the same against races, fights, questions and the lent world (Bully) |
| `tools/depth_fills_check.py` | clears of the depth buffer that are left out because the one before did the same: the depth ends up the same |
| `tools/register_split_check.py DIR_A DIR_B` | two trees of generated code register the same functions (after a regeneration) |

Before tagging, also look at the tree itself: `git ls-files` must hold no disc image, executable, generated code, media of
the game, keystore, package or `.env`; a search of it for tokens, e-mail addresses, absolute home paths and internal
host names must come back empty (apart from upstream author headers in `third_party/`).

### The final check: `tools/release_check.py`

One command for the final state; it runs everything and **refuses** (exit 1, a clear line per failed check) when:
the tree is not clean; the game, or the launcher / APK / pack you pass (`--launcher`, `--apk`, `--pack`) was not built from
this tree (`tools/freshness.py`; a binary with no stamp counts as stale: build it again); the generated code is stale; any
merge gate (`tools/run_gates.py --set merge`) failed, timed out or was skipped; a live check (hidden game runs with a
timeout, `LIVE_CHECKS`) failed, timed out or did not run; `VERSION`, `NEWS` and the release notes (`--notes FILE`: first line
`New in X.Y.Z: <the NEWS sentence>`, and `APK: X.Y.Z` when an APK is attached) disagree. It uploads, pushes and tags nothing.

```sh
python3 tools/release_check.py --apk build/android/out/GTA-SA-PS2-Recompiled-<version>-Android-arm64.apk --notes release-notes.md
```

Live checks use the configured disc and data folder. Pass `--game`, `--iso` and `--data` to select them explicitly.

It writes `build/release_check.json`: commit, date, machine, every check as passed / failed / NOT RUN with its reason, and
the things only a person can test: Windows Vulkan, Windows DirectX, a real phone, a Steam Deck, a real achievements account.
A person types the tester's name and the date into `build/release_manual.json` (`--manual-template` shows the format; a program
never fills it in). Without them an item is **not tested**, and the notes must say so (section 7).

## 3. macOS

```sh
python3 tools/package_mac.py --dry-run            # the steps, nothing done
python3 tools/package_mac.py [--offline-deps]     # build/release/GTASALauncher-<version>[-adhoc].dmg + .sha256
```

It builds the launcher with its source, stages the app, signs it, runs `--self-test` from the staged copy with a scratch
data home, builds the dmg and writes its SHA-256 (`docs/MACOS.md` has the detail). Environment, never stored in the
repository:

| Variable | Meaning |
|---|---|
| `SA_CODESIGN_IDENTITY` | `Developer ID Application: Name (TEAMID)` (`security find-identity -v -p codesigning`). Without it the app is ad hoc signed and the dmg is named `-adhoc` |
| `SA_ENTITLEMENTS` | optional entitlements plist for the hardened runtime (the launcher needs none) |
| `SA_NOTARY_PROFILE` | a `notarytool` keychain profile (`xcrun notarytool store-credentials NAME ...`); with the identity set, the app and then the dmg are submitted, waited for and stapled |

Check the result:

```sh
shasum -a 256 -c GTASALauncher-<version>.dmg.sha256
codesign --verify --deep --strict --verbose=2 /Volumes/.../GTASALauncher.app
spctl --assess --type execute --verbose /Applications/GTASALauncher.app     # "accepted, source=Notarized Developer ID"
xcrun stapler validate GTASALauncher-<version>.dmg
```

An `-adhoc` dmg is for testing: Gatekeeper stops it on other Macs until the quarantine flag is cleared (`docs/MACOS.md`).

## 4. Windows and Linux

```sh
python3 tools/build.py --launcher --bundle-source --no-docs   # build/launcher-dist/: the exe (or binary) and source/ next to it
                                                             # (--no-docs: the documentation stays in the repository)
```

For Bully and Stories, select the game when packaging. The macOS packager builds the matching launcher and carries its
source inside the app. For a Windows export with a matching prebuilt launcher and stamp, use the existing Windows bundle:

```sh
python3 tools/package_mac.py --game bully
python3 tools/package_mac.py --game stories
python3 tools/package_bundle.py windows --game G --launcher PATH_TO_G_LAUNCHER.exe --launcher-stamp PATH_TO_STAMP
```

Replace `G` with `sa`, `bully` or `stories`. The launcher and stamp must match the exported source. A player can open
the included launcher directly. The start scripts also open a current stamped launcher without rebuilding it. The stamp covers the selected
game adapter, shared sources listed by the launcher’s CMake project, and their local headers.

Zip `build/launcher-dist/`. Run `GTASALauncher --self-test` from the unzipped copy first (it checks the packaging guard
on the copy of the source too). The Windows exe is not code signed here, so SmartScreen will warn; say so in the release
notes. Do section 7 on each package before it is published.

**The races of multiplayer** are compiled into the game from `examples/mods/multiplayer-race`, so every package that carries the source must hold that folder (no
other example): `tools/build.py` `not_needed()` decides it for the dmg, the launcher folders and the AppImage. The build stops without it, and
`tools/release_check.py` refuses a game, an APK or a Mac launcher that lacks the races (`races_in_*`).

**The other multiplayer modes** are compiled in the same way from `modes/` (all folders but `modes/template`), and so is `modes/lib`, which the races use too. `races_in_*` looks for them as well.
Before a release: `python3 tools/mode_check.py` (no game needed), one round of each new mode by people, and the names of those who made them in the release notes. To take in a mode
that somebody sent: read every line, put the folder into `modes/`, run the check, play it, commit it with their name as the author. Nothing else has to be changed.

### The Linux AppImage (Steam Deck and other Linux)

A computer without a compiler (SteamOS: read-only system, no development files) builds the game with the tools the image
carries ([LINUX.md](LINUX.md) "AppImage"). It is made on an x86-64 Linux machine or container with `patchelf` and
`squashfs-tools` (Debian: `apt install python3 patchelf squashfs-tools zstd`); the versions and SHA-256 of everything in it are
pinned in `tools/appimage/lock.json`, so the same inputs give the same image.

```sh
python3 tools/deps.py fetch /scratch/deps --platform appimage     # the libraries' sources the image carries (needs git)
python3 tools/package_appimage.py build --deps /scratch/deps
```

The ARM64 image is made the same way on an ARM64 Linux machine or container (Docker on an Apple Silicon Mac runs one at full
speed), with that machine's own libraries and lock file, `tools/appimage/lock-aarch64.json`:

```sh
python3 tools/deps.py fetch /scratch/deps-arm64 --platform appimage-arm64
python3 tools/package_appimage.py build --deps /scratch/deps-arm64     # ...-Linux-arm64.AppImage
```

The processor is this machine's unless `--arch x86_64` or `--arch aarch64` says otherwise; `build` cannot compile the launcher for the
other one, so there it wants `--launcher EXE`. In a container, work in its own file system or a Docker volume: a folder shared from a
Mac ignores upper and lower case, and the sysroot has header names that differ in nothing else.

It writes `GTA-SA-PS2-Recompiled-<version>-Linux-x64.AppImage` and its `.sha256` into `build/appimage/` and runs the
packaging guard over the folder first (no disc image, `SLUS_209.46`, generated code or memory card may be in it: the build
stops). It compiles the launcher with the image's own tools and puts it in (about a minute on a fast PC; `--launcher EXE` takes
one made that way before). Never publish an image made with `--no-launcher`: its first start compiles the launcher for minutes with
no window, and a player takes that for a launcher that does not start. **For RecompLauncher the AppImage is the
only Linux file.** RecompLauncher takes an AppImage first and a Linux tarball when the image can't be unpacked, and expects both
to be the same folder; `tools/package_recomplauncher.py`'s tarball has no build tools in it, so on a Steam Deck it stops at the
missing compiler (what players met with 0.1.1's zip). So never upload it as `-Linux-x64`. For players who compile with their
own tools, upload the source zip as `GTA-SA-PS2-Recompiled-<version>-Linux-source.zip`: RecompLauncher never takes a file with `source` in
its name. RecompLauncher reads `/recomplauncher.json` from the image (the repository's,
with the AppImage as the program). `python3 tools/package_appimage.py lock --arch x86_64` makes `tools/appimage/lock.json` again (`--arch aarch64`: `lock-aarch64.json`) from
the projects' package indexes (newer point releases, a newer snapshot): review the diff, then build and test it
(`python3 tools/appimage_check.py`, needs Docker). The image has not been tried on a real Steam Deck: section 7 below and
LINUX.md list what to try.

### What the packages carry

The package tools are shared with the other games of this source (Bully, GTA Stories). What differs, the names, the version file, the
icon, the disc, is in the game's description in `tools/games/`; `python3 tools/games.py` prints the file names. A package is made in a
tree that holds one game, so a command makes the files of that game and no other.

RecompLauncher's file is each game's own: San Andreas' `recomplauncher.json`, Bully's `recomplauncher.json`, Stories'
`recomplauncher.json`; the public export puts it at the top, so every zip and AppImage carries it. San Andreas and Bully
run their setup and Play through the same `recomplauncher.cmd` / `.sh` and `tools/recomplauncher.py`, which reads
`tools/games/<game>.json` (Bully: data folder `{data}`, build folder `{data}/b`). Play opens our launcher unless the player chose "Start the game at once"
([LAUNCHER.md](LAUNCHER.md) "Started by RecompLauncher"; the `play` file under `config` and the `play-opens` setting, the same in all three
files). RecompLauncher's guide would rather have no launcher in between; it does not forbid one. The disc may be an `.iso` or a `.chd`: the file's
check is the disc's serial (`ids`), because RecompLauncher's `iso9660` check can't look inside a `.chd`. Recompa's file: San
Andreas' `recompa.json` goes with the release, Bully's and Stories' are inside the APK (`android/assets`). After an edit, check both
against their schemas (`check-jsonschema --schemafile https://recomplauncher.com/schema/recomplauncher.json FILE`, the same with
`https://recompa.app/schema/recompa.json`).

| File | Made by | Size | What its first setup still downloads |
|---|---|---|---|
| `...-macOS.zip` | `tools/package_bundle.py macos` | 39 MB | nothing, apart from Apple's Command Line Tools when they are missing |
| `...-Linux-source.zip` | `tools/package_bundle.py linux` | 27 MB | the distribution's compiler and development packages |
| the AppImages (x64 and ARM64) | above | about 170 MB each | nothing |
| `...-Windows-x64.zip` | `tools/package_recomplauncher.py` (or `tools/package_bundle.py windows`, the same file) | varies with the toolchain | NVIDIA's files when DLSS is ticked. Python, llvm-mingw, CMake, Ninja and FFmpeg are included. Git is optional |
| `...-Linux-x64.tar.gz`, `...-Linux-arm64.tar.gz` | `tools/package_recomplauncher.py` | 12 MB | as a git clone |
| the APK, with `SA_PHONE_TOOLS=1` | section 5 | about 75 MB | nothing |

```sh
python3 tools/package_bundle.py macos             # build/bundle-dist/GTA-SA-PS2-Recompiled-<version>-macOS.zip, from HEAD (--ref for a tag)
python3 tools/package_bundle.py linux
python3 tools/bundle_check.py --package build/bundle-dist/GTA-SA-PS2-Recompiled-<version>-macOS.zip     # minutes, no disc needed
```

The Windows zip also has `python/`: python.org's embeddable 64-bit CPython, unchanged, with its licence. Its version and SHA-256 are
`PYTHON_WINDOWS` in `tools/package_bundle.py`. Before a release look for a newer 3.14.x, take the SHA-256 from python.org's
`<file>.spdx.json`, and run `lock`. That Python ignores every `PYTHON...` variable and does not find a script's neighbours by itself, so
every tool puts its own folder on `sys.path` and is started with `-I -X utf8`. It has the standard library only, without tkinter, venv and pip.

The zip is the source plus a folder `bundled/`: CMake, Ninja and the sources of the libraries. On macOS and Linux these are `.tar.xz` files.
The Windows package also carries the original pinned CMake, Ninja, llvm-mingw and FFmpeg ZIPs. The build looks there
first (`tools/bundled.py`) and checks every item against `tools/bundled_lock.json`; what is missing, damaged or of another version
is downloaded as from a clone; on a computer without Git the libraries come as their projects' archives, checked against the same lock. Deleting the folder is always safe. An update from inside the launcher keeps it and
fetches only the items whose version changed. The check builds the launcher, the shader compilers, FFmpeg and the recompiler from
the package with every proxy closed, a Git that fails and no CMake or Ninja.

The originals come from the addresses the build itself uses and are kept in `build/bundle-cache/`. After a version of a tool or
library changed, run `python3 tools/package_bundle.py lock` and commit the lock; the packager refuses an old one. `list` prints what is
carried and what is not.

## 5. Android

```sh
python3 tools/android.py doctor                       # everything the build needs; `setup --accept-licenses` installs what is missing
python3 tools/android.py keygen --auto                # once: the release key, outside the repository, password in the Keychain
python3 tools/android.py key-backup --to /Volumes/STICK/gta-sa-key     # back it up now (a lost key cannot be replaced)
python3 tools/android.py build --release [--aab]      # build/android/out/GTA-SA-PS2-Recompiled-<version>-Android-arm64.apk
```

The first build compiles the NDK libraries and FFmpeg for arm64 (a few minutes once the dependencies are fetched);
later ones only what changed. The build refuses to ship generated code: it scans `libmain.so` and stops if any is in it.
`build --release` never creates a key and stops when there is none; `--allow-debug-key` signs with the debug key and the
version name ends in `-debugsigned`: never publish that one.

**With the phone's compiler inside** (nothing to download on the phone, about 46 MB more):

```sh
python3 tools/phonebuild/pack_tools.py pack           # once, about 5 minutes: build/android/phone-tools/
python3 tools/phone_tools_check.py                    # the packed file is complete
SA_PHONE_TOOLS=1 python3 tools/android.py build --release
```

Termux removes old packages from its server within days, so **keep `build/android/phone-tools/deb/`** (or the folder
`SA_PHONE_TOOLS_CACHE` names): without it the pinned versions can't be had again. `pack_tools.py lock` pins the current ones instead;
build a pack on a phone with them before you release. `lgpl-sources/` then also holds libiconv's source: attach all three files.

Everything is pinned (`tools/android_pins.py`: sources by commit, Gradle and FFmpeg by SHA-256; `python3
tools/android_pins.py --check` compares the tags with the commits). `python3 tools/deps.py fetch DIR --platform android` +
`SA_DEPS_DIR=DIR SA_OFFLINE=1` builds without a network (`docs/ANDROID.md` "Pins, and building offline").

Check the APK before it goes out (`build-tools` of the SDK):

```sh
apksigner verify --print-certs -v build/android/out/GTA-SA-PS2-Recompiled-<version>-Android-arm64.apk   # signer = the release key, not "Android Debug"
aapt2 dump badging build/android/out/GTA-SA-PS2-Recompiled-<version>-Android-arm64.apk | head -3       # versionName without -debugsigned, minSdk 29, targetSdk 35
zipalign -c -P 16 -v 4 build/android/out/GTA-SA-PS2-Recompiled-<version>-Android-arm64.apk | tail -1   # alignment
python3 tools/android.py key-status                    # the certificate SHA-256: publish it next to the APK
```

- **The keystore is the app's identity.** Back it up outside the repository (`key-backup`; `*.jks` and `*.keystore` are
  gitignored) and keep its password: it is in the Keychain (`key-status` says where; `key-backup --with-password` copies it
  into the backup's folder). A lost key means nobody can update: everybody uninstalls first, which deletes their saves.
- A release signed with a different key cannot be installed over a debug build, or over a release signed with another
  key: `adb install -r` fails with a signature mismatch (`tools/phone.py` says so in plain words). A player who tried a
  debug build uninstalls it first.
- The application id comes from `tools/app_ids.py` (the Java package under `android/` is separate). Changing it later makes
  a different app: installed copies are not updated. Decide it before the first public release.
- The APK has FFmpeg and libdwarf (LGPL-2.1) linked in statically. A release build puts their sources in
  `build/android/out/lgpl-sources/`: **attach both files to the same release as the APK**, next to the source of this
  repository at the tag (which holds the build files to relink them). Say in the release notes that the app uses FFmpeg
  and libdwarf under the LGPL; the texts are in the APK (`assets/licenses/`) and in `THIRD_PARTY_NOTICES.md`.
- Publish the APK's SHA-256 (`shasum -a 256`) and the certificate's SHA-256 (`key-status`) next to it. Do **not** attach a
  game pack: it holds code recompiled from a disc.

## 6. iPhone and iPad

There is no artifact. The app contains code recompiled from the player's disc and is signed with their own Apple ID, so
it cannot be distributed (`docs/IOS.md`). The release is the source plus `docs/IOS.md` and `docs/SIDELOAD.md`; before it,
make sure `python3 tools/ios.py setup`, `build` and `install` still work from a fresh clone on a Mac. `tools/ios.py` has no
export or archive command on purpose; the app's bundle identifier comes from `tools/app_ids.py` plus the player's team id.

Build speed: the generated code is compiled in files of about the same size (`register_functions_partNN.cpp`, `vu1_compiled_partNN.cpp`),
and the slowest files start first, so a build ends with every core busy. For a try-out build skip the link-time optimisation:
`tools/build.py --quick`, `tools/ios.py build --opt quick`; `--opt lto` (iOS, Android) and `build.py --opt lto` are the builds to play with
and to release. Generated code made before the split still builds, one file longer: run `--recompile` once to get the parts.

## 7. What a person must verify on a clean machine

The checks above run on the maintainer's machine, with its tools and caches. These have to be done by a person, on a
machine that never built the project, and written down in the release notes as done or not done:

1. **Fresh clone, per OS.** Clone, follow the README's one command (or open the launcher), give it a disc, play for a few
   minutes. Check that nothing in the clone or the data folder names the maintainer's paths or accounts.
2. **The dmg on a second Mac** that never built the project, downloaded through a browser so it carries the quarantine
   flag: with a notarized build it opens by double click; with an ad hoc one, the steps in `docs/MACOS.md` work.
3. **Notarization**: the first Developer ID run (`SA_CODESIGN_IDENTITY`, `SA_NOTARY_PROFILE`) has not been done. Run it,
   then `spctl` and `stapler validate` as in section 3.
4. **The Android release APK** installed on a phone, over a debug build if one exists (it must be refused with a clear
   message, not half installed), and over an older release (it must update and keep the saves).
5. **Android on a phone**: pick the disc and the game pack through the document picker, import a mod `.zip` and a mods
   folder, start the game from Play, return to the launcher. Do this with the APK being released.
6. **An iPhone** with a free Apple ID: build, install, trust the profile, play past the menu; check it asks to be built again
   after 7 days. Check an iPad too.
7. **Rotation** on a phone and a foldable: the launcher turns with the device and keeps its page, scroll and typed text; on
   the iPhone, Play from upright must turn the game to landscape.
8. **A Windows PC and a Linux PC**: the launcher starts, finds the disc, builds, plays. **A Steam Deck** (and a Linux PC
   without a compiler) with the AppImage: LINUX.md "What to try on a real Steam Deck".
9. **The release notes** say what was tested and on which device, and that the game, a disc and any game pack come from
   the player.

## The Discord invite

The invite stands in one file only, `site/discord.html`. The README, the release notes, the website and the launcher link to that page
(`https://batinium.github.io/gta-sa-ps2-recompiled/discord.html`), which sends the browser on. When the invite stops working: make a new one in
Discord (*Invite people > Edit invite link > Expire after: Never, Max number of uses: No limit*), put it into both lines of that file and push to
`main`. Links in old releases and old launchers work again a few minutes later. The website has to be published before the first release that links to the page.
