// [gta-recomp] Hardware GS renderer (D3D11 through the RHI, src/rhi; was OpenGL 3.3).
//
// The game thread records: GSHwBackend implements GSRasterBackend, keeps VRAM, transfers and CLUTs in an
// embedded GSCpuBackend (everything but drawing), turns primitives into batched draws, decodes textures
// (cached) and hands each frame's command list over at VBlank. The main thread executes the lists on the
// window's RHI device (render targets, depth, blending, alpha test, fog) and shows the display circuit.
//
// PS2X_GS=hw selects it. PS2X_HW_SCALE=<1..8> renders at that multiple of the PS2 resolution.
#pragma once

#include <string>

#include "runtime/gs/gs_backend.h"

#include <cstdint>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

namespace rhi
{
    class Device;
    class Texture;
}

struct GSHwOptions
{
    uint32_t scale = 1;
    bool nativeFrame = false; // [gta-recomp] PS2X_HW_SCALE=0: the picture's targets at the window's resolution
    uint32_t msaa = 1;        // [gta-recomp] PS2X_HW_MSAA: samples for the picture's targets (1 = off)
    uint32_t anisotropy = 0;  // [gta-recomp] PS2X_HW_ANISO: anisotropic filtering of the game's textures (0 = off)
    static GSHwOptions fromEnvironment();
};

// Main thread side.
class GSHwPresenter
{
public:
    virtual ~GSHwPresenter() = default;
    // Main thread, with the window's device: run every frame recorded since the last call. Returns the texture
    // holding the newest displayed picture (alpha = 1, row 0 at the top; owned by the renderer, valid until the next
    // call) and its size; false until a first frame has been displayed.
    virtual bool executeAndGetDisplay(rhi::Device &device, rhi::Texture *&texture, uint32_t &width, uint32_t &height) = 0;
    // [gta-recomp] Whether the displayed frames draw 3D (depth-tested or native draws), with some hysteresis: frames that
    // are only 2D (loading screens, menus) are presented at 4:3 in widescreen.
    virtual bool showing3d() const = 0;
    // [gta-recomp] One line about the frames composed last (draws, native draws, 3D, displayed buffer): diagnostics.
    virtual std::string lastFrameInfo() const = 0;
};

class GSHwBackendHandle : public GSRasterBackend
{
public:
    // Game thread, at VBlankStart: close the frame's command list (privRegs: PMODE..BGCOLOR in GS order).
    virtual void endFrame(const uint64_t (&privRegs)[15]) = 0;
    virtual GSHwPresenter &presenter() = 0;
    // [sa] The game time of the frame the next endFrame closes (ns on the host clock, the clock the game ran the frame
    // at) and the host time it started: the frame interpolation's time line (gsHwSetFrameInterpolation). The thread that
    // calls endFrame, right before it; a frame without one has 0 (no interpolation from or to it).
    virtual void setFrameStamp(int64_t stampNs, int64_t startNs)
    {
        (void)stampNs;
        (void)startNs;
    }
};

// [sa] Frame interpolation (native draws only). With frames shown as the game finishes them (gsHwSetShowEveryFrame) and
// a game slower than the host frames, the host frames between two game frames show the newest frame again with every
// native draw (GSNativeDraw: the world, vehicles, peds) drawn at a matrix between the previous frame's and this one's
// (matched by vertex content, texture and screen position; a draw with no match, a camera cut or a teleport is drawn
// as recorded). Everything else (GS primitives: HUD, particles, sky, shadows) is drawn as recorded, so it moves at the
// game's rate. The native picture lags the newest game frame by up to one game frame (the interpolation's delay).
// Off by default. Any thread.
void gsHwSetFrameInterpolation(bool on);
bool gsHwFrameInterpolation();
bool gsHwFrameInterpolationActive(); // [sa] on and shown as it goes (host pacing): the held frame is drawn again between frames
// [sa] Main thread (after executeAndGetDisplay): the game time the picture shows (the frame stamps, setFrameStamp,
// interpolated), 0 if unknown; and the time from the newest frame's start to its first execution (0 if unknown).
int64_t gsHwShownStampNs();
int64_t gsHwStartToShowNs();
// [sa] Main thread: how many game frames the renderer has shown so far (the present timeline's game frame id).
uint64_t gsHwShownSerial();
// [sa] CAMSTRAFE, main thread: the last executed batch drew nothing and shows the same buffer as the one before (a VBlank
// without a game frame at VBlank pacing): the same picture again. The serial above does not count it.
bool gsHwLastBatchBlank();
// [sa] Counters of the interpolation since the last reset (control channel): frames, replays, matched draws, cuts.
std::string gsHwInterpReport(bool reset);

