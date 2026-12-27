# Linux

The same source, SDL3 platform layer and recompiled game code as the other builds, with the Vulkan renderer.

Status: tested automatically, on Ubuntu 26.04 under WSL2 and in containers of several distributions: it builds from a disc, starts a new
game and draws it correctly, with Vulkan in software. How fast it is on your graphics card, and how your controllers behave, is what your
reports tell us. Most people take the [AppImage](#appimage-steam-deck-and-any-linux-without-a-compiler); the source builds with your own compiler.

It builds for x86-64 and for 64-bit ARM (ARMv8.0 and newer). ARM has the same automatic tests, in ARM64 containers: see [below](#arm64).

## Requirements

- LLVM / clang 19 or newer with lld (`clang`, `clang++`, `ld.lld` and `llvm-profdata` of one version), CMake, Ninja, git,
  Python 3, glslang and the SDL3 build dependencies of your distribution.
- Your distribution's `wayland-protocols` package, 1.32 or newer (Debian 12 and Ubuntu 22.04 have an older one: use
  the AppImage there).
- A Vulkan 1.3 driver, and your own disc image ([DISC.md](DISC.md)). A graphics card whose driver stops at Vulkan 1.1 or 1.2 (NVIDIA's
  470 branch, for example) is drawn with through an older path: experimental, without DLSS, not tested on such a card by us.

`python3 tools/build.py --check-deps` lists what is missing and prints the install command for your distribution. It knows the
package names of Debian / Ubuntu, Fedora and Arch; on another system it names what is missing and you install it yourself. When
the distribution's clang is too old it says to add LLVM's own repository (apt.llvm.org) first.

## Build and run

The short way, from a clone or an unpacked source ZIP: `./start.sh` checks the computer, builds the launcher and opens
it; there you choose your disc, press **Build**, then **Play**. By hand:

```sh
python3 tools/build.py --game sa --recompile /path/to/your/sa.iso
build/sa /path/to/your/sa.iso
```

The launcher also needs the Vulkan, FreeType and fontconfig headers (Debian / Ubuntu: `sudo apt install libvulkan-dev
libfreetype-dev libfontconfig-dev`); `--check-deps` does not list these, building the launcher does.

`python3 tools/build.py --launcher` builds the launcher ([LAUNCHER.md](LAUNCHER.md)). Used through the launcher, your
data lives in `~/.local/share/gta-sa-recompiled`.

Video recording (Ctrl+Shift+F12) needs an installed `ffmpeg` ([RECORDING.md](RECORDING.md)).

## Steam Deck (SteamOS)

Use the [AppImage](#appimage-steam-deck-and-any-linux-without-a-compiler): it carries the launcher, the compiler and the libraries,
and installs nothing. SteamOS has no clang, CMake, Ninja or make, its package manager's files lack the C headers (`/usr/include`), and
its system is read-only, so the source ZIP and `./start.sh` cannot build on it (a distrobox container can).

1. Desktop Mode (Steam button, Power, Switch to Desktop). Put your own disc image (`.iso`, USA v1.03) in `Downloads`, or anywhere on the
   Deck or its SD card.
2. Download `GTA-SA-PS2-Recompiled-<version>-Linux-x64.AppImage`. Right-click it, Properties, Permissions, tick "Is executable".
3. Double-click it. The launcher finds a disc image in `Downloads` by itself, else press "Choose your .iso". Press Build. Keep the Deck
   plugged in and awake until it is done.
4. Press Play. For Game Mode see [below](#add-it-to-steam-game-mode).

Or with RecompLauncher: install the game's entry there, choose the disc, Set Up, Play. It unpacks the same AppImage.

## AppImage (Steam Deck and any Linux without a compiler)

**Not yet tried on a real Steam Deck.** On an x86-64 PC, in an environment with only the programs SteamOS 3.9.5 has, the launcher was used, the whole game was built from a disc with only this image's tools, and it was started from a save (software Vulkan); what was run, and in what, is under "What was proven" below.

**What it needs from the player's computer:** x86-64 Linux with glibc 2.35 or newer (SteamOS 3.9 has 2.43; Ubuntu 22.04+, Debian 12, Fedora 36+, current Arch); `fusermount` (FUSE 2) or `fusermount3` to start the image directly, which SteamOS has both of, otherwise `--appimage-extract-and-run`; the 173 MB image; 3 GB for the data folder (measured: 1.9 GB after a build) besides the disc image; a Vulkan driver and the usual desktop libraries (X11 or Wayland, FreeType, fontconfig, D-Bus, audio), which a Deck and every desktop have. Memory and time: the linker is the peak, 5.3 GB with the seven jobs a 16 GB Deck gets (11.4 GB with the fifteen of a 32 GB PC). The build took 11 minutes on a 24-thread PC, 126 minutes of processor time in all; a Deck (4 cores / 8 threads) has not been timed, expect the better part of an hour or more.

The Deck's SteamOS has a read-only system and no compiler, CMake or development files, and the game has to be compiled
on the computer from the player's own disc (it cannot be shipped). The AppImage carries everything the build needs except the
disc, so nothing is installed:

| Part | What | Where it comes from | Unpacked |
|---|---|---|---|
| compiler | clang, lld, llvm-ar / nm / objcopy / readobj / objdump, LLVM **20.1.8** | apt.llvm.org's Ubuntu 22.04 packages (the LLVM project's own, built on glibc 2.35) | 278 MB (60 MB compressed) |
| sysroot | glibc **2.35**, libstdc++ / libgcc **12** headers, start files and link stubs; headers and stubs of X11, Wayland, xkbcommon, FreeType, fontconfig, D-Bus, Vulkan, PipeWire, PulseAudio, ALSA, udev, libdecor, libdrm | Ubuntu 22.04 through snapshot.ubuntu.com (a fixed date, `2026-12-01`) | 95 MB (18 MB) |
| Python | CPython 3.12, standard library only | python-build-standalone | 67 MB (17 MB) |
| CMake, Ninja | 4.4.5 and 1.13.2 (the pins of `tools/toolchain.py`) | Kitware, the Ninja project | 51 MB (15 MB) |
| small tools | GNU make, NASM, pkgconf, wayland-scanner | Ubuntu 22.04 | 3 MB |
| source | the project, and `deps/`: SDL3, Dear ImGui, zlib, fmt, FFmpeg 7.1.2 (built static on the player's computer), glslang and SPIRV-Cross (built there once), Vulkan headers and others | this repository, `python3 tools/deps.py fetch --platform appimage` | 225 MB (the project 25 MB, `deps/` 200 MB; 45 MB compressed) |

The whole image is **173 MB** (SquashFS, zstd level 19) with the launcher in it, and about **725 MB** unpacked. Never in it: the disc, anything from the disc, `generated-sa/`, a built game, a pack. `tools/package_appimage.py` runs the
packaging guard over the whole folder before it makes the image. The sizes are in [RELEASING.md](RELEASING.md); the
licences in [THIRD_PARTY_NOTICES.md](../THIRD_PARTY_NOTICES.md).

**Why these, and the glibc floor.** The compiler's libraries are linked against glibc 2.35, so what is built runs on a
system with glibc 2.35 or newer (Ubuntu 22.04, Debian 12, Fedora 36, SteamOS 3, current Arch) and no older one; on an older
system `AppRun` refuses at once with a message naming the version it needs, before it writes anything to the data folder. The game
is then linked to the computer's own libstdc++, X11, Wayland, audio and Vulkan libraries, which SDL3 opens at run time
(the image only has their headers). The official LLVM release is a poor fit: its tarball is 2.0 GB (12.4 GB unpacked), and
even trimmed to clang, lld, the archiver and libclang-cpp it measured **163 MB compressed, 843 MB unpacked**, because each
tool is linked statically; the Ubuntu 22.04 packages share one libLLVM, and the same tools come to 60 MB (278 MB unpacked, with its libraries) compressed.
(Measured 2026-12-12 with LLVM 23.1.7 for the first and 20.1.8 for the second.)

### Use it

```sh
chmod +x GTA-SA-PS2-Recompiled-<version>-Linux-x64.AppImage
./GTA-SA-PS2-Recompiled-<version>-Linux-x64.AppImage            # the launcher: choose your disc, Build, then Play
./GTA-SA-PS2-Recompiled-<version>-Linux-x64.AppImage --check-deps
./GTA-SA-PS2-Recompiled-<version>-Linux-x64.AppImage doctor
```

Your data lives in `~/.local/share/gta-sa-recompiled` (the build, the generated code, saves, settings; the image itself is
read-only and is never written to). A data folder with a space in its path (RecompLauncher's `~/Games/Recomp Library`, an SD card's
name) is used through a link without one in `~/.local/share/gta-sa-recompiled-links`, because compilers split such a path. If the computer has no FUSE (the AppImage needs `fusermount`), run it with
`--appimage-extract-and-run`, or unpack it once with `--appimage-extract` and run `squashfs-root/AppRun`.

The image can be moved, renamed or replaced by a newer one at any time: `AppRun` keeps a link
`~/.local/share/gta-sa-recompiled/appimage-tools` to the tools of the image that is running, and builds only ever name that
link. A mount path such as `/tmp/.mount_xxxx` is never written into the game (it is built with no RPATH, and the shaders
are compiled into it), and a newer image rebuilds only what changed in the source.

**Updates.** Since 0.1.3 the AppImage updates itself: the launcher says when a new version is out, and **Update** (Settings > Updates)
downloads it into your data folder, builds the new launcher there and starts that one from then on. It downloads with the computer's
`curl`, which most systems have. A newer AppImage put in its place works as well. Environment variables the parent sets
(`LD_LIBRARY_PATH` and `LD_PRELOAD` from Steam, a `PYTHONHOME`) are not passed to the tools; the game gets `LD_PRELOAD`, Steam's overlay, back.

**With RecompLauncher.** The image holds `recomplauncher.json` at its root (the repository's, naming the AppImage as the
program), and `AppRun prepare` / `AppRun play` are its two steps. RecompLauncher unpacks the image into a plain folder and runs
`AppRun` there; Play opens the launcher, with a gamepad too ([LAUNCHER.md](LAUNCHER.md) "Started by RecompLauncher"); opened by hand from
that folder, `AppRun` follows the note its two steps left (`recomplauncher-data.txt`). Nothing depends on `$APPIMAGE`, and the player's data stays in RecompLauncher's data folder (`{data}/h`),
outside the folder an update replaces.

### Add it to Steam (Game Mode)

1. In Desktop Mode, download the `.AppImage` (a folder such as `~/Applications`), right-click it, Properties, Permissions,
   tick "Is executable".
2. Open Steam in Desktop Mode, Games, "Add a Non-Steam Game to My Library", Browse, change the file filter to All files, choose
   the AppImage, "Add Selected Programs". (Or in Dolphin right-click the file, "Add to Steam".)
3. Right-click the new entry, Properties: leave Compatibility alone (the game is native Linux; Proton must not be forced), no
   launch options needed.
4. Back in Game Mode, it is under Non-Steam games. The launcher has no controller support when Steam starts it (only from RecompLauncher): it takes the touch screen, a mouse and a
   keyboard (arrows, Enter, Tab, Escape). For the right trackpad as the mouse, choose the "Gamepad with Mouse Trackpad" layout for the
   entry. Building once in Desktop Mode first is easier; then only Play is left to press.
5. The game itself reads the Deck's pad as a gamepad.

**File dialogs in Game Mode.** gamescope's desktop portal has no file chooser, and a second window (zenity) may open behind the launcher.
There the launcher draws the dialog itself: your folders and every drive at the left (the SD card under `/run/media`), the files at the
right. It does the same on a system with no portal, zenity or kdialog. `SA_LAUNCHER_PICKER=own` forces it, `SA_LAUNCHER_PICKER=system`
turns it off.

### What was proven on a PC, as a Steam Deck (2026-12-13)

On an x86-64 PC (Ubuntu in WSL), in a sandbox that only has the `/usr/bin` programs in SteamOS 3.9.5's package list, no C headers, a
read-only system and Steam's `LD_LIBRARY_PATH` / `LD_PRELOAD`; the image unpacked into `Games/Recomp Library/<game>` the way
RecompLauncher does it (`APPDIR` set, `APPIMAGE` not). Software Vulkan (llvmpipe), so nothing about speed:

| What | Result |
|---|---|
| libraries | everything the image's programs, the launcher and the built game are linked to is in SteamOS 3.9.5's package list; highest version asked for: glibc 2.35, libstdc++ 3.4.30 |
| `AppRun prepare` from a disc | the whole game, 1257 steps, 11 min 16 s |
| the game from a save, hidden | `[mapsave] SAVE LOADED: all 28 blocks read`, CJ on foot |
| `AppRun play` | a window, the opening scene, `LD_PRELOAD` back for the game |
| the launcher through FUSE, with `--appimage-extract-and-run`, and unpacked | its window on X11 with no window manager at 1280x800 (what Game Mode gives); through FUSE also on Wayland |
| a disc chosen in the launcher's own file dialog | by mouse, and with only arrows and Enter |
| an update from a 0.1.1 install | its save and mod folder kept byte for byte, its settings kept (the disc is added to them); a build tree made with the PC's own clang is made again |

This found what stopped every build on a Deck before: a data folder with a space in its path, and FFmpeg's configure looking for the C
headers in `/usr/include`. The containers below had neither condition; `container_checks.sh` has both now.

### What was proven (2026-12-12, on a Mac, x86-64 by Rosetta in Docker)

`python3 tools/appimage_check.py IMAGE.AppImage [--distro arch|debian|ubuntu]` (Docker, or
`--rootfs DIR` with bubblewrap where there is none; `--iso DISC --steps loads,game,run` builds and starts the game; `tools/appimage/container_checks.sh` runs inside)
unpacks the image with `--appimage-extract` (no FUSE) into a bare `linux/amd64` container (no compiler, no Python, no
development files; the image's folder is mounted read-only) and checks, with Arch Linux standing in for SteamOS and Debian 12:

| Step | What it shows | Arch | Debian 12 |
|---|---|---|---|
| tools | clang, ld.lld, llvm-ar, CMake, Ninja, make, pkgconf, NASM, wayland-scanner and the bundled Python start | ok | ok |
| deps | `AppRun --check-deps` says everything is there; `AppRun doctor` finds the compiler | ok | ok |
| polluted | the same with `LD_LIBRARY_PATH`, `PYTHONHOME`, `PYTHONPATH` set to garbage (as Steam does) | ok | ok |
| launcher | the launcher builds with the bundled toolchain in 200 s (with the shader compilers): no RPATH, no path of the image in it | ok | |
| loads | the launcher starts with the libraries a computer has (X11, Wayland, FreeType, fontconfig, D-Bus, a Vulkan loader) and `--self-test` passes, renderer included (software Vulkan) | | ok |
| build | CMake configures the project with the bundled toolchain (with no generated code, which comes from a disc, CMake makes the recompiler and analyzer only), the recompiler (`ps2_recomp`, 121 objects, libdwarf, fmt ...) builds and links: no RPATH, no image path in CMakeCache, ninja files, objects or the binary | ok | |
| shaders | glslang, built from `deps/`, compiles the project's HLSL (present, gs_draw) to SPIR-V | ok | |
| sdl | SDL3 (the project's copy) configures with X11, Wayland, ALSA, PipeWire, PulseAudio and KMS/DRM all loaded at run time, builds with ThinLTO, and a small SDL3 + Vulkan program links with ThinLTO and runs | ok | |
| ffmpeg | FFmpeg 7.1.2 (MPEG-2 decoder + swscale) builds static with the image's make, NASM and clang (the `SA_FFMPEG=bundled` recipe) | ok | |
| move | the image is run again from another path: the link in the data home follows, and ninja has nothing to rebuild | ok | |

All of it ran under x86-64 emulation (Rosetta) on an arm64 Mac, so the times are far from a Deck's. The image is
byte for byte the same when it is built twice (`SOURCE_DATE_EPOCH`, pinned inputs).

What was **not** done: the game itself (it needs a disc and hours of emulated compiling): CMake's configure of the game's
runtime (it waits for the generated code), its compile, ThinLTO link, run and the movies in it. The launcher's window and pad on a real display. A real GPU.
Python's `ssl` certificates. RecompLauncher itself (its manifest was written from its public guide, not run).

### What to try on a real Steam Deck (and a Linux PC)

Nothing below has been done. Please write down what happens, with the log (`~/.local/share/gta-sa-recompiled/logs`, the
build log in the data folder).

1. Deck, Desktop Mode: download, make executable, double click. The launcher window opens, pad and trackpad work. Then
   `--check-deps` in a terminal says everything is found.
2. Deck: choose a disc image from the SD card and from internal storage; Build to the end. Note the time, the peak memory
   (the Deck has 16 GB shared with the GPU: does ThinLTO's link stay in memory?), the free space left (the data folder grows
   by many GB) and whether the Deck gets too hot. Does a sleep in the middle stop it (it should be possible to build again)?
3. Deck: Play from the launcher in Desktop Mode, then from Game Mode through the Steam entry: picture, sound, the pad,
   Steam's overlay and the Steam button menu, suspend and resume, the frame rate (Vulkan on the Deck's own driver).
4. Deck: move or rename the AppImage and start it again; replace it by a newer build. The game must not be rebuilt in full
   and must start with the saves it had.
5. Deck: use it through RecompLauncher (install the AppImage entry, Set Up, Play), also after an update of the entry.
6. Deck: does anything ask for a compiler, Python, `git` or the internet during the build (it should not need any)?
7. Linux PC (Ubuntu 22.04 / 24.04, Fedora, Arch; X11 and Wayland; AMD, Intel, NVIDIA): the same, and the image with no
   compiler installed at all (a fresh user, or a container that gets the display), with FUSE and without (`--appimage-extract-and-run`).
8. A PC with glibc older than 2.35 (Debian 11, Ubuntu 20.04): the AppImage's tools should refuse to start; check that the
   message is clear and that nothing is half built.
9. Whether `llvm-profdata` is missed: training an own profile (`build.py --opt pgo --train`) is not possible with this image (its tool
   needs libcurl). Using the one in the source needs only the compiler.
10. The movies (FFmpeg built static from `deps/ffmpeg-7.1.2.tar.xz`, with NASM) decode and draw.

(Known limits: no training of a profile; glibc 2.35 or newer; the data folder needs the same room as any build.)

## ARM64

A 64-bit ARM Linux computer runs the game as native ARM64 code, the same code path as the Mac and phone builds. Two ways, as on a
PC: the `-Linux-arm64.AppImage`, used like the x64 one above, or `./start.sh` from the source with your own compiler.

**What it needs:** a 64-bit system (a 32-bit Raspberry Pi OS on a 64-bit processor is refused with a message), glibc 2.35 or newer, a
**Vulkan 1.3** driver, and memory for the link. It is built for ARMv8.0 (`-march=armv8-a -moutline-atomics`), so a Raspberry Pi 4's
Cortex-A72 is enough for the code; newer processors get their faster atomic instructions at run time. Every program in the image is
aligned for 16 KB memory pages, which the Raspberry Pi 5's standard kernel uses.

### Which devices

None of these has been tried. The graphics column compares what the renderer asks for (Vulkan 1.3 with dynamic rendering,
synchronization2 and demote-to-helper) with what the drivers' sources and release notes say.

| Device | Graphics driver | Realistic? |
|---|---|---|
| Handhelds and boards with a Snapdragon (Adreno 6xx / 7xx) and a Mesa Linux | Turnip: Vulkan 1.4, everything the game asks for, also the optional parts | yes, the best candidates. The phone build has only been played on a fast Snapdragon, so expect the lower settings on older chips |
| Raspberry Pi 5 | V3DV, Mesa 24.3 or newer: Vulkan 1.3, everything required | it should start; the GPU is small, so playable speed is doubtful. Use the 8 or 16 GB model |
| Raspberry Pi 4 | V3DV, Mesa 24.3 or newer: the same, without depth clamp (optional) | at best it starts |
| Raspberry Pi 3 and older | no Vulkan | no |
| Handhelds with a Mali or PowerVR GPU (Rockchip, Allwinner, Unisoc) | depends on the system: many have no Vulkan driver, or only an older version | only with a Vulkan 1.3 driver, and mostly too slow: a Mali-G52 gave about 5 fps in the Android build |

Handheld systems that are no desktop (a read-only system that starts one full-screen program) also have to have X11 or Wayland, FreeType and
fontconfig, which the launcher uses. The game can be built on another ARM64 Linux computer and its data folder copied.

Check yours with `vulkaninfo --summary`: `apiVersion` must be 1.3 or higher for a device that is not `llvmpipe`.

### What was tried (2026-12-14)

In ARM64 Linux containers on an Apple Silicon Mac, with Vulkan in software (llvmpipe) and a virtual display, so nothing about speed:

| What | Result |
|---|---|
| the AppImage in a bare Debian 12 (`tools/appimage_check.py`: no compiler, no Python) | every step passes: tools, launcher and its self-test, recompiler, shaders, SDL3, FFmpeg, the image moved to another folder |
| the whole game from a disc with only the image's tools | built in 27 minutes with three jobs; less than 3 GB of memory was in use |
| that game from a save, hidden | `[mapsave] SAVE LOADED: all 28 blocks read`, CJ on foot, the street, people, HUD and radar drawn correctly |
| `./start.sh` on Debian 13 with its own clang 20, from a clone and from the source zip | the launcher is built, its self-test passes |
| the whole game from that source zip with Debian's own tools, then hidden from the save | built in 20 minutes; the save loads, CJ on foot |

**Not tried:** any real ARM64 device; a real GPU driver, so also the frame rate; a visible window, sound and controllers; starting the image
through FUSE; a kernel with 16 KB pages; a computer with 4 GB of memory; RecompLauncher with the ARM64 file.
