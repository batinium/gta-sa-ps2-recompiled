# One launcher for desktop and phones, on SDL3 (proposal)

> **Status update (merged with the work on the main line).** Most of this plan now exists; the sections below are the
> original plan, kept as written. Where it stands (`docs/LAUNCHER.md` has the details of each item):
>
> | Plan item | Now |
> |---|---|
> | A: port `launcher/` to SDL3 | done as a second backend, `-DLAUNCHER_BACKEND=sdl3` (`launcher/platform/platform_sdl3.cpp`); native stays the desktop default. "Platform backends" |
> | 1. Platform layer: touch, text input, safe areas, lifecycle | finger events, the soft keyboard, safe areas, live turning and resizing. "Touch", "Turning and resizing" |
> | 2. Renderers per phone OS, fonts | Metal on iOS, Vulkan on Android, a bundled font. "Renderers", "A bundled font" |
> | 4. Model behind an interface | `launcher::App` split into `tasks_core` (shared) and `tasks_tools` (the Python runner, left out of the phone set, `-DLAUNCHER_PHONE_SET=ON`); capabilities in `caps.h` (`--caps mobile`); the Mods page without Python (`mods_native`); the game pack (`pack_status`); starting the game (`game_launcher`). "Capabilities" |
> | 5. Layout for a phone | touch layouts, a bottom tab strip, phone and tablet sizes. "Touch" |
> | Order, 3-5: Android and iOS apps on the shared launcher | both apps start in it. "In an app (iOS)", "On Android" |
> | Still open | retiring the Java launcher screens and the old UIKit `SALauncher` after phone verification; moving the remaining Java logic (device check, mod import) to `src/`; the game's-RHI idea and option B were not taken |
>
> The sections on this page that say "nothing of it is built" describe the state when it was written.

Status when written: **a plan, nothing of it was built.** Written from reading the code on a Windows PC; nothing here was run on Android
or iOS. "Checked" below means read in the source, "assumed" means inferred and still to be confirmed. The Mac side is
for whoever has the Mac: the iOS items are marked **[Mac]**.

## Why

The desktop launcher (`launcher/`) is one C++ code base for Windows, macOS and Linux: the Setup -> Home -> Task flow, the
tabs that are pages (Mods, Saves, Settings, Language, Logs, Mobile), the translations (`launcher/lang/`), the look
(`launcher/ui/theme.h`). The phones have their own launchers, written separately, so every feature is built three times and
drifts: the Language tab, the pages, the progress screen and the doctor's messages exist on the desktop only.

| Platform | Launcher today | Where | Size |
|---|---|---|---|
| Windows, macOS, Linux | shared C++ UI, own window + renderer per OS | `launcher/` | ~6.7k lines of screens and model |
| Android | Java views (`LauncherActivity`, `LauncherView`, `ModsMenu`, ...) in the app | `android/app/src/main/java/...` | ~4.8k lines of Java |
| iOS | a UIKit screen (`SALauncher`) over an SDL window, ObjC++ | `src/ios/ios_app.mm`, `ios_mods.mm` | (part of the app shell) |

(Checked: file listings and line counts; the iOS launcher is created in `src/ios/ios_app.mm`, `SALauncher`.)

## The two ways to get there

**A. Port `launcher/` to run on SDL3 on every platform** (the idea behind this note).