std::unique_ptr<GSHwBackendHandle> makeHwRasterBackend(const GSHwOptions &options);

// [gta-recomp] The image-quality options changed while playing (the settings menu, without a restart): taken at the next
// frame boundary - the internal resolution (1..8, 0 = the native frame) and MSAA (1, 2, 4, 8) by the main thread before
// it executes the next frames (the targets are made again at the new size / samples on their next use, contents rescaled;
// the depth buffers and the spare targets are let go), anisotropic filtering (0 or 2..16) by both: the executor's samplers
// at once, the GS stage's texture cache emptied at its next frame end so every texture is decoded again with (or
// without) its mip chain. Before the renderer exists they only set what it starts with. Any thread.
void gsHwSetInternalScale(int scale);
void gsHwSetMsaa(int samples);
void gsHwSetAnisotropy(int anisotropy);

// [gta-recomp] Widescreen (docs/SETTINGS_MENU_WIDESCREEN.md): 2D draws (no depth test, into a 640-wide target, not
// covering the whole width) are squeezed horizontally by `factor` around the middle, so the HUD keeps its 4:3 shape in a
// wider picture. 1 = off. Any thread.
void gsHwSetHudSqueeze(float factor);
// [gta-recomp] Vert+ (a picture narrower than 4:3, shown taller than the 640x448 frame): the same squeeze vertically, by
// `factor` = display aspect / (4:3) around the middle (or the element's top / bottom anchor), so the HUD keeps its 4:3
// shape in a taller picture. 1 = off (4:3 and wider). Any thread.
void gsHwSetHudSqueezeVertical(float factor);

