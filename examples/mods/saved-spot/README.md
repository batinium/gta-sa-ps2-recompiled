# saved-spot

`,` writes your position and heading to `save/spot.txt` inside the mod folder (the only place a script may write).
`.` reads it and moves you there, or your car if you are driving. One spot only; extend it with a table of files
(`save/spot1.txt` ...) if you want more.

The coordinates are the game's own, so they are the same ones `lua exec saved-spot return player.position()` prints.
