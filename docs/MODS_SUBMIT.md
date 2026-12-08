# Submitting a mod to the community catalog

The project does not host mods. A separate **catalog** lists them: one small manifest per mod that says who made it, what it
replaces, which API and game build it needs, and where to download it with its SHA-256. The mod's files stay where the author
keeps them. This page covers the catalog design and the submission rules.

> The catalog is a design. The checks in "What CI checks" are specified here; the in-game Browse feature is **not
> implemented** (see "Planned" at the end). The rest of the mod support works without it. You can
> always install a mod by hand ([MODS_QUICKSTART.md](MODS_QUICKSTART.md)).

## What you submit

A manifest file (`<id>.manifest.json`) that validates against [mod-catalog/manifest.schema.json](mod-catalog/manifest.schema.json)
(an example with obviously fake data: [mod-catalog/example.manifest.json](mod-catalog/example.manifest.json)), and a README
the manifest links to. The fields:

| Field | Meaning |
|---|---|
| `id` | stable lowercase id (`a-z`, `0-9`, `-`), never reused for another mod |
| `name`, `author`, `version` | what a person sees; `version` goes up with every release |
| `license` | an SPDX identifier, or `custom` with the text in the download |
| `category` | one of the Mod Manager's: Vehicles, Weapons, Peds / Skins, Maps / World, Audio, Scripts / CLEO, UI / Textures, Other |
| `download.url`, `download.sha256`, `download.size` | a direct https link to a `.zip`, its SHA-256 and size in bytes |
| `replaces` | what it replaces or adds (`vehicle` `infernus`, `data` `handling.cfg`, `script` `new` ...), so conflicts show before install |
| `game_api` | the `game.api` version its scripts need ([MODS.md](MODS.md) "Scripts"); `0.0` without scripts |
| `game_build` | the release or commit you tried it on |
| `permissions`, `requires`, `conflicts` | optional: `cleo_globals` / `native_any`, other catalog ids |
| `readme`, `source` | links; `source` is expected for a Lua mod |

The README says what the mod does, how to use it, what it replaces, what it needs, how you tested it and the license. If it
is a port of a PC mod, it names the original and its author and says the author agrees or the license allows it
([MODS_PORTING.md](MODS_PORTING.md)).

## What may not be in a mod

- No game files, nothing extracted from the disc, no Rockstar assets (models, textures, sounds, text, scripts), no
  screenshots of the game inside the download.
- No `.asi`, `.dll`, `.exe`, `.cleo` or other native code.
- Nothing you do not have the right to share. If the license of a PC original does not allow redistribution, do not submit it.

## What CI checks

Every submission is checked by the same steps, on a clean machine, without anyone's game data:

1. **Manifest schema**: the file validates, `id` is unused (or is an update of your own mod), the links are https.
2. **Download and hash**: the file at `download.url` has the given `sha256` and `size`, and stays under the size limits of
   the installer ([MODS.md](MODS.md) "Install a mod").
3. **Rejected content**: no `.asi` / `.dll` / `.exe` / `.cleo`, no archive that escapes its folder (absolute paths, `..`,
   links), and nothing derived from the game: no disc-image fragments, no game executables, no extracted archives of the
   game's own files or file names and sizes that match the disc's own data bit for bit.
4. **Installer, headless**: the archive is installed with `python3 tools/mods.py install` into an empty mods folder, the same
   layout step the game's installer uses; the result must be one mod (or the pack the manifest says).
5. **`mods report` clean**: a hidden run loads the mod and `mods report MOD` has no file in an error state and no file the
   manifest does not list under `replaces` ("unsupported" and "planned" files are shown to the reviewer, not hidden).
6. **Scripts**: `lua list` shows the mod running with `errors=0` after the first frames, and the manifest's `game_api` equals
   the version the build reports (`game.api`) or is lower and the script does not use anything newer.
7. **Declared permissions** equal the permissions the files ask for.

A failure is reported on the submission with the step and the line. CI only needs the project's own build; the hidden runs do
not need the disc for steps 1-3.

## Review states

| State | Means |
|---|---|
| `community` | passed CI. No maintainer has played it. The default |
| `verified` on build X | a maintainer or trusted tester ran it in the game on the build X (a release tag or commit), saw it do what the README says, and the manifest records `review.verified_build` and the date |

A new release of the game does not remove `verified`, but the catalog shows the build next to it; a mod verified on an older
build is shown as such, and a failing report on a newer build moves it back to `community` until it is looked at again.

## Updates and takedown

- **Update**: submit a new manifest with a higher `version`, the new URL and hash. The `id` and author stay; a different
  author for an existing `id` is a new submission. Old versions stay in the history of the catalog.
- **Takedown by the author**: ask in the catalog's issues; the entry is removed in the next index. A download already on a
  player's disk stays theirs.
- **Takedown by others**: a rights holder's valid request, a license violation, a mod found to contain game data, native code
  or anything harmful: the entry is removed at once and the reason is recorded in the catalog history.
- **Dead links**: an entry whose URL fails its hash check twice in a row is marked unavailable and removed after 30 days.

## Planned: Browse in the game (not implemented)

This part is a plan. Nothing here exists in the game or the launcher today; the game itself makes no network request
([PRIVACY.md](PRIVACY.md)).

- A **Browse** page in the Mod Manager (and the launcher's Mods page) lists the catalog: name, author, category, what it
  replaces, review state, size, license.
- **Opt-in network fetch**: off by default. Turning it on lets the launcher fetch the catalog index (one small JSON file)
  with a plain `GET`, with no account, cookie or identifier. Turning it off again stops all requests.
- **Offline snapshot**: each release ships a snapshot of the index, so Browse works with the network off. It shows the date
  of the snapshot.
- **Hash-checked download through the existing installer**: choosing a mod downloads its file (only the https host the manifest
  names), checks `sha256` and `size`, and hands it to the same installer a dropped `.zip` goes through. A file whose hash does
  not match is deleted and reported.
- **No silent installs**: nothing is downloaded until you press Install, and a mod that asks for script access still shows the
  **Allow** step ([MODS.md](MODS.md) "Permissions"); nothing is allowed for you. Updates are offered, never applied by themselves.
- **Privacy line** (to be added to [PRIVACY.md](PRIVACY.md) with the feature): the index fetch and the downloads are plain
  requests to the catalog's host and the mod's host; those hosts see your IP address like any web server does; nothing about
  you, your game or your mods is sent.
