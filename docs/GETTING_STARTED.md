# Getting started

For mission and school checks, see the [play checklist](SA_PLAY_CHECKLIST.md).

You need your own disc image of GTA San Andreas for the PlayStation 2, USA version 1.03 (`SLUS_209.46`). Nothing from
the game is included here. [DISC.md](DISC.md) says which images are accepted.

## On a computer

Open the game’s launcher if your download includes it. For a source download, double-click `Start setup.command`
on macOS or `start-windows.bat` on Windows. On Linux start `./start.sh`. The first source start builds the launcher.
Later starts open it directly when it is current.

1. **Disc:** select the file copied from your own PS2 disc. An ISO contains the whole disc. A CHD is a compressed copy
   of the same disc. You can select either file, and the launcher remembers its location.
2. **Build tools:** follow the launcher’s instructions if anything is missing. The default data folder is ready to use.
   You can change it in Setup or Settings > Your data.
3. **Game:** press **Build the game** the first time. The first build takes a while. When it is ready, press **Play**.
   On later starts the launcher goes straight to Play when the game is ready.

To add a shortcut, use **Create a desktop shortcut** on the finished setup page or under **Settings > Your data**.

On Windows the build page also asks for the **Renderer**: Direct3D 11 (recommended: it works on every PC and is the most tested) or
Vulkan (needed for DLSS and frame generation; worth a try when Direct3D 11 gives you trouble; a few more downloads and minutes).
You can change it later in Settings > Graphics, which says "Needs a new build (a few minutes)" when the game has no Vulkan yet.
If Vulkan cannot start (no driver), the game starts with Direct3D 11 and tells you once. DLSS (RTX cards) is optional: **Get DLSS files**
in the launcher, then build ([UPSCALING.md](UPSCALING.md)).

If a download fails or you have no connection, the **Manual setup** page lists every file and where to put it
([OFFLINE_SETUP.md](OFFLINE_SETUP.md)). Notes for each system: [Windows](WINDOWS.md), [macOS](MACOS.md), [Linux](LINUX.md).

After you move or rename the game's folder, start the launcher from the new place and make the Desktop shortcut again.

## On a phone or tablet

The game's code is built from your disc as a **game pack**: on the phone itself (Android: Setup > Game pack > **Build on this phone**) or on a computer.

1. Install the app on the phone.
2. Make the game pack: on the phone, or with the launcher on your computer (the **Mobile** page) and copy it over.
3. In the app, choose your disc image and the game pack, then press **Play**.

Keep both devices unlocked while files are copied. Details: [ANDROID.md](ANDROID.md), [IOS.md](IOS.md),
[SIDELOAD.md](SIDELOAD.md).

## While you play

- **F2** opens the settings, **F5** your mods and the trainer. On a touch screen they are the gear and the spark in the top row.
- Keyboard, mouse, controller and touch controls: [CONTROLS.md](CONTROLS.md).

## The launcher

- If everything looks too big or too small, change **Interface size** under **Settings > Launcher**.
- **Saves** imports your PS2 saves and keeps backups: [SAVES.md](SAVES.md).
- **Settings > Compiled game** backs up the game you built (on a phone: the game pack), so a reinstall need not build it again. It is made
  from your disc: keep it to yourself.
- **Mods** has **My mods**, the **Catalogue** of mods we have tried, and one **Add mod** button. Its short guide: [MODS_GUIDE.md](MODS_GUIDE.md).

## When something goes wrong

Use **Report a problem** in the launcher. It makes a zip on your device and sends nothing by itself, so you decide what
to share. [REPORTING.md](REPORTING.md) says what is in it.
