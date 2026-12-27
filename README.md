<h1 align="center">GTA San Andreas PS2 Recompiled</h1>

<p align="center"><img src="docs/images/cover.jpg" alt="GTA San Andreas PS2 Recompiled: Windows, Mac, Linux, iOS, Android and mod support"></p>

<p align="center"><a href="https://batinium.github.io/gta-sa-ps2-recompiled/"><b>Website</b></a> · <a href="https://batinium.github.io/gta-sa-ps2-recompiled/discord.html"><b>Discord</b></a> · <a href="https://youtu.be/oR_wu3kqYiw"><b>Release video and devlog</b></a></p>

<p align="center"><a href="https://recomplauncher.com/game/gta-sa-ps2-recompiled"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a> &nbsp; <a href="https://quiverlauncher.com/apps/grand-theft-auto-san-andreas-gta-san-andreas-ps2-recompiled"><img alt="Get it on Quiver" src="https://img.shields.io/badge/Get_it_on-Quiver-2b2b2b?style=for-the-badge" height="48"></a></p>

> **Bring your own disc.** You need an image of GTA San Andreas for the PS2, **USA, version 1.03** (`SLUS_209.46`).
> This project ships no disc image, no game code and no game assets, and does not help you get them.

**San Andreas v0.1.3 is a standalone update.** Use your current launcher or [download v0.1.3](https://github.com/batinium/gta-sa-ps2-recompiled/releases/tag/v0.1.3). This repository will become **DiscTailor**. The rename won’t change anything on your device. When the shared launcher is ready for your platform, we’ll post the one-time download and save transfer guide here.

Report a problem or request a game through [San Andreas before the rename](https://github.com/batinium/gta-sa-ps2-recompiled/issues) or [DiscTailor after the rename](https://github.com/batinium/DiscTailor/issues). Include the game, version and platform. Leave out personal files and disc contents.

> [!TIP]
> **New in 0.1.3:** a mod catalogue in the launcher, big map mods such as Project Props, PC car mods with their paint and
> glass, your own CJ in multiplayer, improved mission timing at high frame rates, better controls, settings with a search, and many bug fixes.
> [See what's new](https://github.com/batinium/gta-sa-ps2-recompiled/releases/tag/v0.1.3) ·
> [Download](https://github.com/batinium/gta-sa-ps2-recompiled/releases/latest)

## What is this?

The PlayStation 2 version of San Andreas, turned into a native program. It is not an emulator: a tool on your computer
translates the game's code into C++ and compiles it for your machine. That makes room for things the console never had.

It is an early version. Expect bugs and keep copies of your saves.

## What it adds

The short version; [the list of all features](docs/FEATURES.md) has everything with its menu and version.

- **Mouse and keyboard** with direct mouse look and free aim, also from vehicles. Gamepads can be remapped, phones get
  touch controls or take a keyboard and mouse ([Controls](docs/CONTROLS.md)).
- **A better picture:** widescreen up to 32:9, more than 30 fps, higher resolution and longer draw distance.
- **Upscaling and frame generation:** MetalFX (Mac, iOS), DLSS (Windows with an RTX card, after the optional
  **Get DLSS files** step in the launcher and a build), LSFG for Android (needs your own copy of Lossless Scaling), NVIDIA Reflex on RTX cards. What works depends on your GPU ([Upscaling](docs/UPSCALING.md)).
- **Two player mayhem couch co-op** with a second controller, you can configure the controls in **(F2)** settings.
  **Works on Android phones too** (tried with an Xbox and a Switch Pro controller): connect both, press a button on each
  and start from a red two-player marker or with **F5 > Local 2 players > Start co-op now** ([Two players](docs/CONTROLS.md#two-players)).
- **Multiplayer over the network** (new, experimental): up to eight people, each on their own device, in the same streets. One hosts and
  sends a code, the others type it: no account, no router settings. Ride along in
  a friend's car, shoot out of the window, race on ten tracks, fight a deathmatch or play capture the flag. Free roam starts with a CJ you make yourself, and the others see him. You can
  [make your own modes](docs/MULTIPLAYER_MODES.md) too (the launcher's **Multiplayer** button or
  **F2 > Multiplayer**, [how it works](docs/MULTIPLAYER.md)). The small server that helps friends in different homes find each other is
  [in here too](server/meeting/README.md).
- **RetroAchievements** (casual, off until you sign in), and a **CRT filter** (Graphics > Effects).
- **Mod packs:** the launcher installs whole packs such as True Definitive Edition and RoSA ([Mod packs](docs/MOD_PACKS.md)). Its
  **Catalogue** lists mods we have tried, how much of each works and where to get it.
- **Two-screen handhelds** such as the AYN Thor (experimental): map, HUD and menus on the second screen.
- **Two menus while you play:** F2 for the settings, F5 for your mods, CLEO scripts and a trainer with spawners, teleports,
  weather and cheats ([Trainer](docs/TRAINER.md)).
- **Quick saves and autosaves:** F6, or Select + L3 on a pad; F7 twice loads. The game also saves by itself every 10 minutes, after a mission and near a mission letter, so you can try a failed mission again. Your eight saves are never touched ([Saves](docs/SAVES.md#quick-saves-and-autosaves)).
- **Your PS2 saves:** import memory card images, .psu and .max files, folders or zips, and export one save or the whole card ([Saves](docs/SAVES.md)).

| ![The F5 menu](docs/images/menu.jpg) | ![Shooting from a car](docs/images/driveby.jpg) |
| :----------------------------------: | :---------------------------------------------: |
|      Trainer and settings menu       |              Aiming from a vehicle              |

| ![Two players on one screen](docs/images/two-players.jpg) | ![Touch controls](docs/images/touch.jpg) |
| :-------------------------------------------------------: | :--------------------------------------: |
|                    Two player mayhem                      |              Touch controls              |

## Get playing

**Use a game launcher?** Get it on [RecompLauncher](https://recomplauncher.com/game/gta-sa-ps2-recompiled) or
[Quiver](https://quiverlauncher.com/apps/grand-theft-auto-san-andreas-gta-san-andreas-ps2-recompiled): pick your disc there and it
sets everything up. Or do it yourself:

1. Download the file for your system from the [Releases page](https://github.com/batinium/gta-sa-ps2-recompiled/releases/latest)
   and unpack it (on Windows to a short path such as `C:\sa`):

   | You have          | Download                                          |
   | ----------------- | ------------------------------------------------- |
   | Windows           | `GTA-SA-PS2-Recompiled-<version>-Windows-x64.zip` |
   | Mac (Apple chip)  | `GTA-SA-PS2-Recompiled-<version>-macOS.zip`       |
   | Linux, Steam Deck | `GTA-SA-PS2-Recompiled-<version>-Linux-x64.AppImage` |
   | Linux on 64-bit ARM | `GTA-SA-PS2-Recompiled-<version>-Linux-arm64.AppImage` ([which devices](docs/LINUX.md#arm64)) |
   | Android           | `GTA-SA-PS2-Recompiled-<version>-Android-arm64.apk` ([guide](docs/SIDELOAD.md)) |
   | iPhone / iPad     | the macOS zip, built on a Mac ([guide](docs/SIDELOAD.md)) |

   **Updating on Android?** Install the standalone APK over your existing San Andreas app. Rebuild the game pack from your own disc if prompted. When you move to DiscTailor later, back up your saves first. Keep the old app until you can load a familiar save in the new one.

   The AppImage has the build tools inside, so nothing needs installing. The zips hold the same source code (`-Linux-source.zip` is for building with your own compiler and `./start.sh`). If you know git, `git clone` works as well.
2. Start the launcher:

   | System  | Start                              |
   | ------- | ---------------------------------- |
   | Windows | double-click `start-windows.bat`   |
   | macOS   | double-click `Start setup.command` |
   | Linux   | make the AppImage executable, start it ([Steam Deck](docs/LINUX.md#appimage-steam-deck-and-any-linux-without-a-compiler)) |

3. Follow the setup steps (**Folder**, **Disc**, **Build tools**, **Game**): pick where the game goes and your disc image,
   build, then press **Play**.

The Windows release ZIP includes Python, the compiler, CMake, Ninja and FFmpeg. Unpack the whole ZIP and keep its
`bundled` folder. Setup uses those files first. Missing tools and optional features such as DLSS can require a download.
The Linux AppImage carries its own compiler. Building from source on Linux also needs **Git**. On a Mac, you may need
Apple's Command Line Tools. Allow at least 3 GB for the build, another 1 GB for Windows tools and 4.5 GB for the disc image.
The first game build took about 6 minutes on an M5 Pro Mac. Slower computers take longer. Later starts are much shorter.
macOS may block `Start setup.command` from a downloaded ZIP: allow it under System Settings > Privacy & Security.
Windows may show a SmartScreen warning for `start-windows.bat`: **More info > Run anyway**.
More detail: [Getting started](docs/GETTING_STARTED.md). Phones and tablets:
[Android and iPhone / iPad](docs/SIDELOAD.md).
Releases contain no built program such as an exe or dmg: you build them yourself. The APK is the only ready-made file;
you can also build it with the launcher.

## Testing the newest code

For computers only, and only if you want fixes before the next release. The newest code is unfinished and may be broken.
Back up your saves first (**Saves** page in the launcher).

1. Install the latest release as above and start the launcher once.
2. Open **Settings > Updates**, press **More update options**, set **Updates from** to **Latest main**, press **Check now**, then **Update...**.
3. Tick **Install without a checksum** (the newest code has none to check against) and press **Update**.

**Go back to the previous version** in the same place restores the program's source; the game itself then needs a rebuild
(**Update the build** on Home). Do not unzip a newer source zip over an old folder: files removed in the newer version stay behind and can
break the build. On phones, test versions of the app, when there are any, appear on the Releases page marked as
pre-release. Install the APK only from there: one signed by somebody else cannot update yours, and uninstalling yours
deletes your saves.

## Tested on

| Platform                    | Device                         | Notes                                                          |
| --------------------------- | ------------------------------ | -------------------------------------------------------------- |
| macOS (Apple Silicon)       | MacBook Pro, M5 Pro            | by far the most played ([notes](docs/MACOS.md))                |
| Windows                     | laptop with an RTX 5090        | Direct3D 11; Vulkan is a launcher choice (DLSS needs it)       |
| Android (arm64, Vulkan 1.3) | Snapdragon 8 Elite Gen 5 phone | the only phone we test on ([which phones](docs/ANDROID.md#tested-phones)) |
| iPhone and iPad             | iPad with M4                   | you build and sign it yourself on a Mac ([notes](docs/IOS.md)) |
| Linux                       | Ubuntu 26.04 under WSL2        | automatic tests ([notes](docs/LINUX.md))                       |
| Linux on 64-bit ARM         | ARM64 containers               | automatic tests ([notes](docs/LINUX.md#arm64))                 |

**Not tested, no support:** phones with a MediaTek, Exynos, Kirin, Tensor or Unisoc chip, or Mali, Immortalis, Xclipse or PowerVR graphics. The app lets you try
them and warns first. **Does not run:** phones without Vulkan 1.3. The app says so before you play.

**Will it run on yours?** [What players report, device by device](docs/COMPATIBILITY.md).

FreeBSD (64-bit PC) is a contributor's port: no files to download, you build it from the source ([notes](docs/FREEBSD.md)).

## What to expect

- Only the USA 1.03 disc works.
- Missions and long sessions have had light testing through playing random missions. Crashes are possible.
- The picture differs a little from the console in places (colour, some lights, rain). I tried to stick as much as possible. Report any difference.
- Frame generation costs a lot of GPU time. Phones and tablets can switch it off by themselves.
- On phones, speed depends strongly on the chip and driver.
- Busy places such as downtown can run below 60 fps on phones and older computers.

## Mods

**Organised like Mod Loader.** One folder per mod, original file names, priorities and profiles, and your game files are
never overwritten. If a mod is packed for Mod Loader and only changes game files (cars, weapons, skins, sounds,
animations, maps), it usually works as it is.

Press **Add mod** on the launcher's **Mods** page (recommended), or drop a `.zip`, `.7z`, `.rar` or folder on the game window,
then switch mods on and off under **My mods** or in the game (**F5 > Mods**). It also shows when two mods want the same file.
**Catalogue**, beside My mods, lists the mods we have tried, how much of each works and where to get it.

<p align="center"><img src="docs/images/mods.jpg" alt="The Mods page in the launcher"></p>

- A mod archive with a password: the launcher on a computer asks for it (**Mods > Add mod**). On a phone, and for an archive split
  into parts, repack it as a `.zip` first.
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

Put a `scripts/main.lua` in a mod folder. This one spawns a sports car in front of you when you press F1:

```lua
hud.toast("my mod loaded")

keys.on("F1", function()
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

Got a big mod pack? [How to install one](docs/MOD_PACKS.md#how-to-install-a-pack), from the launcher's **Mods > Catalogue** page.

Learn from the [example mods](examples/mods), then read the [full API](docs/MODS.md#scripts). Using an AI assistant to
write a mod? Point it at [this map](docs/AGENT_MODDING.md).

## Help and feedback

- **Something broke?** Make a report zip in the launcher and attach it to an
  issue on [San Andreas before the rename](https://github.com/batinium/gta-sa-ps2-recompiled/issues/new/choose) or [DiscTailor after the rename](https://github.com/batinium/DiscTailor/issues/new/choose). See [Reporting](docs/REPORTING.md).
- **Questions, ideas, your mods, how it runs on your device:**
  GitHub Discussions on [San Andreas before the rename](https://github.com/batinium/gta-sa-ps2-recompiled/discussions) or [DiscTailor after the rename](https://github.com/batinium/DiscTailor/discussions).
- **Chat, find players for multiplayer, help each other:** [Discord](https://batinium.github.io/gta-sa-ps2-recompiled/discord.html). Bugs go to GitHub, they get lost in a chat.
- Never attach or ask for disc images, game files or builds made from them.

## Under the hood

```
your disc image  ->  recompiler (third_party/PS2Recomp)  ->  C++ on your machine  ->  native game
                     function map (game/sa)                  + runtime and host (src/)
```

To build without the launcher, macOS and Linux need a compiler, CMake and Ninja. Windows uses the included tools or downloads missing ones.

```sh
python3 tools/build.py --recompile /path/to/your/sa.iso
build/sa /path/to/your/sa.iso
```

Design notes are in [DESIGN](docs/DESIGN.md), changes to the runtime in
[PS2Recomp patches](docs/PS2RECOMP_PATCHES.md), San Andreas' own in [SA patches](docs/SA_PATCHES.md), and everything else in the [documentation index](docs/README.md).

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

## Contributors

Thank you to everyone who sent a change that is in the project:

- [@aye-yo09](https://github.com/aye-yo09): custom GPU drivers on Android 10 to 12
  ([#18](https://github.com/batinium/gta-sa-ps2-recompiled/pull/18))
- [@DeepitMagee](https://github.com/DeepitMagee): building with older macOS SDKs
  ([#26](https://github.com/batinium/gta-sa-ps2-recompiled/pull/26))
- [@Renkoto](https://github.com/Renkoto): building and playing on FreeBSD
  ([#27](https://github.com/batinium/gta-sa-ps2-recompiled/pull/27)), older graphics cards without Vulkan 1.3
  ([#29](https://github.com/batinium/gta-sa-ps2-recompiled/pull/29))
- [@aquasock](https://github.com/aquasock): the Linux AppImage stops cleanly on a system that is too old
  ([#59](https://github.com/batinium/gta-sa-ps2-recompiled/pull/59)), and the trace behind the tree fade fix
  ([#63](https://github.com/batinium/gta-sa-ps2-recompiled/pull/63))

Want to help? Start with [Contributing](CONTRIBUTING.md). Looking for a bigger task: [multiplayer](docs/MULTIPLAYER.md) over the network is
new and experimental, open to mods, and has a list of what is missing.

## Use of AI

Claude (Anthropic) is used as a coding tool in this project, and wrote a good part of its own code and documentation. The direction, the
design decisions and what gets released are mine. Where original game code is replaced by a native version, automated checks compare the
results with the original. Changes also go through a fixed set of project checks, and I test the game on real devices.

The recompiler and the project this one was forked from are other people's work, see [Credits](#credits-and-licence).
