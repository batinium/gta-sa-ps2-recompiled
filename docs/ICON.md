# App icon

The repository ships a neutral icon (a drawn sunset, `launcher/make_icon.py`). It carries no game or Rockstar art.

When you build with your own disc, the app icon is **made from your own disc's data at build time**: the game's save
icon (`DATA/ICONS/SAICON.ICN`, a PS2 `.ico`) holds a 128 x 128 picture of the box art. `tools/make_icon.py` reads it from
your ISO (or a save that holds a copy), flips it upright and enlarges it to 1024 x 1024 with Lanczos resampling. The source
is only 128 px, so the icon is soft; no detail is invented.

- Output: `build/icon/icon_1024.png`, inside the gitignored `build/`. It is never committed or shipped in the repository.
- Used by: the launcher (macOS `.icns`, Linux window icon), the iOS app icons (`tools/ios.py build`) and the Android
  launcher and adaptive icons (`tools/android.py build`). Each build step runs the tool first.
- No disc, no save or no Pillow: the tool exits without writing and every build keeps the neutral icon.
- `python3 tools/make_icon.py --clean` removes the made icon.

## At run time (desktop launcher)

A packaged build is made before the player has chosen a disc, so the launcher also sets the icon of its running window
itself. Once a disc is chosen (or one is already set when the launcher starts) it reads `DATA/ICONS/SAICON.ICN` from the
ISO, in memory (`launcher/model/disc_icon.cpp`: the same picture as `tools/make_icon.py`, flipped upright, enlarged to
256 x 256 with a Lanczos filter), and hands it to the platform layer (`platform::setWindowIcon`): the Dock icon on macOS
(`NSApplication`), the window and taskbar icon on Windows (`WM_SETICON`), `_NET_WM_ICON` on X11 and xdg-toplevel-icon on
Wayland. The `.app` / `.exe` file keeps the icon it was built with (the bundle is not rewritten, so its signature holds).
Nothing is written to disk. A disc that cannot be read, or has no icon, leaves the current icon and logs one line.
