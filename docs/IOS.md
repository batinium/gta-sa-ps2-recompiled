# iOS and iPadOS

A personal build of the game for an iPad or iPhone: the same source, SDL3 platform layer, Metal renderer and
recompiled game code as the macOS build, as an app you build on your own Mac from your own disc and install on your
own device with your own Apple ID. Everything iOS-only is in `src/ios/` or marked `[ios]` and guarded by `SA_IOS`; the
other builds are unchanged.

Status: **early build**. It has been run on iPhone and iPad, but far less than the Mac game; "What is verified" at the
end has the details of the checks.

## What the app is, and why it is personal

iOS runs only code that is signed together with the app: nothing can be added to an installed app (as Android's game pack is,
`docs/ANDROID.md`), and nothing unsigned runs. So the code recompiled from your
disc is a library inside the app (the game pack, below), and the app is signed with your certificate on your Mac. That makes the
app itself personal, like the desktop build in `build/`:

- **Never share the `.app` or the personal `.ipa`, never upload them.** They contain code recompiled from your disc. Someone else gets
  the game by making their own copy from their own disc: `docs/SIDELOAD.md` lists the steps.
- **No disc data inside it.** The app asks for your disc image and reads it in place; nothing from the disc is copied
  into the bundle or the repository.
- Nothing about you is stored in the repository: your team, certificate and device live in `build/ios/local.json`
  (gitignored, this Mac only).

## The game pack: shell app + `Frameworks/`

The shared form for every game: a **shell** (the app with the runtime and no game code, which may be given to anyone) and a **game
pack** (the code recompiled from a player's own disc, which may not). The pack goes into the shell on the player's computer, and the
sideload tool signs the whole afterwards. San Andreas, Bully and GTA Stories are all built this way.

One game is one framework, `RecompGame_<id>.framework` (`<id>`: `sa`, `bully`, `vcs`, `lcs`), for iOS arm64.
Its executable is `RecompGame_<id>`, with install name `@rpath/RecompGame_<id>.framework/RecompGame_<id>`. It exports:

| Symbol | What it is |
|---|---|
| `recomp_game_stamp` | a C string: `recomp-game-pack format=1 abi=<n> headers=<16 hex digits> game=<id>`, and for a game whose tables the recompiler moves (San Andreas) ` layout=<16 hex digits>` |
| `g_ps2RecompiledFunctionTable`, `...TableBase`, `...TableEnd`, `...TableSlotCount` | the generated function table (`ps2_runtime.h`) |
| San Andreas: `sa_pack_info` | the code overlays, with Android's entry point (`src/android/pack_abi.h`) |
| Bully: `bully_pack_overlay_function` | the same (`pack_abi.h`) |

The runtime's own symbols are left undefined and are found in the app's executable when the library is loaded
(`-undefined dynamic_lookup`).

**Pack file**, `<any name>.iospack`: a zip with two files at its top, `pack.json` and the library.

```json
{"format": 1, "container": "framework-v1", "platform": "ios", "arch": "arm64", "min_os": "16.0", "game": "vcs", "library": "librecomp_game_vcs.dylib",
 "abi": 2, "headers": "0123456789abcdef", "size": 123, "sha256": "...", "made": 1766300000}
```

**Shell**: its `Info.plist` has the dictionary `RecompGamePack` = `format` (1), `container` (`framework-v1`), `abi` (number), `headers` (string), `layout` (string, San Andreas) and `games` (the ids it
can run). To put a pack in: `format`, `abi` and `layout` must be equal (`layout` missing on both sides is equal), and `game` one of `games`; `size` and `sha256` must match the library. A
different `headers` is only a warning. The pack's device architecture, install name, minimum OS and library digest are checked.
When a pack needs a newer iOS version, the new app's minimum is raised to that version. The source shell stays unchanged.
The library and its bundle metadata are placed in `Payload/<App>.app/Frameworks/RecompGame_<id>.framework/`. One framework
per game lets Stories contain either or both games. **Sign after that**, with the frameworks signed before the app by the same
team. The output is an unsigned .ipa for your sideload tool. Installing over the same app preserves its data. Keep the original
app installed to retain saves.

Earlier shells and packs that used bare dylibs are refused. Obtain a framework-v1 shell and rebuild the pack from your own
converted code with the same version. A pack cannot be added to an already installed app. After signing and installing, choose
the disc in the app's Files picker. Real-device loading and play of the framework form still require verification.

**The memory right.** The shell's program carries an ad-hoc signature (`codesign -s -`: no identity, no key, nothing personal) that asks
for `com.apple.developer.kernel.increased-memory-limit` and nothing else. The app around it stays unsigned. A sideload tool replaces that
signature with the player's own; SideStore users report that the right is kept only when the program asks for it itself (read in their
issue list, not tried here). `tools/ios_ipa.py check` refuses a shell without it, with more in it, or signed by somebody.

