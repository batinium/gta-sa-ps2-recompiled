# Shaders: one source, every backend

Every shader of the game and the launcher is written once, in HLSL, and compiled at build time for each graphics
backend the build has:

| Backend | Output | Compiler | Script |
|---|---|---|---|
| D3D11 (Windows) | DXBC (shader model 5.0; the launcher 4.0) | `D3DCompile` in Windows' own `d3dcompiler_47.dll` (what fxc runs; no Windows SDK) | `tools/hlsl_dxbc.py` |
| Vulkan (Linux, Android, opt-in on Windows) | SPIR-V (Vulkan 1.3; the launcher 1.1) | glslang's HLSL front end | `tools/hlsl_spirv.py` |
| Metal (macOS, iOS) | MSL text (Metal 3.0), compiled by the OS when the renderer starts | glslang, then SPIRV-Cross | `tools/hlsl_msl.py` |

Each script writes a C++ header holding one array (`<name>` for DXBC, `<name>_spv`, `<name>_msl`); the backend passes
it to `rhi::Device::createPipeline` as `ShaderCode` (`src/rhi/rhi.h`). There are no hand-written per-backend copies:
the only shaders the game runs that do not come from here are Dear ImGui's own D3D11 backend (`imgui_impl_dx11`, compiled by D3DCompile when the D3D11 backend draws its UI) and
the optional Android frame generation, whose shaders are read from the user's own files at run time.

## The sources

| File | Entry points | What |
|---|---|---|
| `src/render/shaders/present.hlsl` | 2 | the game picture to the window (a textured quad) |
| `src/render/shaders/gs_draw.hlsl` | 47 | the GS hardware renderer: 5 vertex shaders, the pixel shader in 42 variants (7 texture reads x dual-source / single-source alpha / no depth write) |
| `src/render/shaders/gs_util.hlsl` | 7 | full-screen quad, blit, colour / depth fill, the depth-write backdrop and fog passes |
| `src/render/shaders/ui.hlsl` | 2 | Dear ImGui through the RHI |
| `launcher/render/d3d11/ui.hlsl` | 2 | the launcher's UI |

`python3 tools/shaderc.py --list` prints the full list (60 entry points today). On this list, the build makes about
0.9 MB of SPIR-V and 0.5 MB of MSL text.

## Adding a shader (a post-process pass, an upscaler, a sharpen)

1. Write the HLSL in `src/render/shaders/<name>.hlsl`. Use the register conventions below and plain shader model 5
   features (see "Limits").
2. Add one line per entry point to `src/render/CMakeLists.txt`:
   `sa_shader(shaders/<name>.hlsl ps_main ps_5_0 kMyEffectPS my_effect_ps.h [NAME=VALUE ...])`.
   The profile's first two letters choose the stage (`vs` vertex, `ps` pixel); the defines make variants.
3. Include the headers in a `.cpp` of `src/render` (see `gs_shaders.cpp`): `my_effect_ps.h` from `dxbc/`, `spirv/`
   or `msl/` for the backend being built, and hand the array to `PipelineDesc::pixel`.
4. Run `python3 tools/shaderc.py --check --only <name>`: it compiles the new shader for every backend this computer
   can and validates the result (below). The merge gate runs the same over every shader.

Nothing else is listed anywhere: `tools/shaderc.py` reads the `sa_shader()` lines.

### Register conventions (one layout for all three)

| HLSL | D3D11 | Vulkan (set 0) | Metal |
|---|---|---|---|
| `cbuffer ... : register(bN)` | slot N | binding N | `[[buffer(N)]]` |
| `Texture2D ... : register(tN)` | slot N | binding 16 + N | `[[texture(N)]]` |
| `SamplerState ... : register(sN)` | slot N | binding 32 + N | `[[sampler(N)]]` |
| vertex buffer | slot 0 | binding 0 | `[[buffer(30)]]` |

- Every module's entry point is renamed (`main` in SPIR-V, `sa_main` in MSL); the backends look for that name.
- Clip space is D3D's on every backend (y up, depth 0..1); no flips in the shader.
- `SA_SPIRV=1` is defined for Vulkan and Metal, `SA_MSL=1` for Metal, `SA_MSL_VERTEX=1` for Metal vertex shaders:
  for the few backend-only lines (the point size).
- Dual-source blending: name the second colour output `blend` in the pixel shader's output struct (as `PSOut` in
  `gs_draw.hlsl`); the scripts move it to location 0 index 1 for Vulkan and Metal.
