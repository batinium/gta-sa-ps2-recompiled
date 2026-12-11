# Linux

The same source, SDL3 platform layer and recompiled game code as the other builds, with the Vulkan renderer.

Status: **less tested than the other desktop builds**. It has been tried on Ubuntu 26.04 under WSL2 only: it builds from
a disc, starts a new game and draws it correctly there, with Vulkan in software (the processor draws, so speed says
nothing). A Linux installation with its own graphics driver, the visible window, sound and controllers have not been
tried. It is released as source: you build it yourself.

## Requirements

- LLVM / clang 19 or newer with lld (`clang`, `clang++`, `ld.lld` and `llvm-profdata` of one version), CMake, Ninja, git,
  Python 3, glslang and the SDL3 build dependencies of your distribution.
- A Vulkan driver, and your own disc image ([DISC.md](DISC.md)).

`python3 tools/build.py --check-deps` lists what is missing and prints the install command for your distribution. When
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

Video recording (F12) needs an installed `ffmpeg` ([RECORDING.md](RECORDING.md)).

## Steam Deck (SteamOS)

SteamOS has no compiler, CMake or development headers, and its system is read-only, so the build cannot run on it as it
is: the build stops with "build tools are missing" (through RecompLauncher, Set Up then asks to be pressed again). This is
untested on a Deck. Two ways that should work:

- Build on another Linux x86-64 computer and copy the data folder over.
- In Desktop Mode, make a [distrobox](https://distrobox.it) container (Ubuntu 24.04 or Arch), install the packages that
  `python3 tools/build.py --check-deps` lists inside it, and run `./start.sh` from inside the container.
