# Debugging: capture and share what a tester's phone knows

For testers. A game that misbehaves on a phone, an iPad or a computer can save everything a developer needs into **one
zip**, on the device, and hand it over with the system's own share sheet. Nothing is uploaded by the game
(`docs/PRIVACY.md`). The developers do not own every GPU: a Mali, PowerVR, Xclipse or another Adreno driver is debugged from
what these files say, so please attach them.

## The Debug capture (Android, iOS, computers)

1. **Switch the button on once:** Settings (the gear in the top row of the touch controls, or F2) > **Support** > **Bug
   capture** > **Debug button**. A small bug button appears in the top corner of the touch controls (the left; the right
   when the controls are left-handed), under the weapon button. It is hidden otherwise.
2. **When the problem is on the screen, tap it.** The same is in the settings: Support > Bug capture > Debug capture > **Capture now**.
   (A keyboard has the bug capture key, Ctrl+Shift+F9 on a new install; on a computer `debugcap now` over the control channel does the same.)
3. A toast says it is saving; a moment later a window says **Debug capture saved** with the file's name and its size.
   - Phone / iPad: **Share** opens the system's share sheet (messages, mail, Drive, Nearby Share, AirDrop, Files...).
   - Computer: **Show in folder** opens the folder and puts the zip's path on the clipboard.
4. Send the zip to whoever asked for it, with a line on what you did and what you saw.

Settings > Support > Bug capture > Debug capture > **Share the last debug capture** shares the newest zip again. The zips are kept in the
`captures` folder next to `sa.ini` (Android: the app's `files/captures`, iOS: the app's Documents folder, `captures`); the
newest five are kept.

### What is in the zip

| File | What |
|---|---|
| `MANIFEST.txt` | what is in it and what is not |
| `frame_NNN.png`, `frames.txt` | the screen as it was just before the tap (about 12 frames) and just after (24), HUD and menus included; `frames.txt` says which is which |
| `state.txt` | position, area, time of day, pools and heap, timing, mods, CLEO / Lua, settings that differ from the defaults, the SA_ / PS2X_ environment, build, the device report, the log's end |
| `device.json` | the device report (below) |
| `log.txt`, `run-log.txt` | the last 4000 log lines of this run and the end of the run log file |
| `marker.txt` | the time of the tap and, when a screen recording was running (`docs/RECORDING.md`), how far into it the moment is |
| `sa.ini` | the settings file, without the disc's path |
| `launcher/` (Android) | `last_failure.txt`, `launch_state.txt`, `driver_fallback.txt`: what the launcher knows about the last start |

There is no rolling video: the "last seconds" are the frames of the ring (a fraction of a second) plus the log. Start a
recording (F2 > General > Recording) before you try to reproduce something slow; `marker.txt` then tells where to look.

The zip is made by the game (C++, `src/debug/bundle.cpp`) because phones have no Python; its scrubbing is the same as
`tools/bugreport.py` and `python3 tools/debug_bundle_check.py` holds the two to the same bytes. Your user name, home folder,
the disc image's path, `/storage/...` and `content://...` locations and e-mail addresses are replaced; the disc, programs
(`.so`, `.exe`...), saves and caches are never put in. Look at the pictures before you send them: they show what was on the
screen. At most 64 MB (the pictures are left out first).

## The device report

`device.json` is also written next to every crash / freeze report and bug capture, and its text form is at the top of
**every game log** (`logs/game-*.log`). It has no serial number, IMEI, account, MAC / IP address or user name (only an
allow-list of system properties is read; the text is scrubbed too). It holds:

- **build:** version, commit, build type, platform, CPU architecture.
- **system:** make, model, device, board, SoC (`ro.soc.manufacturer` / `ro.soc.model`), Android release and API level, security
  patch, build id and fingerprint, ABIs, the names of the GL and Vulkan drivers (`ro.hardware.egl`, `ro.hardware.vulkan`). On
  iOS / macOS the hardware model and OS version. A GL renderer string is not part of it: the game draws with Vulkan (Metal
  on a Mac, D3D11 on Windows) and opens no GL context.
