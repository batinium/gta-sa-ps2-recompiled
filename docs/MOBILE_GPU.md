# Mobile GPUs: what to watch in the Vulkan renderer

A desk review of the Vulkan path for phone GPUs: Arm Mali / Immortalis, Qualcomm Adreno, Imagination PowerVR and Samsung
Xclipse (Vulkan), and Apple's GPUs (through Metal, where it applies). It was written from the code; nothing in it has been
measured on a Mali phone. Treat every item as "likely", not "proven", until the checklist at the end has been run on a
real device. [ANDROID.md](ANDROID.md) has the install, the device check and the custom driver; this page is about what
the renderer asks of the GPU.

Line numbers are for `src/rhi/vulkan/rhi_vulkan.cpp` unless a file is named.

## Why phones are different

A desktop GPU draws straight into memory. A phone GPU is tile-based: it cuts the picture into small tiles, keeps one tile
in fast on-chip memory, draws everything that lands in it, and only then writes the tile out. That is cheap as long as a
render pass runs to its end. It is expensive when a pass is **loaded** from memory at its start, **stored** to memory at
its end, or **broken in the middle** (a copy, a readback, a texture upload between two draws): each of those moves the whole
target through the slow memory bus. The GS renderer here works on big targets (the PS2 frame is 640 x 2048 texels, scaled
by the internal resolution), so the way passes begin, end and break matters more than any shader.

## What the renderer already does well

- Required features are checked before the device is made (`usable`, line ~1665) and a missing one is reported by name; the
  Android device check says the same before Play.
- Optional features have fallbacks: no push descriptors (descriptor sets per draw, line ~2700), no depth clamp (clipped),
  no dual-source blending (Mali has none: single-source blend, `gs_hw.cpp toSingleSource`), no `PointSize` output except in the point
  vertex shader (the Adreno 840 driver refuses it, `gs_draw.hlsl` line ~52).
- Barriers are narrow (per-layout stage and access masks, line ~3100), not whole-pipeline. `PS2X_RHI_FULL_BARRIERS=1` is the old way.
- The pipeline cache is saved and reloaded on Android with a header check (line ~74-130), which hides most of a phone driver's
  1-30 ms-a-pipeline compile cost after the first run.
- The pixel shader does not write depth by default (`PS2X_HW_SHADER_DEPTH`, `gs_hw.cpp` ~2993): early depth test stays on, which matters
  most on Mali and Adreno.
- Pre-rotation is not used but the "suboptimal because the compositor rotates" case is understood (line ~2035).
- All textures are RGBA8 and the depth buffer is D32F, so there is no compressed-format problem (BC does not exist on phones,
  and nothing here asks for it).

## Risk list

Severity: **High** = can stop the game starting or costs a large share of the frame; **Medium** = a visible cost or a bug
on some drivers; **Low** = tidy-up or unlikely.

