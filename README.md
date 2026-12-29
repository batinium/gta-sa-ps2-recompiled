> [!IMPORTANT]
> **My PS2 recompilations are moving to DiscTailor.**
>
> I’ve merged all my PS2 recompilations into one shared codebase. I’m bringing San Andreas, Liberty City Stories, Vice City Stories and Bully together in a single app called **DiscTailor**. That means I can add support for more games and bring improvements to every game that uses the same code.
>
> **You can keep playing as usual.** [San Andreas v0.1.3](https://github.com/batinium/gta-sa-ps2-recompiled/releases/tag/v0.1.3) and [GTA Stories v0.3.4](https://github.com/batinium/gta-stories-recompiled/releases/tag/v0.3.4) are available now. DiscTailor and Bully are still in development. [See the games and what’s changing](https://batinium.github.io/gta-sa-ps2-recompiled/).

<h1 align="center">GTA San Andreas PS2 Recompiled</h1>

<p align="center"><img src="docs/images/cover.jpg" alt="GTA San Andreas PS2 Recompiled on desktop and mobile"></p>

<p align="center"><a href="https://github.com/batinium/gta-sa-ps2-recompiled/releases/tag/v0.1.3"><b>Download v0.1.3</b></a> · <a href="https://batinium.github.io/gta-sa-ps2-recompiled/"><b>Website</b></a> · <a href="https://batinium.github.io/gta-sa-ps2-recompiled/discord.html"><b>Discord</b></a> · <a href="https://youtu.be/oR_wu3kqYiw"><b>Release video and devlog</b></a></p>

## What is this?

GTA San Andreas PS2 Recompiled turns the PlayStation 2 game into a native program for your device. The setup tools translate code from your own disc into C++ and build it locally. The port adds widescreen, modern controls, mod support, quick saves and multiplayer.

**Bring your own disc.** Use an ISO or CHD from the **USA v1.03 PS2 release** (serial `SLUS-20946`, boot file `SLUS_209.46`). Downloads provide the setup tools and runtime. Keep your disc image, game files and personal builds private.

## Get playing

**San Andreas v0.1.3 is the current standalone release.** Choose your platform below or use [RecompLauncher](https://recomplauncher.com/game/gta-sa-ps2-recompiled) or [Quiver](https://quiverlauncher.com/apps/grand-theft-auto-san-andreas-gta-san-andreas-ps2-recompiled). [Release notes and files](https://github.com/batinium/gta-sa-ps2-recompiled/releases/tag/v0.1.3) · [Release history](https://github.com/batinium/gta-sa-ps2-recompiled/releases).

| You have | Download | Start here |
| --- | --- | --- |
| Windows x64 | `GTA-SA-PS2-Recompiled-<version>-Windows-x64.zip` | Extract the entire ZIP to a short path such as `C:\sa` and open `start-windows.bat`. Keep the `bundled` folder. |
| macOS on Apple silicon | `GTA-SA-PS2-Recompiled-<version>-macOS.zip` | Extract the ZIP and open `Start setup.command`. |
| Linux x64, including Steam Deck | `GTA-SA-PS2-Recompiled-<version>-Linux-x64.AppImage` | Make the AppImage executable and open it. [Steam Deck guide](docs/LINUX.md#appimage-steam-deck-and-any-linux-without-a-compiler). |
| Linux on 64-bit ARM | `GTA-SA-PS2-Recompiled-<version>-Linux-arm64.AppImage` | Make the AppImage executable and open it. [ARM64 guide](docs/LINUX.md#arm64). |
| Android arm64 | `GTA-SA-PS2-Recompiled-<version>-Android-arm64.apk` | Install the APK and build or import the game pack from your own disc. [Android guide](docs/SIDELOAD.md). |
| iPhone or iPad | The macOS ZIP | Build and sign your app on a Mac. [iOS guide](docs/IOS.md). |

On desktop, choose the install folder and disc in setup, then follow **Build tools → Game → Play**. Allow at least 3 GB for the build and 4.5 GB for your disc image. On Windows allow another 1 GB for build tools. The Windows ZIP and Linux AppImages include build tools. macOS may require Apple's Command Line Tools. Linux source builds use `-Linux-source.zip`, Git and `./start.sh`. [Full setup guide](docs/GETTING_STARTED.md).

**Updating the standalone Android app?** Install v0.1.3 over your existing San Andreas app and rebuild the pack from your disc if prompted. Keep the existing app and its storage when moving to a different launcher.

**Playing offline?** After setup, single-player uses your local disc and build or game pack. Missing dependencies and optional features such as DLSS can require an initial download. The launcher's **Manual setup** page shows which files to copy over and where to put them. [Offline setup](docs/OFFLINE_SETUP.md).

### Moving to DiscTailor

I plan to rename this repository to **DiscTailor**. Your existing installation and saves will stay where they are.

When DiscTailor is available for your platform, moving will be a one-time manual install. Back up your saves from the old launcher's **Saves** page. Start DiscTailor in a separate folder on desktop or alongside the original app on Android. Load a known save in the new installation before removing the old one. [DiscTailor migration guide](https://batinium.github.io/gta-sa-ps2-recompiled/install.html#saves) · [Standalone save backups](docs/SAVES.md).

## What it adds

- **Controls and graphics.** Direct mouse look and free aim, remappable gamepads, touch controls, widescreen up to 32:9, higher frame rates and longer draw distance. [Controls](docs/CONTROLS.md) · [Graphics and features](docs/FEATURES.md).
- **Upscaling and frame generation.** MetalFX on Mac and iOS, optional DLSS and NVIDIA Reflex on Windows with RTX, and LSFG on Android with your own copy of Lossless Scaling. Availability depends on your device and driver. [Upscaling](docs/UPSCALING.md).
- **Couch co-op and experimental online multiplayer.** Connect a second controller and enter a red two-player marker or use **F5 → Local 2 players → Start co-op now**. Online, a host shares a room code for up to eight players in free roam, races and other modes. [Local two-player controls](docs/CONTROLS.md#two-players) · [Online multiplayer](docs/MULTIPLAYER.md) · [Create a mode](docs/MULTIPLAYER_MODES.md).
- **Saves.** Import PS2 memory cards, `.psu`, `.max` and ZIP backups. Quick-save with F6 or Select + L3, then press F7 twice to quick-load. Autosaves run in separate slots from your eight regular saves. [Save tools](docs/SAVES.md#quick-saves-and-autosaves).
- **In-game menus.** F2 opens settings and F5 opens mods and the trainer for vehicle spawning, teleports, weather and cheats. RetroAchievements is optional and uses Casual mode. The CRT filter is under **Graphics → Effects**. [Trainer](docs/TRAINER.md).
- **Experimental second screen.** Compatible dual-screen handhelds can show the map, HUD and menus on the second display. [All features](docs/FEATURES.md).

<details>
<summary>Screenshots</summary>

| ![The F5 menu](docs/images/menu.jpg) | ![Aiming from a vehicle](docs/images/driveby.jpg) |
| :---: | :---: |
| Trainer | Vehicle aiming |
| ![Two players on one screen](docs/images/two-players.jpg) | ![Touch controls](docs/images/touch.jpg) |
| Couch co-op | Touch controls |

</details>

## Tested on

| Platform                    | Device                         | Notes                                                          |
| --------------------------- | ------------------------------ | -------------------------------------------------------------- |
| macOS (Apple Silicon)       | MacBook Pro, M5 Pro            | by far the most played ([notes](docs/MACOS.md))                |
| Windows                     | laptop with an RTX 5090        | Direct3D 11; Vulkan is a launcher choice (DLSS needs it)       |
| Android (arm64, Vulkan 1.3) | Snapdragon 8 Elite Gen 5 phone | the only phone we test on ([which phones](docs/ANDROID.md#tested-phones)) |
| iPhone and iPad             | iPad with M4                   | you build and sign it yourself on a Mac ([notes](docs/IOS.md)) |
| Linux                       | Ubuntu 26.04 under WSL2        | automatic tests ([notes](docs/LINUX.md))                       |
| Linux on 64-bit ARM         | ARM64 containers               | automatic tests ([notes](docs/LINUX.md#arm64))                 |

On Android, the test device uses Snapdragon and Adreno. Other chipsets and graphics drivers are untested here. The app checks for Vulkan 1.3 before starting. [Player compatibility reports](docs/COMPATIBILITY.md).

FreeBSD on a 64-bit PC is a contributor port built from source. [FreeBSD build notes](docs/FREEBSD.md).

## What to expect

This is an early port. Some missions and longer sessions have had limited testing. You may see differences in colour, lighting and rain. Older computers and phones can drop below 60 fps in busy areas. Frame generation adds GPU load and some devices switch it off automatically. Keep a copy of your saves.

## Mods

In the launcher, open **Mods → Add mod** to install a ZIP, 7z, RAR or folder. **My mods** shows priorities, profiles and file conflicts. Toggle installed mods there or in **F5 → Mods**. The **Catalogue** lists tested mods, compatibility notes and author links. [Mods guide](docs/MODS_GUIDE.md) · [Mod packs](docs/MOD_PACKS.md).

PC asset mods, including cars, maps and skins, have experimental support. Some detailed or damaged vehicles can render incorrectly. CLEO `.cs` scripts use a compatibility layer. For a password-protected archive, use **Add mod** on desktop. Repack split archives and password-protected phone installs into a ZIP first. [CLEO compatibility](docs/CLEO.md).

### Popular PC plugins, built in

These features are implemented in the port itself. Use the settings and mod tools here. External `.asi`, `.dll` and `.cleo` plugins are unsupported.

| PC plugin | Built-in feature |
| --- | --- |
| Mod Loader (LINK/2012) | Per-mod folders, load priorities and profiles |
| CLEO | Support for compatible `.cs` scripts |
| ImVehFt (DK22Pac) | Lamps, indicators, sirens and steering wheels for compatible PC car models |
| Project2DFX (ThirteenAG) | Distant lights and longer draw distance |
| Widescreen Fix (ThirteenAG) | Widescreen picture and HUD |
| fastman92 limit adjuster | More game memory and room for vehicles and objects |
| SleekConfig | Mod settings in the game's menu |

<p align="center"><img src="docs/images/mods.jpg" alt="The Mods page in the launcher"></p>

## Make your own mods in Lua

Put a `scripts/main.lua` in a mod folder. This script spawns a car in front of you when you press F1.

```lua
hud.toast("my mod loaded")

keys.on("F1", function()
  local car, err = world.spawnVehicle(411)
  if not car then hud.toast("failed: " .. err) end
end)
```

Lua 5.4 mods can read inputs and events, control vehicles or weather, draw a HUD and add settings. Scripts reload as you edit them and file writes stay in the mod's own folder. [Lua API](docs/MODS.md#scripts) · [Example mods](examples/mods) · [Modding reference](docs/AGENT_MODDING.md).

<details>
<summary>Lua mod examples</summary>

| ![A popup menu made in Lua](docs/images/lua-menu.jpg) | ![A speedometer made in Lua](docs/images/lua-speedometer.jpg) |
| :---: | :---: |
| [Popup menu](examples/mods/popup-menu) | [Speedometer](examples/mods/speedometer) |

</details>

## Help and feedback

- **Report a bug.** Use **Report a problem** in the launcher to make a ZIP you can review. Include the game, version, platform and steps to reproduce it. [Reporting guide](docs/REPORTING.md) · [Open an issue](https://github.com/batinium/gta-sa-ps2-recompiled/issues/new/choose).
- **Ask a question or share a mod or device report.** [GitHub Discussions](https://github.com/batinium/gta-sa-ps2-recompiled/discussions).
- **Find other players.** [Discord](https://batinium.github.io/gta-sa-ps2-recompiled/discord.html).

Keep disc images, game files, personal builds and account details out of public reports.

## Testing the newest code

On desktop, back up your saves and open **Settings → Updates → More update options**. Choose **Latest main** under **Updates from**, check for updates and review the download. This development option requires **Install without a checksum**. Use it only when you want to test unfinished changes and accept that they may break.

**Go back to the previous version** restores the previous source. Then use **Update the build** on Home. Use a fresh folder when extracting a newer source ZIP. On Android, look for pre-releases in the [release history](https://github.com/batinium/gta-sa-ps2-recompiled/releases) and keep the existing app installed to preserve saves.

## Under the hood

```
Your PS2 disc image → PS2Recomp → generated C++ → native game
```

From the San Andreas source checkout, build the desktop game from your own disc.

```sh
python3 tools/build.py --game sa --recompile-if-needed /path/to/your/sa.iso
```

For a personal mobile build, follow the [Android guide](docs/SIDELOAD.md) or [iPhone and iPad guide](docs/IOS.md). Keep game packs private. See [how games use the shared code](docs/SHARED_CODE.md#how-a-game-plugs-in).

See the [design notes](docs/DESIGN.md), [PS2Recomp patches](docs/PS2RECOMP_PATCHES.md), [San Andreas patches](docs/SA_PATCHES.md), [multiplayer meeting server](server/meeting/README.md) and [documentation index](docs/README.md).

## Credits and licence

- [PS2Recomp](https://github.com/ran-j/PS2Recomp) by ran-j and the contributors to the `hctp` branch provided the recompiler, analyzer and runtime (GPL-3.0).
- [gta-vcs-recomp](https://github.com/gothamor/gta-vcs-recomp) by gothamor and contributors provided the SDL3 host, hardware renderer, disc and build tools, runtime patches and the launcher this port builds on. Launcher design by uppies (GPL-3.0).
- Android frame generation comes from Eden and lsfg-vk (GPL-3.0-or-later). See the [lsfg-vk licence](src/rhi/vulkan/lsfg/LICENSE.md) and [third-party notices](THIRD_PARTY_NOTICES.md) for Lua, audio libraries and other dependencies.

The source is licensed under [GPL-3.0](LICENSE). This independent fan project distributes the tools and runtime. Grand Theft Auto and San Andreas belong to Rockstar Games and Take-Two Interactive.

## Contributors

- [@aye-yo09](https://github.com/aye-yo09) added custom GPU drivers for Android 10 to 12. [#18](https://github.com/batinium/gta-sa-ps2-recompiled/pull/18).
- [@DeepitMagee](https://github.com/DeepitMagee) added support for building with older macOS SDKs. [#26](https://github.com/batinium/gta-sa-ps2-recompiled/pull/26).
- [@Renkoto](https://github.com/Renkoto) added FreeBSD support and support for older graphics cards. [#27](https://github.com/batinium/gta-sa-ps2-recompiled/pull/27) · [#29](https://github.com/batinium/gta-sa-ps2-recompiled/pull/29).
- [@aquasock](https://github.com/aquasock) improved AppImage handling on older systems and supplied the trace for the tree fade fix. [#59](https://github.com/batinium/gta-sa-ps2-recompiled/pull/59) · [#63](https://github.com/batinium/gta-sa-ps2-recompiled/pull/63).

[Contributing](CONTRIBUTING.md) · [Propose a game for DiscTailor](https://batinium.github.io/gta-sa-ps2-recompiled/community.html#contribute).

## Use of AI

AI tools, including Claude, have assisted with code and documentation. I make the design and release decisions and play-test on real devices. Automated checks compare native replacements with original game behaviour. The [credits above](#credits-and-licence) identify the upstream projects behind the recompiler, runtime and host.