**B. Build the phone launcher inside the game binary, with the game's own ImGui menu code.** `src/ui/` (`unified_menu_*`,
`menu_touch*`, `theme*`, `settings_menu`) is already shared C++ that runs on desktop, Android and iOS inside the game, with
touch handling. A launcher screen written there would reuse the game's renderer and input on all three, and needs no new
platform layer. The cost: it would not be the *same code* as the desktop launcher (a second UI toolkit next to the
launcher's own), though the strings (`launcher/lang/*.lang`), the colours and the page structure could be shared.

I would look at B before committing to A: it reaches "one look, one structure" with much less new platform code. A is the
literal "one launcher" and also gives the desktop an SDL option, but it is the bigger job. The rest of this note is A.

## What A needs

### 1. A platform layer on SDL3 (`launcher/platform/platform_sdl3.cpp`)

`launcher/platform/platform.h` is the whole contract (checked): one window, an `Input` struct (mouse, keys as Windows
virtual-key codes, wheel, typed text, dropped files), a `Window` struct (size in pixels, `dpiScale`, `refreshHz`,
minimised, focused, dark mode, reduced motion), `init/show/shutdown`, `pumpEvents/waitForEvents/wake/endFrame`,
`setCursor`, `now/sleepFor`, file and folder dialogs, drag and drop, `nativeHandle()` for the renderer.

- SDL3 maps almost all of it. The game's own platform layer (`src/platform/platform_sdl3.cpp`) is the model.
- Touch: SDL gives finger events; turn one finger into the left mouse button and a drag into the wheel (with inertia),
  two-finger scroll if wanted. `Input.text` from `SDL_StartTextInput` (on-screen keyboard).
- Not meaningful on a phone and to be removed or hidden there: the title-bar chrome (`setChrome`, window buttons, the tab
  buttons in the title bar: a bottom tab bar or a menu is the phone form), minimise/maximise, drag-and-drop of files from a
  file manager (use the system file picker: Storage Access Framework on Android, `UIDocumentPicker` on iOS).
- Safe areas and notches (`SDL_GetWindowSafeArea`), orientation changes and, on Android, folding (the Java launcher
  already handles unfolding; see `docs/ANDROID.md`).
- The app lifecycle: SDL's app events (background, foreground, low memory) replace the desktop's minimise/restore around
  starting the game.

### 2. A renderer per phone OS (assumed reusable, checked at the interface)

- **iOS [Mac]:** `launcher/render/metal/renderer_metal.mm` takes the window's `CAMetalLayer` as its native handle
  (checked: `mtl.layer = window ? (__bridge CAMetalLayer *)window : nil`) and imports only Foundation, Metal and
  QuartzCore. That is very likely reusable as is with a layer from `SDL_Metal_CreateView` / `SDL_Metal_GetLayer`. To
  confirm on the Mac: the shaders it loads (built by the launcher's CMake for macOS) and the `-framework AppKit` link line
  in `launcher/CMakeLists.txt`, which iOS cannot use.
- **Android:** `launcher/render/vulkan/renderer_vulkan.cpp` creates its surface only for X11 and Wayland (checked:
  `vkCreateXlibSurfaceKHR`, `vkCreateWaylandSurfaceKHR`). It needs the surface from `SDL_Vulkan_CreateSurface` (or
  `vkCreateAndroidSurfaceKHR`), and the Vulkan loader's Android names. The game's own Vulkan path on Android
  (`src/render`, `src/rhi`) already runs on phones, which is a reference for the device quirks (see `docs/ANDROID.md`,
  drivers and Adreno).
- A third option for both: draw the launcher through the game's RHI (`src/rhi`), which already abstracts Metal and Vulkan.
  Assumed, not checked how much of the launcher's draw API (`launcher/render/draw.h`) maps onto it.

### 3. Fonts

- iOS: `launcher/render/font_coretext.mm` uses CoreText and CoreGraphics (checked), which exist on iOS. [Mac] confirm no
  AppKit-only calls and that the system font names exist.
- Android: there is no fontconfig, and `launcher/render/font_freetype.cpp` finds fonts through it (checked). Use FreeType
  with an embedded font (the game embeds one: `src/platform/embed_font.cmake`, `ui_font.cpp`) or read `/system/fonts`.
- The launcher's own limits stay: Latin, Cyrillic and Greek only (`launcher/lang/README.md`).

### 4. The model: what the launcher *does* (the biggest part)

On the desktop, `launcher/model/tasks_tools.cpp` drives Python tools (`tools/*.py`) as child processes and reads their JSON
progress events. **A phone cannot do that** (no Python, no child processes, no compiler). The phone launcher's real jobs
already exist in other forms, and the shared UI would need a *mobile model* behind it that calls them in-process:

| Job | Desktop | Android today | iOS today |
|---|---|---|---|
| Check and choose the disc | `launcher/model/disc_check.cpp` (C++) | `GameFiles`, `GamePack` (Java) | `ios_app.mm`, bookmark + picker |
| Import the game pack | n/a (the PC makes it) | `GamePack`, `src/android/pack_loader.cpp` | n/a (built in) |
| Mods | `tools/mods.py` through the Mods page | `ModsMenu`, `ModImport`, `launcher/model/mods_native.cpp` (shared) | `src/ios/ios_mods.mm` |
| Device check (GPU, memory, drivers) | the doctor | `DeviceCheck.java` (needs the repo's "move logic to src/" rule) | `ios_env.mm` |
| Saves, settings, language | `launcher.ini`, `sa.ini` | `LauncherActivity` | `ios_app.mm` |
| Start the game | spawn `sa` | `SAActivity` | same process, SDL window |

The shared UI code (`launcher/screens/*`) talks to `launcher::App` in `model/tasks*`. For phones, `App` would need an
interface with two implementations (desktop: Python processes; mobile: in-process C++ calls), so the screens do not
change. Today it is one concrete class: that refactor is the real work, bigger than the platform layer.

Logic that is now Java (`DeviceCheck`, `ModImport`, ...) should move to shared C++ under `src/` first (the platform rules,
`docs/PLATFORM_RULES.md`, already ask for it: shims stay under 400 lines), so both launchers can call it.

### 5. Layout for a phone

The desktop pages are full pages with a Back button (as of the full-page change), which fits a phone. To do: a bottom tab
bar instead of the title-bar tabs, larger touch targets (the UI's `px()` scale and 44 px rows are a start), landscape and
foldable layouts, no hover states.

## Order I would suggest

1. **Prove the platform layer on desktop.** Write `platform_sdl3.cpp`, run the launcher on Windows through it with the
   existing D3D11 renderer. Testable on this PC; no phone needed. (If B is chosen instead, skip to 5.)
2. **Make the model an interface** (desktop and mobile implementations). Desktop behaviour must not change.
3. **Android:** SDL Vulkan surface, an embedded font, touch to mouse, the mobile model backed by the existing pack loader and
   mods code. The Android SDK and an emulator are available on the PC (the SDK is installed locally by the launcher now:
   `tools/android_env.py`).
4. **Move the Java logic** (device check, mod import) to `src/` and retire the Java launcher screens once the shared one
   matches them.
5. **iOS [Mac]:** the `CAMetalLayer` from SDL, CoreText, the document picker and bookmark code from `ios_app.mm`, adding
   the launcher sources to `src/ios/ios.cmake`, then retiring `SALauncher`.

## Unknowns to settle first

- A or B (above).
- How the launcher's draw API maps onto the game's RHI (a possible way to avoid two renderers).
- Whether the launcher's pages (`sheets.cpp`, `mods.cpp`) need layout rework for narrow screens or can scale.
- iOS review constraints for a personal build are not an issue (the app is built by the person for their own device,
  `docs/IOS.md`), but anything distributed would need its own review.
- Testing: Android through the emulator or a phone; iOS only with a Mac, Xcode and a device or simulator.
