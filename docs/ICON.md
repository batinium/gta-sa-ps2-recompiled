# DiscTailor app icon

San Andreas 0.1.3 uses the blue DiscTailor disc on a navy background. Look for the same mark in the Library. Your installed app keeps its San Andreas name, package ID and data. You can update it in place.

The desktop launcher keeps the disc mark when you choose a game or point it at an ISO. Cover downloads only change the artwork on game cards. To use the older desktop window icon from your own disc, start the launcher with `SA_LAUNCHER_DISC_ICON=1`. The launcher reads it in memory and leaves the installed app unchanged.

## Building the icons

`launcher/make_icon.py` draws the mark from shapes. It uses the same artwork with or without a local disc, including when a previous build left a picture in `build/icon/`.

- Running `python3 launcher/make_icon.py` regenerates the Windows ICO and Linux PNG. CMake generates the macOS ICNS and the Linux window icon from the same drawing.
- Android builds include the standard sizes, adaptive layers and a monochrome layer for themed icons on Android 13 and later. Your phone may use your wallpaper colours.
- iOS builds use the opaque version so the system can apply its own shape.
- The standalone Bully and Stories launchers keep their own artwork.
