# multiplayer-race

Street races for one to eight players.

**You do not have to install this.** The game has these races built in: play together (F2 > Multiplayer) and press R. This folder is where they
are made, and it is an example for your own mods (API 0.7, docs/MODS.md). To change something, copy the folder into your mods folder and edit the copy: it
then runs instead of the built-in races, also when you play alone.

## Play

Press **R** for the race menu. On a controller: hold **Select** (View, Create, Minus) and press **up** on the D-pad. With touch controls: the two people at the top, then *Race, fight and more > Race each other*. During a race the same
key opens the way out (leave, or stop it for everybody); with touch controls tap the line at the top.
What is said below about keys is then a button on the screen, or Select and the D-pad.

- **Race to my map marker.** Pause the game, open the map and put the target somewhere, as always. The race goes there along real roads, from where you are.
- **Ready-made tracks.** Ten, at least three in each part of the map:
  - Los Santos: Grove Street to the beach, Vinewood hills, Market laps
  - San Fierro and country: Over the hills, Down Mount Chiliad (by bike), Downtown laps, Angel Pine to Flint County
  - Las Venturas and desert: Up the Strip, Fort Carson to El Quebrados, Redsands laps
- **Make a track.** Drive around. **Y** sets the start line, then a checkpoint wherever you are. **N** takes the last one away. **R** saves it, one way or as laps. It is then under **My tracks**, also after a restart.

Your friends are asked on their screen: **Y** joins, **N** does not (controller: Select and right, Select and left). Press Y yourself to start before everybody
has answered. Whoever joins is brought to the start. Then 3, 2, 1, GO.

**Everybody drives the same car.** One is set already (a Sultan; a bike down Mount Chiliad). Whoever makes the race can change it for all until it starts: press R while the others
are asked (or tap *Change the car*). Everybody sees it at once. Afterwards you are back at your own place, with your own car.

Drive through the red columns. The square on the radar is the next one, the small one is the one after it. At the top right you see
your place and your time.

- **Stuck, or upside down?** Hold **Y** for a second (controller: Select and right; touch: the button *Back to checkpoint*, there when you stand still): you are back at the last checkpoint with a repaired car.
- **Dead?** When the hospital lets you go you are back at the last checkpoint too.
- **Options.** How many laps, and the car that your races begin with.
- **Enough?** R, then "Leave the race". Who made the race can also stop it for everybody.
- When the first one is home, the others have two minutes. Then everybody sees the list of times.
- **Home before the others?** You are a ghost: nobody sees or touches you, nor can you touch them. After three seconds you watch the best placed one who still races. Left click
  (Cross, or a tap): the next one. F (Triangle, or the button): your car, and back. You cannot get out of it before the race is over.

Alone it is a race against the clock. The game remembers your best time on every track, but not for races to the map marker.

There is no traffic, nobody on foot and no police in a race. In a city that your story has not opened yet the stars come back all the time; they are taken away again,
and after the race they stay. There is no race while you are in a mission.

## Fights

The last row of the race menu, *Fight each other*, is a small deathmatch for two to eight: the same invitation, countdown and table as a race. How to play: docs/MULTIPLAYER.md "Fights".

As a mod, the keys, the car and the laps are also in F5 > Mods > Multiplayer Race > Settings, and so are the rules of a fight.

## The files

| File in `scripts/` | What it does |
|---|---|
| `main.lua` | the keys, and what happens in each phase of a race |
| `race.lua` | who is in the race, and all messages between the games. No game commands. The rules are those of every game with multiplayer: [`src/core/net/rules`](../../../src/core/net/rules) |
| `watch.lua` | who is home watches the others: when, and whom |
| `track.lua` | what a track is, checkpoints along a road, places at the start. Only sums. From `src/core/net/rules` too |
| `cars.lua` | the cars to choose from |
| `tracks.lua` | the ready-made tracks: a few places each. Add your own here |
| `store.lua` | your tracks and best times, as text files in `save/` |
| `stage.lua` | the own car away and back, cars to the start, checkpoints, dots on the map, sounds |
| `screen.lua`, `menu.lua`, `editor.lua` | what is drawn, the menu, making a track |
| `fight.lua` | a fight: who is in it, who got whom, when it ends, all its messages. No game commands. From `src/core/net/rules` too |
| `fights.lua` | what happens in each phase of a fight, its menu and buttons; `main.lua` calls it |
| `arena.lua` | the ready places, the weapons, where to stand up again, and what the player had before |
| `fight_screen.lua` | what a fight draws |
| `lib/...` | not in this folder: what all multiplayer games share comes with the game ([`modes/lib`](../../../modes/lib)): the own car and place, weapons, boxes, buttons, menus. `stage.lua`, `arena.lua`, `screen.lua`, `menu.lua` add to it |
| `words.lua`, `words_de.lua` ... | the texts in German, Spanish, French, Brazilian Portuguese and Turkish |

## What it shows

- `mod.close` is only there in the built-in races: they end themselves when the connection has ended. A mod does not have it.
- `map.marker`, `map.route`, `map.addBlip` and `world.addCheckpoint` (API 0.7).
- Who decides what: the player who makes a race says who is in it and when it starts. Everybody measures their own time, so a slow line costs nobody a place.
- `game.language` (API 0.7): the texts follow the language of the game's menus. In the scripts they are English, `T"Join"`; `words_*.lua` have the translations. A
  text without one is shown in English, and so is everything in a game without that call. The settings page of the mod (`mod.ini`) is English only.
  Numbers travel between the games, never a text, so everybody reads their own language.
- `multiplayer.fight`, `multiplayer.fallen` and `multiplayer.revive` (API 0.7). Each game tells one thing only: "I am down, and this one did it". So nobody can give themselves a point, and
  all count the same. What a player had is kept in `arena.keep()` (weapons, money) and `stage.keep()` (place, car) and given back in `arena.give_back()`, whichever way the fight ends.
- A track is too long for one message. It is sent in pieces of four points with a checksum, and is only shown when all of it is right.
- Every number from another player is checked (`track.wrong`, the top of each handler in `race.lua`). A player with a changed mod can still lie about their own
  time, within limits; this is for friends.
- The car travels as a message of its own with one number, the model. An older copy does not know that message and goes on; a number that is not in `cars.lua` is not taken.

`python3 tools/race_mod_check.py` plays whole races in made-up games, without the game: the quick way to try a change. It also
says when a text has no translation.