**The oldest chip.** The app and the packs are compiled for the A9 (`-mcpu=apple-a9`, scheduled for newer ones): iPhones with iOS 16 start
at the A11, iPads at the A9. It was the M1 before, with instructions an iPhone with an A11 does not have. `python3 tools/ios_arch_check.py FILE`
(app, `.ipa`, pack) lists such instructions; `ios.py shell` runs it and writes no file when it finds one. Whether an A9 or A10 iPad
draws the game fast enough, or at all, has not been tried.

The app checks again at the start (`src/ios/game_pack.cpp`): the stamp, its `format`, `abi`, `game` and `layout`.

Commands (nothing is signed, installed or uploaded; `tools/ios_ipa.py` has the parts that need no Mac):

| Command | Writes |
|---|---|
| `python3 tools/ios.py shell`, with `--game bully` for Bully; `python3 games/stories/tools/ios.py shell` | the shell as an unsigned `.ipa`. Refused, and no file written, when it finds a library, a pack's stamp, recompiled functions, a disc's file, a signature or this computer's folder names in the app |
| `python3 tools/ios.py pack [--game bully]`, `python3 games/stories/tools/ios.py pack --game vcs` | a player's own pack, built with Xcode |
| `python3 games/stories/tools/ios.py ipa`, `python3 tools/ios.py ipa` | the player's own app with the game inside as an unsigned `.ipa`, for a sideload tool that signs it. Never share it |
| `python3 tools/ios_ipa.py check FILE.ipa` | says whether a file is a clean shell |
| `python3 tools/ios_pack.py build sa` (or `bully`, `vcs`, `lcs`) | the player's own pack, on Windows, Linux or a Mac, without Xcode |
| `python3 tools/ios_pack.py insert SHELL.ipa lcs.iospack [vcs.iospack]` | a new, unsigned `.ipa`: the shell with the pack in it. The shell file stays as it is |
| `python3 tools/ios.py insert --shell SHELL.ipa --pack GAME.iospack [--pack OTHER.iospack]` | put existing packs in a new .ipa on Windows, Linux or a Mac. The launcher's **Choose code pack** uses this path. No disc or generated code is needed |
| `python3 tools/ios.py insert --shell SHELL.ipa [--game bully] DISC`, `python3 games/stories/tools/ios.py insert --shell SHELL.ipa [DISC ...]` | check the supplied disc, recompile when needed and put the pack into the shell. The launcher can also make a pack from your disc |
| `python3 tools/ios_pack.py info FILE` | what a pack or an `.ipa` holds |

Use `--out FILE.ipa` to name the output. Existing files are preserved unless you pass `--overwrite`. The source shell and packs
are never replaced. Sideload the new .ipa with your own signing tool, which must sign the embedded frameworks as well as the app.

**Without a Mac.** `tools/ios_pack.py` compiles the pack with plain LLVM: the llvm-mingw a Windows build downloads anyway, pinned, the same
version on every computer. Apple's licence ties the iOS SDK to Apple computers, so none of it is used: `tools/ios_pack_sdk/` has a small C
header set of our own and the few names of the system libraries, and the C++ headers are LLVM's. What a game's pack is made of is
`ios_pack.json` in the game's folder (San Andreas: `game/sa/`). Windows, Linux and a Mac make the same library, byte for byte; about a minute for Liberty City (24
threads), 11 MB as a pack and 38 MB unpacked. The app's interface number must be the same, so a pack lasts until the app says it needs
a new one. `python3 tools/ios_pack_check.py` checks putting a pack in; `--sdk` (a Mac with Xcode) compares the headers with the real SDK.

