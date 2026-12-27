# Android

A build of the game for arm64 Android phones with Vulkan 1.3 (installs from Android 10; most phones need Android 13 or
newer for Vulkan 1.3, see "Which Android versions"): the same source, SDL3
platform layer, Vulkan renderer and recompiled game code as the desktop build, as an APK with a launcher and on-screen
touch controls. Build the **game pack** from your own disc on the phone, or prepare it on a computer and import it into the app. Everything Android-only is marked `[android]` in the code and guarded by `__ANDROID__`; the
desktop builds are unchanged.

**Updating to v0.1.3.** Install the standalone San Andreas APK over your current copy. If the app asks for a new game pack, rebuild it from your disc. The pack contains no saves.

**Moving to DiscTailor later.** The shared app uses separate storage. In San Andreas, choose **Saves > Export my saves (zip)** and keep the ZIP outside the app. When DiscTailor is released, follow the transfer guide in this repository and check that you can load a known save before removing San Andreas.

Status: **early build**, run far less than the desktop game. **We test on one phone, with a Snapdragon 8 Elite Gen 5**;
[which phones are tested](#tested-phones) has the list and what is not supported. "What is verified" below lists what the
automated checks cover.

## One app project, three games

`android/app` and `tools/android.py` build the apps of San Andreas, Bully and GTA Stories. This page names San Andreas' files; for Bully every command takes
`--game bully` (GTA Stories is below the table):

| | San Andreas | Bully (`--game bully`) |
|---|---|---|
| Application id | `io.github.batinium.sarecomp` | `io.github.batinium.bullyrecomp` |
| Version | `VERSION` | `VERSION.txt` |
| Built in | `build/android` (or the data home) | `build/bully/android` |
| The app | `GTASARecompiled-debug.apk` | `BullyRecompiled-debug.apk` |
| The game pack | `GTASARecompiled-pack.sapack`, `libsa_game.so` | `BullyRecompiled-pack.bullypack`, `libbully_game.so` |
| Settings in the app's folder | `sa.ini` | `userdata/settings.json` |
| The pack is made | on a computer or on the phone | on a computer or on the phone |

The names and the list of what an app has (`features`) are in `tools/games/<game>.json` under `phone`; Python reads them through
`tools/app_ids.py`, Gradle directly (`-PrecompGame`), Java as `BuildConfig` fields, the launcher from the game's descriptor
(`launcher/core/game.h`). In C++ a game fills `src/android/android_game.h`: San Andreas in `src/android/android_game_sa.cpp`, Bully in
`android_game.cpp` with `android.cmake`. Without the feature `phone_build` the app has no builder, no service for
one and none of the permissions only that needs (`android/app/src/nophonebuild`), and its Game pack step says to make the pack on a
computer; all three games have it. GTA Stories (`ANDROID.md`) is one app for two cities: the title is
chosen on Play, and each has its own disc, pack, folder and saves (`titles` in its `phone` block, `Title` in `launcher/core/game.h`;
`--title` of `tools/android.py`). A game's own Java, when it needs any, is a class `GamePart` in the folder `phone.java` names (the
empty one: `android/app/src/nopart`). `phone_feel` gives an app aiming by the gyroscope and vibration of the phone itself.

The apps can be on one phone together. They share nothing there: each has its own folder, saves and pack, and refuses the other's pack.

## What the APK contains, and what it does not

