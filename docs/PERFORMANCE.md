# Performance notes

Measured on Apple Silicon with the hidden, scripted run (`PS2X_HIDDEN=1 PS2X_CONTROL=1`, `gamectl.py perf`),
Jefferson, standing / walking; at the PS2's 30 fps cadence.

- VU1 microprograms are compiled to C++ by `tools/vu1_recomp.py` (addresses in `game/sa/vu1_uploads.txt`);
  `PS2X_VU1_COMPILED=0` switches back to the VU1 interpreter. `PS2X_VU1_VERIFY=2` cross-checks compiled code against the
  interpreter.
- `PS2X_VU1_STAT=1` prints the share of VU1 work that runs compiled.
- A VU1 program runs to its end even past one 65536-cycle slice (`PS2X_VU1_SLICES`, default 64 more slices; 0 = cut at
  one slice as before). Only the detailed sea water near the camera needs it in the scenes checked (up to ~16 slices per
  batch); `[vu1] program ... ran past one slice` lines in the log name such programs.
  The detailed water program itself runs natively by default (section "Water" below); the slices matter for it only with
  `SA_WATER_NATIVE=0`.
- The frame's draw lists are read on a thread of their own (`PS2X_CHAIN_ASYNC`, section "Draw lists read beside the game").
- Counters from `gamectl.py perf`: `game_fps`, `frame_ms`, `worker_ms` (render worker), `gs_ms`.

Frame rates above 30: Settings (F2) > Display > Window > Game frame rate offers 60 / 120 / 144 / 240 / unlimited, paced on the host clock (the game measures its frames, so the speed stays the same). The game's own CPU work grows with the rate, so the limit is the machine; frames are not interpolated, and boats, helicopters, particles and water have not been checked at high rates.

## Water

The frame rate fell to 20-30 near water (sea, canals, lakes, swimming). LTO build, hidden run with the control channel
(its brightness probe waits for the GPU every frame, so these are CPU + GPU in series), internal scale 3, MSAA 2x, frame
cap unlimited, machine nearly idle (load 2-3); median of 3 one-second readings, two rounds each, fps (render worker ms):

| Place | Before | Water program compiled (`SA_WATER_NATIVE=0`) | Native water (default) |
|---|---|---|---|
| Santa Maria pier, swimming (300, -2100) | 27 (37) | 73 (8) | 73 (7) |
| Canal (37, -1490) | 21 (38) | 80 (11) | 93 (9) |
| Santa Maria beach, in the shallows (250, -1910) | 25 (38) | 74 (9) | 72 (7) |
| Swimming off the pier (300, -2250) | 29 (34) | 83 (6) | 84 (5) |
| Free camera above the pier, open sea | 30 (33) | 116 (8) | 122 (6) |
| Jefferson, no water | 142 (4) | 142 (4) | 141 (4) |

- The detailed water round the camera is one VU1 program (ELF 0x5e3820): per patch it cuts the surface into 2 m cells,
  computes the wave height, colour and texture coordinates at their corners (a sine polynomial per corner), transforms
  and clips the triangles and kicks them to the GS: up to ~1 M VU1 instruction pairs a frame (~11,000 vertices, one draw).
- It was not in `game/sa/vu1_uploads.txt`, so it ran in the VU1 interpreter (93% of the VU1 pairs interpreted at the
  canal, `PS2X_VU1_STAT=1`); ~70% of the render worker. Compiled now (with a second program seen on the same tour).
- Compiled it was still ~half of the render worker there (`PS2X_VU1_SLICES=0`, which drops most of it, took the worker
  from 22 to 12 ms at the pier under load): the compiled code keeps the VU1's cycle model per instruction pair and
  leaves the program at every piece boundary. It now runs as an untimed copy (`tools/vu1_recomp.py` `@untimed`,
  runtime/ps2_vu1_untimed.h, `src/game/sa_hle_water.cpp`): the same arithmetic, only the Q / P / flag latencies and the
  DIV / EFU / XGKICK stalls of the timing model, its packets sent as the XGKICKs would. `SA_WATER_NATIVE_VERIFY=1` runs
  both and compares the GS packets and VU1 data memory: identical in all 6,144 batches checked (pier, canal, swimming,
  beach; quick build) and in 14,336 more with the LTO build (pier, canal, beach, open sea).
- What is left near water is mostly the GPU, and not the water's own draw: without the probe's wait
  (`PS2X_FRAME_STATS=0`) the pier runs at ~90 fps against ~175 in Jefferson and is GPU-bound; dropping the water's GS
  packets altogether (`SA_WATER_NATIVE=2`, diagnostics: no water drawn) gave 84 -> 100 fps at the pier, 86 -> 90 at the
  beach and nothing measurable from the free camera (quick build, one run each). The water's GS stage work (~11,000
  vertices in one draw) is 1-4 ms of `gs_ms`.

- The water program is split across threads (`SA_WATER_THREADS`, default cores / 4 up to 4, `1` = the serial run as before).
  A batch is a list of independent patches; after the program's set-up the patches are cut into chunks that run on
  private copies of the registers and data memory, and their GS packets are handed to the GS in patch order, so the
  packet stream is the serial one (`SA_WATER_NATIVE_VERIFY=1` against the VU1: 6,144 batches at the pier, canal and beach,
  none differing; the packed ST's unused W lane is ignored there, it keeps a value from the patch before). Render worker
  ms / fps, quick build, hidden run, load average 8, two rounds each, `SA_WATER_THREADS=1` -> 3-4 threads:

  | Place | 1 thread | 4 threads |
  |---|---|---|
  | Santa Maria pier | 5.9 / 6.3 ms, 170 / 158 fps | 3.7 ms, 263 fps (3 threads: 3.1 ms, 318 fps) |
  | Beach (250, -1910) | 7.4 / 7.1 ms, 126 / 131 fps | 4.7 ms, 193 fps |
  | Canal (37, -1490) | 6.1 / 6.9 ms, 136 / 126 fps | 5.0 ms, 162 fps |
  | Pier at night | 5.8 / 5.7 ms, 172 / 178 fps | 4.1 / 3.7 ms, 238 / 266 fps |
  | Pier in rain | 6.5 / 6.7 ms, 144 / 138 fps | 4.7 / 4.0 ms, 186 / 217 fps |

  Screenshots of the five places differ from the 1-thread ones by as much as two 1-thread runs differ from each other
  (moving waves / rain). The water arithmetic is still on the CPU (the program tessellates, clips and fixes points in
  the VU's own arithmetic); moving it to the GPU would need the clip and fixed-point output reproduced exactly.

## Internal resolution and MSAA on Apple GPUs (tile-based)

On a tile-based GPU every render pass loads its targets into tile memory and stores them back; a pass that ends and
starts again (a copy or a read in between, a switch of depth buffer) pays that twice. What made 2x + MSAA 2x costly:

- The frame target (FBP 70) is 640x2048 PS2 pixels and the shown 16-bit copy (FBP 0) 1024x2048 (the GS scissor and the
  shared depth buffer size them) for a 640x453 picture. Each pass, resume and resolve loaded and stored all of it:
  4.5x the pixels, times scale^2, times samples. Passes now cover only the part drawn so far (`PassDesc::area`, Metal's
  render area) and resolves only that part (`PS2X_HW_PASS_AREA=0`: whole targets).
- Every 640-wide target was multisampled, also SA's screen-effect buffer (FBP 210; its downsample reads itself sprite
  by sprite) and FBP 0: 4 to 6 resolves of the whole target a frame. Only targets with Z-tested draws take MSAA now
  (`PS2X_HW_MSAA_3D=0`: all 640-wide targets).
- The frame's resolves (4 a frame: the screen-effect chain and the display copy read it) were passes of their own that
  loaded and stored every sample again; Metal now resolves in the pass that drew it when the resolve follows
  (`PS2X_RHI_PASS_RESOLVE=0`).
- 3D and Z-less draws alternate in the frame; each switch ended the pass. Z-less draws now keep the open pass's depth
  buffer bound (`PS2X_HW_KEEP_DEPTH=0`).

- With the frame cap at unlimited and vertical sync off the main loop ticks at up to 500 Hz, and each tick drew the
  whole window again although the game had no new frame: in a Retina-sized window (2862x2086) that was 270 to 1100 ms
  of GPU time per second, more than the game's frames at 2x + MSAA. An unchanged picture is now presented again at most
  every 8 ms (`PS2X_PRESENT_REPEAT_MS`, 0 = every tick).

- At frame cap 30 a screen refresh between two game frames shows the same picture; it is not presented
  (one present per game frame, even frame times on a 120 Hz ProMotion screen; before, the copy made the display show
  the frames 29 / 37.5 ms alternately). `SA_PRESENT_DEDUP=0` (or `perfab dedup 0`) = the old double present.

Diagnostics: `PS2X_RHI_STATS=1` (GPU time, CPU waits, resolves, copies per frame), `PS2X_RHI_GPU_TIMING=1` (GPU time per
encoder by kind, target size, render area and pass label, every 5 s), `gamectl.py perfab all 0|1` (the five switches above
while running). Encoder timestamps and command-buffer times are wall spans: with other GPU work on the machine they grow;
Instruments' Metal System Trace (`xcrun xctrace record --template 'Metal System Trace' --attach <pid>`) gives the process's
own GPU intervals.

## 4K and high Render scales: the tall targets

SA's 2D draws leave the GS scissor open (2048 rows), so the frame, the shown copy and the depth buffer were 2048 rows tall for a picture
of 448. At Render scale 8x that is 6827x16384 texels each. What it cost:

- 4 times the memory of every target and of every copy of one, and Direct3D 11 resolves a multisampled target whole.
- With motion blur Off (the default) the renderer still copied the whole frame target into a history of past pictures every frame.

Since 0.1.2 a picture target has 512 rows, or 560 to 896 where 512 is not a whole number of texels (Match window; `rowsDrawn` in `gs_hw.cpp`; `PS2X_HW_TARGET_ROWS=0` = as before, `targetrows 0|1` compares the two
live on one frame), copies move the drawn part only, and no history is kept without motion blur. LTO builds, Windows, Direct3D 11, no frame
cap, 5 s a case, before -> after:

| Case | fps | 1 % low | Video memory |
|---|---|---|---|
| RTX 5090 Laptop (95 W), 3840x2160, square in Los Santos, Match window | 109 -> 107 | 93 -> 92 | 2.1 -> 1.6 GB |
| the same, 8x | 79 -> 112 | 58 -> 78 | 3.7 -> 2.2 GB |
| the same, 8x + MSAA 4x | 84 -> 96 | 70 -> 71 | 6.6 -> 3.1 GB |
| the same card, Mount Chiliad, 8x | 74 -> 133 | 48 -> 108 | 3.6 -> 2.2 GB |
| Intel Graphics (Core Ultra 9 275HX), 2560x1600, downtown, 2x | 80 -> 80 | 56 -> 51 | |
| the same, 3x | 65 -> 97 | 18 -> 54 | |
| the same, Match window | 53 -> 65 | 16 -> 42 | |
| the same, 4x | 35 -> 48 | 11 -> 44 | |

Below the point where the graphics card is the limit nothing changes: up to 6x that laptop waits for the game thread (90-100 % of a core),
and the traffic in the street moves the rate by 10-20 % between two runs.

What heats a computer is the frame rate, not only the Render scale: the same street at 4K took 221 % of a processor core without a limit,
140 % at 60 fps and 88 % at 30 fps. Minimised, the game now runs at 60 fps at most, and the pause menu without V-sync at the display's
refresh rate (it ran at 320-365 fps): `limitUnseenFrames` in `sa_timing.cpp`, `SA_IDLE_CAP=0` = as before.

Settings to start from:

| Computer | Render scale | Edge smoothing | Game frame rate | Draw distance |
|---|---|---|---|---|
| Graphics in the processor | 2x (3x if it stays smooth) | Off | 60 | Original |
| A card with 4-8 GB | Match window, at 4K 4x | Off or 2x | 60, or Match display | Original or Normal |
| A card with 10 GB or more | Match window or 6x | 4x | Match display | Normal |

8x is for screenshots and strong cards: on a 4K screen it is drawn at 3 times the screen's pixels and takes 1.6 times the power of
Match window. `Draw distance` costs the processor, not the graphics card: Very far (view distance 300 %) halved the frame rate (about 85 to 43 fps).

## Above 100 fps: code written for the PS2's step floor

The game measures each frame and moves everything by a step (1.0 = 20 ms) that the PS2 never let fall below 0.5
(100 fps). With the frame cap above 100 the floor is lowered (`SA_TIMING_FLOOR=0` keeps it, and the game then runs
fast). A few places have a `step < 0.5` branch that never ran on the console and is wrong; each is bypassed:

- ped movement from animations (peds walked at half speed; no switch of its own, `SA_TIMING_FLOOR=0` keeps the floor);
- cutscene characters and props (CUTSCENE.NM's object update): they moved 2 x step of their animation's motion, so at
  125 fps CJ and his suitcase floated above the airport floor in the intro and walked out of the shots.
  `SA_TIMING_CUTOBJ=0` or `gamectl.py timing cutobj 0` turns the fix off; `timing cutobj` reports how many updates it
  corrected.

Other code does something once a frame and so more often at a higher rate (bikes that hung in the air at the top of a hop, cars
and bikes that slowed down too soon without gas, cars that rocked too long and were parked with a wheel in the air).
`src/game/sa_timing_physics.cpp` makes these act as at 30 fps; its first lines
say what each one was. `timing phys` shows the list, `timing phys <name|all> 0|1` and `SA_TIMING_PHYS[_NAME]=0` turn them off.

To test frame-rate effects without a fast machine: `SA_TIMING_STEP_MS=8` gives every frame exactly 8 ms of game time
(125 fps worth), however long it takes.
## Above 30 fps: clocks and rhythm games

The game adds each frame's time cut to whole milliseconds. At 30 fps that hardly shows; at 144 fps a frame of 6.94 ms counted as 6. So script
timers, the mission clock, burning vehicles, gang wars, stunt jumps, car alarms, driving skills, muscle, fat and stamina ran up to 20 % slow. The lost
part is now carried over (`src/game/sa_timing_script_ms.cpp`; `SA_TIMING_SCRIPT_MS=0`: as before).

Dancing and the lowrider contests keep the hit windows they have at 30 fps, a diagonal may be pressed as two keys up to 33 ms apart, and a raised
car sinks back after the same time (`SA_TIMING_BEAT`, `SA_TIMING_CHORD`, `SA_TIMING_HYDRAULICS`, each `=0`: as before). The flash of a hit and
the pull that a few missions put on a car or helicopter follow time, not frames (`SA_TIMING_RHYTHM_SCRIPTS=0`: as before).

## Texture cache churn and anisotropic filtering

Measured hidden (quick build, native world on, M5 Pro, machine shared with other work), Grove Street at noon with a fixed
camera down the road, `gamectl.py perf` averaged over 6 one-second readings, `PS2X_HW_UPSTATS=1` for the cache counters.

What made anisotropic filtering (and the image options in general) feel slow was not the sampling but the texture cache:

- SA streams each raster into whichever VRAM slot its texture cache has free, and a texture keyed by its upload's content
  was still keyed with its VRAM address as well. The same picture came back under a new key at each address: a static view
  made 3,000 to 20,000 textures per 5 s, the cache sat at its cap of 3,000 and evicted what the next frames needed again.
  Each one was decoded, uploaded and - with anisotropic filtering on - given a mip chain once more. Content-keyed textures
  are now keyed without the address (`SA_TEXKEY_ANYADDR=0`: with it).

| Grove, fixed view | textures made / 5 s | cache | `gs_ms` | `tex_kb` / frame | `tex_decode_us` / frame |
|---|---|---|---|---|---|
| before, aniso off | 3,900 - 20,200 | 2,500 - 2,600 | 6.1 - 15.3 | 1,400 - 9,100 | 2,100 - 11,500 |
| before, aniso 16x | 3,200 - 3,300 | 2,700 - 3,000 | 4.4 - 6.4 | 1,200 - 3,300 | 870 - 2,900 |
| after, aniso off | 24 - 59 | 380 - 950 | 2.8 - 3.8 | 7 - 24 | 7 - 27 |
| after, aniso 16x | 3 - 4 | 310 - 320 | 3.9 | 4 - 11 | 3 - 8 |

A camera pan along the road at ~30 units/s (streaming new parts of the map): before 140 - 220 textures and 7.4 - 8.7 MB
decoded per frame, `gs_ms` 8.6 - 13.0; after 1.5 - 2.2 textures and 70 - 100 KB per frame, `gs_ms` 3.5 - 4.4.
Frame cap unlimited, 3x, MSAA 2x, aniso off / 4x / 16x, the two builds run one after the other: before `game_fps` 44 - 104
(mostly 75 - 79), `gs_ms` 4.5 - 14.5; after 91 - 107, `gs_ms` 3.2 - 5.2 (the game thread is the limit then; an earlier
pair in the opposite order under heavier machine load read lower for whichever ran first).

The GPU side of the option, by level (`PS2X_RHI_STATS=1` command-buffer time per frame, two 5 s readings each, Grove /
Pershing Square / Ganton gym, scale 1x to 3x): 0.6 to 5 ms in every case, and no level costs measurably more than
another - the spread between readings of one setting (up to 2 ms) is larger than any step from off to 16x. The render
scale is what costs GPU time. Already so before: no sampler is made per draw (four anisotropic samplers, one per wrap
pair, made when the level changes), render targets and region-wrapped or nearest-filtered textures never take it, and
the mip chain is built once per texture on the texture helper threads.

- Only 3D draws (native meshes and depth-tested draws) take the anisotropic sampler now; the HUD, radar, text and 2D
  sprites keep the GS's own bilinear filtering at the full-size level, as with the option off (`SA_ANISO_3D=0`: all
  bilinear, plainly wrapped textures, as before).
- Textures are still decoded to RGBA8 (palette textures expanded), with a mip chain a third larger when the option is on.

## Untimed VU1 programs

The render worker spent a third to two thirds of its time on VU1 programs the native renderer leaves to the emulated VU1:
interior buildings (the Four Dragons casino ran ~1 M VU1 instruction pairs a frame, in the VU1 interpreter wherever the
compiled code could not take over), particle quads, the small HUD / text / post-effect programs, and the vehicle / ped /
world programs whenever their native paths decline a batch. Even in a street 25% of the worker was the VU1's code-memory
decode after each program swap and its MAC-flag-exact path.

Each of these programs now also exists as an *untimed* C++ function (`tools/vu1_recomp.py`, `@untimed` lines in
`game/sa/vu1_uploads.txt`): the arithmetic of the compiled VU1 code without its cycle-by-cycle bookkeeping, run by a hook on
the VU1's own data memory and registers, its GS packets sent as the XGKICKs would send them (`src/game/sa_hle_untimed.cpp`;
the water program has done the same since `SA_WATER_NATIVE`). The native world / vehicle / ped paths run first and are
unchanged; this takes the batches they decline and the programs they do not cover.