| # | Sev | Risk | Where | What to do |
|---|---|---|---|---|
| 1 | High | **Passes load and store the whole target.** Every pass starts with `LOAD` and ends with `STORE` for colour and depth. The renderer tells the backend which part it drew (`PassDesc::areaWidth/Height`), but the Vulkan backend ignored it, so a 640x448 picture in a 640x2048 target moved 4.5x the pixels, times scale squared, times MSAA samples, at every pass break. Metal already used the area. | `startRendering` ~2440-2475; `beginPass` ~1168; `gs_hw.cpp bindPass` ~2682 | **Fixed in this branch**: the render area is the drawn part on Android (`SA_VK_PASS_AREA`, below). Measure the number of passes (`passes`, `suspends` in `PS2X_RHI_STATS`). |
| 2 | High | **Needs Vulkan 1.3 twice**: the loader *and* the GPU driver must say 1.3. Most phones before Android 13 / 2022 hardware report 1.1 or 1.2, even when the GPU has dynamic rendering and synchronization2 as extensions (Adreno 6xx/7xx, newer Mali). | `create` ~671, `usable` ~1672, `listVulkanGpus` ~3637 | Decide how many phones this costs. A fallback to `VK_KHR_dynamic_rendering`, `VK_KHR_synchronization2`, `VK_EXT_extended_dynamic_state` and `VK_EXT_shader_demote_to_helper_invocation` is possible but touches every barrier call; the probe already lists those extensions (`src/android/probe/vk_probe.cpp` ~69). Until then the message must stay plain. |
| 3 | High | **Mid-frame readbacks and copies break the pass.** `copyTexture`, `updateTexture`, `readTexture`, `resolveTexture` and `generateMips` all end the rendering (`outsideRendering`, ~2429); on a tile GPU that is a store plus a later load of colour and depth. A draw that samples its own target copies the whole target first (`gs_hw.cpp feedbackCopy` ~4259). `readTexture` also waits for the GPU (`flushAndWait` ~2365): the dual-world sink does this every frame it is on. | `rhi_vulkan.cpp` ~905-1000; `gs_hw.cpp` ~2406, ~3620, ~4259 | Count `suspends` per frame on the phone. Keep dual-world off on mobile. A feedback copy limited to the draw's bound (not the whole target) is the next cheap win. |
| 4 | High | **MSAA is stored multisampled, then resolved by a copy command.** `vkCmdResolveImage` (~1002) after the pass has stored all samples to memory; the resolve inside the pass (`resolveImage` + `DONT_CARE` store of the multisampled image) is what Mali and Adreno are built for. Default is MSAA off (`display.msaa` 1), so this only hurts when a player turns it on. | `resolveTexture` ~983; `startRendering` ~2459 | Leave MSAA out of the mobile presets until a pass-resolve exists. If tested at 2x/4x, expect a large GPU-time rise. |
| 5 | Medium | **Depth is D32F and always stored.** 4 bytes a sample, written back at every pass end, even if nothing reads it later. D24 / D16 do not fit the PS2's 24-bit Z with the `Z24 / 2^n` mapping used, so the format is probably right, but the store is only needed where a later pass loads the depth. | `startRendering` ~2469-2470; `vkFormat` ~291 | Low-risk idea once the pass area is measured: `DONT_CARE` store for a depth buffer that the renderer clears at the next use. Needs a "depth is dead after this pass" flag from `gs_hw.cpp`. |
| 6 | Medium | **Pipelines are made on first use, inside the draw call.** The cache hides it on the second run, but the first run on a phone stutters every time a new blend / format / sample-mode combination appears (~1-30 ms each, a driver cache is also only valid for one driver version). | `variant` ~2815, `vkCreateGraphicsPipelines` ~2924 | Test the first-run hitches in the checklist. A warm-up of the common variants behind the loading screen is the fix if it is bad. |
| 7 | Medium | **No pre-rotation.** A landscape game on a portrait panel gets `preTransform = IDENTITY` and the compositor rotates every frame. `VK_SUBOPTIMAL_KHR` is deliberately ignored for it. On Adreno and Mali this is often a GPU composition pass, costing power and some latency. | `createSwapchain` ~2035 | Rotating in the final present pass (`present.hlsl`, one full-screen quad) is a small shader change plus a transform in the touch mapping; do it only if the phone shows a power or latency cost. |
| 8 | Medium | **The swapchain asked for `TRANSFER_DST` without checking it** is offered. A surface that does not list it fails `vkCreateSwapchainKHR` (a black picture, "swapchain" failure report). Extra usage flags can also stop a driver compressing the images. | `createSwapchain` ~2029 | **Fixed in this branch**: added only when the surface supports it (same on every desktop GPU). |
| 9 | Medium | **Precision and depth equality.** All shaders are full float (no `mediump`), which is correct and safe, but heavier than needed on Mali for the colour maths. The GS draw reads the interpolated depth for the PS2 depth test: with `PS2X_HW_SHADER_DEPTH` off the hardware's own depth interpolation is used, and tile GPUs interpolate depth with less precision than a desktop. Decals drawn at equal depth (GS `ZTST` greater-equal) and shadows may z-fight where a desktop does not. | `gs_draw.hlsl` ~16-18, ~88; `gs_hw.cpp` ~2993 | Look at road markings, decals and shadow quads on the phone first. `PS2X_HW_SHADER_DEPTH=1` is the switch to try (costs early-Z). |
| 10 | Medium | **`discard` for the alpha test.** A shader that can `discard` after a texture fetch makes the GPU wait for the shader before it can settle the depth of those pixels, so overlapping foliage and fences cost more than opaque geometry (worst on Mali, where `discard` plus a depth write disables early depth). Overdraw is the multiplier. The shader is specialised per sample mode (`SAMPLE_MODE`), which keeps each variant small. | `gs_draw.hlsl` ~460 | Compare a tree-lined street with foliage on and off before changing anything. |
| 11 | Medium | **`SV_ClipDistance` on every vertex**, written as a constant `(1, 1)` for plain GS draws. It is an extra interpolated value and is required by `usable` (`shaderClipDistance`). | `gs_draw.hlsl` ~76, ~88; `usable` ~1700 | A vertex shader variant without it for the plain draws is a small, safe change; only needed if vertex or varying bandwidth shows in a profile. |
| 12 | Medium | **Integer work in the pixel shader**: wrap with `%`/`&`, `Load` of integer coordinates, the 16-bit dither table (`ditherAt`). Mali and Adreno run 32-bit integer ops at full rate, so this is fine, but `wrapc` for non-power-of-two textures uses a modulo (two divisions per tap). | `gs_draw.hlsl` ~130-150, ~232 | Only the non-power-of-two native effect buffers hit it. Low priority. |
| 13 | Medium | **Dynamic depth state** (`DEPTH_TEST_ENABLE`, `DEPTH_WRITE_ENABLE`, `DEPTH_COMPARE_OP`, Vulkan 1.3 core) is used to share pipelines. Some early 1.3 phone drivers handle these dynamic states slowly or wrongly. | `variant` ~2900, `dynamicDepth` ~213 | `PS2X_RHI_STATIC_DEPTH=1` forces the static state: first thing to try if depth looks wrong only on one driver. |
| 14 | Low | **Memory.** Upload rings and staging use `HOST_COHERENT` (no `HOST_CACHED`): the right choice on unified memory and fine on all phone GPUs. The ring grows in 8 MB chunks and aborts if the allocation fails (`ringAlloc` ~2520): on a phone low on memory that is a crash instead of a message. Large targets get dedicated allocations (~828); the count stays far below `maxMemoryAllocationCount` (4096 on Mali and Adreno) because VMA pools the rest. | `ringAlloc` ~2500-2530, `kRingChunk` ~152 | Watch `[rhi] upload memory failed` in the log under memory pressure. |
| 15 | Low | **Limits that are fine**: no push constants; 4 uniform buffers, 8 sampled images and 8 samplers in one set (every phone allows 16+ per stage); uniform blocks are a few hundred bytes (limit 64 KB); ring alignment 256 covers `minUniformBufferOffsetAlignment` (64 on Mali, up to 256 on old Adreno); `maxStorageBufferRange` is not used. | `kUniformSlots` ~72, `kRingAlign` ~153 | None. |
| 16 | Low | **Mip generation by `vkCmdBlitImage`** with linear filtering on RGBA8: required to be supported by the spec, so safe; each level is its own barrier and it breaks the pass. Done at texture upload, not per frame. | `mipChain` ~3070-3095 | None. |
| 17 | Low | **Depth format has no fallback** (`D32_SFLOAT` only, no query). Every Mali and Adreno has it; a driver without it would fail every pipeline. | `vkFormat` ~291 | A `vkGetPhysicalDeviceFormatProperties` check in `usable` would turn that into a clear message. |
| 18 | Low | **`VK_KHR_push_descriptor` is optional** and the fallback allocates sets from per-frame pools of 1024 sets; a scene with more than 1024 descriptor changes in a frame allocates a new pool (handled, slower). | `allocateSet` ~2190 | `SA_VK_PUSH_DESCRIPTOR=0` tests the path on any GPU. |

