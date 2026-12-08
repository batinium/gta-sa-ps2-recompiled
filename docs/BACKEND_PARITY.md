# Backend parity: the same frames through every renderer

The game draws through one render hardware interface (`src/rhi/rhi.h`) with one backend per graphics API: Metal
(macOS), Vulkan (Android, Linux, Windows opt-in, macOS through MoltenVK for testing) and D3D11 (Windows). The GS
renderer, its shaders (one HLSL source, compiled to DXBC, SPIR-V and MSL) and the presenter are shared, so the
backends should give the same picture. `tools/backend_parity.py` checks that they do: it draws the same scenes with
each backend in hidden runs and compares the screenshots pixel by pixel.

## What it does

Each backend run is its own hidden, silent game (`PS2X_HIDDEN=1`, `PS2X_AUDIO_SIM=1`, its own control port, a scratch
copy of the executable and of the data folder without mods, recordings or backups; the same fixed `sa.ini` for every
run: no vsync, no frame cap, no frame interpolation, defaults otherwise) started with `SA_RHI=<backend>`. The tool
checks the `[present] <backend> on <adapter>` line of the game's log, so a run that fell back to another backend is an
error, not a silent pass.

Per scene: teleport, clock frozen, fixed weather, no traffic or pedestrians, then a fixed camera (script commands
`015F` / `0160`) or the game's own camera, then two screenshots 0.7 s apart at the hidden window's size (1280x896,
`PS2X_CAPTURE_SIZE`). The scenes:

| scene | covers |
|---|---|
| `day_street` | City Hall plaza at noon: opaque world, alpha-tested trees, sky, distance fog, HUD |
| `night_lights` | Las Venturas strip at 23:00: neon, coronas, additive blending |
| `water_sea` | above Verona Beach looking out to sea: water, horizon fog |
| `foliage` | Angel Pine at noon: alpha-tested foliage, mip selection |
| `vehicle_glass` | an Infernus close up at 17:00: car paint, reflections, transparent windows |
| `hud_menu` | the game's pause menu over the world: 2D sprites, text |
| `imgui_menu` | the settings overlay (Dear ImGui through the backend) |
| `hud_street` | on foot, the game camera, HUD (not in the default set) |

The first backend in `--backends` is the reference. For every other run and scene the report gives: mean absolute
error (0..255, all channels), max error, % of pixels whose largest channel differs by more than `pixel_delta`, PSNR,
SSIM (luma, 8x8 windows), the mean colour shift per channel, and **backend-only %**: the differing pixels that do not
move between the two shots of the reference run (clouds, water and flags move between shots and between runs, so they
are left out). A backend named twice (`metal,metal`) is the run-to-run noise floor of the same backend.

Verdicts against `tools/backend_parity_thresholds.json` (a default and per-scene limits): **PASS** within the limits;
**NOISE** over a limit but within `noise_margin` x the measured noise; **DIFF** a backend difference to look at. The
tool exits 1 when a scene has a DIFF or could not be captured.

Output in `--out`: `report.md`, `report.json`, the game logs, and per scene `<run>_0.png`, `<run>_1.png`,
`<run>_sbs.png` (reference | run | error x4) and `<run>_diff.png` (error x4; magenta = over `pixel_delta` and not
moving). These are screenshots of the game: never commit them, never post them publicly.

## Running it

Python 3 with numpy and Pillow; no network. A data folder with `cache/` and a save in `mc0/` (the launcher's data
folder; it is copied, never written) and the disc image.

### macOS (Metal against Vulkan through MoltenVK)

The macOS build leaves Vulkan out by default. Build it in once (the CMake cache keeps it; the Vulkan headers, volk and
VulkanMemoryAllocator are fetched like any other dependency, or taken from `deps/`):

    SA_RHI_VULKAN=1 python3 tools/build.py --quick

