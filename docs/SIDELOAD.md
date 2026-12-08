# Getting the game onto a phone or tablet

The project ships no game and no game code. On a phone you need two things of your own: the app, and what your own disc
turns into. They travel differently on the two systems.

| | Android | iPhone / iPad |
|---|---|---|
| The app | an APK (no game code in it: it can be shared) | built by you on a Mac with Xcode |
| The game | a game pack made on a computer from your disc | inside the app you build (never shared) |
| Cost | none | none (free Apple ID, 7-day limit) or a paid developer membership |
| Details | `docs/ANDROID.md` | `docs/IOS.md` |

Both need the USA disc image (`SLUS_209.46`), which you dump from your own copy; see `docs/DISC.md`. Nothing here is
sold or hosted: nobody can hand you the game, only the tools.

## Android

Needs an arm64 phone with Vulkan 1.3: the app installs from Android 10, but most phones only have Vulkan 1.3 from Android 13
(most 2022+ phones); the app checks and says if yours can't (`docs/ANDROID.md` "Which Android versions", "Device support").
Only Snapdragon devices have been tested; phones with other chips may not work.

### The easy way: the launcher's Mobile page

You don't need a command line. Open the launcher, then the **Mobile** tab. It walks you through the steps one at a time, like
the first-run pages: numbered circles along the top turn green as you go, and one big button does the step you are on.
The page skips the steps that are already done, and you can go back to any of them. Pick **Android** at the top, then:

1. **Your computer.** **Set up the Android tools** asks you to accept Google's licence (there is a link to read it), then
   downloads Java and the Android tools into the program's own folder. Nothing is installed on the whole computer. (It is
   skipped when you already have the app and the pack.)
2. **Your disc.** Choose your own disc image; the pack is made from it.
3. **The app.** **Build the app**, or **Use a ready-made APK** (a file you downloaded: it skips the build and the wait).
4. **The game pack.** **Prepare the game pack.** This takes a while, once.
5. **Your phone.** The page shows the steps: tap Build number seven times (Settings > About phone), turn on USB debugging
   (Developer options), plug in a data cable, and tap Allow on the "Allow USB debugging?" question on the phone. Wireless
   debugging works too. If you have two phones plugged in, pick one.
6. **Install.** The page asks once, then installs the app and copies the pack.
7. **Ready.** **Open the app on the phone** starts it. Copy your disc image to the phone's Downloads folder before the first
   start: the app asks for it.

When a long step ends (the build, the pack), you come back to the same page, at the same step, with the result on it and the
next step ready. Every button that can't be used says why right under it. If a step fails, the message says what went wrong
and what to do; **Show details** has the exact commands and the log files. **Overview** (top right) shows everything on one
page instead. Sharing your own build with other people is in the Overview's folded part "Share your APK": it makes a signing
key for you (no password to type), asks you to back it up, and builds the release APK. Never share the key or the game pack.

The numbered steps below are the same thing by hand.


1. **Get the APK.** Either one somebody built and signed (a release page), or build your own on a computer:
   `python3 tools/android.py build` (debug key, enough for your own phone) or `build --release` (your own release key:
   `python3 tools/android.py keygen --auto` once; `docs/ANDROID.md` "A release APK to share"). A computer that has none of the
   tools yet: `python3 tools/android.py doctor` lists them, `python3 tools/android.py setup --accept-licenses` installs them.
2. **Allow installs from outside the store.** Copying the APK to the phone and opening it makes Android ask once: Settings
   > Apps > Special access > Install unknown apps, and allow the app you opened the file with (Files, a browser). If Play
   Protect warns that the app is unrecognised, that is because it is not from the store; choose Install anyway.
3. **Install it.** Either tap the APK in the phone's Files app, or with a cable and USB debugging on (Settings > About
   phone > tap Build number seven times > Developer options > USB debugging):
   `adb install -r GTASARecompiled-release.apk` (or `python3 tools/android.py install`, which also takes `--release`).
   An APK signed with another key cannot replace an installed one: uninstall first (that deletes its saves).