### Known driver behaviour to keep in mind

These are the usual suspects on phones. None is confirmed for this game; they are where to look when a picture is wrong on
one vendor only.

- **Adreno (stock driver)**: has refused a pipeline whose vertex shader writes `PointSize` (already handled). Turnip (a custom driver) is
  usually closer to the spec, so a difference between stock and Turnip is a driver bug, not the game.
- **Mali / Immortalis**: no dual-source blending (handled), `shaderClipDistance` present on Valhall and later. `VK_KHR_push_descriptor`
  is missing on many; both are handled. Shaders with `discard` and depth writes lose early depth. Large uniform blocks
  and many vertex attributes are fine here.
- **PowerVR**: tile-based like the others; full-screen passes that load and store are the main cost. Driver quality on
  Vulkan 1.3 is the open question, not the renderer.
- **Xclipse (RDNA based)**: immediate-mode-like and close to a desktop driver; expect desktop behaviour with a phone's
  memory bandwidth.
- **Apple (Metal)**: tile-based. The Metal backend already honours the pass area (`rhi_metal.mm` ~869-875), which is the
  fix item 1 brings to Vulkan.

## Changes made with this review

| Change | Switch | Default |
|---|---|---|
| The Vulkan render area is `PassDesc::area`, so a tile GPU loads and stores only the drawn part (risk 1). The scissor is cut to it at the draw (the existing clamp), the viewport is still the whole target, as in Metal. | `SA_VK_PASS_AREA=0` (off) / `1` (on) | On in Android builds, off on the desktop (desktop output is unchanged) |
| The swapchain asks for `TRANSFER_DST` only when the surface offers it (risk 8). | none | Always (no change where it was offered) |

