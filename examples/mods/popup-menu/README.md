# popup-menu

Keypad 5 opens a list menu with four entries (car, weapons, weather, heal). Up / Down and Enter choose, Backspace closes; the
D-pad and Cross / Circle do the same on a pad. The weather entry leaves the menu open so you can step through the types.

How it works: `ui.menu(title, items, on_select)` (API 0.3) draws the list on the HUD and handles the keys. `on_select(index)`
runs on a pick and the menu closes unless the function returns `true`. While it is open the player is frozen so the arrow keys
do not move CJ. `hud.print("Done.", 1500)` shows free text; in 0.2 this needed a text key from an `.fxt`.

Needs a running game with a loaded save, and API 0.3 (`game.api`). `mods reload` then `lua reload` after copying the folder.