Vulkan needs a driver. Nothing is installed by the tool; `--list` shows what it finds on this Mac (the Android SDK's
emulator ships MoltenVK, Mesa's KosmicKrisp and lavapipe in `~/Library/Android/sdk/emulator/lib64/vulkan`):

    python3 tools/backend_parity.py --list
    python3 tools/backend_parity.py --exe build/sa --iso build/iso/sa_usa_v103.iso --data <data folder> \
        --out build/parity --backends metal,metal,vulkan@moltenvk,vulkan@kosmickrisp

`vulkan@moltenvk[:PATH]` loads MoltenVK directly (no loader); `vulkan@kosmickrisp`, `vulkan@lavapipe` and
`vulkan@icd:JSON[:LOADER_DIR]` go through a Vulkan loader with that ICD. Two Vulkan-on-Metal drivers from different
projects help to tell our Vulkan backend's differences (both drivers show them) from one driver's translation quirks
(only one shows them). lavapipe draws on the CPU: very slow, but a conformant reference.

About 3-4 minutes a run (boot, then about 25 s a scene); a boot that hangs on the loading screen is retried once on a fresh data copy, `--resume` skips runs whose pictures exist. Hidden runs wait for a free game slot (`tools/slots.py`).

### Windows (D3D11 against Vulkan, e.g. on an RTX PC)

Build with the Vulkan backend next to D3D11 (the shader compiler for SPIR-V is built from pinned sources the first
time, as on macOS):

    set SA_RHI_VULKAN=1
    python tools\build.py

then

    python tools\backend_parity.py --exe build\sa.exe --iso <disc image> --data <data folder> ^
        --out build\parity --backends d3d11,d3d11,vulkan --zip

`vulkan` uses the system's Vulkan loader and the GPU's driver. `--zip` writes `parity-<host>-<date>.zip` (report,
logs, pictures) into `--out`; send that file. To compare with a Mac run, unpack both and

    python3 tools/backend_parity.py --compare <mac folder>=metal <pc folder>=d3d11 --out build/parity_cross

(`FOLDER=TAG` picks the run in a folder; the default is that folder's reference run). Different machines also differ
by GPU and driver, so read a cross-machine report next to the same-machine ones.

### Linux and Android

Linux builds Vulkan only: `--backends vulkan,vulkan` gives the noise floor and checks the tool; with lavapipe
installed (`mesa-vulkan-drivers`) `vulkan,vulkan@icd:/usr/share/vulkan/icd.d/lvp_icd.x86_64.json:/usr/lib/x86_64-linux-gnu`
compares the GPU's driver with Mesa's CPU renderer. Android has no hidden desktop runs; compare a phone with a desktop
by its screenshots (the control channel's `screenshot` over `adb forward`) and `--compare`.

### Options

`--scenes a,b` (see `--list`), `--size WxH`, `--shots N` (2+ for the motion mask), `--gap S`, `--env K=V` (for every
run, e.g. `PS2X_HW_MSAA=4` to compare the MSAA resolve), `--port` (default 49720), `--keep` (scratch folder),
`--thresholds FILE`, `--zip`, `--selftest` (metrics and report on made-up pictures, no game).

## Reading the report

- A DIFF with a mean colour shift on all channels and SSIM near 1: a colour-space or blending-precision difference
  (sRGB views, unorm rounding, dual-source blending turned off).
- A DIFF in a box around edges only: rasterisation or MSAA resolve (compare with `--env PS2X_HW_MSAA=1`).
- Differences in distant fog or the sky: depth precision or depth clamping (`depthClip`).
- Thin geometry (wires, fences, lamp posts) present in one and missing in the other: line / point primitives or alpha
  test thresholds.
- Large changed areas that also change between the two shots of one run: motion, not the backend; the motion mask
  takes them out of backend-only %.

## Results (macOS, Apple M5 Pro, 2026-11-29)

Default settings (MSAA off, render scale 2, anisotropic 2x), seven scenes, reference Metal:

| run | result |
|---|---|
| Metal again (noise floor) | mean abs 0.00-0.58, SSIM >= 0.987; `vehicle_glass` 2.16 / 0.930 (the car is placed a little differently each run) |
| Vulkan through MoltenVK 1.4.0 | PASS on every scene, at or below the noise floor: mean abs 0.00-0.36, SSIM >= 0.994; pause menu max error 2 |
| Vulkan through MoltenVK, MSAA 4x + anisotropic 16x (`--env PS2X_HW_MSAA=4 --env PS2X_HW_ANISO=16`) | PASS: day 0.12 / 0.9985, foliage 0.21 / 0.9955, settings overlay 0.51 / 0.9879 (CJ's idle animation) |
| Vulkan through Mesa KosmicKrisp (sdk-1.4.335) | DIFF on every 3D scene: the world 8-15 levels brighter on all channels (mean abs 9.2-15.6, 10-40 % of pixels), HUD weapon icon, clock and health bar missing, money faint; the pause menu identical. The same with `PS2X_NO_DUAL_SOURCE=1` and with `SA_VK_PUSH_DESCRIPTOR=0`. Open: a KosmicKrisp bug, or a use of Vulkan that MoltenVK tolerates and the specification does not promise (no validation layer was available to tell) |

So Metal and Vulkan draw the same picture on these scenes; D3D11 has not been compared yet (Windows run above).
Before this harness the Vulkan backend did not start on macOS at all (SDL refused a window with both the Metal and
the Vulkan flag). Known limits: lavapipe is left out by the backend's device list (CPU devices), so it cannot be the
reference yet; scenes with ambient life (cars, peds) are emptied, so their shaders are not covered.