- `SA_UNTIMED=0` (or the control command `untimed 0`): the VU1 runs these programs as before. `SA_UNTIMED_ONLY=a,b` /
  `SA_UNTIMED_SKIP=a,b`: some of them (`sa_bld_a`, `sa_bld_b` buildings, `sa_unk`, `sa_part`..`sa_part4` particle / helper quads, `sa_ce54` / `sa_da89`
  vehicles, `sa_dd4c` peds, `sa_d806` world, `sa_im2d` HUD, `sa_text`, `sa_matfx`, `sa_post`, `sa_lit`, `sa_unlit`).
- `SA_UNTIMED_VERIFY=1`: both run, the VU1's result is used, and every untimed GS packet is compared with the VU1's, register
  by register, on the bits the GS reads (unused lanes of a qword hold stale data memory). Result over the scenes of
  `tools/native_survey.py` (casino, Caligula's, burger shot, gym, streets by day and night, rain, water, helicopter, sniper
  scope, fire; also with the native world / vehicle / ped paths off so every program takes this route): 5 million batches in each
  of three runs (all 17 programs), no difference. `SA_UNTIMED_STAT=1`: batches, kicks and microseconds per program every 5 s (with verify
  also the VU1's, for the same batches).
- Two things the verify run found: the MAC flag window of the interpreter follows the control flow (loop back edges
  included), so every FMAC op of a block with a flag reader queues its flags here (a window of the addresses before the
  reader missed the end of the previous pass of a software-pipelined loop: wrong back-face culling); and the VU1's
  registers are the program's input (what an earlier program left is read where it does not set a register), so a batch
  starts from the VU1's registers and leaves its result there.

- The building-pass programs of w00b0 `40000010` whose code memory is built from many small uploads (w1038 `34011000`, `01e81802`,
  `81f19b3c`: the Four Dragons casino, Caligula's, the Las Venturas strip) also run untimed: `sa_cas_<hash>`, one function per
  *image*. The programs come in several images per signature (the first 0x26c8 bytes are shared, the last 0x12b0 bytes, the lighting
  variants, differ with the pass), so each image has its own `@untimed_segs` line in `game/sa/vu1_uploads.txt`, named by the FNV-1a hash of the
  16 KB code memory, written by `tools/vu1_mosaic.py` from a dump. `SA_UNTIMED_STAT=1` prints the images still on the VU1
  (`VU1 still runs w00b0 .. w1038 .. image <hash>`); with `SA_UNTIMED_WHY=1 SA_UNTIMED_DUMP=<dir>` it dumps each new image once
  (`left_<w00b0>_<w1038>_<hash>_code.bin`); `python3 tools/vu1_mosaic.py <elf> <dump> sa_cas_<hash>` prints the line to add (and a
  matching `{"sa_cas_<hash>", 0x0000u}` row in `g_entries`, `src/game/sa_hle_untimed.cpp`). Images not listed run on the VU1 as before.
  The generated VU1 code must be rebuilt after a line is added: `python3 tools/recompile.py` or
  `python3 tools/vu1_recomp.py <elf> generated-sa/vu1/vu1_compiled.cpp game/sa/vu1_uploads.txt`, then `tools/build.py`.

  Measured with the quick (not LTO) build, hidden, scale 1, uncapped, two legs per side back to back (`SA_UNTIMED_SKIP` = all `sa_cas_*`
  against the default; worker ms / fps): Four Dragons casino 11.9 / 81 and 9.7 / 100 -> 2.4 / 305 and 1.8 / 391; Caligula's
  9.6 / 98 and 5.6 / 167 -> 2.3 / 284 and 1.8 / 345 (the machine's load differs from leg to leg). `SA_UNTIMED_VERIFY=1` over the casino,
  Caligula's, night Grove, countryside and the Las Venturas strip: about 450 000 batches of the `sa_cas_*` images, 0 differing packets.

ABBA in one run (`tools/ab_runtime.py`: `untimed 0`, `untimed 1`, `untimed 1`, `untimed 0`, twice per scene; hidden, LTO,
scale 1, frame cap unlimited, machine load 3-5; the legs of one side agree within 1% except where marked):

| Scene | VU1 (`untimed 0`) fps / worker ms | Untimed (default) fps / worker ms | worker |
|---|---|---|---|
| Four Dragons casino | 59 / 16.7 | 78 / 12.5 | -25% |
| Caligula's | 86 / 11.2 | 116 / 8.2 | -27% |
| Gym (interior) | 311 / 2.8 | 333 / 1.2 | -57% |
| Burger shot | 333 / 1.9 | 333 / 1.0 | -49% |
| Grove Street, day | 338 / 2.0 | 350 / 1.3 | -34% |
| Downtown, night, traffic * | 221 / 1.9 | 230 / 1.3 | -34% |
| Rain | 256 / 2.4 | 259 / 1.7 | -29% |
| Santa Maria pier (water) | 262 / 3.8 | 301 / 3.3 | -13% |
| Grove Street, night, car | 274 / 2.7 | 279 / 1.7 | -36% |
| Las Venturas strip, night | 169 / 5.3 | 195 / 4.4 | -16% |
| Countryside | 253 / 3.1 | 258 / 2.1 | -31% |
| Driving fast, night * | 150 / 4.5 | 150 / 3.2 | -29% |
| Explosions | 251 / 3.3 | 288 / 2.6 | -22% |
| Pause menu | 256 / 3.2 | 285 / 2.7 | -17% |

(* the frame rate varies from leg to leg with the traffic; the worker time is the stable column.) The frame rate moves where
the render worker is the longer thread (interiors, water, the strip); in a street the game thread is (3-5 ms against 1.3-2 ms
for the worker), so there the gain is headroom, which matters most on the phone / iPad cores.

### The fast versions

An untimed program can be entered at any instruction pair, so every pair loads its registers from memory, clamps them, stores the
result and counts a cycle. `tools/vu1_fast.py` reads the program words back out of the generated `vu1_compiled.cpp` and writes each
program once more as one function with the VU registers in host registers. The latencies of Q and of the clip / MAC flags are
worked out when the code is written, a value that is clamped already is not clamped again, the random number steps between two reads of R are one
step, and MAC flags exist only where an instruction can see them. `tools/fast_functions.py` runs it, so a build makes the files
(`generated-sa/fast/vu1_fast_*.cpp`) by itself; nothing is recompiled from the disc. `SA_UNTIMED_FAST=0`, live `untimed fast 0`: the
untimed versions as before. `SA_UNTIMED_FAST=verify`, live `untimed fast 2`: both run, and the GS packets, the data memory, all registers and the time
are compared.

How they are compiled (`CMakeLists.txt`, `tools/device_pack.py`): the VU1 programs were half of the whole compile. The fast versions are built at
`-O2` without loop rotation of big headers, load / scalar PRE and the machine scheduler, 2.3 times quicker and just as fast (19 programs in
five places, `SA_UNTIMED_STAT=1`: 1.001 of the time before). The untimed and the exact ones behind them, which only `SA_UNTIMED_FAST=0` and
`PS2X_VU1_FAST=0` run, at `-O1`. None of them takes part in link-time optimisation. On an M-series Mac: 2,225 to 940 CPU seconds, the link 128 to 39 s.

One batch from a memory dump, untimed / fast: `sa_post` 26.5 / 8.2 us, `sa_matfx` 32.5 / 9.9, `sa_ce54` 5.7 / 1.4, `sa_lit` 2.7 / 0.9,
the grass program `sa_unk` about a third.

The generator also notes which words of a program can run from its start (`used_words`). The building programs of the Strip come in ever new
images, because the code memory behind the program keeps pieces of whatever was loaded before: 12 of the 13 `sa_cas_*` images are three
programs, and a tour found five more images of the third. An image that is not in the list is now matched by the words that can run
(`vu1UsedWordsMatch`; `SA_UNTIMED_USED=0`: whole images only), without a new line in `vu1_uploads.txt` and a recompile.

The comparison found one slip in the untimed versions: they keep 16 flag results and drop the oldest when no instruction reads them, so a program
can leave an older clip result in the clip flags than the VU1 does. No GS packet depends on it; the fast versions do it right.

## VU0 collision programs and the CLEO folder check (game thread)

Measured with the LTO build, frame cap unlimited, full HD vehicle pack, CLEO scripts and sound mods installed, on foot
15 s after a trainer teleport; median of 8 one-second readings over two runs each (machine load average 3-4):

| Place | Interpreted VU0 (`SA_VU0_NATIVE=0`) | Native VU0 | Native VU0 + CLEO check off the game thread |
|---|---|---|---|
| City Hall | 6.6 ms, 136 fps | 4.6 ms, 180 fps | 3.3 ms, 228 fps |
| Easter Bay | 12.7 ms, 74 fps | 4.3 ms, 200 fps | 5.2 ms, 164 fps |
| Grove Street | 6.2 ms, 144 fps | 4.0 ms, 216 fps | 4.1 ms, 207 fps |

(`game_ms` and `game_fps` from `gamectl.py perf`; single readings vary by 30% or more as the scene streams in.)

- SA's VU0 runs one overlay, the collision code (sphere vs triangle at 0x3A0, segment vs triangle at 0x020 / 0x068),
  ~900,000 calls per 5 s downtown. Its programs read MAC / clip flags, so the interpreter ran them on its exact path:
  a third of the game thread. They now run as native C++ (`src/game/sa_vu0_native.cpp`), registered by the overlay's
  code hash; `PS2X_VU0_VERIFY=1` found no difference in 7.3 million calls. `SA_VU0_NATIVE=0`: interpreted.
- CLEO's hot-reload check walked every enabled mod's folder every 60 game frames on the game thread: with the HD pack
  ~10 ms in one frame (a hitch every 2 s at 30 fps; ~2-5% of the game thread uncapped). The walk now runs on a helper
  thread; the game-thread samples in it went from 89 per 5 s to 0. Average fps barely moves (third column: within the
  noise); the gain is the missing hitch. `SA_CLEO_SCAN_ASYNC=0`: on the game thread.
- What is left on the game thread after these (5 s sample, City Hall, uncapped): waiting for the other threads ~44%,
  the DMA chain walk in `PS2Memory::writeIORegister` ~10%, the IOP / SPU2 emulation ~12%, clock reads
  (`steady_clock::now` in `advanceIopEeCycles`) ~4%, the VU0 call dispatch itself ~2%.

## RenderWare's DMA polls (game thread)

Windows, LTO build, hidden run (1920x1080), noon, clear weather, camera held still 16 s after a trainer teleport;
median of 12 readings at each place, two runs of each setting in alternation (`SA_DMA_POLL_FENCE=1` = before):

| Place | Before: `game_ms`, fps (two runs) | After: `game_ms`, fps (two runs) |
|---|---|---|
| Grove Street | 9.0 / 7.9 ms, 82 / 94 | 6.1 / 7.6 ms, 116 / 98 |
| LS downtown (Pershing Square) | 15.8 / 12.8 ms, 45 / 55 | 11.0 / 10.8 ms, 61 / 62 |
| SF downtown | 12.7 / 11.0 ms, 60 / 68 | 11.2 / 13.7 ms, 66 / 52 (that run: 4,300 draws, not 3,000) |
| LV strip | 15.4 / 12.1 ms, 45 / 62 | 12.3 / 13.3 ms, 54 / 54 |
| Hilltop Farm | 11.6 / 10.4 ms, 60 / 67 | 9.8 / 9.5 ms, 70 / 72 |
| Mean of the ten readings | 11.9 ms, 64 fps | 10.5 ms, 70 fps |

- In the cities the game thread is the longer one (`game_ms` 11-16 against `worker_ms` 7-9). Profiled (`SA_PROFILE=5`,
  `SA_PROFILE_CALLERS`), its largest single item was waiting for the render worker: `PS2Memory::readIORegister` ->
  `ps2_render_worker::fence` from RenderWare's DMA kick 0x34D028, 10-16% of the samples. `PS2X_RENDER_THREAD_LOG=1`:
  ~60 GIF register and ~15 VIF1 register fences a frame, half of them waiting, 90-130 ms a second.
- The kick polls the hardware: VIF1_STAT / GIF_STAT until the channels are idle, GIF_STAT's M3P after it put MSKPATH3
  into the VIF1 FIFO, GIF_STAT's FQC after the GIF channel kick; then it kicks the VIF1 channel and, at the queue's end,
  waits for idle again and clears GIF_MODE. Each fence waited for the chain kicked just before, so the game and the
  renderer ran in series once per kick. The worker runs the FIFO word, the GIF chain and the VIF1 chain in the order
  they were posted, so the states polled for arrive in that order anyway: those eight loads now read idle / masked /
  filled at once (`PS2Runtime::addIoReadAtPc`) and the two GIF_MODE stores, which only GIF_STAT reads back, are done by
  the worker in order (`addIoStorePostedAtPc`). Fence waits after: 0 ms a second. Screenshots of the five places: the
  same scene (people and traffic differ from run to run).
- Single readings vary by 20-30% (traffic, streaming); the LS downtown and farm gains held in both runs, Grove Street
  in one. What is left on the game thread is the next profile's: the VIF1 chain walk at the kick (`writeIORegister`:
  `memcpy`, the write-watch fold, ~10-14%) and the IOP / SPU2 emulation (~5%).

## Draw lists read beside the game

RenderWare kicks its packet buffer as VIF1 DMA chains. The runtime follows the tags, copies the data (several MB a frame) and
checks which textures changed. That ran on the game thread; now a thread of its own does it while the game goes on.

- The rule: the DMA ends when the walk has read the last byte, as on the hardware. Until then the channel reads as busy and
  the DMAC interrupt does not come, so the game keeps its textures, models and packet buffer until the walk is done with them.
- Textures of a frame that go over PATH3 come as a chain of their own on the GIF channel, which the queue kicks right before
  the VIF1 chain (an entry of kind 0x21). It was still walked and copied on the game thread: in the profile of 2026-12-18 this is
  what was left under the kick, about 4.5 % of the game thread in San Fierro, Las Venturas and Los Santos, nearly all of it
  copying (of 6,857 VIF1 kicks in San Fierro only one was walked at the kick, so it was not those). `PS2X_GIF_CHAIN_ASYNC=1`
  (DEFAULT OFF: no measurable gain, see below) walks it on the same thread by the same rule, with an end and an interrupt of its own; GIF_STAT, the
  channel's registers, D_CTRL and D_ENABLE wait for it. Unset: at the kick, as on main;
  `gamectl.py gifchain on|off` while the game runs (`tools/pair_natives.py` measures it so). Measured (round 2, 6 pairs a place, same build,
  switch on minus off, game_ms): SF +0.46 +- 0.27 SD (95 %: +0.18..+0.74), LV +0.88 +- 0.70, LS -0.07 +- 0.20. The street load swung between legs
  (render worker 1.0 to 5.9 ms on one spot), more than any gain; a gain above about 2-3 % is unlikely, a smaller one cannot be seen. The estimate
  (at most 4 %) did not show up in the game, so the walk ships off. Not measured: handhelds, dips.
  About half of the GIF chains are still walked at the kick, one for each frame shown: the flip interrupt (0x34D598, kick at
  0x34D7B8) sends one of four fixed chains, made once by 0x3580F8, that draw the frame into the display buffer. Such a chain is one
  END tag and 19 quadwords, 320 bytes: copying it costs less than handing it to another thread. The queue can also send a GIF
  chain without a VIF1 chain (kind 2, 0x34D3F0). Its protection is that of the pair (the busy count goes up by one, the channel 2
  interrupt takes it down, and the queue stops until then), but no log shows one: in 195 reports of 5 s the GIF chains at the kick were
  never more than the VIF1 kicks (give or take 3 at the edges of a report), which the flips alone explain. It stays at the kick. The log line gives the size of the largest chain walked there: more than
  0.3 KB means such a chain came.
- Textures the game writes in place. RenderWare frees a raster and moves its memory only when no chain refers to it (a counter that
  the DMA queue takes down after the DMA), but its raster lock does not look at that counter. The grain of the rain and of the
  goggles (0x51A7E0) writes 4,096 new alphas into a 64x64 texture that the last frame's chain refers to: 1,069 of 6,232 GIF walks
  differed with the walk 10 ms late (on the PS2 the same race only changes the noise). So the Sky driver's raster lock and unlock, pixels
  and palette (0x356790, 0x357040, 0x35B240, 0x35B2F8), first wait until the walks in flight have read everything, and a chain
  kicked while a texture is open for writing is walked at the kick. This goes for the VIF1 chains too.
  `PS2X_CHAIN_TEXTURE_WRITES`: unset = active only while the GIF walk is on (live with `gifchain`), so that an unset configuration behaves as main does;
  `=1`: always, the VIF1 walk too; `=0`: never (the check fails in the rain then). A wait lasts for
  the rest of the walks in flight, so never longer than walking them at the kick would have taken. The log line counts the writes and
  the waits, and gives the waits' time per second.
- Walked at the kick as before: every DMA that RenderWare's queue (0x34D028) does not start, chains kicked while the game
  waits for the packet buffer or is about to sleep for the frame cap.
- PC models (car or ped mods): the walk marks the packets they replace, the drawer adds lamps, turn signals, steering and
  paint. Both need to know the game's vehicles and which model a packet belongs to. They read it from a record the game thread
  makes for each chain (`KickView`, `src/game/sa_moddraw.cpp`), never from the running game. It holds the state twice: when the
  frame had been drawn, and when its last packet buffer was queued - by then the next frame's simulation has moved the cars.
- `PS2X_CHAIN_ASYNC=0`: off. `=nomodels`: at the kick while PC models are in use. `PS2X_CHAIN_ASYNC_LOG=1`: the kicks, every 5 s
  (the GIF channel's at the end of the line, with the size of a chain).
- Proof: `tools/chain_async_check.py` (`PS2X_CHAIN_ASYNC=verify`) walks each chain at the kick and again beside the game, and
  compares the bytes, textures from the image store included, and the GIF channel's chains. `--delay` starts the second walk late, as long as the PS2's DMA would take. `--env PS2X_CHAIN_ASYNC_EARLY=1`
  ends the DMA at the kick, as the first version did: the game then refills the packet buffer under the walk, on any street
  (177 of 8,582 chains damaged, one of 5.7 MB read as 28 KB). The check must fail then.
  `--only models --mods DIR`: PC cars and peds; the marks are compared too, and each car's matrix with the vehicle it was taken for.
- The write watch (Windows) asks only about the memory blocks with textures in them: 138,482 chains compared, none differed; Las Vegas
  strip 87 to 100 fps on a Core Ultra 9, 72 to 80 on a Ryzen 7 8840U. `PS2X_WRITE_WATCH_RANGES=0`: all of the memory at every kick.
  Code that reads the generations of other pages (Stories' replay of unchanged packets) calls `ps2writewatch::watchEverything()`.

Not built: the next game tick beside the drawing pass ("build draw lists" on another thread). The drawing pass is guest code
that reads the live world: it walks the visible entities, writes into them (visibility flags, distances, animation matrices,
the streaming's "last drawn" list) and shares the scratchpad, the allocator and RenderWare's global state with the tick. Two
guest threads at once would need a copy of all that for each frame. What is safe to move is work after the packet is written.

## The game thread's own waste

`SA_PROFILE=5 SA_PROFILE_STACKS=stacks.txt` writes whole call stacks of the game thread (Windows, macOS);
`python3 tools/profile_tree.py stacks.txt --exe <the executable>` prints the frame by subsystem, inclusive and self; `--tree` the
calls below one function, `--fps N` milliseconds of a frame beside the shares. Quick
build, Mac, downtown San Fierro and Los Santos, people and traffic at default, share of the game thread:

| Subsystem | Share | Subsystem | Share |
|---|---|---|---|
| IOP emulation (sound) | 15-17% | the game's side of the sound | 2% |
| DMA kick: the frame's list to the renderer | 13% | animation blending | 4% |
| collision tests (physics around them: 1%) | 12-15% | HUD and 2D | 3% |
| visibility and the render list | 7% | effects, see-through entities, rest of the scene | 6-7% |
| drawing entities | 6-7% | model matrices | 2% |
| people | 6-7% | population, streaming, scripts, camera | 5% |
| vehicles | 3-4% | scheduler | **7-9% before, 0.8% after** |

- The scheduler's share was our own. A function that calls itself is recompiled with the inner call as a goto, so the inner
  return left the C++ function with the guest's pc inside it; a call through a member function pointer ends in a jump that was
  handed to the scheduler. Both unwound every generated caller up to the scheduler, which resumed them one by one: 3.1-3.7
  million returns in 5 s (`PS2X_SCHED_STAT=1`), each with three locks and a clock read, twice. Now the function goes on in place
  (`SA_SELF_CALLS`, `PS2X_TAIL_CALLS`) and the check returns early when nothing is due (`PS2X_SCHED_QUIET`): ~19,000 returns
  in 5 s. Clock reads went from 3-4% of the thread to 1.5%. Each switch set to `0` brings the old way back.
- Realistic spawning's own question whether a building hides a car or a person is asked by game time, not by frames, and not at all
  with the setting off (`SA_SPAWN_SIGHT_TIME=0`: as before; `python3 tools/popsight_check.py` compares the two). Its gain in the
  game has not been measured yet.
- The sphere against a list of triangles (`SA_COL_NATIVE`, 8% -> 6% of the thread) tests four planes at a time and runs the VU0
  program only for triangles within reach. The matrix product (`SA_MTX_NATIVE`, 1.1-1.5% -> 0.6%) keeps its values in registers.
  `SA_EE_VERIFY=1` runs both versions and compares every register and the memory written: no difference in 600,000 lists
  (19 million triangles) and 58 million products.
- These are shares of samples. Frame rates of paired runs on a busy machine varied more than the gain, so none are given.
- Not moved to helper threads: animation blending reads its key frames through the one scratchpad and its DMA channel and
  works in the one set of VU0 registers; the visibility scan writes scan marks into the entities and appends to the shared
  render lists. Neither is independent as it stands.

### Guest registers in host registers

The recompiler loads and stores the game's registers in memory for every instruction, and a function that calls through a pointer can be
entered at any instruction, so nothing survives from one instruction to the next. `tools/fast_functions.py` reads that generated code for
the functions in `tools/fast_functions.txt` (468, about 45% of the game thread's samples) and writes a second version with the registers
as local variables: loaded at the entry, stored before every call, return and scheduler stop. The order of memory accesses, calls and
scheduler charges is the same. Every build does this by itself; the result is `generated-sa/fast/`.

- `SA_FAST_FUNCS=0`: the first versions. `SA_FAST_SKIP=0x1239e0,0x102930`: leave some out.
- `fastfuncs on|off` on the control channel changes between them while the game runs. Measure this way, in turns at one spot: two
  separate runs on a busy computer differed by 25-47%, which was the computer's other work. In turns (quick build, Mac, 14 pairs a
  place) a frame without them takes longer by, mean and standard error: San Fierro 5.0 +- 2.4%, Los Santos 7.9 +- 3.5%, Las Venturas
  3.7 +- 2.9%, a casino 4.0 +- 2.4%. 53 of the 468 are under a hook and stay on in both, so their share is not in these numbers.
- The check: `SA_FAST_VERIFY_BUILD=1 python3 tools/build.py --quick`, then run with `SA_EE_VERIFY=1`. The first version runs and every
  load, store, call (with all registers) and scheduler stop is written down; the second version runs against that list. On foot, in a
  fight, in a car, on a motorcycle, in a boat and a plane, in a shop and a casino, at night and in rain: 634 million runs of 461
  functions, 19 billion loads, stores and calls, no difference. One constant changed on purpose in a checked copy was reported at once.
- The VU0 programs' rounding mode is set once for a list of triangles, not for each program. The programs' plain sums are scalar
  now; `PS2X_VU0_VERIFY=1` against the interpreter: 10.8 million spheres and 2.2 million segments, no difference.

### What a native version leaves behind

More pieces are C++ as a whole (`src/game/sa_ee_native.cpp`, `sa_ee_scene.cpp`). Their numbers are the game's, made with the same
operations in the same order; what they do not keep is the work in between.

| Switch (`0` = the game's code) | Live: `natives .. on/off` | What |
|---|---|---|
| `SA_COL_TOUCH` | `touch` | the sphere against the triangles within reach: the whole VU0 program, four triangles at a time. The program itself runs only for a triangle that is touched or too close to call |
| `SA_FRAMES_NATIVE` | `frames` | RenderWare's frame hierarchy (0x344090 and the two walks below it) in one pass, without a guest call per bone and per product |
| `SA_VISIBLE_NATIVE` | `visible` | is an entity in view (0x231500), is it behind an occluder (0x3B4640), a point from an entity's space to the world (0x110310, 0x25F980) |
| `SA_PACKETS_NATIVE` | `packets` | room for the next packet of the list the game draws with (0x34E878), asked for every texture, matrix and light. The game builds the list in half of the scratchpad and lets DMA channel 8 copy a full half out; each of those went through six slow register accesses, and now is a plain copy. 5-9 -> 1-4% of the frame in the cities, 2 -> 0.5% in a casino |
| `SA_PARTICLES_NATIVE=1` (default off: the game can stand still when a packet fills up while particles are drawn) | `particles` | an effect's particles, moved (0x3CA6C0) and drawn (0x3CA7C0), with their properties (size, colour, wind ..) in one loop. Emitters with heat haze stay the game's. Two fifths less time for these two functions in smoke and fire: 1 to 3.5% of the frame there, nothing that can be measured on a quiet street |
| `SA_ANIM_NODE_NATIVE=1` (default off) | `node` | one association's node of an animation blend (0x105BA0): the keyframes' position and rotation at the time, the slerp (0x107650) and the sine in it (0x53B178), weighted. No measurable gain in the game |
| `SA_ANIM_BLEND_NATIVE=1` (default off) | `blend` | the blend's loop over its nodes (0x103080): all nodes in one call (no guest call per node), the sum and its normalisation, the output. No measurable gain in the game |

- Registers: after these functions a caller reads only the result (`$v0`) and what a function has to keep. That was checked over every
  call in the game's code: nothing reads another temporary register before writing it. Of VU0, programs read one register an earlier
  one left, `vf3` (a sphere that is outside all three edges of a triangle), so `vf3` is always what the game would have left. Temporary
  registers, the other VU0 registers and the stack below `$sp` may differ and are left out of the comparison; everything else is in it.
- DMA channel 8's address and length registers keep what its last real transfer left: the game writes them before every transfer and
  reads only whether one is running. A buffer that is full goes to the game's code, as do lists of an unusual kind.
- The check: `tools/ee_verify_check.py` (a game with `SA_EE_VERIFY=1 PS2X_IOP_RPC_ASYNC=0` through 11 scenes). Every call compares the registers and the bytes written; from time to time, and for
  the frames each time, all of main memory and the scratchpad are compared. With the sound driver's calls on their own thread (the
  default) its replies arrive in the middle of a check and show up as differences at 0x875EC0 .. 0x876990, also for pieces that write nothing.
  On foot, in a fight, in a car, on a motorcycle, in a boat and a plane, in a shop and a casino, at night and in rain, no other
  difference: 500,000 sphere lists (17 million triangles), 28 million points, 5 million view tests, 1.8 million occluder tests, 3,400
  frame hierarchies, 1.5 million packet requests. It did report a square root that was off by its last bit in the first version of the sphere test.
- The particles are compared with all of memory every time. `SA_EE_VERIFY_MB=64` with `SA_RAM_MB=64` copies only that much, for more checks
  in the same time, and `natives status` lists the properties and the ways of drawing that were compared. 80 of the disc's 82 effects played
  by name on land and at sea, fires, explosions, tyre smoke, rain, a sandstorm, water, weapons and vehicles: 20,100 comparisons, no difference.
- What that comparison cannot show: the game's own result stays, so a wrong byte outside the compared range is never drawn. The packet
  code once passed it with the GS tag in the wrong word (fades and 2D lost, the frame rate down to 40%). Since then the range starts at
  that tag, the calls compared with all of memory are picked at random (the first one due always was the same call of the pattern), and
  the tool plays a second game without the comparison, where the draw counts have to be the same with the C++ versions on and off.
- Speed (quick build, Mac, other programs running): with `natives time on` every call takes one of the two versions at random and is
  timed, so both meet the same load; `natives` prints the averages. The game's -> native, as a share of the frame, all pieces together:
  San Fierro 11 -> 7%, Los Santos 8 -> 4.5%, driving there 13 -> 8%, Las Venturas 19 -> 11%, a casino 19 -> 9%. Per call: the
  sphere list takes a third of the time, in view 55-60%, behind an occluder 20-80%, the frames 70-80%, a point by matrix 90%.
  Frame rates in turns (`natives all on|off`, 10 pairs a place), mean and standard error: casino +9.7 +- 1.6%, Las Venturas +4.9 +- 1.5%,
  San Fierro +15 +- 7%, Los Santos +9 +- 7%, driving +8 +- 6%. One piece alone is below that noise.
- The clock of the performance counters (`PhaseScope`, once per DMA kick) reads the counter register on ARM64 instead of asking the
  system, 1.4% of the thread on the Mac. `PS2X_PERF_CLOCK=0`: as before.
- The animation blend (`src/game/sa_ee_anim.h`, `SA_ANIM_NODE_NATIVE=1`, `SA_ANIM_BLEND_NATIVE=1`, both DEFAULT OFF: no measurable gain in the game; `natives node|blend on|off` needs the start switch). The loop over
  a character's animations (0x103080) calls, for each association, the node function (0x105BA0): two keyframes, the position and the
  rotation between them, and for the rotation the slerp (0x107650) with two sines. Each sine (0x53B178) is not a guest polynomial: it
  tests the size of the angle and calls the runtime's `sinf` / `cosf` stubs (LibC.cpp), and the native does the same calls with the same
  expressions. All of it uses the same `ps2_f*` / `ps2_v*` helpers in the same order, so the numbers are the game's for any input. Left to
  the game's code, before anything is written: a node whose time ran out (the keyframe advance, 0x105E30), a blend of the special kind
  (flag 8 with the object in `$gp+0xB0`), more than 24 associations, an angle of 2^22 or more, objects that overlap the callee's frames,
  an unaligned `$sp`. What a native leaves behind: `$v0` (0 after a node), VU0 `vf1`..`vf4` and the accumulator as the slerp's vector
  instructions leave them (`vf3`/`vf4` upper halves from `$a0`/`$v1`), the callee-saved registers. Not written: the converted functions'
  frames below `$sp` (the stack below `$sp` is dead, as everywhere in these checks), and the 8 cycles the EE clock charges for each
  inner call (a blend charges 32 cycles for each loop turn it would have run, as the other natives do). The quaternion to matrix
  function (0x10E8D0) was written too, and tested the same way, but is not hooked: it takes 21.5 ns against the game's 21.2 ns.
  Proof: `tools/anim_native_check.py` runs the generated original and the native in one program, 3,000,000 random cases a piece
  (zeros, -0, denormals, exponent 255, huge values, angles at 0, pi/2, pi, t = 0 and 1, nearly equal and opposite quaternions, objects
  overlapping each other and the frames, wild registers), the whole context but temporaries and all of memory: node 2.54 million done
  natively, 0 differences, blend 2.03 million, 0 differences, sine 2.70 million, 0 differences. Each is also checked to break
  (`--negative`: seven changes to the native, all caught). A microbenchmark (-O2, the caller's register setup included, the game's own
  second versions as the baseline): a node 94.7 -> 67.8 ns (1.40x), a blend of five nodes 409 -> 243 ns (1.68x). In the game:
  `tools/ee_verify_check.py` covers `anim node` and `anim blend` (the blend with all of memory compared). Game speed (round 2, 6 pairs a place, same build, game_ms, switch on minus off): node SF +0.21 +- 0.44 SD, LV +1.25 +- 0.82, LS -0.10 +- 0.24; blend SF +0.46 +- 0.35, LV +0.29 +- 0.75, LS +0.13 +- 0.22. The street load swung more than that between legs, so a gain above about 2-3 % is unlikely and a smaller one cannot be seen: the estimate of about 1 % did not show up, and both pieces ship OFF.
  Memory: the game keeps its blend blocks in the scratchpad (0x102930 passes 0x70000010 + 24 * n as the blend, its list is at `$sp + 192`
  on the stack), and the converted code reaches them through `ps2ReadChecked` / `ps2WriteChecked`, the slow path, for every word.
  The first version of the native took only main RAM, so it gave up on every real call (0 calls in the first verify run). Now every
  load and store of the native takes main RAM or the scratchpad in place (the scratchpad for accesses aligned to their size, as
  `PS2Runtime::Load32` does); the mirrors (0x20000000, 0x80000000, 0xA0000000 forms), unaligned or over-the-end scratchpad accesses,
  a debug watch and a pending DMAC handler (a 32-bit store to the scratchpad runs it) are left to the game's code, before anything
  is written. The verify run compares the scratchpad too (the node piece's outputs may be there, the blend with all of memory and the
  scratchpad). The unit test has a kind of case with the game's layout (blend in the scratchpad, stack at the top of memory, nodes
  and outputs in either memory) and fails when less than 70% of them are done natively. Microbenchmark with the blends in the scratchpad:
  node 103.6 -> 82.5 ns (1.26x), blend of 5 nodes 425 -> 289 ns (1.47x): the game's own version is slower there by the slow path.
  How the game reaches them: every caller of 0x105BA0 (0x103080, 0x103450, 0x1039B0, 0x104670, 0x1049C0, 0x104E70, in the converted and the
  second versions) and of 0x103080 (0x102930, converted and second version) calls through `dispatchGuestBranch`, i.e. through the function
  table that a hook replaces; no caller calls the C++ function itself. `tools/anim_native_check.py --hookable` shows that offline from
  the generated code (and fails on a direct call). A hook costs one more indirect call and a few loads (about 1-2 ns), which the game
  already paid for the call itself; it saves the guest calls inside (each charged 8 cycles to the EE clock by the dispatch, not charged
  here). Against the 20-27 ns (node) and 130-150 ns (blend of 5) measured, the hook is below 10%. `natives status` (and the end of
  `natives check`) lists for every piece whether its hook is installed, how often the game called it, how often it ran in C++ and,
  for the animation pieces, the lines of `sa_ee_anim.h` where the C++ version gave up and how often (`gaveUpAt(__LINE__)`);
  `tools/ee_verify_check.py` prints it when a piece never ran.
- Left to the game's code: an entity whose middle is behind an occluder (its model's corners are tested next), a matrix product with a
  number only the PS2 has, and a triangle where a product in the edge test is nearly zero but not zero.
- Not done: the pair test of two collision models (0x1239E0, 3,300 instructions that keep their state on the stack and in the
  scratchpad) and the sector scan around the tests above (0x2725E0, 0x271260, 0x271E10: mostly calls through the entities' own
  functions). Both already run with their registers in host registers. The
  rest of drawing an entity (materials, textures, lights, matrices) is spread over some 40 functions, none above 1% of the thread, and
  streaming is 1.4% altogether.

### The converted code's own machine code

What the compiler made of the busiest functions (Windows, clang 23) showed two things that every converted function pays for:

- A general register is 128 bits, nearly every instruction writes its low 64, and the next one read it through a 128-bit load. The
  processor cannot hand a fresh 8-byte store to a 16-byte load: the load waits until the store is in the cache. In 3 MB of code 295 of
  1,617 such loads followed the store directly or closely, and the value was mostly an address.
- A call to another function looked its target up in the function table and called through the pointer, so the compiler knew no
  callee: nothing inlined, nothing placed near its caller.

`runtime/ps2_guest_fast.h` changes what the converted code's macros expand to: registers are read at the width that is used, and a
call with a known address compares the table's entry with that address's own function and calls it directly. A hook in the table, the
slow path, the cycles charged and the checks after a call are as before. `cmake -DSA_GUEST_FAST=OFF` brings the old code back. The header is the
last one in the converted code's precompiled header; the phones' game packs are compiled without it.

`tools/guest_fast_check.py` compiles the same converted functions both ways and runs them on made-up registers and memory: registers,
stores, calls and memory of 2,800 functions were the same.

## Written, checked, off: three switches of 2026-12-18 (game thread)

The short version; the details are in "Draw lists read beside the game" and "What a native version leaves behind".

| Switch (unset = off) | Live, in a running game | What it does |
|---|---|---|
| `PS2X_GIF_CHAIN_ASYNC=1` | `gifchain on\|off` | reads the frame's texture list (GIF channel) on the draw list thread; also turns on the wait below |
| `SA_ANIM_NODE_NATIVE=1` | `natives node on\|off` | one step of the animation blend in C++ |
| `SA_ANIM_BLEND_NATIVE=1` | `natives blend on\|off` | the blend's loop in C++ (does the steps itself) |
| `PS2X_CHAIN_TEXTURE_WRITES=1` | - | a texture the game writes in place waits for lists still being read, for the main draw list too; `0` never |

- Why off: on one PC (Core Ultra 9 275HX, Windows; San Fierro, Las Venturas, Los Santos; 6 pairs a place) no gain could be seen. All
  three together, corrected for the street's load: +0.07 +- 0.19 ms a frame (95 %). A gain above 2-3 % is unlikely there.
- Why kept: they give the game's own results in the checks (0 differences), and slower processors have not been measured. A handheld is
  the case to try: the animation pieces remove work, the texture list only moves it to another thread.
- `natives node|blend on` works only when the game was started with the switch; `gifchain` works in any game.
- To measure: `python3 tools/pair_natives.py --exe build/sa.exe --iso DISC --data DIR --out FILE.json --side "gifchain on|off"` (several
  `--side`; `--alone` each by itself; `--dry-run` the minutes). Street traffic hides anything under about 3 %: compare legs of one game
  only, look at `worker_ms` beside `game_ms`, and take more pairs rather than longer ones.
- To check after a change there: `tools/anim_native_check.py`, `tools/ee_verify_check.py`, `tools/chain_async_check.py --only streets`
  (its rain stops are what found the film grain). They set the switches themselves.
- Before one of them becomes a default: a gain measured on that kind of machine, and a run of `chain_async_check.py` with `newgame`,
  which was never finished with the texture list on the thread.

## Profile-guided optimisation

The game is compiled with a profile: how often each branch and each call of the converted code and of our own ran in a tour of the game. The
compiler lays the code out so that what runs is together, inlines where it pays and leaves the rest small.

- The profile comes with the source, `game/profile/sa.profdata.z`. `tools/build.py` uses it in every ThinLTO build: nobody has to
  train one. Inside are the functions' names (`fn_<address>`, or ours), a hash of their shape and counters: no code, no data and no
  text of the disc. `python3 tools/pgo_profile.py --show` lists it. A converted function that never ran in the tour is in it with zeros:
  it is compiled small and placed apart.
- Off: `python3 tools/build.py --no-profile` (kept until `--opt lto`), or `SA_PGO=0` for one build. A compiler that cannot read the
  file builds without it and says so.
- One profile serves Windows, macOS and Linux, trained with clang 21 and read by clang 19 and newer: the names and hashes come from the source, not from the
  machine. Built with clang-cl (`SA_TOOLCHAIN=msvc`) our C++ functions have other names and are compiled as without a profile. Phones and
  tablets do not use it.
- A function whose branches changed since the training is compiled as without a profile; the others keep theirs. Train again after a
  change of the recompiler, of the converted code's macros (`ps2_guest_fast.h`, `ps2_runtime_macros.h`) or of
  `tools/fast_functions.py`: those change the shape of every function. A change in one of our own files costs that function's
  share only, so once a release is enough. `python3 tools/pgo_profile.py --fits` after a build compares.
- A new profile is a new compile command: the next update compiles the whole game again. Put one in with a release that does so anyway.

To train: `python3 tools/build.py --opt pgo --train /path/to/sa.iso` builds an instrumented game and runs `tools/pgo_train.py` (12
minutes, hidden and silent, with a test save and never yours): busy streets of the three cities and the country on foot, in a car and on
a motorcycle, rain at night, a shooting with the police, interiors, a helicopter, a boat, the pause menu, missions. Then `python3
tools/pgo_profile.py --pack build/pgo/sa.profdata`, with an llvm-profdata of clang 21 or older.

Game logic a frame (`game_ms`, Windows, Core Ultra 9 275HX, separate runs in turns, 2 of each; with default crowds at an equal number of
draws, because each run meets other traffic):

| | without both | `ps2_guest_fast.h` | and the profile |
|---|---|---|---|
| streets with people and cars (San Fierro, Las Venturas, Los Santos) | 6.82 ms | 6.44 ms (-6%) | 5.87 ms (-14%) |
| the same places with nobody on them | 4.01 ms | 3.72 ms (-7%) | 3.40 ms (-15%) |

Those runs had a profile without the functions that never ran; with them in it the program is 182 MB (190 without them, 167 without both
changes). The build takes as long as without a profile: 13 and a half minutes for everything on that computer, beside other work.

## Phones and tablets

docs/ANDROID.md "Speed on phones": the performance profiles (Battery / Balanced / High, picked at a handheld's first
start), the busy threads' cores and priorities, the Vulkan pipeline cache on disk, the compiler choices for the APK and
the game pack, and how to read these counters from a phone (`gamectl.py perf` through `adb forward`). The pitfalls of measuring a phone (probe off, god mode, warm-up, clock caps) are listed there; `tools/android_perf.py` runs the tour.

## Effects (tyre smoke, explosions, weather)

`tools/fx_perf.py` runs a hidden game on a scratch copy of the data and reads `perf` once a second through a scenario
(`burnout`, `donut`, `fx` = weather + explosions + fire, `gpu` = phases with the GPU timing log, `sample` = `sample(1)` idle / burning).
Measured on a loaded machine (load average 25-40, other builds running), LTO build, internal scale 2, MSAA, unlimited
frame rate, Grove Street, a car standing still with accelerate + brake + handbrake held (screen-filling tyre smoke):

- Default settings: 140 -> 122 fps over 12 s of burnout, `game_ms` 5.8 -> 6.8, `worker_ms` 5.3 -> 6.2, `gs_ms` 3.5 -> 4.0;
  draws unchanged (925), a few hundred vertices more. Another run: 156 -> 127 fps (`game_ms` 5.2 -> 6.6).
- With the settings of a player's sa.ini (view distance 300, traffic 300%: 2200+ draws, 55 fps) the same burnout moved
  nothing measurable (55 -> 55 fps); a 3600x2086 hidden window: 116 -> 113 fps, GPU time per frame 11.1 -> 10.3-11.7 ms.
  The smoke is not a GPU fill-rate cost here and adds no draws or VU1 programs; it is a ~1 ms rise on the game thread and
  the render worker that builds as the smoke accumulates and stays for seconds after the keys are released.
- Weather (rain, sandstorm, fog): `game_ms` +0 to +1.1 ms; explosions (car explosions twice a second): 71 -> 49 fps,
  `game_ms` 11.7 -> 18.7 (game logic: damage, vehicles and peds thrown); fire: no change.

## Frame interpolation: where the cost is

`display.frame_interp=1` costs fps in heavy scenes. Profiled with `sample` on a hidden game (countryside at 300 % view / lod
distance, 3600x2086 window, scale 2, quick build, about 3600 native draws a game frame, load average ~10), main thread:

| part | share of the main thread (busy 98 %) |
|---|---|
| executing frames (Metal encoding of every draw, constants, vertex uploads): one fresh frame plus 0.8-1.0 replays per game frame | 84 % |
| `prepareInterp`: draw descriptions (`describeNative`) + pairing (`interppair::pairDraws`) | 14 % (1.2-2.3 ms a game frame, 0.1-0.2 ms at 400 draws) |

So most of the cost is the replays (the frame is drawn again at the next alpha, which is the feature); the pairing is the part that
could be made cheaper without changing a pixel. Changes, all with the same result:

- The previous frame's sorted strict keys are kept from the last call (`Params::chain`: it is this call's `held`), pass 0 uses them
  as its candidate index (no second sort, no rebuild), and a draw whose key equals the held draw at its own index finds its
  group through a position table instead of a binary search; a key with one candidate skips the sorted window.
- `describeNative` and the sort of the current frame's keys run on the GS stage thread when the frame is finished
  (`Frame::interpEntries / interpKeys`, pure functions of the frame), so the main thread only swaps them in. This moves work
  to a thread that is waiting for the main thread anyway in these scenes; total CPU is lower too (see below).
- `SA_INTERP_FAST=0` runs everything as before (sorts and searches on the main thread); `SA_INTERP_FAST_TOGGLE=<file>` does it
  while the file exists (A/B in one run), `SA_INTERP_PRODUCE_OFF=<file>` keeps the new pairing but makes the descriptions on the
  main thread while the file exists.

Proof that the pairing did not change: `tests/interp_pair/interp_pair_ref.h` is a frozen copy of the pairing as it was;
`python3 tools/interp_pair_check.py` compares the shipped one with it frame by frame (pairings, shifts, camera delta bits, every
counter) on the synthetic street, on churn scenes and with every mode (chained, keys from the caller, not chained, `fast = false`):
0 differences. In the game, `SA_INTERP_VERIFY=1` pairs every frame both ways and counts the frames that differ
(`verify_diff` in `timing interp`): 0 of 1835 frames (night_grove + countryside, 3600x2086).

Measured (countryside, per game frame, same machine state, `timing interp` counters; the load changes every number, so read ratios):

| | old | new |
|---|---|---|
| main thread `prepare_us` | 1209 / 1466 / 1942 us | 533 / 677 / 816 us |
| of it pairing | 969 / 1149 / 1412 us | 494 / 634 / 761 us |
| of it describing | 199 / 271 / 468 us | 0 |
| GS stage thread (describe + key sort) | 0 | 346 / 373 / 582 us |
| synthetic 6000 draws, pairing alone (`tools/interp_pair_check.py`) | 1040 us | 570 us (470 with keys from the caller) |

fps with the legs alternating in one game (`timing interp 0|1` and the toggle files: off / old / new, four 8 s legs each, median): the machine was shared
with other jobs (run-to-run spread +-15 %), and no fps change is resolvable: countryside 300 %: off 85 / old 69 / new 63 and
off 82 / old 65 / new 65; night_grove: off 154 / old 130 / new 144 and off 107 / old 99 / new 84 (the last is one slow cycle).
The saving is ~1 ms of an 11-16 ms game frame at best, which this noise hides. Not changed: the replays themselves.

## Static world meshes on the GPU (d806 world program)

The native world hook for the prelit building program (VU1 d806, about 95 % of the world batches) used to decode every
batch on the CPU: int16 -> float, the day / night colour blend, the back-face pass, ADC strip bridging, then a 32 byte per
vertex copy into a transient vertex buffer that was uploaded again every frame. That was 27-34 % of the render worker's
busy time in heavy exteriors at 300 % draw distance.

Now the hook only hashes the batch's raw vertex quadwords (position, ADC != 0, uv, the used colour bits) and sends them
with the draw. The GS stage builds a triangle-list mesh once per hash into the mesh cache (`m_meshLru`, 12000 meshes): the
static ADC triangles are dropped there, each triangle carries its plane vector. The vertex shader (`vs_world_mesh`) does the
scaling, the day / night blend (the factors are constants) and the back-face pass: the strip triangle's determinant of the
homogeneous x, y, w is `dot(Q, P)` with Q from the draw's window matrix and P the triangle's plane vector, so all three
vertices decide alike and a culled triangle collapses outside the clip volume. Only shader features the other native
shaders use (float / uint attributes, `dot`, `trunc`, clip distances); no cull state, no geometry shader. Flat-shaded
(IIP 0) batches stay on the old path (the provoking vertex of a list differs from a strip's). `SA_WORLD_GPU_MESH=0`
switches back to the transient path; `SA_WORLD_GPU_MESH_TOGGLE=<file>` does it while the file exists (A/B in one run).

Measured on a loaded machine (load average 8-10), QUICK build (not LTO), the user's sa.ini, hidden 1280x720, scale 1, no
mods, 8 one-second readings after a 20 s settle, legs run back to back (new, old per distance). The world state changes
with streaming (draw counts differ between legs), so the honest column is worker microseconds per draw:

| scene | dist | old worker ms (draws) | new worker ms (draws) | us / draw old -> new |
|---|---|---|---|---|
| countryside | 100 % | 3.41 (1574) | 3.00 (1479) | 2.17 -> 2.03 |
| countryside | 200 % | 5.59 (1963) | 4.11 (2774) | 2.85 -> 1.48 |
| countryside | 300 % | 7.00 (3272) | 5.16 (2899) | 2.14 -> 1.78 |
| night_grove | 100 % | 3.08 (676) | 2.04 (728) | 4.55 -> 2.80 |
| night_grove | 200 % | 4.49 (1573) | 3.05 (1838) | 2.85 -> 1.66 |
| night_grove | 300 % | 5.66 (2184) | 4.59 (2456) | 2.59 -> 1.87 |
| downtown_day | 100 % | 1.96 (901) | 1.86 (670) | 2.18 -> 2.78 |
| downtown_day | 200 % | 1.95 (612) | 2.66 (916) | 3.19 -> 2.90 |
| downtown_day | 300 % | 2.15 (878) | 3.46 (1788) | 2.45 -> 1.93 |

Over the nine legs the worker's cost per draw fell from 2.59 to 1.92 us (-26 %). Heavy exteriors at 200-300 % gain 17-48 %;
frame rate follows only where the worker is the bound (the game thread and run-to-run spread are +-10 %). Parity: in-run
A/B (same frozen scene, toggle file) against the transient path, `>24` per channel differences not explained by frame to
frame motion: countryside 0.13 %, downtown_day 0.10 %, night_grove 0.02 %, water_pier 0.006 %, 4 Dragons casino interior 0.026 %;
what is left is the player and pedestrians moving between the screenshots (and the fps counter); the world is identical.
The cost that was left here (the hook copied 48 B per vertex into the GS stage queue every batch even when the mesh was resident)
is gone, see "Residency hint" below. `sa_bld_a` (the same strip structure) moved next, see below.

The full `tools/native_survey.py` scene list (37 scenes, interiors, vehicles, effects) ran to the end on the new path without a crash.

### The interior building program sa_bld_a on the same meshes

`sa_bld_a` (CCustomBuildingPipeline, VU1 0xd59b, `w00b0` 40000010) was untimed C++ (`sa_hle_untimed.cpp`). Its set-up block, back-face
pass and loops are d806's: everything after the in-place pass is d806's code shifted by 0x180 (checked instruction by instruction
against the d806 disassembly, branch targets and the `vi15` loop addresses shifted alike). Only the in-place pass differs: there is no
day / night blend, the colour is the raw int, `min(d975.xyz * d1020.x + col * d1019, 255)`, which is `vs_world_mesh` with both blend
factors 0 (night = the low byte of the colour word). So the hook that handles d806 takes it with another program test: the code in VU
memory must equal the generated `sa_bld_a` program, and the colour words must be bytes (a colour word above 255 declines the batch
to the untimed C++, the mesh and the shader model bytes). Same mesh cache, same shader, same constants. `SA_BLD_NATIVE=0` = the
untimed C++ as before; `SA_BLD_NATIVE_TOGGLE=<file>`: untimed while the file exists (A/B in one run).

Measured in one hidden run, quick build (not LTO), machine load average 3-10, in-run toggle, legs back to back (new, old, new, old,
new, old), 8 one-second readings per leg, mean of three legs per mode. The draw counts differ because the untimed program merges the
GS draws of a batch while the native path sends one draw per batch (so cost per draw is not comparable; worker ms and fps are):

| scene | worker ms new / old | fps new / old | draws new / old |
|---|---|---|---|
| 4 Dragons casino | 11.43 / 15.72 (-27 %) | 84.3 / 62.3 | 734 / 459 |
| Caligula's casino | 7.00 / 10.57 (-34 %) | 132.1 / 89.9 | 732 / 469 |
| mansion (game's start position) | 3.61 / 4.00 (-10 %) | 242 / 222 | 959 / 938 |
| countryside | 2.74 / 3.27 | 145.9 / 137.6 | 1900 / 2103 |
| downtown_day | 1.12 / 1.09 | 146.7 / 147.9 | 518 / 464 |

Exteriors hardly use the program (no change within the run-to-run spread). The mansion is `sa_bld_b` bound (its untimed C++ is 2.8 s
of every 5 s there), so it gains little. The 4 Dragons casino also runs two programs the VU1 interpreter still executes (`w00b0`
40000010 with `w1038` 34011000 and 01e81802, 1.0-1.5 M vertices per 5 s): the next thing to look at there.
Parity (A/B in one run, the idle camera kept off by a pad press before each shot): the share of pixels with a channel difference
> 24 between native and untimed is at or below the difference between two shots of the same mode (the moving pedestrians and
dealers): mansion 0.09 / 0.18 % (same mode 0.19 / 0.26 %), 4 Dragons 0.81 / 0.09 % (0.81 / 0.19 %), Caligula's 1.7 % (2.0 / 2.9 %),
countryside 1.0 / 0.9 % (1.9 / 7.2 %), downtown_day 0.6 / 0.7 % (0.9 / 1.4 %). The full `tools/native_survey.py` list (34 scenes)
ran to the end without a crash.

### The lit interior program sa_bld_b: CPU light pass, transient world draw

`sa_bld_b` (CCustomBuildingPipeline lit variant, VU1 0xd59b, `w00b0` 100c059e, 16 KB) was untimed C++ and is 59 % of the render worker
in the game's start position (the mansion hallway). It is not a d806 sibling: a vertex is four quadwords (position and uv as floats,
colour as ints 0..255, normal as ints / 128), the colour is lit in place, then ten output loops (chosen from `d1023`) cull, fog and
clip like d806's. The light block is `d976..978` (3x3 rotation), `d979` (translation, `.w` a scale), then lights from `d980` on, the
type in the `.w` word: 2 ambient (1 qword, colour * `d1020.x`), 1 directional (2 qwords, colour * `d1020.z` * max(n . -L, 0), L the
rotated direction times -`d979.w`), 0x80 / 0x81 / 0x82 positional (2 / 3 / 3 qwords: falloff `1 / |d| - 1 / R`, 0x81 a hard cone, 0x82 a
soft one), any other word ends the list. The result is `min(sum, 255) * d1019`. The hook (`bldBCompute` / `bldBSubmit` in
`sa_hle_world.cpp`) does that on the CPU per batch, culls strip triangles on the screen-space winding (as the output loops' cross
product does) and sends the batch as a transient world draw (scale 1, offset 0: the colour is final). A MSCNT whose set-up was handled
natively is handled natively (the VU registers were never computed); anything not decoded goes to the untimed C++ as before: mode&4,
clip variants other than mode&8 / !mode&4, `d1023.z != 0`, a morph weight (`d1020.w != 0`), a colour above 255, and positional lights
(decoded from the microcode, but they occur nowhere in the mansion, 4 Dragons or Caligula's, so they are unverified: `SA_BLDB_POSLIGHT=1`
turns them on). `SA_BLDB_NATIVE=0` = untimed C++ as before; `SA_BLDB_NATIVE_TOGGLE=<file>`: untimed while the file exists (A/B in one
run); `SA_BLDB_VERIFY=1`: the untimed C++ runs and its per-vertex colours are compared with the CPU light pass (lanes off by more than
1.01 are counted, `SA_BLDB_DUMP=<dir>` keeps the first bad batches); `SA_BLDB_LOG=1` prints batches, modes and light types.

Verify mode: 4.8 M batches / 257 M vertices over the mansion, 4 Dragons and Caligula's, 0 lanes off, worst difference 7.6e-5 (float
rounding). Only modes 9 (fog, no clip) and 0xb (fog, clip) occur.

Measured in one hidden run, quick build (not LTO), machine load average 4-5, in-run toggle, legs back to back (new, old, new, old, new,
old), 8 one-second readings per leg:

| scene | worker ms new / old | fps new / old | draws new / old |
|---|---|---|---|
| mansion (game's start position) | 1.92 / 4.18 (-54 %) | 369 / 210 | 1175 / 959 |
| Caligula's casino | 5.78 / 6.01 (-4 %) | 161 / 155 | 774 / 732 |
| 4 Dragons casino | 10.24 / 10.12 (+1 %, within the spread) | 94 / 95 | 735 / 734 |

(The draw counts differ because the untimed program merges the GS draws of a batch and the native path sends one per batch.) The casino
is bound by the programs the VU1 interpreter still runs (see above), not by `sa_bld_b`. Parity (A/B in one run, idle camera kept off by
a pad press before each shot), share of pixels with a channel difference > 24 native vs untimed against two shots of the same mode:
mansion 0.12 / 0.12 % (same mode 0.27 / 0.15 %), 4 Dragons 0.20 / 0.76 % (0.95 / 0.91 %), Caligula's 1.29 / 1.87 % (2.32 / 2.55 %).

### Residency hint: no vertex copy for a mesh the renderer already holds

After the meshes moved to the GPU the hook still hashed each batch and copied its 48 B per vertex into the GS stage's queue, where the stage
ignored them for every mesh it already had (a countryside frame sends 2000-3000 batches of about 1200 distinct meshes). Now the render worker
keeps the set of world meshes it has sent. A batch whose mesh is in the set sends the draw's meshKey and constants only
(`GSNativeDraw::worldResidency` 2); the first send of a mesh carries the vertices (1) and the stage creates the mesh before anything that can
end the draw early.

Why a wrong hint cannot drop a draw: the worker -> GS stage queue is one ordered FIFO, so a mesh sent earlier exists when a later hint is
handled. The stage never evicts a mesh sent that way (its own LRU skips them); only the worker releases meshes (the oldest quarter once the set
passes `SA_WORLD_MESH_CAP`, default 11000), through the same FIFO (`GS::releaseWorldMeshes`), and it forgets a mesh before it can hint it again.
A release is advisory: a mesh the frame being recorded still draws is kept (then the stage's LRU owns it until it is sent again). Only the render
worker thread hints; another thread sends vertices as before. If the stage ever lacked a hinted mesh it counts it
(`gsHwWorldHintMisses`) and the worker forgets its whole set; the counter was 0 in every run below, also with `SA_WORLD_MESH_CAP=200`
(15 M releases and re-sends in one run). `SA_WORLD_MESH_HINT=0` = every batch sends its vertices and the stage's LRU owns the meshes, as before
(`SA_WORLD_MESH_HINT_TOGGLE=<file>`: old behaviour while the file exists; `SA_WORLD_MESH_STAT=1` logs the counts).

Measured in one hidden run per distance, QUICK build (not LTO), machine load average 10-14, in-run toggle, legs back to back (new, old, new, old),
8 one-second readings per leg, mean of the legs, 1280x720, scale 1, no mods (after merging main, commit b4e899ca):

| scene | dist | worker ms new / old | fps new / old |
|---|---|---|---|
| countryside | 100 % | 5.47 / 7.49 (-27 %) | 75.0 / 78.7 |
| countryside | 300 % | 5.81 / 10.48 (-45 %) | 101.2 / 71.5 |
| night_grove | 100 % | 2.18 / 3.41 (-36 %) | 187.0 / 174.0 |
| night_grove | 300 % | 6.25 / 8.39 (-25 %) | 103.0 / 86.5 |
| downtown_day | 100 % | 3.81 / 5.08 (-25 %) | 53.2 / 53.3 |
| downtown_day | 300 % | 2.27 / 3.12 (-27 %) | 123.9 / 121.9 |
| 4 Dragons casino | 100 % | 13.26 / 16.67 (-20 %) | 73.4 / 58.0 |
| 4 Dragons casino | 300 % | 13.99 / 16.43 (-15 %) | 69.2 / 58.7 |
| water_pier | 100 % | 4.08 / 4.49 (-9 %) | 225.0 / 214.8 |
| water_pier | 300 % | 4.90 / 5.09 (-4 %) | 181.4 / 158.9 |

(The legs of one scene see different world states while it streams, and other processes' load moves the absolute numbers by +-10 %; the sign
was the same in every scene and in an earlier run before the merge: -31 / -41 % countryside, -38 / -40 % night_grove at 100 / 300 %.)
Parity (A/B in one run, idle camera kept off): the share of pixels with a channel difference > 24 between new and old is at or below the
difference between two shots of the same mode in every scene (countryside 1.1 / 0.9 % at 100 % against 1.9 / 10.1 % same-mode, 6.9 / 8.4 %
at 300 % against 2.2 / 6.2 %; night_grove 0.3 / 0.1 %; downtown_day 2.9 / 2.4 % against 2.3 / 4.2 %; casino 0.2 / 1.6 %; water_pier
0.3 / 0.9 %: moving pedestrians, dealers and the fps counter). The full `tools/native_survey.py` list (34 scenes) ran to the end without
a crash (misses 0, 7520 meshes resident).

## The sound processor on its own thread

The emulated IOP (the PS2's second processor: sound driver, streaming) and its SPU2 mixer used to run on the game thread,
a little at every checkpoint. They now have a thread of their own (`PS2X_IOP_THREAD=0`: as before). It follows the host
clock, makes at most 30 ms of sound ahead and goes on mixing while the game thread is held up, so a long frame no longer
empties the audio buffer. What the IOP sends back reaches the game's memory at the same checkpoints as before.

Most of the cost was not the mixing but the game's calls to the sound driver: several per frame, each 0.15 ms of
interpreted driver code. The game does not wait for them (on the console they run on the IOP while it goes on) and asks
for their state before it reads the answer, so they run on the IOP's thread as well (`PS2X_IOP_RPC_ASYNC=0`: on the game
thread). When the game asks too early it waits for the rest, or runs the call itself if it has not started. All other
calls still answer at once: they run on the game thread between two slices of 0.25 ms of IOP time.

`PS2X_IOP_STATS=1` prints a line every 5 s in both modes: the IOP's own time ("busy", without the calls), the game thread's
time in calls and in asking for their state, how many calls it gave away, how often and how long it waited. A hidden test
(Mac, quick build): 360-790 ms of every 5 s before, under 20 ms now. In `gamectl.py perf`, `iop_ms` is the game thread's share only.

The processor itself runs plain instructions, those that touch only registers and RAM, in one go up to the next thing that is due
(`IopCpuCore::runPlain`); it looked for interrupts, imports and finished transfers after every single one. `PS2X_IOP_PLAIN=0`: one by
one, as before. `=verify`: both ways, compared, with a line in the log every 262,144 runs. `python3 tools/build.py --iop-tests` compares
them on made-up programs. The thread wakes every 2 ms instead of every 1 ms; a request of the game wakes it at once.

## Windows' power saving

Windows may run the threads of a program that is not in front at a lower speed. `SA_HIGH_QOS=1` asks it not to. It is off: measured on a
GPD Win Mini (hidden window, 120 fps cap, 6 rounds in turns in two cities) neither the whole process nor each thread at high speed
differed from Windows' own choice by more than the noise (-1.5 to +4.5 fps, +- 2 to 6). What decides there is the 12 W the whole
chip may use: the clock falls to about 75 % while a busy street is drawn. Compare processor time only at the same clock.

## VU1 packets recorded whole, and other work on the render worker and the GS stage

Two threads behind the game thread have to fit into a frame as well: the render worker (VIF1 chain, VU1 programs and their native
versions) and the GS stage (GIF packets to draws). What was taken out of them (2026-12-16):

- **PATH1 packets recorded whole** (`GS::processGIFPacket`, `submitPackedKick`, `HwBackend::recordPacked`). The front end took the
  VU1 programs' packets register by register, and for every triangle it copied the GS state, built the draw state and compared it
  with the last one. A PACKED tag of ST, RGBAQ and XYZF2 is now recorded at once, one state for the packet. The tree and grass
  program is what counts: it sends ST, RGBAQ, XYZF2 and then three times ST, XYZF2 in one loop (nine registers), 14,000 to 70,000
  vertices a frame. `PS2X_HW_PATH1_PACKED=0`, live `path1packed 0|1`; `PS2X_HW_PACKED_VERIFY=1` records every packet both ways.
- **Lighting of cars and people with vector instructions** (`shadeBatch`, sa_hle_vehicles.cpp): four lights at once, the bytes the same as
  the scalar code's. `SA_NATIVE_VEHICLES_SIMD=0|verify`, live `hle vehsimd 0|1|2`.
- **Cut cars drawn natively**: a car at the picture's edge or close to the camera ran the program's clip loop on the CPU; the GPU
  cuts it now. `SA_NATIVE_VEHICLES_CLIP=0` (live `hle vehclip 0`): as before. The outline is the same, but the shine on a cut
  panel differs by up to about 8 of 255, because the program rounds its colours again at the cut.
- **Palettes copied by rows** (`LoadClutFromRect`), `PS2X_GS_CLUT_ROWS=0`; **plain UNPACKs written directly** (`unpackBlend`),
  `PS2X_VIF_UNPACK_PLAIN=0`. Both have a verify mode (`PS2X_HW_CLUT_VERIFY=1`, `PS2X_VIF_UNPACK_FAST=verify`).
- **Draw pipelines made ahead** (`warmPipelines`): a driver compiles a pipeline when something is first drawn with it. The 46 the
  game used on a tour of the map are drawn once, with a triangle without area, in the first frames. `PS2X_HW_WARM_PIPELINES=0`.

- **PATH3 packets from the chain's own buffer** (`flushMaskedPath3Packets`, ps2_memory.cpp): the game sends its textures over PATH3 behind a
  mask, about 3 MB a frame in a city. Each packet was copied out of its chain, into the GIF arbiter and to the GS stage; now the last
  copy is the only one. `PS2X_GIF_PATH3_IN_PLACE=0`; `=verify` compares every packet with a copy made the old way.
- **Strips and the back-face test of people without a branch per triangle** (sa_hle_vehicles.cpp): which triangles are culled cannot be
  predicted. `SA_NATIVE_VEHICLES_STRIP=0|verify`, live `hle vehstrip 0|1|2`.
- **A cheaper content key for world batches** (sa_hle_world.cpp): two wide products a vertex instead of ten narrow ones.
  `SA_WORLD_QUICK_KEY=0|verify`, live `hle worldkey 0|1|2`.

- **PATH3 packets by address** (`flushMaskedPath3Packets`, ps2_memory.cpp; `kGsGifRef`, gs_frontend.cpp): the last copy, into the GS stage's
  ring, is gone too. The stage reads the packet in the chain's buffer, and the buffer goes back to the pool on that thread, behind its last
  packet. Off by default; `PS2X_PATH3_BY_REF=1` switches it on, `=2` sends the copy as well and compares; live `workermem path3 0|1|2`. Render worker, switched in one run (PC, 12
  rounds): San Fierro 8.95 ms, -0.59 +-0.21; Las Venturas 8.45, -0.35 +-0.23; Los Santos 4.90, -0.88 +-0.11. The GS stage stays the same.
- Tried and taken out, no gain at three places: a GS ring of 8 or 16 MB instead of 64, fetching the VIF1 chain 1 KB ahead, and setting the
  rounding of the untimed VU1 programs in MXCSR alone.

- **Draw on a second core** (before: Faster frames; `graphics.draw_ahead`, sa_pardraw.cpp; on by default on computers): a frame is drawn on a second thread while the game works out the
  next one. PC, optimised, no frame cap, the same run switched back and forth: 4 logical processors +7 to +11 % frames (fast cores) and +19 % (slow cores), 6:
  +21 to +24 %, 2: 7 to 19 % fewer, so it is off below 4. Where little is drawn (desert, sea) the hand-over costs more than it saves, about 1 ms; a trial in
  short turns notices and the game goes on alone. Mac M5 Pro (3600x2260, MetalFX from
  67 %, draw distance 300, no cap, eight mods): no gain, switched back and forth in one run (San Francisco 0.995, Los Santos 0.987 of the frames): the graphics
  chip is the limit there, and the game goes on alone.
  Input to picture: the same with a cap of 30 or 60 (66.7 and 50.1 ms either way), about 5 ms more without a cap.
  The build it needs costs nothing measurable with the setting off (game thread's cycles a frame, two builds side by side in three cities, swapped: 0 and +2 %).
  `SA_PARDRAW=0`.

`worker_ms` and `gs_ms` no longer contain the time a thread waits for the next one (the worker for a full or undrained GS stage, the GS
stage for the frame queue), so they cannot be compared with numbers from before.

Paired on / off in one run, fixed camera, default crowds, 24 legs of 0.8 s, quick build, Apple M-series (mean of the differences and its
standard error):

| place | `path1packed`: gs_ms off / on | difference | `vehclip` (off by default): worker_ms off / on | difference |
|---|---|---|---|---|
| LV strip, night | 4.18 / 3.98 | -0.20 +-0.06 | 5.21 / 4.98 | -0.23 +-0.16 |
| countryside, day | 2.73 / 2.03 | -0.70 +-0.03 | 2.68 / 2.72 | +0.04 +-0.02 |
| Idlewood, night | 2.77 / 2.41 | -0.36 +-0.06 | 3.12 / 2.72 | -0.40 +-0.16 |
| San Fierro, day | 3.96 / 2.93 | -1.02 +-0.04 | 5.05 / 5.12 | +0.07 +-0.09 |

`vehsimd`: worker_ms -0.24 +-0.09 (strip), -0.05 +-0.02 (countryside), -0.09 +-0.03 (Idlewood), -0.13 +-0.03 (San Fierro). The palette and UNPACK
changes and the pipelines have no paired timing.

The fast untimed versions, the strips and the world key together (2026-12-17, `untimed fast`, `hle vehstrip`, `hle worldkey`; same method, 12 pairs of
1.1 s, other work on the machine), worker_ms off / on:

| place | off | on | difference |
|---|---|---|---|
| LV strip, night | 3.68 | 2.88 | -0.80 +-0.07 |
| LV strip, further north, night | 4.53 | 3.17 | -1.36 +-0.08 |
| San Fierro, day | 3.13 | 1.92 | -1.22 +-0.09 |
| countryside, day | 4.88 | 2.69 | -2.19 +-0.04 |

Alone on the strip: the fast versions -0.59 +-0.07, the strips -0.58 +-0.11, the world key -0.03 +-0.07 (no measurable gain). PATH3 without copies and
the programs recognised by their used words are switches read at the start, so they have no paired timing. In front of the Four Dragons casino,
where the interpreter ran two images of a building program, two runs of one build gave 3.3 ms with all switches off and 1.8 with all on.

## Fewer calls per draw

A city frame has about 3,000 draws. What each of them cost on the render worker, the GS stage, the main thread and in the driver (2026-12-17):

- **One pass where no pixel can fail the alpha test** (`everyPixelPasses`, gs_hw.cpp). The game leaves the alpha test on for the world, the cars and the
  people, with "failing pixels: colour, no depth", so each of them was drawn twice: the passing pixels, then the failing ones. The smallest alpha of the
  texture and of the vertex colours says when nothing can fail; then the second pass is left out. Trees, fences and fading objects keep both.
  Off by itself in one case: Windows, a GPU that sits in the processor, and a game frame rate above 60. Paired, 2026-12-17: at 60 fps it saves a GPD Win
  Mini power (Las Venturas 9.8 -> 7.9 W), but at 120 the city fell from 103 to 98 fps, as Windows lowers the clock when there is less to do. A laptop
  with a card of its own gains (no limit, Las Venturas 158 -> 179 fps, San Fierro 205 -> 224).
  `PS2X_HW_ONE_PASS=0`, `=1` (always), `=verify` (the left-out pass is drawn in white), live `gsonepass 0|1|2`.
- **One pass for effects that write no depth** (gs_hw.cpp). Clouds, fog, smoke, water and glows have the same alpha test but write no depth, so a
  failing pixel is drawn exactly like a passing one. They took two passes and shaded every pixel of every layer twice. High up the low clouds alone were
  17.2 of the 41.4 million pixels shaded for the world; now 8.5. `PS2X_HW_FLAT_PASS=0`, live `gsflatpass 0|1`.
- **Opaque draws without blending** (`opaquePixels`, gs_hw.cpp), **on for Apple, off elsewhere**. The game draws the whole world with blending and the
  alpha test on. A draw that cannot be see-through goes out without either, with a shader that never throws a pixel away (`SOLID`
  in gs_draw.hlsl). Apple's GPUs then skip what is hidden behind it: on a Mac (M5 Pro, 3600x2260, no mods, 2026-12-20) 5 to 10 % less GPU time in open country and at the beach, 8 to 23 % in the cities and the woods; same pictures in ten places, day and night (what differs also differs from one frame to the next: traffic lights, people). Phones with other GPUs could gain too, not measured. A desktop card gains nothing (2026-12-20: 1.87 -> 1.91
  ms). `=verify`: a pixel that was see-through after all is white. `PS2X_HW_SOLID=0|1`, live `gssolid 0|1|2`.
- **A mod's opaque texture counts as opaque** (`modTexture`, `HostTexture::minAlpha`, gs_hw.cpp). Nobody had looked at the alpha of a mod's textures, so
  every wall and road a mod retextures was drawn in two passes with blending, and on a Mac nothing behind it was skipped. Now the smallest alpha of the
  mod's pixels decides, as for the disc's own textures; map objects and cars a mod brings as PC models too. With a snow mod that retextures the whole map,
  San Fierro, same standing picture (Windows PC, 2412 x 1508, 2026-12-20): 6.6 -> 2.9 million pixels shaded at 1376 draws; the picture is the same.
  `SA_MOD_OPAQUE=0`, live `gsmodopaque 0|1`.
  It does not help leaves: a mod that puts five trees into each other (Xmas MegaPack, Grove Street) shades 45 to 70 million pixels a frame with the
  camera between the branches (5 to 9 without the mod), and no more than without the mod 15 m away. Those leaves really are see-through. Tried and taken
  out: the second pass of such draws with a stricter depth test (0 to 12 % fewer pixels, soft edges at risk).
- **The batches of one mesh are one draw** (`joinStrip`, gs_hw.cpp). A car or a person comes in VU1 batches of 20 to 80 vertices with the same state and
  constants. The next strip goes on at the end of the last one. Not with frame interpolation or motion vectors (they pair the batches), and not where a draw
  takes two passes. `SA_JOIN_STRIPS=0`, live `gsjoin 0|1`.
- **Strips with indices** (`submitStrip`, sa_hle_vehicles.cpp). A strip with gaps names each vertex about three times; the vertices now go through the queues once,
  with 16-bit indices behind them. `SA_INDEXED_STRIPS=0|verify`, live `hle vehindex 0|1|2`.
- **Direct3D 11: a pass's draws handed over together** (rhi_d3d11.cpp). Every state was set before every draw, and each change of the constants was a
  `Map(DISCARD)`. The draws wait until something else needs the device; then one `Map` writes all their constants into a ring, and only state that differs is
  set. Needs Direct3D 11.1 (Windows 8). `PS2X_D3D11_BATCH=0`, live `d3dbatch 0|1`. Vulkan and Metal already worked this way.
- The frame's vertex buffers are written straight into the upload memory on Vulkan and Metal (`BufferDesc::everyFrame`), not through a copy.

The four switches off / on in turns in one run, Windows PC, cap 90, 2560 x 1600, 10 pairs, processor ms a frame:

| place | all threads | main thread | driver thread | render worker | GS stage |
|---|---|---|---|---|---|
| LV strip | 30.98 / 26.60 (-4.38 +-0.54) | 4.05 / 2.52 | 3.08 / 0.80 | 6.19 / 5.87 | 6.29 / 6.23 |
| San Fierro | 23.28 / 19.99 (-3.28 +-0.59) | 2.75 / 1.61 | 2.09 / 0.49 | 4.42 / 4.24 | 4.49 / 4.46 |

On a GPD Win Mini (Ryzen 7 8840U) look at watts, not at milliseconds: with less to do the chip clocks lower, and every thread then takes more ms for the
same work (Windows' clock counter keeps saying 99 %). Strip, cap 60: 11.3 W / 8.9 W for the whole chip (-2.33 +-0.36, 8 pairs). Without a cap
the frame rate stays about the same there at 1.6 W less when nothing else runs, and is higher when the chip is at its power limit.

Tried and taken out: palettes kept between loads (correct in 3.5 million loads, but GS stage -0.13 +-0.10 ms in the Strip, +0.13 +-0.11 in San Fierro).

To see what a view costs the GPU on Windows: `PS2X_GPU_TIMING=frame` times the passes only (true milliseconds), `=pixels` also counts the shaded
pixels per kind of draw. The default times every draw, and with 4,000 of them the timer itself is most of the result.

From a helicopter over San Fierro at 23:22, 2412 x 1508 drawn and FSR to 3600 x 2250, gaming PC, 2026-12-20 (GPU ms a frame, draws):

| draw distance | helicopter | street |
|---|---|---|
| 100 | 0.96, 689 | 0.81, 1301 |
| 125 | 0.99, 990 | 1.11, 1162 |
| 200 | 1.27, 2089 | 1.19, 2444 |
| 300 | 1.87, 3781 | 1.7 to 2.7, 3989 |

The effects after the world are 0.25 ms of that, distant lights about 0.04, one pass for the low clouds saves 0.12.

The same view on a Mac (M5 Pro, 2412 x 1508 to 3600 x 2260 with MetalFX, no frame cap, draw distance 300, 2026-12-20), frames a second:

| | no mods | many mods |
|---|---|---|
| street | 103 | 66 |
| helicopter, clouds in two passes | 72 to 75 | 56 to 61 |
| one pass (the default now) | 81 to 82 | 63 to 66 |
| one pass and `PS2X_HW_SOLID=1` | 84 to 88 | 67 |
| no low clouds | 93 | 73 |


## Explosions near the camera

A helicopter or car that blows up right in front of the camera is 30 to 100 layers of see-through fire and smoke over the whole picture. The processor
does nothing special then, and there are no extra passes or copies to speak of: it is only shaded pixels. Two things (2026-12-20, gs_hw.cpp `trimEffects`):

- **Sprites cut to what shows** (gs_fx_trim.h). A smoke sprite is a square with a round picture in it. It is cut to an octagon around the texels that can
  change a pixel at the sprite's own strength. About a third fewer pixels, the same picture. `PS2X_HW_FX_TRIM=0`, live `gsfx trim 0|1`.
- **Thick layers at half the width and height** (`beginHalfEffects`). Only when a run of them still covers the picture more than twelve times, and only
  sprites whose texels are larger than a pixel. They are drawn over a small copy of the picture with its depth, and then taken back, each
  pixel from the small ones at its own distance, so a wall or a rotor blade in front keeps its sharp edge. Not with MSAA and not below twice the PS2's
  size. `PS2X_HW_FX_HALF=0`, live `gsfx half 0|1`.

The same stopped moment, Windows PC, 2412 x 1508 drawn, no mods; "difference" is the mean over the picture against before:

| helicopter | before | cut | cut and half size | difference: cut / both |
|---|---|---|---|---|
| from 5 m, million pixels shaded | 410 | 287 | 129 | 0.0001 % / 0.05 % |
| from 15 m, GPU ms | 1.30 | 1.08 | 0.92 | 0.001 % / 0.12 % |

The most million pixels a frame in the 4 s after the explosion (the whole frame, about 55 without one; each explosion is a little different):

| camera | helicopter before / now | car before / now |
|---|---|---|
| 5 m | 297 / 140 | 265 / 152 |
| 15 m | 222 / 155 | 140 / 84 |
| 40 m | 82 / 65 | 53 / 47 |

`gsfx` says how often the last frame's effects cover the picture. `PS2X_GPU_TIMING_MS=200` makes the GPU timer report five times a second (default
every 5 s), so something this short shows up. Not measured on a Mac yet.


## The grass on the ground

A field of wheat seen from inside is many layers of half see-through plants over the whole picture: three to four times the shaded pixels of everything
else together. That is the PS2 game's own grass near the camera. Its reach hardly matters (walked in from 90 units: the game's own grass 199 million
pixels, ours at draw distance 100 / 150 / 300 %: 160 / 174 / 160). The game draws each plant with an alpha test that keeps the colour of the pixels that
fail, so the renderer draws it twice: once with depth for the pixels that pass, once without for the others. Two steps that change nothing
in the picture (2026-12-20, gs_hw.cpp `trimGrass`, `grassDraw`):

- **Each of the two passes gets only the triangles that can show in it.** Two thirds of the triangles lie outside the picture, and most of the rest are
  too see-through to pass the test anywhere. `PS2X_HW_GRASS_PASS=0`, live `gsgrass pass 0|1`.
- **A shader of its own** (`ps_grass`), without the choices every other draw needs. `PS2X_HW_GRASS_SHADER=0`, live `gsgrass shader 0|1`.

For weak chips, Grass: Simple (the Battery profile) draws one pass without depth: `PS2X_HW_GRASS_FLAT=1`, live `gsgrass flat 0|1`. Thick wheat
looks softer, and patches of ground no longer show through it.

On phones and tablets the Balanced profile (an A17 Pro iPad, Adreno 640 to 725, Mali-G7xx) starts with Grass: Simple too (0.1.3, issue 68: an iPad mini 7
dropped frames walking in grass at render scale 2x and up). Wheat costs by pixels, and render scale 2x to 3x is four to nine times the pixels of a
2266 x 1488 screen; the setting is the player's to change, and High keeps On.

Windows PC, 2412 x 1508 drawn, stopped world, no mods, million pixels shaded by the grass in one frame:

| place | before | now | Simple | everything else |
|---|---|---|---|---|
| wheat, draw distance 300 % | 157 | 121 | 91 | 57 |
| wheat, draw distance 100 %, no anisotropic filter | 148 | 114 | 87 | 50 |
| wheat at night | 164 | 131 | - | 57 |
| meadow near Angel Pine | 36 | 16 | 15 | 49 |

"Before" and "now" are equal to the last bit in all of them. Tried and left out: plants cut to the part of their texture that shows (up to 66 of 255 off in a few
pixels, from the new corners' rounding), near plants at half size (their order changes, so they would pop while walking), and
fewer plants (bare ground with straight edges).

## GS stage: palettes and texture bytes

Two savings on the thread that turns the PS2's drawing packets into draws (2026-12-20, gs_hw.cpp). Both are **off by default**: they ran on one
Windows PC only. Live: `gsstage clut|keep 0|1`.

- **Palettes read inside another upload** (`clutInsideUpload`), `PS2X_HW_CLUT_INSIDE=1`. The game sends an 8-bit texture's palette to a later line of the
  texture's own place in video memory. The renderer only found palettes that were sent to a place of their own; for the others it wrote about 150
  waiting uploads a frame into the emulated video memory, just to read the palette back. Now the palette is read where it lies.
  `PS2X_HW_CLUT_VERIFY=1` loads every palette both ways and compares.
- **Texture bytes kept from frame to frame** (`keptUpload`), `PS2X_HW_UPLOAD_KEEP=1`. The game sends 2 to 3 MB of textures a frame, the same ones again and
  again, and each was copied into a queue that is nearly never read. Bytes that came before are kept (32 MB at most), and the queue refers to them.
  `PS2X_HW_UPLOAD_KEEP_VERIFY=1` compares.

Switched by turns in one run, the world held still, no mods, cap and vsync off, 20 pairs of 1 s (`gs_ms`, median; mean difference without the
highest and lowest sixth, and its standard error; other games and builds ran on the PC):

| place | before | both on | difference |
|---|---|---|---|
| San Fierro | 6.30 | 5.55 | -0.66 +-0.05 |
| Las Venturas | 4.15 | 3.35 | -0.68 +-0.03 |
| Los Santos | 4.05 | 3.40 | -0.64 +-0.02 |

The palettes alone: -0.66 +-0.09 / -0.83 +-0.10 / -0.59 +-0.09 in a run with more load; the kept bytes alone, with the palettes on: -0.15 / -0.12 / -0.17,
each +-0.02 to 0.04. The frame rate does not change where the game thread is the limit.

Tried and taken out, no gain: the block lists of the upload rectangles and of the textures made once and kept (Las Venturas -0.01 +-0.02 ms), a palette load
that repeats the last one left out (10 to 27 % of the loads; -0.01 +-0.05 ms), the queue's lists for each block without heap memory (-0.06 to +0.05 ms).

## Frame pacing under a cap

With a cap the game thread starts a frame so early that it is ready at its present. How early used to be a share of the frame time; a
frame that came a little late then waited for the next present, and a busy street at a 60 fps cap showed 30 for a moment. Now the lead is
what building a frame took lately (the worst case, fading) plus 1.5 ms, and a late frame is shown as soon as it is there. On a GPD Win
Mini 2025, middle of Las Venturas, cap 60: 54 fps with drops to 30 before, 60 with a lowest second of 60 after.

Windows' best timer wakes about half a millisecond late, so the last 0.5 ms are spun; a longer spin costs processor time that a handheld
needs for the game.

## Vulkan on Intel graphics (Windows)

Vulkan on Intel's graphics in the processor was much slower than Direct3D 11 (30 against 80 fps in a 2560x1600 window). The cause was
push descriptors with Intel's Windows driver (101.8626): every draw pushes its buffers and textures, and there each push cost about
2.5 us of the render thread (3 to 4 ms a frame at 1,300-1,700 draws) and made the graphics chip's frame about 1.5 times longer. That
driver also needs every binding in every push (`SA_VK_PUSH_ALL`, else a black picture), but fewer bindings did not make a push cheaper.
A descriptor set a draw, the path phones without push descriptors use, costs much less there, so Intel's Windows driver now gets it.
`SA_VK_PUSH_DESCRIPTOR=1` = pushes, as before. Other drivers (NVIDIA, AMD, Mesa on Linux, MoltenVK, phones) are unchanged.

Windows PC, Core Ultra 9 275HX with Intel(R) Graphics, hidden 1920x1080 window, Render scale 2x, uncapped, no mods, test save `outside`,
optimised build; runs one after the other, two rounds (other games ran on the RTX at the same time):

| Intel graphics | fps (median of 20 s) | game_ms | GPU ms a frame (`PS2X_RHI_GPU_TIME` / `PS2X_GPU_TIMING=frame`) |
|---|---|---|---|
| Vulkan, pushes (before) | 139 / 164 | 5.3 / 2.8 | 6.9-7.2 |
| Vulkan, a set a draw (now) | 282 / 209 | 2.6 / 3.1 | 3.9 |
| Direct3D 11 | 267 / 213 | 2.8 / 3.8 | 5.9-6.3 |

The picture is the same (screenshots compared; only the people walking differ). RTX 5090 with Vulkan keeps pushes: 200 and 240 fps in two
runs, within the noise of a shared machine. Not measured: a visible window or full screen on Intel (the first report's 30 fps was one;
hidden runs have no swapchain), Mesa's Intel driver on Linux, other Intel driver versions.
