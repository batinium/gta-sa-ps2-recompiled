# Privacy

**Shared achievements sign-in** is optional on desktop. When selected, enabled games on this computer can use the same locally stored RetroAchievements sign-in. Games with their own accounts keep them. Signing out of the shared account disconnects the linked games. No password is saved.

**Game interest reporting** is off by default and unavailable without a configured service. In a service-enabled build, **Launcher settings > Usage reporting** lets you opt in or turn it off. Opening a public game card then sends its title ID, the month in UTC and the event name `card-opened` at most once a month per title and local data home. This counts interest, not unique players or playtime. No account, device ID, disc path or save is sent. Cloudflare processes ordinary request information including your IP address. The Worker stores only monthly totals by title with daily pruning within 90 days. Provider recovery copies may retain deleted totals for up to 30 more days. Disabling reporting stops future requests and leaves existing totals unchanged. Custom catalogue sources cannot change the reporting destination.

**Cover art.** Desktop and Android launchers download missing covers by default. Turn off **Launcher settings > Cover files > Download missing covers** to stop automatic requests. The launcher remembers your choice. Each request to the xlenore collection on `raw.githubusercontent.com` sends the catalogue disc serial and your IP address to GitHub. The launcher saves covers locally. It never uploads disc contents or your pictures.

When automatic catalogue refresh is enabled, the library checks the public DiscTailor catalogue on `raw.githubusercontent.com` at most once per UTC day. You can disable this in Launcher settings. The same option refreshes public download counts through GitHub at most daily and saves complete totals per project locally. **Check releases** requests release metadata for the selected game. Counts include repeat downloads and do not identify people. If you enter and refresh an optional catalogue address, the launcher contacts that HTTPS host. The host receives the ordinary network request, including your IP address. The last valid catalogue and its address are stored locally. Use a public address without secrets. Inspecting a package requests its metadata from the listed GitHub project. Usage reporting is off and no usage reporting service is active. Request drafts stay on the device until you choose to submit one yourself.

The game and the launcher run on your device. There is no telemetry. The launcher also makes the following network requests.

- **Update checks** can fetch a release list and a short announcement from GitHub once a day. You can turn them off. The Android DiscTailor Library checks for announcements on behalf of its games.
- **Refresh catalogue**, only when you press it (Mods > Catalogue or Mod packs).
- **The downloads you start**: an update, and the tools and libraries a setup, a build, DLSS or a phone build fetches (the hosts are listed below).
- **RetroAchievements, only if you switch it on and sign in.** Then your sign-in, the achievements you unlock and that you are playing are sent to your account there.
- **Multiplayer, only if you host or join a game** ([MULTIPLAYER.md](MULTIPLAYER.md)). The players' games talk to the host's directly; there is no server in between. With **Friends with my code** a small server helps them find each other first (the table below). They send what the others need to show you: the name you typed, position, movement, health, armour, weapon and car, how your CJ looks (clothes, hair, tattoos, fat and muscle, as numbers), the cars and people around you, the game's version, two checksums that say whether your mods are the same (no names, no files), and the numbers a multiplayer mod sends. It is encrypted; the join code decides who gets in. The host sees the guests' IP addresses and the guests the host's. Your game also has a random number of its own, made once and kept in `sa.ini`; each host gets another key worked out from it, so that a block can hold, and two hosts cannot tell that it is the same player. While the Multiplayer page, or the launcher's Join page, is open it also asks your home network whether somebody hosts a game (the question holds nothing about you), and a host answers with the name, the game's version and how many play. *Check connection* asks the same question of the addresses in your invite, only when you press it.

The update check and the downloads are plain downloads: nothing about you, your disc, your saves or your mods goes with them beyond what any download shows, your IP address.

