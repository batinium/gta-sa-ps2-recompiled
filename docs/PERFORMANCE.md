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
- `PS2X_CHAIN_ASYNC` is off by default (see docs/PS2RECOMP_PATCHES.md).
- Counters from `gamectl.py perf`: `game_fps`, `frame_ms`, `worker_ms` (render worker), `gs_ms`.

Frame rates above 30: Settings (F2) > Display > Frame rate > Game frame rate offers 60 / 120 / 144 / 240 / unlimited, paced on the host clock (the game measures its frames, so the speed stays the same). The game's own CPU work grows with the rate, so the limit is the machine; frames are not interpolated, and boats, helicopters, particles and water have not been checked at high rates.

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

- At frame cap 30 (VBlank pacing) the VBlank between two game frames shows the same picture; it is not presented
  (one present per game frame, even frame times on a 120 Hz ProMotion screen; before, the copy made the display show
  the frames 29 / 37.5 ms alternately). `SA_PRESENT_DEDUP=0` (or `perfab dedup 0`) = the old double present.

Diagnostics: `PS2X_RHI_STATS=1` (GPU time, CPU waits, resolves, copies per frame), `PS2X_RHI_GPU_TIMING=1` (GPU time per
encoder by kind, target size, render area and pass label, every 5 s), `gamectl.py perfab all 0|1` (the five switches above
while running). Encoder timestamps and command-buffer times are wall spans: with other GPU work on the machine they grow;
Instruments' Metal System Trace (`xcrun xctrace record --template 'Metal System Trace' --attach <pid>`) gives the process's
own GPU intervals.

## Above 100 fps: code written for the PS2's step floor

The game measures each frame and moves everything by a step (1.0 = 20 ms) that the PS2 never let fall below 0.5
(100 fps). With the frame cap above 100 the floor is lowered (`SA_TIMING_FLOOR=0` keeps it, and the game then runs
fast). A few places have a `step < 0.5` branch that never ran on the console and is wrong; each is bypassed:

- ped movement from animations (peds walked at half speed; no switch of its own, `SA_TIMING_FLOOR=0` keeps the floor);
- cutscene characters and props (CUTSCENE.NM's object update): they moved 2 x step of their animation's motion, so at
  125 fps CJ and his suitcase floated above the airport floor in the intro and walked out of the shots.
  `SA_TIMING_CUTOBJ=0` or `gamectl.py timing cutobj 0` turns the fix off; `timing cutobj` reports how many updates it
  corrected.

To test frame-rate effects without a fast machine: `SA_TIMING_STEP_MS=8` gives every frame exactly 8 ms of game time
(125 fps worth), however long it takes.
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
