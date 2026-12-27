# Make a multiplayer mode

Race and Fight are not enough? Make your own game for two to eight players: tag, king of the hill, a treasure hunt, whatever you like. A mode is one small
folder with a script in it. Good ones come with the next version of the game, for everybody, on every system, with your name on them.

You do not need to know this project, and you do not need to build the game. You need the game itself, a text editor, and some patience.

## Start in five minutes

1. Copy the folder [`modes/template`](../modes/template) into your mods folder ([where that is](MODS_QUICKSTART.md)). Give it a new name with small letters and
   `-`, such as `treasure-hunt`.
2. Open `mod.ini` and write your name and the name of your game.
3. Start the game, then a multiplayer game (*F2 > Multiplayer > Host*). Your mode is in the list *Race, fight and more*.
4. Open `scripts/main.lua` and change something. When you save the file, the game loads it again at once. You see the new version without a restart.

The template is a whole game, king of the hill, in about 60 lines with a comment at every step. [`modes/capture-the-flag`](../modes/capture-the-flag) is a
larger one to look at.

## What is in the folder

| File | What |
|---|---|
| `mod.ini` | name, author, version, licence, how many players (`players=2-8`), one sentence about it |
| `scripts/main.lua` | the rules |
| `scripts/words_de.lua`, `_es`, `_fr`, `_pt_BR`, `_tr` | the translations. You can leave them out; say so, and somebody else will write them |
| `README.md` | how to play, in a few lines |
| `tests.lua` | optional: your own checks of the rules |

## What you get for nothing

You write only the rules. The library [`modes/lib`](../modes/lib) does the rest, the same for every mode:

- the menu, the invitation ("Ana invites you to ..."), who joins, the countdown
- teams of the same size, with their colour on names and dots
- weapons, falling and standing up again with two seconds of protection, no police, no traffic
- points, time limit, the list at the edge, the results
- somebody leaves, loses the connection or comes later, also the one who started it
- afterwards everybody has their place, car, weapons, money and health back
- keyboard, controller and touch screen

## How it works

Each player's game runs the same script. **One of them is the referee**: the game of the player who started the mode, and if they leave, another one. Only the
referee decides: who has the flag, who gets a point. It writes that into the *state*, and the library tells everybody else. So nobody can disagree.

```lua
local mode = require("lib/mode")
local K = mode.K

local game = mode.new{
  name = K"Touch the tree", about = K"First at the tree gets a point",
  points = { 5, 10 },                                    -- choices in the menu
  state = { x = { 0.0, -3500.0, 3500.0 }, y = { 0.0, -3500.0, 3500.0 }, z = { 0.0, -500.0, 1500.0 } },
}
function game.prepare() local x, y, z = mode.centre() mode.set{ x = x + 40, y = y, z = z } end
function game.referee()                                  -- ten times a second, in one game only
  local s = mode.state
  for _, n in ipairs(mode.people()) do
    if mode.near(n, s.x, s.y, s.z, 3) then
      mode.add_points(n)
      mode.set{ x = s.x + math.random(-40, 40), y = s.y + math.random(-40, 40) }
      return
    end
  end
end
function game.draw() local s = mode.state hud.mark(s.x, s.y, s.z + 2, mode.T"The tree", mode.GOLD) end
mode.run()
```

### What you say: `mode.new{ ... }`

| Field | What |
|---|---|
| `name`, `about` | the name and one sentence for the invitation |
| `teams` | 2 to 4; without it everybody plays alone |
| `points`, `minutes` | lists of choices: `{ 3, 5, 10 }`. The first is what is chosen at the beginning |
| `arms` | `true`: the weapons can be chosen in the menu. `mode.PISTOLS`, `MIXED`, `HEAVY` or `FISTS`: always these. Without it nobody can hurt anybody |
| `places` | ready places: `{ { name = "Ganton", x, y, z }, ... }`. "Here" is always the first choice |
| `options` | your own choices: `{ { key = "size", text = K"Size", choices = { { K"Small", 5 }, { K"Large", 15 } } } }`, read with `mode.choice("size")` |
| `state` | what everybody has to know: `name = { at the start, lowest, highest }`. Whole numbers, or with `.0` for others |
| `messages` | what a player can tell the referee: `drop = {}`, `guess = { { 1, 10 } }` (one number from 1 to 10) |

### What you write: functions, all of them optional