| What | When | Where to | What is sent |
|---|---|---|---|
| the update check (launcher only) | at most once a day while the launcher starts; "Check now" on demand | `https://api.github.com/repos/<owner>/<repo>/releases?per_page=30` (GitHub) | a plain `GET`: the URL above, the generic User-Agent `GTASARecompiled-update-check`, `Accept: application/vnd.github+json`. No cookies, no account, no identifier, no version, no machine details. GitHub sees your IP address as any web request shows it |
| the update check (Android and iOS apps) | at most once a day while the app starts, only with Settings > Updates > Check for updates on | `https://api.github.com/repos/<owner>/<repo>/releases?per_page=30` | the same plain `GET` through the app's own HTTPS client (4 second limits, HTTPS only, redirects restricted), the generic User-Agent `GTASARecompiled-update-check`, no cookies, no account, no identifier, no installed version. The answer decides what the banner on Home says. Nothing is downloaded or installed automatically |
| the update check, "Latest main" channel (opt-in) | the same | `https://api.github.com/repos/<owner>/<repo>/commits/main` | the same plain `GET`, with `Accept: application/vnd.github.sha` (the answer is the newest commit's id) |
| Refresh catalogue (every platform) | only when you press **Refresh catalogue** | `https://batinium.github.io/gta-sa-ps2-recompiled/catalogue.json` (GitHub Pages) | one plain `GET` with the generic User-Agent `GTASARecompiled-catalogue`, `Accept: application/json`. No cookies, no account, no identifier, no version, nothing about your mods. GitHub sees your IP address as any web request shows it. The answer is a list of mods (names, links to their authors' pages, install notes); it is kept in `catalogue.json` in the build folder. Nothing is downloaded or installed from it |
| an Android APK update you started | only when you press **Download it** | the project's `github.com` release asset and its `*.githubusercontent.com` download | a plain download with a generic User-Agent, checked against the named SHA-256 in the release notes. Android asks you to confirm installation. No account, identifier, or personal files are sent |
| an update you started (desktop launcher; the Update button) | only when you press Update | the release's source tarball `https://api.github.com/repos/<owner>/<repo>/tarball/<tag>`, which GitHub forwards to `codeload.github.com`, and the release’s optional source patch and `.sha256` file (`github.com`) | plain `GET`s with the same generic User-Agent, no cookies, no account, no identifier, no version, no machine details. Only these GitHub hosts over https are accepted; anything else is refused |
| the build tools (Android app only) | only when you press **Download and build** on the Game pack step, after the screen has named the size and the server (an app that carries the tools shows **Start building** and asks for nothing) | `https://packages-cf.termux.dev/apt/termux-main/` (Termux's package server): its package list, then the compiler, linker and Python packages the list names, each checked against the list's SHA-256 | plain `GET`s with the User-Agent `Debian APT-HTTP/1.3` (a package client's; nothing about the app or the phone). No cookies, no account, no identifier. Nothing is uploaded: your disc and the code built from it stay on the phone. The server sees your IP address as any web request shows it |
| the tools and libraries of a setup or a build (desktop launcher, `tools/deps.py`, `tools/toolchain.py`) | only after you start Setup, a build, Get DLSS files or the Vulkan files (in RecompLauncher: Set Up, and NVIDIA's files only with the NVIDIA DLSS box ticked); the launcher's list of what it would fetch is Setup > Offline / `launcher/model/offline_data.h` | `github.com` (CMake, Ninja, llvm-mingw and the libraries' source archives; NVIDIA's Streamline SDK for DLSS) and the hosts GitHub forwards its downloads to, `*.githubusercontent.com`; `ffmpeg.org` (FFmpeg's source, macOS); on Linux, when the system's clang is too old and you press Install packages, your package manager asks `apt.llvm.org` for LLVM's repository | plain `GET`s and `git clone`s of public files, checked against a SHA-256 the project pins. No cookies, no account, no identifier. Nothing is uploaded. The Windows zip has Python and the libraries inside, so there only the compiler, CMake, Ninja and FFmpeg are fetched. If the PC does not know GitHub's certificate yet, Windows' own `curl` fetches the same file |
| the tools of a phone build (Android: `tools/android.py`, `tools/android_env.py`; iPhone / iPad: `tools/ios.py`) | only after you start the phone build on the Mobile page | `github.com` (the app's libraries), `services.gradle.org` (Gradle), `api.adoptium.net` and `adoptium.net` (Java 17), `dl.google.com` (the Android command-line tools, NDK and SDK packages, and Google's Maven repository for the app's AndroidX libraries), `repo.maven.apache.org` (Maven Central) and `plugins.gradle.org` (Gradle plugins) | plain `GET`s, each download checked against a hash from the host or pinned by the project. Nothing is uploaded: your disc and the code built from it stay on your computer |
| RetroAchievements (off by default; the launcher and the game) | only after you switch **Achievements** on in the launcher or the game, and sign in with your RetroAchievements account. With the setting off, or without a token, nothing is sent | `https://retroachievements.org/dorequest.php` (the sign-in, the game and its set, the unlock, the "playing" pings), and `https://media.retroachievements.org/` (badge pictures, a plain `GET`). No other host is contacted, and a redirect to another host is refused | **Sign-in:** your user name and password, once, in a `POST`; the answer is a token, which is kept on your disk (never in `sa.ini` or `launcher.ini`; macOS and Linux without a keyring: a file only you can read; Windows: sealed for your Windows user; iOS: the Keychain; Android: the app's private folder) and every later request carries the token, not the password. The password is held in memory only while that request runs, then wiped; it is never written to a log, a report or a file. **The launcher's Achievements page** (the list, when you open the page or press Refresh, not more often than every few minutes): a sign-in by token (your score), the set of the known disc by its hash, and the ids of the achievements you have unlocked (casual); no "playing" ping and no session is started. The answers are kept on your disk for offline viewing (no token in them) and deleted on sign-out. **While you play:** the game's identity hash (a hash of its program file, which only says "this is the known disc"), the unlocks (which achievement, when), a short "playing" line every couple of minutes, and the progress of the set, all signed with your token. **User-Agent:** `GTASARecompiled/<version> (<system and version>)`, plus rcheevos' own part. RetroAchievements sees your IP address as any web request shows it and knows your account. Casual mode only: no hardcore, no leaderboards. An unlock the server has not confirmed yet is kept in a small file on your disk (`achievements/journal.dat`: achievement number, game hash, time, your RetroAchievements name; no token, no password) and sent later; it is deleted when the server has it. Sign out deletes the token. A cheat, the trainer, a CLEO script or a gameplay-data mod switches the unlocks off for that run; nothing about it is sent |
| the meeting point of multiplayer (`SA_NET_MEET=0` in `env.txt` switches it off) | only while you host with **Friends with my code**, or after you typed a code under **Join with a code** ([what it is](MULTIPLAYER.md#join-with-the-code-alone)). Every 5 to 30 seconds while you host. The launcher asks it only whether it answers, at most once a minute, while its page for a game over the internet is open, or when you press *Try again* | `https://sa-meeting.waltzingjellyfish.workers.dev/` (Cloudflare; or the server in `SA_NET_MEET`), and `stun.cloudflare.com`, which tells the game its own internet address | a number made from the join code, from which the code cannot be worked out, and which game you play (San Andreas; versions up to 0.1.2 do not say it), and sealed boxes that only somebody with the code can open: your game's name, how many play, its addresses. The server and Cloudflare, which runs it, see your IP address as every server does. The server forgets a room 150 seconds after your game last asked, writes no log, and gets no name, no player key and nothing of what happens in the game. It counts how many games and guests there were each day, for San Andreas, Bully and the GTA Stories apart, as plain totals that [everybody can read](../server/meeting/README.md#how-much-it-is-used) and that say nothing about anybody |

The hosts above, one by one (a check compares this list with the hosts named in the code: `python3 tools/privacy_hosts_check.py`):

<!-- hosts:begin -->
- `api.github.com`
- `github.com`
- `codeload.github.com`
- `*.githubusercontent.com`
- `ffmpeg.org`
- `batinium.github.io`
- `apt.llvm.org`
- `services.gradle.org`
- `api.adoptium.net`
- `adoptium.net`
- `dl.google.com`
- `repo.maven.apache.org`
- `plugins.gradle.org`
- `packages-cf.termux.dev`
- `retroachievements.org`
- `media.retroachievements.org`
- `stun.cloudflare.com`
- `sa-meeting.waltzingjellyfish.workers.dev`
<!-- hosts:end -->

Turn the check off in the launcher (Settings > Updates > Check for updates) or with `SA_UPDATE_CHECK=0`. The check's answer is only
read; nothing is downloaded or installed by it. An update downloads and replaces only the project's source (never your disc, saves,
mods or settings) and only after you press Update; with git installed and a clean clone of the project it runs `git fetch` / `git pull`
against that clone's own `origin` instead. The "Release page" button opens the page in your browser.
The game itself (`sa`) makes no network request, except the RetroAchievements row above when you have switched it on and signed in, and multiplayer while you use it. The control channel listens on this computer only (a hidden test feature).

**Planned, not implemented:** installing a mod straight from a catalogue (the launcher fetching the mod's own file) is only a design (docs/MODS_SUBMIT.md). Today a catalogue entry links to the author's page and you download the file there.

Profiles (docs/SETTINGS.md) are files on your disk. They hold no paths, disc, saves or names; share them as you like.
Problem reports (docs/REPORTING.md) are made on your disk and sent only if you send them. A report holds the game's newest run
logs, the newest crash or freeze report, `sa.ini`, the build's logs, the launcher's newest five task logs, the checks and the
computer's names (CPU, GPU, operating system). The task logs are what the launcher's tools printed (`<data home>/logs/launcher/`,
the newest 20 are kept on your disk); in a report and in "Copy log" your home folder is `~`, your user name `<user>`, device
serials and ids `<device>`, and tokens and passwords `<redacted>`. Never in it: your disc, anything from it, mod files, your
saves unless you switch on "Include my saves". `MANIFEST.txt` in the zip lists every file.

## The Report a problem page

The launcher's Report a problem page (`docs/REPORTING.md`) makes a zip **on your device** from the parts you tick: game logs,
task logs, the newest crash report, device info, settings, the mods' names, screenshots and one recording you choose, your
saves (off unless you switch them on) and the words you type. It uploads nothing. The zip is scrubbed like every report
(your user name, home folder, the disc's path, device ids, tokens, passwords, e-mail addresses); screenshots and recordings are
put in as they are, so look at them first. **Share** hands the file to your system's share sheet, **Show in folder** opens its
folder, **Open the issue page** opens the project's GitHub issues in your browser (that is your browser's request, not the
launcher's), and **Copy a short summary** puts one line (version, system, GPU and driver, last error) on the clipboard.

## Debug captures and device reports

A debug capture (the Debug button, F2 > Support > Bug capture > Save a debug capture; `docs/DEBUGGING.md`) makes a zip **on your device** and
sends nothing: you decide whether to share it, with the system's share sheet or by copying the file. It contains the frames
around the moment (what was on the screen, HUD and menus included), `state.txt` (position, settings that differ from the
defaults, the mods' names, the log's end), the game's run log, `sa.ini` without the disc's path and multiplayer's join codes, address and name, and `device.json`: the
phone's make, model, SoC, Android version, CPU, memory, display, battery level and thermal zone temperatures, and the GPU and
its driver with what it supports. It never contains the disc image or anything from it, the recompiled code, mod files,
saves, serial numbers, IMEI, accounts, MAC or IP addresses, or the phone's name. Every text is scrubbed the same way as
`tools/bugreport.py`: your user name, your home folder, the disc image's path, file locations of the phone (`/storage/...`,
`content://...`), and e-mail addresses are replaced. `MANIFEST.txt` in the zip lists what is in it. The screenshots can show
whatever was on the screen: look at them before you share.
