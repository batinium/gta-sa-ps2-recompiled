# GTA San Andreas Recompiled on a Mac

## Requirements

| | |
|---|---|
| Mac | Apple Silicon (M1 or later). Intel Macs are not supported: the game is built for arm64 only, and `tools/doctor.py` says so |
| macOS | 14.5 or later. The launcher app itself would start on macOS 13, but its first job is to build the game with Apple clang 17, which ships with Xcode 16.3 / Command Line Tools 16.3, and those need macOS 14.5. `LSMinimumSystemVersion` in the app says 14.5 |
| Command Line Tools | Apple's compiler, linker, `git` and `python3` (`xcode-select --install`, about 1 GB, no full Xcode needed) |
| Disk | 3 GB free is the least `tools/doctor.py` accepts (a finished build folder is about 2 GB); the disc image itself is 4.5 GB |
| Network | for the first build only: CMake and Ninja, the libraries (SDL3, Dear ImGui, zlib, FFmpeg, ...) and the shader compilers' sources. Not needed with an offline kit (below) |
| Your own disc | the PS2 San Andreas image, USA, v1.03. Nothing from the game is shipped or downloaded |

## First run

From a clone:

```sh
xcode-select --install          # once; a bare Mac has only stubs for git, python3 and clang
./start.sh                      # checks, builds the launcher, opens GTASALauncher.app
```

Releases carry no .dmg; if you made one yourself, drag `GTASALauncher.app` to Applications and open it. Either way the launcher walks through four steps
(folder, disc, build tools, game); the first build takes longer than later ones (a few minutes on an M-series Mac), later starts are
immediate. If the Command Line Tools are missing it opens Apple's installer for you; run the step again when that ends.

Everything the launcher makes lives in `~/Library/Application Support/GTASARecompiled` (the source copy, the build, saves,
settings, logs). Deleting that folder is the reset; the app itself holds no data. A small download cache (FFmpeg) also sits in
`~/Library/Caches/GTAStoriesRecomp` and can be deleted at any time.

## Gatekeeper and the quarantine flag

A copy of the app that was downloaded and is not signed with a Developer ID and notarized (every `-adhoc` dmg is that)
carries the quarantine flag, and macOS refuses it ("damaged", or "can't be opened because Apple cannot check it").
Pick one:

1. Control-click (right-click) the app, choose **Open**, then **Open** again. On macOS 15 and later, if the dialog has no
   Open button: try to open it once, then System Settings > Privacy & Security > scroll down > **Open Anyway**.
2. Or clear the flag in Terminal, once, after copying the app to Applications:

   ```sh
   xattr -dr com.apple.quarantine /Applications/GTASALauncher.app
   ```

An app built on the same Mac (`python3 tools/build.py --launcher`) was never downloaded and is not quarantined. The game
the launcher builds is compiled locally and is not affected either.

## Offline kit

`python3 tools/deps.py fetch` puts the libraries the build would download into `deps/` (a clone then builds without
network: `FETCHCONTENT_FULLY_DISCONNECTED`); the archives (FFmpeg, nlohmann/json) are checked against SHA-256 pins in
`tools/deps.py`, the git libraries are pinned by tag. `tools/package_mac.py --offline-deps` puts the same kit inside the app's
source. CMake, Ninja and the shader compilers' sources are still downloaded unless already there.

## Making the .dmg (release steps)

```sh
python3 tools/package_mac.py --dry-run                 # the steps, nothing done
python3 tools/package_mac.py [--offline-deps]          # build/release/GTASALauncher-<version>-adhoc.dmg + .sha256
```

It builds the launcher with its source, copies the app to a staging folder, signs it, runs `GTASALauncher --self-test` from
that copy (with a scratch data home), builds the dmg (the app and an Applications link) and writes the SHA-256 file.

With a paid Apple Developer account, from the environment (nothing is stored in the repository):

```sh
export SA_CODESIGN_IDENTITY="Developer ID Application: Your Name (TEAMID)"   # security find-identity -v -p codesigning
export SA_NOTARY_PROFILE=sa-notary                   # xcrun notarytool store-credentials sa-notary ...
python3 tools/package_mac.py
```

The identity signs with the hardened runtime and a secure timestamp (`SA_ENTITLEMENTS` names an entitlements plist if
one is ever needed; the launcher needs none). With the profile set it also submits the app and then the dmg to Apple's
notary service, waits, and staples the tickets. Without them the dmg is ad hoc signed and named `-adhoc`. The notarization
path has not been run yet (see `docs/RELEASING.md` for the whole release routine). Upload and publishing are always a manual step; before it, open the dmg on a Mac that
never built the project and check the first run above.

## Not supported

- Intel Macs and macOS older than 14.5.
- Dropping a disc image on the Dock icon (the app declares no `.iso` document type; drop it on the window instead).
