# Example mods

Small Lua mods that use only the public script API (docs/MODS.md "Scripts"). `stunt-timer` needs API 0.5 (`vehicle.isInAir`, timers); `settings-gauge` needs API 0.4; `popup-menu`, `speedometer` and `photo-camera` need API 0.3
(drawing, `ui.menu`, camera); the others run on 0.2 too. Copy a folder into your mods folder, then
`mods reload` and `lua reload` (or restart). Each folder has its own README.

- `hello-lua`: spawn a car, give a pistol, speed toast, `require`, a save file.
- `lua-events`: every event the API sends, plus a status hotkey.
- `popup-menu`: Keypad 5 opens a list menu (`ui.menu`), Up / Down and Enter choose.
- `car-cycler`: `[` `]` pick a car model, Home spawns it, End removes it.
- `saved-spot`: `,` saves your position to a file, `.` teleports back.
- `speedometer`: a speed gauge (number and bar) drawn on the HUD while driving, km/h or mph.
- `stunt-timer`: air time of every jump and the best one (API 0.5: `vehicle.isInAir`, `timer.every`, `timer.after`).
- `photo-camera`: a fixed camera in front of you (`camera.setFixed`), Keypad 0 on and off.
- `weapon-loadout`: cycle four weapon sets and give them.
- `wanted-lock`: hold the wanted level at a fixed value.
- `time-weather`: step the clock and the weather by key.
- `ped-escort`: an armed ped that stays near you (moved by script, no AI).
- `custom-hotkeys`: `keys.on`, modifiers, chords, the `key` event, choosing free keys.
- `white-infernus`: a data-only mod (no Lua).
- `settings-gauge`: a speed gauge with a settings page (API 0.4: `[settings]` in `mod.ini`, `settings.register`, `settings.get`, `on_setting_changed`).
- `settings-for-ini`: a settings page for a mod that keeps its options in its own ini (`settings.json` with `file` and `ini_key`).
