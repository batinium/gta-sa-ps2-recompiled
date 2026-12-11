# Android

A build of the game for arm64 Android phones with Vulkan 1.3 (installs from Android 10; most phones need Android 13 or
newer for Vulkan 1.3, see "Which Android versions"): the same source, SDL3
platform layer, Vulkan renderer and recompiled game code as the desktop build, as an APK with a launcher and on-screen
touch controls, plus a **game pack** - the code recompiled from your own disc - that you prepare on your computer and
import into the app. Everything Android-only is marked `[android]` in the code and guarded by `__ANDROID__`; the
desktop builds are unchanged.

Status: **early build**, run far less than the desktop game. **Only Snapdragon devices have been tested** (a phone with
a Snapdragon 8 Elite Gen 5); devices with other chips may not work. GPUs and drivers differ widely; "What is verified"
below lists what the automated checks cover.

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
- **No disc data.** The app asks for your disc image (`.iso`) and reads it in place through Android's document picker;
  nothing is copied out of it into the APK or the repository.
- For building the pack on the phone (below): the recompiler and analyzer (`libps2recomp.so`, `libps2analyzer.so`,
  without the Sony SDK symbol table) and `assets/phonebuild/kit.tar` (scripts, headers, the NDK's arm64 sysroot). No
  compiler: the phone downloads one when asked. `SA_PHONE_BUILD=0` leaves all of it out. No Vita pieces.

So the APK itself can be shared. The game pack can't: it is made from your disc, for you.

## The game pack

The game's code is translated from your own disc and compiled, on your computer or on the phone itself (below). The
result is one file, `GTASARecompiled-pack.sapack`:

| In the file | What it is |
|---|---|
| `libsa_game.so` | the recompiled EE code (`generated-sa/ee`), the VU1 microprograms (`generated-sa/vu1`), the `.NM` code overlays (`generated-sa/overlays`) and the pack's entry point (`src/android/pack_entry.cpp`), for arm64 |
| `pack.json` | format, game, the **interface id** of the runtime it was built against, the SHA-1 of the `SLUS_209.46` it came from, the source version, the library's size and SHA-256 |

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
`pack_abi.h`, made by CMake for both libraries (`sa_pack_abi.txt` in the build tree; the APK has it as
`BuildConfig.SA_PACK_ABI`, shown under About). The app and the pack must come from the same version of the source:
after updating it, prepare the pack again.

## Build the pack on the phone

Setup > Game pack > **Build on this phone**. Needs the disc chosen, about 2.5 GB free, a charger and about an hour.

1. The first time, the screen names what will be downloaded (about 90 MB from `packages-cf.termux.dev`) and waits for
   **Download and build**. The package list comes first and the newest packages it names are fetched (Termux removes old
   files, so nothing is pinned), each checked against the list's SHA-256; clang, lld and libllvm must be one version. An
   interrupted download goes on where it stopped.
2. A foreground service (`BuildService`, its own process) runs `tools/device_pack.py`: recompile, compile, link, pack.
   It goes on with the app closed or the screen off, waits while Android reports the phone as severely hot, and a stopped
   build continues with what was already compiled.
3. The next time the launcher is on screen it imports the pack like a chosen file and removes the generated code. The
   tools stay for the next update of the app.

Android lets an app run downloaded programs only through `/system/bin/linker64`, and its compiler cannot start the
linker there, so the runner starts both itself. The job is shared C++ (`launcher/model/phone_build.h`,
`python3 tools/phone_build_check.py`); Java only keeps the phone awake, shows the notification, and does HTTPS and xz.
If Termux changes its packages in a way the build cannot take, or the server is gone, the computer route above still
works.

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
| Vulkan 1.3 (`dynamicRendering`, `synchronization2`) | 33 on most phones | **not** enforced by `minSdk`: the manifest asks for `android.hardware.vulkan.version` 1.3 (an installer that honours it refuses the phone), and `DeviceCheck` refuses with a plain message when the loader or the GPU driver is below 1.3 |

So Android 10-12 phones can install the app, and almost all of them are then refused by the device check at the Vulkan step
("Your Vulkan is 1.1; the game needs Vulkan 1.3"), never by a crash. A phone below Android 10 is refused at install (the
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

The app is `build/android/out/GTASARecompiled-debug.apk` (about 8 MB; `libmain.so` about 12 MB unpacked), the pack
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
fine to try, not to hand out). The output is `build/android/out/GTASARecompiled-release.apk` (`--aab`: also
`GTASARecompiled-release.aab`; not needed for sideloading).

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
features (`--caps mobile`): Home with Play and the disc and game pack cards, Setup's disc and pack steps, Mods, Settings
(language, drawing, **Device**, the data), all laid out for a finger (docs/LAUNCHER.md "Touch"). It is `libsa_launcher.so`,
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
| `ModsFolder` | the chosen mods folder and the drop folder (`Android/data/<app>/files/mods`), copied into the game's inbox on every resume of the launcher and the game | - (the shared inbox takes it from there) |
| `SAActivity`, `TouchControls` (retired) | the game's activity; its Intent's disc and switches | - |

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
  Settings > Touch controls.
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
never waits for it), the picture is letterboxed again at once (docs/CONTROLS.md "Turning the device"). The orientation
is one switch: `GAME_ORIENTATION` in `SAActivity.java` and `android:screenOrientation` of `SAActivity` in the manifest
(`fullSensor`; `sensorLandscape` in both brings the landscape lock back). The launcher and the retired Java layout
editor keep their own orientation settings.
The hinge: `SAActivity.java` reads the hinge-angle sensor (`Sensor.TYPE_HINGE_ANGLE`, on foldables that have one) and the
display's rotation and passes both to native code (`nativeFold`); opened past 30 degrees the controls keep off the fold
(a book-style fold runs top to bottom in the display's natural orientation, across when turned). This uses the platform
sensor, not Jetpack WindowManager (the app has no AndroidX); a device without the sensor gets no fold avoidance. The
launcher is not locked to landscape by the code; the manifest's orientation for it is the system's.

**Java's share** is a bridge only (docs/PLATFORM_RULES.md):

- `TouchControls.java` (retired, below) hands the Java launcher's old Controls settings (mode, size, opacity, vibrate,
  and moves made in the old Java editor) to the native controls when the game starts (`nativeSyncPrefs`); the shared
  launcher has no such rows any more, so the game's own Settings > Touch controls (and its Edit layout) are the place, and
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