- **cpu / memory / display / power:** logical cores, the core types (ARM implementer and part, e.g. `Cortex-X925 (0x41:0xd85)
  x1`), each core's top clock, RAM and what is available, window size, refresh rate, battery level, health and temperature,
  thermal zone names and temperatures.
- **graphics.vulkan:** the device (name, vendor, device id, type, API version, driver version raw and decoded, `driverID`,
  `driverName`, `driverInfo`, conformance), the **features** (core, 1.1, 1.2, 1.3, push descriptors), the **limits** that differ
  between drivers, the memory **heaps and types**, the queue families, the optimal-tiling support of the formats the game
  uses, the instance and device **extensions** (all of them, and which are enabled), the window surface (image counts,
  transforms, formats, present modes), what the renderer chose (push descriptors, depth clamp, dual-source blending...), what
  it works around, and the custom GPU driver in use.
- **gpu_events:** what went wrong in the graphics, newest last, with counts: `device_lost` (VK_ERROR_DEVICE_LOST and where),
  `swapchain` (the failed call, the size, the format), `shader` (the pipeline's name and the SPIR-V that was refused),
  `pipeline` (the pipeline's name and its state: formats, topology, blending, shader sizes), `vulkan_error`.

When the graphics cannot start or the device is lost the game shows the reason and writes `last_failure.txt` and `device.json`
in the logs folder; the launcher offers the report (Settings > Device).

## Vulkan below 1.3 (computers)

A card without Vulkan 1.3 is drawn with through render passes and the Vulkan 1.0 barriers (`src/rhi/vulkan/legacy_vk.h`); the log says
`[rhi] Vulkan 1.2: render passes in place of dynamic rendering`. `SA_VK_LEGACY=1` takes that path on any card, to compare: the same
draws must give the same picture (`tools/vk_legacy_check.py`). Not on Android, which needs 1.3.

## Android: more

- The log as it happens: `python3 tools/android.py log` (needs USB debugging), or the files `files/logs/game.log`,
  `last_failure.txt` and `device.json` of the app.
- Environment switches without a computer: a `files/env.txt` in the app's folder (one `NAME=value` a line), for example
  `SA_GPU_DRIVER_OFF=1` (the system GPU driver whatever is chosen), `SA_VK_PUSH_DESCRIPTOR=0` (the descriptor-set path, the default with Intel's Windows driver; `=1` pushes there too), `SA_VK_PUSH_ALL=1` (every push writes every binding, as always done with Intel's Windows driver),
  `SA_PIPE_LOG=1` (log every pipeline made).
- A custom GPU driver that breaks the game is dropped by the launcher by itself and marked "failed last time"; see
  `docs/ANDROID.md` "Custom GPU driver".

## iOS and iPadOS

The Debug button and the settings rows are the same C++ as everywhere. **Share** opens the share sheet (a popover on an
iPad). The files are in the app's Documents folder: `captures/`, `logs/game.log`, `logs/device.json`. They can also be
fetched with Finder (File Sharing) when the app's Info.plist allows it (`docs/IOS.md`).

## The launcher's Report page (phone and computer)

The Debug button above makes a capture of one moment. For everything else (logs, screenshots, a recording, your own words) the
launcher has **Report a problem** (the Report tab on a phone, `docs/REPORTING.md`): you tick what goes in, **Make the report**
builds one scrubbed zip on the device (C++, `src/debug/bundle.cpp`) and **Share** opens the share sheet. The same page offers
the project's issue page and a short summary to paste. Nothing is uploaded.

## On a computer

The bug capture key (Ctrl+Shift+F9 on a new install, plain F9 in the old Plain F-keys mode) is the bug capture (`docs/CONTROLS.md`, `docs/REPORTING.md`); the Debug capture makes the zip of it. For the whole
picture (the newest run logs, the build's logs, `doctor`) use the launcher's **Make a report** (`tools/report.py`).

## For developers

- `python3 tools/debug_bundle_check.py` - the C++ scrubber and zip against `tools/bugreport.py`, byte for byte.
- `python3 tools/debug_platform_check.py` - the device report's Vulkan table against a made-up Mali driver (JSON valid,
  the fields a debugger needs), and syntax checks of the share and report code for the Android NDK, the iOS simulator SDK
  and this computer.
- `python3 tools/android.py device-check` - the driver-package import and the Device check's rules on the JVM.
- `python3 tools/touch_check.py` - the Debug button's place on every screen and its touch behaviour.
- Hidden run: `tools/gamectl.py debugcap now` (answered with the zip's path), `touch down 1 @debug` / `touch up 1 @debug`
  (taps the button when it is on), `debugcap status`, `debugcap share` (a hidden run opens nothing).

### AddressSanitizer build (memory bugs, computers)

`SA_SANITIZE=address SA_BUILD_DIR=build/asan python3 tools/build.py --quick` builds the game with AddressSanitizer in its
own build folder (`build/asan/sa`; the played build is not touched). The host code is instrumented: `src/` (the game
layer, platform, RHI, renderer, Dear ImGui) and the runtime (`ps2_runtime`, `ps2_iop`). The generated game code is not:
it stays fast to build and its memory is the guest's RAM. The game runs at a lower frame rate. Useful options:
`ASAN_OPTIONS=halt_on_error=1:detect_container_overflow=0:log_path=build/logs/asan` (container-overflow is off because
uninstrumented code that touches a `std::vector` gives false reports in a mixed build). A tree set up with the variable
goes back to a plain build when it is built without it. Desktop clang only (not MSVC, not Android).

### Memory soak and render-time check (hidden runs, computers)

Both tools boot the game hidden on a scratch copy of the data (no mods, no recordings), with the binary copied and signed
ad hoc; the build folder and its `sa.ini` are never touched. They wait for a game slot (`tools/slots.py --status`) and run
one game at a time.
Hidden runs (`PS2X_HIDDEN=1`) are silent by default: the audio goes to the virtual output device (`PS2X_AUDIO_SIM`, no host
device opened). `PS2X_AUDIO_REAL=1` opens the real device in a hidden run.

- `python3 tools/mem_soak.py --minutes 30 --model-memory-auto 1 --out DIR` - the soak test. It teleports between far-apart map
  points every 45 s (`--hop`), puts the player in a car on every other hop, and reads the heap free, the streaming used /
  budget (`limits`), the model memory in use (`drawdist`), the process RSS (`ps`), fps, `game_ms` and `worker_ms`: cheap
  readings every 10 s (`--fine`, `fine.csv`), the full set every 60 s (`--sample`, `soak.csv`). `summary.txt` / `summary.json`
  give start, end, min, max and the slope per minute of each column (all run, and the last half). Exit code 1 when the game
  dies, when RSS or the streaming total keeps growing over the last half (`--max-rss-slope` 5 MB/min,
  `--max-stream-slope` 0.5 MB/min) or when less than `--min-heap-free` (1 MB) of the heap is free at the end.
  `--model-memory-auto 0|1` sets Graphics > Advanced > Grow model memory when needed; `--binary PATH` picks the build.
  The soak takes 30 minutes: start it in the background. A foreground shell call is killed after 10 minutes; the tool then
  tells the game to quit, which ends the game with exit code 0 and `Game thread returned` in its log (the tool reports
  "the soak itself was interrupted" for that). A game that really ends by itself exits with code 1 and a crash report.
  A filling heap is expected for the first minutes (the streaming budget fills as the world loads); read the second half.
  The slope check uses the process footprint (`footprint -p`, macOS), not RSS: RSS also counts the clean pages of the
  memory-mapped disc image, which grow as the game reads new sectors and which the system takes back under pressure.
  `PS2X_MEM_STATS=1` makes the game log a `[mem]` line every 10 s (footprint, malloc heap, GPU memory the driver holds,
  texture / mesh bytes the renderer keeps; with `PS2X_HW_UPSTATS=1` the cache counts too). For small devices
  `SA_TEX_CAP_MB` / `SA_MESH_CAP_MB` cap the renderer's texture and mesh caches by size (default: off on a computer, the counts of 3000
  textures / 12000 meshes only; on a phone a share of what the system lets the app hold, `src/platform/memory.h`) and `SA_MALLOC_RELIEF_SEC=<n>` (macOS / iOS) hands free malloc pages back every n seconds.
- `python3 tools/perf_check.py --update-baseline` measures five fixed scenes (Grove by day, downtown, a fast drive, the
  Four Dragons casino, countryside; definitions of `tools/native_survey.py`) at fixed settings and writes
  `tests/perf_check/baseline_<host>.json`; `python3 tools/perf_check.py` measures again and exits 1 when `game_fps` fell or
  `game_ms` / `worker_ms` rose by more than `--tolerance` (15 %) and by more than 8 fps / 0.5 ms. Each number is the
  median of ten one-second readings; a scene that looks slower is measured again (`--retries 2`) and the best median counts;
  a noisy baseline scene (wide p10..p90 spread) gets a wider tolerance, up to twice the setting. Exit codes: 0 fine, 1
  regression, 2 the game died, 3 inconclusive (a slow scene while the load average was above `--max-load`, cores / 3: other
  jobs were running). Baselines belong to one machine and one set of settings: create and update them on a quiet machine,
  after a deliberate change. The driving scene varies most (the car goes where it goes); `--scenes a,b` runs a subset.
- `python3 tests/soak/test_logic.py` - the slope and tolerance arithmetic of both tools, no game needed.

### Draw IDs with a capture (opt-in)

On a computer, start the game with `PS2X_F9_DRAW_IDS=1` to include `draw_ids.csv` in the next bug capture. This records
scalar renderer candidates from one eligible, stamped 3D executor frame started after the press. It can be an intermediate
frame and is not paired with a captured picture. The file gives the request and frame timestamps, candidate and dropped counts, and up to 8192 rows.
Native rows include the mesh and texture keys, depth, alpha and blend state, and constant rows 12–14. GS rows have no
native mesh key or position. The rows precede final diagnostic skips and do not show upstream culling. The RHI raster
cull mode is none. The frame must start within 250 ms and finish within 500 ms of the request. If no matching frame completes
in that window, the file says it is unavailable. Leave the
switch unset for ordinary play.

### Single-frame faults (hidden runs and play, computers)

`SA_FRAMEWATCH=<folder>` (an existing folder) makes the game compare every picture with the one before and the one after it. The log gets
a line for each frame that differs from both neighbours over a sixth of the view while those agree (a black frame), for each frame that
lacks a mod model part both neighbours draw, and for each frame with a vertex on the plane through the eye; every 1000 frames the totals,
with the alpha tests the mod models were drawn with. The first 40 of each kind are written out: three pictures (`.ppm`) and a `.txt` with
what the frame drew that the one before did not (state, matrices, how much of the view its triangles cover). It reads every picture back:
a few percent slower. The line says how near and how large the missing parts are; `SA_FRAMEWATCH_ALL=1` watches the disc's own models too. Fires and explosions change the light of the whole view from frame to frame and are counted too: look at the pictures.

`cutcheck` (control command), during a cutscene: how many actors and things it has and which of their parts have a matrix that cannot be one
(not a number, or not of length 1). Such a part is a flat wedge across the whole scene, or missing. Faster and surer than looking for it in pictures.
