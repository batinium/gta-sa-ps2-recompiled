# car-cycler

`[` / `]` step through a list of eleven models (shown as a toast), `Home` spawns the chosen one in front of you with random
colours, `End` deletes the last one. Spawning a new car first releases the previous one.

Edit `MODELS` at the top: any vehicle model id works, the Lua side loads and releases the model for you.
Cars you spawn are handed back to the game when the mod reloads.
