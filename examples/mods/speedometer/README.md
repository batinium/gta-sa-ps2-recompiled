# speedometer

A gauge at the bottom right of the picture while you drive: the speed as a number (km/h or mph) and a bar that fills to
220 km/h and turns amber, then red. F7 switches it off and on, F4 changes km/h and mph.

How it works: an `events.on("frame", ...)` handler reads `vehicle.speed` and draws with `hud.text` and `hud.rect` (API 0.3) every
frame; what is not drawn again disappears. `anchor = "right"` keeps it at the right edge when the HUD setting is Screen edges.
Version 1.0 of this example used a toast once a second, because 0.2 could not draw.

Needs a running game with a loaded save, and API 0.3 (`game.api`).
