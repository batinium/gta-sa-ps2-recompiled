# settings-gauge

A speed gauge (number and unit, bottom right) with its options on a settings page, to show per-mod settings (API 0.4).

Open F5 > Mods > Settings gauge > **Settings**: a switch (show), a choice (km/h or mph), a stepper (size, 50 to 200 %), a key
(F7 by default; Enter, then press a key, or Left / Right to pick one) and a stepper declared by the script (background opacity).
The page is built by the game from the `[settings]` block of `mod.ini` and from `settings.register` in `scripts/main.lua`; the
mod has no menu code. Values are saved in `settings.ini` in this folder, never in `sa.ini`. The script reads them with
`settings.get(key)` (a boolean, a number, or text), changes them with `settings.set`, and hears every change in
`events.on("on_setting_changed", function(key, value) ... end)`. The hotkey is claimed through the Mod keys page, so a clash with a game
key shows there.

Needs a running game with a loaded save, and API 0.4 (`game.api`).
