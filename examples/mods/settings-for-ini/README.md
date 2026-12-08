# settings-for-ini

Shows how a mod that keeps its options in its OWN ini (a CLEO mod with `GlowMod.ini`, say) gets a settings page without code: `settings.json`
names each setting with `file` (below the mod's folder) and `ini_key` (`Section:Key`, or just `Key` for a line outside any section). The game
reads the value from that ini and writes a change back into the same line, leaving the rest of the file, its comments and its line endings
as they were. Put `settings.json` next to the mod's own ini, in the mod's folder (here a stand-in `GlowMod.ini` sits beside it). The same
fields work as `[settings]` lines in `mod.ini` (`glow.file`, `glow.ini_key`).

Needs API 0.4 only for the page: the mod itself can be any CLEO script that reads that ini when it starts (a change applies at its next read).
