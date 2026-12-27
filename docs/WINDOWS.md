# Windows

What a Windows PC needs, the first start, and what to do when something is in the way. How it runs on other people's PCs:
[player reports](COMPATIBILITY.md#windows-pcs-and-handhelds).

## Requirements

| | |
|---|---|
| PC | 64-bit Windows on an Intel or AMD processor with SSE4.2 (first-generation Core i or newer). The game is compiled for the processor it finds |
| Memory | 8 GB. With less the build may run out: close other programs while it runs |
| Disk | about 4 GB free: 3 GB for the build and 1 GB for the compiler it downloads. Your disc image is another 4.5 GB |
| Python, Git, Visual Studio | none of them: the download brings its own Python (only for itself, in its `python` folder) and the libraries |
| Network | for the first build: the compiler, CMake, Ninja and FFmpeg |
| Your own disc | the PS2 San Andreas image, USA, v1.03 ([DISC.md](DISC.md)). Nothing from the game is shipped or downloaded |

## First start

1. Download `GTA-SA-PS2-Recompiled-<version>-Windows-x64.zip` from the
   [Releases page](https://github.com/batinium/gta-sa-ps2-recompiled/releases/latest) and unpack it to a short path such as `C:\sa`:
   the build makes long file names, and Windows stops at 260 characters. Not under `Program Files` (no right to write there), and
   not in a OneDrive or Dropbox folder (syncing slows the build down or locks its files).
2. Double-click `start-windows.bat`. It checks the PC, builds the launcher and opens it.
3. Go through **Folder**, **Disc**, **Build tools** and **Game**, build, then press **Play** ([Getting started](GETTING_STARTED.md)). The first
   build takes a while, later ones are much shorter.

The next time, start `start-windows.bat` again or `GTASALauncher.exe`, which the first start put in the same folder. Or let
[RecompLauncher](https://recomplauncher.com/game/gta-sa-ps2-recompiled) or
[Quiver](https://quiverlauncher.com/apps/grand-theft-auto-san-andreas-gta-san-andreas-ps2-recompiled) set it up.

A git clone has no `python` folder. It uses the Python you have (3.8 or newer); if there is none, `start-windows.bat` asks before it installs one
with winget, Windows' own installer.

## SmartScreen

Windows may warn about `start-windows.bat`, because it came from the internet and is not signed: **More info > Run anyway**. Do that only for
a file from the Releases page above. The script is plain text, so you can read what it does first. The launcher and the game are compiled
on your own PC and are not signed either.

## Direct3D 11 or Vulkan

| | |
|---|---|
| **Direct3D 11** | the default: works on every PC and is the most tested. Upscaling with FSR 1 works on it |
| **Vulkan** | needed for DLSS and frame generation, and worth a try when Direct3D 11 gives you trouble. A few more downloads and minutes in the build |

Choose in Setup's last step or later in **Settings > Graphics**; if your game was built without Vulkan, it asks for a new build there.
When Vulkan cannot start, the game uses Direct3D 11 and says so once. DLSS needs an RTX card, Vulkan and the files behind
**Get DLSS files...** ([UPSCALING.md](UPSCALING.md), [LAUNCHER.md](LAUNCHER.md#graphics-windows-renderer-upscaler-nvidia-dlss)).

## Where your data is

Everything the launcher makes is in `%LOCALAPPDATA%\GTASARecompiled` (paste that into Explorer's address bar): the game, its settings,
logs and screenshots, and in `data\` your saves, mods, backups and recordings. The launcher's Settings can choose another place. Deleting the folder
deletes your saves too, so back them up first ([SAVES.md](SAVES.md)).

Older setups and git clones can differ: a clone keeps the build in its own `build\` folder and the saves in
`%LOCALAPPDATA%\GTASARecomp\SA` ([The data home](LAUNCHER.md#the-data-home)).

## When something is in the way

- **A download is blocked** (antivirus, proxy, a company or school network): the launcher's **Manual setup** page lists every file, its
  address and its folder, and checks that it is there. The same list: [OFFLINE_SETUP.md](OFFLINE_SETUP.md).
- **"Path too long":** move the folder to `C:\sa` and start again.
- **Python is missing or does not start:** unpack the whole zip again. If an antivirus program removed something from the `python` folder,
  allow it there: the files are python.org's own, signed by the Python Software Foundation.
- **"Python was installed, but this window cannot see it yet"** (git clones): close the window and start the script again.
- **Unpacking a new version over the old folder:** close the launcher and the game first, or Windows keeps files that are in use.
- **Setup stops before the launcher opens:** the window stays open and says why. `setup-report.txt` in the same folder has the details without
  your user name; attach it to an issue on [San Andreas before the rename](https://github.com/batinium/gta-sa-ps2-recompiled/issues/new/choose) or [DiscTailor after the rename](https://github.com/batinium/DiscTailor/issues/new/choose). Later problems:
  [REPORTING.md](REPORTING.md).
- **Friends cannot join your multiplayer game:** Windows' firewall may block it ([It does not connect](MULTIPLAYER.md#it-does-not-connect)).
- **Recording shows "no ffmpeg found":** on Windows it needs an installed `ffmpeg` ([RECORDING.md](RECORDING.md)).
