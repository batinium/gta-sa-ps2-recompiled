<h1 align="center">GTA San Andreas PS2 Recompiled</h1>

<p align="center"><img src="docs/images/cover.jpg" alt="GTA San Andreas PS2 Recompiled: Windows, Mac, Linux, iOS, Android and mod support"></p>

<p align="center"><a href="https://youtu.be/oR_wu3kqYiw"><b>Watch the release video and devlog</b></a></p>

> **Bring your own disc.** You need an image of GTA San Andreas for the PS2, **USA, version 1.03** (`SLUS_209.46`).
> This project ships no disc image, no game code and no game assets, and does not help you get them.

## What is this?

The PlayStation 2 version of San Andreas, turned into a native program. It is not an emulator: a tool on your computer
translates the game's code into C++ and compiles it for your machine. That makes room for things the console never had.

It is an early version. Expect bugs and keep copies of your saves.

## What it adds

- **Mouse and keyboard** with direct mouse look and free aim, also from vehicles. Gamepads can be remapped, phones get
  touch controls ([Controls](docs/CONTROLS.md)).
- **A better picture:** widescreen up to 32:9, more than 30 fps, higher resolution and longer draw distance.
- **Upscaling and frame generation:** MetalFX (Mac, iOS), DLSS (Windows with an RTX card, after the optional
  **Get DLSS files** step in the launcher and a build), LSFG for Android (needs your own copy of Lossless Scaling), NVIDIA Reflex on RTX cards. What works depends on your GPU ([Upscaling](docs/UPSCALING.md)).
