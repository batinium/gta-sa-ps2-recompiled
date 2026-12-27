# Recording gameplay video

Press **Ctrl+Shift+F12** to start recording and again to stop (a new install; an old sa.ini with the Plain F-keys mode uses F12 alone, and *Tool keys* = Off has the Record video row in F5 > Tools). The video shows the game window as you see it - the game, the
HUD, the pause menu, the settings menu (F2), the trainer and other overlays - and has the game's sound as you hear it
(music, speech, effects, cutscene and movie sound, CLEO and sound-mod sounds). It is saved as an `.mp4` file (H.264
video, AAC sound) that plays in any video player, browser or editor and can be uploaded as it is.

Nothing is recorded until you press the key: there is no background recording and no instant replay, and while it is
off the game does no work for it at all.

## While recording

- A red dot with the time and the file size shows at the top of the screen. It is **not** in the video (Settings > General > Recording > Recording indicator turns it off).
- When it starts, a line under the dot says where the file goes; when the file is finished, a message at the top says
  `Recording saved: <file>` (errors and disk-space warnings show there too). These messages are never in a video, a
  screenshot or a bug capture, so the next recording does not show the last one's path either.
- Pausing the game, opening a menu or a loading screen: the recording goes on and shows what the window shows.
- Quitting the game while recording finishes the file properly. If the game crashes or is killed, the file is still
  playable up to the last 2 seconds before (it is written in fragments, macOS encoder; see "Encoders").

## Where the files go

`recordings/` in the game's data folder, named by date and time: `sa_20261122-153012.mp4`.

