# Documentation

The pages of GTA San Andreas PS2 Recompiled.

| Page | What it covers |
|---|---|
| [GETTING_STARTED.md](GETTING_STARTED.md) | first run on a computer and on a phone, in one page |
| [SA_PLAY_CHECKLIST.md](SA_PLAY_CHECKLIST.md) | story missions, school lessons and side activities to check during a playthrough; scoped player confirmations |
| [FEATURES.md](FEATURES.md) | every feature in one list: what it does, where to find it, since which version (generated from [features.json](features.json) by `tools/gen_features.py`) |
| [MODS_GUIDE.md](MODS_GUIDE.md) | what works with mods, adding one, conflicts, crashes |
| [LAUNCHER.md](LAUNCHER.md) | the launcher app on every platform: disc check, build with progress, mods, settings, saves, logs; touch, turning and resizing, the SDL3 and native backends, the phone's game pack, the command line |
| [MOBILE_LAUNCHER_SDL.md](MOBILE_LAUNCHER_SDL.md) | one launcher for desktop and phones on SDL3: the original proposal and where each item stands now |
| [MACOS.md](MACOS.md) | the Mac: requirements (Apple Silicon, macOS 14.5), first run, Gatekeeper, offline libraries, making the dmg |
| [WINDOWS.md](WINDOWS.md) | Windows: requirements, first start, SmartScreen, Direct3D 11 or Vulkan, where the data is, blocked downloads |
| [LINUX.md](LINUX.md) | Linux: the AppImage (Steam Deck, 64-bit ARM), requirements, dependency check, build and run |
| [FREEBSD.md](FREEBSD.md) | FreeBSD: packages, build and run |
| [ANDROID.md](ANDROID.md) | the Android build: APK, launcher, touch controls, install on a phone, a second screen |
| [MOBILE_GPU.md](MOBILE_GPU.md) | review of the Vulkan renderer for phone GPUs (Mali, Adreno, PowerVR): risks, what to test first |
| [COMPATIBILITY.md](COMPATIBILITY.md) | what players report, device by device: will it run on yours |
| [OFFLINE_SETUP.md](OFFLINE_SETUP.md) | when an antivirus or proxy blocks a download: every file the build fetches, its address, checksum and folder, to save by hand (generated from the launcher's Manual setup list) |
| [SIDELOAD.md](SIDELOAD.md) | getting the game onto an Android phone (APK + game pack) or an iPhone / iPad (build it yourself with Xcode), step by step |
| [IOS.md](IOS.md) | the iPad / iPhone personal build: tools/ios.py, signing with your Apple ID, the disc, controls, where data lives |
| [RELEASING.md](RELEASING.md) | for maintainers: version bump, packaging for each platform, signing, the checks to run, what a person must verify on a clean machine |
| [AI_CONTRIBUTING.md](AI_CONTRIBUTING.md) | sending a change made with an AI coding agent: a prompt to start from, what to run, what is not accepted |
| [TASKS.md](TASKS.md) | what we need other people for: playing on your device, races and modes, languages, mods, hard problems |
| [PLATFORM_RULES.md](PLATFORM_RULES.md) | where code lives so every platform gets a feature the same day, and the checks that keep it so |
| [SHARED_CODE.md](SHARED_CODE.md) | one copy of game-neutral code for every game: where shared code lives, how a game plugs in, the shared-code check |
| [HELPERS.md](HELPERS.md) | generated: where shared helpers live, and the helpers that are still copied around |
| [SAVES.md](SAVES.md) | quick saves, autosaves, trying a failed mission again; importing and exporting PS2 saves on every platform |
| [ACHIEVEMENTS.md](ACHIEVEMENTS.md) | RetroAchievements: signing in, what counts, offline, how it is built |
| [ICON.md](ICON.md) | the app icon made from your own disc |
| [ANALYZER_SYMBOLS.md](ANALYZER_SYMBOLS.md) | the optional symbol table of the analyzer (not shipped) |
| [DISC.md](DISC.md) | the one supported disc, how it is checked, what is read from it |
| [DESIGN.md](DESIGN.md) | how the repository is laid out and the rule for runtime changes |
| [CONTROLS.md](CONTROLS.md) | keyboard, mouse and gamepad layouts, mouse look, free aim |
| [ICON_PACKS.md](ICON_PACKS.md) | your own pictures on the touch buttons: using a pack, making one |
| [MULTIPLAYER.md](MULTIPLAYER.md) | up to eight players over the network: how to play, who can join, what the others can see, how it is built, and the open tasks for anyone who wants to help |
| [MULTIPLAYER_MODES.md](MULTIPLAYER_MODES.md) | make your own game for several players: copy the template, try it, send it in; what is accepted |
| [server/meeting](../server/meeting/README.md) | the meeting point, the small server that helps two games in different homes find each other: what it sees and stores, running your own |
| [SETTINGS.md](SETTINGS.md) | the F2 settings menu, the Look choice (PS2 / PC-like / My own), the CRT filter, aspect ratio and HUD |
| [UX_MENUS.md](UX_MENUS.md) | design note for the menu round of 2026-11-29: sizes, rail, keys that open the pages, desktop and phone; what can be switched back |
| [ENV_OVERRIDES.md](ENV_OVERRIDES.md) | `env.txt`: environment switches without a shell, the F2 page Support > Overrides, how old `sa.ini` defaults are updated |
| [PRIVACY.md](PRIVACY.md) | the launcher's update check and the downloads of an update you start, and what they send |
| [TRAINER.md](TRAINER.md) | the F5 trainer, teleport places and interiors, free camera, script commands |
| [LANGUAGES.md](LANGUAGES.md) | design note: showing fan translations (other alphabets, CJK, Arabic) given the console game's 8-bit text and font; limits, what packs ship, a staged plan |
| [MODS_QUICKSTART.md](MODS_QUICKSTART.md) | one page: how to install a mod (zip in the mods folder, press Install), where the folder is, common problems |
| [MOD_CATALOGUE.md](MOD_CATALOGUE.md) | adding a mod to the launcher's Mods > Catalogue: the steps, what an entry can say |
| [MOD_PACKS.md](MOD_PACKS.md) | installing a whole mod pack from the launcher, what is left out, the recipe format |
| [MODS.md](MODS.md) | the mods folder, Mod Manager (F5 > Mods), merge rules, Lua scripts and their API |
| [MODS_COMPAT.md](MODS_COMPAT.md) | which mods are known to work, and what to expect from the ones that do not |
| [MOD_INDEX.md](MOD_INDEX.md) | one row per mod folder and download of one user's collection: what it is, category, author, recomp status, known conflicts and duplicates |
| [MOD_PROFILES.md](MOD_PROFILES.md) | your own names, categories, tags and load order for the mods, profiles (sets of mods that are on), snapshots, export / import: `mods_meta.json`, `tools/mods.py profile / meta / snapshot` |
| [MODS_MAPS.md](MODS_MAPS.md) | map mods |
| [MODS_IDS.md](MODS_IDS.md) | model ids, new models and new vehicles from mods |
| [MODS_PORTING.md](MODS_PORTING.md) | porting a PC mod: what comes over as it is, what is rewritten (ASI / DLL ideas become Lua), what cannot come along |
| [MODS_SUBMIT.md](MODS_SUBMIT.md) | sharing a mod through a community catalog: the manifest ([mod-catalog/manifest.schema.json](mod-catalog/manifest.schema.json), [example](mod-catalog/example.manifest.json)), the submission rules and checks; the catalog is a design, not built yet |
| [AGENT_MODDING.md](AGENT_MODDING.md) | for an AI assistant or a person in a hurry: which kind of mod needs what, the commands (`tools/mods.py`, `mods report`, `lua exec`), the rules for a mod and a pull request, the host calls PC mods still lack |
| [CLEO.md](CLEO.md) | PC CLEO scripts (.cs) in mods: how they run, what is supported, the safety checks |
| [AUDIO.md](AUDIO.md) | 3D sound: where the game hears from, distance attenuation, the `audio3d` report |
| [SHADERS.md](SHADERS.md) | how shaders are written once (HLSL) and compiled for D3D11, Vulkan and Metal; adding one; the shader check |
| [PERFORMANCE.md](PERFORMANCE.md) | frame rate caps, VU1 compilation and the counters to read |
| [UPSCALING.md](UPSCALING.md) | upscalers (FSR 1, MetalFX), render resolution, frame generation and the DLSS / FSR 3 plan |
| [BACKEND_PARITY.md](BACKEND_PARITY.md) | the same frames through Metal, Vulkan and D3D11: `tools/backend_parity.py` draws the same scenes in hidden runs and compares the pictures |
| [RECORDING.md](RECORDING.md) | recording gameplay (Ctrl+Shift+F12) |
| [DEBUGGING.md](DEBUGGING.md) | for testers: the Debug button, the zip it makes, the device report (GPU, driver, features), sharing from Android, iOS and a computer |
| [REPORTING.md](REPORTING.md) | reporting a problem: run logs, crash / freeze reports, the plugin health table (the report page), safe mode, `tools/bugreport.py` |
| [PS2RECOMP_PATCHES.md](PS2RECOMP_PATCHES.md) | every change to the runtime and the shared code, with its switch and why it exists |
| [SA_PATCHES.md](SA_PATCHES.md) | San Andreas' changes to its own code, in the same form |

Renderers: the two main ones are **Vulkan** (Windows, Linux, Android) and **Metal** (macOS, iOS); each carries its own upscaler and
frame generator (DLSS on Vulkan, MetalFX on Metal; [UPSCALING.md](UPSCALING.md)). D3D11 stays as a frozen fallback on Windows:
it still works, but new graphics features are not added to it.

Top level: [`README.md`](../README.md) (build and run), [`THIRD_PARTY_NOTICES.md`](../THIRD_PARTY_NOTICES.md), `LICENSE`.
Rows of `PS2RECOMP_PATCHES.md` and `SA_PATCHES.md` that mention files or documents from the fork base which this repository does not
carry are history of that base and have no counterpart here; the launcher is in `launcher/` again (`LAUNCHER.md`), and
the Android host is back in `src/android/` and `android/` (`ANDROID.md`).