## What to test first on a real phone

In this order; stop and write down the GPU, driver and Android version at the first failure.

1. **It starts.** Settings > Device shows green or yellow, Play reaches the first frame. If it stops: the report names the
   missing feature (risk 2) or the failing step (swapchain, pipeline).
2. **The picture is right** in the first minute on foot and in a car: no black or striped areas, no missing HUD, no
   wrong blending on smoke, shadows and glass (the single-source blend path on Mali), no flicker on road markings (risk 9).
3. **Frame time at the default preset**, standing, walking, driving fast through the city (streaming). Note the GPU time
   if the stats overlay shows it (`PS2X_RHI_STATS`), and the `passes`, `suspends` and `waits` per frame.
4. **Pass area on and off**: `SA_VK_PASS_AREA=0` against the default, the same spot. The GPU time and the memory
   bandwidth should drop with it on; the picture must be identical. If anything differs (a cut-off edge, an old frame
   showing at a border), leave it off and report which draw.
5. **First-run hitches**: delete the pipeline cache (`vk_pipelines.bin` in the app's cache folder), play two minutes, then play
   the same two minutes again. The second run should be smooth (risk 6).
6. **Rotate the phone and fold / unfold** (foldables): the picture must follow without a stretch or a black frame (risk 7).
7. **Heat and battery** after 15 minutes at the same spot: sustained clocks, not the first minute, decide whether the
   game is playable.
8. **Optional settings**: internal resolution 2x, MSAA 2x (expect a large cost, risk 4), draw distance and foliage on a tree-lined street (risk 10).
9. **Memory**: switch the app away and back; low-memory kill and surface loss must come back to a picture.

## Checklist for a new phone

- [ ] Device check: Vulkan 1.3 loader and driver, features green; yellow items written down (no dual-source, no push descriptors, no depth clamp).
- [ ] Starts, shows a frame, no `[rhi] pipeline ... failed` line in the log.
- [ ] Road, sky, water, vehicles, pedestrians, HUD and menus look right; compare one frame with the desktop at the same spot.
- [ ] Transparent things (smoke, glass, shadows, the radar) look right with single-source blending where the device has no dual-source.
- [ ] Frame time and `passes` / `suspends` / `waits` noted at the default preset.
- [ ] `SA_VK_PASS_AREA=0` and `1` give the same picture; GPU time noted for both.
- [ ] `PS2X_RHI_STATIC_DEPTH=1` compared if any depth problem appears.
- [ ] `PS2X_HW_SHADER_DEPTH=1` compared if decals or shadows z-fight.
- [ ] First run against second run: pipeline-cache hitches.
- [ ] Rotation, fold, background and return, lock screen: no black or stretched frame, no lost surface.
- [ ] 15 minutes of play: clocks, temperature, battery.
- [ ] Driver name and version, GPU, Android build and the device report saved with the result.