| System | Default folder |
|---|---|
| macOS | `~/Library/Application Support/GTASARecomp/SA/recordings/` |
| Windows | `%LOCALAPPDATA%\GTASARecomp\SA\recordings\` |
| Linux | the data folder's `recordings/` (see docs/LINUX.md) |

Set up from a release download, they are in `data/recordings/` of the data home, for example
`%LOCALAPPDATA%\GTASARecompiled\data\recordings\` ([The data home](LAUNCHER.md#the-data-home)).

Settings (F2) > General > Recording > Recordings folder shows the folder in use and the free space, and its button opens it.
Another folder: `record.dir=<folder>` in `sa.ini` (or `SA_RECORD_DIR=<folder>` for one run).

The game never deletes recordings. Limits:

- **Split files after** (off / 10 / 30 / 60 minutes; default off): a long recording goes on in `_part2`, `_part3` ...
  files of that length.
- **Disk space**: under 5 GB free a warning shows under the dot; under 2 GB recording stops by itself (the file is
  finished properly), and it does not start.

Sizes at the default settings (1080p, 30 fps, Normal): about 90 MB a minute, 5.4 GB an hour.

## Settings (F2 > General > Recording)

| Setting | sa.ini | Values | Environment |
|---|---|---|---|
| Start / stop recording | | button (same as the key); its help line shows the state | |
| Recordings folder | `record.dir` (text) | button: opens the folder | `SA_RECORD_DIR` |
| Frame rate | `record.fps` | 30 (default) / 60 | `SA_RECORD_FPS` |
| Resolution | `record.size` | Window size / 1080p (default) / 720p: the height, never more than the window's | `SA_RECORD_SIZE` |
| Quality | `record.quality` | Small / Normal (default, ~0.15 bit per pixel: 12 Mbit/s at 1080p30) / High | `SA_RECORD_QUALITY` |
| Recording indicator | `record.indicator` | on (default) / off | |
| Split files after | `record.max_minutes` | off (default) / 10 / 30 / 60 | `SA_RECORD_MAX_MINUTES` |
| Encoder | `record.encoder` | macOS: System (default) / ffmpeg; elsewhere: ffmpeg | `SA_RECORD_ENCODER` |

The key: Settings > Controls > Menu and tool keys > Record video (`controls.record_key`; unbound = off). With *Tool keys* = Chord (a new
install) the key is pressed with Ctrl+Shift: Ctrl+Shift+F12 (docs/CONTROLS.md "Tool keys").

## Encoders

- **macOS: the system's encoders** (AVFoundation: hardware H.264 through VideoToolbox, AAC through AudioToolbox).
  Nothing to install. The file is written in 2-second fragments, so a crash leaves a playable file.
- **Windows, Linux (and macOS when chosen): an installed `ffmpeg` program.** The game does not ship one. It is looked
  for on the PATH (on macOS also in Homebrew's `/opt/homebrew/bin` and `/usr/local/bin`), or set
  `SA_RECORD_FFMPEG=<path to ffmpeg>`. The picture goes to ffmpeg as raw frames (H.264 with libx264, the `veryfast`
  preset) into `<name>.video.mp4` and the sound into `<name>.audio.wav`; at the stop they are put together into
  `<name>.mp4` and the two parts are deleted. If that fails (or the game crashes) the two parts are kept: both play.
  When ffmpeg ends during a recording (a full disk, an ffmpeg without libx264), the recording stops at once, what there is becomes
  the `.mp4`, and the message at the top names the files and ffmpeg's own words; they are also in `<name>.ffmpeg.txt`.
  Without ffmpeg the key shows `Recording: no ffmpeg found` and nothing starts. The Encoder setting's help line says
  which ffmpeg was found.

Status: the macOS system encoder and the ffmpeg path on macOS are tested. The Windows and Linux builds use the same
ffmpeg path; on Windows and Linux (Vulkan / D3D11 renderers) the picture is copied back with
one GPU wait per video frame (the macOS Metal renderer copies without waiting), which costs more frame time.

## Privacy

Everything stays on your computer: the files are written to the folder above and nothing is uploaded or sent
anywhere. No microphone, camera or other input device is ever opened - the sound is the game's own output. The video
shows what the window shows, so anything you open over the game inside its window (the settings menu with its folder
paths, the trainer) is in it; the indicator and the start / stop messages are not.

## How it works

- **Picture**: once per video frame (on a fixed 1/30 or 1/60 s grid from the start), after the window's picture is
  drawn, the same picture and overlays are drawn again at the recording size into a target of their own (one small
  off-screen pass) and a copy to memory is queued with the frame's GPU work. A worker thread picks the copy up when the
  GPU has done it (a frame or two later; the game never waits for it), converts it and hands it to the encoder. If the
  encoder falls behind (more than 8 frames waiting), frames are skipped rather than slowing the game.
- **Sound**: the audio output hands each finished block (48 kHz stereo, after the volume) to a lock-free ring; the
  audio thread never waits. The worker places the sound on the same clock as the picture: sample n at n / 48000 s from
  the start, re-anchored to the clock when they drift apart by more than 60 ms (silence for a gap, a few samples cut
  for an excess). With no audio device (or the sound off), the track is silence of the same length.
- **Fast forward** (trainer) records the sped-up sound squeezed into real time like you hear it; the picture is real time.
- The master volume applies to the recording too: it records what you hear.

Measured on an Apple silicon Mac (Metal, 1280x896 window, 30 fps, system encoder), on a machine busy with other
work: the main thread spends 50-65 microseconds per video frame on it (the extra pass and the queued copy); the game's
frame rate with recording on and off was the same within the noise of that machine (3 rounds of 9 s each way); no
frames were skipped after the first second. The picture and sound line up within one video frame (the sync test below:
sound 17-22 ms ahead of the picture at 30 fps); the sound in the file matches what the audio output played (correlation
0.998 against a dump of the output). A game killed after 9 s of recording left a file that plays its first 8 s.

## Checking (developers)

`python3 tools/record_ffmpeg_check.py` runs the ffmpeg encoder without the game: sizes, names with spaces and quotes, a gap, an ffmpeg that
ends early, one that cannot join and one that does not start.

`tools/gamectl.py record start|stop|status|dir [folder]` drives it in an automated run: `start` answers `ok recording
<file>`, `stop` answers when the file is finished (`ok <file> seconds=.. frames=.. dropped=.. mb=..`), `status` shows
the size, frame count, skipped frames, queue, file size, the mean CPU time of a frame's grab, the folder and free space.

A/V sync: start the game with `SA_RECORD_SYNCTEST=1`; every 2 s from the start of a recording a white square shows for
100 ms in the top-left corner and a 1 kHz beep of 100 ms is put into the recording's sound (only there).
`python3 tools/record_sync.py <file.mp4>` finds both in the file (with ffmpeg) and prints the offset per pair.

`SA_RECORD_MIN_FREE_MB` / `SA_RECORD_WARN_FREE_MB` (2048 / 5120) move the disk-space limits (tests).
