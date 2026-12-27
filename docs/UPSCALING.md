# Upscaling and frame generation

The renderer can draw the game's picture smaller than the window and enlarge it with an upscaler, instead of the plain
bilinear stretch it always did. This page is the design and the state of each part: what runs today (macOS / Metal), what
is prepared for the other platforms (Windows with DLSS / FSR 3, Android on Vulkan), and what each one still needs.

**Renderers.** The two main renderers are Vulkan (Windows, Android) and Metal (macOS, iOS), and each gets its platform's upscaler
and frame generator: DLSS Super Resolution and Frame Generation on Vulkan, MetalFX spatial / temporal and frame interpolation on
Metal. D3D11 is a frozen fallback on Windows (FSR 1 and the other portable parts still run on it; nothing new is built for it).

Everything here is **off by default**. With the defaults the picture is drawn exactly as before.

## Settings

| Row (F2 Display > Upscaling) | sa.ini key | Switch for a run | Values |
|---|---|---|---|
| Upscaler | `display.upscaler` | `SA_UPSCALE=0\|1\|2\|3\|10` | 0 Off (bilinear, as before), 1 FSR 1 (EASU + RCAS), 2 MetalFX spatial, 3 MetalFX temporal (Apple only), 10 DLSS (Windows + Vulkan builds with `SA_STREAMLINE`; takes effect at the next start) |
| Upscaler sharpness | `display.upscale_sharpness` | `SA_UPSCALE_SHARP=0..100` | default 80 %; the RCAS pass after either upscaler, 0 = none |
| Render resolution | `display.render_pct` | `SA_RENDER_PCT=50..100` | default 100 %; only with Render scale "Match window" (greyed otherwise) |
| Frame generation (F2 Display > Window) | `display.framegen` | `SA_FRAMEGEN=0\|2\|3\|4` | default 0 Off; 2 = MetalFX 2x (macOS 26+, Metal) or DLSS 2x, 3 / 4 = DLSS 3x / 4x (Windows + Vulkan + `SA_STREAMLINE`); with any upscaler; see "MetalFX Frame Generation" and "DLSS Frame Generation" |
| NVIDIA Reflex / Low latency / Auto off below N real fps | `display.reflex`, `display.low_latency`, `display.framegen_min_fps` | `SA_REFLEX`, `SA_LOWLATENCY`, `SA_FG_MIN_FPS` | see "Frame generation, the way shipping games do it" |

The console command `upscale` reports what runs: `kind` (asked for), `running` (what ran last frame in the window),
`in` / `out` sizes, `scale`, `stage_ms` (GPU time of the first stage, with `upscale time 1`) and `render_pct`. It also sets
them: `upscale off|fsr1|metalfx|metalfx-temporal|dlss|fsr3|xess|<n>`, `upscale sharp 0..100`, `upscale pct 25..100`,
`upscale time 0|1`. A kind that is not available here (DLSS on a Mac) says why in `why=` and FSR 1 runs instead.
With DLSS chosen the reply also has `dlss_jsign` (the jitter sign in use) and the motion line `cam_near`, `cam_far`,
`cam_fov_x`, `cam_fov_y` (the camera from the native projection); `upscale jsign <sx> [<sy>]` is a test switch.

The temporal path adds: `upscale mv 0|1|2 [px]` (the motion vectors drawn instead of the picture: hue = direction, `px`
pixels = full colour, grey = none), `upscale mvstat` (the next motion frame is read back: `mv_moving_pct`, `mv_mean_px`,
`mv_max_px`, `mv_object_pct` in the next reply; that frame drops the history), `upscale fg 0|1` (the frame generation check,
below). The reply's motion fields: `temporal` (a temporal kind ran last frame), `temporal_runs` / `temporal_fallbacks` (FSR 1
for a picture without inputs) / `temporal_resets`, `motion`, `jitter`, `phases`, `jitter_px`, `mv_frames`, `mv_draws`,
`paired_pct` / `camera_pct` / `none_pct` (where the native draws' motion came from: the pairing, the camera's motion, none),
`cuts`, `mv_passes`, `mv_size`, `mv_fbp`, `mv_published`, `mv_why` (MSAA on).

## Where the upscaler sits

```
 game (EE) -> GS packets -> GS renderer (gs_hw.cpp)                presenter (render/presenter.cpp)
                            draws the frame into its render         window pass:
                            targets at "Render scale" x 640x448     [upscaler stage 1, before the pass]
                            (or the window's size x Render           picture -> RCAS / 1:1 copy at its place
                            resolution with "Match window"),         Dear ImGui menus at the window's resolution
                            HUD included; composeDisplay() ->
                            display texture
```

* **One place for every backend.** The presenter enlarges the renderer's display texture into the window (and into every
  capture: screenshots, bug captures, recordings, so they show what the window shows). `render/upscaler.cpp` runs there:
  `prepare()` before the window's pass (stage 1 into a texture at the picture's size in the window), `draw()` inside it.
  The picture is drawn 1:1 at whole-pixel coordinates.
* **Only when it enlarges.** A picture shown at its own size or smaller (Render scale 4x in a small window) keeps the old
  filtering; nothing of the upscaler runs.
* **Menus after the upscale.** The F2 / F5 menus, the trainer and every Dear ImGui overlay are drawn after it, at the
  window's resolution. **The game's HUD is not**: the PS2 game draws it into its frame buffer, so it is part of the picture
  and is upscaled with it (the GS renderer's native HUD layer, `gsHwSetHudLayer`, could take it out; it is off in SA).
* **Render resolution.** With Render scale "Match window" (`PS2X_HW_SCALE=0`, the native frame) the targets follow the
  window's letterboxed size; Render resolution scales that size (`gsHwSetRenderPercent`, the runtime scales what it hands
  `gsHwSetFrameSize`). Below 100 % the display texture keeps the frame's own size (`composeDisplay`, only when the HUD layer
  is off) so that the presenter's upscaler gets the small picture. The integer scales (1x..8x) need no new control: at 2x
  in a 3600x2260 window the picture is about 1700x896 and is enlarged about 2.5 times.

## The interface (src/rhi/upscale.h)

* `rhi::UpscalerKind`: None, Fsr1, MetalFxSpatial, MetalFxTemporal, Fsr2Temporal, Dlss, Fsr3, XeSS (names for the command
  and the log: `rhi::upscalerName`).
* `rhi::UpscaleInputs`: colour (and its used region), depth, motion vectors, jitter (input pixels), motion scale, exposure,
  frame time, reset (camera cut / teleport / new size), reversed depth, sharpness. Spatial kinds read colour only.
* `rhi::Upscaler`: one input / output size; `encode(inputs)` returns the upscaled texture or null (the caller falls back).
* `rhi::Device::createUpscaler(desc, why)`: the backend's own upscalers (Metal: MetalFX). Default: null with a reason, so a
  backend that has none needs no code. The portable FSR 1 is made by the renderer from ordinary RHI pipelines
  (`shaders/upscale.hlsl`, compiled to DXBC / SPIR-V / MSL like every other shader).
* `rhi::FrameGenKind` / `rhi::FrameGenInputs`: frame generation's inputs (colour, HUD separately, depth, motion, jitter,
  frame time, reset, how many frames to make). No frame generator is wired into the present yet (see below).
* `rhi::Device::gpuSpanBegin()` / `gpuSpanEnd(slot)` / `gpuSpanMs(slot)`: GPU time of a span of work (Metal: the span is
  a command buffer of its own), for the `upscale` command's `stage_ms`. Off unless `upscale time 1`.

## Backends

### FSR 1 (every backend): `shaders/upscale.hlsl`