- **Two player mayhem couch co-op** with a second controller, you can configure the controls in **(F2)** settings.
  **Works on Android phones too** (tried with an Xbox and a Switch Pro controller): connect both, press a button on each
  and start from a red two-player marker or **Start co-op now** in the menu ([Two players](docs/CONTROLS.md#two-players)).
- **One menu (F5):** settings, mods, and a trainer with spawners, teleports, weather and cheats
  ([Trainer](docs/TRAINER.md)).
- **Your PS2 saves:** import memory card images, .psu and .max files, folders or zips, export one save or the whole card, and export them again ([Saves](docs/SAVES.md)).

| ![The F5 menu](docs/images/menu.jpg) | ![Shooting from a car](docs/images/driveby.jpg) |
| :----------------------------------: | :---------------------------------------------: |
|      Trainer and settings menu       |              Aiming from a vehicle              |

| ![Two players on one screen](docs/images/two-players.jpg) | ![Touch controls](docs/images/touch.jpg) |
| :-------------------------------------------------------: | :--------------------------------------: |
|                    Two player mayhem                      |              Touch controls              |

## Get playing

1. Get this folder: `git clone`, or **Code > Download ZIP** and unpack it (on Windows to a short path such as `C:\sa`).
2. Start the launcher:

   | System  | Start                              |
   | ------- | ---------------------------------- |
   | Windows | double-click `start-windows.bat`   |
   | macOS   | double-click `Start setup.command` |
   | Linux   | run `./start.sh`                   |

3. Follow the setup steps (**Folder**, **Disc**, **Build tools**, **Game**): pick where the game goes and your disc image,
   build, then press **Play**.

The first build takes a while and needs an internet connection. The launcher offers to install what is missing.
macOS may block `Start setup.command` from a downloaded ZIP: allow it under System Settings > Privacy & Security.
Windows may show a SmartScreen warning for `start-windows.bat`: **More info > Run anyway**.
More detail: [Getting started](docs/GETTING_STARTED.md). Phones and tablets:
[Android and iPhone / iPad](docs/SIDELOAD.md).
Releases do not contain shipped binaries such as exe or dmg, you need to build them yourselves. Apk is included for convenience but it can be built by using the launcher too.

## Tested on

| Platform                    | Device                         | Notes                                                          |
| --------------------------- | ------------------------------ | -------------------------------------------------------------- |
| macOS (Apple Silicon)       | MacBook Pro, M5 Pro            | by far the most played ([notes](docs/MACOS.md))                |
| Windows                     | laptop with an RTX 5090        | Direct3D 11; Vulkan comes with the DLSS files                  |
| Android (arm64, Vulkan 1.3) | Snapdragon 8 Elite Gen 5 phone | **only Snapdragon tested** ([notes](docs/ANDROID.md))          |
| iPhone and iPad             | iPad with M4                   | you build and sign it yourself on a Mac ([notes](docs/IOS.md)) |
| Linux                       | Ubuntu 26.04 under WSL2        | **less tested** ([notes](docs/LINUX.md))                       |

## What to expect

- Only the USA 1.03 disc works.
- Missions and long sessions have had light testing through playing random missions. Crashes are possible.
- The picture differs a little from the console in places (colour, some lights, rain). I tried to stick as much as possible. Report any difference.
- Frame generation costs a lot of GPU time. Phones and tablets can switch it off by themselves.
- On phones, speed depends strongly on the chip and driver.
- Busy places such as downtown can run below 60 fps, also on a fast PC.

## Mods

**Organised like Mod Loader.** One folder per mod, original file names, priorities and profiles, and your game files are
never overwritten. If a mod is packed for Mod Loader and only changes game files (cars, weapons, skins, sounds,
animations, maps), it usually works as it is.

Drop a `.zip`, `.7z`, `.rar` or folder on the game window, or put it in the mods folder through the launcher
(recommended), then switch mods on and off in the Mod Manager. It also shows when two mods want the same file. On a computer,
`.rar` and `.7z` need an unpacking tool installed (7-Zip or unar).

<p align="center"><img src="docs/images/mods.jpg" alt="The Mods page in the launcher"></p>

- **Phones and tablets: use `.zip` mods.** A `.rar` or `.7z` often cannot be unpacked there; repack it on a computer.
- PC mod support is experimental. Some detailed or damaged cars look wrong, a few car mods draw badly
  broken (black spikes), and `.asi` / `.dll` plugins never run.
- **CLEO scripts** (`.cs`) mostly work, through a checked compatibility layer ([CLEO](docs/CLEO.md)).
- You can ask for support for a mod in Discussions, or report an issue.

Start with the [Mods guide](docs/MODS_GUIDE.md).

### Popular PC plugins, built in

The `.asi` files themselves do not run, so don't install them. The project has its own versions of what these do, with
none of their code. They are not complete copies.

| PC plugin                           | What you get here                                                                    |
| ----------------------------------- | ------------------------------------------------------------------------------------ |
| Mod Loader (LINK/2012)              | one folder per mod, priorities and profiles, no game files overwritten                |
| CLEO                                | `.cs` scripts run; `.cleo` plugins do not                                             |
| ImVehFt (DK22Pac)                   | working lamps, turn signals, sirens and steering wheels on PC car models              |
| Project2DFX (ThirteenAG)            | distant lights and longer draw distance                                               |
| Widescreen Fix (ThirteenAG)         | widescreen picture and HUD                                                            |
| fastman92 limit adjuster            | more game memory, bigger limits, room for new vehicles and objects                    |
| SleekConfig                         | a settings page for a mod, in the game's menu                                         |

## Make your own mods in Lua

Put a `scripts/main.lua` in a mod folder. This one spawns a sports car in front of you when you press F7:

```lua
hud.toast("my mod loaded")

keys.on("F7", function()
  local car, err = world.spawnVehicle(411)
  if not car then hud.toast("failed: " .. err) end
end)
```

- **Lua 5.4** with calls for the player, vehicles, peds, weather, camera, keys, controller, timers and events.
- Draw your own HUD, open menus and give your mod a settings page.
- **Edit while playing:** a changed script reloads by itself.
- **Sandboxed:** a script can only write inside its own mod folder, and a runaway one is stopped.

| ![A popup menu made in Lua](docs/images/lua-menu.jpg) | ![A speedometer made in Lua](docs/images/lua-speedometer.jpg) |
| :---------------------------------------------------: | :-----------------------------------------------------------: |
|    [popup-menu](examples/mods/popup-menu) example     |       [speedometer](examples/mods/speedometer) example        |

Learn from the [example mods](examples/mods), then read the [full API](docs/MODS.md#scripts). Using an AI assistant to
write a mod? Point it at [this map](docs/AGENT_MODDING.md).

## Help and feedback

- **Something broke?** Make a report zip in the launcher and attach it to an
  [issue](https://github.com/batinium/gta-sa-ps2-recompiled/issues/new/choose) ([Reporting](docs/REPORTING.md)).
- **Questions, ideas, your mods, how it runs on your device:**
  [Discussions](https://github.com/batinium/gta-sa-ps2-recompiled/discussions).
- Never attach or ask for disc images, game files or builds made from them.

## Under the hood

```
your disc image  ->  recompiler (third_party/PS2Recomp)  ->  C++ on your machine  ->  native game
                     function map (game/sa)                  + runtime and host (src/)
```

To build without the launcher (macOS and Linux need a compiler, CMake and Ninja; Windows downloads its own):

```sh
python3 tools/build.py --recompile /path/to/your/sa.iso
build/sa /path/to/your/sa.iso
```

Design notes are in [DESIGN](docs/DESIGN.md), changes to the runtime in
[PS2Recomp patches](docs/PS2RECOMP_PATCHES.md), and everything else in the [documentation index](docs/README.md).

## Credits and licence

- **[PS2Recomp](https://github.com/ran-j/PS2Recomp)** by ran-j, and the `hctp` branch it was extended on: the
  recompiler, analyzer and runtime (GPL-3.0).
- **[gta-vcs-recomp](https://github.com/gothamor/gta-vcs-recomp)** by gothamor: the SDL3 host, the hardware renderer, the
  disc and build tools and the runtime patches this project was forked from (GPL-3.0).
- The launcher is adapted from gta-vcs-recomp's (gothamor and contributors, design by uppies). Android frame generation
  comes from the Eden emulator and lsfg-vk (GPL-3.0-or-later, see `src/rhi/vulkan/lsfg/LICENSE.md`).
- [Lua](https://www.lua.org) (MIT), `dr_libs` and `stb_vorbis`, and the libraries fetched at build time: full list in
  [THIRD_PARTY_NOTICES](THIRD_PARTY_NOTICES.md).

Licensed under **GPL-3.0** ([LICENSE](LICENSE)). "Grand Theft Auto" and "San Andreas" belong to Rockstar Games and
Take-Two Interactive. This project is not affiliated with or endorsed by them and ships no game content.