// [gta-recomp] Per-element HUD placement in widescreen: the game names a 2D primitive's anchor from its vertices'
// positions (x, y pairs in pixels, XYOFFSET removed). Squeezed (as above) towards the anchor: the left edge, the right
// edge or the middle; Stretch keeps the 640-wide position (full-screen draws). None = the squeeze heuristic alone.
// Called on the thread that processes GS packets; set it from any thread. nullptr = off.
// [sa] 16 bits: the horizontal kinds need 4 (the scope's value 8 collided with the cluster flag in the old 3 + flags layout)
enum : uint16_t
{
    GSHwAnchorNone = 0,
    GSHwAnchorCentre,
    GSHwAnchorLeft,
    GSHwAnchorRight,
    GSHwAnchorStretch,
    GSHwAnchorHide, // [sa] the primitive is not drawn (an element the player hides)
    GSHwAnchorKeep, // [sa] not a HUD / menu primitive (the sun and moon sprites, already placed for the wide view): no squeeze, no layer, no menu frame
    // [sa] sniper scope: Fill = the primitive covers the whole picture (its vertices go to the 640x448 corners, drawn
    // like a stretched fade, so the scope's black surround reaches the screen edges); Scope = squeezed about the middle by
    // the factor that makes the 4:3 frame's 640x448 units square pixels (the scope texture is round), whatever the HUD layout
    GSHwAnchorFill,
    GSHwAnchorScope,
    // [sa] Sprite = a screen-space sprite sized in the guest's pixels (the sun, clouds, coronas / lamp glows, lens-flare ghosts): its
    // position is right in the wide view, its size is not (the guest's quads are square in the 640x448 frame, so every one came out
    // aspect / (4:3) too wide): each triangle's x is squeezed about its sprite's middle by the HUD squeeze (and y by the Vert+ one) - the
    // sprite keeps its place and its 4:3 shape. The middle: the bounding box's, or A-C of a cb2d quad's (A,B,C) / (C,D,A) pair (they turn).
    // No layer, no menu frame.
    GSHwAnchorSprite,
    GSHwAnchorHorizontal = 0x0F, // [gta-recomp] the values above
    // [gta-recomp] or'ed in: the HUD part the player can move and resize (gsHwSetHudPart): the radar, the top-right
    // cluster (clock, weapon, health, money, wanted level). Neither: not movable.
    GSHwAnchorPartCluster = 0x10,
    GSHwAnchorPartRadar = 0x80,
    // [gta-recomp] or'ed in, Vert+ only (gsHwSetHudSqueezeVertical): squeezed towards the top or bottom edge instead of
    // the middle. Neither: the middle. Ignored with Stretch.
    GSHwAnchorTop = 0x20,
    GSHwAnchorBottom = 0x40,
    // [gta-recomp] or'ed in: the primitive is the game's menu. A frame with menu primitives and no 3D is shown at 4:3 at
    // once (the pause menu), not after the half-second the 3D history takes.
    GSHwAnchorMenu = 0x100,
    // [sa] HUD layout: or'ed in, a HUD part by number (2..7, gsHwSetHudPart) for the game's other movable blocks (the weapon,
    // the bars, the clock, the money, the wanted level). Takes precedence over the two flags above. 0: none.
    GSHwAnchorPartIndex = 0x0E00,
};
constexpr int GSHwAnchorPartShift = 9; // [sa] (anchor & GSHwAnchorPartIndex) >> GSHwAnchorPartShift = the part's number
constexpr int GSHwHudParts = 8;        // [sa] gsHwSetHudPart's parts: 0 radar, 1 cluster, 2..7 by GSHwAnchorPartIndex
using GSHwAnchorFn = uint16_t (*)(const float *xy, uint32_t count);
void gsHwSetHudClassifier(GSHwAnchorFn fn);

// [sa] The same with what the draw is (the classifier above only sees geometry): the producing VU1 program (0 = PATH2),
// the GS depth test (1 = ALWAYS), whether it samples a render target, and whether the frame has drawn any 3D yet (the HUD
// comes after it; a frame without is a menu or a fade). Asked for the game's 2D draws only (gsDrawSourceIm2D; PATH1
// ones without a render-target texture, any depth test: the radar's map tile tests depth against its mask). Takes precedence over gsHwSetHudClassifier. SA_HUD_CLASSIFY=0
// switches the PATH1 hook and the ZTST rule below off (the earlier behaviour).
struct GSHwDrawInfo
{
    uint32_t program;
    uint8_t ztst;
    uint8_t texIsRt;
    uint8_t had3d;
    uint8_t tme;
    uint8_t zFar;  // every vertex at the far plane (Z >= 0.99999)
    uint16_t texW, texH;
    uint16_t scx0, scx1, scy0, scy1; // [sa] the draw's scissor (PS2 pixels, before any squeeze): the radar's draws carry the radar's
};
using GSHwAnchorExFn = uint16_t (*)(const float *xy, uint32_t count, const GSHwDrawInfo &info);
void gsHwSetHudClassifierEx(GSHwAnchorExFn fn);
// [sa] counters for the diagnostics: primitives the classifier named an element, and ones it hid (since the last call)
void gsHwHudStats(uint64_t &classified, uint64_t &hidden);