Written here from the published description of AMD FidelityFX Super Resolution 1 (its reference code is MIT licensed;
none of it is copied): EASU (edge-adaptive spatial upsampling: 12 taps around the sample, the local edge direction and
strength from luma, a Lanczos-2-like kernel stretched along the edge and narrowed across it, the result clamped to the four
nearest inputs) into a texture at the output size, then RCAS (robust contrast-adaptive sharpening: 5 taps, the sharpening
lobe limited so no pixel leaves its neighbours' range, damped on noise) drawn at the picture's place in the window. Both
are plain pixel shaders: no compute, no extension, so the Vulkan and D3D11 backends run them as they are (the SPIR-V and
DXBC come from the same build steps as the other shaders).

### MetalFX spatial (macOS 13+, iOS 16+)

`MTLFXSpatialScaler` in `rhi_metal.mm` (`MtlFxSpatial`): made for the display texture's size and the output size (remade
when either changes), colour processing "perceptual" (the picture is display-encoded RGBA8), output texture with the usage
the scaler asks for. It is encoded into the frame's command buffer between passes. The framework is weak-linked
(`-weak_framework MetalFX`) and its classes are looked up at run time, so a system without it starts and falls back to
FSR 1. The start-up log says what this machine has: `[rhi] metal: MetalFX spatial yes, temporal yes, frame interpolation yes`.

### MetalFX temporal (macOS 13+, iOS 16+): Upscaler "MetalFX temporal", `upscale metalfx-temporal`

`MTLFXTemporalScaler` in `rhi_metal.mm` (`MtlFxTemporal`): colour RGBA8 (the display texture: jittered 3D, HUD), depth D32F
(reversed: `depthReversed`), motion RG16F (input pixels, current -> previous, y down: MetalFX's own convention, scale 1),
the jitter in input pixels, `reset` on a cut / teleport / new size / a picture without inputs, no exposure (an LDR picture,
`preExposure` 1). Made for the display texture's size and the output size; the used region is `inputContentWidth/Height`.
`render/upscaler.cpp` gets the inputs from a motion source the game sets (`src/core/display/upscale_settings.cpp`: `gsHwMotionFrame`) and runs
the scaler once per new picture (a picture presented again shows the same result); a capture (screenshot, bug capture,
recording) of the window's size takes the window's result, any other size FSR 1 (a second history would see every other
frame only). A picture without inputs (a 2D frame: menus, loading screens; MSAA on) is enlarged by FSR 1 and the next
temporal run starts a new history. Choosing it switches the GS renderer's motion vectors and jitter on (`gsHwSetMotion`);
any other choice switches them off again.

## Motion vectors, jitter and depth (gs_hw.cpp, `gsHwSetMotion`)

Everything below runs only with a temporal upscaler (or `upscale mv`); off, `beginMotionFrame` clears two flags and nothing
else of it runs: the jitter constant is 0 (`+ 0` in the vertex shader), no pipeline, pass or pairing is added.

* **Jitter.** `DrawConstants.jitter` (gs_draw.hlsl) is added to the clip position of every 3D draw into the frame's own
  target (the target the most depth-writing native draws went to last frame: SA's FBP 70): native draws and GS draws with a
  Z test. Not jittered: 2D (no Z test: the HUD, text, menus), the radar at the far plane (`zFar`), the screen effects (2D
  copies of the frame), other targets (the reflection map). The offset is Halton (2, 3) - 0.5 target pixels over 8 frames up to
  1.5x enlargement (67 %), 16 beyond (`applyMotion`). It sits after the GS's 12.4 fixed-point snap of the position, so the
  snap itself is not jittered.
* **Motion vectors: a second pass, not a second colour target.** Many of the frame's draws blend with the GS's C factor as a
  second colour output (dual-source blending, `DUAL_SOURCE=1`); D3D11, Metal and Vulkan allow dual-source blending with one
  colour target only, so a motion output on every draw (MRT) is not possible without splitting those draws. Instead every
  native draw that writes the frame's depth is recorded (`recordMotion`: its constants, texture, vertex buffer, scissor, and
  its previous window matrix) and drawn again into an RG16F motion target once the frame's 3D is complete (`flushMotion`:
  before a draw reads the frame, a depth fill of its Z buffer, a drop of the target, the end of the frame). The motion pass
  uses the colour draw's own vertex shader code (`nativeWorld` / `nativeWorldMesh` / `nativeLit`, the same constants and
  jitter), tests GreaterEqual against the frame's depth with a small offset towards the camera (`SA_MV_ZBIAS`, 1e-7 depth
  units, default 10; the motion target is only the picture's rows of the 2048-row target, so the rasteriser's rounding may
  differ by an ulp) and repeats the draw's alpha test (`ps_motion`), so cut-out leaves keep the motion of what is behind.
  The value is the previous window position minus the current one, in target pixels.
* **The previous matrix** comes from the frame interpolation's pairing (`interp_pair.h`, `prepareInterp`, which now also runs
  without the interpolation when the motion vectors are on): the paired draw's matrix of the frame before (static world:
  the same object one frame earlier; cars, peds: their own previous transform; skinned peds pair loosely, so their pose
  change is not in it). A draw without a pair takes the camera's motion (`camD^-1 * M`, as the interpolation's GROUNDGAP
  fill); with no camera motion either, zero.
* **The rest of the picture** (sky, particles, shadows, water, everything drawn from GS primitives) gets the camera's motion
  from the depth in a full-screen pass before the native draws (`ps_motion_camera`: window position from the pixel and the
  depth, `camD^-1`, projected). Moving GS-primitive objects therefore have the camera's motion only (no reactive mask is
  made yet).
* **Depth.** The frame's depth (D32F, larger = nearer) is copied with the motion target (`m_mvDepth`); `composeDisplay`
  copies the shown region of both to the display texture's size (`publishMotion`) and hands them over with the jitter, a
  serial and `reset` (a cut from the pairing, a new size) through `gsHwMotionFrame`.
* **MSAA**: not supported (the frame's depth would need a resolve); `mv_why=` says so and the upscaler runs FSR 1.
* **Frame interpolation (`SA_INTERP`) and the temporal upscaler** can be on together: each interpolated replay is a new
  picture (new jitter); its previous matrix is the held frame's at the alpha shown before. A new game frame after replays
  uses the previous game frame's matrices (an error of up to the last replay's remaining step).

### DLSS Super Resolution (Windows, Vulkan, NVIDIA RTX): Upscaler "DLSS", `upscale dlss`

Built only on Windows with the Vulkan renderer and the CMake option `SA_STREAMLINE` (off by default); Mac, Linux and
Android never compile it. Code: `src/rhi/vulkan/streamline_vk.{h,cpp}` (everything that calls NVIDIA Streamline) and a
small glue in `rhi_vulkan.cpp` (`createUpscaler`, the `slvk::Host` methods).

