# What we need people for

One person makes this project, on a few computers. This list is for what one person cannot do: play on your device, play for a hundred
hours, speak your language, think up a race or a mode, or try a hard problem in a way we did not think of. Small repairs, tests and documentation are our own work
and are not here.

| | What | What it takes | AI agent? |
|---|---|---|---|
| | **[Play and tell](#play-and-tell)**: no code | | |
| 1 | [Does it run on your device?](#1-does-it-run-on-your-device) | an hour of play | no |
| 2 | [Play the missions above 30 fps](#2-play-the-missions-above-30-fps) | one mission or fifty | no |
| 3 | [Multiplayer over the real internet](#3-multiplayer-over-the-real-internet) | friends and an evening | no |
| 4 | [Where does your computer spend its time?](#4-where-does-your-computer-spend-its-time) | half an hour | helps |
| 5 | [Look at teleport places](#5-look-at-teleport-places) | ten places at a time | no |
| | **[Make something](#make-something)** | | |
| 6 | [A multiplayer mode of your own](#6-a-multiplayer-mode-of-your-own) | an idea, some Lua | yes |
| 7 | [Race tracks and fight places](#7-race-tracks-and-fight-places) | an evening of driving | no |
| 8 | [Put a mod into the catalogue](#8-put-a-mod-into-the-catalogue) | a mod you know | yes |
| 9 | [Your language](#9-your-language) | you speak it well | drafts only |
| | **[Solve something](#solve-something)**: for you and your agent | | |
| 10 | [Find the cause of an open bug](#10-find-the-cause-of-an-open-bug) | patience | yes |
| 11 | [Trees that flicker](#11-trees-that-flicker) | a PC where you see it | yes |
| 12 | [Vulkan on Intel graphics](#12-vulkan-on-intel-graphics) | an Intel laptop | yes |
| 13 | [Something new for mod scripts](#13-something-new-for-mod-scripts) | C++, some Lua | yes |
| 14 | [Saves from the PC version](#14-saves-from-the-pc-version) | a PC save, much reading | yes |

You need the game from your own disc for nearly all of it ([which disc](DISC.md)). With an agent, read
[Contributing with an AI coding agent](AI_CONTRIBUTING.md) first. Never send a disc image, files from the game, or pictures of it in a pull request.

## Play and tell

Nothing to install but the game. Write what you saw, also when all was well: "fine" from a device nobody had tried is news. Results go to
[Device reports](https://github.com/batinium/gta-sa-ps2-recompiled/discussions/categories/device-reports). A fault goes to the
[issues](https://github.com/batinium/gta-sa-ps2-recompiled/issues), one at a time; **Report a problem** in the launcher makes the zip we need.

### 1. Does it run on your device?

58 reports so far, nearly all from Windows PCs ([the table](COMPATIBILITY.md)). There is none yet from a **Steam Deck, an AYN Thor or an iPhone**, one from a Mac, and
few from Linux and older laptops.

- **How:** play an hour with the newest version, then rate it on [RecompLauncher](https://recomplauncher.com/game/gta-sa-ps2-recompiled) or post it: device, chip, system, version, Render scale, frame rate, what was wrong.

### 2. Play the missions above 30 fps

The PS2 ran this game at up to 30 fps, and some of its rules count frames. We found and fixed many of them, but there are about a hundred missions, and more schools, races and
side jobs. Chases, dances, time limits and flying are where it shows.

- **How:** play a mission at your screen's full rate, and again at 30 if something feels off (F2 > Display > Window > Game frame rate). Too fast, too slow, impossible, or fine? Your own story is the best test. F5 > Experimental > Missions starts a single
  one and puts your progress back afterwards.
- **Tell us:** one list: mission, frame rate, what happened. Include the ones that were fine. A mission that breaks gets an issue of its own.

### 3. Multiplayer over the real internet

We have tested with many games on a few computers. We have not had eight people in eight houses.

- **Try:** joining by code from different providers and from a mobile network, getting into each other's cars (also a full one), a race, a fight, an hour without a break, somebody whose connection drops.
- **Tell us:** how many people, which devices, who hosted, and what felt wrong and when. A report zip from both sides helps most. How it works: [Multiplayer](MULTIPLAYER.md).

### 4. Where does your computer spend its time?

We know a fast PC and a fast Mac well, and little about handhelds, older laptops and Linux. These numbers decide what we make faster next.

- **How:** default settings, frame cap and V-sync off, nothing else running, charger in. Stand still at noon in Los Santos, San Fierro and Las Venturas; `python3 tools/gamectl.py perf` prints the last second. Measure each place twice.
- **Tell us:** your device, version and Render scale, and `game_fps`, `game_ms`, `worker_ms`, `gs_ms` and `gl_ms` for each place.

### 5. Look at teleport places

67 places in the F5 menu's Teleport page are marked "approx.": nobody has stood there yet.

- **How:** go to ten or more. Is it the place its name says, and do you stand or park safely?
- **Tell us:** a line for each. Or correct `src/game/sa_trainer_places.cpp` yourself: the position, and `false` as the last value of the row for "somebody looked".

## Make something

Good ones come with the game, for everybody, with your name.

### 6. A multiplayer mode of your own

Tag, a treasure hunt, hide and seek, a taxi war. A mode is one small folder with a Lua script. The library does invitations, teams, scores, places and players who leave, so you write
only the rules. You do not need to build the game.

- **Start in:** [Make a multiplayer mode](MULTIPLAYER_MODES.md). The template is a whole game in about 60 lines.
- **Done when:** you played it with at least one other person and it was fun. `python3 tools/mode_check.py` checks the rest.

### 7. Race tracks and fight places

There are ten tracks and three fight places. A good track is something you find by driving: a jump, a shortcut, a view.

- **How:** in a race menu, *Make a track*: drive, set checkpoints, save ([how](MULTIPLAYER.md)). Race it a few times, best with a friend.
- **Send:** a post under [Ideas](https://github.com/batinium/gta-sa-ps2-recompiled/discussions/categories/ideas) with the name, the car, and the file from the folder `races` of your data folder. Or add a row at the end of `tracks.lua` (fight places: `arena.lua`) in
  `examples/mods/multiplayer-race/scripts/` and run `python3 tools/race_mod_check.py`.
- **Wanted most:** boats, planes, bicycles and trucks, and the country between the cities.

### 8. Put a mod into the catalogue

The launcher offers mods we have tried, with how much of each one works. It has very few, and there are thousands of San Andreas mods.

- **Start in:** [Mod catalogue](MOD_CATALOGUE.md). One small JSON file for each mod; the mod itself stays on its author's page.
- **Done when:** you installed it and played with it, and the entry says honestly what works and what does not. An entry that says "half of it" is useful. If a mod shows a fault of ours, open an issue
  with the mod's name and link.

### 9. Your language

- **Read it through:** Italian, Polish, Russian and Indonesian in the launcher are marked "Beta": no native speaker has read them yet. Files: `launcher/lang/`.
- **Translate the game's own menus** (F2 and F5) into one of those four: about 2,200 short texts, template `src/ui/lang/en.lang`. Parts are welcome.
- **How:** `launcher/lang/README.md` has the rules and shows how to see your file without a build. An agent may draft, but you read every line. `python3 tools/i18n.py check-all` must pass.

## Solve something

Hard problems, good for a person with an AI agent and some stubbornness. Nobody knows the answer yet. Say in the issue, or under
[Ideas](https://github.com/batinium/gta-sa-ps2-recompiled/discussions/categories/ideas), that you start and how. "This is not the cause, and here is the proof" is a good result too.

### 10. Find the cause of an open bug

Many [bug reports](https://github.com/batinium/gta-sa-ps2-recompiled/issues) wait because we cannot make the bug happen here. Exact steps or a save with which it happens every time are often worth more than the repair.

- **Start with:** a bug you can see on your own computer. Change one thing at a time: settings, version, frame rate, mods off. [Debugging](DEBUGGING.md) lists the tools.
- **Done when:** somebody else can follow your steps and see it, or your pull request shows it before and gone after.

### 11. Trees that flicker

On some Windows PCs trees come and go once or more as you drive towards them ([issue 58](https://github.com/batinium/gta-sa-ps2-recompiled/issues/58)). It does not happen on a real PS2. One cause is found and repaired in 0.1.3: at speed the camera's angle widens, and a tree's fade jumped from nothing to full in one frame. We have never seen the blinking itself on our computers, so we cannot say that it is gone.

- **Find out first:** does it still happen in 0.1.3? If so, does it depend on the frame rate, the draw distance, Direct3D 11 or Vulkan? Is it the far model and the near one changing places, or the fade between them?
- **Done when:** the cause is shown with a place, the settings and a test, and then repaired for every tree, not one.

### 12. Vulkan on Intel graphics

On a laptop with Intel Graphics (Core Ultra 9 275HX), at 2560x1600 and Render scale 2x, Vulkan gave 30 fps where Direct3D 11 gave 80. On Windows the cause was push descriptors with Intel's driver, fixed (see [Performance](PERFORMANCE.md), "Vulkan on Intel graphics"). Open: Linux, where there is only Vulkan and Intel's chips use Mesa's driver, and a game in a visible window on Windows.

- **Start in:** `src/rhi/vulkan/` and `src/rhi/d3d11/`, and the Intel notes in [Debugging](DEBUGGING.md). `PS2X_RHI_GPU_TIMING=1` gives the time of each step on the graphics chip.
- **Done when:** you can name the step that takes the extra time, with numbers from both. Then a repair: before and after on Intel, the same picture (`tools/backend_parity.py`), nothing slower on another chip.

### 13. Something new for mod scripts

Lua mods cannot show a picture, play a sound, shake the camera or ask what is in the line of sight. [The list](AGENT_MODDING.md#host-calls-pc-mods-need-that-are-missing) has twelve such gaps, the most wanted first.

- **Start with:** one gap, and a mod you want to make that needs it. Tell us first what the call should look like: once mods use it, it stays.
- **Done when:** the call works on a computer and a phone, wrong input gives an error and no crash, it is in [MODS.md](MODS.md), and your mod shows it.

### 14. Saves from the PC version

A PC save cannot be loaded: the story's state is laid out differently, and converting only money and clothes would leave a story that no longer fits together.

- **Start in:** [Saves, "PC saves"](SAVES.md#pc-saves); `python3 tools/save_probe.py` shows the blocks of a save and compares two.
- **Done when:** for one early save, every block is either converted or shown to be safe without it, and the story goes on in the game through several missions. A clear list of what maps and what does not is a good first step.

## Larger things

Chat, police together and more are in [Multiplayer, open tasks](MULTIPLAYER.md#open-tasks). Ask before you start one.
