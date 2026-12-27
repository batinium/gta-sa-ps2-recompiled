# Reporting a problem

Something broke? The game keeps what a report needs on its own: a log of every run, a folder for each crash or freeze,
and a table of how each optional plugin (PC models, texture and sound mods, CLEO, Lua, new ids, ...) is doing. One
command zips the newest of them for you. Nothing is ever uploaded: you attach the zip yourself.

## What to attach

From the launcher: **Logs > Make a report** (or "Make a report" when the launcher asks after a game that stopped
unexpectedly). It runs `tools/report.py`, which makes one zip with everything below and more: the game's newest three
run logs (their header has the settings that differ from the defaults, the environment, the plugins and the mods), the
newest crash / freeze report or bug capture with its frames, `sa.ini` and `launcher.ini`, the game's output as the
launcher started it (`run/launcher_game.log`: its first 60 and last 200 lines, a run of the same kind of line - the
`[sceDmaSend]` debug lines - counted instead of kept), the build's logs, the launcher's newest five task logs
(`logs/launcher/`: everything a build, the Android setup, a pack or an install printed, how it ended; device serials and ids
and anything that looks like a token or a password are replaced), the newest performance CSV, the checks
(`doctor.py`) and the computer's names. Every text is scrubbed the same way (below); at most 100 MB. The memory card goes
in only when you switch on "Include my saves". When it is made the launcher shows where it is, what is in it and what is
not, with Show in Finder / Explorer, Copy path, Copy summary (one line: version, system, CPU, GPU, how the last run ended -
no names, no paths), Export to Desktop and Export to... `MANIFEST.txt` in the zip says the same.

```
python3 tools/report.py [OUT.zip] [--with-saves]      the launcher's report
python3 tools/bugreport.py                            the game's side only
```

The launcher asks "The game stopped unexpectedly - make a report?" when a game it started wrote a crash or freeze
report, ended with an error code, or left its run marked as running (`logs/.running`: killed, hung, or closed from a black
screen) - not when you quit it, nor when its shutdown only outlasted the 3-second guard after a quit.

`tools/bugreport.py`

makes `reports/bugreport-<time>.zip` next to `sa.ini` (the build folder) from the newest crash / freeze report or bug
capture (Ctrl+Shift+F9 on a new install), the run log it belongs to and the one before it, `sa.ini`, the newest camera trace (if you made one, see
"Camera trace" below), and a list of your mods' files. Attach that zip
and say what you did just before. Options: `--report crash-20261122-101500` (another folder), `--dir FOLDER` (where
`sa.ini` is, when it is not the build folder), `--dry-run` (list what would go in), `--max-mb` (default 100).

The zip is scrubbed: your home folder becomes `~`, your user name `<user>`, the disc image's path `<disc image>`, and
`sa.ini` loses its `iso=` line. It never holds the disc image, the executable, the memory card (saves), the cache, or the
contents of mod files (only their names, sizes and SHA-256). Above the size limit the frames go first, then the start of
the log. `MANIFEST.txt` in the zip lists what went in and what was left out.
On a phone the launcher's report also has `logs/phone-build/` (the log and the state of a game pack made on it, while they are there),
`device/pack.json` (which pack is installed) and `touch_controls.json`. A bug capture's `state.txt` has a line each for the achievements
(whether someone is signed in, never who), the second screen and the touch controls.

Saw something wrong without a crash (a flicker, a missing model)? Press **Ctrl+Shift+F9** first (F9 in the old Plain F-keys mode, or F5 > Tools > Capture now; `docs/CONTROLS.md` "Bug capture"),
then run the command: it takes the capture when it is the newest folder.
The bug capture's `state.txt` also carries a **present timeline** block (the last 600 presents and the last 120 rows: when the display
really showed each frame, in refreshes, whether a game frame repeated, GPU time); it is what shows judder that the captured
frames themselves do not (`PS2X_PRESENT_LOG=0` turns it off; the `presents` control command prints it live).

On a phone or tablet, where there is no keyboard and no Python, use the **Debug button** instead (`docs/DEBUGGING.md`): the same capture plus
the log and the device report, scrubbed and zipped by the game, shared with the system's share sheet.

## When setup stops before there is a launcher

