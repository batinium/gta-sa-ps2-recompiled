// [sa] More of the GS renderer's interface, for the app's own code only. Not in include/runtime/gs/gs_hw.h: every file below include/ is
// part of the game pack's interface id (CMakeLists.txt, SA_PACK_ABI), and a new declaration there would make the app refuse every pack
// players have made. What the recompiled code does not see goes here (tools/pack_abi_check.py).
#pragma once

#include "runtime/gs/gs_backend.h"
#include "runtime/gs/gs_hw.h"

// GSNativeDraw::worldResidency of a transient strip drawn with indices: `vertices` are the vertices once each, then drawCount 16-bit
// indices in the same block, filled up to a whole vertex (vertexCount counts both). A VU strip with gaps names each vertex about
// three times: three times the bytes through every queue and into the GPU's buffer, and as many runs of the vertex program.
inline constexpr uint8_t kGsIndexedStrip = 4u;
inline constexpr uint32_t gsIndexRows(uint32_t indices, uint32_t stride) { return (indices * 2u + stride - 1u) / stride; }

// The five-argument gsHwRegisterHostTextureMips with `reloadable` (a texture replacement whose owner can read its file again): the CPU
// copy is dropped once the GPU has the texture, so it is held once, not twice (SA_HOST_TEX_DROP=0 keeps it). Any thread.
void gsHwRegisterHostTextureMips(uint64_t key, uint32_t width, uint32_t height, std::shared_ptr<const std::vector<uint32_t>> pixels,
                                 std::shared_ptr<const std::vector<uint32_t>> mips, bool reloadable);
// True: the GPU's copy went too (the anisotropy was changed): the renderer asked for the replacement again and it must be registered
// again. Any thread.
bool gsHwHostTextureLost(uint64_t key);
// [sa] The PS2's dithering of the 16-bit display frame (F2 > Graphics > Dithering): 0 = off (8 bits kept), 1 = PS2 pattern (the GS's 4x4
// DIMX dither and the 5-bit truncation, one cell per PS2 pixel at any render scale), 2 = smooth (the same colours, the dither's mean:
// no dots; the default). Live, from the next draw. SA_DISPLAY_DITHER in the environment wins. Any thread.
void gsHwSetDither(int mode);
// The game's frame rate is limited to 60 or less: one of the things that choose between one and two passes a draw (PS2X_HW_ONE_PASS). Any thread.
void gsHwFewFrames(bool few);
// Frame interpolation rests although the player has it on (a limit of 30 fps: a rate chosen to save work). Any thread.
void gsHwPauseInterpolation(bool on);
// How long the picture shown last had been finished when the main thread took it (ns; -1: none yet). Any thread.
int64_t gsHwFrameWaitedNs();

// [sa] Which of several replacements with the same index data a palette picks. Off: the picker before 2026-12-20 (the last upload at
// the palette's address counts even when it is gone, no match takes the first entry), also SA_TEXMOD_PICK=0. Any thread.
void gsHwSetTexturePick(bool on);
struct GSHwTexPickStats // since the last take; a lookup = a bind not served from the bind caches whose index data has several entries
{
    uint64_t lookups = 0, remembered = 0, unmatched = 0; // remembered: no palette upload matched, the texture's earlier match was taken
    uint64_t flips = 0;                                  // a texture (index data + palette) drawn with another picture than the last time
    size_t textures = 0, flipping = 0;                   // how many textures were looked up / changed their picture more than once
};
GSHwTexPickStats gsHwTexturePickTake();
// [sa] Ground grass in one pass without depth (Grass: Simple): cheaper for the graphics chip, thick grass looks softer. Any thread.
void gsHwSetGrassFlat(bool on);
// [sa] HDSHARP: how replacement textures (gsHwSetTextureReplacements' full variants) are read, for a game that wants it apart from
// gsHwSetAnisotropy: anisotropic filtering with up to `anisotropy` samples (2..16) over their own mip chain, the level chosen by their own
// size; the game's TEX1 (made for the disc texture's size) is not applied to them. 0: as before (plain trilinear, or with
// gsHwSetAnisotropy on the game's TEX1 bias). PS2X_HW_REPL_ANISO=<n> and `replaniso N` live win over it (0 = as before). Any thread.
void gsHwSetReplacementAnisotropy(int anisotropy);

// [bully] A mod script's mirror (the PC script loader's mirror mod): each 3D frame's picture mirrored right after its last 3D draw
// (native, or depth-tested and not at the far plane), so the HUD and text drawn over it stay readable. 1 left to right, 2 upside
// down, 3 both, 0 off; asked for again at least every 0.25 s, else it ends by itself. gsHwMirroredScenes: frames mirrored so far
// (none: this renderer cannot, the caller mirrors the whole picture). Any thread.
void gsHwSetMirrorScene(int flags);
uint64_t gsHwMirroredScenes();
// [bully] The game's HUD box for gsHwSetMirrorScene, in the frame's pixels (x0, y0, x1, y1; an empty box: none): a draw wholly inside it
// is HUD (a radar map depth-tested against its mask), never taken for the 3D picture's last draw, so it is not mirrored. Any thread.
void gsHwSetMirrorKeepOut(int x0, int y0, int x1, int y1);

// [bully] DECALZ: a native draw (GSNativeDraw::VcsWorld / VcsLit) in the decal state - textured, blended, depth-tested GEQUAL or GREATER,
// no depth write: what the GS path offsets by SA_SHADOW_ZBIAS - is brought `z24Units` nearer (1/16777216 of the depth range each; 0: off, the default). A poster or a patch of graffiti
// lies in the plane of its wall: on the GS an equal depth passes GEQUAL, the GPU's float interpolation of two different meshes' depths
// does not come out equal and the wall showed through in stripes. Any thread.
void gsHwSetNativeDecalBias(float z24Units);
// Native draws brought nearer so far (the decal state, or asked for by the submitter in kGsNativeNearerSlot)
uint64_t gsHwNativeDecalDraws();
// [bully] GSNativeDraw::constants[kGsNativeNearerSlot] > 0 (no native kind reads it): that many Z24 units nearer, whatever the state
inline constexpr int kGsNativeNearerSlot = 119;
// [bully] HOSTTEX: a host texture's GPU copy made ahead (on the texture helpers, from the moment gsHwRegisterHostTextureMips has it): true
// once it is made or none is being made. A loader waits for its model's textures so their first draw does not wait for them. Any thread
// but the main one.
bool gsHwHostTextureReady(uint64_t key, int timeoutMs);
// [bully] HOSTTEX: host textures queued to be made ahead so far, and those of them a draw took made
void gsHwHostPremadeStats(uint64_t &queued, uint64_t &used);
