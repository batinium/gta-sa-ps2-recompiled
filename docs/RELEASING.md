# Releasing

Notes for whoever cuts a release. Nothing here is needed to build or play the game. The project ships tools, never the
game: no disc, no code recompiled from one, no saves. A release is therefore a **launcher** per desktop platform, the
**Android app** (an APK without game code) and the **source**; the iPhone / iPad app and the Android game pack are always
made by the player from their own disc.

Uploading and publishing are manual steps. No script here pushes, tags or uploads anything.

0.1.0 ships the source and the Android APK only (with the FFmpeg and libdwarf sources): no dmg and no Windows or Linux
launcher folder, so sections 3 and 4 do not apply to it. Players start the launcher with the `Start setup` scripts.

## What a release contains

| Platform | Artifact | How it is made | What the player still does |
|---|---|---|---|
| macOS | `GTASALauncher-<version>.dmg` + `.sha256` | `tools/package_mac.py` | opens the launcher, gives it a disc; the game is built on their Mac |
| Windows | a folder to zip: `GTASALauncher.exe` + `source/` | `tools/build.py --launcher --bundle-source` | installs Python 3, gives the launcher a disc |
| Linux | a folder to zip: `GTASALauncher` + `source/` | the same, on Linux | installs the packages the launcher asks for, gives it a disc |
| Android | `GTASARecompiled-release.apk` (optionally `.aab`) | `tools/android.py build --release` | installs it, makes the game pack from their disc on a computer |
| iPhone / iPad | none | `tools/ios.py` (docs/IOS.md) | builds it themselves on a Mac with Xcode and their own Apple ID |
| Source | a git tag | `git tag` | everything above, from a clone |

## 1. Version bump

