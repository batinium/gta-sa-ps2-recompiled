# Privacy

The game and the launcher run on your device and send nothing about you anywhere. The only requests are the desktop launcher's update check, the downloads of an update you start yourself, and, in the Android app, the build tools you choose to download:

| What | When | Where to | What is sent |
|---|---|---|---|
| the update check (launcher only) | at most once a day while the launcher starts; "Check now" on demand | `https://api.github.com/repos/<owner>/<repo>/releases/latest` (GitHub) | a plain `GET`: the URL above, the generic User-Agent `GTASARecompiled-update-check`, `Accept: application/vnd.github+json`. No cookies, no account, no identifier, no version, no machine details. GitHub sees your IP address as any web request shows it |
| the update check, "Latest main" channel (opt-in) | the same | `https://api.github.com/repos/<owner>/<repo>/commits/main` | the same plain `GET`, with `Accept: application/vnd.github.sha` (the answer is the newest commit's id) |
| an update you started (launcher only; the Update button) | only when you press Update | the release's source tarball `https://api.github.com/repos/<owner>/<repo>/tarball/<tag>`, which GitHub forwards to `codeload.github.com`, and the release's `.sha256` file when it has one (`github.com`) | plain `GET`s with the same generic User-Agent, no cookies, no account, no identifier, no version, no machine details. Only these GitHub hosts over https are accepted; anything else is refused |
| the build tools (Android app only) | only when you press **Download and build** on the Game pack step, after the screen has named the size and the server | `https://packages-cf.termux.dev/apt/termux-main/` (Termux's package server): its package list, then the compiler, linker and Python packages the list names, each checked against the list's SHA-256 | plain `GET`s with the User-Agent `Debian APT-HTTP/1.3` (a package client's; nothing about the app or the phone). No cookies, no account, no identifier. Nothing is uploaded: your disc and the code built from it stay on the phone. The server sees your IP address as any web request shows it |

Turn the check off in the launcher (Settings > Updates > Check for updates) or with `SA_UPDATE_CHECK=0`. The check's answer is only
read; nothing is downloaded or installed by it. An update downloads and replaces only the project's source (never your disc, saves,
mods or settings) and only after you press Update; with git installed and a clean clone of the project it runs `git fetch` / `git pull`
against that clone's own `origin` instead. The "Release page" button opens the page in your browser.
The game itself (`sa`) makes no network request. The control channel listens on this computer only (a hidden test feature).

**Planned, off by default, not implemented:** a mod catalog browser would fetch one small index file (and, when you press Install, the mod's file) with plain requests; it would stay off until you turn it on, and send nothing about you, your game or your mods. Design: docs/MODS_SUBMIT.md.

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

A debug capture (the Debug button, Settings > System > Advanced > Bug capture > Debug capture; `docs/DEBUGGING.md`) makes a zip **on your device** and
sends nothing: you decide whether to share it, with the system's share sheet or by copying the file. It contains the frames
around the moment (what was on the screen, HUD and menus included), `state.txt` (position, settings that differ from the
defaults, the mods' names, the log's end), the game's run log, `sa.ini` without the disc's path, and `device.json`: the
phone's make, model, SoC, Android version, CPU, memory, display, battery level and thermal zone temperatures, and the GPU and
its driver with what it supports. It never contains the disc image or anything from it, the recompiled code, mod files,
saves, serial numbers, IMEI, accounts, MAC or IP addresses, or the phone's name. Every text is scrubbed the same way as
`tools/bugreport.py`: your user name, your home folder, the disc image's path, file locations of the phone (`/storage/...`,
`content://...`), and e-mail addresses are replaced. `MANIFEST.txt` in the zip lists what is in it. The screenshots can show
whatever was on the screen: look at them before you share.