A game moves to this form with `RECOMP_PACK_*` and `recomp_ios_pack_library()` in its `ios.cmake` (`src/ios/app.cmake`) and
`PS2X_SPLIT_RUNTIME`, and an `ios_pack.json` that says what its pack is made of.

The start-up is the same for San Andreas and Bully (`src/ios/ios_main.mm`); what a game adds is in `src/ios/ios_game.h`. Without a pack the
launcher opens and Play says that the app has none.

## Requirements

- A Mac with Apple silicon, Xcode (27.2 tested) with the iOS platform installed, CMake 3.21+, Ninja, Python 3, git.
- An Apple ID signed in to Xcode (Xcode > Settings > Accounts). A free Personal Team works with limits (below); a paid
  Apple Developer Program membership removes them.
- An iPad or iPhone with a 64-bit Apple chip and iOS / iPadOS 16 or newer, paired with the Mac (connect it, unlock it,
  Trust), with **Developer Mode** on (Settings > Privacy & Security > Developer Mode; it appears after the first
  attempt to install a development app). Tested target: iPad Pro 13" (M4).
- The recompiled code from your disc: `python3 tools/build.py --game sa --recompile /path/to/sa.iso` makes
  `generated-sa/` (the same step as the desktop build; it runs on the Mac, never on the device).

## Building and installing

```sh
python3 tools/ios.py setup              # Xcode, your signing identity and team, a profile, the device; says what to fix
python3 tools/ios.py setup --provision  # once: lets Xcode create this app's provisioning profile (below)
python3 tools/ios.py build              # the app for a device, signed -> build/ios/out/GTASARecompiled.app
python3 tools/ios.py install            # onto the device (devicectl)
python3 tools/ios.py run --console      # start it and show its output here
```

The first build compiles the whole game for arm64 iOS (about 750 steps; the generated code is most of them; it takes
roughly 10 to 15 minutes on an M5 Pro Mac). Later builds compile only what changed. The build is a CMake / Ninja tree for the iOS
SDK (the app in `build/ios/runtime/device` or `sim`, the pack in `build/ios/sa/lib-device` or `lib-sim`); it is Release with ThinLTO (about 6% more frames than without on an iPad Pro M4; `python3 tools/ios.py build --no-lto` makes the old build without LTO in `build/ios/out-nolto`, and the simulator build never uses LTO). SDL3 is the release the
desktop build pins (`src/platform/CMakeLists.txt`), cloned once into `build/ios/deps/`. FFmpeg (the movies) is built
from the same pinned source release as on macOS, cross-built for the iOS SDK.

`python3 tools/ios.py build --opt quick` (the same as `--no-lto`) skips link-time optimisation: the build ends without the long
ThinLTO link, which is the right choice while trying changes, and the app is a little slower (see above). `--opt lto` is
the default and the build to play with. The two keep their own build folders (`device` / `device-nolto` at the end of their names), so switching back
and forth recompiles nothing that was built before. The generated code is compiled in many small files of about the same
size (the function table's registration and the VU1 code are split), so the compile step uses every core to its end.

The app's own code is compiled with the addresses the recompiler moved the game's tables to, read from the `generated-sa/` that goes
into the app (`tools/table_layout.py`, docs/ANDROID.md "The moved tables"). The build corrects an old CMake cache, checks the real
compile commands after configuring and stops when they differ. Apps built before this (0.1.0, 0.1.1) looked at the old places: build
again, nothing has to be recompiled from the disc.

`python3 tools/ios.py build --simulator` builds the same app for the iOS Simulator on this Mac (arm64; ad-hoc signed,
needs no Apple ID); `python3 tools/ios.py run --simulator` installs it in the booted simulator and starts it. The
simulator is for the launcher and the app's plumbing; the game needs a disc in the simulated device's app folder.

Signing (`tools/ios.py`): the app bundle is built by Ninja and then signed with `codesign` with your Apple Development
identity and a provisioning profile Xcode made for your team. `setup --provision` makes that profile with Xcode's own
automatic signing: it generates a one-file stub Xcode project with the app's bundle id
(`io.github.batinium.sarecomp.<your team id>`), your team and the entitlements below, and builds it once with
`xcodebuild -allowProvisioningUpdates`. That registers the app id (and the device) with your team, as building in Xcode
would; nothing is installed. Without it the team's wildcard profile is used when there is one (it can't carry the
memory entitlements).