- Metal has 16 sampler slots, so keep sampler registers below 16.

## tools/shaderc.py

```
python3 tools/shaderc.py --list                       the shaders
python3 tools/shaderc.py --check                      compile + validate every shader for every backend here
python3 tools/shaderc.py --out DIR                    ... and write the headers (DIR/render|launcher/<backend>/)
python3 tools/shaderc.py --compare build/release      fail when a header differs from a CMake build's
    [--only WORD] [--backend spirv,msl,dxbc] [-j N] [--quiet]
```

It calls the same functions as the build's scripts, so its headers are the build's byte for byte (`--compare`
checks it), and the output does not depend on the job count or the run. `cmake --build <dir> --target
sa_shaders_check` runs `--check` from a configured build.

Validation, per backend:

- SPIR-V: `spirv-val --target-env <the shader's Vulkan version>` (SPIRV-Tools) when it is found: `SA_SPIRV_VAL`, the
  `PATH`, Homebrew's folder. It is optional and not bundled (Homebrew: `spirv-tools`; Debian / Ubuntu:
  `spirv-tools`; the Vulkan SDK has it). Without it the SPIR-V is compiled but not validated, and the summary says so.
- MSL (macOS): the OS's own Metal compiler, as the game uses it at run time (`tools/shader_check/msl_check.m`: Metal
  3.0, safe math, the `sa_main` entry point). The checker is built with the system clang into `build/cache/` on first
  use (about a second). On a computer without a Metal device the MSL is compiled but not validated.
- DXBC: Windows only (D3DCompile is the device's own compiler). On macOS and Linux the summary says "not verified":
  the HLSL is still parsed and type-checked by glslang for the other two backends, but fxc-specific errors (a
  register overflow, an SM 5.0 limit) show only on a Windows build.

Compilers: `SA_GLSLANG` / `SA_SPIRV_CROSS`; else the pinned build of `tools/shader_tools.py` in this checkout, or in
the main checkout when run from a git worktree; else `glslang` on the `PATH` (Vulkan only, and not the pinned version).
With none, `--check` reports "skipped" and passes: a fresh clone has no compilers before its first build.

Offline: nothing new is downloaded. glslang and SPIRV-Cross come from the pinned sources that `tools/deps.py`
already bundles (`tools/shader_tools/CMakeLists.txt`, built in about a minute), the Metal checker from the system's
clang and Metal framework, spirv-val from the system when it is there.

## Why HLSL with glslang and SPIRV-Cross

The choice was made when the Vulkan and Metal backends were added and is kept for new effects:

- D3D11 needs DXBC, and only Microsoft's compiler makes it (fxc / D3DCompile, Windows only). Writing the shaders in
  HLSL lets that compiler read the source directly; any other source language would need one more translation
  (to HLSL) before it, and a second place for errors.
- glslang's HLSL front end and SPIRV-Cross are small, pinned to the Vulkan SDK tag the Vulkan headers use, built from
  source with the project's own CMake and Ninja (about 20 s to configure and 45 s to build on an M-series Mac), and
  BSD-3-Clause / Apache-2.0 (`THIRD_PARTY_NOTICES.md`). They already work offline through `tools/deps.py`.
- DXC (Microsoft's newer compiler: HLSL to DXIL and SPIR-V) was the other candidate. It is an LLVM fork: much larger
  to fetch and build, it does not make DXBC (so D3D11 would still need D3DCompile), and nothing in the project needs
  DXIL until there is a D3D12 backend.
- GLSL as the source (glslang to SPIR-V, SPIRV-Cross to MSL and HLSL) would add an HLSL translation step for D3D11
  and lose the one-to-one D3D register layout.

## Limits

- The RHI has no compute pipelines: effects are full-screen pixel shaders (as the GS renderer's utility passes and the
  spatial upscaler's EASU and RCAS passes are). glslang compiles `cs_5_0` HLSL to SPIR-V compute and SPIRV-Cross to
  MSL kernels; adding a `--stage comp` to the scripts is the small part, a compute API in `rhi.h` the large one.
- glslang's HLSL front end covers shader model 5 well; shader model 6 features (wave intrinsics, templates, 16-bit
  types) are partial or missing there and absent from DXBC. Keep shared shaders to SM 5.
- There is no D3D12 backend, so no DXIL. When one is added, DXC becomes a fourth output of the same `sa_shader()`
  lines.
- The Metal output is compiled by the device when a pipeline is first made (Apple's Command Line Tools have no Metal
  compiler). The check above catches the errors at build time; the compile time is still paid at run time.