### Leaving the game

The settings menu (the gear in the touch controls' top row; or the pause menu's own gear) ends with **Exit to launcher** (a second
tap confirms) and **Edit controls** just above it. Exit asks the game's loop to end as a closed window does (`platform::exitGame`,
`src/platform/exit_game.cpp`); once the run log is closed (the very last step, so the launcher does not report a crash), `SAActivity` (message `0x8002`) starts `LauncherActivity` with `REORDER_TO_FRONT` and finishes; the
game's process ends with the activity (`onDestroy`), so the next Play starts clean. Every overlay screen has a Back / Close button
and B / Circle / Start / the system Back key (docs/CONTROLS.md "Leaving a screen"). A cut-off disc image in the app's own folder
is explained and can be deleted from the launcher (docs/LAUNCHER.md "A cut-off disc image").

## Device support

The game draws with Vulkan. What a phone needs, from the renderer (`src/rhi/vulkan/rhi_vulkan.cpp`):

| | Needed | Without it |
|---|---|---|
| 64-bit ARM (arm64-v8a), Android 10+ (API 29) | yes | the app does not install (Android 10 is the app's minimum, "Which Android versions") |
| Vulkan 1.3 (loader and GPU driver) | yes | red: the game can't start |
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

GPU families. What to expect, not a list of tested devices:

| GPU | Expected |
|---|---|
| Adreno 6xx, 7xx, 8xx (Qualcomm) | should work with a Vulkan 1.3 driver, system or Mesa Turnip (the same renderer runs the Stories port on an Adreno 840) |
| Adreno 5xx and older | no Vulkan 1.3 driver: not supported |
| Mali / Immortalis (Arm), Xclipse (Samsung), PowerVR (Imagination) | should start when the device check is green or yellow (Mali: single-source blend and pixel-shader clipping; none of the three has been run). Custom drivers are Adreno only |
| The Android emulator (SwiftShader) | a software renderer: starts (no push descriptors: the fallback), far too slow to play |

### The device check

Launcher > Settings > Device > **Show the check**, also run when the launcher opens and before every Play. The Java side reads
Android, the ABI, memory, make, model and SoC; the native side (`libsaprobe.so`, `src/android/probe/vk_probe.cpp`) runs in
a process of its own (`ProbeService`, `:probe`) so a GPU driver that crashes while it is asked can't take the launcher
with it: it loads Vulkan as the game will (the system driver, or the chosen custom one) and lists the API versions, the
extensions and features above, the graphics queue and the driver's name and version. `DeviceCheck.java` makes the
verdict:

- **green** (Ready): everything needed and wanted is there.
- **yellow** (Should run): something optional is missing and worked around (named, with what it changes), little
  memory, a software renderer, or the check itself crashed or timed out (the game may crash the same way).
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

**Performance profile.** Settings (F2) > Graphics > Performance > Performance profile has three buttons that set the frame rate,
render scale, texture filtering, distances and crowds together (`src/game/sa_profile_pick.cpp`):

| | Battery | Balanced | High |
|---|---|---|---|
| Game frame rate | 30 | 30 | 60 |
| V-sync | on | on | on |
| Render scale | 1x | 2x | 2x |
| Edge smoothing (MSAA) | off | off | off |
| Texture detail | bilinear | anisotropic 2x | anisotropic 4x |
| View / detail distance | 100% / 100% | 100% / 100% | 125% / 125% |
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

**Compiler.** `tools/android.py` builds Release (`-O2`, `-march=armv8.2-a`, every Vulkan 1.3 phone), without LTO by
default. For measurements: `SA_ANDROID_LTO=THIN`, `SA_ANDROID_OPT=3`, `SA_ANDROID_ARCH=<march>`,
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

**30 fps when hot** (F2 > Display > Frame rate, on by default; `display.hot_30`, `SA_COOLING=0` off). When Android reports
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

- **Choose the DLL.** Launcher > Settings > Frame generation (Lossless Scaling) > Choose Lossless.dll... (a system file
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
- **One button sets the rest.** Settings (F2) > Display > External frame generation > Apply sets: a fixed frame rate (30 or
  60, your choice in "Frame rate for the app"), V-sync on (frames wait for the panel, so frame times are even and no finished
  frame is thrown away), the game's own Frame interpolation off, the Upscaler off, Render resolution 100 %, Render scale
  1x (the original's resolution: the cheapest input), edge smoothing off. "Hide the on-screen controls" also turns the touch
  buttons off so they are not stretched or smoothed with the picture (play with a gamepad; the top row of hide / pause /
  settings stays). The Performance profile buttons set the frame rate and scale again if you want to go back.

Recommended: 30 fps in, the app's 2x (60) out, on a phone that cannot hold 60 anyway (see "Speed on phones": the game is
bound by its render worker, 20-40 fps in the heavy scenes). A steady 30 is easier on the app than a cap the phone misses.
Set the app's own options (capture size, scaling type, frame generation factor) as that app describes; its picture is
delayed by at least one game frame, which adds input latency.

What we do not guarantee: that any particular app works, how it looks, its latency, its battery and heat cost, or that a
capture app's permission prompts leave the game running. Report what you find with the app's name and version.

## Intro movies

The Rockstar logos and the intro (`VCNTSC.PSS`, `OPEN1.PSS`) are skipped by default on Android (F2 > System > Start-up >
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
- `stats.cpp`: frame counters (no stats overlay in the app yet).
- `game_main.cpp`: `SDL_main`, which reads `env.txt`, opens the game pack and runs
  `main.cpp`'s main.
- `pack_abi.h`, `pack_loader.cpp`, `pack_entry.cpp`: the game pack's interface, the loader (in `libmain.so`) and the
  pack's entry point (in `libsa_game.so` only).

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

## Not done yet

- A stats overlay. (Portrait play and turning are done; `tools/game_rotate_check.py` checks them on a computer.)
- Settings profiles: the game's F2 Profiles page works on the phone (shared C++; export / import through `files/profile-exports` and
  `files/profile-imports` with `adb` or the Files app). The app launcher's own Profiles page and an update banner are not built yet: the
  check would be one `HttpsURLConnection` GET of the URL from `update::url()` handing status and body to `update::evaluate()`
  (shared C++, docs/LAUNCHER.md "Update check"), opening the release page with an `ACTION_VIEW` intent; a sideloaded APK needs no store review for that.

- **Pack and app from the same commit** is checked by the launcher: `pack.json` carries `commit`, the launcher library is
  built with the app's commit (`SA_PACK_COMMIT`, set by `tools/android.py` the way `SA_PACK_ABI` is), and a pack from another
  commit is called old ("the pack was made from another version; prepare it again", the code `commit`). Packs made before
  this have no `commit` and stay accepted; so does an app that does not know its commit (a desktop run).
