# Contributing

Thanks for helping. This is a hobby project that turns the PS2 version of San Andreas into a native program. Small, focused
changes are easiest to review.

## Ground rules

- **No game data in the repository:** no disc image, no `SLUS_209.46` / ELF, no generated C++ (`generated*/`), no disassembly
  or decompile listings, no extracted assets, no screenshots of the game. Mods you want to discuss: link them, do not add them.
- **One codebase for every platform:** gameplay, menus, input mapping, touch layouts and settings are written once, in C++, in
  `src/` and `launcher/` ([Platform rules](docs/PLATFORM_RULES.md)). `android/` and `ios/` are thin shims.
- **Search before you write a helper or use a game address:** [Search before you write](docs/HELPERS.md)
  (`python3 tools/find_helper.py <words>`, `tools/guestfn.py`, `tools/guestfield.py`).
- **Every new text a player sees** goes through `tr()` and needs a line in every language file (`launcher/lang/`,
  `python3 tools/i18n.py check` must report 0 missing). A change that alters behaviour keeps a switch back to the old one and
  is documented in `docs/` ([Settings](docs/SETTINGS.md)).
- **Strings, docs and tests in the same change** as the code.

## Testing

Test what you changed, then stop: the smallest test first, a game run only when nothing smaller can show the change.

1. **The gates** (about a minute, no game, no disc needed). One run, every gate in parallel, one line each:

   ```sh
   sh tools/hooks/pre-merge-gates.sh              # duplicates, platform rules, docs, i18n, unit tests, old Python, env switches, shaders
   sh tools/hooks/pre-merge-gates.sh --list       # the gate names and commands
   SA_GATES_ONLY="i18n docs" sh tools/hooks/pre-merge-gates.sh
   python3 tools/install_hooks.py .               # optional: run the gates before every commit
   ```

   If your shell has no `python3` (Windows), run the commands of `--list` directly with `python`.
2. **Unit tests for the Python tools:** `python3 -m unittest discover -s tests/tools -q`, and the tests in `tools/tests/`
   (for example `python3 tools/tests/phone_abi_test.py`).
3. **Headless checks for C++ code:** each feature has a `tests/<name>/` program and a runner `tools/<name>_check.py` that
   builds it with your C++ compiler and runs it (for example `python3 tools/keymap_check.py`, `tools/touch_check.py`,
   `tools/pack_status_check.py`). A new feature needs one. On Windows put an llvm-mingw `bin` folder on `PATH` and set
   `CXX=clang++`. The table in [Releasing](docs/RELEASING.md) lists what each check covers.
4. **Launcher pages** run hidden (`--screenshot`, no window): `tools/launcher_*_check.py`. Build the launcher first
   (`python3 tools/build.py --launcher`).
5. **A hidden game run** (only when 1-4 cannot show it): the runners in `tools/` start the game without a window through
   `tools/gamectl.py` and talk to it over the control channel. Use a scratch `SA_HOME`, one game at a time, and stop it when
   you are done. Tests that need the game need your own disc and a build; none of them ships game data.

Say in your pull request which of these you ran and what you skipped.

## Pull requests

Describe what changed and why, how you checked it, and which platforms you could not try. Keep commits small. Do not push
generated files or build output.