// [gta-recomp] [android] The player's HUD layout (the on-screen layout editor): part 0 the radar, 1 the top-right
// cluster ([sa] 2..7: GSHwAnchorPartIndex). Scaled by `scale` about the part's corner (cx, cy: 640x448 units, before any widescreen squeeze) and moved by
// (dx, dy) in the picture's 640x448 units (after it). Any thread; scale 1 and no move: as the game draws it.
void gsHwSetHudPart(int part, float cx, float cy, float dx, float dy, float scale);

// [gta-recomp] Button prompt glyphs (a host-side glyph classifier): a 2D primitive the game drew as a button glyph is drawn
// from a host-made glyph atlas instead of the game's texture. The classifier gets the primitive's vertices (x, y pairs in
// pixels, XYOFFSET removed, as for the HUD classifier) and, for a glyph, fills `hit`: per vertex the atlas coordinates
// (0..1) and an x offset in pixels (a glyph wider than the game's box grows to the left), and whether it is the text's
// drop shadow (drawn as a dark silhouette). Called on the thread that processes GS packets; nullptr = off.
struct GSHwGlyphHit
{
    float u[8], v[8], dx[8];
    bool shadow;
};
using GSHwGlyphFn = bool (*)(const float *xy, uint32_t count, GSHwGlyphHit &hit);
void gsHwSetGlyphClassifier(GSHwGlyphFn fn);
// [gta-recomp] The glyph atlas (RGBA8, alpha in the PS2's 0..128 scale, w and h powers of two), taken by the next glyph
// draw. Call it on the thread that processes GS packets (through ps2_render_worker::runOnGsStage), so the frames
// recorded after it - whose classifier answers name its cells - draw from it.
void gsHwSetGlyphAtlas(uint32_t width, uint32_t height, std::shared_ptr<const std::vector<uint32_t>> pixels);
// [sa] A host-made texture for native draws (GSNativeDraw::hostTexture): RGBA8, alpha in the PS2's 0..128 scale. The key's
// top byte must be 0xF2 (no GS texture key has it); registering a key again replaces its pixels at the next use. Any thread.
void gsHwRegisterHostTexture(uint64_t key, uint32_t width, uint32_t height, std::shared_ptr<const std::vector<uint32_t>> pixels);
// [sa] The same with a mip chain made by the caller (levels 1.. one after the other, as gsHwBuildMipChain makes them; empty =
// none). Any thread.
void gsHwRegisterHostTextureMips(uint64_t key, uint32_t width, uint32_t height, std::shared_ptr<const std::vector<uint32_t>> pixels,
                                 std::shared_ptr<const std::vector<uint32_t>> mips);
// [sa] The renderer's mip chain of a w x h RGBA8 texture: levels 1.. down to 1x1 one after the other (box filter). Any thread.
void gsHwBuildMipChain(const std::vector<uint32_t> &base, uint32_t width, uint32_t height, std::vector<uint32_t> &out);

