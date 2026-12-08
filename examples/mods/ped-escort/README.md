# ped-escort

`Page Up` spawns a ped (model 102) with an AK-47 near you, `Page Down` deletes it. Every half second the script checks the distance
and moves the ped next to you if it is more than 15 m away, so it never gets left behind. It does not fight on your side by
itself: the API has no group, task or relationship commands, so this is a prop with a gun, not a real bodyguard.
Peds spawned by a mod are handed back to the game when it reloads.
