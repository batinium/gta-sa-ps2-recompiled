# Achievements (RetroAchievements): the core, the network, the sign-in and the pop-ups

Status: the core, the frame rule, the cheat sources, the pop-up cards, the network, the sign-in, the token store and the session (one module for the launcher and the game), the launcher's Achievements page ("The launcher's page" below) and the in-game list with its own sign-in ("The page and the in-game sign-in" below). Off by default, and not in the README yet.

## How it works

- `src/core/achievements/client.{h,cpp}` is pure C++ (no game headers): it owns the `rc_client` of [rcheevos](https://github.com/RetroAchievements/rcheevos) v12.5.0, the memory map, the session lock and the event interface. `tests/achievements/check.cpp` tests it with made-up memory and made-up achievements (`python3 tools/achievements_check.py`, no account, no network, no game data).
- `src/game/sa_achievements.{h,cpp}` is the game side: the per-VBlank evaluation, the memory provider (guest RAM, scratchpad), the game's cheat hooks, the events as pop-up cards (`src/core/achievements/card.*`, its plain half `src/ui/achievement_card_core.*`) and the `ach` control command.
- **Casual only.** `rc_client_set_hardcore_enabled(0)` is the first call on the new client and nothing can turn hardcore on; the frame call turns it off again if it ever were on.
- **Off costs nothing.** `SA_ACHIEVEMENTS` is unset (default): no `rc_client` is created, nothing reads guest memory, no VBlank hook is set (nothing runs per frame at all), the host's main loop does one atomic load per host frame. The session lock still works while off: every cheat source records itself from process start (a cheat typed before a later switch-on, or before a set is loaded, still locks that session).
- **One evaluation per emulated video frame, in every game state** (see "Frames" below). Not per game frame, not per host frame.
- **Events** leave through `ach::Listener` (unlock, progress, challenge shown / hidden, set loaded, server error, disconnected, reconnected). The core queues them and `pump()` delivers them on the game thread (or on the host's main thread while the game is halted); the game side logs them (`[sa-ach]`) and turns them into pop-up cards ("Pop-ups" below).
- **The server** is `ach::Server::call(request, done)`. For a user it is `ach::HttpServer` ("The network" below). With `SA_ACHIEVEMENTS_DEBUG_SET=<file>` a local debug server answers canned JSON (login, game id, the set from the file, session, ping, award): it never opens a socket.
- **User-Agent**: `GTASARecompiled/<VERSION> (<system and version>)` (`ach::buildUserAgent`, system from `sa_debug::device::osNameVersion()`), followed by rcheevos' own clause.

## Which games

The client, the network, the sign-in, the pop-ups, the list (F5 and F2) and the launcher's page are shared (`src/core/achievements/`). A
game hands in a descriptor (`core::achievements::Game`, `src/core/achievements/game.h`): its name for the server, the disc's boot name,
the hash its set belongs to, its table of what counts as cheating, when its memory is ready, and the ranges its build moved. The launcher
reads the hash from the game's descriptor too (`achievementsHash`) and shows the page when there is one. A launcher with several titles takes
`Title::achievementsHash` and `achievementsProduct` of the open tab first (`launcher/core/game.h`).

| Game | Descriptor | Hash (md5 of the boot name and the executable) | What turns achievements off for the session |
|---|---|---|---|
| San Andreas, USA v1.03 | `src/game/sa_achievements.cpp` | `src/game/sa_achievements_rules.h` | "The session lock" below |
| Bully, USA (SLUS-21269) | `achievements.cpp` | `achievements_id.h` | the trainer's memory writes, script calls that change something (mission start and skip included; the ones that only ask, `Get...`, `Is...`, do not), a mod that changes missions, scripts or data, multiplayer. Pictures from a mod, the frame rate and all display settings do not |
| Liberty City Stories, USA (SLUS-21423) | `stories_achievements.cpp` | `achievements_id.h` | `stories_achievements_rules.h`: "GTA Stories" below |
| Vice City Stories, USA (SLUS-21590) | the same file | the same file | the same table |

Each game keeps its own sign-in in its own data folder: signing in for San Andreas does not sign in Bully. Bully's memory is the
console's, nothing is moved. Its hash was computed from the disc by the site's rule; whether the site has a set for it can only be seen
with an account.

### GTA Stories

Two cities are two games there: each has its own hash, its own name in the User-Agent (`GTALCSRecompiled`, `GTAVCSRecompiled`: the name is also
the key's place in a keyring) and its own sign-in in its own data folder (`GTAStoriesRecomp/LCS`, `/VCS`). The build has the console's 32 MB and
moves no table, so the module reads what a set expects; nothing is evaluated until the city's frame counter runs. Both hashes were computed from
the executables by the site's rule. **Nobody has signed in or played with it yet**, and whether the site's sets answer to these hashes is not
known (2026-12-23).

What locks the session (the ids of the table):

- `trainer-action`: a trainer job once its script is started in the game (`runActions` in both trainers), the jump to the free camera and the
  missions included. A job that is refused, notes a position or changes only what is shown does not count, nor does "Put me back after loading".
- `trainer-switch`: god mode, unlimited ammo, no reload and the like when they go on, and fast forward. The free camera, the hidden HUD and
  "Get in spawned vehicles" do not count.
- `button-cheat`: the games' own codes. Both cities compare the last buttons with each code in one function (VCS `0x283B20`, LCS `0x16EEF0`,
  game-internals.md "Button cheats"); a hook makes the same comparison first. Were the function not
  there to hook, the session would be locked from the start.
- `mod-gameplay-data`: a mod that wrote a handling or weapon value, or replaced a disc file other than text, picture, model or sound.
- `multiplayer`; `both-cities` (the launcher's GTA Stories tab, from the start on).
- `swimming`: Toni swims where the PS2 lets him drown. `driveby-rate`: a drive-by shot held back by *The gun's own rate*. Both are off by default,
  and count when they first take effect.

## Frames

A console emulator evaluates the achievements on EVERY emulated video frame, menus and loading screens included; `rc_client_idle` is only for an emulator that is halted. A set's conditions look at the "previous value" (delta) of an address, so a frame that is skipped makes the value jump: a save loaded in a frame nobody evaluated looks like a jump inside play and can unlock a guarded achievement, and conditions that look at menus, cutscenes and loading never see them.

What was true before this change (stage 1): the evaluation ran from `trainer::addFrameCallback`, which is called from the game's `CCheat` pad poll (`kFnCheatPadPoll` 0x59CF70, called from `CGame::Process` 0x243370, `guestfn.py`), so once per GAME frame (30 a second at the default cap, whatever the cap is), and not at all while no game frame runs: the pause menu, loading screens and the title run no `CGame::Process`. The game side then also passed "paused" whenever `playerReady()` was false or the menu byte was set, so all of those frames were idle calls. Sets count in console video frames (59.94 a second); the game runs at 30, 60 or more.

What it is now:

- The emulated PS2 has one VBlank every 16.667 ms of game time (`EeScheduler`, the event `VBlankStart`; `gs().vsyncTick` counts them). A small hook (`ps2x::setVBlankHook`, `third_party/PS2Recomp/ps2xRuntime/host_include/runtime/ee_vblank_hook.h`, [PS2RECOMP_PATCHES.md](PS2RECOMP_PATCHES.md)) calls the game side at each one, on the EE thread (the thread that runs the guest code, so guest memory is not written by anyone else while it is read), before the game's own VBlank handlers run. `Core::vblank(tick)` does one `rc_client_do_frame` for it. This does not depend on the display rate, the game's frame cap, V-sync or interpolation, and it runs in every state: play, pause menu, loading, title, cutscenes, movies. The extra runs of the game's flip handler that the host pacing makes (`dispatchIrqHandler`) are not VBlanks and are not counted.
- A slow computer makes fewer VBlanks per real second and the game runs in slow motion; the evaluation follows game time, as it would on a console that slows down.
- **Idle** only while the whole game is halted: `Core::hostIdle()`, called by the host's main loop once per host frame, runs `rc_client_idle` (at most once a second) when no frame has been evaluated for half a second, and delivers the events on that thread. The pause menu and the F2 / F5 menus do NOT halt the game on a computer (the emulator keeps running), so they are evaluated like any other frame. Nor does a window in the background, unless *When unfocused* (`game.background`) is set to Pause: then the game stands still and the session idles. A phone's suspended app runs no code at all.
- **Fallback, not used here:** a host that has no per-VBlank tick would call `Core::vblank(tick)` once per game frame with the current tick: it evaluates one frame for each VBlank the frame covered (2 at 30 fps), capped at 8. The cost is that the intermediate values of those frames are not seen: a value that changed and changed back inside one game frame would be missed, and an unlock comes up to one game frame late. The VBlank hook needs none of this.
- **Memory set up:** nothing is evaluated until the game's main loop has started (CTimer's millisecond clock or frame counter is not zero); before that the VBlanks see the loader's zeroed memory. After that every VBlank is evaluated, the engine start, the logos and the title included.
- **Reads stay on the game thread.** `rc_client_allow_background_memory_reads` is off and the only callers of `rc_client_do_frame` / `rc_client_idle` are `Core::frame` (EE thread) and `Core::hostIdle` (main thread, only while no frame runs; the two share a mutex). The memory is the runtime's RAM, so it does not need the trainer hook.
- `ach` prints `doframes` (evaluations), `vblank_calls`, `vblank_tick` (the emulator's VBlank count), `idles`, `catchupcut` and `avg_us_per_vblank` (the cost of one evaluation, the whole hook).

Tests: `tools/achievements_check.py` runs a simulated save load (a guard byte "in game" goes 1, 0, 1, money jumps 0 to 5000 inside the loading frames) against the condition real sets use (`in game, money >= 1000 now, money < 1000 a frame ago`): no unlock when every frame is evaluated, an unlock when the loading frames are skipped (the negative control: why they are evaluated), exactly n evaluations for n VBlanks (a 30 fps game as often as a 60 fps one), the cut for a huge jump, idle only after half a second without frames.

## The memory map

RA address 0x00000000-0x01FFFFFF = EE RAM, 0x02000000-0x02003FFF = scratchpad (EE 0x70000000). A read is answered whole or with 0 bytes: past the end, across RAM and scratchpad, or past what the build has. An RA address inside a table the build moved is translated to the moved table when the element layout is the same (`src/game/sa_achievements_tables.h`, one table, built from the `wideids` constants):

| Table | Original (RA) | Translated | Why not |
|---|---|---|---|
| model-info pointers | 0x7A8780 | yes | |
| streaming info (12-byte entries) | 0x7C3C70 | yes, per kind | each kind shifts by the extra ids before it; the id-valued link fields of a moved entry hold NEW ids; the spare entries and list heads after the last model are not moved |
| cargen, image table, object.dat, car colours, dark-el kills, visible / LOD / invisible lists, scratchpad LOD list, car / ped group counts, ped groups | (see `ach table`) | yes | |
| loaded pedestrian models | 0x7FE6B0 | yes | the list has 64 slots instead of 8; a set sees the first 8, the count (0x66BE18) can be higher |
| car groups | 0x6A1FF0 | NO | the stride is 128 bytes instead of 46 |
| anything that holds a TXD / COL / IPL id, upgrade slots 18 and up (host side table) | | NO | values are shifted ids or live outside the guest |

A set written for the unmodified game keeps working until it reads a table marked NO. `ach table` prints the ranges of the running build.

## Local eligibility

RetroAchievements always runs in **casual mode**. The default local eligibility setting allows achievements while using cheats
and gameplay mods. The optional **Strict local eligibility** switch on the launcher’s Achievements page or the in-game
Achievements account page pauses evaluation and submissions after a counted gameplay change. Restart the game to apply a
changed choice. This setting does not enable RetroAchievements hardcore mode.

The game records the first matching rule and its reason from process start. In strict mode the reason appears in the
Achievements page and the pause card. Restarting the process clears the session evidence. Loading a save does not clear it.
In casual mode the same evidence does not block evaluation or submissions. No saved PS2 cheat counter is used to decide
eligibility. Hidden test runs require a local debug set or a valid loopback test server and cannot contact production.

### Resetting progress

Close the game, then use **Achievements > Reset local progress** in the launcher. Confirm **Back up and clear** to preserve
the local journal and cached progress files in a timestamped backup folder before clearing them. The account token,
settings and saves remain untouched. Restart the launcher afterward. The next online refresh can restore unlocks from the
server. To reset account unlocks, open the game’s RetroAchievements page from the launcher and use the website’s own
controls. The launcher never submits an account reset.

### What counts

One table decides, `src/game/sa_achievements_rules.h` (`kRules[]`: id, counts or not, the reason shown, what it is). The code asks it by id (`ruleHit("<id>")`), `ach rules` prints it, and this page follows it. A rule that counts records the session reason and pauses achievements only when strict local eligibility is selected.

**Counts:**

- **The trainer's game-thread actions** (`trainer-action`). Every trainer job that changes the game (`advance()` in `sa_trainer.cpp`; the `changes` flag of a job; the control-channel `trainer ...` commands share `post` / `postSteps` and count the same). Jobs that only play a sound, read, back up the saves or reload mod files do not count. The world actions posted with `postGuest(step, true)` count. The debug `trainer poke` goes through `post`.
- **The trainer's persistent switches** (`trainer-switch`: god mode, no-clip, frozen clock, never wanted, infinite armour, regeneration) lock while on, also when sa.ini restored them.
- **The game's own button cheats** (`button-cheat`: the 92 functions of `kCheatTable`, typed on the pad or the keyboard).
- **A CLEO script that is loaded and running** (`cleo-script`). One lock at the moment a script thread is made (`makeScript` in `sa_cleo.cpp`: a mod's scripts at start, a script started by another script, from the list, by the control command). A CLEO script can write memory and run any command, so it counts whatever it does; no script, no lock.
- **A Lua mod that calls a function that changes the game** (`lua-change`). The Lua API reaches the game only through `script::call`; `script::changesGame(opcode)` (`sa_script.cpp`, the list `kHarmless`, and the exemptions of the table) says which commands do not change it. A mod that is merely loaded, reads (`player.position()`, `vehicle.health()`, ...), prints text, moves the camera, streams a model or releases a handle does not lock; the first call of `player.setHealth`, `player.addMoney`, `player.teleport`, `world.spawn...`, `clock.set`, `weather.set`, `vehicle.setHealth`, `world.explosion`, `player.giveWeapon`, ... does, and so does a command the table does not know.
- **The tuning garage** (`tuning-garage`: F5 > Tuning and the `tuning` command: parts, paint, nitro, hydraulics on the car the player sits in, anywhere).
- **Forgiving lowrider timing** (`lowrider-assist`): strict eligibility pauses when a matching input falls in an extended scoring band. Selecting the setting alone does not count.
- **A mod that replaces gameplay data** (`mod-gameplay-data`): while it is enabled, a mod that carries `DATA/HANDLING.CFG`, `DATA/WEAPON.DAT`, `DATA/PED.DAT` or `DATA/PEDSTATS.DAT` replaces how cars drive, what weapons do or how peds are. Switching such a mod on after the start locks the session when the mod folder is rescanned.

**Does not count:**

- traffic and pedestrian density, spawn distance, realistic spawning (`population-density`);
- two players / co-op (`coop`);
- map mods (`.ide` / `.ipl`, new buildings) and vehicle and model mods that bring none of the data files above (`map-mods`, `vehicle-model-mods`);
- aim helpers: `Auto lock-on` off, the aimed ped's health bar, change weapon in vehicles (`aim-helpers`);
- the size of the game's memory and lists (`pool-limits`);
- frame rate, frame generation, interpolation (`frame-rate`);
- Lua `SET_PLAYER_CONTROL` (`player.setControl`) and `CHANGE_CAR_COLOUR` (`vehicle.setColours`) (`lua-set-player-control`, `lua-change-car-colour`);
- mods that only change what is drawn or heard (textures, models, sounds, text), the camera, the display and control settings, opening the trainer or F2 without using it (`visual-mods`), and the game's own repair and guard code (`sa_physguard`, the frame-rate fixes, `sa_framefix`, `sa_controls`' drive-by repair, the co-op seat hold): they never make the game easier. In Lua: the queries, `PRINT_*`, the camera commands, `SWITCH_WIDESCREEN`, model / collision streaming, `MARK_*_AS_NO_LONGER_NEEDED`.

## The network

One C++ module, shared by the launcher and the game (`src/core/achievements/{net,store,account}.*`, `src/core/achievements/session.*`, `src/util/https.*`, `src/util/spawn.*`, `src/util/md5.h`); the screens call it and never touch a socket.

- **One HTTPS function** (`sa_https::perform`, `src/util/https.h`): a POST with a form body or a GET; certificate checks always on (TLS 1.2 or newer; no way to switch them off); timeouts (connect and total: 15 s for the API, 10 s for a badge); a response size limit (4 MB API, 256 KB badge); redirects only within https and the same host, at most 2; only the hosts the request names. The User-Agent is `GTASARecompiled/<VERSION> (<system and version>)`.
- **Per platform.** Desktop (macOS, Windows, Linux): the system `curl` as a child process; the whole request (URL, headers, form body) goes to its standard input as a config (`-K -`), so a password is never in a command line, an environment variable or a file. Android and iOS: `sa_https::setTransport` takes the app's own client (Java `HttpsURLConnection`, `NSURLSession`), called from a worker thread.
- **Hosts.** `retroachievements.org` (the API, rcheevos' own host) and `media.retroachievements.org` (badge pictures). Nothing else is accepted, and a redirect to another host is refused.
- **Never on the game thread.** `ach::HttpServer` runs one API worker and one badge worker. Answers are queued and delivered by `Server::poll()`, which `Core::pump()` calls on the game thread (or on the host's main thread while the game is halted), the thread the core expects. Closing the game cancels the pending requests (a worker is stopped at once; the quit does not wait for a slow server).
- **Badges** are PNG files only (checked by the signature and the size, 256 KB), cached under `<settings>/achievements/badges/`.
- **Test server.** `SA_ACHIEVEMENTS_SERVER=http://127.0.0.1:PORT` (or `localhost`) sends every request there, over plain http, and the game prints `TEST SERVER in use`. Any other value is ignored and says so. `tests/achievements/fake_ra_server.py` is such a server (made-up everything).

## Sign-in and the token

On desktop and in the combined Android app, open **Library > Launcher settings > RetroAchievements** to sign in once.
Use the Achievements page in each game to turn tracking on or off and view that game's unlocks.
A game that has achievements enabled and no saved account can use this sign-in when opened. Existing game accounts take
priority. A game that is already open may need reopening. Sign out from Launcher settings to revoke shared access. The separate
game settings, badge lists, local unlock journals and saves stay in their original folders. Separate mobile apps keep
their own accounts.

The desktop shared login lives in the default data home's `metadata/library/retroachievements` directory.
The combined Android app uses its private no-backup directory and Android Keystore. The current marker
selects a single login. The display name and storage type are local metadata. Each sign-in uses a separate platform
token store. The launcher and game check the marker before sending queued API calls and delivering their replies.

- The user types a name and a password once (`Session::signIn(user, password&)`). The password is held only for the request, is wiped from memory on every path (success, failure, a cancelled call), and never reaches a log, a file, a crash report, a capture, a command line, an environment variable or the control channel (the control channel has no sign-in command). The answer holds a token; the token is kept (below), the password is gone.
- Every later start signs in with the token only. Sign out deletes the token. A token the server refuses (expired or revoked) gives the state `sign_in_again`, with the user name kept so the screen can ask for the password again.
- **Plain messages** (`ach::failureMessage`): wrong name or password; no network; server trouble; too many tries (HTTP 429); this game version is not supported (nothing is sent for it); sign in again.
- **Where the token is kept** (`src/core/achievements/store.*`, never in `sa.ini` or `launcher.ini`):

| Platform | Kind | Why |
|---|---|---|
| macOS | a file `<settings>/achievements/token.dat`, mode 0600 in a folder of mode 0700 | The launcher and the game are two differently signed programs; a Keychain item made by one prompts the other, and a build that is ad-hoc signed gets a new identity on every build. A no-prompt shared item could not be verified here, so the file is the choice. |
| iOS | the Keychain (`kSecClassGenericPassword`, this device only, after first unlock) | one program, one signature; not verified on a device |
| Windows | a file sealed with DPAPI (`CryptProtectData`, no UI) | only the same Windows user can open it; not compiled here |
| Android | a file sealed by a hook that the app backs with the Android Keystore, private to the app | the data folder is the app's own; the Keystore side is not written yet, until then it is the 0600 file in the app's private folder |
| Linux | the Secret Service through `secret-tool` when it answers (the secret travels on its standard input and output), else a 0600 file | |

The token file is on the never-list of every report and every saves backup (`NEVER_DIRS` in `tools/bugreport.py`, `allowedName` in `src/debug/scrub.cpp`: the folder name `achievements`), and the report scrub removes a `token=` / `password=` field from any text (`tools/bugreport.py`, `src/debug/scrub.cpp`). `tools/achievements_secrets_check.py` plants a made-up token and password (a store file, the settings, and two log lines that leak them) and searches every file of every report tool.

## Shared settings and state

The launcher and the game use one folder, `<settings folder>/achievements/` (the data home when there is one): `settings.ini` (`enabled`, `refused`, `user`: no secret), the token store file, `badges/`. `achievements.enabled` is off by default (GTA Stories: on, `Game::onByDefault` and the launcher's `Title::achievementsOn`; the page then shows the sign-in at once); on without a sign-in is fine, shows "signed out" and sends nothing. A change made by one program is read by the other at its next start or focus (`Session::refreshShared()`). A local sign-out deletes the title token. A shared sign-out also revokes the login in linked games.

## The session (game start)

With the setting on and a token: sign in by the token, then the game's hash is computed from the running executable as RetroAchievements does for the PS2 (md5 of the boot name `SLUS_209.46` and the whole executable file, `ps2GameHash`) and compared with the known hash `fe8b1b6c64c24e7eaaef6de8af1aeb9e`; if it matches, the set is loaded by that hash. Another disc or a modified executable means state `unsupported` and nothing is sent. Offline: the sign-in and the set are retried quietly (10 s, 30 s, 60 s, 120 s, 300 s; at least 120 s after "too many tries"). With the setting off nothing at all is sent: no client, no socket, no thread, and `tools/achievements_net_check.py` and `tools/achievements_game_check.py` test that.

## The interface for the screens

`gtasa::achievements` (`sa_achievements.h`, game side) and `ach::Session` / `ach::Account` (the launcher links the same files):

- `ach::Info currentInfo()` (any thread; `Info::droppedUnlocks` = unlocks given up): `state` (`Off`, `SignedOut`, `SigningIn`, `SignedIn`, `Offline`, `Locked` + `lockReason`, `Unsupported`, `SignInAgain`; the `ach` command prints them as `off`, `signed-out`, ...), `enabled`, `user`, `failure`, `message`, `points`, `achievements`, `unlocked`, `setPoints`, `setPointsUnlocked`, `unsynced`, `storeKind`. The launcher gets the same without the list.
- `std::vector<ach::AchievementInfo> achievementList()` (a snapshot, any thread): title, description, points, badge, progress, unlocked, rarity, bucket (locked, unlocked, recent, almost there, unsynced), made with `rc_client_create_achievement_list` and refreshed from the game thread.
- `badge(url)` (cached picture or a request), `setOn(bool)` / `isOn()`, `signIn(user, password&)`, `signOut()`, `refreshShared()`.

## Offline

An unlock the server has not confirmed is kept on disk the moment it happens, so a crash or `kill -9` loses nothing: `<data home>/achievements/journal.dat` (`src/core/achievements/journal.{h,cpp}`). A line per unlock: the achievement id, the game hash, the unlock time (unix seconds), how often the server refused it, and the user name. **Never the token or the password.** The file is written atomically (`sa_util::writeFileAtomic`), at most 200 entries and 32 KB, ends with a CRC; a damaged file is ignored and renamed `journal.dat.bad`.

- **Written** by `Glue::server` just before an award request leaves (rc_client's own request, so the "playing" and unlock calls stay as rcheevos builds them). A session paused by strict eligibility writes nothing and sends nothing.
- **Sent again** at the next signed-in start of the SAME user and the SAME game hash, and whenever the connection returns, through rcheevos' own request builder (`rc_api_init_award_achievement_request_hosted`) with `o=` the seconds since the unlock. An entry of another user or another hash is never sent.
- **Removed** only when the server confirms the unlock or says the user already has it. A refusal with a body (HTTP 4xx other than 429) counts; after 5 refusals the entry is given up, removed and a visible note ("n unlock(s) could not be sent and were dropped") shows on the page. 5xx, 429 and no answer keep the entry and count nothing.
- **Quit** waits at most about 2 seconds for an award that is on its way; the rest stays in the journal.
- The list shows such an unlock as "Unlocked, waiting to be sent", and the state line says "Offline, n waiting to be sent". Casual mode only.

## Tests

- `python3 tools/achievements_check.py`: the core (no network).
- `python3 tools/achievements_net_check.py`: the https function, the token store, the sign-in, the badges and the session against `tests/achievements/fake_ra_server.py` (good and wrong credentials, an expired token, 429, 500, a slow answer, a cut connection, a body that is not JSON, an oversized answer, a redirect to another host, the hash, the unsupported disc, nothing sent while off, an unlock earned offline, quitting with a request pending, and the journal: an offline unlock is kept and sent once at the restart with `o=`, a `kill -9` of the test game loses nothing, another user or hash sends nothing, an answer of 500 with a body keeps it, "already unlocked" removes it, five refusals give up, a locked session writes nothing, quitting waits about 2 s, a damaged file is ignored), then the planted-secret search.
- `python3 tools/achievements_secrets_check.py`: a made-up token and password in a made-up data home; every file of `tools/report.py`, `tools/bugreport.py` and `tools/setup_report.py` is searched.
- `python3 tools/achievements_page_check.py --exe build/sa --iso DISC.iso --shots DIR`: one hidden run against the fake server with a made-up set of 300 achievements (`tests/achievements/make_set.py`: hostile texts, 12 unlocked): the page at four window shapes, the sign-in box, the F5 and F2 ways in, only the rows in view drawn, the clear-text password box missing from the capture. Pictures are for the eye.
- `python3 tools/achievements_game_check.py --exe build/sa --iso DISC.iso`: two hidden runs against the fake server (setting on: token sign-in, the set by the disc's hash, one unlock reaches the server; setting off: no request).

## Pop-ups

The listener's events become cards (`src/core/achievements/card.{h,cpp}`, `docs/UX_MENUS.md` "Achievement pop-ups"; `ui::achcard::push` is safe from any thread, the card queue is fed from the game thread, the host's main thread or a server thread alike):

| Event | Card |
|---|---|
| unlock | Achievement unlocked: title, description, points (the drawn badge: the picture needs the network, a later stage) |
| progress (show, update) | Achievement progress: title, "3 / 10" and a bar; a newer one replaces an older one; hide shows nothing |
| set loaded (sign-in) | Signed in: the player's name, "12 of 261 unlocked" |
| connection lost / back | Connection lost / Back online |
| the session locks | Achievements off: "Cheats used: achievements are off until you restart the game", once per session, only with achievements on and a set loaded (when the lock came first the card comes with the set) |

The text comes from a website (titles, descriptions, user names, counters), so `push()` runs every card through `sanitizeCard` (`achievement_card_core.cpp`): invalid UTF-8 (a stray byte, an overlong form, a surrogate, a truncated sequence) becomes U+FFFD, control characters (C0, DEL, C1, NUL), line / paragraph separators and invisible direction marks are dropped, line breaks and tabs become a space, runs of spaces collapse, a title is cut at 160 bytes, a description at 400 and a counter at 24 (on a character boundary, with an ellipsis), the bar value and the points are clamped, and a badge whose size and data do not agree (or over 256 x 256) is dropped. A `%` is a `%`: the cards draw text unformatted. `tools/achcards_check.py` tests all of it.

## The page and the in-game sign-in

`src/core/achievements/page.{h,cpp}`. Open it from **F2, first page, Achievements** (works with the trainer off) or **F5 > Achievements** (Enter or a tap on the tab): two steps from the game by pad or touch. Header: "12 of 261 unlocked, 85 of 2000 points, casual", then ONE state line (off, signed out, signing in, signed in as NAME, offline with n waiting to be sent, off for this session because of CHEAT with the reason, not supported, sign in again) and, before any cheat, one line: "Cheats turn achievements off until the game is started again." Chips: All, Locked, Unlocked, Account. The list is ordered almost there, locked, unlocked; each row has the badge (a drawn medal until the picture arrives), title, points, description, a progress bar or the unlock date. Only the visible rows are drawn and at most three badge pictures are made per frame (about 96 kept). All website text goes through `ui::achcard::sanitizeText`. **Account** has Achievements on/off, Sign in / Sign out (press twice), Pop-ups and Pop-up sound.

Signing in: a box with user name, password (hidden, a Show button), Sign in and Cancel. The password lives in one fixed buffer, goes to `gtasa::achievements::signIn` (which wipes what it is given) and every buffer, including the text widget's own copies (`wipeTypedText`), is zeroed on submit, cancel and close. It is never on the control channel (`achpage` has no sign-in command; its `dummy` fills a placeholder for pictures), never in a log or `sa.ini`. While Show is on the box is left out of every capture (F9, Ctrl+Shift+F9, the control `screenshot`) by `present::setCaptureHiddenList(list, 1)`. Typing does not reach the game or the menus (`achpage::typing()`); a phone's on-screen keyboard works, and a pad types with the letter picker (`ui::padtype`).

Control command: `achpage open|close|state|view all|locked|unlocked|account|sel N|scroll F|signin|cancel|dummy|show 0|1`.

## Not built yet

Hardcore (never planned), the "n unlocks waiting to be sent" line of the launcher page is shown from the journal (see the launcher's page), real-device checks of the phone keyboard and the Android Keystore.

## The launcher's page

The launcher (the main place to sign in, on computers and phones) has an **Achievements** page next to Mods / Media / Saves (`launcher/screens/achievements_page.cpp`, `launcher/model/achievements.*`). Settings > Playing holds the same switch and a button to the page: one form, not two. It links the shared module (`src/core/achievements/` (account, catalog, client, journal, net, store), `src/util/https`, `spawn`, `src/ui/achievement_card_core`, rcheevos) and never creates an `rc_client`.

- **Signed out:** user name, password (hidden, with Show), Sign in, "No account? retroachievements.org" (opens the system browser only when pressed). Signing in shows progress and Cancel (`Account::cancelSignIn`). Each failure has its own plain message (`failureMessage`), and an expired token shows "sign in again". Enter in the password field signs in, Tab moves between the fields, Paste works.
- **Signed in:** name and points, "12 of 261 unlocked, 85 of 2000 points, casual" (`ach::headerText`), filter All / Locked / Unlocked, Refresh, a state line ("Last updated ...", or "Offline. Showing the list from ..."), "Start the game", and the list (the same order as the in-game page: `ach::orderForList`; only the rows in view are drawn, so 300 entries are cheap). Website texts (titles, descriptions) are shown as they come, in English, after `ui::achcard::sanitizeText` (control characters, direction overrides, zero-width marks, over-long texts).
- **Where the list comes from, without a game session** (`src/core/achievements/catalog.*`): `login2` by token (the score), `achievementsets` by our known disc hash (the set), `unlocks` with `h=0` (casual only; ids only). Never `startsession`, `ping` or the hardcore list, so a launcher never starts or ends a session on the server. On opening and on Refresh, not more often than every 3 minutes; the last answers and the badges are kept in `<achievements folder>/catalog/` and `badges/` for offline viewing (no token in them; removed on sign-out; shown only for the same user). **Not possible without a session:** the unlock date and the measured progress of an achievement (the server gives them only in `startsession`); the launcher shows neither (the in-game page can, after a start).
- **Nothing is sent while the switch is off.** Opening the page, Settings or Home with the switch off sends nothing.
- **The password** is held in memory only: the field's buffer is filled by the key presses, never copied (no undo buffer, no copy for the draw, the typed characters are zeroed in the input queue after the field took them), wiped after Sign in, when the page is left (another page, another sheet), and never drawn as text in a test picture. It is not in a log, a launcher state file or a report. What stays out of reach: SDL's own event queue and the system's keyboard / IME while a character travels, and the glyph cache of a character that was drawn (the field draws dots, never the character).
- **Phones:** the fields ask for a user-name keyboard and a password keyboard (no autocorrect, no suggestions, no capital; iOS content types, so the system's password manager may offer itself; **Android has no autofill hint through SDL: not done**). The page scrolls the focused field above the on-screen keyboard.
- **Controller / Steam Deck:** the launcher has no pad navigation anywhere; the fields are reachable with the Deck's touch screen and trackpad (and its on-screen keyboard through SDL text input), not with the pad's buttons.
- **Windows and curl:** the https function starts `System32\curl.exe` by its full path, never by search order (no fallback: without it the player sees "no network"). macOS and Linux use `/usr/bin/curl` and fall back to the search path only there (`src/util/https.cpp`, `src/util/spawn.cpp`).
- **Test:** `python3 tools/launcher_achievements_check.py` (fake server `tests/achievements/fake_ra_server.py`, a 300-entry hostile set from `tests/achievements/make_set.py`, a scratch data home, a search for the made-up password and token in every file written).

**Several titles** (GTA Stories): the page belongs to the open city's tab. Another tab cancels what is on its way, wipes a typed password and opens
that city's folder (`achievements::init`, `achievementsTitle`); the next account is made only when the last one's thread has ended, because the
product's name is one for the process. The tab with both cities has no page.

**One sign-in.** The launcher and the game use the same folder, so a sign-in, a sign-out or the switch in one is the other's too. A running
game looks at `settings.ini`'s time every two seconds (`followLauncher`, `src/game/sa_achievements.cpp`) and reads the account again when it
changed. The in-game page offers **Sign in** only when no sign-in is kept or the server refused it; while it connects, is offline, or the
disc is not supported it shows the account with **Sign out**.

## Switches

`SA_ACHIEVEMENTS=1` creates the session even when the saved setting is off. `SA_ACHIEVEMENTS_DEBUG_SET=<json file>` loads a canned local set and signs in to the local debug server. `SA_ACHIEVEMENTS_SERVER=http://127.0.0.1:PORT` sends the requests to a local test server. `ach` (control channel): the state and the session; `ach table`, `ach rules`, `ach list`, `ach enable 1|0`, `ach signout`, `ach refresh`.

## Card placement after a reset, and the live check

The drawing layer keys a card's layout and place on `Queue::started()`. A queue that was dropped (`achcard clear`, pop-ups switched
off and on) was a new `Queue` and its counter restarted at 1, so the next card looked like the one already placed and kept that
card's place, made before the touch overlay was on: over the touch top row. `Queue::reset()` keeps the counter; `achcard clear`
now asks the main thread to drop the queue. Checks: `tools/achcards_check.py` (counter), `tools/achcards_live.py` (card top below
`rownow`, also when the touch controls come up while a card stands there: it moves under their top row), `tools/achievements_live.py` (the whole set on a hidden game: evaluations per VBlank, unlock card, touch row, Lua lock,
typed code, off).

## Recomp Achievements (RecompLauncher): a draft list, not wired in

RecompLauncher has its own achievements ([Recomp Achievements](https://github.com/elripalda/RecompAchievements)), separate from
RetroAchievements: RetroAchievements unlocks never reach it. [recompach/achievements.json](../recompach/achievements.json) is a
draft list in their format (`source: memory`, `console: ps2`): 40 achievements of our own, in our words (not RetroAchievements' set),
one `win`, ten `progression`, one `bonus`. RecompLauncher hosts the list; the game would evaluate it. Nothing in the game uses it
yet: that needs their library linked into the game (`rl_ach_init("ps2", reader)`, `rl_ach_frame()` from the VBlank hook,
`rl_ach_save_loaded()`, `rl_ach_casual()` from the session lock). `game` and `versions` are to be filled in when that happens.

Addresses (SLUS-20946, guest RAM, the same map as the RetroAchievements reader):

- Stats, as `CStats::GetStatValue` (0x2D2980) reads them: id < 82 a float at `0x802160 + 4*id`, else a whole number at
  `0x8020D0 + 4*id`. Stat names are the disc text's `STATnnn` keys (147 missions passed, 157-159 vigilante / paramedic /
  firefighter level, 181 cities open, 322 tags sprayed ...). Live check 2026-12-21 (`outside` save): stat 1 (total progress) = 187.0.
- Last mission passed: 8 characters at 0x66BEF0 (`$gp+0xE00`), written by script command 0318 (strncpy 8 at 0x30FFF4, which
  also adds 1 to stat 147). The keys are the ones main.scm passes to 0318 (`RIOT_4` = End Of The Line).
- Money: `kPlayerMoney` 0x7096B4.

Each trigger was checked with rcheevos v12.5.0's runtime on made-up memory (fires at the value, not one below). Not checked in a
real playthrough: the level a finished vigilante / paramedic / firefighter run leaves in its stat (12 assumed), the 1000 maximum of
the skill stats, and the 999 Hitman threshold.