// [sa] Texture replacement by upload content (docs/MODS.md "Textures"): a texture the GS stage makes from an intact whole
// upload (content-keyed, see gsHwSetBlockContentKeys) is looked up by that upload's content hash; a match draws a host
// texture (gsHwRegisterHostTexture) instead. Two variants per replacement: `fullKey` (any size, with a mip chain; drawn
// through a hardware trilinear sampler, so the game's texture coordinates map onto it whatever its size) for draws with
// plain repeat / clamp wrapping, `fitKey` (the original texture's size; may equal fullKey) for region wraps. Key top bytes
// 0xF2F4 (full) / 0xF2F5 (fit). A paletted texture whose index data several entries share is told apart by the hash of the
// upload at its CLUT base (clutHash 0 = any). Not matched: render targets, partial uploads, textures written over since.
struct GSHwTexReplacement
{
    uint32_t id = 0;       // the caller's number (requests, hit counts)
    uint64_t fullKey = 0;  // 0xF2F4...
    uint64_t fitKey = 0;   // 0xF2F5... or fullKey
    uint64_t clutHash = 0; // 0 = any CLUT
    // [sa] fullKey 0: "no replacement" - another disc texture with the same index data and this CLUT keeps the game's texture
};
struct GSHwTexReplaceTable
{
    std::unordered_map<uint64_t, std::vector<GSHwTexReplacement>> byUpload; // upload content hash (both kinds, see below)
};
// Takes effect at the GS stage's next texture bind; nullptr / empty = none. Any thread.
void gsHwSetTextureReplacements(std::shared_ptr<const GSHwTexReplaceTable> table);
// Called (GS stage thread) once per replacement id and table the first time a draw matches it while its host texture is not
// registered yet: the caller decodes it (elsewhere) and registers it; the draw uses the game's texture meanwhile.
using GSHwTexReplaceRequestFn = void (*)(uint32_t id);
void gsHwSetTextureReplaceRequest(GSHwTexReplaceRequestFn fn);
// Off: every texture as the game sends it (the table stays). Any thread.
void gsHwSetTextureReplaceEnabled(bool on);
// Binds that drew a replacement since the last reset, per id (and their total). The probe (diagnostics: how many textures
// an index can know): the distinct content hashes of content-keyed textures made since it was switched on or last taken,
// in `others` how many textures were made that are not content-keyed (no replacement can match those), and the textured
// draws (binds) of either kind.
std::vector<std::pair<uint32_t, uint64_t>> gsHwTextureReplaceHits(bool reset, uint64_t &total);
void gsHwTextureProbe(bool on);
std::vector<uint64_t> gsHwTextureProbeTake(size_t *others = nullptr, uint64_t *keyedBinds = nullptr, uint64_t *otherBinds = nullptr);
// The two content hashes the renderer keys uploads by: `plain` (GS stage, a copied upload) and `interned` (the VIF1 chain's
// image store, PS2X_CHAIN_IMAGES). An index of the game's texture data stores both.
void gsHwUploadHashes(const uint8_t *data, uint32_t size, uint64_t &plain, uint64_t &interned);
// [sa] Bumped when a host model mesh (meshKey top byte 0xF3) was drawn without its vertices while the renderer did not
// have it (a dropped device, a cache reset): the caller sends its vertices again. Any thread.
uint64_t gsHwHostMeshResets();
// [sa] SA_WORLD_MESH_HINT: hinted world draws whose mesh the renderer did not have (a draw lost; the submitter forgets what it sent). Any thread.
uint64_t gsHwWorldHintMisses();
// [sa] Host textures and host model meshes no longer used (a mod model unloaded): the textures are forgotten now, and both
// are deleted from the renderer at the start of the next frame recorded. Any thread.
void gsHwReleaseHost(const std::vector<uint64_t> &textures, const std::vector<uint64_t> &meshes);
// [sa] Default byte caps of the renderer's texture / mesh caches (0 = none), used when SA_TEX_CAP_MB / SA_MESH_CAP_MB are not set.
// Call before the first frame (the caps are read once). Phones pass a share of what the system lets the app hold.
void gsHwSetDefaultMemoryCaps(uint64_t textureBytes, uint64_t meshBytes);
// [sa] A host texture whose CPU pixels the renderer drops once its GPU copy exists (SA_HOST_TEX_DROP=0 keeps them); the owner
// can make them again. When a texture without pixels has to be handed to the GPU again (anisotropic filtering toggled), the
// renderer calls the hook (GS stage thread; it must not block), skips the draw, and the owner re-registers the key later
// (any thread). Registering a key again replaces it.
void gsHwRegisterHostTextureReloadable(uint64_t key, uint32_t width, uint32_t height, std::shared_ptr<const std::vector<uint32_t>> pixels);
using GSHwHostReloadFn = void (*)(uint64_t key);
void gsHwSetHostTextureReload(GSHwHostReloadFn fn);
// [sa] Host texture memory: pixels held on the CPU side now, textures whose pixels were dropped after upload, reloads asked for.
struct GSHwHostTexStats
{
    uint64_t textures = 0, cpuBytes = 0, droppedTextures = 0, droppedBytesTotal = 0, reloadsAsked = 0;
};
GSHwHostTexStats gsHwHostTextureStats();
// [gta-recomp] Glyph draws recorded so far (the prompts check).
uint64_t gsHwGlyphDraws();