| Function | When | Runs in |
|---|---|---|
| `prepare()` | once before the start: choose places, set the state | the referee's game |
| `referee(now)` | ten times a second | the referee's game |
| `heard.drop(from, ...)` | a player has sent this message | the referee's game |
| `stand(team, first, number, of)` | where a player stands: at the start (`first`) and after falling. Give back `{ x =, y =, z = }` or nothing | that player's game |
| `changed(name, new, old)` | something in the state has changed | every game |
| `down(player, by)` | somebody has fallen; `by`: who did it, 0: nobody | every game |
| `left(player)` | somebody has left | every game |
| `lines()` | one or two sentences for the top of the screen: `{ "..." }` | every game |
| `draw(now)` | for every picture: signs, dots, drawing. No game commands in here | every game |
| `actions()`, `press(what)` | buttons in the game: give back `{ no = T"Drop" }` or `yes =`, then `press("no")` is called | every game |

### What you can ask and do

`mode.me()`, `mode.people([team])`, `mode.team([n])`, `mode.name(n)`, `mode.team_name(t)`, `mode.team_colour(t)`, `mode.points(who)`, `mode.is_referee()`,
`mode.centre()`, `mode.where(n)`, `mode.near(n, x, y, z, metres)`, `mode.streets(x, y, z, metres, apart)`, `mode.since(name)` (ms since that part of the state changed),
`mode.dot(name, x, y, z, colour)` (on the map), `mode.sound(good)`, `mode.tell(message, ...)`. Only the referee: `mode.set{ ... }`, `mode.add_points(who, n)`, `mode.finish([winner])`.

`hud.mark(x, y, z, text, colour, { flag = true })` shows a sign or a flag at a place. Everything else of the [Lua API](MODS.md#scripts) is there too.

Texts: write `T"..."` or `K"..."` in English. `K` is for texts that are kept, `T` for texts that are shown now.

## Try it alone

- **The check.** It plays your mode with up to eight made-up players: start, falling, leaving, coming late, the referee going away, senseless messages, the end. It
  needs this repository, Python and a C++ compiler, not the game, and takes about half a minute. It says in a sentence what is wrong.

  ```sh
  python3 tools/mode_check.py path/to/treasure-hunt
  ```

  No compiler? Send your mode anyway; the check runs here.
- **Two games on one computer.** Each needs a data folder of its own, with your mode in its `mods` folder. You switch between the two windows:

  ```sh
  SA_HOME=/tmp/player1 SA_NET_HOST=127.0.0.1:7777 build/sa /path/to/your/sa.iso
  SA_HOME=/tmp/player2 SA_NET_JOIN=127.0.0.1:7777 build/sa /path/to/your/sa.iso
  ```

- **With friends.** Everybody needs the same version of your folder. If not, the game says so in a sentence.

Something is wrong? The game shows the first line of an error; all of it is in the log file of the run.

## Send it

**With git:** put the folder into `modes/`, run the check, open a pull request. Add `?template=multiplayer_mode.md` to the address of the new pull request: it
asks the right questions.

**Without git:** open "Suggest or submit a multiplayer mode" on [San Andreas before the rename](https://github.com/batinium/gta-sa-ps2-recompiled/issues/new?template=multiplayer_mode.yml) or [DiscTailor after the rename](https://github.com/batinium/DiscTailor/issues/new?template=multiplayer_mode.yml) and
drop a zip of your folder into it. Only an idea and no script? The same form.

Then the owner reads every line of the script, tries it, and tells you what is missing. Small things they may change themselves. When it is accepted, it comes with the next
version, and your name stays in `mod.ini` and on the Multiplayer page.

## What is accepted

- A game that two people understand in one sentence, and that is fun with two and still works with the most players you allow.
- Your own work, or work with a licence that allows this. The project is GPL-3.0; your mode needs a licence that fits: GPL-3.0-or-later, MIT, BSD, ISC, zlib, CC0. Without git
  you say so in the form.

Not accepted:

- **Game data**: models, textures, sounds, texts or maps from the disc or from another game. A folder has only scripts and texts.
- **Somebody else's script or map** without their permission, also from other multiplayer mods of San Andreas.
- **Anything that cheats**: money, health or weapons for one player, or something another player cannot stop.
- **Files or the network**: a script can only read its own folder and write to its own `save` folder. Do not try to get around it.
- **Hidden code**: no packed or unreadable scripts, no `load()`.
- Insults, real people, politics.

Used an AI? That is fine. Read every line and play it yourself before you send it.

## Good to know

- Other players' messages can be wrong, or sent by somebody who cheats. State and messages are checked for you: right type, in the range you gave, from the right player. Choose
  narrow ranges.
- There is no traffic while a mode runs. Players can bring no cars; each game spawns its own, and the others only see what a player sits in.
- Make it short. 5 to 10 minutes, a new round with one button.
- Ready places: stand there and write `log(player.position())` into the script: the numbers are in the log file of the run.
- The API does not yet have: things that all players can pick up or move, people played by the computer that everybody sees, a car for each player as in the races (its code is in
  the race mod, not yet in the library), text from player to player.
