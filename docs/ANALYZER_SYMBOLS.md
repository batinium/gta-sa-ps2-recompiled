# Analyzer: the SDK symbol table

`ps2_analyzer` can name the functions of Sony's SDK libraries (`sceSifInitRpc`, `sceGsSyncV`, ...) by matching code
hashes against a symbol database in the format of `sce-symbol-scanner` (`symbols.json` + `tree.json`).

The database is made from Sony's libraries, so this repository does not bundle it. By default
(`PS2X_WITH_SCE_SYMBOLS=OFF`) the analyzer is built with a stub: it runs, finds functions by its other passes (debug
symbols, JAL scan, control flow) and prints `symbol database not bundled; generate your own from your own SDK`
for the SDK-naming step. The game recompile (`tools/recompile.py`) does not depend on it: the main ELF's library
functions are listed in `game/sa`, and the library functions of the `.NM` overlays that must run as runtime stubs (MPEG.NM's
libmpeg / IPU calls) are pinned in `tools/sa_overlays.py` (`PINNED_STUBS`). Without that list MPEG.NM compiled its own
libmpeg, which needs an IPU the runtime does not emulate, and every boot movie hung with no picture (2026-12-01 to 12-04).

Two ways to get the names:

1. **At run time (no rebuild):** build the database from your own SDK with `sce-symbol-scanner`, then pass the folder
   that holds `symbols.json` and `tree.json` as the third argument: `ps2_analyzer game.elf out.toml <db_dir>`.
2. **Compiled in:** put your own `sce_symbol_database_data.h` (the same data as chunked string literals, in
   namespace `ps2recomp::sce_symbol_database`: `kSymbolsJsonChunks`, `kTreeJsonChunks`) in a folder and configure with
   `-DPS2X_WITH_SCE_SYMBOLS=ON -DPS2X_SCE_SYMBOLS_DIR=<folder>`. The default folder is `internal/local-data` in the
   checkout, which git ignores.

The analyzer's own description is in `third_party/PS2Recomp/ps2xAnalyzer/Readme.md`.