The version is one line in `VERSION` (`0.1.0`). Everything else reads it: the launcher (`--self-test` prints it, the
update check compares against it, the Windows exe's version information), the dmg's file name, the Android `versionName`
(and `versionCode`, derived as `major * 10000 + minor * 100 + patch`), and the bug-capture header of the game.

1. Edit `VERSION`; keep the three-number form (`0.2.0`). A pre-release is a GitHub pre-release, not a suffix here: the
   update check ignores pre-releases unless the player turned them on.
2. Look through `README.md`, `docs/MACOS.md`, `docs/ANDROID.md` and `docs/IOS.md` for status sentences ("early test
   build", what was tested on which device) and make them say what is true for this release.
3. Commit as its own change (`release: 0.2.0`), tag it (`git tag -a v0.2.0`) once the checks below pass. The update check
   asks GitHub for `releases/latest` of the owner and repository constants in `src/util/update_check.h`
   (`update::kRepoOwner`, `kRepoName`); change them there if the repository moves.
4. Publish the GitHub release for the tag (a draft or pre-release is not offered) and list the **checksum of the source
   tarball** in it (next section).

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

A line that names another file after the digest (`sha256: ... app.dmg`) is that file's, not the tarball's. Or attach a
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
| `python3 tools/check_docs.py` | every relative Markdown link and every `path/file.ext` mention in the docs points at something that exists |
| `python3 tools/check_platform_rules.py` | the platform rules (`docs/PLATFORM_RULES.md`): gameplay stays in `src/`, platform folders stay thin shims |
| `python3 tools/deploy_check.py` | `tools/deploy.py` (build folder into `build/play_release`, `.prev_` copies, `build_info.json` always copied, the exe the launcher runs per `launcher_state.json` updated and verified by sha1) on fake folders |
| `python3 tools/doctor.py` | this machine can build the game (compiler, CMake, disk space, Python); also runs the platform rules |
| `GTASALauncher --self-test` | the launcher's own checks: repository, tools, disc check, the packaging guard, renderer and fonts offscreen |
| `python3 tools/launcher_touch_check.py` | the phone layout: a drag scrolls and flicks, a tap opens a tab or a mod, the keyboard makes room, Home's cards fit every size |
| `python3 tools/launcher_mods_touch_check.py` | the phone's Mods page driven by a scripted finger: install, switch, remove, with results read from disk |
| `python3 tools/launcher_mods_mobile_check.py` | the phone's Mods page at 360 dp: one search row, the filter / ... panels, packs as group rows (one switch for all parts), 48 dp targets, the list keeps its place after a mod's page |
| `python3 tools/launcher_mod_profiles_check.py` | the desktop Mods page's profile bar clicked in a real run: New, Switch, Undo, Save, Rename, Delete, Export, Import, with results read from disk |
| `python3 tools/launcher_rotate_check.py` | turning and resizing: portrait, landscape, tablet, fold open and closed; the frame of a change equals the settled picture, nothing is lost |
| `python3 tools/launcher_render_check.py` | the renderers: the offscreen picture is deterministic at any size; the Vulkan renderer compiles for Android, the Metal one for the iOS SDKs |
| `python3 tools/launcher_sdl3_check.py` | the SDL3 backend draws the same pictures as the native one, builds without warnings, and the phone files compile for Android and iOS |
| `python3 tools/pack_status_check.py` | the game pack's status, import and refusals on generated packs (streaming inflater included) |
| `python3 tools/mods_parity_check.py` | the launcher's C++ mod installer gives the same answers and folder trees as `tools/mods.py` |
| `python3 tools/saves_native_check.py` | the launcher's C++ saves code: import (raw save, folder, zip, .psu, .max when real samples are at `SA_MAX_SAMPLES`, memory card image), export (the card as a zip or a memory card image, one save as a zip or .psu; the card image is read back by `tools/ps2card_parse.py`), backup and restore on scratch folders; `tools/backup.py` reads the same backups |
| `python3 tools/saves_launcher_check.py` | the Saves page's import, per-save export and memory card image buttons in the real launcher (a screenshot run) |
| `python3 tools/mod_install_check.py` | the phone mod installer: zip slip, links, size limits, layouts, enable / disable, remove |
| `python3 tools/ios_launcher_check.py [--run --disc ISO]` | the launcher as the iOS static library builds and exports only its two C entry points; with `--run` it starts in a throwaway simulator, finds the disc and hands over |
| `python3 tools/android.py launcher-check` | `libsa_launcher.so` compiles and links for arm64 with the NDK |
| `python3 tools/android.py device-check` / `mods-check` / `touch-check` | the Android device check's verdicts, the mod installer and the touch layout, on the computer's JVM and compiler |
| `python3 tools/touch_check.py` | the on-screen touch controls' core: layout, hit test and state machine |
| `python3 tools/menu_touch_check.py`, `ui_theme_check.py`, `ui_prompts_check.py`, `unified_menu_check.py`, `menu_fit_check.py` | the overlay menus' touch rules, text-size rule, navigation and layout (docs/UX_MENUS.md) |
| `python3 tools/profile_check.py`, `profiles_check.py` | the performance profile pick, and settings profiles (migration, save / load, import / export) |
| `python3 tools/update_check.py` | the update check on canned release JSON (version order, every kind of answer, the daily schedule) and the updater's rules: SHA-256, the checksum line, URL and archive checks, the protected list, the swap and rollback on temp folders |
| `python3 tools/update_job_check.py` | the updater's real work (curl, tar, git, the swap) against a loopback server that plays GitHub: good update, wrong or missing checksum, unsafe archives, other hosts, rate limit, Latest main |
| `python3 tools/movie_check.py` (needs the game) | the boot movies decode and draw |
| `python3 tools/mapmenu_check.py`, `driveby_check.py`, `sniper_check.py`, `radar_gang_check.py`, `hud_bigtext_check.py`, `idlecam_check.py`, `popwatch_check.py` (need the game) | hidden-run checks of one feature each, named in the file's header |
| `python3 tools/save_load_check.py --exe build/sa --save "<mc0>/BASLUS-20946GTA50000/<slot>.b"` (needs the game and a PS2 save) | a real PS2 memory-card save loads and runs at the cap: <= 1.3 flips per game frame, >= 85 % of the cap (a misread save re-runs the loading box three times a frame) |
| `python3 tools/camtrace_check.py FILE.csv` | not a gate: reads a camera trace for a shaking camera |

The mod and touch checks use only scratch folders. Nothing opens a window; the game checks run it hidden.

### The merge gates (one command)

`sh tools/hooks/pre-merge-gates.sh` runs the fast, game-free gates in parallel and prints one line per gate (the output of
a failing one). `--list` names them; `SA_GATES_SKIP="unittest shaders"` leaves some out, `SA_GATES_ONLY="docs i18n"` runs
only those. `python3 tools/install_hooks.py <checkout>` installs it as the pre-commit and pre-merge-commit hook. Run it
before every release step; all ten must pass:

| Gate | Command | What it proves |
|---|---|---|
| duplicates | `tools/check_duplicates.py` | no new clone of existing code, no new copy of a helper, no hard-coded game address outside the address headers (`docs/HELPERS.md`) |
| platform_rules | `tools/check_platform_rules.py` | the platform rules (above) |
| docs | `tools/check_docs.py` | every link and file mention in the docs exists |
| offline_setup | `tools/gen_offline_setup.py --check` | the Manual setup manifest (what the project downloads) is current |
| i18n | `tools/i18n.py check` | the launcher's translations have every key, with matching placeholders |
| unittest | `python3 -m unittest discover -s tests/tools` | the Python tools' unit tests |
| old_python | `tools/py_compat_check.py` | the tools run on the oldest Python `start.sh` accepts (macOS' own) |
| env_switches | `tools/env_switch_check.py` | every environment switch is read through `src/util/env.h` with its documented rule |
| new_functions | `tools/new_function_check.py` | a change adds no function, constant or address that already exists elsewhere |
| shaders | `tools/shaderc.py --check` | every shader compiles to SPIR-V and Metal (skipped without the compilers) |

### Checks added since 2026-11-24

All run without a window. Headless ones build a small C++ test with the computer's compiler (no game, no disc); "hidden"
ones start the game hidden and need a built game and your own disc.

| Command | What it proves |
|---|---|
| `tools/hotreload_check.py` (headless), `tools/hotreload_live.py` (hidden) | data mods (handling, weapon, ped stats) are read again while playing; which file kinds reload live |
| `tools/pad_nav_check.py`, `tools/keymap_check.py`, `tools/modkeys_check.py`, `tools/modkeys_live.py` | the one pad navigation layer, the keyboard map's rules, the keys a mod claims in `mod.ini` |
| `tools/menu_deadend_check.py`, `tools/overlay_exits_check.py`, `tools/overlay_exits_live.py`, `tools/menu_ux_live.py` | no menu page without a way out by touch or controller; menu layouts at desktop and phone sizes (only `overlay_exits_check.py` runs without a game: the others talk to a running hidden one) |
| `tools/f2_layout_check.py`, `tools/menu_fit_check.py`, `tools/ui_audit.py` | every setting has a place in the F2 layout; menu rows fit; no clipped text or empty help |
| `tools/modmgr_meta_check.py`, `modmgr_category_check.py`, `modmgr_detail_check.py`, `modmgr_group_check.py`, `modmgr_verdict_check.py`, `modsettings_check.py`, `modprofiles_check.py`, `mod_meta_check.py` | the mod manager: categories, "what it does" page, pack groups, verdict chips, per-mod settings, profiles (the launcher's C++ model against `tools/mod_profiles.py`) |
| `tools/mods_phase2_live.py`, `modplaces_live.py`, `modplaces_groups_live.py`, `mods_hotswap_check.py`, `mods_livemove_check.py` | packs, in-game profiles and per-mod settings; the Mod places page; car mods turned on and off while playing |
| `tools/datafiles_check.py`, `tools/datafiles_live.py`, `tools/cleo_memshim_check.py`, `tools/cleo_memshim_live.py`, `tools/lua_hud_check.py`, `tools/lua_api05_live.py` | PC data files a mod ships, the CLEO memory shim, the Lua HUD and Lua API 0.5 |
| `tools/framegen_pace_check.py`, `metalfx_framegen_check.py`, `interp_pair_check.py`, `framegen_check.py`, `motion_check.py`, `jitter_check.py` | frame generation pacing and pairing, MetalFX, the temporal upscaler's motion vectors and jitter sign (`docs/UPSCALING.md`) |
| `tools/guest_bounds_check.py`, `env_override_check.py`, `env_switch_check.py`, `carlogic_check.py`, `mousecap_check.py` | guest memory bounds never wrap, `env.txt` overrides, the environment rules, car logic, mouse capture |
| `tools/launcher_disc_check.py`, `launcher_graphics_check.py`, `launcher_media_check.py`, `launcher_mobile_page_check.py`, `launcher_offline_check.py`, `launcher_report_check.py`, `launcher_tasklog_check.py` | the launcher's disc, Graphics, Media, Mobile, Manual setup, Report and task-log pages, headless |
| `tools/debug_bundle_check.py`, `debug_platform_check.py`, `check_inputs_hash.py`, `android_tools_check.py` | the debug bundle and device report, the game input hash and the doctor's stale answer, the Android tools without a phone |
| `tools/aimbar_check.py`, `camfeel_check.py`, `dbgoverlay_check.py`, `glyphs_check.py`, `game_rotate_check.py`, `mem_soak.py` | hidden: the aim health bar, the mouse camera's feel, the F3 overlay pages, button prompts, live window rotation, memory plateau |
| `tools/hudplace_check.py`, `overlaymath_check.py`, `pad_assign_check.py`, `toolkeys_check.py`, `wheel_decode_check.py`, `ped_pose_check.py`, `sfxmod_remap_check.py` | headless: HUD block and minimap corners, the F3 target pick, which controller is player 1 / 2, the tool keys and menu input lock, the mouse wheel decode, PC ped posing, PC to console sound numbering |
| `tools/perf_check.py`, `upscale_check.py`, `framegen_window_check.py`, `heathaze_check.py`, `weaponwheel_check.py`, `rig_gamethread_check.py`, `toolkeys_live.py`, `touch_menus_live.py`, `unified_menu_live.py` | hidden (`framegen_window_check.py` opens a window): render time against this machine's baseline, every upscaler, windowed frame generation, the heat haze, the weapon wheel, the debug rig on the game thread, the tool keys, touch in the menus, the unified menu |
| `tools/cooling_check.py` | headless: the rules of "30 fps when hot" on Android |
| `tools/register_split_check.py DIR_A DIR_B` | two trees of generated code register the same functions (after a regeneration) |

Before tagging, also look at the tree itself: `git ls-files` must hold no disc image, executable, generated code, media of
the game, keystore, package or `.env`; a search of it for tokens, e-mail addresses, absolute home paths and internal
host names must come back empty (apart from upstream author headers in `third_party/`).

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

Zip `build/launcher-dist/`. Run `GTASALauncher --self-test` from the unzipped copy first (it checks the packaging guard
on the copy of the source too). The Windows exe is not code signed here, so SmartScreen will warn; say so in the release
notes. Do section 7 on each package before it is published.

## 5. Android

```sh
python3 tools/android.py doctor                       # everything the build needs; `setup --accept-licenses` installs what is missing
python3 tools/android.py keygen --auto                # once: the release key, outside the repository, password in the Keychain
python3 tools/android.py key-backup --to /Volumes/STICK/gta-sa-key     # back it up now (a lost key cannot be replaced)
python3 tools/android.py build --release [--aab]      # build/android/out/GTASARecompiled-release.apk
```

The first build compiles the NDK libraries and FFmpeg for arm64 (a few minutes once the dependencies are fetched);
later ones only what changed. The build refuses to ship generated code: it scans `libmain.so` and stops if any is in it.
`build --release` never creates a key and stops when there is none; `--allow-debug-key` signs with the debug key and the
version name ends in `-debugsigned`: never publish that one.

Everything is pinned (`tools/android_pins.py`: sources by commit, Gradle and FFmpeg by SHA-256; `python3
tools/android_pins.py --check` compares the tags with the commits). `python3 tools/deps.py fetch DIR --platform android` +
`SA_DEPS_DIR=DIR SA_OFFLINE=1` builds without a network (`docs/ANDROID.md` "Pins, and building offline").

Check the APK before it goes out (`build-tools` of the SDK):

```sh
apksigner verify --print-certs -v build/android/out/GTASARecompiled-release.apk   # signer = the release key, not "Android Debug"
aapt2 dump badging build/android/out/GTASARecompiled-release.apk | head -3       # versionName without -debugsigned, minSdk 29, targetSdk 35
zipalign -c -P 16 -v 4 build/android/out/GTASARecompiled-release.apk | tail -1   # alignment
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
8. **A Windows PC and a Linux PC**: the launcher starts, finds the disc, builds, plays.
9. **The release notes** say what was tested and on which device, and that the game, a disc and any game pack come from
   the player.