### Free Apple ID or paid membership

| | Free (Personal Team) | Paid (Apple Developer Program) |
|---|---|---|
| The app keeps opening for | **7 days**, then build and install again (`tools/ios.py build && tools/ios.py install`; saves stay) | the profile's year |
| Apps / app ids | 3 apps on a device at once, 10 new app ids a week | no practical limit |
| Increased memory limit, extended address space | **no** | yes (`setup --provision` asks for both) |

With a free Apple ID the profile and the app **expire after 7 days**: the app stops opening and `build && install` again (saves
stay) makes it work for another week. A Mac with the
paid program signs for a year. Neither is a way to hand the app to anybody else: the profile names your own devices.

Re-installing over the app keeps its data (saves, settings, the picked disc). Deleting the app deletes them.

## The disc

The launcher (shown before the game) is the shared C++ launcher (below). It looks for a disc in this order: the one you
chose before, then a `.iso` or `.chd` in the app's Documents folder. The **Disc** card's choose button opens the system's document
picker (Files: On My iPad, iCloud Drive, a USB drive) and the image is **read in place**: the app keeps a security-scoped
bookmark to it (`Library/Application Support/GTASARecomp/disc.bookmark`) and finds it again at the next start, also after
the file was moved. Nothing is copied. To use a copy instead (a drive that is not always there), put the `.iso` into
the app's Documents folder with the Files app (4.5 GB more space used). The old UIKit launcher's **Forget this disc** and
**Copy a disc into the app** buttons are not in the new one; choosing another disc replaces the bookmark.

The launcher checks the image is the USA disc (`SLUS_209.46` on it); the game checks the executable's checksum again at
start. For development the disc can be pushed over the cable instead:

```sh
python3 tools/ios.py push-disc /path/to/sa.iso    # devicectl copy into the app's Documents
```

The whole image is memory-mapped (`src/disc/iso_image.cpp`), as on the desktop: file-backed, so it does not count
against the memory limit, but it needs 4.5 GB of address space. The app asks for the extended virtual addressing
entitlement when the profile allows it.

### A cut-off disc image

A copy of the disc that stopped half way (a transfer to the tablet that failed at 1.9 GB of 4.5 GB) still looks like the disc at
its front, so the game used to start and then stop with "error reading disk". The launcher now compares the file with the length
the disc's own header gives and says so: **This disc image is cut off: 1.9 GB of 4.5 GB**, tag *CUT OFF* on the Disc card, and the
automatic search for `Documents/*.iso` and `*.chd` never picks such a file as the disc. A cut-off file in the app's own Documents folder has a
**Delete this file** button (it asks twice: *Really delete it? This can't be undone.*); a file outside the app (a disc read in
place from Files) is never deleted from here, the card says to replace it or choose another. `docs/LAUNCHER.md` "A cut-off disc
image" has the rule, `tools/launcher_disc_check.py` the check.

### Leaving the game