**Getting the SDK** (NVIDIA's files are never in git):

```
python tools/deps.py streamline          # downloads streamline-sdk-v2.14.16.zip (276,016,170 bytes) into deps-nvidia/download,
                                         # checks size + SHA-256 32041e51db0cab709a271b72a352281b690c2abbd669a827809401a5dd23956b,
                                         # unpacks only include/, bin/x64/*.dll (signed production DLLs) and the licence texts
                                         # into deps-nvidia/streamline (gitignored); nothing from the archive is run
$env:SA_RHI_VULKAN='1'; $env:SA_STREAMLINE='1'; python tools/build.py --quick
                                         # the build copies sl.interposer.dll, sl.common.dll, sl.dlss.dll, nvngx_dlss.dll
                                         # next to sa.exe
```

The archive is the optional `streamline-windows` entry of the offline manifest (docs/OFFLINE_SETUP.md).

**In the launcher** (Windows; docs/LAUNCHER.md "Graphics"): Settings > Graphics has the Renderer (Direct3D 11 recommended / Vulkan; the same two rows are in Setup's build step, and choosing Vulkan adds it to the next build, also without DLSS), the
Upscaler (Off / FSR 1 / DLSS: the same `display.renderer` / `display.upscaler` keys as the F2 rows) and a DLSS status line
(no RTX card, built without SA_STREAMLINE, files missing, needs Vulkan, ready); **Get DLSS files...** shows what is downloaded and
NVIDIA's licences, and only on **Accept and download** runs `python tools/deps.py streamline --game-dir <game folder>` (the
command above, plus the 4 DLLs copied next to sa.exe). Setup's build step has the same as an optional row. Once the SDK is in
`deps-nvidia/streamline`, the launcher's builds pass `SA_RHI_VULKAN=1 SA_STREAMLINE=1`; without it they pass `SA_RHI_VULKAN=1` only when Vulkan is chosen. DLSS needs Vulkan: a game that is asked for it on Direct3D 11 runs without it. Checked with one hidden run: sa.ini with
only `display.renderer=1` and `display.upscaler=10` (no SA_RHI / SA_UPSCALE / SA_DLSS_PRELOAD) starts Vulkan with Streamline and
`upscale` answers `kind=dlss running=dlss`. Licences:
Streamline's own code is MIT (the SDK's `license.txt`); the DLSS library `nvngx_dlss.dll` is under the NVIDIA RTX SDKs
LICENSE (v. March 14, 2024) with the RTX Supplement (`bin/x64/nvngx_dlss.license.txt`): redistribution only as object
code inside an application with material additional functionality, NVIDIA GPUs only, and NVIDIA must be notified before a
commercial release. See THIRD_PARTY_NOTICES.md. This project does not ship the DLLs.

**When it loads.** Streamline has to be initialised before the first Vulkan call, so it is loaded only when the game
starts with DLSS chosen (`display.upscaler` = DLSS in sa.ini, `SA_UPSCALE=10`) or with `SA_DLSS_PRELOAD=1` (tests: start
with another upscaler, `upscale dlss` later). Choosing DLSS in the menu while playing takes effect at the next start;
until then FSR 1 runs and the row's help says why. Without any of that nothing of Streamline is opened (no
`[streamline]` line in the log; checked by `upscale_check.py` without `--dlss`).

**Start-up** (`slvk::load`, `deviceRequirements`, `deviceMade`): each DLL next to sa.exe is checked (the `sl.*.dll` with
`sl::security::verifyEmbeddedSignature`, NVIDIA's second signature; `nvngx_dlss.dll` with WinVerifyTrust and the signer
"NVIDIA Corporation"); `slInit` with Vulkan, manual hooking, `eUseFrameBasedResourceTagging`, no over-the-air updates
and no downloaded plugins, engine "custom" with a project id of this project's own (without it NGX refused to start).
Vulkan itself still comes from the system loader through volk: the interposer's `vkCreateInstance` / `vkCreateDevice`
proxies would set Streamline up a second time (`slSetVulkanInfo` then failed with `eErrorInvalidIntegration`); only
`vkQueuePresentKHR` goes through the interposer (its per-frame bookkeeping). The instance and the device get the
extensions and 1.2 features `slGetFeatureRequirements` lists (on the RTX 5090: 3 instance extensions, 4 device
extensions `VK_NVX_binary_import`, `VK_NVX_image_view_handle`, `VK_EXT_buffer_device_address`, timeline semaphores, and
3 Vulkan 1.2 features; no extra queues); after `vkCreateDevice`, `slSetVulkanInfo` and `slIsFeatureSupported`.