`start-windows.bat` and `./start.sh` (and `Start setup.command`, which runs it) build the launcher first. When that stops,
they print the first error of the build log (not only its last lines), say where the full log is, and write
`setup-report.txt` next to them: the step, exit code, the computer's names, the checks (`doctor.py`), and the first
error and last 60 lines of the log. Your user name and home folder are taken out (the same scrubbing as the zips above).
Attach that file yourself when you open an issue on [San Andreas before the rename](https://github.com/batinium/gta-sa-ps2-recompiled/issues/new/choose) or [DiscTailor after the rename](https://github.com/batinium/DiscTailor/issues/new/choose). Nothing is sent automatically.
`python3 tools/setup_report.py --step "what you were doing"` makes it by hand. Before the first build the scripts say that
setup uses the tools in the release ZIP or downloads them for a source checkout. Building the launcher can take several minutes.

## The Report a problem page (every platform)

The launcher's **Report a problem** page (a tab on a phone, Logs > Report a problem... on a computer, the failure screen's
"Report this problem") lets you choose what goes into the zip: game logs, task logs, the crash report, device info, settings,
the mods' names, up to six screenshots, one recording (large ones are better shared by themselves), your saves
(off) and your own words ("What happened?", saved as `notes.txt`). **Make the report** makes it on this device: a computer
runs `tools/report.py` with `--no-logs --no-task-logs --no-crash --no-device --no-settings --no-mods --screenshot FILE
--recording FILE --notes FILE` (all optional; no flag is the report as before), a phone makes it in C++ with the same
scrubbing. Then **Share** (a phone's share sheet) or **Show in folder** / **Copy the path**, **Open the issue page** (the
project's GitHub issues) and **Copy a short summary** to paste into a chat. Nothing is uploaded by the game or the launcher.

## Where things are

Next to `sa.ini` (on Android: the app's files folder):

| Folder | What | Kept |
|---|---|---|
| `logs/game-<YYYYmmdd-HHMMSS>.log` | the run log: everything the game printed, with seconds since the start | newest 5, 8 MB each, 64 MB in all |
| `crashes/crash-<YYYYmmdd-HHMMSS>/` | a crash, freeze or guest-fault report | newest 5 |
| `captures/<YYYYmmdd-HHMMSS>/` | bug captures (Ctrl+Shift+F9) | newest 10; crashes + captures at most 100 MB, the oldest go first |

Old folders are removed when the game starts (the log says which). `SA_REPORTS_DIR` puts `logs/` and `crashes/`
elsewhere, `SA_BUGSHOT_DIR` the captures.

### The run log

The head of each log says which build (version, commit), the OS, CPU and GPU, every `SA_*` / `PS2X_*` environment
variable, the settings that are not at their default, the plugins with their state, and the mods (on / off, files in
use). Then every line, each starting with the seconds since the start and keeping its tag (`[moddraw]`, `[cleo]`,
`[sa-limits]` ...).

To stay small and never slow the game down:

- the game hands each line to a fixed buffer in memory (well under a microsecond a line) and one thread of its own
  writes them; if that thread falls behind, the oldest unwritten lines are dropped and the log says how many;
- a line repeated with only its numbers changed is written once, then `[log] the line above came N more times ...`;
- a tag printing more than 300 lines in one second has the rest of that second counted, not written
  (`SA_RUNLOG_RATE=<n>` another limit, `0` none);
- at 8 MB a log keeps its first 7 MB and a rolling last 1 MB, with a line saying how many lines were left out between.

`SA_RUNLOG=0` turns the run log off (the terminal or the launcher's log still get everything).

### Crash and freeze reports

GTA Stories writes a smaller one (`src/debug/crash_folder.h`): `crash.txt` with the reason, the log's end and the host stack, or
`freeze.txt` with the guest's threads after 20 s without a game frame. The rest of this page is San Andreas'.

A folder in `crashes/` is written when:

- the game crashes (SIGSEGV, SIGBUS, SIGILL, SIGFPE, abort, an uncaught C++ exception): `crash.txt` has the signal,
  the host stack, the guest's last PC / RA, the last guest fault the runtime reported and the plugin table. The folder
  name ends in `_signal` (Windows: `_exception`, with `crash.txt` (the exception, the host stack, the guest's last PC / RA and the log's
  head) and `log.txt`, the last 500 lines);
- the runtime reports a guest fault: a branch to an address with no code (`[guest-branch:missing-target]`: registers,
  the last calls and the stack slots are in that line), or the game's main thread ending (`[ee] thread 1 -> dormant`);
- the game thread makes no new game frame for 8 seconds outside a loading screen, with the app in front of you (not in the background, not
  minimised; `SA_FREEZE_AWAY=1` counts that time too) (Support > Reports and debug > Freeze report after:
  off / 8 / 15 / 30 s, `SA_FREEZE_S`). Progress is the game's own frame counter and its once-a-frame update, not the
  pictures in the window: the window keeps repeating the last picture when the game thread is stuck, so a picture that
  does not change while the music plays on is also caught. The log gets a `[diag] game thread stopped: ...` line (with
  the guest PC where the thread is), and the screen says "The game stopped: report saved to ... open F5 > Tools" (or the page's key) until the
  game goes on. The game is left running; if it comes back, the log says so and the message goes away.
  `SA_FREEZE_PRESENTED=1` counts shown pictures as progress again (the old behaviour, which missed such stops).

Each folder also has `log.txt` (the last 500 lines), `state.txt` (as a bug capture's: position, clock, pools and heap,
timing, CLEO / Lua / mods, settings, environment, the plugin table) and, when the window was still drawing, the last
frames the bug capture kept (`frame_*.png`, `frames.txt`). Freeze and guest-fault reports also list the EE threads
(status, PC, RA, stack).

The next start says `the last run ended abnormally: <folder>` in the log and as a popup, and offers safe mode (below).
A run that was killed or lost power is reported the same way, without a folder.

For three days after a crash or freeze every start also repeats its main lines in the log (`[diag] earlier crash, not this run: ...`, then
`[diag] earlier: ...`), so a report made after starting the game again still says what happened. `SA_LAST_CRASH=0` turns that off.

## The plugin health table

**F5 > Tools** (*Report a problem*; a key of your own: Settings > Controls > Menu and tool keys > Report a problem page; an sa.ini from before
`defaults.version` 5 keeps F10) shows it in game, under the report steps (Capture now, What happened, Make the report, Send it: docs/CONTROLS.md); `tools/gamectl.py report` in a test run;
it is also in every log head, `state.txt` and `crash.txt`.

| Column | Meaning |
|---|---|
| state | `on`; `off` (switched off before the start: its `SA_*` switch, safe mode, no mods folder); `auto-off` (switched off during this run after too many errors) |
| errors | things that failed and should not have: a PC model that would not load, a texture that would not decode, a CLEO script that jumped out of itself or broke its stack, a pool that was full, a hook that could not be placed |
| refused | things declined on purpose: a CLEO command this build does not run, a sound file it cannot decode, no room for one more new vehicle id |
| notes | worth knowing, not wrong: low game memory, a plugin not installed |
| last message | the newest of these, with its kind |

A plugin that reaches the error limit (Support > Reports and debug > Switch a plugin off after: 10 / 25 (default) / 100 errors /
never, `SA_HEALTH_LIMIT`) is switched off for the rest of the session with a popup, instead of taking the game down.
The PC model drawer, texture mods, sound mods, CLEO and vehicle features can switch themselves off that way; the others
only count. The page also has **Next start in safe mode** and **Save a report now** (a folder in `crashes/`
from the running game).

## Which switch to try

When a report points at one plugin, start once without it. Each has its own environment variable (set it before
starting the game):

| Plugin | What it does | Off |
|---|---|---|
| moddraw | PC `.dff` / `.txd` models drawn by the host | `SA_MODDRAW=0` |
| texmod | loose `.png` / `.dds` / `.tga` textures | `SA_TEXMOD=0` |
| sfxmod | sound mods (`.wav` / `.ogg` / `.mp3`) | `SA_SFXMOD=0` |
| cleo | CLEO `.cs` / `.csa` scripts | `SA_CLEO=0` |
| lua | Lua mod scripts | `SA_LUA=0` |
| newids | new model ids and archive entries for mods | `SA_NEWIDS=0` |
| vehfeat | PC car lamps, turn signals, steering wheel | `SA_VEHFEAT=0` |
| lodlights | distant lights, corona range | `SA_LODLIGHTS=0` |
| population | traffic / ped density, spawn distance | `SA_POPULATION=0` |
| drawdist | detail and view distance, streaming guard | `SA_DRAWDIST=0` |
| limits | 256 MB of game memory, high pools | `SA_LIMITS=0` (PS2 pools; a save with more people or cars than they hold does not load), `SA_RAM_MB=32` (PS2 heap) |
| all mods | the mods folder | `SA_MODS=0`, or switch single mods off in the Mod Manager (F5 > Mods) |

A picture that flickers for single frames (a bug capture shows one frame that differs from both neighbours) can be a
render target the renderer threw away because a texture upload landed in its video memory. `PS2X_HW_LOG_DROPS=1` lists
each such upload in the run log (`upload ... drops rt fbp=...`). Example: the shiny floors of interiors (CJ's house,
the mansion halls) are laid over a reflection drawn into a 512x256 buffer; an 8x3 upload just below it used to drop that
buffer every ~10 frames, and the floor lost its reflection for one frame. Only the blocks an upload really writes count
now (`SA_RT_DROP_EXACT=0`: the old page-range test).
## Camera trace

For a camera that shakes or jumps now and then: start the game with `SA_CAMTRACE=1` and play until it happens. Each game
frame then adds a line to `captures/camtrace-<YYYYmmdd-HHMMSS>.csv` (`SA_CAMTRACE_FILE`: another file): the frame time
(step), the camera's position and direction as drawn, the active camera mode, whether the mouse turned the camera, the
camera's own angles and points, the player's position and speed, and the render list's size. About 1.2 MB a minute at
60 fps; nothing is written (or hooked) without the variable. Take a bug capture (Ctrl+Shift+F9) right after the shake: `tools/bugreport.py` puts the
newest trace into the zip.

```
python3 tools/camtrace_check.py captures/camtrace-20261122-153000.csv
```

lists the stretches where the camera's height above the player or its pitch went up and down from one frame to the next
(`--min`, `--runs` set how small and how long), with the camera mode, the mouse state and the step in them.
`SA_CAMTRACE=hook` installs it idle for test runs: `camtrace start <file>` / `camtrace stop` / `camtrace` (state) on the
control channel.

## Safe mode

Starts without the optional plugins: mods, CLEO, Lua, sound and texture mods, the PC model drawer, new ids, distant
lights, population changes and vehicle features, all through their own switches above. Draw distance and limits stay
(saves depend on the pool sizes). The Mod Manager (F5 > Mods) still opens, so a bad mod can be switched off from inside.

- hold **Shift** while the game starts (macOS, Windows; not in hidden test runs), or
- `SA_SAFE=1` (`SA_SAFE=0`: never, even when asked for below), or
- Report page (F5 > Tools > Report a problem) > Next start in safe mode (`report safenext 1`): for one start only.

The log, the report page and a popup say that safe mode is on and why.

## For test runs

Control commands (`tools/gamectl.py`, hidden runs): `report` (the table and the run state), `report log N`, `report page
0|1`, `report safenext 0|1`, `report limit N`, `report bundle` (a report folder now), `report error|refusal|note NAME
MSG` (a counter by hand: the auto-off test); `runlog` (file, bytes, lines written / collapsed / suppressed / dropped,
mean and longest nanoseconds a line took), `runlog bench N`, `runlog fill MB` (distinct lines, for the size cap);
`crashtest [game|main|abort|guestline]` (a real crash on that thread, or a test guest-fault line); `appaway on|off` (as if the app went to the
background and came back); `freezetest [s]` (the
game thread sleeps while the window goes on: the freeze report, the `game thread stopped` line and the message);
`physguard nan` (the player's car gets a speed that is not a number: with `SA_PHYS_GUARD=0` the game thread hangs in the
collision code, the case the freeze report must catch; with the guard on the car is put back and the game goes on).
`SA_CRASH_STATE=0`: the crash handler does not wait for `state.txt` and frames.
`tests/tools/test_bugreport.py` tests the scrubber and the zip's contents and limits.

### The boot movies

A black window after Play with "Skip splash videos" off: run `python tools/movie_check.py` (`--skip` presses Start in
the intro). It plays both movies in a hidden run with the sound to SDL's dummy driver, checks that the logos and the
intro show a picture, that each movie starts and ends once (`[MPEG] movie start` / `[MPEG] movie end` in the log) and
that the game draws afterwards. Switches: `PS2X_MPEG_SHOW=0` (no movie picture in the window), `PS2X_MPEG_AUDIO=0` (no
movie sound), `SA_MOVIE_WATCHDOG=<s>` (a movie that serves no new picture for that long is ended, default 10, 0 = off;
it logs `[sa] movie: no new picture`; one still on 2 s later is left by force, `[sa] movie: ... left it`,
`SA_MOVIE_FORCE_END=0` = never), `SA_MOVIE_STALL_TEST=<n>` (test: the decoder serves nothing after n pictures;
`python3 tools/movie_check.py --stall 0` checks that the game still leaves both movies), `SA_MOVIE_TRACE=1` (a line a
second: pictures, sound frames, VBlank),
`PS2X_DMA_LOG=1` (the first `[sceDmaSend]` lines, off by default).
