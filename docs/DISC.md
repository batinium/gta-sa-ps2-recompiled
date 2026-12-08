# Disc

The only supported disc is **Grand Theft Auto: San Andreas, PlayStation 2, USA, v1.03**.

- Boot executable: `SYSTEM.CNF` names `cdrom0:\SLUS_209.46;1`; the ELF's SHA-1 must be
  `f5f1965481d93dc1ff9d25a09ccc3fab0bede3bf` (checked by `tools/sa_disc.py` and at start-up).
- The ELF is stripped; the function map in `game/sa/functions.csv` was recovered by analysis (Ghidra, tools/).
- Eight `.NM` code overlays on the disc are loaded at run time (`tools/sa_overlays.py`, `src/game/sa_overlays.h`).
- `python3 tools/sa_disc.py check <iso>` verifies a disc image; nothing from the disc is stored in this repository.
