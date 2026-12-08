# Environment overrides (env.txt)

Many switches of the game are environment variables (`SA_*`, `PS2X_*`). A shell can set them; a player who starts the game from the
launcher or the desktop cannot. The game therefore reads one more file, `env.txt`, next to `sa.ini`.

## The file

```
# one switch per line: NAME=value
SA_MODDRAW_BUDGET_MB=4096
SA_TEX_ARENA=0
```

- Lines starting with `#` (or `;`) are comments; blank lines and an `[env]` heading are ignored. Values may be quoted.
- Only names that start with `SA_` or `PS2X_` and consist of capital letters, digits and `_` are used. Anything else is skipped and
  named in the log. `SA_HOME`, `SA_DATA_DIR`, `SA_APP_DIR`, `SA_SETTINGS_INI` and `SA_ENV_FILE` cannot be set here: the game needs
  them to find the file.
- The file is read once at start, before anything else looks at the environment. If the same variable is already set in the real
  environment, the real one wins and the file's line is not used. The start of the log says which lines were applied and which lost.
- If a name is given twice, the last line counts.
- It works the same on Windows, macOS, Linux, Android and iOS. `env.txt` lives where `sa.ini` lives (the data folder, or next to the
  game in an older layout). `SA_ENV_FILE=<path>` uses another file.

The switches themselves are described next to the feature they change; `docs/PS2RECOMP_PATCHES.md` lists each one with what it does.

## In the game: F2 > System > Advanced > Overrides

The page lists the switches that matter most (memory, texture arena, mod drawing, menus) with a short explanation. Each row is
**Default** (no line in the file), **On / Off**, or a number. Changing a row edits `env.txt`; every other line of the file, comments
included, stays as it is. A row whose variable is set in the real environment is greyed out. Changes apply after a restart. Switches
that have no row are edited in the file; the page says how many such lines it holds. "Reset everything" does not touch this page.

## Updating from an older `sa.ini` (defaults.version 4)

`sa.ini` only needs the values that differ from the default, but older builds also wrote values that happened to equal the default
of their time. When a default changes, such a line would keep the player on the old value without them ever having chosen it.
Version 4 handles the Game memory setting: a `game.ram_mb=128` from a file made before version 4 is removed, so a computer with 8 GB
of RAM or more starts with the new 256 MB default (a phone's default is still 128 MB). Any other value (32, 64, 256) is a choice and
stays, as does Model memory.

- Before the file is rewritten, the old one is copied to `sa.ini.bak`, and the game logs which lines it dropped.
- Choosing 128 MB again in System > Memory and limits afterwards is kept: the file then carries `defaults.version=4`, so it is not migrated again.
- Hidden test runs and `SA_SETTINGS_INI` runs never rewrite the file.

Check: `python3 tools/env_override_check.py` (no game needed).
