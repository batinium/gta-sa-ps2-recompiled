# Disc

The only supported disc is **Grand Theft Auto: San Andreas, PlayStation 2, USA, v1.03**.

- Boot executable: `SYSTEM.CNF` names `cdrom0:\SLUS_209.46;1`; the ELF's SHA-1 must be
  `f5f1965481d93dc1ff9d25a09ccc3fab0bede3bf` (checked by `tools/sa_disc.py` and at start-up).
- The ELF is stripped; the function map in `game/sa/functions.csv` was recovered by analysis (Ghidra, tools/).
- Eight `.NM` code overlays on the disc are loaded at run time (`tools/sa_overlays.py`, `src/game/sa_overlays.h`).
- `python3 tools/sa_disc.py check <iso or chd>` verifies a disc image; nothing from the disc is stored in this repository.

## Making an image from your own disc

You need the original disc and a computer with a DVD drive (a USB DVD drive works; the PS2 disc is a DVD). Nothing here
is a download: the tools below are free programs you already know or your system has. The result must be one plain `.iso`
file of about 4.5 GB (it can be [made smaller](#a-compressed-image-chd) afterwards); the launcher checks it when you choose it ([Getting started](GETTING_STARTED.md)).

| System | How |
|---|---|
| Windows | In the launcher's **Disc** step, **Copy from a DVD drive**; or `python tools/rip_disc.py list`, then `python tools/rip_disc.py rip E: sa.iso` (E: is your drive). Free disc tools such as ImgBurn or AnyBurn also read a disc to an `.iso` file. |
| macOS | Unmount the disc without ejecting it (`diskutil unmount /Volumes/<name>`), find its device with `diskutil list` (a `/dev/diskN` of about 4.5 GB), then `sudo dd if=/dev/rdiskN of=sa.iso bs=2048`. Disk Utility's File > New Image > Image from the disc makes a `.cdr` that is a plain image: rename it to `.iso`. |
| Linux | `dd if=/dev/sr0 of=sa.iso bs=2048 status=progress` (your drive may be another device; `lsblk` lists it), or `ddrescue` for a scratched disc. |

A disc read that stops at a scratch is a bad copy: clean the disc and read it again. Check the result with
`python3 tools/sa_disc.py check sa.iso`. Only the USA v1.03 disc works. A `.bin` that is a plain image can be renamed to
`.iso`; `.cue`, raw 2352-byte `.bin`, `.cso` and archives must be converted first (the launcher says how when you
choose one). Never share the image.

## A compressed image (.chd)

The game, the launcher and the tools also read the disc as a `.chd`, the compressed format chdman and PCSX2 use. It holds exactly
the same disc in less space.

- **In the launcher** (computers): it asks once, after the first setup. Later: Settings > Your data > **Make the disc image smaller (CHD)**. It writes a `.chd` of about 2.9 GB next to
  your 4.5 GB `.iso`, reads all of it back against the `.iso`, and then uses it. It never deletes an `.iso` of yours: do that yourself when you
  want the space (one the launcher copied into its own data folder it offers to delete, and only deletes on your yes). If you install with RecompLauncher, keep the `.iso`: our entry there takes a `.chd` too, but only the `.iso` was tried. The same as a command:
  `GTASALauncher --compress-disc sa.iso --to sa.chd`.
- **On an Android phone or tablet**: the same entry, Settings > Your data > **Make the disc image smaller (CHD)** (and asked once after the
  first game pack is imported). The `.chd` goes into the app's own storage, so it needs about 3 GB free there; the screen says how much is
  missing. It takes a few minutes: keep the app open and the phone charging. The screen stays on; in the background the copy waits and goes
  on when you come back, and if the app is closed meanwhile the half-made file is removed. It is checked against the `.iso` sector by sector,
  then the app uses it. The `.iso` you picked stays where it is: delete it with your file manager to get the space back. You can also
  make the `.chd` on a computer and copy that over instead of the `.iso`. The GTA Stories apps take one too.
- **On an iPhone or iPad**: make the `.chd` on a computer and copy that over.
- **With chdman**: `chdman createdvd -i sa.iso -o sa.chd -hs 2048 -c zlib`. The block size (`-hs 2048`) and zlib matter: the game reads
  many small pieces, and bigger blocks or LZMA take more work to unpack. Files with chdman's own defaults, Zstandard, and the CD type
  (`createcd`) are read too; all were checked sector by sector against the disc (chdman 0.289).
- **Not read**: a `.chd` made with a parent (it only holds the changes to another file), and files from a chdman older than 2012.

How it works: `src/disc/iso_image.h` maps the file and looks at its first bytes, not its name. An `.iso` is read from the mapping as
before. For a `.chd`, `src/disc/chd_reader.cpp` unpacks the blocks asked for with libchdr (`third_party/libchdr`), one block at a time
whoever asks, and keeps the last 1 MB unpacked. The build's Python tools have a reader of their own, `tools/chd.py`, standard library
only. `python3 tools/launcher_disc_check.py` tests the writer and both readers on a small made-up disc.