- `libmain.so`: SDL3, the PS2Recomp runtime, the Vulkan renderer, the platform layer, this project's code (`src/game`,
  which reaches the game only through its addresses) and FFmpeg. **No code from any disc**: nothing from
  `generated-sa/`, no VU1 microcode, no overlays, no function table. The build stops if it finds any
  (`tools/android.py`'s check of the library).
- `libsmoke.so`: a graphics test (Vulkan, the presenter, Dear ImGui, the touch controls and a gamepad) that runs
  without the game.
- `libsa_launcher.so`: the launcher, the same C++ program as the desktop's (`launcher/`) on SDL3 with a Vulkan renderer,
  FreeType and a bundled font - no code from any disc. The on-screen controls are C++ too (`src/platform/touch`, in
  `libmain.so`); Java is only the shim (below). The launcher's icon is drawn by `launcher/make_icon.py`.
- **No disc data.** The app asks for your disc image (`.iso` or `.chd`) and reads it in place through Android's document picker;
  nothing is copied out of it into the APK or the repository.
- For building the pack on the phone (below): the recompiler and analyzer (`libps2recomp.so`, `libps2analyzer.so`,
  without the Sony SDK symbol table) and `assets/phonebuild/kit.tar` (scripts, headers, the NDK's arm64 sysroot). The
  compiler is in it only when the APK was built with `SA_PHONE_TOOLS=1` (below); otherwise the phone downloads one when asked. `SA_PHONE_BUILD=0` leaves all of it out. No Vita pieces.

So the APK itself can be shared. The game pack can't: it is made from your disc, for you.

## The game pack

The game's code is translated from your own disc and compiled, on your computer or on the phone itself (below). The
result is one file, `GTASARecompiled-pack.sapack`:

| In the file | What it is |
|---|---|
| `libsa_game.so` | the recompiled EE code (`generated-sa/ee`), the VU1 microprograms (`generated-sa/vu1`), the `.NM` code overlays (`generated-sa/overlays`) and the pack's entry point (`src/android/pack_entry.cpp`), for arm64 |
| `pack.json` | format, game, the **interface id** of the runtime it was built against, the SHA-1 of the `SLUS_209.46` it came from, the source version, the library's size and SHA-256, and `arch`: the processor baseline it was built for (`armv8.0`; none = `armv8.2`, see "Compiler") |

Making it, on the computer with your disc:

```sh
python3 tools/android.py pack                                  # from generated-sa/ (recompiled before)
python3 tools/android.py pack --recompile-if-needed sa.iso     # recompile first when it isn't current
```

or the desktop launcher's **Mobile > Prepare game pack** (`docs/LAUNCHER.md`), which runs the same; the Mobile page also
builds the app, finds the phone and installs both (`tools/phone.py`). It is written to `build/android/out/` in a clone,
or `<data home>/android/out/` when the data home is used (`docs/LAUNCHER.md` "The data home"; never commit or share it). The first pack compiles the whole game for arm64 with the
NDK; later ones only what changed.

Getting it onto the phone: copy the file any way that gives the phone a file (USB, a cloud drive), then in the app
the launcher's **Game pack** card (Home) or the pack step of Setup > **Choose the pack** (Android's document picker).
Or with USB debugging on:

```sh
python3 tools/android.py push-pack     # adb push to Android/data/io.github.batinium.sarecomp/files/
```

`push-pack` checks the phone first (connected and allowed; room for the pack and for the app's own copy of it, from `df`),
makes the app's folder when the app has not been opened yet (starting the app once when adb may not write there), copies
to a `.part` name and renames it, so the app never sees half a file, and says in plain words what went wrong
(`phone.py` `ADB_ERRORS`). The app keeps its own copy after importing: `push-pack --remove` deletes the copy on the phone's
storage (about 200 MB). `--serial SERIAL` chooses the phone (`ANDROID_SERIAL` works too; `tools/phone.py select` remembers one).
`pack` refuses to pack recompiled code that is older than the recompiler's config (`--allow-stale` overrides, for tests) and
writes the commit and version it was made from into `pack.json` (`commit`, `version`).

and open the app: its launcher imports a pack it finds there when it starts. Importing is the launcher's C++
(`launcher/model/pack_status.cpp`): it reads the picked document through a file descriptor (nothing is copied first),
checks `pack.json` (format, game, interface id, the executable's checksum), inflates the library in 64 KB pieces while
checking its size and SHA-256 (the whole file is never in memory), and stores it read-only in the app's private folder
(`files/pack/libsa_game.so`); a pack that fails a check changes nothing. The app keeps its own
copy: yours can be deleted. Without a pack, Play shows **Pack missing: prepare it on your PC** with these steps.

How it is loaded (`src/android/pack_abi.h`, `pack_loader.cpp`): before the game starts, `libmain.so` opens the pack with
`dlopen` and asks it for its description (`sa_pack_info`). It checks the format, the interface id, the game and the
executable's SHA-1 (the same one the game checks on the disc at start), then hands the pack's function table to the
runtime (`ps2xAttachGameTable`, the PS2Recomp split-runtime hook) and routes the overlay calls (`sa_overlays::`) to
the pack's registry; the VU1 microprograms register themselves when the library loads. The pack links against
`libmain.so` (all of the runtime is exported from it, `-z global` so both share one copy of the runtime's globals) and
is linked with `--no-undefined`, so a pack that needs something the runtime doesn't have fails on the computer, not on
the phone. A pack refused by the native check stops the game with a message saying why.

The **interface id** is a hash of the runtime's headers (`third_party/PS2Recomp/ps2xRuntime/include`) and of
`pack_abi.h` (Bully's also of `pack_abi.h`), made by CMake for both libraries (`sa_pack_abi.txt` in the build tree; the APK has it as
`BuildConfig.SA_PACK_ABI`, shown under About). A pack made for another interface id is refused ("prepare it again"). The
commit and the version never decide: after an update the app keeps playing a pack made by an earlier version as long as the
interface id (and the other hard checks below) fit.

What a pack is held to, and what it is only told:

- **Refused** (state *old* or *bad*; a pack that cannot work): the format, the game, the interface id (`abi`), the processor
  baseline (`arch`: an ARMv8.0 phone refuses a pack made for ARMv8.2), the table `layout` (`pack.json` names the guest addresses
  the recompiler moved the game's tables to, `SA_*_BASE` and the like; another layout than the app's would read other memory; a
  pack without the field, made before it, is accepted), a `content_rev` below `MIN_REVISION`, the disc executable's SHA-1, the
  library's size and SHA-256.
- **Told, once, calmly** (state *ready*, `newer`): the **content id** (`content` in `pack.json`; `tools/pack_content.py`) is not the
  app's, or the pack has none (0.1.0 and 0.1.1 packs). The pack plays; the Game pack card says "Works; a newer pack is available", Setup > Game pack
  adds a sentence that a newer one has the latest changes to the recompiled code and takes hours on a phone, and **Build on this
  phone** (or **Choose another**) makes it when the player wants. Nothing asks at the start.
- The content id is 16 hex digits over what makes the pack's code: the files `tools/recompile.py` lists as `STAMP_INPUTS` (the
  recompiler's source, `game/sa` config and function map, the translation scripts; of `recompile.py` itself only the code that
  makes code, not `why_recompile` and its helpers), `src/android/pack_entry.cpp`, the interface id, `MIN_REVISION`, and the code
  generation flags that change results (target, `-march` baseline, floating point and aliasing options, the defines of the runtime's
  headers; not `-O`, LTO, hardening or debug flags). Not the commit, version, a path or a date; whole-line comments, line endings and
  files outside the list do not count. One function (`pack_content.content_id`) makes it for the computer's pack (`tools/android.py pack`),
  the app build (`tools/android.py build`, from the runtime's compile command, as the phone's kit takes its flags) and the phone's
  build (`tools/device_pack.py`, from the kit's copy of the files); `tools/device_pack_check.py` checks all three agree.
- **`MIN_REVISION`** (`tools/pack_content.py`, default 0) is the one place to say "the app can no longer run a pack made before
  this change": raise it in the commit that makes the app depend on a change in the pack's code, with a line why. Packs record the
  number (`content_rev`, none = 0); the release notes can say `Pack revision: N` so the update note says "has to be made again".
- **Asked for, once, and still playable** (state *ready*, `fixWanted`): a `content_rev` below **`PACK_REVISION`** (same file, default 0 =
  no pack is asked for). It is for a fix in the converted code that the app cannot give an old pack itself. Home and the Game pack card
  say "Has to be made once more" in amber, with the reason (`launcher/model/fixes.h`, one sentence a number), and the first Play asks:
  **Make it now** or **Play anyway** (not asked again for that number: `played_without_fix` in `launcher.ini`).
- `REVISION` (same file) counts the fixes in the converted code. A computer's build is held to it: `recompile_stamp.json` and
  `build_info.json` say which one a build has, and below it the launcher asks for the build after the update, also from Play, and
  RecompLauncher shows its set-up again. A commit that changes the converted code to fix something raises it and adds the
  sentence; `PACK_REVISION` follows only when packs need it too. `tools/device_pack_check.py` checks both.

**The moved tables.** The recompiler moves some of the game's tables (model infos, streaming info, car generators, colours, render
lists, groups ...; docs/MODS_IDS.md "Wide ids"), and the app's own code must be compiled with the same addresses and sizes. One
source gives them: `tools/table_layout.py`. It runs the lines of `tools/recompile.py` that choose the tables (with an empty environment)
and `tools/relocate_tables.py stamp`, so it needs no generated code and no disc, and a release APK gets the same numbers as a
computer's build. `tools/android.py` passes them to CMake (an old cache is corrected), reads them back from the real compile commands
and stops when one file has others; the launcher's `layout` is what those commands say. It also stops when:

- the recompiled code for `android.py pack`, or on the phone, has the tables elsewhere than the app (recompiled with `SA_RELOCATE_*`,
  `SA_ID_EXTRA` ... set);
- the standard numbers change while `MIN_REVISION` is 0: packs of 0.1.0 and 0.1.1 carry no layout and would still be accepted.

`python3 tools/table_layout.py print` shows the numbers, `... check [TREE ...]` checks build trees (Android runtime and pack, iOS,
desktop), `python3 tools/table_layout_check.py` is the test. The apps of 0.1.0 and 0.1.1 did not get the numbers: everything the app
itself does with those tables (new models and cars from mods, colours in the tuning menu, far models in the game's LOD list, car
damage and lamps of PC models, script checks) looked at the old, empty places. Their packs are right and keep working.

## Build the pack on the phone

Setup > Game pack > **Build on this phone**. Needs the disc chosen, about 2.5 GB free, a charger. About 15 minutes on a very fast phone (Snapdragon 8 Elite Gen 5), several hours on an older one (few phones were measured).
Before the build starts the screen says plainly when the phone will probably not manage it (`phonebuild::preflight`, amber notes, nothing
is blocked): less than 2.5 GB free (the build stops at its start with the same limit); less memory available (`MemAvailable`) than the
heaviest compile needed, 640 MB (measured on the Honor: one VU1 part alone peaked there), so Android will probably end it; or less
than 2300 MB, the runner's own full-speed budget (a VU1 compile is given 800 MB and 1500 MB is kept spare, `MB_VU1` / `MB_SPARE` in
`tools/device_pack.py`), where it runs one compile at a time and takes much longer. The measured build used 0.73 GB of work files,
0.32 GB of tools and at most 2.5 GB of memory for all its compilers together (lowest available 3.8 GB on a phone with 5 GB).

If the device check says the phone can't run the game (for example a GPU driver below Vulkan 1.3), the Game pack step and
the build screen say so first, in a red note: what the check found and what it suggests (a Turnip driver on Adreno 6xx and
newer, a system update, or that it is the GPU's limit). The note uses the check's own words (`LauncherBridge.deviceBlocker`),
so Setup and Settings > Device never disagree. Building is still allowed, because you may be about to install a driver: the
button reads **Build anyway** instead of **Download and build**. While the check has not answered, or when it says the
phone is fine or works with a workaround, nothing is shown. The note goes by itself a few seconds after a driver is
installed and the check passes, with no restart.

A phone that passes the check (green or yellow) but has a GPU of a known low-end class gets an amber note in the same two places:
*The game may be very slow on this phone*. The class is `gtasa::profile::isKnownLowEndGpu` (`src/core/display/gpu_pick.cpp`,
the same name table as the profile pick): Adreno 610-619 and Mali-G31 / G51 / G52 / G57, by the GPU's name alone. Memory, software
renderers, PowerVR, unknown names and every newer GPU (Adreno 620 and up, Mali-G6x / G7x, Immortalis) do not trigger it, and the red
note wins when both apply. Why: the one phone reported so far, a Mali-G52 MC2, runs the game at about 5 fps, and the check looks at
features, never at speed. Nothing is blocked and the buttons do not change. Evidence is that one phone, so it says "probably".

0. An APK built with `SA_PHONE_TOOLS=1` has the tools in it: step 1 does not happen, the button is **Start building** and the
   phone needs no network. The packed file's SHA-256 is checked before it is unpacked; if it is damaged, step 1 follows.
1. Otherwise: the first time, the screen names what will be downloaded (about 90 MB from `packages-cf.termux.dev`) and waits for
   **Download and build**. The package list comes first and the newest packages it names are fetched (Termux removes old
   files, so nothing is pinned), each checked against the list's SHA-256; clang, lld and libllvm must be one version. An
   interrupted download goes on where it stopped.
2. A foreground service (`BuildService`, its own process) runs `tools/device_pack.py`: recompile, compile, link, pack.
   It goes on with the app closed or the screen off, waits while Android reports the phone as severely hot, and a stopped
   build continues with what was already compiled. The service holds a wake lock of 10 minutes that the 5 s tick renews, so
   the phone stays awake for as long as the build runs and the lock lets go by itself if the process dies. From Android 15
   the system limits a `dataSync` service to about 6 hours in 24 in the background and calls `Service.onTimeout(startId,
   fgsType)`; the service then stops at once (it writes `stopped_by_limit`; the compilers are its children and go with it),
   the notification and the screen say that Android's time limit was reached, and **Continue** in the app goes on from the
   units already compiled. Older Androids never call it.
3. The next time the launcher is on screen it imports the pack like a chosen file and removes the generated code. The
   tools stay for the next update of the app, and the build files (below).

**The three games.** One builder makes every game's pack; the text here names San Andreas' files. What differs is `pack_build` in
`tools/games/<game>.json` (`tools/games.py` lists the fields): the game's own scripts for the kit, the pack's entry file, folders with
headers of its own. The runner (`device_pack.kit_game`) gets it in `kit.json`, and the ids of a pack are made by the same functions as the
computer's (`device_pack.content_of`), so both are accepted alike. In an app with several titles (GTA Stories) each title builds in
`files/phonebuild/<title>`, with its own progress, kept files and pack; the build tools are in `files/phonebuild/tools` once. One build runs
at a time: the other title's screen says whose pack is being built. A finished pack is taken over when its title is shown.
Measured once each in the Android emulator on a Mac (8 cores, 8 GB, download included). **These are not phone times**, a phone takes many times longer:

| | Bully | Liberty City Stories | Vice City Stories |
|---|---|---|---|
| Time | 3.5 min | 1.5 min | 2 min |
| Memory: all compilers together / the biggest one | 2.2 GB / 710 MB | 1.9 GB / 480 MB | 1.9 GB / 460 MB |
| Storage at the most, 0.3 GB of tools included | 1.2 GB | 0.8 GB | 1.05 GB |
| Stays afterwards: the pack / the files for the next build | 102 / 131 MB | 39 / 51 MB | 57 / 77 MB |
| The app grows by (debug APK) | 10.6 MB | 10.6 MB for both | |

**Build files for faster updates.** Always, with nothing to set: a finished build leaves one packed
file, `phonebuild/keep/build.zip`: the converted code, every object, and beside each object the checksums of the compile command, the
compiler (its program and libraries), each file the compiler read (its own `-MD` list), and the object itself. The next build takes the
converted code when the converter is the same (`pack_content.converter_id`) and an object only when all its checksums are still right;
dates count nowhere, so a stopped clean-up, an updated compiler, another kit or a damaged file costs time and never gives a wrong pack
(`device_pack.Objects`). The app's version and the interface id are only in the pack's small entry file, so a new version alone compiles
that one and links.
Measured with the same runner on a Mac (4 jobs, NDK clang 19; not on a phone): the work folder's 660 MB of converted code and objects
become 113 MB, written in 3 to 10 s. A whole build took 10 to 19 min (how busy the Mac was); the one after the casino fix (the disc converted again, 2 files of
converted code different) compiled 2 of 420 files and took 1 min 43 s, and its library is
byte for byte the one a whole build makes; one with the converter unchanged took 13 s.
Nothing is kept when less than 3 GB would stay free, and the file goes by itself when a build would miss its 2.5 GB or less than 1 GB
is free at a start of the app. It is never in a backup or a report.

**The faster second versions** (docs/PERFORMANCE.md) of the busiest functions and of the VU1 programs are in every pack, also in one the phone
builds itself. There the untimed versions of the VU1 programs, which they replace, are left out: a stand-in hands the program to the VU1 should
a fast one ever give up (none did in 24 million runs). Only the water's stays, the game runs its first instructions itself. Compile work on a
Mac with NDK clang 19: 835 CPU seconds without any second version, 959 with all of them.

**What the phone compiles.** The VU1 code is 58 MB of C++ and was half of the build. The phone does not compile it as the recompiler
wrote it: `tools/vu1_lean.py` first writes it out again into fewer, cheaper files (it only moves code, so the generator, its output and
the packs' inputs hash are untouched; files of another shape are compiled the old way):

- the exact variant, which only `PS2X_VU1_FAST=0` uses, becomes stand-ins that hand over to the interpreter;
- the 13 casino programs, which share most of their blocks, become 4 functions with the shared blocks in them once;
- the untimed programs compile at `-O1` without the passes that take longest on huge functions, the fast ones at `-O2` without PRE.

On a Mac with NDK clang 19 all VU1 code took 618 CPU seconds before and 254 after, and the objects went from 59 to 31 MB. On the Honor
(Snapdragon 8 Elite Gen 5) a whole build, unpacking included, took 25.5 minutes at first, 19 with the allocator below and 13.5 with this
as well; the first 28 units, all of the heavy ones, were done after 4.5 minutes instead of 17. One run each; a warm phone varies by minutes.

`python3 tools/vu1_lean_check.py` proves that every block of the casino programs comes back unchanged from the merged form. In the game, on the Mac:
`SA_UNTIMED_VERIFY=1` compared 1.0 million batches in nine scenes, and 4.2 million in seven scenes with `SA_NATIVE_WORLD=0` (without it the
casino programs hardly run any more): no packet differed. `worker_ms` in both casinos, the Las Venturas strip and Grove Street did not move
beyond the run-to-run noise. `heavy_vu1` in `tools/device_pack.py` is the old rule, for code `vu1_lean` does not know.

The compile queue keeps every core busy: while the big VU1 files fill the memory budget, a free worker takes the first smaller file
that still fits (before, it waited).

**The compiler's allocator.** Android's own gives big blocks back to the system and asks for them again at once, and the kernel clears
every page each time: a third to half of the time of a big VU1 file. `libsa_buildmalloc.so` (`src/android/build_malloc.c`) keeps them. It
is in the APK, the app names it in `SA_BUILD_MALLOC` and only clang gets it (`LD_PRELOAD`); same output, one file 75 s -> 40 s on the
Honor. It peaks at 690 MB a file instead of 500, so with less than 800 MB free the build keeps Android's. `build.log` has a line `[compile] <file> <seconds>` for each file.

`build --vu1-o2` (or `SA_PACK_VU1_O1=0`) builds them at `-O2` as before. The computer's build
(`tools/android.py pack`) is unchanged.

**Progress and heat.** The runner says how much of the work is done (bytes of code, a VU1 file's weighted by its cost: `measure_work`) and
how many functions, and the launcher shows both. From Android's thermal status *severe* on, no new compile starts until it falls;
with **Keep going when warm** (the marker `keep_going_warm`, read every 5 seconds) only from *critical* on. Long before that Android lowers
the processor's clocks: at *moderate* the Honor's two fastest cores ran at 1.0 of 4.6 GHz. An app can't change that.

Android lets an app run downloaded programs only through `/system/bin/linker64`, and its compiler cannot start the
linker there, so the runner starts both itself. The job is shared C++ (`launcher/model/phone_build.h`,
`python3 tools/phone_build_check.py`); Java only keeps the phone awake, shows the notification, and does HTTPS and xz.
If Termux changes its packages in a way the build cannot take, or the server is gone, the computer route above still
works.

**Pause and Stop.** Pause (`phonebuild::markHeld`, `BuildService.hold`) freezes the build's programs where they are (SIGSTOP), lets the
phone sleep and does not count as build time; Continue lets them go on, nothing is lost. It keeps their memory, so Android may close a
paused build: then it is a stopped one. Stop ends the programs and frees the memory; every finished file stays and Continue goes on
from there, only the few files being compiled start again. While the tools download there is only Stop (what arrived stays).

**Back up the pack.** Setup > Game pack and Settings > Compiled game have the button when a pack is installed: `PackSaver.java` writes the installed library and its
`pack.json` as `GTASARecompiled-pack.sapack` into the phone's Downloads (MediaStore, no permission), checks the library's SHA-256 on the
way and leaves nothing half behind. **I have a backup** in Setup, or **Restore** in Settings, reads it on a new phone or after a reinstall; the pack that
is there stays until the new one is checked and in place. The pack is compiled from the
player's disc: it is for their own phones, and the screen says not to share it online.

**The compiler inside the APK.** `SA_PHONE_TOOLS=1 python3 tools/android.py build ...` adds it: about 46 MB more. The packages
are Termux's, pinned with their SHA-256 in `tools/phonebuild/tools_lock.json`; `tools/phonebuild/pack_tools.py` takes the files the
build needs (11 packages of the 25 the phone would fetch) and packs them as `phonetools.tar.xz`, which takes about 5 minutes the first
time. `python3 tools/phone_tools_check.py` checks the result. An app that already fetched its tools keeps using them. Not yet tried on
a phone.

## Which Android versions

`minSdk` is **29** (Android 10); the APK is built for API 35 (`compileSdk` / `targetSdk`). It was 33 before. The numbers live
in `tools/android_pins.py` (`MIN_SDK`, `COMPILE_SDK`); `build.gradle`, `tools/android.py` and `DeviceCheck.MIN_SDK` repeat
them and the device-check test pins `DeviceCheck`'s copy. What decides the number, from the code:

| Limit | Level | Where / how it was found |
|---|---|---|
| NDK 28 builds for API 21 and up; SDL 3.4.18 needs API 21 | 21 | the NDK's `meta/platforms.json`, SDL's `android-project` |
| Vulkan 1.1 loader (Android 10 is the first with it; Android 9's is 1.0, no use for a Vulkan 1.3 game), libadrenotools needs Android 9+ | 29 | the lowest level this was built, linted and device-checked for; 21-28 were not tried |
| `statx()` and `<execinfo.h>` `backtrace()` in the runtime | 30 / 33 | the native libraries compile for API 29 only because of two fallbacks (`MemoryCard.cpp`, `src/debug/backtrace_compat.h`: `docs/PS2RECOMP_PATCHES.md`); `android.py build` links all of them for `android-29` |
| ADPF performance hints, thermal status (`src/android/power.cpp`) | 31-35 | looked up with `dlsym` at run time, so they cost nothing below their level |
| Java: `Build.SOC_*` (31), `ApplicationExitInfo` (30), `Context.getDisplay`, `WindowInsetsController`, `getInsetsIgnoringVisibility` (30), `getParcelableExtra(Class)` (33) | 33 | `gradlew lintDebug` at minSdk 29 lists every unguarded one ([NewApi]); each has an `SDK_INT` branch now and lint reports none |
| 16 KB page size (targetSdk 35, Android 15) | any | every library is linked with 16 KB `LOAD` alignment (NDK 28 default; checked with `llvm-readelf -lW`) |
| Vulkan 1.3 (`dynamicRendering`, `synchronization2`) | 33 on most phones | **not** enforced by `minSdk`: the manifest asks for `android.hardware.vulkan.version` 1.3 (an installer that honours it refuses the phone), and `DeviceCheck` refuses with a plain message when the GPU driver is below 1.3; with the system driver the loader's version is checked too, but a custom driver is reached through the loader, which may be older (Android 11's 1.1 loader forwards to a 1.3 Mesa Turnip) |

So Android 10-12 phones can install the app, and almost all of them are then refused by the device check at the Vulkan step
("Your Vulkan is 1.1; the game needs Vulkan 1.3"), never by a crash -- unless they import a Vulkan 1.3 custom GPU driver
(Mesa Turnip, "Custom GPU driver"): the check then judges the driver, not the loader. A phone below Android 10 is refused at install (the
installer) and, if an installer lets it through, by `DeviceCheck`'s Android line. `python3 tools/phone.py devices` tells the
same before installing. The device-check JVM test (`android.py device-check`) covers
Android 9, 11 and 12 with fake probes.

## Building

Needs: the Android SDK with NDK 28.2.13676358 and CMake 3.31.5 (`sdkmanager "ndk;28.2.13676358" "cmake;3.31.5"`), a
JDK 17+, `glslangValidator`, git, Python 3 and a POSIX shell. The app needs no disc; the pack needs the recompiled code
from your disc (`python3 tools/build.py --game sa --recompile /path/to/sa.iso` makes `generated-sa/`, or
`tools/android.py pack --recompile-if-needed`).

```sh
python3 tools/android.py build            # the app: libmain.so (no disc code) + libsmoke.so, then the debug-signed APK
python3 tools/android.py build --release  # the same, signed with your release key (below); --aab adds the App Bundle
python3 tools/android.py keygen           # makes that release key (outside the repository)
python3 tools/android.py pack             # the game pack from generated-sa/ (above)
python3 tools/android.py build --smoke    # the graphics test only
python3 tools/android.py build --personal # the old single library: the recompiled code inside libmain.so, no pack
python3 tools/android.py apk              # only the Java / packaging step, reusing the native libraries
python3 tools/android.py launcher-check   # only the launcher's library (libsa_launcher.so) for arm64: no game, no APK
```

The app is `build/android/out/GTASARecompiled-debug.apk` (about 28 MB; `libmain.so` about 12 MB unpacked), the pack
`build/android/out/GTASARecompiled-pack.sapack`. Everything built goes to `build/android/` (gitignored):
`cxx-runtime/` the app's CMake tree (it is configured with an empty folder in place of the generated code, so the
runtime can't pick any up), `cxx-launcher/` the launcher's (its own small tree: SDL3, FreeType from `deps/`, the
launcher's C++; the pack interface id of `cxx-runtime/` is compiled into it), `cxx-pack/` the pack's (the runtime again,
to link against, and `libsa_game.so`), `cxx/` the personal build's, `jniLibs/` the stripped libraries the APK packages, `gradle/` Gradle's outputs, `ffmpeg/` FFmpeg
(the movies) built once for arm64, `SDL-release-3.4.18/` SDL's sources (its Java activity is part of the app). The
native code is always built as Release (the game is unplayable without optimisation) and without LTO. Lossless Scaling
frame generation (below) is built in; `SA_ANDROID_LSFG=0 python3 tools/android.py build` leaves it out.

`--personal` keeps the earlier way: one `libmain.so` with the game inside, no pack (the switch back if the split ever
misbehaves). An APK built so is a personal build: keep it on your own phone, never share or upload it.

The APK is signed with this machine's Android debug key. A build from another machine (another debug key) cannot be
installed over it: uninstall first (that deletes the app's saves and settings).

### Setting up a computer, in commands (the launcher runs these)

```sh
python3 tools/android.py doctor [--json]                 what is there, what is missing, the exact fix for each, the phones
python3 tools/android.py licences [--json]               the SDK licences our packages need and that are not accepted: id, title, full text
python3 tools/android.py accept-licences                 accept them (after the person has read them)
python3 tools/android.py setup [--json] [--progress json] [--accept-licenses] [--dry-run]
# licences, accept-licences and setup take --all-licences: every licence the SDK knows (see "Licences" below)
python3 tools/android.py pins                            every pinned version / commit / hash as JSON
```

`setup` installs what is missing and nothing else, so it is safe to run again: a JDK 17 and the SDK command-line tools in the
data home's `android/env/` (no administrator rights; `tools/android_env.py`), then `platform-tools`, `platforms;android-35`,
`build-tools;36.0.0`, `ndk;28.2.13676358` and `cmake;3.31.5` with `sdkmanager`, then the pinned source dependencies. It
refuses to install an SDK package until the licences are accepted: it stops with `licences_pending` and the licence ids, a
launcher shows `licences` to the person, and runs `setup --accept-licenses` once they agreed. Which licences: see below. `--json` / `--progress json`
print `@sa {...}` lines (stage, title, progress, total, result, error + message), as the other tools do.

#### Licences

The SDK knows more licences than this build uses (system images, Google TV, XR and others). Only the licences of the
packages we install are asked for and accepted. Every package here (`platform-tools`, `platforms;android-35`,
`build-tools;36.0.0`, `ndk;28.2.13676358`, `cmake;3.31.5`) says `<uses-license ref="android-sdk-license"/>` in its
`package.xml`, so that is the only one. `tools/android_pins.py` keeps the table (`SDK_LICENCES`); for a package that is
already installed the tools read its `package.xml` instead, and `tools/android_tools_check.py` compares the table with an
installed SDK.

- `licences` and `doctor` list a licence as pending when a package of ours needs it and its hash is not in
  `<sdk>/licenses/`. `doctor --json` carries `licences: {known, accepted, pending: [{id, title, length}]}`; `licences --json`
  adds the full `text` of each, which is what a person reads before agreeing.
- `accept-licences` (and `setup --accept-licenses`) writes the SHA-1 of the text of each pending licence into
  `<sdk>/licenses/<id>`, the file `sdkmanager` itself writes when you answer yes. No other licence file is touched.
- `--all-licences` is the way to accept everything the SDK knows, for people who want it (for example to use other system
  images in Android Studio's tools); without it those stay unaccepted.

### Pins, and building offline

Nothing the build downloads is a moving target. `tools/android_pins.py` is the one list:

| What | Pinned by |
|---|---|
| SDL, FreeType, imgui, zlib, sse2neon, libadrenotools (and its submodule) | the git **commit** (the tag is only a note; the fetched commit is verified, the tree is kept without `.git` and with a `.sa-commit` file) |
| Gradle 8.14.3 | SHA-256, in `android/gradle/wrapper/gradle-wrapper.properties` (`distributionSha256Sum`) and for a prefetched zip |
| FFmpeg 7.1.2 | SHA-256 (`ps2xRuntime/CMakeLists.txt`) |
| Android SDK packages, NDK, CMake, build-tools, AGP 8.13.2 | exact versions (`sdkmanager` checks Google's own checksums; AGP and its libraries come from Maven through Gradle) |

`python3 tools/android_pins.py --check` asks the servers whether each tag still points at its commit. To build without a
network: once, online, `python3 tools/deps.py fetch DIR --platform android`; then on the offline computer
`SA_DEPS_DIR=DIR SA_OFFLINE=1 python3 tools/android.py build` (or `--offline`). The build takes the sources from `DIR/android`,
unpacks the Gradle zip from there instead of running the wrapper, and passes `--offline` to Gradle. What is still
online-once: Gradle's Maven libraries (AGP and its tools, about 400 MB) are cached in `~/.gradle` by the first build and are
not part of `DIR`; copy that folder too (or set `GRADLE_USER_HOME`) for a fully air-gapped machine.

### A release APK to share

`build --release` signs with the release key and **never makes one by itself**. One command makes it, no questions:

```sh
python3 tools/android.py keygen --auto [--json]    # once: 4096-bit RSA, random password, valid 10000 days
python3 tools/android.py key-status [--json]       # the key, its certificate SHA-256, whether its password can be read
python3 tools/android.py key-backup --to DIR [--with-password] [--json]
python3 tools/android.py build --release           # reads the stored key, nothing to export
```

The key goes to `~/.config/gta-sa-recompiled/release.jks` (Windows: `%APPDATA%\gta-sa-recompiled`), created readable by you
only, never inside a repository (it refuses; `*.jks` is gitignored too; `key-backup` refuses a repository too). Its random
password (`secrets`) is kept in the login Keychain on macOS (service `gta-sa-recompiled-release`), in the Secret Service on
Linux when `secret-tool` is there, in a DPAPI-encrypted file on Windows, else in a
`0600` file `release.pass` next to the key (as readable as the key: it only keeps the password out of the shell history and
`ps`). keytool reads passwords from environment variables (its "env" option), never on a command line; the build hands
them to Gradle's own environment only. `keygen --auto --json` prints `{keystore, alias, fingerprint_sha256, backup_hint,
password_store}`; `SA_KEY_HOME` puts the key somewhere else (a second key, tests). `SA_KEYSTORE` / `SA_KEYSTORE_PASS` /
`SA_KEY_ALIAS` / `SA_KEY_PASS` still work and win; `python3 tools/android.py keygen` (no `--auto`) is the old interactive
keytool. **Back the key up** (`key-backup`, to a USB stick or a cloud folder you trust): every update must be signed with the
same key, and a lost key means everyone must uninstall first, which deletes their saves. Without any key `build --release`
stops and says so; `--allow-debug-key` signs with this machine's debug key instead (version name ends in `-debugsigned`:
fine to try, not to hand out). The output is `build/android/out/GTA-SA-PS2-Recompiled-<version>-Android-arm64.apk` (`--aab`: also
`GTA-SA-PS2-Recompiled-<version>-Android-arm64.aab`; not needed for sideloading).

`versionName` is the `VERSION` file and `versionCode` is derived from it (`major * 10000 + minor * 100 + patch`, so 0.1.0
is 100): a newer source installs over an older one signed with the same key. The application id is set in
`tools/app_ids.py` (the Java package in `android/` is separate). The app has the `INTERNET` permission for one thing: downloading the build tools when the player asks for the
on-phone build ([above](#build-the-pack-on-the-phone), `docs/PRIVACY.md`). The icon is
adaptive, drawn from the launcher's own art by `tools/android_icon.py`. How a player installs the APK:
`docs/SIDELOAD.md`.

## Installing and playing

1. On the phone: Settings > About phone > tap Build number seven times; then Developer options > USB debugging on.
2. Connect it with USB and allow the computer, then `python3 tools/android.py install` (or `adb install -r
   build/android/out/GTASARecompiled-debug.apk`).
3. Prepare the game pack on the computer (above) and copy it and your disc image to the phone (Downloads is fine).
4. Open **GTA San Andreas Recompiled**: choose your disc image and the game pack (Setup, or the cards on Home). The
   launcher checks it is the USA disc (`SLUS_209.46` on it); the game checks the executable's checksum again at start.
5. Play > Play.

With more than one phone (or an emulator) connected, name the one to use: `--serial SERIAL` on `phone.py install` / `open` /
`log` and on `android.py install` / `push-pack` / `log`, or remember it once with `python3 tools/phone.py select --platform
android --id SERIAL` (kept in `device-selection.json` in the data home; `phone.py selected --json` reads it). `phone.py
devices --json` lists `{serial, kind: physical|emulator, state, state_reason, model, android, sdk, abi, vulkan, gpu,
verdict: {ok, text}}`: a phone that is `unauthorized` or `offline` carries the plain-words `state_reason`, and `verdict`
says whether the app can run on it (Android 10, arm64, Vulkan 1.3). Without a choice the only connected phone is used.
The errors are `no_device`, `many_devices` and `device_<state>` (`device_unauthorized`, `device_offline`,
`device_no_permissions`...). `python3 tools/phone.py open` starts the app on the phone.

`python3 tools/android.py log` follows the game's log (`adb logcat -s sa ...`); the game also writes
`files/logs/game.log` in the app's folder. For development a disc can be pushed instead of picked:
`adb push sa.iso /sdcard/Android/data/io.github.batinium.sarecomp/files/disc.iso`. A `files/env.txt` in the app's folder
(one `NAME=value` a line) sets environment switches for the next start, as on the desktop.

## The launcher

The launcher is the C++ program of `launcher/` (docs/LAUNCHER.md), the screens of the desktop launcher with a phone's set of
features (`--caps mobile`). Tap **Library**, then the gear for **Launcher settings > Language**. To change the game text,
open San Andreas and choose **Settings > Playing > The language of the game's text**. The launcher is `libsa_launcher.so`,
loaded by `LauncherActivity`, which is SDL3's activity: the SDL3 platform backend gives it fingers, the safe area, the soft
keyboard and the activity's lifecycle, and its Vulkan renderer draws into the activity's `ANativeWindow`. The text is Inter,
bundled (Android has no fontconfig). Nothing about what it shows or decides is written in Java.

The game is another activity, `SAActivity`, in a process of its own (`:game`): SDL's native side can't start twice in one
process, so Play does not enter the game from the launcher - the launcher's `GameLauncher` handover hook starts `SAActivity`
through `LauncherBridge.startGame` (an Intent whose extras are the disc and the launcher's environment switches), and
that process ends with the game, as before. The launcher's process ends with its activity for the same reason.

**What Java does** (`android/`, every file under 400 lines; the C++ end of each call is `launcher/model/android_bridge.cpp`):

| Java | For | C++ hook |
|---|---|---|
| `LauncherActivity` | loads the library, passes the activity's callbacks on | - |
| `LauncherBridge.openFd` / `documentName` | a picked document (`content://`) opened as a file descriptor, read as `/proc/self/fd/N` | `launcher::documents` (`model/documents.h`): the disc check and the pack import read through it |
| `LauncherBridge.pick` | `ACTION_OPEN_DOCUMENT` / `_TREE`, keeping the read grant (a disc or pack is answered by address and still opens after a restart); a mod or a folder of mods is copied into the cache with a size cap (`ModImport`, `ModsFolder.copyTreeTo`) and answered with the copy's path | `platform::sdl3::setDialogHook`: every file / folder dialog of the screens |
| (none: SDL) | opening a link, the clipboard, the language, the app's folders | `SDL_OpenURL`, `SDL_SetClipboardText`, ... in `system_android.cpp` / `system_sdl_common.cpp` |
| `LauncherBridge.startGame` | the device check, then `SAActivity` with the launch as the Intent's extras (`GameStart`: only `SA_*` / `PS2X_*` names are passed on); `gameAlive`, `closeGame`, `killGame` follow its process | `launcher::setHandoverHooks` |
| `DeviceUi`, `DeviceInfo`, `DeviceCheck`, `DeviceReport`, `GpuDrivers`, `LaunchGuard`, `ProbeService` | the device check, the custom GPU driver and what the last start left behind: system dialogs, data and files | `launcher::phone::DeviceHooks`: Settings > Device |
| `ModsFolder` | the chosen mods folder and the drop folder (`Android/data/<app>/files/mods`), copied into the game's inbox on every resume of the launcher and the game | - (the shared inbox takes it from there; Bully: a newer Scholarship Edition pack goes in without Install all, games/bully/docs/SCHOLARSHIP.md) |
| `PowerState` (`LauncherBridge.inBackground` / `battery`) | whether the launcher is out of sight (onStop / onStart) and the battery's level, for Settings > Your data > **Make the disc image smaller (CHD)**: the `.chd` is written into the app's storage, the confirmation says how much space is missing and warns on a low battery that is not charging, the screen stays on, and the work waits while the app is in the background (docs/DISC.md) | `DeviceHooks::background` / `battery` |
| `StorageMove`, `StorageChoice`, `StorageUi` | Settings > Device > **Mod storage**: the installed mods on the phone or on an SD card (below, "Mods on an SD card") | `DeviceHooks::storageLine` / `storage` |
| `SAActivity`, `TouchControls` (retired) | the game's activity; its Intent's disc and switches | - |

### Mods on an SD card

Settings > Device > **Mod storage** moves the installed mods to an SD card, from card to card, or back to the phone. They go to the app's
own folder on the card (`Android/data/<app>/files/mods`, no permission needed), and `files/userdata/mods` becomes a link to it, so the game
and the launcher use the same path as before. Saves, settings, the game pack and GPU drivers stay on the phone.

- **Removing the app deletes its folder on the card too**, with the mods in it (Android does that; the dialog says so).
- A move copies, reads every file back and compares it byte by byte, switches, and only then deletes the old copy. A full card, a name
  the card's file system refuses, a pulled card, a bad card or Cancel leave the mods where they were. If the app is stopped in the
  middle, the next start puts it right (`StorageMove.java` says how; `python3 tools/android.py storage-check` stops a move at every step).
- The game can't be started and nothing can be installed while the mods move, and a move refuses while the game runs.
- **The card is out:** the launcher says so, and the game starts without mods. Put it back, or choose **Use the phone** for new mods; the
  ones on the card stay there. Android may end the app when a card is pulled out while the game reads from it.
- **The card is back** and the phone holds mods as well: the launcher asks once. **Use the card** adds the phone's mods to the card's. A mod that
  differs in the two places is kept twice, the second as `Name (2)`; the phone's `modmanager.ini` (order, on / off) is kept beside the
  card's as `.modmanager (2).ini` and not used.
- Checked on the Android emulator with a virtual FAT card (moves, stops, card pulled out); not on a real phone with a real card yet.

The launcher keeps its files where the game keeps its own: its data home is the app's private folder (`SA_HOME` =
`files/`, `SA_DATA_DIR` = `files/userdata`, `SA_PACK_DIR` = `files/pack`, set by `launcher::android::install()`), so its
`sa.ini`, saves, mods and pack are the game's. The disc stays where the player has it: its address is the `iso=` of
`sa.ini`, and `SAActivity` opens the same address for the game. The permission to read it is kept
(`takePersistableUriPermission`), so it still works after a restart.

- **Settings > Device** (a Device section appears where the platform sets hooks): the device check's verdict and the GPU
  driver in use, with buttons for the check's items (a dialog with **Share report**), the GPU driver chooser (import a
  `.zip`, choose, delete: Adreno only) and the last problem's report. Play runs the check first and says why it refuses
  (a phone that can't run the game, and what to do). Not in the shared launcher yet: the old Java launcher's
  **Graphics test** row (still reachable: `adb shell am start -n <app id>/io.github.batinium.sarecomp.SAActivity --ez
  smokeTest true`) and its **Controls** rows (mode, size, opacity, vibration, Edit layout): those are in the game's own
  F2 > Customize screen and F2 > Controls > On-screen buttons.
- **Mods**: the launcher's Mods page (C++, `model/mods_native.cpp`, the same installer as the iOS app and the desktop's
  `--native-mods`) installs a `.zip`, a single mod file or a folder the player picks, switches and removes mods in
  `files/userdata/mods`. See [MODS.md](MODS.md) "On Android and iPad". Checks on a computer: `python3 tools/android.py mods-check`.

## Touch controls

The on-screen controls are the game's own, shared with iPad and desktop touchscreens: the C++ core in
`src/platform/touch` (layout data, hit test, multi-touch state machine, Dear ImGui drawing, the layout editor), fed by
SDL's finger events. What they show, how they behave, their settings and the editor: docs/CONTROLS.md "Touch controls".
On Android SDL's own touch-to-mouse is off (`SDL_HINT_TOUCH_MOUSE_EVENTS`): a finger on a button is never also a click;
a touch on no control becomes the mouse for the menus. The pad they send is merged with a real gamepad's
(`src/platform/input_router.h`), their camera drags are mouse motion, so free aim, the mouse camera and its sensitivity
work as on the PC. Auto hides them while a real gamepad is connected (the top row stays: no F2 key on a phone).
A press vibrates through SDL's haptic device (the phone's vibrator) when *Vibrate on press* is on.

**Foldables, split screen, turning.** The game's activity is resizable and keeps running through a fold or unfold, a
split-screen resize, a turn and a density change (`configChanges` includes `screenSize|smallestScreenSize|screenLayout|
orientation|density`, `resizeableActivity="true"`, every way up with `fullSensor`): SDL resizes the surface
(`[rhi] the surface is WxH now` in the log) and the touch layout re-flows on the next frame into the screen class for
the new shape (`[touch] screen WxH: layout for ...`; docs/CONTROLS.md "Touch controls"). Android 16 may ignore the
orientation request on a large screen (the unfolded inner screen): the near-square class handles it either way round.
Turning is seamless: the swapchain follows the window each frame (`rhi::Device::resize`, no restart, the game thread
never waits for it), the picture is letterboxed again at once (docs/CONTROLS.md "Turning the device"). *F2 > Display > Window > Orientation* (`display.orientation`, `SA_ORIENTATION`; also the launcher's Settings > Playing > Game orientation on the phone)
keeps the game upright or on its side. Since 0.1.3 the default is **Landscape** (on its side); *Auto* turns with the phone
(`SA_ORIENTATION=0` for the old default). A nearly square screen (an unfolded
foldable) turns freely whatever is chosen, because Android letterboxes an app that asks for one way there. The code is
`src/platform/orientation.cpp` and `android/shared` `ScreenOrientation.java`, which reads the choice before the first
frame; the manifest's `fullSensor` is only what the activity starts with. The launcher itself always turns.
The hinge: `SAActivity.java` reads the hinge-angle sensor (`Sensor.TYPE_HINGE_ANGLE`, on foldables that have one) and the
display's rotation and passes both to native code (`NativeBridge.fold`); opened past 30 degrees the controls keep off the fold
(a book-style fold runs top to bottom in the display's natural orientation, across when turned). This uses the platform
sensor, not Jetpack WindowManager (the app has no AndroidX); a device without the sensor gets no fold avoidance. The
launcher is not locked to landscape by the code; the manifest's orientation for it is the system's.

**Java's share** is a bridge only (docs/PLATFORM_RULES.md):

- `TouchControls.java` (retired, below) hands the Java launcher's old Controls settings (mode, size, opacity, vibrate,
  and moves made in the old Java editor) to the native controls when the game starts (`NativeBridge.syncPrefs`); the shared
  launcher has no such rows any more, so the game's own F2 > Customize screen > On-screen buttons (and Controls > On-screen buttons) are the place, and
  the values already stored there stand.
- `SAActivity.java` passes the editor flag (`SA_TOUCH_EDIT`), keeps the game's rumble on the phone's vibrator and
  hands over the hinge angle and the display's rotation (foldables).

**Fallback (retired)**: the old Java overlay (`TouchControls.java` drawing, `TouchLayout.java`) is still in the APK until the
native controls have been played on phones. With the preference `java_touch` = true in the app's `touch_controls`
SharedPreferences (`adb shell run-as <package>` and edit `shared_prefs/touch_controls.xml`) the Java overlay draws and
takes the touches as before (its pad and drags go to the same input router) and the native controls step aside.
`tools/check_platform_rules.py` lists these files as grandfathered; they get deleted once the native controls are
verified.

`python3 tools/android.py touch-check` runs the desktop test of the shared core (`tools/touch_check.py`: phone,
foldable (outer, unfolded both ways, split half, with folds either way), tablet, iPad, upright and tiny screens and the
screen class each gets, cutouts, both hands, overlaps, safe areas, 9 mm touch targets, hit tests, the touch state
machine, the editor and its panel, the camera drag's degrees per cm at several frame rates and densities); `--java` also runs the
retired Java layout's `TouchLayoutCheck` on this computer's JDK. The default layout places every control exactly where
the Java layout did.

### Keyboard and mouse

A USB or Bluetooth keyboard and mouse play the game as on a computer: the same keys and the same mouse camera
(docs/CONTROLS.md, Modern PC layout). **F2 > Controls > On-screen buttons > Keyboard and mouse** (`controls.kbm_phone`, env
`SA_KBM_PHONE`, shown on phones and tablets only):

| Choice | What happens |
|---|---|
| **Auto** (default) | A key or the mouse used hides the on-screen controls (as a gamepad does) and the game holds the mouse pointer for the camera. A finger on the screen brings the controls back at once. |
| **On** | The controls stay hidden while a keyboard or mouse is connected, and the pointer is held whenever you play. With nothing connected the controls are there. |
| **Off** | The controls stay; the pointer is never held, so the mouse does not turn the camera (keys still work). |

The pointer is let go while a menu is open (F2, F5, the pause menu: point and click there) and when the app goes to the
background; it is held again when you play on. Touch controls **Off** is not needed for any of this.

**No buttons on the screen?** A tap on the three dots at the top shows them, whatever hid them: the dots themselves, *On-screen
controls* Off (it goes back to Auto), a keyboard, or a gamepad that is connected. A gamepad connected later hides them again, and
when it goes away they come back. Touch the game while they are hidden and nothing else is in use, and a message says so: at the
first touch when the setting hides them, at the third after the three dots (for a picture or a video, don't touch the screen). With
the dots switched off in the button editor the message names the setting instead: Settings > Controls > On-screen buttons.
`SA_TOUCH_HIDE_OLD=1`: the behaviour before. Which keyboards and mice are connected comes from Android's list of input devices
(`CapturedMouseSurface.java`): external ones only, no touch panel or gamepad that also calls itself one; the log says `a keyboard
or mouse is connected`. `SA_KBM_CONNECTED=0` / `1` sets it for a test.

What a phone starts with is kept in one table: `python3 tools/phone_defaults_check.py --exe build/sa` fails when a default changed.

While the keyboard and mouse are the way of playing, aiming works as on a computer: the right button aims and the mouse
moves the crosshair (free aim), even when Auto lock-on is On for touch and pad (the phone's default). A finger on the screen
or a pad used afterwards brings back that setting's lock-on. Your saved settings don't change (`SA_KBM_AIM=0`: the setting
only).

How (`src/platform/platform_sdl3.cpp`, `KBMPHONE`): the game wants the mouse captured whenever it is played on a phone
(the touch camera drags travel the same way); the system's pointer capture (`SDL_SetWindowRelativeMouseMode` ->
`View.requestPointerCapture`) follows that unless the setting is Off. A held pointer's events reach `onCapturedPointerEvent`
as `ACTION_MOVE` and button presses, which SDL's listener at our pinned commit drops (it reads only hover moves and the
wheel from a mouse), so the camera did not turn and the buttons did not fire: `CapturedMouseSurface.java` (android/shared)
passes them on to SDL as relative motion and button changes. Keys: Android shows a key to the system's input method before the
game, and some (seen: Honor's, Android 16, a Bluetooth keyboard) send a letter key on as a tap of their own virtual keyboard
(down and up at once) however long it is held, so W did not walk while Shift and Ctrl worked. The same surface takes a real
keyboard's keys before the input method (`onKeyPreIme`, `KBMKEYS`); system keys and pad buttons go the old way. SDL also makes
each left click of a mouse a touch (`SDL_HINT_MOUSE_TOUCH_EVENTS`, on by default on Android): while the pointer is held that
touch is dropped, and with the pointer free it no longer counts as a finger, so a shot does not bring the on-screen controls
back. The log says `keyboard in use`, `mouse in use`, `mouse pointer
held for the camera` / `let go` (with SDL's error if the system refused). `SA_KBM_PHONE_OLD=1`: the behaviour before.
Tried 2026-12-22 on a Honor phone (Android 16) with a Bluetooth keyboard and mouse: walking, Ctrl punches, mouse camera,
free aim with the right button.

A game started without the launcher's Play (Android bringing it back after an app update, or the recent apps list after its
process ended) came with no disc and failed with "The disc image could not be read" on a good disc. It now opens the
launcher instead; press Play there (`SAActivity.onCreate`). A disc pushed with adb still starts directly.

### Leaving the game

The settings menu (the gear in the touch controls' top row; or the pause menu's own gear) ends with **Exit to launcher** (a second
tap confirms); **Customize screen** at its top has the button editor. Exit asks the game's loop to end as a closed window does (`platform::exitGame`,
`src/platform/exit_game.cpp`); once the run log is closed (the very last step, so the launcher does not report a crash), `SAActivity` (message `0x8002`) starts `LauncherActivity` with `REORDER_TO_FRONT` and finishes; the
game's process ends with the activity (`onDestroy`), so the next Play starts clean. Every overlay screen has a Back / Close button
and B / Circle / Start / the system Back key (docs/CONTROLS.md "Leaving a screen"). A cut-off disc image in the app's own folder
is explained and can be deleted from the launcher (docs/LAUNCHER.md "A cut-off disc image").

## A second screen

Handhelds with two screens (the AYN Thor is what this was made for) and phones with a second display. **Not run on such a
device yet**: nobody here owns one; what was checked, and how, is below.

- **What it shows**, in San Andreas, in both cities of GTA Stories and in Bully (there also timers, counters, the health of a mission's opponent and a race's display). With no menu open: the game's radar, large, and its weapon, clock, bars, money and stars, each on its own
  light panel, over big buttons with an icon and a word (Trainer menu, Settings, Multiplayer, Achievements). Those parts are then gone from the main picture. Help texts, subtitles, mission
  timers, the crosshair, the pause menu and cutscenes stay on the main screen. A menu (F2, F5, achievements, keyboard map, mods,
  report) opens on the second screen, in the middle, over its full height and as wide as is comfortable to read, with rows for a finger, while
  the game goes on on the main one. On a wide screen (16:9) the HUD stays there, beside the menu; where there is no room for both it is in
  the main picture for as long. There is no big map: the only map picture is the game's own pause menu.
- **Who has the pad.** A menu opened with the pad or a key has the pad, as always. A menu opened by a finger on the second screen is
  worked by fingers only and the pad keeps playing; a text field or "press a key" takes the keyboard and pad back to the menu.
- **Setting.** Display, under its own heading Second screen: Show there (`display.second_screen`): Auto / Off / Menus / Menus and HUD. Auto means menus and HUD, but
  only on a display smaller than about 8.5 inches, so a TV or monitor keeps showing the phone's picture. The row is there
  only while a second display is.
- **What is on it is yours to choose**, on the same page of the settings and under Second screen HUD and Second screen buttons. Second screen layout: Large minimap, Large status, Same size or
  Buttons only. Minimap side: which side it is on. A switch for the minimap, the weapon, the health bars, the clock, the money and the
  wanted level: a part that is off stays on the main screen. Frame rate there (off at the start) puts the frame rate line of Display > Frame rate in a row over the rest instead
  of on the main screen, also while Show frame rate is off. A switch for each button: the four menus, and quick save, quick load,
  screenshot and (GTA Stories) fast forward, which are off at the start. There is room for eight buttons. Parts cannot be dragged about.
- **Which display.** One of the category for presentations first, else any other public display that is on and is not the
  game's own. A display that refuses the window is left alone until the displays change. There is no "swap screens": Android
  gives the window to other displays only, not to the main one; a device whose own menu moves an app between its screens can do
  that, and the game's window is then the one it was moved to.

How it works: `SecondScreen.java` listens to `DisplayManager` and shows a `Presentation` (never focusable: keys, pad and soft
keyboard stay with the game) with a `SurfaceView`; `src/android/second_screen.cpp` hands surface, size, density and fingers to
`src/platform/second_screen.*`; `src/render/second_screen.*` draws a texture of that size, at most 30 times a second (60 with a
menu), and `src/rhi/vulkan/second_output.inl` copies it into a second swapchain of the same device. That swapchain never waits: it
uses mailbox or immediate presentation only (a driver with neither gets no second screen), asks for an image with no timeout and leaves
the picture out when there is none. When a menu opens or closes the last picture stays until the new page is whole (at most about 0.15 s). The HUD parts are drawn again from the game's own draws at the second screen's resolution, with the edges of its small
pictures smoothed (`src/render/gs_hud_second.h`, `sampleSmooth` in `gs_draw.hlsl`), the menus are the same Dear ImGui frame seen at another place (`platform::second::Scope`). The page itself is every
game's: `src/ui/second_screen_page.*`; what a game has for it: `src/game/sa_screen2.*`, `games/stories/common/stories_second.*`,
`games/bully/second_screen.*`
([how to add a game](SHARED_CODE.md#the-second-screen-in-a-game)). A lost surface, a removed display or a paused app closes the swapchain, and the next frame has
everything on the main screen. Without a second display: one display listener in Java and one flag read a frame.

Trying it without such a device:

1. Any phone: Developer options > Simulate secondary displays > 720p (the overlay window stands for the second screen; whether
   touches on it arrive depends on the Android version). `tools/android.py log` shows `[screen2]` lines.
2. A computer: `SA_SECOND_SCREEN=1240x1080@300` starts with a pretend display (no window; its picture: the control command
   `screen2 shot FILE`). `screen2 plug WxH[@dpi] [tv]`, `unplug`, `touch down|move|up|cancel FX FY`, `state`, `buttons`, `parts`, `hide PART` (as if the game did not draw it now), `watch start` and `watch FILE.png` (every picture between the two, small, one below the other) drive it in a running game.
3. `python3 tools/screen2_check.py --exe build/sa --iso DISC --data DATA [--backend vulkan@moltenvk]`: the whole list in one hidden
   game; with a Vulkan build (`SA_RHI_VULKAN=1`) also through the real second swapchain on a headless surface.
   `python3 tools/screen2_check.py --game vcs|lcs --data DATA --pictures DIR`: the same for GTA Stories; `--game bully --iso DISC` for Bully
   (DATA holds a memory card with a save).
   `python3 tools/screen2_layout_check.py`: every layout on seven sizes.
4. A film of both screens, hidden: `record start A.mp4` and right after it `screen2 record B.mp4`; play; `screen2 record stop` and
   `record stop`. Then, side by side at 30 pictures a second:
   `ffmpeg -i A.mp4 -i B.mp4 -filter_complex "[0]fps=30,scale=-2:1080[a];[1]fps=30,scale=-2:1080[b];[a][b]hstack" both.mp4`

## Tested phones

A green **Before you start** check means the phone reports the required features. Performance varies by device and driver.

| Tested by us | Chip | Graphics | Vulkan |
|---|---|---|---|
| Honor PNM-N49 | Snapdragon 8 Elite Gen 5 (SM8850) | Adreno 840 | 1.4 |

That is the only one. Everything else is a guess, or a [player's report](COMPATIBILITY.md#android) (San Andreas):

| Phone or tablet | Status |
|---|---|
| Snapdragon with Adreno 7xx or 8xx, Vulkan 1.3 | should work, not tested by us. Players' reports: a tablet with a Snapdragon 8s Gen 4 plays San Andreas great, a Galaxy A36 (Snapdragon 6 Gen 3) runs it at about 0.75x speed; GTA Stories shows faults on Adreno 740 and 750 |
| Snapdragon with Adreno 6xx | often slow. Players' reports: a Snapdragon 865 holds 60 fps at 1x in GTA Stories and has a low frame rate and glitches in San Andreas. Many have no Vulkan 1.3 of their own and need a [custom driver](#custom-gpu-driver-adreno-only), which can crash (reported on an Adreno 616) |
| **MediaTek (Dimensity, Helio), Google Tensor, Samsung Exynos, Kirin, Unisoc** or Mali, Immortalis, Xclipse or PowerVR graphics | **not tested, no support.** If the required features are present, the app warns before you play (**Don't show this again**, or the switch in Settings > Device, turns that off). It may be very slow, look wrong or not start. We have no such device, so we can't fix faults that show only there |
| **No Vulkan 1.3**, 32-bit, or older than Android 10 | **does not run.** Vulkan 1.1 or 1.2 is not enough. The app says so and does not start the game |

To see what yours has: install the app, **Settings > Device > Show the check**.

## Device support

The game draws with Vulkan. What a phone needs, from the renderer (`src/rhi/vulkan/rhi_vulkan.cpp`):

| | Needed | Without it |
|---|---|---|
| 64-bit ARM (arm64-v8a), Android 10+ (API 29) | yes | the app does not install (Android 10 is the app's minimum, "Which Android versions") |
| Vulkan 1.3 (GPU driver; with the system driver, the loader too) | yes | red: the game can't start |
| `VK_KHR_surface`, `VK_KHR_android_surface`, `VK_KHR_swapchain` | yes | red: no picture |
| `dynamicRendering`, `synchronization2`, `shaderDemoteToHelperInvocation` (Vulkan 1.3), a graphics queue, a D32F depth buffer that can be sampled | yes | red, the feature named |
| `VK_KHR_push_descriptor` | no | yellow: a descriptor set a draw from per-frame pools (slower; `SA_VK_PUSH_DESCRIPTOR=0` forces it on any GPU) |
| `dualSrcBlend` (none on Arm Mali) | no | yellow: the GS blends with ordinary factors (C = As in the colour's alpha, Ad / FIX as the blend constant; alpha above 0x80 stored as 0x80). `PS2X_NO_DUAL_SOURCE=1` forces it |
| `shaderClipDistance` (none on Arm Mali) | no | yellow: the vertex shaders pass the clip values on and the pixel shader drops what is outside. `PS2X_NO_CLIP_DISTANCE=1` or `SA_VK_CLIP_DISTANCE=0` forces it |
| `depthClamp` | no | yellow: depth clipped instead of clamped (small differences) |
| `samplerAnisotropy` | no | the filtering setting has no effect |

The draw vertex shader has no `PointSize` output on Vulkan any more (only the one used for point draws has): the stock
Adreno 840 driver refuses every pipeline with one, which left a black picture on the Stories port. A pipeline a driver
refuses is logged with its result code and state (`SA_PIPE_LOG=1` logs every pipeline that was made).

`SA_VK_DUAL_SOURCE=0`, `SA_VK_DEPTH_CLAMP=0`, `SA_VK_CLIP_DISTANCE=0` and `SA_VK_PUSH_DESCRIPTOR=0` leave the feature off
on a GPU that has it, to try a Mali-like path elsewhere.

**Safe graphics.** After a start with no picture, or a lost GPU device, on the system driver, the app turns on careful
settings for this build of the app: full barriers and copies, no specialised shaders, no early submits, no pipeline cache
(`LaunchGuard.SAFE_ENV`). Settings > Device > Show the check says so and has **Safe graphics off**.

GPU families. What to expect; the tested ones are under [Tested phones](#tested-phones):

| GPU | Expected |
|---|---|
| Adreno 6xx, 7xx, 8xx (Qualcomm) | should work with a Vulkan 1.3 driver, system or Mesa Turnip (the same renderer runs the Stories port on an Adreno 840) |
| Adreno 5xx and older | no Vulkan 1.3 driver: not supported |
| Mali / Immortalis (Arm), Xclipse (Samsung), PowerVR (Imagination) | should start when the device check is green or yellow (Mali: single-source blend and pixel-shader clipping). One Mali-G52 MC2 phone (Android 16, driver r49p1, no push descriptor, clip distance or depth clamp, but with dual-source blend) has run the game, at about 5 fps, and one Mali-G57 MC2 tablet got into the game, both reported by players; no Xclipse or PowerVR has been reported. The check is always yellow on them. Custom drivers are Adreno only |
| The Android emulator (SwiftShader) | a software renderer: starts (no push descriptors: the fallback), far too slow to play |
| The Android emulator on a Mac with `-gpu host` (API 36.1, "Goldfish GFXStream") | draws the game at about 27 to 37 pictures a second (Bully, 2026-12-21). Its driver crashes when objects get names for debugging tools, so none are given there |

### The device check

Launcher > Settings > Device > **Show the check**, also run when the launcher opens and before every Play. The Java side reads
Android, the ABI, memory, make, model and SoC; the native side (`libsaprobe.so`, `src/android/probe/vk_probe.cpp`) runs in
a process of its own (`ProbeService`, `:probe`) so a GPU driver that crashes while it is asked can't take the launcher
with it: it loads Vulkan as the game will (the system driver, or the chosen custom one) and lists the API versions, the
extensions and features above, the graphics queue and the driver's name and version. `DeviceCheck.java` makes the
verdict:

- **green** (Ready): everything needed and wanted is there.
- **yellow** (Should run): something optional is missing and worked around (named, with what it changes), little
  memory, a software renderer, a chip that is not tested (all but Adreno: "Not tested on this chip"), or the check itself crashed or timed out (the game may crash the same way).
- **red** (Not supported): something needed is missing. Play is refused with the reason and what to do (a system
  update; on Adreno, a custom driver), never a black screen.

Before Play the launcher itself looks again at the disc image and the game pack (`launcher/model/readiness.cpp`,
`tools/readiness_check.py`) and does not start with either broken; under the Play button it names low storage (under
500 MB) or a red device check.

Each item says what it means and, for a problem, the fix. **Share report** (or Copy report) gives a text: the app's
version, the phone's make / model / SoC, Android, ABI, memory, the GPU and driver, every extension and feature checked,
the verdict, and after a problem the failure's lines, Android's exit reasons for the game process and the last 40 log
lines with file locations, document links and e-mail addresses removed. It holds no serial number, IMEI, account or
file name.

### When the game can't show a picture

- The window, the Vulkan device, the swapchain or the present pipeline can't be made, or the driver reports the device
  lost: a message box with the exact reason, the GPU, the driver and the renderer's last step (Share report / Close);
  it is written to `files/logs/game.log` and `files/logs/last_failure.txt`, and the game's process ends.
- No frame shown within 45 s of the start (time in the background not counted; `SA_BLACK_SCREEN_WATCHDOG=<seconds>`, 0
  off): the same message with what is known; Share report ends the game, Keep waiting leaves it running.
- Back in the launcher, the problem is shown with **Share report**; Settings > Device > Last problem keeps the last one. A
  start that died before its first frame without any message (a crash) gets the same dialog, as does a crash later on
  (Android 11+ tells the app how the game process ended).
- A game pack that can't be loaded, or a game that gives up with an error code (disc unreadable, wrong disc, ...), writes
  the same report. A pipeline the driver refuses is reported once and the game goes on.

### Custom GPU driver (Adreno only)

As the Switch and PS2 emulators do, an Adreno phone can use a Vulkan driver the player got themselves - Mesa Turnip, or
a patched Qualcomm driver, packaged for Android emulators as a `.zip` with `meta.json` and the driver's `.so` - instead
of the system's, through libadrenotools (BSD-2-Clause, fetched at a pinned commit by `tools/android.py`; its hook
libraries are in the APK). The app ships no driver and downloads none.

1. Settings > Device > GPU driver > **Import .zip** and pick the package (Android's document picker). It is checked (meta.json,
   its `libraryName` present, plain file names, ARM64 libraries, size, `minApi`) and kept in the app's private folder,
   `files/gpu_drivers/<name>/`.
2. Choose it in the list (or System driver). The device check runs again with it, in its own process.
3. Play. The game loads it before its first Vulkan call (`src/android/gpu_driver.cpp`), makes the window's surface
   through it, and logs `[gpu-driver] confirmed ...`.

Safe mode: if the game did not reach its first frame with the custom driver (a crash, a failure report, or the driver
did not load), the launcher selects the system driver again at its next start and says so. **Delete...** removes an
imported driver. On Mali, Xclipse and PowerVR phones the row says "custom drivers: Adreno only". A build without
libadrenotools (offline, or `SA_ADRENOTOOLS=0`) says so and uses the system driver.

#### What is there, exactly

| Part | Where | What it does |
|---|---|---|
| Package format | `GpuDriverZip.java` | the format Switch and PS2 emulators use for Adreno drivers: a `.zip` with `meta.json` (`name`, `libraryName` required; `schemaVersion` 1, `driverVersion`, `vendor`, `author`, `packageVersion`, `description`, `minApi` optional) and the driver's `.so`. One top folder shared by every file is dropped |
| Import checks | `GpuDriverZip.importStream` | streamed to disk (never held in memory), nothing kept if one fails. Refused: a name with a folder inside a folder, `..`, `/` or `\` or a drive letter at the start, a control character, a name twice (also in another case), more than 64 files, one file over 128 MB, more than 256 MB unpacked, `meta.json` over 64 KB or not JSON or with no name, a `libraryName` that is not a plain `.so` name or not in the zip, a newer `schemaVersion`, a `minApi` above this Android, no room on the disk, and every `.so` that is not a 64-bit little-endian ARM64 shared object (`ET_DYN`, `EM_AARCH64`: an x86 or 32-bit library, an executable or a renamed text file). A vendor that is not Qualcomm / Mesa is a warning. 104 checks run on the computer's JVM (`python3 tools/android.py device-check`) with zips built to break each rule |
| Where it lives | `files/gpu_drivers/<name>-<driverVersion>/` | private to the app (the linker refuses shared storage); only `meta.json` and the `.so` files are kept. Importing the same name and version again replaces it |
| Choosing | `GpuDrivers.java`, `DeviceUi.java` | Settings > Device > GPU driver: the list, **Import .zip**, **Delete...**; "System driver (default)" is the revert. The choice is stored per install, so per phone. Another phone has its own list |
| Loading | `src/android/gpu_driver.cpp` | `adrenotools_open_libvulkan` with the hook-library folder (the APK's native library folder), a cache folder, the driver's folder and file name; the returned `vkGetInstanceProcAddr` is what the renderer and the window's surface use (SDL's loader is bypassed). Android 9 (API 28) is what libadrenotools needs; the app's `minSdk` is 29, so every phone that installs it can load a driver |
| Fallback | `LaunchGuard.java`, `device_status.cpp` | `launch_state`: "starting" before Play, "shown" at the first presented frame, "failed" when the game reports a graphics failure. A custom driver whose start is still "starting" or is "failed" when the launcher is back is deselected, **marked as having failed** (the list says "failed last time" and asks before it is chosen again) and the dialog says so. A driver that cannot be loaded at all is logged and the system driver is used for that start (`logs/driver_fallback.txt`) |
| Manual way back | `files/env.txt` | `SA_GPU_DRIVER_OFF=1`: the system driver for the next starts whatever is chosen (a tester's way out when the launcher can't be reached) |
| Logging | `device.json`, the log's first lines | `graphics.gpu_driver_in_use`, `vulkan.renderer.custom_gpu_driver`, and `custom_driver_reports_as_system_driver` (true when a custom driver was asked for but the Vulkan device still says Qualcomm: the driver was not really used), next to the driver's `driverID`, `driverName`, `driverInfo` |

**Compatibility.** libadrenotools replaces the user-mode Vulkan driver, and the open drivers talk to Qualcomm's kernel
driver (**KGSL**, `/dev/kgsl-3d0`): Mesa Turnip (Freedreno) supports Adreno **6xx and 7xx** and, in newer Mesa, parts of 8xx
(Adreno 8-series support is recent; check the driver's own notes); Adreno 5xx and older have no Vulkan 1.3 driver. Patched
Qualcomm drivers must match the phone's generation. A phone whose kernel does not expose KGSL to apps (or whose SELinux
blocks it) cannot use Turnip: the game then fails before its first frame and the safe mode above brings the system
driver back. Not Adreno (Mali, PowerVR, Xclipse, Apple): nothing to import; those use the system driver, and the device
report (docs/DEBUGGING.md) is how they are looked at.

**Where drivers come from (not bundled).** Mesa is MIT-licensed, so redistributing a Turnip build is allowed with the
licence text and a source offer. This repository still ships no driver: a build for Android needs a cross-compile of Mesa
at a pinned commit with the Android NDK and, for most phones, libadrenotools-specific patches (a `libvulkan_freedreno.so`
loadable outside the system's linker namespace), and then a tag of ours would have to follow Mesa's releases. The public
projects players use are the emulators' driver lists - for example the K11MCH1 AdrenoToolsDrivers releases, the strangetea
and Turnip-driver packages of Yuzu / Skyline / Strato forks - and Mesa's own `mesa.freedesktop.org` sources to build one.
We name them and do not download from them. To bundle one later: pin the Mesa commit and build recipe in
`tools/android_pins.py`, add Mesa's MIT notice and a link to the exact source to `THIRD_PARTY_NOTICES.md`, and ship it as an
optional second download, never inside the game pack.

**Missing for a smooth experience (not code-only).** A driver manager screen in the shared launcher (cards with name,
version, size, "failed last time", Use / Delete, an "Import from a link" that is not offered because the app has no
INTERNET permission) belongs to `launcher/` (another task); today the manager is the Java dialog in Settings > Device. A
recommended-driver list needs the bundling decision above.

### Logs for phones nobody here owns (Mali, PowerVR, Xclipse, other Adreno drivers)

Every game log starts with a **device report** and every crash, freeze and bug capture folder, the launcher's failure
report and the Debug bundle carry `device.json` (the same, complete; `docs/DEBUGGING.md`): the phone (make, model,
`ro.soc.*`, board, Android release and API, security patch, build id, ABIs, the GL driver's name from `ro.hardware.egl`), the
CPU (core types with their ARM part ids, top clock of each core), memory, display, battery, thermal zone temperatures, and
for Vulkan: vendor / device ids, API version, driver version (raw and decoded), `driverID` / `driverName` / `driverInfo` and
the conformance version, about 80 features, about 60 limits, memory heaps and types, queue families, optimal-tiling support of the 20
formats the game uses, every extension (and which of the interesting ones are enabled), the surface's capabilities, formats
and present modes, what the renderer decided (push descriptors, depth clamp, dual-source blending, ...) and worked around.
A GL renderer string is not logged: the game opens no GL context; the GL driver's name comes from the system property.
The graphics events - device lost, a swapchain, a shader module or a pipeline the driver refused, with the pipeline's name
and its state - are kept in `device.json` (`gpu_events`) and the failure report's `why`.

## Speed on phones

What the game does to run well on a phone, the switches for measuring it, and how to measure.

**Performance profile.** Settings (F2) > Graphics > Quality and speed > Performance > Performance profile has three buttons that set the frame rate,
render scale, texture filtering, distances and crowds together (`src/core/display/gpu_pick.cpp`):

| | Battery | Balanced | High |
|---|---|---|---|
| Game frame rate | 30 | 30 | 60 |
| V-sync | on | on | on |
| Render scale | 1x | 2x | 2x |
| Edge smoothing (MSAA) | off | off | off |
| Texture detail | bilinear | anisotropic 2x | anisotropic 4x |
| Draw distance | Original | Original | Normal |
| Grass | simple | simple | on |
| Dithering | PS2 pattern | smooth | smooth |
| Traffic / pedestrians / spawn distance | 100% / 100% / 100% (the PS2's) | 125% / 125% / 100% | 175% / 150% / 125% (the computer's defaults) |

On a phone or tablet the first start picks one from the GPU's name and the memory (`recommend`: Adreno 730 and newer,
Immortalis and Apple M-series High; Adreno 640-725, Mali-G7xx / G77 / G78, Xclipse, Apple A-series Balanced; older and
software renderers Battery; under ~7 GB at most Balanced, under ~5 GB Battery), applies it once, says which in a
message and remembers it in `sa.ini` (`profile.first_pick`); after that the settings are the player's. The buttons'
help names the profile the current values match and the one recommended for the device. `SA_PROFILE=battery|balanced|high`
applies one at the start of a run (env.txt). The app's `sa.ini` is its own (`files/sa.ini`): nothing of a computer's
settings comes over. `python3 tools/profile_check.py` checks the pick for made-up devices on a computer.

**Threads.** The game thread (the EE), the render worker, the GS stage and the window's thread are moved off a slow
little-core cluster when the phone has one (a cluster whose top clock is under 70% of the fastest; on a Snapdragon 8
Elite every core is big and nothing is restricted) and get nice -10; the sound thread -16 (`src/android/power.cpp`,
logged as `[power] thread ...`). `SA_AFFINITY=big` (default), `prime` (the game thread on the fastest cluster only) or
`off`; `SA_THREAD_NICE=<-20..0>` (0: priorities left alone). The ADPF performance hint session over the same threads
(`SA_ADPF=0`: off) and the thermal readings were there before.

**Shader pipelines.** Every Vulkan pipeline the driver compiles is kept in a pipeline cache that is saved to the app's
cache folder (`cache/vk_pipelines.bin`, 5 s after the last new pipeline and at exit) and handed back at the next start,
so an effect seen once no longer stalls the render thread the next time. A file from another GPU or driver is not used.
`SA_VK_PIPELINE_CACHE=0` turns it off, `=<file>` puts it elsewhere (also on the desktop, where it is off by default).

**Compiler.** `tools/android.py` builds Release (`-O2`, `-march=armv8-a -moutline-atomics`), without LTO by
default. ARMv8.0 is the baseline because Vulkan 1.3 does not imply ARMv8.2: a Snapdragon 662 or 680 (Cortex-A73 and A53,
issues #13 and #15) has no LSE atomics and no RDM, and a build for `armv8.2-a` stopped there with SIGILL (the recompiler, the
game's own libraries). `-moutline-atomics` makes every atomic a call of clang's `__aarch64_*` helper, which uses the LSE
instruction where the CPU has it (decided once at start from `AT_HWCAP`) and an `ldxr` / `stxr` loop where not, so newer
phones keep LSE. It covers `libmain.so`, the pack (made on a computer or on the phone: the kit carries the flags), and the
recompiler and analyzer that ship as `libps2recomp.so` / `libps2analyzer.so`; the launcher, the probe and FFmpeg (which
picks its dot-product code by `HWCAP` itself) use the NDK's own ARMv8.0 default. `tools/android_arch_check.py` proves it: it
disassembles every `.so` of the APK (and of a `.apk` / `.sapack`) with the NDK's `llvm-objdump` and fails on an LSE
instruction outside the helpers, `sqrdmlah`, fp16 arithmetic, `sdot` / `udot`, `ldapr` or a pointer-authentication
instruction that is not a hint; `--self-test` checks the checker against two tiny programs.

Cost on newer phones (measured on an M-series Mac with one compiler, the helpers supplied by hand because Apple's runtime has
none): an uncontended `fetch_add` takes 0.98 ns with inline LSE and 0.98 ns through the helper (call, flag test, LSE
instruction); the game's roughly 1900 atomic sites (reference counts, the frame counters in `ps2perf::closeFrame`, the draw
submit) become calls and none sits in a loop of the recompiled code, whose pack has no atomic at all. Two A B B A game runs
at a load average of 14 to 61 were too noisy to show a difference either way.

A pack says which baseline it was built for (`pack.json` `arch`). The app on an ARMv8.0 phone (`AT_HWCAP` without
`ATOMICS`, `ASIMDRDM` or `CRC32`) calls a pack that is not `armv8.0` old ("Made for newer phones: make it again with this
version of the app") and does not start it; a pack without `arch` (made before the field) counts as `armv8.2`. A newer phone
accepts both. The interface id does not change for this: it is a hash of the runtime's headers only, so a pack made by an
earlier version with the same headers loads on a newer phone as before. For measurements: `SA_ANDROID_LTO=THIN`, `SA_ANDROID_OPT=3`, `SA_ANDROID_ARCH=<march>`,
`SA_ANDROID_FLAGS="<flags>"` and `SA_ANDROID_TREE=<suffix>` (a build tree of its own, so variants don't rebuild each
other), for both `build` and `pack`:

```sh
SA_ANDROID_LTO=THIN SA_ANDROID_TREE=-lto python3 tools/android.py pack --out build/android/out/pack-lto.sapack
SA_ANDROID_LTO=THIN SA_ANDROID_TREE=-lto python3 tools/android.py build
```

A ThinLTO pack takes ~11 min from nothing on a 15-core Mac (the plain one ~7 min); the runtime ~2 min either way. The
pack's interface id does not depend on these choices, so any pack goes with any APK of the same source.
`python3 tools/android.py pack --opt lto` (or `build --opt lto`) is the same as those two variables; `--opt quick` is the default
(no LTO: the pack's link stays short, and a changed file rebuilds in minutes).
`-ffast-math` is never used (the PS2's floating point is emulated exactly).

**Measuring.** With `PS2X_CONTROL=1` in `env.txt` the game listens on a local socket (`@sa_control`; the app has no
network permission); `adb forward tcp:51031 localabstract:sa_control` makes `PS2X_CONTROL_PORT=51031 python3
tools/gamectl.py perf` work against the phone, as against a hidden desktop run (`game_ms`, `render_ms`, `wait_ms`,
`worker_ms`, `gs_ms`, `host_fps`, `audio_ms`, ...). `PS2X_PERF_LOG=<file>` records the CSV and writes a `[perf]` line
every 5 s to the log (with the longest host frame, the render worker's and the GS stage's busy time).
`env.txt` lives in the app's private folder: `adb shell run-as io.github.batinium.sarecomp sh -c 'cat > files/env.txt'
< env.txt`. `PS2X_RHI_STATS=1` adds the renderer's pipelines made and their time per 5 s.

**Measuring a phone: pitfalls** (`tools/android_perf.py` runs a profile x place tour over the control channel):

- Put `PS2X_FRAME_STATS=0` in `env.txt` next to `PS2X_CONTROL=1`: the control channel otherwise turns on the brightness
  probe, whose read-back waits for the GPU every frame and lengthens every frame time.
- A new game starts in a mission and a long way from a clean free-roam state: the tool turns on god mode and never-wanted
  (a death moves the player to a hospital and the scene is no longer the one asked for), freezes the clock and logs the
  player's position for every scene. Use `game_fps` / `frame_ms`; `game_ms` reads about 38 ms for the first minutes after
  a launch whatever the scene is.
- The first two minutes after a launch or a long teleport are slower while the area streams in: sample after >= 2 minutes.
- Phones cap their own clocks (a Honor Magic V6 / Snapdragon 8 Elite Gen 5: the 3.6 GHz cores held to ~2.0-2.2 GHz and the
  two 4.6 GHz cores to 1.0-2.2 GHz while the game ran, charging, skin ~38 C): compare runs made in the same hour only.
- Pinning the game thread and the render worker to the prime cores was tried (game thread 39-43 ms against 18-22 ms) and
  dropped: the prime cluster's cap was the lowest of all.

## Power and heat

**30 fps when hot** (F2 > Display > Advanced > Frame rate, on by default; `display.hot_30`, `SA_COOLING=0` off). When Android reports
thermal status *severe* or worse, the game holds 30 fps. It returns to your frame rate after a minute below severe.
*Moderate* does not count: a fast phone sits there in normal 60 fps play. A short note on screen says when the hold starts
and ends (`src/game/sa_cooling.cpp`, logged as `[power] cooling ...`).

- Your saved **Game frame rate** is never changed; only the running rate is. Every choice above 30 is held, including
  Match display and Unlimited. At 30 there is nothing to do.
- Change the Game frame rate while it is held and yours applies at once; the hold stays away until the phone has been
  below severe for a minute (or you turn the row off and on).
- Frame interpolation does not run at 30 fps, so it pauses with the hold and comes back with your rate. Lossless Scaling
  frame generation stays as you set it and works from the 30 real frames (60 shown at 2x). A separate capture app is not
  affected by anything but the lower rate.
- Needs Android 11 (the thermal status). The phone may still lower its clocks by itself.

To try it without heating the phone: `adb shell cmd thermalservice override-status 3`, then
`adb shell cmd thermalservice reset`. `python3 tools/cooling_check.py` checks the rules on a computer.

## Frame generation (LSFG): bring your own Lossless.dll

The game can make in-between pictures itself with the frame generation of Lossless Scaling (the "LSFG" shaders), through a
Vulkan port of Eden's and lsfg-vk's code (`src/rhi/vulkan/lsfg`, GPL-3.0-or-later). **The shaders are not part of this
game.** They are read at run time from the `Lossless.dll` of a Lossless Scaling that **you own**; the game does not include,
download or link it, and does nothing until you choose a file. Without a DLL the switch stays off.

- **Choose the DLL.** Launcher > Settings > Graphics > Frame generation (Lossless Scaling) > Choose Lossless.dll... (a system file
  chooser; the DLL is in the Lossless Scaling folder, about 7.5 MB, copy it to the phone first), or in the game F2 > Display >
  Frame generation > Choose Lossless.dll.... The file is copied into the app's private folder (`files/lsfg/Lossless.dll`, with
  its original name and SHA-1 in `Lossless.dll.info`); the original stays where it is. Remove deletes the copy only. For a
  test, `SA_LSFG_DLL=/path/Lossless.dll` in `env.txt` names a file directly.
- **Status.** The line under the rows says what is kept (name, size, SHA-1) and whether the shaders were found in it
  ("shaders found": a Lossless.dll of another version can lack them).
- **Settings.** On / Off (`display.lsfg`, `SA_LSFG`), 2x / 3x / 4x pictures per game frame (`display.lsfg_mult`,
  `SA_LSFG_MULT`) and the motion search's detail 25-100 % (`display.lsfg_flow`, `SA_LSFG_FLOW`; lower is cheaper). Turning it on
  turns the game's own Frame interpolation off (and the other way round): two in-between mechanisms never run on the same
  frames. The same rows are in the launcher (applied at the next start) and the game (applied at once).
- **Cost.** It runs on the GPU in the same frame as the game's, so it only helps when the game's frame rate is limited by the
  CPU (the render worker, see "Speed on phones") and the GPU has room. Not guaranteed on every GPU: the shaders need Vulkan
  features some drivers lack (the log says `[lsfg] frame generation unavailable: the GPU lacks ...`).

## Using Lossless Scaling or similar apps

Some Android apps (Lossless Scaling and others of the kind) capture another app's picture through the system's screen
capture and draw a scaled or in-between-frame version over it. This game does not include such an app, no code of one, and
none is tested by us: it is something you install and run yourself, and what it does with the picture is its own. What the
game does for it:

- **The window can be captured.** The game's window is never marked secure (`FLAG_SECURE` is cleared explicitly in the
  activity) and carries no protected-content layer. The screen stays on while the game runs.
- **It does not step aside.** An overlay window on top of the game does not pause it; the game pauses only when its activity
  goes to the background (home, recents, another full-screen app). The launcher's "after launch" choice does nothing on
  Android (the game's activity covers the launcher), so there is nothing to minimise.
- **One button sets the rest.** Settings (F2) > Display > Frame generation > External frame generation / scaling > Apply sets: a fixed frame rate (30 or
  60, your choice in "Frame rate for the app"), V-sync on (frames wait for the panel, so frame times are even and no finished
  frame is thrown away), the game's own Frame interpolation off, the Upscaler off, Render resolution 100 %, Render scale
  1x (the original's resolution: the cheapest input), edge smoothing off. "Hide the on-screen controls" also turns the touch
  buttons off so they are not stretched or smoothed with the picture (play with a gamepad; the top row of hide / settings /
  trainer stays). The Performance profile buttons set the frame rate and scale again if you want to go back.

Recommended: 30 fps in, the app's 2x (60) out, on a phone that cannot hold 60 anyway (see "Speed on phones": the game is
bound by its render worker, 20-40 fps in the heavy scenes). A steady 30 is easier on the app than a cap the phone misses.
Set the app's own options (capture size, scaling type, frame generation factor) as that app describes; its picture is
delayed by at least one game frame, which adds input latency.

What we do not guarantee: that any particular app works, how it looks, its latency, its battery and heat cost, or that a
capture app's permission prompts leave the game running. Report what you find with the app's name and version.

## Intro movies

The Rockstar logos and the intro (`VCNTSC.PSS`, `OPEN1.PSS`) are skipped by default on Android (F2 > General > Start-up >
Skip splash videos; on the desktop they play by default). With them on, the boot no longer hangs: both movies run in
real time (about 15 s and 89 s; Start skips the intro) and the game goes on to the first cutscene. Their picture and
sound come from the MPEG stub (shared code, verified on the desktop); not checked on a phone yet. `docs/PS2RECOMP_PATCHES.md` has
the details (the movie player's yields and its end of stream).

## Other native pieces

From the same Android host as the Stories port, renamed for this project (`sa_android`):

- `android_log.cpp`: stdout / stderr to logcat (tag `sa`) and `files/logs/game.log`.
- `gamepads.cpp`: every SDL gamepad looked at, non-controllers ignored, button presses decide who plays player 1 and 2
  (`docs/CONTROLS.md` "Which controller is which player").
- `power.cpp`: an ADPF performance hint session, thermal readings (`SA_ADPF=0` turns the hints off) and the busy
  threads' cores and priorities ("Speed on phones").
- `stats.cpp`: the graphics chip's time a frame and the log's frame line every 30 s ("The numbers behind the frame rate strip").
- `game_main.cpp`: `SDL_main`, which reads `env.txt`, opens the game pack and runs
  `main.cpp`'s main.
- `pack_abi.h`, `pack_loader.cpp`, `pack_entry.cpp`: the game pack's interface, the loader (in `libmain.so`) and the
  pack's entry point (in `libsa_game.so` only).

## The numbers behind the frame rate strip

F2 > Display > Frame rate > Show frame rate is the same small strip as on a computer, drawn by the game itself (`src/ui/stats_bar.cpp`;
[SETTINGS.md](SETTINGS.md#frame-rate-strip)). No Java view draws numbers any more. With *What it shows* on Detailed a phone adds:

| Number | From | How often |
|---|---|---|
| GPU ms | `sa_android::gpuFrameMs()` (`src/android/stats.cpp`): timestamps of the Vulkan renderer, asked for with `wantGpuFrameMs` while the strip is on (and by the log line, `SA_FPS_LOG`) | averaged over half a second |
| cool, warm, hot, too hot | `sa_android::thermalStatus()` (`src/android/power.cpp`): Android's thermal status none, light, moderate, severe and above | read once a second for the game's "30 fps when hot" anyway |
| battery | `platform::batteryPercent()` (SDL) | every ten seconds at most |

It keeps to the safe area and a little off the edge, stands beside the touch buttons and takes no touches. The CPU clock, memory,
temperature and watts of the overlay in GTA Stories' app up to 0.3.4 are not shown; a problem report has the memory and the build.

## What is verified

- The split: `libmain.so` builds and links (`--no-undefined`) with no generated code at all, and holds none of its
  symbols; `libsa_game.so` (the whole recompiled game) links against it with `--no-undefined`; the APK holds no pack.
- `tests/pack/run.py` (macOS / Linux): the real loader and pack entry point with stand-in packs through `dlopen` - a
  missing pack, a library that is no pack, another interface id and another executable are refused with their
  messages; a good one is attached and its table and overlays reached.
- The single-library build (`--personal`): `libmain.so` with the whole recompiled game and `libsmoke.so` compile and
  link for arm64-v8a with NDK 28.2 (API 29, `c++_static`), and the APK builds and is signed with the debug key.
- The desktop's changed files still compile for macOS.
- On the Android emulator (API 36.1, arm64): the APK installs, the launcher draws and takes taps, and the graphics test
  starts - SDL's activity loads `libsmoke.so`, `SDL_main` runs - then stops at the renderer's check because the
  emulator's Vulkan (SwiftShader) has no `VK_KHR_push_descriptor`, which the Vulkan backend needs. Phones with
  Vulkan 1.3 drivers have it; the emulator cannot show the game or the controls over it.

- On the emulator (2400 x 1080, 420 dpi) after the controls' redesign: the launcher (no How to play row), Controls >
  Edit layout with the on-foot, vehicle and menu buttons drawn as above, a group dragged and Reset; the game pack pushed
  with adb imported by the launcher and loaded by the game (interface id checked, its entry points attached) before
  the game stopped at the disc (a stand-in file). `tools/android.py touch-check` passes.
- The boot movies on the desktop (macOS, hidden run, movies on): both play in real time with their picture and sound
  and the boot reaches the intro cutscene; Start skips the intro (`tools/movie_check.py`).

- Bully on the Android emulator (API 36.1, `-gpu host`, 2026-12-21): the disc and the pack chosen from Downloads with Android's picker, the
  first cutscene, walking with the stick, the settings, the trainer, the button editor, turning to landscape, the launcher's orientation
  choice. San Andreas' app from the same source over one built before it: installs as an update and keeps its files.
- A picked file in Downloads can be read only through its descriptor; opening `/proc/self/fd/N` again is refused there.
  `sa_util::openRead` (`src/util/file_io.h`) is the way to read one, `src/disc/iso_image.cpp` maps the disc the same way.

- `tools/android.py device-check`: the device check's verdicts for made-up phones (an Adreno 740 with Vulkan 1.3 green;
  a Mali without push descriptors or dual-source blend yellow with the reason and a fix; Vulkan 1.1, a missing required
  feature, no Vulkan library, x86 red and blocking Play; a crashed check yellow), the report's scrubbing and the safe
  mode's decisions. The app's native libraries (with libadrenotools, the probe and its hooks) compile for arm64 and the
  Java compiles; the changed shared renderer files compile for macOS.

- The shared launcher on Android: `python3 tools/android.py launcher-check` compiles and links `libsa_launcher.so` for arm64
  with NDK 28.2 (SDL3, FreeType from sources, the bundled font, the Vulkan renderer, the JNI bridge; it exports `SDL_main`
  and `LauncherBridge`'s entry points, needs no fontconfig), the app's Java compiles against `android.jar` with SDL's
  activity classes, and `tools/android.py device-check` (with `GameStart`) and `mods-check` pass. On the desktop the same
  launcher code gives byte-identical screenshots to the build before this change (native backend, desktop and phone sets),
  its self-test checks the document hooks, and `tools/pack_status_check.py` imports deflated packs through the streaming
  inflater.

- The native touch controls (shared C++ core) on macOS in a hidden run with synthetic SDL touches: drawn on foot, in a
  car, in the pause menu, left-handed and in the editor; the stick moves CJ, GAS and the stick drive and steer a car,
  a drag on the free half turns the camera, the D-pad drives the pause menu, an editor drag moves a group; keyboard
  driving unaffected with them off. `tools/touch_check.py` passes; the default layout matches the Java one exactly.

These checks run on a computer; they do not replace a try on your own phone. Expect problems; this is a prototype.

## Saves: import and export

The launcher's **Saves** page is on the phone too, in C++ (`launcher/model/saves_native.cpp`; no Python on a phone, so the list,
Back up now and Restore are native there as well, in the same zip format as `tools/backup.py`). The card is
`files/userdata/mc0/BASLUS-20946GTA50000/`. **Import a PS2 or PC save** (and **Import a save folder**) opens Android's document picker (a file is copied
into the app's cache first, like a mod, then read); it takes a PS2 save, a .psu or .max file, a save folder, a .zip or a PS2 memory card image,
checks it, backs the card up first and adds the saves in free slots, writing `.ps2x-order` itself (the game lists the folder in
that order; `docs/PS2RECOMP_PATCHES.md` MemoryCard.cpp). **Export my saves (zip)**, **Export as a memory card image (.ps2)** and the **Export** button on a save's row (a zip or a .psu of that
one save) write the file to `files/share/` and open the share sheet. All of it is `docs/SAVES.md`. A card moved by hand (`adb`, a file manager) works too if `.ps2x-order` is
beside the saves; without it the game lists the icon files, the data file and then the saves by name.

When a mod replaces `main.scm` the game keeps its saves on another card (`mc0_scm<fingerprint>`, `src/main.cpp`), so the import
puts them in `mc0`, where the unmodded game looks.

## Update check

The launcher tells you about a new version on Home. Rules are the shared C++ ones (`src/util/update_check.*`, docs/LAUNCHER.md
"Update check"); Java only moves the bytes: `UpdateFetch.java` (reached through `LauncherBridge.updateGet` and the hook
`phone::UpdateHooks`, `launcher/model/phone_hooks.h`) does one HTTPS `GET` of `update::url()` with the generic User-Agent, 4 second
connect and read limits, a 512 KB cap, https only and no redirect to another host. It runs on a thread of its own, at most once a day
(a failure again after 6 hours), only while **Settings > Updates > Check for updates** is on. Nothing personal is sent.

- Home shows a small pill, **Update vX.Y.Z**. Open it and press **Download it** to fetch the APK for this app from the project's GitHub
  release. The app checks the named SHA-256 in the release notes before offering **Install**. Android asks you to confirm the installation.
  If Android asks for permission to install from this source, grant it in Settings, return and press **Install** again. Android checks the
  package identity, signing key and version. An app signed with a different key cannot be updated this way. Keep your existing app and data.
  Your disc, saves, settings, game packs and build cache remain in place during an in-place update.
- **Download changes.** When a release also lists a `.dtd` patch named for the installed version
  (`...-<installed>-to-<new>-Android-arm64.dtd`, made by the maintainers from the two signed APKs) with a SHA-256, the panel offers
  **Download changes (size)** next to **Full APK (size)**. The app downloads the patch, rebuilds the new APK from the installed one
  (`ApkDelta.java`, the DTD1 format DiscTailor uses too), and checks the patch hash, the rebuilt APK's size and SHA-256, the package name, a
  strictly newer version and the same signing certificate before **Install**. Any failure removes the temporary files and offers
  the full APK. Android still asks you to confirm. Apps older than the first version with this reader only offer the full APK.
- **Only for a release with a newer APK.** 0.1.1 shipped the 0.1.0 APK, so a version number alone would offer an update that
  is not one. The phone offers an update only when the release notes carry the line `APK: X.Y.Z` (the version of the attached APK)
  and it is newer than the installed app; no line, or an older or equal version, shows nothing.
- **The game pack.** With a pack installed, the panel says whether it has to be made again ("that takes hours"), from the notes' line
  `Pack interface: <id>` (the id the app compares to call a pack old; `Pack revision: N`, see docs/RELEASING.md). Same id: "still works". No such line: nothing is said.
- The pill stays until the app is updated (no "Not now"); with no connection it shows the last newer release it saw. iOS has no
  check (the code is the same; it needs a hook like Android's).
- **New in X.Y.Z**: once after an update, one sentence from `NEWS`, compiled into the app; in the place of the line under the name, gone at the next start.

## Not done yet

- Settings profiles: the game's F2 Profiles page works on the phone (shared C++; export / import through `files/profile-exports` and
  `files/profile-imports` with `adb` or the Files app). The app launcher's own Profiles page is not built yet.

- **Pack and app** are compared by interface id, table layout, revision and processor (hard), and by content id (soft: "a newer
  pack is available"); the commit in `pack.json` is only shown. `SA_PACK_CONTENT`, `SA_PACK_LAYOUT` and `SA_PACK_MIN_REVISION` set the
  app's side for a test on a computer; an app that does not know its content id (a desktop run) calls no pack newer.
- **Pack and processor** is checked the same way (`arch`, "Compiler" above): an ARMv8.0 phone refuses an `armv8.2` pack (or one
  with no `arch`), the code `arch`; `SA_PACK_CPU=armv8.0|armv8.2` sets the phone's baseline for a test on a computer.
- **A program that dies with SIGILL on the phone** (the recompiler, clang) ends the build with its own sentence: update the
  app, then Continue; the log has "killed by SIGILL". The game's own SIGILL on Android says the same. Neither text sends the player to a pack made
  on a computer: that helps only when the pack comes from the same version as the app, and the SIGILL is not in the pack.