4. **Make the game pack on a computer**, from your own disc: `python3 tools/android.py pack --recompile-if-needed
   /path/to/sa.iso`. It writes `GTASARecompiled-pack.sapack`. The pack holds code recompiled from your disc: keep it to
   yourself, never share or upload it. It must come from the same source version as the app (the app checks).
5. **Copy the pack and your disc image to the phone** (USB file transfer into Downloads is fine; or `python3
   tools/android.py push-pack`, which checks the phone has room and makes the app's folder; afterwards `push-pack --remove`
   deletes the copy on the phone's storage, the app keeps its own).
6. **Open the app.** It starts in the launcher: Setup asks for your disc image (the app checks it is the USA disc) and then
   for the game pack (**Choose the pack**, the `.sapack`); a pack the launcher finds in the app's folder is imported by
   itself. Then Play. (The launcher is the same program as the desktop's: `docs/LAUNCHER.md`.)

## iPhone and iPad

There is no installable file to download: iOS only runs code signed with the app, and the game code is inside the app, so
the app is made on your own Mac, for your own devices.

### The easy way: the launcher's Mobile page

On a Mac, open the launcher, the **Mobile** tab, and pick **iPhone / iPad** at the top. It walks you through seven steps (the
page opens at the first one that is not done yet):

1. **Your Mac.** Needs Xcode (from the App Store; open it once) and its command line tools. Developer Mode is explained here: you
   turn it on later, on the device.
2. **Your Apple ID.** Add it in Xcode > Settings > Accounts; the free one works. If the app has no provisioning profile yet, the
   page offers to create it, and asks first, because that registers the app and your device with your Apple ID's team.
3. **Your iPhone / iPad.** Connect it, unlock it, tap Trust. Only real devices are listed, never simulators.
4. **Build the app.** **Optimised** is the default and the one to play with; **Quick** builds much faster for trying changes and
   makes a slightly slower game. The first build takes a while. It needs the game's code made from your disc (the launcher's
   Setup does that); the page says so if it isn't.
5. **Install** puts the app on the device and opens it.
6. **Your disc.** The disc is not in the app: you choose it on the device, in the app's own file picker (Files, iCloud Drive, a
   USB drive). An advanced fold copies it over the cable instead: that takes a while, and if you stop it, a half-copied file
   stays on the device until you copy it again or delete it.
7. **Ready.** Once, on the device: Settings > General > VPN & Device Management > your Apple ID > Trust; Developer Mode on. With a
   free Apple ID the app stops opening after 7 days: come back, build and install again.

When the build or the install ends you come back to the page, at the same step, with the result and the next step ready. The
numbered steps below are the same thing by hand.

1. A Mac with Apple silicon and **Xcode** (27.2 tested, with the iOS platform), CMake 3.21+, Ninja, Python 3. Sign in with
   your **Apple ID** in Xcode > Settings > Accounts. The free account works.
2. Connect the device, unlock it and trust the Mac. On the device, Settings > Privacy & Security > **Developer Mode** on
   (restarts it).
3. In the repository: `python3 tools/ios.py setup`, then `python3 tools/ios.py setup --provision`. It tells you what is
   missing.
4. Recompile from your disc (`python3 tools/build.py --game sa --recompile /path/to/sa.iso`), then
   `python3 tools/ios.py build` (the first build takes longer than later ones) and `python3 tools/ios.py install`.
5. On the device, once: Settings > General > **VPN & Device Management** > your Apple ID > Trust. Open the app and pick
   your disc image (or `python3 tools/ios.py push-disc sa.iso`).
6. **Free Apple ID: the app stops opening after 7 days.** Build and install again (saves stay). The free account allows
   three apps at once and lacks the increased-memory entitlement; a paid membership signs for a year and has it
   (`docs/IOS.md` "Free Apple ID or paid membership").

Third-party re-signing tools cannot help, and there is no `.ipa` export on purpose: an `.ipa` would carry code recompiled
from a disc.