The game and the launcher live in one process here, and the game's window and runtime cannot be started a second time in it, so
the game cannot hand the screen back to the launcher. Settings (the gear in the touch controls' top row) > **Game** ends with
**Quit the game (reopen the app to return to the launcher)**: it asks for a second tap, ends the game as a closed window does (run
log finished, settings already saved) and the app exits cleanly (`ios_main.mm`, `std::exit`). The next start shows the launcher.
**Customize screen** is the first page of the same list and has the button editor (*Move and resize buttons*). Every overlay screen has a Back / Close button and B / Circle / Start
(docs/CONTROLS.md "Leaving a screen"), so nothing needs a keyboard.

## Where the app keeps its files

All inside the app's container; the app bundle itself is read-only.

| What | Where | Visible in the Files app |
|---|---|---|
| The game's `sa.ini`, the launcher's `launcher.ini`, `env.txt`, `logs/game.log` (and `game.previous.log`), reports, screenshots | `Documents/` | yes: On My iPad > GTA SA Recomp |
| A disc copied into the app or pushed with `push-disc` | `Documents/*.iso`, `*.chd` | yes |
| Mods (experimental; the launcher's Mods page installs them, or copy a mod folder in; its inbox is `Documents/mods/_install`) | `Documents/mods/` | yes |
| Saves (memory cards: `SA/mc0/BASLUS-20946GTA50000/`), caches, the disc bookmark | `Library/Application Support/GTASARecomp/` | no: the launcher's Saves page imports and exports them (`docs/SAVES.md`) |

`Documents/env.txt` (one `NAME=value` a line, `#` comments) sets the game's environment switches for the next start,
as on Android: for example `SA_SKIP_MOVIES=1`, or
`SA_IOS_DISC=sa.iso` (a path, or a name in Documents: start the game without the launcher; tests).

## The launcher

The screen shown before the game is not UIKit any more: it is the launcher of `launcher/` (docs/LAUNCHER.md "In an app"),
the same screens, touch layout and Mods page as the other platforms, with the phone's capabilities plus `Caps::ios` (the
game's pack is inside the app, so there is none to import: iOS cannot load code that was not signed with the app). It is built as
a static library (`sa_launcher`: SDL3 backend, Metal on the window's `CAMetalLayer`, the bundled font) and linked into the
app by `src/ios/ios.cmake`. The Objective-C side is `src/ios/ios_launcher.mm` (about 150 lines): the document picker (SDL has
no file dialog on iOS), the picked disc's bookmark, and the hand-over. Play ends the launcher's loop, which frees its window
and its Metal objects, and `ios_main.mm` goes on into the game in the same process, which makes its own window.

`tools/ios.py build --legacy-launcher` builds the old UIKit launcher (`ios_launcher_legacy.mm`, `ios_mods.mm`; the compile
flag is `SA_IOS_LEGACY_LAUNCHER`) in the same tree, until the new one has been tried on a device; then those files and the flag
are deleted (PLATFORM_RULES.md rule 7). Not carried over: the memory line the old screen showed (the log still records it).
The new launcher turns with the phone (below, "Orientations").

`python3 tools/ios_launcher_check.py [--run --disc ISO --tap X,Y@S]` builds the library and a small test host
(`tests/ios_launcher_host`, the app's shim files without the game) for the simulator SDK, checks the library exports only its
entry point, and with `--run` runs the host in a throwaway simulator device (headless: no Simulator window), screenshots the
launcher, can tap Play and reads the log, then deletes the device.

## Memory

iOS ends an app that uses more memory than the system allows it (jetsam), without a crash report from the app. The
limit depends on the device and what else runs; `os_proc_available_memory()` gives what is left. The log's first lines
record it (`[ios] memory available to the app: ... MB`). With a paid team the app is signed
with `com.apple.developer.kernel.increased-memory-limit`, which raises the limit on devices with more memory; a free team
can't have it. The game's own footprint on the desktop is well under 2 GB; whether it stays under a phone's limit is
not measured yet.

## Controls

- **Controllers** (first choice): any controller iOS supports (MFi, Xbox Wireless, DualShock 4 / DualSense, Switch
  Pro), through SDL's GameController support - the same bindings as the desktop (`docs/CONTROLS.md`). Pair it in the
  device's Bluetooth settings.
- **Keyboard and mouse / trackpad** (Magic Keyboard, Bluetooth): through SDL, as on the desktop (F2 settings and the
  other keys work there).
- **On-screen controls**: the shared touch controls (`src/platform/touch`, the same layout and editor as Android;
  `docs/CONTROLS.md`), fed from SDL's finger events and laid out inside the screen's safe area. In Auto mode they hide
  while a real controller is connected. F2 > Customize screen has the button editor, size, opacity and style, F2 > Controls the mode, the camera
  drag and the gestures. On an iPad the **Tablet** screen class is used (4:3): the controls sit in the bars beside
  the 4:3 picture where they fit, at the same physical size as on a phone (UI coordinates are points there, about 1/132
  inch on an iPad Pro); in Split View or Slide Over the window's shape picks the class (a narrow window: Upright or
  Small screen) and the layout re-flows as the window is resized. The layout editor works by touch alone.

## Audio and movies

Sound goes through SDL's Core Audio output (the audio session is "playback": it plays with the silent switch on). The
boot movies are decoded with FFmpeg built for iOS (the macOS recipe); `SA_SKIP_MOVIES=1` in `env.txt` (or Settings >
General > Start-up > Skip splash videos) skips them. Gameplay recording (`docs/RECORDING.md`) uses the system's encoder there, as on
macOS; the ffmpeg-program encoder does not exist on iOS.

## Display

Full screen, no status bar; the game turns every way (see "Orientations"; the picture sits at the top of an upright screen with the touch controls under it, docs/CONTROLS.md "Turning the device"); the home indicator is hidden
until the first swipe from the bottom edge (a second swipe goes home). Metal draws at the screen's native resolution; the internal resolution and
the rest of F2 > Display work as on the desktop. iOS always presents in step with the display, so the vertical
sync setting's Off has no effect there.

**MetalFX.** The in-game settings (F2, also on the touch screen) list Display > Upscaling "Upscaler" with MetalFX (iOS 16 or later) and
MetalFX temporal, and Display > Frame generation = MetalFX 2x (iOS 26 or later; locked with the reason on an older system).
The code is the Mac's (docs/UPSCALING.md "MetalFX Frame Generation"); MetalFX temporal plus 2x generated
frames is a high GPU load on a tablet or phone (try Render resolution 50-67 % first); frame generation turns itself off,
with a message, when the GPU cannot keep up.

## Orientations

The **launcher** turns every way: an iPhone upright and on either side, an iPad all four (`UISupportedInterfaceOrientations`
and `~ipad` in `src/ios/Info.plist.in`, `SDL_HINT_ORIENTATIONS` in `ios_main.mm`). A turn is a new window size for SDL; the
launcher lays out for it in the same frame, its Metal layer takes the new drawable size at that frame, and scrolled lists,
sheets, dialogs and a focused text field stay as they were (docs/LAUNCHER.md "Turning and resizing").

The **game** turns too: the window's size changes, the renderer's swapchain, the picture's letterbox, the HUD, the menus and the
touch controls follow it in the same frame (docs/CONTROLS.md "Turning the device"). Nothing gates it any more (`kGameLandscapeOnly`
and `sa_ios::requestLandscape` are gone); *F2 > Display > Window > Orientation* (also the launcher's Settings > Playing) keeps it upright or on
its side for a player who wants that (`src/platform/orientation.cpp`, `src/ios/ios_orientation.mm`; *Landscape* is the default since 0.1.3, *Auto* turns with the device). iPad multitasking (Split View, Slide Over, Stage Manager windows) resizes the app at any
moment through the same path, so the app is no longer marked `UIRequiresFullScreen` (`SA_IOS_MULTITASKING`, on by default in
`src/ios/ios.cmake`; `-DSA_IOS_MULTITASKING=OFF` brings the full-screen mark back).

Checked here: the plist and the two shim files compile for the simulator SDK, and the launcher's turning is run headless on a
computer (`tools/launcher_rotate_check.py`). The game's live resize is checked on a computer
(`tools/game_rotate_check.py`).

## For the launcher: the `tools/ios.py` command line

The desktop launcher's Mobile page (and scripts) can drive the iOS build through these commands; each exits 0 on
success and non-zero on failure, and with `--progress json` prints one `@sa {...}` JSON line per event on stdout (the
same protocol as `tools/android.py` and `tools/build.py`):

| Command | Does | Events (`--progress json`) |
|---|---|---|
| `setup [--provision] [--team T] [--bundle-id B] [--device D]` | checks Xcode, identity, profile, device, generated code; writes `build/ios/local.json` | `stage` ("setup", "provision"), then `result: "ok"` with `team`, `bundle_id`, `device`, or `result: "problems"` with `problems: [text...]` (exit 1) |
| `build [--simulator] [--generated DIR] [--no-sign]` | configure, compile, package, sign | `stage`: "configure", "build", "package", "sign"; `result: "ok"` with `path`, `size` |
| `install [--device D]` | devicectl install of `build/ios/out/GTASARecompiled.app` | `stage: "install"`, `result: "ok"` with `device` |
| `run [--console] [--simulator] [--device D]` | starts the app (device: devicectl; simulator: simctl) | none (the command's own output) |
| `log [--follow] [--device D]` | copies `Documents/logs/game.log` off the device and prints it | none |
| `push-disc ISO [--device D]` | copies a disc image into the app's Documents | `stage: "push"` |
| `devices [--json] [--simulators]` | the iPhones / iPads Xcode knows (simulators only with `--simulators`) | `result: "ok"` with `devices: [{id, udid, name, model, os, kind: "physical"\|"simulator", state, why, paired}]`; `--json` prints just the list. `state` is `ready`, `available`, `offline` or `unpaired` (a simulator: `ready` or `available`); `why` says in words what to do |

Errors are `{"error": code, "message": text, "log": path or null}`, with `code` one of `no_xcode`, `no_ios_sdk`,
`not_set_up`, `no_profile`, `provision_failed`, `no_device`, `many_devices`, `no_generated_code`, `no_app`,
`configure_failed`, a build failure class from `tools/toolchain.py` (`build_failure`), `not_macos` or `ios_failed`.
Choosing the device: `--device ID|NAME` is accepted by every command that targets a device. Without it, the one physical
device is used; with several, a device chosen earlier with `python3 tools/phone.py select --platform ios --id ID` (kept
in `device-selection.json` in the data home; `selected --json` reads it) or else the command stops with `many_devices` and a list.
Simulators are never picked on their own (naming one for a device command says it is a simulator; use `--simulator`).
The launcher should run `setup` first and show its `problems`, offer `setup --provision` as an explicit step (it changes
the team's registered app ids and devices), then `build` and `install`.

## What is verified

- The app builds for devices (arm64) and the iOS Simulator (arm64) with the game linked in (about 110 MB), signed with
  an Apple Development identity and the team's wildcard profile; `codesign --verify --strict` passes.
- On an iPad Pro 13" (M4, iPadOS 26.6, 16 GB): installs with `tools/ios.py install`, the launcher finds a disc pushed
  with `push-disc`, the game boots on the M4 GPU through Metal, plays the boot movies and reaches the memory card check
  and the menu; still running after more than three minutes. The system reported about 5.1 GB of memory available to
  the app at start (without the increased-memory-limit entitlement).
- The shared launcher builds for the simulator (library plus test host, `tools/ios_launcher_check.py`), draws Home on Metal in an
  iPhone 17 Pro simulator with a disc found in place and verified, and a tap on Play hands over (the host's window afterwards
  works).
- With the game as a pack (2026-12-21), San Andreas and Bully start in an iPhone 17 Pro simulator (iOS 26): the app loads a pack made by
  `tools/ios_pack.py`, starts a new game and draws the first scenes. The simulator says nothing about speed.
- Not tried yet: the app and pack of this form on a real device, installed with Xcode or with a sideload tool. The iPad results above are
  from the app before the split.
- Mods: the shared installer passes its desktop test (`tools/mod_install_check.py`).
- Frame rate and peak memory differ between devices; no figures are promised.

Note: `tools/ios.py run` starts the app fresh (`--terminate-existing` ends a copy that is running, which then looks
like a crash on the device), and ending `run --console` (Ctrl-C) ends the app too.

- Settings profiles and the update check: the game's F2 Profiles page works in the app (data in Documents; export / import through `profile-exports` / `profile-imports`, reachable from the Files app when file sharing is on). An update banner is designed (one HTTPS GET with `URLSession`, the shared `update::evaluate`, the release page opened with `UIApplication open`) and not built; see docs/LAUNCHER.md "Update check".