**Per picture** (`SlDlss::encode`, on the frame's command buffer between passes): a frame token, `slSetConstants`,
`slSetTagForFrame` (colour in at the render size, depth D32F with a depth-only view, the motion vectors RG16F, the
output: an RGBA8 storage texture at the window size; all `eValidUntilEvaluate`), `slEvaluateFeature`; afterwards the
backend binds its pipeline, descriptors and dynamic state again (`forgetCommandState`). Constants:

| | value |
|---|---|
| `jitterOffset` | the GS renderer's sub-pixel offset as it is, in input pixels (+x right, +y down): sign +1 (measured, below) |
| `mvecScale` | (1 / input width, 1 / input height): the vectors are input pixels, current -> previous, y down |
| `depthInverted` | true (1 = near) |
| `cameraMotionIncluded` | true; `motionVectorsJittered` false (both positions come from the unjittered window matrices, gs_draw.hlsl `motionOut`) |
| `reset` | the GS renderer's cut / teleport / new size, or a new history |
| near / far / FOV | from the native projection (gs_hw.cpp `motionCamera`): on foot by City Hall 0.300 / 692.3 units, vertical 55.41 deg |
| matrices | view -> clip built from near / far / FOV (reversed depth, no jitter); clip -> previous clip identity (the camera's motion is in the vectors) |

Mode: the one whose input range (`slDLSSGetOptimalSettings`) holds the render size: 67 % -> Quality (optimal 1200x753
for 1800x1130), 50 % -> Performance (900x565). LDR colour (`colorBuffersHDR` false), no auto exposure, preset default.
The RCAS pass (Upscaler sharpness) runs after DLSS as after MetalFX.

**Fallback**: whatever stops DLSS gives FSR 1, a `[streamline]` / `[upscale]` log line and `why=` in the `upscale`
reply, never a failed start: built without `SA_STREAMLINE` ("this build has no DLSS"), not chosen at the start ("choose
DLSS, then restart the game"), a DLL missing ("<dll> not found next to sa.exe ..."), a signature that is not NVIDIA's,
`slInit` failing, the GPU / driver without DLSS (`slIsFeatureSupported`), a render size no mode takes, an evaluate that
fails (that picture only).

**The jitter's sign** (`SA_DLSS_JITTER_SIGN=<s>`, `SA_DLSS_JITTER_SIGN_Y`, `upscale jsign <sx> [<sy>]`: TEST switches).
Still free camera by City Hall at 67 %, four pictures 0.5 s apart per setting; sharpness = median over 16x10 tiles of the
mean luma gradient, shimmer = median over tiles of the mean luma difference between consecutive pictures (FSR 1: 0.000,
the scene itself was still):

| sign (x, y) | sharpness | shimmer |
|---|---|---|
| FSR 1 | 5.190 | 0.000 |
| **+1, +1** | 5.005 | **0.441** |
| +1, -1 | 5.173 | 0.537 |
| -1, -1 | 5.285 | 0.644 |
| -1, +1 | 5.188 | 0.712 |

+1 on each axis is the least unstable (each axis's wrong sign adds shimmer), and its edges are clean, while -1, -1 shows
a dotted "zipper" along the tree trunk and the lamp posts (samples put back at the wrong place: more gradient, not more
detail). So DLSS takes the offset the 3D was drawn at, in the direction the picture moved. The Mac's MetalFX temporal
uses the same +1 (`SA_MFX_JITTER_SIGN`, default 1). `tools/jitter_check.py` on the Mac (M5 Pro, hidden, MetalFX temporal at 67 %, 2 rounds x 3 pictures, traffic moving) gave
(-1,+1) 0.170, (+1,+1) 0.189, (-1,-1) 0.203, (+1,-1) 0.220 mean shimmer, with single readings from 0.08 to 0.39: the four signs are inside
each other's noise, and with `--pause` (a frozen game) every sign reads 0.000. So the sign is **undecidable headless**; the default
stays +1, +1 (the DLSS result, the header's wording) and `SA_MFX_JITTER_SIGN=-1` flips it. A still scene in a focused window would settle it.

**Measured** (RTX 5090 Laptop, driver 621.40, hidden 1800x1130 off-screen, quick build, `motion_check.py --new-game
--dlss`): DLSS stage GPU time at 50 % (900x565 -> 1800x1130) median 0.621 ms (0.62-0.65 ms over 5 readings; FSR 1's first
stage 0.046 ms). Game fps, median of 5 readings each: 67 % off 42.1, FSR 1 36.7, DLSS 34.9; 50 % off 39.1, FSR 1 37.9,
DLSS 30.6. These fps are far below P1's (123.7 off at 67 %) in the same harness and the probe's end read 88.4 fps:
the machine was busy or throttled during that run; read them as noisy, not as DLSS's cost. Pictures: on a still camera
DLSS is smoother and steadier than FSR 1 at 67 % (lamp posts, fences); while the camera turns the trees and palms show
no trails; the driven car (stuck against a tree, wheels spinning) shows no visible trail. **The HUD ghosts**: the clock's
digits leave smeared copies when they change and while the view moves, because the HUD is part of the picture DLSS
accumulates (its pixels carry the motion of the world behind). Fixed in P3: "The HUD after the upscaler" below.

### DLAA: DLSS at Render resolution 100 %

DLSS also runs at 1:1 (render/upscaler.cpp `prepare`: the "only an enlargement" rule has an exception for DLSS). With Render
resolution 100 % (Render scale "Match window") or a fixed scale that fills the window, `chooseMode` picks DLSS's DLAA mode
(its optimal size is the output's): anti-aliasing from the jittered frames, no enlarging. There is no separate Upscaler
choice: "DLSS" + 100 % is DLAA (the log: `[dlss] WxH -> WxH: DLAA ...`). Without Streamline (DLSS not running) the picture is
shown as it is at 1:1, not through FSR 1.

### The HUD after the upscaler (DLSS; P3)

With DLSS as the upscaler the GS renderer keeps a copy of the picture as it was just before the game's 2D (`gsHwSetHudless`,
gs_hw.cpp `hudlessBeforeDraw`): before a draw of the game's 2D (PATH2, or PATH1 Im2D / CFont / screen sprites, not reading a
render target) into the frame's 640-wide target in a 3D frame, the target is copied, unless a copy taken since its last other
drawing exists; any other drawing into the target (3D, a clear, an upload, the colour grade) drops that copy, so the copy is
the last moment before the 2D. It is handed over with the motion vectors (`GsHwMotionFrame::hudless`, the same region and
size as the picture). render/upscaler.cpp then gives DLSS the HUD-less picture, and draws the HUD over DLSS's result in the
window's pass (`ps_hud` in shaders/upscale.hlsl, alpha-blended): where the picture with its HUD differs from the HUD-less one,
the picture with its HUD (bilinear from the render size), elsewhere nothing. The HUD is no longer part of the accumulated
history: the clock's digits and the radar stay clean while the view turns (hidden run, 67 %, camera turning: with
`upscale hud 0` "12:00" has a ghost "1" before it and the radar a smeared copy; with the HUD pass both are clean). The HUD
itself is as sharp as the render size gives (bilinear), not DLSS-sharpened. Cost: the target is copied several times a frame
(about 5.7 copies per frame in the City Hall street: 2D and other drawing interleave), each a full-target copy at render size.
`SA_DLSS_HUD=0` / `upscale hud 0`: the old behaviour (the HUD upscaled with the picture). MetalFX / FSR 1: unchanged (the
copy is made only with DLSS). The `upscale` reply: `dlss_hud`, `hudless_shots` (copies), `hudless_shown` (pictures handed
over with one), `hud_after` (DLSS runs on a HUD-less picture).

### DLSS Frame Generation (Windows, Vulkan, NVIDIA RTX; P3): Display > Frame generation, `upscale framegen N`

**Off by default.** `display.framegen` (`SA_FRAMEGEN`): 0 Off, 2 / 3 / 4 = DLSS 2x / 3x / 4x (`numFramesToGenerate` 1..3,
clamped to what `slDLSSGGetState` says the GPU can: `numFramesToGenerateMax` + 1; 3x / 4x need an RTX 50). The row exists only
in builds with `SA_STREAMLINE` and is locked unless the run uses the Vulkan renderer. **It works with any upscaler** (Off,
FSR 1, DLSS; since 2026-11-30 frame generation is independent of the upscaler). Only the fixed multiplier:
Dynamic MFG is D3D12 only (the DLSS-G guide). Turning it on needs a restart: Streamline with DLSS-G, Reflex and PCL is loaded at
the start when DLSS **or** frame generation is chosen (`DeviceDesc::streamline`, `DeviceDesc::dlssFrameGen`,
`slvk::requestFrameGen`). Later changes of the multiplier, and Off, which pauses it, apply at once. Chosen while
Streamline is not loaded, the `upscale` reply's `fg_why` says "restart needed".

* **Without DLSS** (`core/display/upscale_settings.cpp applyKind`): frame generation keeps what DLSS would have: the GS renderer's motion vectors and
  depth (`gsHwSetMotion` vectors, **no jitter**: the picture must not shake without a temporal upscaler), the picture at the
  frame's size (`gsHwSetDisplayAtFrameSize`) and the HUD-less copy (`gsHwSetHudless`). render/upscaler.cpp takes this frame's
  depth / motion from the motion source (`plainInputs`). FSR 1 then enlarges the HUD-less picture and the HUD goes after it
  (as with DLSS: the HUD is not interpolated from an upscaled copy). With no upscale (Off, or a picture shown at its size)
  presenter.cpp draws the HUD-less picture as the window draws the picture, and the HUD pass alone makes the UI tag
  (`frameGenPlain`). Depth and motion vectors are tagged at the render size and the HUD-less / UI colour at the back buffer's
  size, as with DLSS: DLSS-G takes depth / motion vectors smaller than the colour, with their own extent, and `mvecScale`
  normalised to the motion target (`fillConstants`).

* **Loading** (streamline_vk.cpp): with frame generation asked for, `slInit` also loads `kFeatureDLSS_G`, `kFeatureReflex`,
  `kFeaturePCL`; their five DLLs (`sl.dlss_g.dll`, `nvngx_dlssg.dll`, `sl.reflex.dll`, `sl.pcl.dll`, `NvLowLatencyVk.dll`) must
  be next to sa.exe, signed by NVIDIA (the build copies them; `tools/deps.py streamline --game-dir` too). Missing: DLSS runs
  without frame generation and says why. Their requirements are merged into the instance / device (extensions, 1.2 / 1.3
  features) and the queues they ask for are made (on the RTX 5090 Laptop: 1 graphics queue more in the game's family, 2 compute
  queues in the compute-only family); optical flow runs in interop mode (Vulkan's default; no optical-flow queue).
* **Manual hooking**: after `slSetVulkanInfo` the swapchain calls go to the interposer's proxies (`vkCreateSwapchainKHR`,
  `vkDestroySwapchainKHR`, `vkGetSwapchainImagesKHR`, `vkAcquireNextImageKHR`, `vkQueuePresentKHR`, `vkDeviceWaitIdle`: volk's
  device-level pointers replaced), and the window's surface is made again through the interposer's `vkCreateWin32SurfaceKHR`
  (without it `vkCreateSwapchainKHR` failed: "Could not find a window corresponding to this application"). The interposer's
  surface proxy works only after `slSetVulkanInfo` (called before the device, it crashed), so the platform's first surface is
  replaced then. At shutdown the swapchain goes before `slShutdown` and volk's pointers back to vulkan-1.dll.
* **V-sync**: "VSync with Frame Generation is only supported on D3D12" (the DLSS-G guide, 22.5): while frame generation is
  loaded the swapchain is made with the immediate present mode (mailbox where that is missing) whatever V-sync says, and the
  log says so once.
* **Per frame** (rhi_vulkan.cpp `present`): after the previous present a new frame token, `slReflexSleep` (Reflex's pacing and
  frame limit) and the PCL marker simulation start; before the frame's last submit the tags and constants (simulation end,
  render submit start), after it render submit end, around `vkQueuePresentKHR` present start / end, then `slDLSSGGetState` (on
  the present thread). DLSS Super Resolution evaluates with the same frame token. Reflex low latency is on from the start.
* **Tags** (viewport 0, `eValidUntilPresent`): depth and motion vectors (the upscaler's last temporal inputs, render size),
  the **HUD-less colour** and the **UI colour + alpha**, both the back buffer's size (presenter.cpp `frameGenTargets`): the
  HUD-less one is the upscaled HUD-less picture where it sits in the window; the UI one is the HUD pass above plus the Dear
  ImGui menus over transparent black. Constants: the same as DLSS SR's (camera from the projection, jitter, motion scale).
  No 3D picture this frame (a menu, a loading screen, a cutscene's 2D): every tag null and DLSS-G off until the next 3D
  picture (`eRetainResourcesWhenOff`: nothing is allocated again).
* **Frame cap = what the screen shows.** With frame generation the real frames are limited to the cap divided by the
  multiplier through Reflex's `frameLimitUs` (120 with 2x: 60 real, 120 shown); "Match display" uses the display's refresh
  rate x 0.97 (`kMatchDisplayFactor`, a few % under the refresh as NVIDIA's Reflex guidance has it) as the shown rate.
  Unlimited: no limit. The refresh rate is SDL's current display mode (`platform::displayRefreshHz`); on this PC's 240 Hz
  panel with Windows' Dynamic Refresh Rate it read 60 (the panel off, idle): a 4x limit from it held the real frames at 15
  fps (run 5), hence no limit for Unlimited. Whether SDL reports the mode's 240 with the panel on is unverified. The game's
  own pacing keeps the cap as it is (it never limits below Reflex then).
* **Another upscaler while it runs** (F2 Upscaler, `upscale fsr1`): frame generation goes on with the new one. The tags
  are only ever this frame's depth / motion (render/upscaler.cpp `frameGenInputs`: `prepare` / `frameGenPlain` set them
  each frame). Before the fix of 2026-11-30 the old ones were tagged after a change to FSR 1, while the GS renderer had
  already freed them: `VK_ERROR_DEVICE_LOST`.
* **Hidden runs** draw off-screen (no swapchain): frame generation is not loaded and says why ("no swapchain: the window is
  hidden").
* **Show frame rate** (Display > Frame rate): Simple = the frames the screen shows (with frame generation:
  `numFramesActuallyPresented` per second, the DLSS-G guide's section 13), Detailed = "240 fps 120 real, DLSS FG 2x, 240 Hz" and the
  frame times, or "FG paused: low frame rate" ([SETTINGS.md](SETTINGS.md#frame-rate-strip)). The game's own timers are
  untouched (frame generation runs after the present).
* **Exclusive**: turning frame generation on turns the game's Frame interpolation (`display.frame_interp`) and the MetalFX check
  (`upscale fg`) off; turning Frame interpolation or the check on turns frame generation off; the `upscale` reply's `fg_why`
  says which did it.
* **The `upscale` reply**: `framegen_setting`, `fg_loaded`, `fg_running`, `fg_multiplier`, `fg_max`, `fg_real_fps`,
  `fg_shown_fps`, `fg_frames` (real frames given to DLSS-G), `fg_presented` (frames the display got), `fg_status`
  (`sl::DLSSGStatus` bits), `fg_limit_us` (Reflex's limit), `fg_why` (spaces as `_`).
* **Input latency**: the generated frames add no input; the game reacts at the real rate and DLSS-G holds the newest real frame
  back to interpolate towards it, so the delay grows by about one real frame (Reflex low latency takes part of that back).
  Not measured here (no PC latency tool was run).
* **Frame cap = real frames** (`SA_FG_CAP_REAL=0` = the old reading): with frame generation a numeric frame cap now limits the game's own frames (Reflex `frameLimitUs` = 1 / cap; 60 with 2x / 3x / 4x = 60 real, 120 / 180 / 240 shown). Before 2026-12-09 it counted the shown frames and gave 30 / 20 / 15 real. Match display is still the shown rate (refresh x 0.97 split over the multiplier); Unlimited: no limit. Arithmetic: `rhi::fgpace::realLimitUs`, checked by `python tools/framegen_pace_check.py`. The F2 fps counter: Simple = shown, Detailed = "N fps (DLSS FG 2x, M real)".
* **Low-refresh displays** (`SA_FG_LOWHZ_HINT=0` silences the hint): the screen shows at most its refresh rate, so frame generation 2x on a 60 Hz display settles at about 30 real frames (a 2026-12-09 capture: a present every 33.3 ms, the game timing step 1.67, vsync off) and the game feels half as fast and laggy. When the display mode reads under 100 Hz the game says so once (log `[upscale]` + trainer notice); DLSS Super Resolution alone has no such limit.
* **Frame pacing** needs FrameView / PresentMon (the guide's 13.1); neither is installed here, so no pacing number is given.
* **State (2026-11-30, RTX 5090 Laptop, driver 621.40)**: loads, tags, presents through the interposer with status 0 and no
  error in a visible 1800x1130 window, but DLSS-G generates frames **only while the game window has keyboard focus**
  (Streamline: "DLSS-G disabled: window not focused"); the test runs could not get focus (the user away, the panel off), so
  generated frames are **unverified**: shown fps == real fps there.

### Frame generation, the way shipping games do it (2026-12-09)

The policy is pure arithmetic in `src/rhi/framegen_pace.h` (`rhi::fgpace`, tested by `tools/framegen_pace_check.py`); the game and
the backends only apply it. Every part has an off-switch.

| Part | Setting (F2 Display) | Switch | What it does |
|---|---|---|---|
| NVIDIA Reflex | Frame rate > "NVIDIA Reflex" Off / On / On + Boost (`display.reflex`, default On) | `SA_REFLEX=0\|1\|2`, `SA_REFLEX_THREADS=0` (all markers on the present thread, as before) | Own setting, independent of frame generation, loaded with DLSS SR; frame generation forces it on. Streamline is loaded at start on an NVIDIA GPU with the Vulkan renderer when Reflex is not Off. Markers: `slReflexSleep` + simulation start at the start of the game-thread frame before the pad is read (`sa_timing.cpp timerUpdate`), input sample where the pad / keyboard is read (`sa_controls.cpp`), simulation end on the game thread, render submit start / end on the render thread, present start / end on the present thread, one frame token per real frame (a token FIFO in `streamline_vk.cpp`) |
| Low latency | Frame rate > "Low latency" (`display.low_latency`, default On on Windows) | `SA_LOWLATENCY=0`, `SA_LOWLAT_FRAMES=0` | 1 frame in flight and the fewest swapchain images (`fgpace::queuePlan`); the swapchain is rebuilt at the toggle. The GS queue depth stays 1: depth 0 would stall the EE thread on the render thread |
| Frame cap = real frames | Game frame rate | `SA_FG_CAP_REAL=0` | The cap counts the game's own frames on every backend (DLSS, MetalFX, Lossless Scaling) |
| Output limiter | none | `SA_FG_OUTPUT_LIMIT=0`, `SA_VRR=0\|1` | With frame generation on, shown frames are capped at the display refresh, 3 fps under it on a VRR display (Reflex `frameLimitUs` = 1 / (hz - 3) / multiplier). A fixed refresh with tearing allowed is left alone. VRR is not queried: it is assumed when `SA_VRR=1`, or when the V-sync row is "Off, allow tearing (VRR)". A refresh under 100 Hz is not trusted (Windows' Dynamic Refresh Rate reads 60 on a 240 Hz panel) and sets no output limit |
| Base frame rate guard | Frame generation > "Auto off below N real fps" (`display.framegen_min_fps`, default 30; Off, 20 to 60, or warn only (30)) | `SA_FG_BASE_GUARD=0`, `SA_FG_MIN_FPS=<n>` | Real fps below N for 2 s pauses frame generation (menu says so, the counter says "FG paused"); it returns after the real rate holds at max(1.25 N, N + 5) for 3 s. Warn only logs and shows the message without pausing. Paused is not off: the multiplier and the V-sync choice are untouched, no swapchain rebuild. Frame generation is always off in loading screens, movies and cutscene videos, and while the window is unfocused |
| V-sync row | Frame rate > "V-sync" | `SA_FG_VSYNC_UI=0` | While frame generation runs on Vulkan the row reads "Off (frame generation)" (or "Off, allow tearing (VRR)") and its help says why; the saved choice returns when frame generation is off |
| Runtime enable | Frame generation | `SA_FG_PRELOAD=1` (default off) | Frame generation is loaded at start when the setting is on or an RTX is present with `SA_FG_PRELOAD=1` (DLSS-G loaded, mode off, V-sync forced only while it runs); then it switches without a restart. Otherwise the first enable after start says "restart needed" |

**FPS counter.** Simple = the rate the screen shows. Detailed = "N fps (DLSS FG 2x, M real, 240 Hz)": shown, real, and the display Hz the
limits use. The bug capture's `state.txt` (command `upscale`) has `fg_real_fps`, `fg_shown_fps`, `display_hz`, `vrr`, `fg_held`, `fg_output_limit_us`,
`reflex_mode`, `reflex_loaded`, `marker_frames`, `vsync_forced_off`, `low_latency`, `fg_guard_why`.

**Per platform.** DLSS (Windows, Vulkan): everything above. MetalFX (macOS / iOS): the cap counts real frames (confirmed in
`applyFrameLimit`); the guard pauses it through `setFrameGenMultiplier(0)`; no Reflex, no V-sync change (Metal presents with V-sync).
Lossless Scaling (Android, `sa_lsfg`): the cap counts real frames; the guard switches it off through `apply()`; no Reflex.

**Not run here:** nothing was linked or started; the Reflex-only swapchain through the interposer, the token FIFO, the runtime preload
and the low-latency swapchain rebuild are compile-checked only.

### FSR 3, XeSS: plan (not built)

See "Windows and Android" below. On a Mac `upscale dlss` reports `why=dlss is not available on macOS / Metal` and runs
FSR 1.

## Frame generation

### What the game already has: frame interpolation (Display > Frame generation, `SA_INTERP`)

When the game makes fewer frames than the display shows, `gs_hw.cpp` draws the held frame again in between with every
native draw (world, vehicles, peds) at a matrix between the previous frame's and this one's (`ip->alpha`), matched draw by
draw. It is not frame generation from pixels: it re-renders the scene at an in-between time, so there are no
disocclusion holes and no motion-vector errors, but it costs a whole frame's GPU work per in-between frame, the HUD,
particles, sky and shadows move at the game's rate, and the 3D picture lags by up to one game frame.

### Generated frames (optical flow / motion vectors)

A frame generator (MetalFX frame interpolation, DLSS Frame Generation / Multi Frame Generation, FSR 3 frame interpolation,
Lossless Scaling's LSFG on Android: `src/rhi/vulkan/lsfg`) makes in-between pictures from two finished ones, their motion
vectors (or optical flow) and depth, much cheaper than a re-render, with the HUD composited over them unmoved. They must
not run on top of the frame interpolation (two in-between mechanisms on the same frames): the plan is that turning one on
turns the other off, and that the HUD is handed over separately (the native HUD layer, `gsHwSetHudLayer`, keeps it out of
the picture).

* **MetalFX frame interpolation** (`MTLFXFrameInterpolator`, macOS 26+): built as real frame generation, see "MetalFX Frame
  Generation (macOS 26+)" below (Display > Frame generation: MetalFX 2x). The check `upscale fg 1` still exists
  (the generated picture shown *instead of* the new one, nothing extra presented): it is the older test of the interpolator's
  inputs and is off when frame generation is on.
* **LSFG** (Android Vulkan, `SA_LSFG`, built in by default, GPL-3.0-or-later, the shaders from the user's own Lossless.dll: bring your own, see ANDROID.md "Frame generation (LSFG)"): optical flow, no
  motion vectors; already in the Vulkan present (`rhi/vulkan/framegen.cpp`), Android only.

### MetalFX Frame Generation (macOS 26+, iOS 26+): Display > Frame generation = MetalFX 2x, `upscale framegen 2`

**Off by default.** `display.framegen` (`SA_FRAMEGEN`): 0 Off, 2 = MetalFX 2x (one picture between each two real frames; MetalFX
makes one only). The row is on Apple builds, locked unless the running renderer is Metal and the system has the interpolator
(`rhi::Device::frameGenStatus().maxMultiplier`: macOS 26 or later, an Apple GPU). The launcher's Settings > Graphics has the
same row on a Mac. It works with **any upscaler** (Off, FSR 1, MetalFX spatial, MetalFX temporal) and turns on and off at run
time (nothing is loaded at the start).

* **The path** (the same hand-over as DLSS-G, so the presenter's code is shared): with frame generation on, the GS renderer keeps
  the motion vectors, the depth and the HUD-less copy of the picture (`gsHwSetMotion`, `gsHwSetHudless`; jitter only with a
  temporal upscaler), and `presenter.cpp frameGenTargets` makes two textures at the back buffer's size each frame: the picture
  without the HUD (the upscaled HUD-less picture as the window draws it, sharpened as it) and the UI with alpha (the HUD pass
  `ps_hud` plus the Dear ImGui menus over transparent black), and hands them to the device with this frame's depth and motion
  (`Device::frameGenInputs`). `rhi_metal.mm frameGenFrame()` runs in `present()`: MetalFX makes the picture between the previous
  real frame's HUD-less picture (a copy the device keeps) and this one, with the UI texture composited over it (unmoved: the clock,
  the radar and the menus do not smear or double), blits it into a second drawable and presents it **first**; the real frame follows
  half a real interval later (`rhi/framegen_pace.h`). A generated picture is thus shown when its newer real frame is ready and that
  real frame half an interval after it: the delay grows by about half a real frame plus the interpolation (0.2 ms on an M5 Pro
  at 320x180, measured headless).
* **The UI texture is premultiplied alpha** (measured, `tests/metalfx_framegen`): a half-transparent box given as (128,0,0,128) over
  grey 51 comes out (153,25,25); straight alpha comes out saturated. The HUD pass's blend on Metal therefore writes alpha `a`, not
  `a * a` (`render/upscaler.cpp`, source alpha One); Dear ImGui's blend already does.
* **Warm-up**: MetalFX needs two pictures of history. After a reset (the first frame, a camera cut / teleport the GS renderer
  flags, a frame with no 3D picture such as a menu or a loading screen, a size change) the first two pictures it returns are the
  real frame itself (measured); the device feeds them to the interpolator and shows only the real frame, so the shown rate dips for
  those two frames. `fg_presented` counts what was really presented.
* **Pacing** (`framegen_pace.h`, in `CACurrentMediaTime` seconds, `presentDrawable:atTime:`): with a window the layer's display sync is
  on while frame generation runs, and the generated picture goes to the display when its real frame was ready (or half an interval
  after the previous real frame was shown, whichever is later, at most half an interval after now), the real one half a smoothed
  real interval later. A gap longer than 0.25 s, a cut or a missing 3D picture shows only the real frame at once. "Match display"
  (the frame cap choice) uses the display's refresh x 0.97 as the shown rate. The second drawable is `nextDrawable` of the same
  frame (the layer is made not framebuffer-only for the blit).
* **Display timeline of the pair** (`presents fg [file.csv]`): when the display really showed each generated and real picture
  (`presentedTime` of both drawables): gap histogram in refreshes, generated -> real and real -> next generated in ms, standard deviation.
  The pace plan asks for times from when the GPU is done (the smoothed commit -> GPU end of the previous frames, `m_fgGpuLead`):
  both drawables sit in one command buffer, so a GPU-bound frame (the interpolation costs about 20 ms at 3600 x 2260 on an M5 Pro)
  showed its two pictures a refresh apart. Measured on a 120 Hz display at cap 30: gaps of 2 refreshes 37 % -> 80 %, std dev 8.2 -> 2.6 ms.
* **Cost at a big window, and what helps** (`display.render_pct`, F2 Display > Upscaling): the interpolation works at the window's
  size, so its GPU cost follows the window, not the game's render size. Measured at 3600 x 2260 (hidden window, quick build, MetalFX
  temporal, frame cap unlimited), game fps with frame generation off -> real / shown with it on: Render resolution 100 %: 62 -> 39 / 78;
  67 %: 92 -> 51 / 102; 50 %: 137 -> 65 / 130. About 9 ms of GPU per real frame at every setting (9.5, 8.7, 8.2), so frame generation is a
  net win in shown frames only where the game alone makes under about 105 fps there; a lower Render resolution raises the real frames (the
  game's own cost), a smaller window lowers the interpolation's. Nothing is changed by itself: with frame generation turned on at a window
  2500 px or wider and Render resolution at 100 %, a one-time message says so, the Frame generation row's help carries the same words, and
  the row "Match window and 67 %" (`display.render_suggest`, Display > Upscaling) sets Render scale to Match window and Render resolution
  to 67 % in one step. Render resolution is greyed unless Render scale (Graphics > Quality and speed) is Match window (on a phone: Match the screen): its help says so and names that
  row. Interpolating at a lower size and enlarging the result was not built (it needs a scaling pass for the generated picture and the UI
  at full size; quality unverified).
* **Visible window check**: `python3 tools/framegen_window_check.py ...` opens a real 1280 x 896 window (display.window=0) and checks that
  frame generation runs there and that the presenter handed every 3D frame's inputs over (`fg_diag` in the `upscale` reply: `ok`,
  `no_picture` = menu / loading frames, `no_inputs`, `no_textures`). Frame generation is also checked headless by `framegen_check.py`.
* **Frame cap = real frames**, as with DLSS (`SA_FG_CAP_REAL=0`: what the screen shows, so `cap / 2` real ones): the real frames are held to
  the cap by a wait at the end of `present()` (`setFrameLimitUs`, the same `applyFrameLimit` as DLSS-G's Reflex limit). Unlimited: no limit. **Below 60** no limit is
  set: a sleep in `present()` holds the host loop that drives the game (measured: cap 30 -> 8 real fps, game at 22 fps), so the real
  frames stay at the game's own cap (30) and the screen shows 60 (`fg_why` says so). With `SA_TIMING_PACE=vblank` the game draws every other VBlank; the
  GS renderer used to take each drawn-nothing frame for a camera cut (no frame generation, a temporal upscaler reset every frame): a
  frame that drew nothing is now skipped by the pairing (`gs_hw.cpp frameDrewNothing`, `SA_MOTION_BLANK=0` = the old rule), and
  cap 30 gives 30 real / 60 shown with MetalFX temporal at 0 resets in 91 runs.
* **Frame rate strip**: Detailed reads `240 fps  120 real  MetalFX FG 2x`; Simple shows the shown rate.
* **Exclusive** with the game's Frame interpolation (`SA_INTERP`) and with the check `upscale fg`, both ways, as DLSS-G.
* **Switching safety** (the DLSS crash fix, 2ce9ede1): the depth and motion are only ever this frame's (`render/upscaler.cpp
  frameGenInputs`; the device uses them in the same `present()` and clears them), so changing the upscaler or the render resolution
  while it runs hands the interpolator nothing stale.
* **MetalFX temporal and the HUD** (M0): with MetalFX temporal the HUD is drawn after the upscaler too (`gsHwSetHudless` + `ps_hud`, now
  built for Metal; `SA_DLSS_HUD=0` / `upscale hud 0` turn it off): the accumulated history stays HUD-free.
* **Hidden runs** (`PS2X_HIDDEN=1`, no window): the interpolation and the counters run the same way (the generated picture goes to the
  interpolator's output instead of a drawable; nothing is shown, no timing). `upscale fgshot <file.png>` writes the last generated
  picture. `tools/framegen_check.py` checks this on a hidden game, `tools/metalfx_framegen_check.py` checks the interpolator
  with made-up pictures and no game, `tools/framegen_pace_check.py` the pacing arithmetic.
* **The `upscale` reply** has the same `fg_*` keys as DLSS-G (`fg_loaded`, `fg_running`, `fg_multiplier` 2, `fg_max` 2, `fg_real_fps`,
  `fg_shown_fps`, `fg_frames`, `fg_presented`, `fg_limit_us`, `fg_why`) and `fgshot=<w>x<h>` after `upscale fgshot`.
* **iOS / iPadOS**: the same code. MetalFX spatial and temporal need iOS 16 (iOS 17 for the temporal
  scaler's extra properties, guarded), the frame interpolator iOS 26 and an A-series / M GPU that has it (`@available(macOS 26.0, iOS 26.0)`
  plus the device's own support check, so older systems show the row locked with the reason). The rows (Display > Upscaling "Upscaler" and
  Display > Frame generation) are in the shared settings registry, so the touch F2 menu has them as on the Mac: the touch menu is the
  same menu. iOS presents in step with the display (no `displaySyncEnabled`) and its SDK has no `presentedTime`, so the present timeline
  shows 0 for the display time there. On iOS 16 / 17 the newer APIs are guarded. MetalFX temporal at 67 % plus generated
  frames raises the GPU load (expect throttling on a long play; try Render resolution 50-67 % first), and frame generation
  turns itself off with a message when the GPU cannot keep up.
* **Not verified** (needs a visible window with focus; none is opened for it): the real display timing of the timed presents (even
  spacing, no drops on a 120 Hz screen), how `displaySyncEnabled` and `presentDrawable:atTime:` behave with three drawables in use,
  the look of the generated pictures on a moving scene, the input delay, and whether macOS gives a hidden window drawables at all.

## Windows and Android: Streamline (DLSS SR / FG / MFG), FSR 3, Reflex

DLSS Super Resolution and DLSS Frame Generation with Reflex are built (above); FSR 3 is not. The plan as it was written
(kept for FSR 3; where it differs from what was built, the sections above are right):

* **Streamline SDK** (NVIDIA, its own licence: the SDK and the DLSS / DLSS-G DLLs are downloaded by the user or the build
  from NVIDIA, never committed; listed in the offline manifest like the other fetched parts when it is added). Loaded with
  `slInit` before the Vulkan instance: Streamline's interposer (`sl.interposer.dll`) wraps `vkCreateInstance` /
  `vkCreateDevice` / `vkQueuePresentKHR` / the swapchain calls, so the backend has to create its instance and device through
  it (volk can load the interposer instead of the loader) and ask `slGetFeatureRequirements` for the instance / device
  extensions and the queue it needs (DLSS-G needs an extra queue for its optical flow on some GPUs).
* **Extensions / features**: Vulkan 1.3 (or 1.2 + `VK_KHR_timeline_semaphore`, `VK_KHR_synchronization2`),
  `VK_NVX_binary_import`, `VK_NVX_image_view_handle` (DLSS), `VK_NV_optical_flow` / `VK_KHR_get_memory_requirements2`
  (frame generation, as `slGetFeatureRequirements` lists them), `VK_KHR_push_descriptor`.
* **Resources tagged per frame** (`slSetTag`): the colour input (render resolution), the output (window resolution), depth
  (D32F; flagged reversed), motion vectors (RG16F, in render-resolution pixels, current to previous, with
  `mvecScale` and `cameraMotionIncluded`), the HUD-less colour and the UI colour + alpha (frame generation), optionally an
  exposure value.
* **Per-frame constants** (`slSetConstants`): jitter offset, camera view-to-clip and clip-to-prev-clip matrices, the camera
  position / directions, near / far, field of view, `reset` on cuts, `depthInverted`, `motionVectorsJittered`.
* **Frame markers**: `slPCLSetMarker` (PC latency / Reflex: simulation start / end, render submit start / end, present
  start / end, input sample) around the game's frame: the EE thread's frame boundary and the main thread's execute /
  present already exist (`setFrameStamp`, `presentlog`). Reflex low-latency mode via `slReflexSetOptions`.
* **Frame generation and the present**: DLSS-G presents the generated frames itself from `vkQueuePresentKHR`; the
  backend's own pacing (`PS2X_PRESENT_REPEAT_MS`, `SA_PRESENT_DEDUP`) must step aside, and the game's frame interpolation
  must be off. Multi Frame Generation (RTX 50, up to 3 generated frames) is the same call with `numFramesToGenerate`.
* **D3D12**: Streamline also covers D3D12; this project's Windows renderer is D3D11, which DLSS SR supports through NGX but
  DLSS-G does not. Vulkan on Windows (`SA_RHI_VULKAN`, `SA_RHI=vulkan`) is the path for frame generation.
* **FSR 3** (AMD FidelityFX SDK, MIT): the upscaler and frame interpolation as Vulkan / D3D12 compute passes; the same
  inputs as DLSS (colour, depth, motion, jitter, reactive / transparency masks optional), its own swapchain proxy for frame
  pacing. It also runs on Android Vulkan GPUs that have the needed compute features (FP16, wave ops) - unmeasured.
* **What the renderer must provide first, on every platform**: the jitter and the motion vectors above. The interface in
  `rhi/upscale.h` already carries them; each backend maps `UpscaleInputs` onto its SDK's tags.

## State

| Part | State |
|---|---|
| Interface (`rhi/upscale.h`, `Device::createUpscaler`, GPU spans) | done |
| FSR 1 (EASU + RCAS), every backend | done; run on Metal only (SPIR-V / DXBC generated by the build, not compiled here) |
| Render resolution (Match window, 50-100 %) | done |
| MetalFX spatial | done (macOS 13+; weak-linked, falls back to FSR 1) |
| MetalFX temporal | done (Metal, macOS 13+, iOS 16+); Upscaler choice 3 |
| Jitter, motion vectors, depth | done: second pass (no MRT, see above), every backend's RG16F; run on Metal only, SPIR-V / MSL compiled and validated (`tools/shaderc.py --check`), DXBC and the Vulkan / D3D11 runs not verified here |
| Frame generation (MetalFX interpolator) | built (macOS 26+, iOS 26+): the generated picture presented between real frames with the HUD drawn over it, any upscaler, frame caps; verified headless and in hidden games, display timing unverified; see "MetalFX Frame Generation" |
| Frame generation (DLSS-G) | built on Windows + Vulkan with `SA_STREAMLINE`, off by default (Display > Frame generation); see "DLSS Frame Generation" |
| Frame generation (FSR 3 FG) | not built; LSFG exists on Android only |
| Own temporal upscaler (FSR 2-style, `Fsr2Temporal`) | not built: every input it needs exists now (the same `UpscaleInputs`) |
| DLSS Super Resolution | done on Windows + Vulkan with `SA_STREAMLINE` (off by default); run on an RTX 5090 Laptop; the HUD drawn after it (P3) |
| Reflex (with DLSS-G only) | low latency mode, PCL markers, the frame limit while frame generation is loaded |
| FSR 3 / XeSS | plan above; nothing built |

Check: `python3 tools/upscale_check.py --exe build/sa --iso ISO --data DATA` (hidden game: each upscaler runs or falls
back with its reason, enlarges, the picture is not black; Match window at 67 % draws two thirds of the window).
`python3 tools/motion_check.py --exe build/sa --iso ISO --data DATA [--shots DIR]` (hidden game: with the upscaler off nothing
of the motion path runs; MetalFX temporal at 67 % / 50 % runs on handed-over motion with most native draws paired; a turning
camera gives moving vectors; the frame generation check interpolates; off again stops the path; the A/B pictures), and
`--identity OTHER_EXE` (the default picture of two executables compared).

## Measurements (Apple M5 Pro, macOS 26.6, quick build, hidden window 3600x2260)

The machine was shared with other hidden games and builds while these ran: the frame rates moved by up to 30 % between
two readings of the same setting, so only the isolated GPU times are firm.

GPU time of the upscale's first stage, isolated (`upscale time 1`: the frame drawn before it is waited for, the stage runs
in a command buffer of its own; median of 6 readings):

| Input -> output | FSR 1 EASU | MetalFX spatial |
|---|---|---|
| 1529x896 -> 3600x2260 (Render scale 2x, widescreen) | 1.47 / 1.75 ms | 0.71 / 1.08 ms |
| 2412x1514 -> 3600x2260 (Match window, 67 %) | 1.40 ms | 0.76 ms |
| 1800x1130 -> 3600x2260 (Match window, 50 %) | 1.40 ms | 0.75 ms |

The RCAS pass replaces the presenter's bilinear quad in the window pass (5 taps instead of 1 filtered one); its cost was
below the noise of the frame times here.

Frame rates (game fps, median of 11 one-second readings; downtown, noon, MSAA 2x, unlimited, no vsync):

| Render scale / resolution | Off (bilinear) | FSR 1 | MetalFX |
|---|---|---|---|
| Match window 100 % (3600x2260 drawn) | 66.9 | - | - |
| Match window 67 % (2412x1514) | 119.9 | 107.6 | 99.9 |
| Match window 50 % (1800x1130) | 173.2 | 131.7 | 141.7 |

Drawing at 67 % of a 3600x2260 window is 1.5-1.8 times as fast as at 100 % here (the frame at the window's size with MSAA is
GPU-bound); the upscalers then cost 1-2 ms of that back. At Render scale 2x (the picture already 1529x896) they add the
same 1-2 ms for a sharper picture than the bilinear stretch: the HUD's edges and the text stay crisp, edges in the 3D
picture are smoother (screenshots compared by eye; no pixel metric, the hidden scenes are not identical between runs).

## Measurements of the temporal path (M5 Pro, quick build, hidden window 3600x2260, Grove Street, noon, MSAA off)

| | 67 % (2412x1514 -> 3600x2260) | 50 % (1800x1130 -> 3600x2260) |
|---|---|---|
| game fps, Off (bilinear) | 171.7 | 297.7 |
| game fps, FSR 1 | 128.2 | 187.9 |
| game fps, MetalFX spatial | 140.7 | 215.4 |
| game fps, MetalFX temporal (with motion vectors + jitter) | 105.3 | 155.7 |
| native draws paired / camera / none | 99.6 / 0.1 / 0.3 % | 99.6 / 0.1 / 0.3 % |

Upscale stage GPU time (`upscale time 1`, 50 %, median of 6): FSR 1 EASU 1.37 ms, MetalFX spatial 0.69 ms, MetalFX temporal
0.80 ms. The motion vectors cost more than the scaler: at 67 % the frame went from 6.6 to 10.5 ms (150 -> 95 fps, another
location); per frame (PS2X_RHI_GPU_TIMING, encoder spans, overlapping, so upper bounds) the motion object passes ~7 ms/s at
95 fps = ~7.3 ms per frame summed over 2 passes, the camera pass ~3 ms; the pairing on the CPU 47 us (GS stage 22 us). The
object pass runs twice per frame in SA (something reads or clears the frame's depth mid-frame: a second flush); merging
those, limiting the object pass to the picture's rows of the tall depth buffer (PassDesc area) and drawing the motion in the colour pass where no dual-source blend is used are the next optimisations (none measured).

Seen in the pictures (by eye): the motion vectors of an orbiting camera form the expected swirl
around the player (who stays still on screen); with a still free camera the static world is zero and only the peds and a
car doing a burnout have motion. Remaining artifacts: a dark ghost along the edge of a fast-turning car (its smoke and the
GS-primitive particles have the camera's motion only, no reactive mask); grass and kerb softer than FSR 1 while the camera
turns at ~9 px a frame; the static picture's mean gradient is about FSR 1's (0.38 vs 0.39 at 67 %), below MetalFX spatial's
0.73 (which also sharpens aliasing). The jitter's sign towards MetalFX (`jitterOffsetX/Y` = +jitter) follows the header's
wording; the headless sweep cannot tell the signs apart (see "The jitter's sign").
