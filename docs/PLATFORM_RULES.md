# Platform rules

The game runs on Windows, macOS, Linux, Android and iOS from one source tree. These rules keep it one game: a feature
is written once, in C++, and every platform gets it the same day. They apply to every change, by anyone.

## Where code lives

| Folder | Holds | Rule |
|---|---|---|
| `src/game/`, `src/ui/`, `src/settings/` | gameplay, menus, settings, button prompts | platform-neutral C++; no `#if __ANDROID__` / `__APPLE__` for behaviour (only for a call the platform layer does not offer yet, with a note) |
| `src/platform/` | window, events, input, audio, frame pacing, and shared input features: `input_router.*` (virtual pads, camera drags, menu requests), `touch/` (the on-screen touch controls) | the only place that talks to SDL; per-OS code inside it is the exception, small and marked |
| `src/render/`, `src/rhi/` | drawing (Metal, Vulkan, D3D12) | API-specific backends behind one interface |
| `android/` (Java), `ios/` (Objective-C / Swift), `src/android/`, `src/ios/` | **thin shims**: app lifecycle, file / document pickers, permissions, JNI / Objective-C bridges, store and packaging glue (Android's launcher activity and `LauncherBridge` are this: what the shared launcher cannot do itself) | no gameplay, no UI layouts, no input mapping, no settings logic. A shim passes data across; it does not decide |
| `launcher/` | the launcher: one C++ program on every platform (Windows, macOS and Linux with their own window layers; Android and iOS, on the SDL3 layer) | screens, rules, strings and touch layout are written once; a platform adds a window / input layer and hooks (file picking, starting the game, device facts) through the interfaces in `launcher/model/` and `launcher/platform/`, never a second launcher. It shares settings with the game through the game's files. Handing a file to the person (the problem report) is such a hook: `launcher/model/report_share.h` names the files, the platform shows its share sheet (Android `LauncherBridge.shareFiles`, iOS `sa_launcher_host.share`); the zip itself is made in C++ (`src/debug/bundle.h`), never in a shim |

## The rules

1. **Shared logic lives in `src/`.** Gameplay, UI, touch layouts, input mapping and settings are C++ in `src/game`,
   `src/ui` or `src/platform`. If a phone needs a feature, the feature goes into C++ and the phone gets a bridge call.
2. **Platform folders are thin shims.** A Java / Kotlin / Objective-C / Swift file stays under 400 lines and holds no
   layout data, no pad mapping and no game rules. If a shim grows, the logic moves to `src/`.
3. **Nothing is duplicated per platform.** One layout file (`src/platform/touch/layouts/default.json`), one hit test,
   one settings registry, one set of button names (`src/game/sa_glyphs.*`). A second copy for another platform is a bug.
4. **All input goes through one router.** Keyboard, mouse and gamepads are read by the platform layer
   (`src/platform/platform.h`); every other source - the touch controls, a bridge from Java or Objective-C, synthetic
   test input - goes through `src/platform/input_router.h` and reaches the game as the same virtual pad, camera drags
   and menu requests. Game code never reads SDL or OS input directly.
5. **New features have a desktop headless test.** Logic that runs on a phone must be testable on a computer without a
   phone, a window or the game: plain C++ with a check under `tests/<name>/` and a runner in `tools/` (example:
   `tools/touch_check.py`). Each folder under `src/platform/` has its `tests/` folder. Things that need the game are
   checked in a hidden run over the control channel (`PS2X_CONTROL=1`, `tools/gamectl.py`), for example the `touch`
   command's synthetic touches.
6. **Data is versioned.** Files the game reads (layouts, settings) carry a version; an unknown version or an unknown key
   is refused with a message, never silently ignored.
7. **Retired code is marked and dated by its replacement.** When a platform-specific implementation is replaced by a
   shared one, it may stay as a fallback until the shared one is verified on devices: marked RETIRED at the top, listed
   in `tools/check_platform_rules.py`'s `ALLOW` with the reason, and deleted afterwards. That list only shrinks.

## Checking

```
python3 tools/check_platform_rules.py     # the rules above, as text checks of the tree
python3 tools/touch_check.py              # the touch controls' desktop test
python3 tools/overlay_exits_check.py       # every overlay screen has a Back / Close button, B / Start / Esc (docs/CONTROLS.md "Leaving a screen")
```

`tools/doctor.py` runs the rules check too when it finds a git checkout. To run it (with every other merge gate)
before every commit and merge, install the gates hook (docs/HELPERS.md "The gates"):

```
python3 tools/install_hooks.py .                   # pre-commit + pre-merge-commit: tools/hooks/pre-merge-gates.sh
cp tools/hooks/pre-commit.sample .git/hooks/pre-commit    # or only the platform rules (append its line to an existing hook)
```

## Adding a platform

A new platform (a console, a new phone OS) gets: an SDL3 build (or a backend of `platform.h`), a renderer backend if
needed, and a shim folder for lifecycle and file access. It gets the touch controls, the settings menu, the button
prompts and every game feature without new code; if it does not, the missing piece belongs in `src/`, not in the shim.