// [gta-recomp] Native HUD layer: the primitives the classifier names are kept out of the PS2 frame buffer and drawn over
// the displayed picture at the output size (gsHwSetOutputSize) - sharp at any window size, in its aspect. The displayed
// buffer's latest HUD is drawn; a new scene in that buffer starts the next one. Any thread.
void gsHwSetHudLayer(bool on);
// [gta-recomp] Widescreen: how much wider than 4:3 the game's 640-wide frame is shown (display aspect / (4/3)); the
// native post effects widen their buffers by it so blur and warp keep their 4:3 proportions on screen. Any thread.
void gsHwSetAspectWidening(float widening);
// [gta-recomp] "Reduce Post Processing Effects": the motion blur as before 2026-11-13 - the last picture blended at the
// game's strength once a frame (no frame history, no weaker blend above 30 fps / 1x). Any thread; takes effect at once.
void gsHwSetReducedPostFx(bool on);
// [sa] Motion blur (the blended full-screen frame copy, SA: FBP 210 added over the frame): 0 off (consumed, not drawn),
// 1 as the game (default), 2 strong (3x the game's blend). The colour grading / light smear composite is separate and
// untouched. Any thread; takes effect at once.
void gsHwSetMotionBlurMode(int mode);
// [sa] How many blended frame copies were consumed (mode 0) / drawn (modes 1, 2) since the start. Any thread.
void gsHwMotionBlurStats(uint64_t &consumed, uint64_t &drawn);
uint64_t gsHwHeatHazeDraws(); // [sa] heat haze draws (FBP 210 squares) told apart from the speed blur and drawn as the game does
// [gta-recomp] [lcs] The native trails pass's buffer (nativeTrails): false (the default) its PS2 size, 512 x 448 (times the
// widening) at any internal resolution - the downsampled copy it blends and adds back is a 512-wide picture; true as
// many pixels as the frame target, its reads of the frame at full resolution, so the copy blended back is as sharp as
// the picture. LCS blends that copy back at FIX 32 and adds it tinted at FIX 128 (docs/game-internals.md 6p): at 2x the
// 512-wide copy made a third of the picture soft. Any thread; takes effect at the next frame.
void gsHwSetPostFullResolution(bool on);
// [gta-recomp] Frame pacing between the game and the window. Off (the PS2's timing): the game may run 3 frames ahead and
// each host frame renders every queued frame, showing the last - game time keeps its pace when the GPU falls behind.
// On (frame-rate independent timing, where game time follows the clock anyway): one frame queued, one rendered and
// shown per host frame - a GPU-bound machine shows every frame it renders (the HD 520: 76 shown fps instead of 30 at the
// same GPU load; docs/PERFORMANCE.md 17) with the least latency. Any thread.
void gsHwSetShowEveryFrame(bool on);
// [gta-recomp] The input snapshot time (PSPadBackend::lastInputNs) of the frame the last host frame showed: for the
// input-to-screen delay (rhi::Device::setFrameInputTime). Main thread.
int64_t gsHwShownInputNs();
// [gta-recomp] How long a frame takes from its input snapshot to ready for the window (game, render worker, GS stage):
// the 95th percentile of recent frames, 0 before any (the frame lead, docs/PERFORMANCE.md 19). Any thread.
int64_t gsHwFrameBuildNs();
// [gta-recomp] Native frame (GSHwOptions::nativeFrame): the size the picture's own targets are drawn at - the window's
// letterboxed area for 3D frames' aspect. 0 = the integer scale. Any thread.
void gsHwSetFrameSize(uint32_t width, uint32_t height);
// [gta-recomp] The size the picture is shown at (the window's letterboxed area); 0 = the render targets' size.
void gsHwSetOutputSize(uint32_t width, uint32_t height);
// [sa] Render resolution (docs/UPSCALING.md): the native frame (internal scale 0, "Match window") drawn at `percent` of the
// window's letterboxed size (25..100; 100 = as before). Below 100 the display texture keeps that size (no HUD layer) and the
// presenter enlarges it, through its upscaler when one is on. The caller scales the size it passes to gsHwSetFrameSize. Any thread.
void gsHwSetRenderPercent(int percent);
int gsHwRenderPercent();
// [sa] The presenter has an upscaler on (docs/UPSCALING.md): a frame sized by the frame size (native frame, or an integer scale
// widened for widescreen) is handed over at its own size instead of blitted bilinearly to the output size here. Any thread.
void gsHwSetDisplayAtFrameSize(bool on);
// [sa] P3 (docs/UPSCALING.md "The HUD after the upscaler"): with the motion vectors on, also hand over the picture as it was
// just before the game's 2D (HUD, text, radar) in each 3D frame (GsHwMotionFrame::hudless), for the upscaler to enlarge without
// the HUD and frame generation's HUD-less input. Off (the default): nothing is copied. Any thread. Stats: snapshots taken,
// pictures handed over with one.
void gsHwSetHudless(bool on);
void gsHwHudlessStats(uint64_t &shots, uint64_t &shown);
// [sa] Inputs of a temporal upscaler / frame generator (docs/UPSCALING.md "Motion vectors"). GsHwMotionVectors: after each
// frame's 3D the renderer draws its native draws again into a motion target (where each pixel was in the previous frame:
// the frame interpolation's pairing, interp_pair.h, gives each draw its previous matrix; draws without one and the rest of
// the picture take the camera's own motion from the depth) and copies the depth. GsHwMotionJitter: the frame's 3D draws are
// offset by a sub-pixel jitter that changes every frame (Halton 2, 3 over `jitterPhases` frames; the HUD, 2D and the
// screen effects are not). 0 (the default): none of it runs and the picture is drawn exactly as before. Any thread.
enum : int
{
    GsHwMotionVectors = 1,
    GsHwMotionJitter = 2,
};
void gsHwSetMotion(int flags, int jitterPhases = 8);
int gsHwMotion();
struct GsHwMotionFrame
{
    rhi::Texture *color = nullptr;  // the display texture (as executeAndGetDisplay hands it over)
    rhi::Texture *motion = nullptr; // RG16F, region as color: previous minus current position per pixel, in its pixels (y down)
    rhi::Texture *depth = nullptr;  // D32F, region as color: the frame's depth (larger = nearer)
    uint32_t width = 0, height = 0; // the used region of all three, from (0, 0)
    float jitterX = 0.0f, jitterY = 0.0f; // the sub-pixel offset the 3D was drawn at, in its pixels (+x right, +y down)
    bool reset = false;             // a camera cut or teleport (the pairing found a new picture), a new size: drop the history
    uint64_t serial = 0;            // changes with every new picture (a frame or an interpolated replay)
    // [sa] the camera, from the frame's first native draw's GS window matrix (motionCamera): near / far = the camera depths where
    // the depth buffer is 1 / 0 (S.w units, the game's world units), fields of view in degrees over the shown PS2 frame
    bool haveCamera = false;
    float nearPlane = 0.0f, farPlane = 0.0f, fovX = 0.0f, fovY = 0.0f;    // [sa] P3: the same region before the game's 2D was drawn (gsHwSetHudless), or null
    rhi::Texture *hudless = nullptr;
};
// Main thread, after executeAndGetDisplay: the shown picture's motion inputs; false when it has none (off, a 2D frame, MSAA).
bool gsHwMotionFrame(GsHwMotionFrame &out);
// `upscale mv`: 0 off, 1 the motion vectors shown instead of the picture (hue = direction, `px` pixels = full colour), 2 the
// same over the picture. Any thread.
void gsHwSetMotionView(int mode, float px);
// One line of key=value counters: native draws recorded, by where their motion came from (pair / camera / none), cuts,
// the jitter, the motion passes; `why=` when the motion vectors cannot be made (MSAA). Main thread.
std::string gsHwMotionReport();
// The motion target's statistics, read back (slow: diagnostics): share of pixels moving more than 0.05 px, mean and largest
// length, share of pixels a native draw wrote (the rest has the camera's motion). False before a motion frame. Main thread.
bool gsHwMotionStats(double &movingPct, double &meanPx, double &maxPx, double &objectPct);
void gsHwAskMotionStats(); // the next motion frame is read back for gsHwMotionStats (that frame's camera motion is lost: reset)
// [gta-recomp] Render targets named by what they are (docs/FULLY_NATIVE.md step 3d): the game says which buffer (FBP,
// FBW) is which. windowScale: drawn at the native frame's scale (gsHwSetFrameSize) like the picture's own targets
// instead of 1x - for a buffer only sampled, never shown or copied 1:1, whose detail grows with it (VCS's reflection
// map); kept at 1x while the GS bloom (PS2X_HW_POSTFX without b) shares its memory. The names show in PS2X_HW_RT_LOG.
// Main thread, before rendering; up to 16.
void gsHwSetTargetRole(uint32_t fbp, uint32_t fbw, const char *name, bool windowScale);
// [gta-recomp] A target whose minifying copies from another render target are read filtered: a tent over each target
// pixel's whole footprint in the source, at the source's resolution, instead of the GS's four bilinear taps (VCS's
// reflection map: "Car reflections: Smooth", docs/game-internals.md 6g). mode 0 off (the GS's read), 1 always, 2 when
// the source is drawn above 1x (its vertical scale: widescreen's 1x is wider, not finer). Any thread, any time; up to 4.
void gsHwSetTargetFilter(uint32_t fbp, uint32_t fbw, int mode);
// [gta-recomp] Texture identity by raster (docs/FULLY_NATIVE.md step 3d): the RAM address of the raster the next upload on
// this thread sends, and its byte count - taken by the next upload of exactly that many bytes; a texture made from that
// upload is named by the address (gsHwTextureForRaster). The thread that processes the VIF1 chain.
void gsHwSetUploadSource(uint32_t address, uint32_t bytes);
// [gta-recomp] this thread's upload source, cleared: handed to the GS stage with the next command (gs_frontend.cpp)
void gsHwTakeUploadSource(uint32_t &address, uint32_t &bytes);
// [gta-recomp] The renderer's texture key of the raster at `address` (the latest made from it), 0 if none. Render thread.
uint64_t gsHwTextureForRaster(uint32_t address);
// [gta-recomp][lcs] Texture identity by the blocks it reads: a texture whose every VRAM block was written by the whole upload at its
// base, and by nothing since, is keyed by that upload's content - in any upload format (a T8 texture sent as CT32) and
// whatever else was written into the same pages since (LCS puts its CLUT and the mip levels in the texture's pages, so
// the page generations change on every upload and each draw decoded its texture again). Off by default (VCS keeps the
// page-level keys); PS2X_HW_BLOCK_KEYS=0 / 1 overrides. Any thread, before rendering.
void gsHwSetBlockContentKeys(bool on);
// [gta-recomp] Draw sources (milestone 3's "unconverted draws"): the draws still made from GS primitives, by kind -
// where their packets came from (runtime/gs/gs_draw_source.h), target, texture, blend, depth, coverage - per frame
// since the last call, one kind per line, most draws first; `reset` starts a new window. The first call switches the
// per-kind table on (PS2X_HW_DRAW_SOURCES=1 does from boot and logs it every 5 s). The totals are always in the perf
// line (gs_draws ...). Main thread.
std::string gsHwDrawSourceReport(bool reset);
