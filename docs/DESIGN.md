# Design notes

- `third_party/PS2Recomp`: the recompiler (`ps2xRecomp`, analyzer) and runtime (`ps2xRuntime`: EE/VU/GS/IOP/SPU2),
  with this project's patches (`docs/PS2RECOMP_PATCHES.md`, rows marked `[sa]` are San Andreas fixes).
- `game/sa`: recompiler config and function map. `generated/` (never committed; the default folder, `--generated DIR` picks another) holds the code translated from your ELF.
- `src/`: the SDL3 host (window, input, audio), the GS hardware renderer and RHI (Metal on macOS), settings, debug tools.
- `launcher/`: the native launcher (own window and renderers; `docs/LAUNCHER.md`). `android/`: the Android app (Java launcher and touch controls; `docs/ANDROID.md`). `tools/`: the Python build, disc, recompile, mod and test tools. `tests/`, `tools/tests/`: CLEO test scripts and mod-format tests. `examples/mods/`: small example mods.
- `src/game/sa_overrides.cpp`: host overrides for guest functions; each one says why it exists.
- Rule of thumb: fix emulation bugs in the runtime (behind an env switch back to the old behaviour), not per game function.
