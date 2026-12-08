# stunt-timer

Times your jumps. While you are in a vehicle with all four wheels off the ground a counter runs at the top of the picture; when
you land, the air time of that jump stays on screen for four seconds and the best one is kept at the top left. A hop shorter than
0.4 s does not count. F8 resets the best.

How it works: `timer.every(100, ...)` asks `vehicle.isInAir(car)` ten times a second, `timer.after(4000, ...)` hides the result again,
and a frame handler draws with `hud.text`. `timer.cancel(id)` stops a timer that is no longer needed (here, the hide timer of the
previous jump).

Needs a running game with a loaded save, and API 0.5 (`game.api`). Jump a ramp, or `lua exec stunt-timer vehicle.setPosition(player.vehicle(), x, y, z + 40)` to drop the car.
