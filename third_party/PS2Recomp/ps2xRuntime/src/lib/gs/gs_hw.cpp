// [gta-recomp] Hardware GS renderer (D3D11 through the RHI). See runtime/gs/gs_hw.h.
#include "runtime/ps2_pad.h" // [gta-recomp] the frame's input time
#include "runtime/ps2_present.h" // [gta-recomp] ps2NoteFramesTaken
#include "runtime/ps2_perf.h" // [gta-recomp]
#include "runtime/gs/gs_hw.h"
#include "runtime/gs/gs_dualworld.h" // [gta-recomp] dual world seams
#include "runtime/gs/gs_bridge.h"    // [gta-recomp] Stories bridge
#include "runtime/gs/ps2_gs_memory.h" // [gta-recomp] RectBlocks (lazy uploads)
#include "runtime/gs/gs_cpu_backend.h"
#include "runtime/gs/gs_draw_source.h" // [gta-recomp] DrawSources

#include "runtime/ps2_control.h" // [gta-recomp] keys: physical or injected

#include "render/gs_shaders.h" // [gta-recomp] D3D11 (RHI) execution
#include "rhi/rhi.h"
#include "runtime/ps2_hle_survey.h"
#include "runtime/ps2_chain_observer.h" // [sa] gsHwUploadHashes
#include "interp_pair.h"                // [sa] frame interpolation: the pairing
#include "util/env.h"                    // [sa] sa_env (SA_MV_ZBIAS)
#include "util/numeric.h"                // [sa] motion vectors: halton (jitter), halfToFloat (read-back statistics)

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <thread>
#include <mutex>
#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <cmath>  // [gta-recomp] libstdc++ (Linux) does not bring it in
#include "runtime/ps2_host_std.h"
#if defined(__APPLE__)
#include <mach/mach.h>      // [sa] PS2X_MEM_STATS: task_info
#include <malloc/malloc.h>  // [sa] PS2X_MEM_STATS: malloc_zone_statistics
#endif

namespace
{
    std::atomic<float> g_hudSqueeze{1.0f}; // [gta-recomp] gsHwSetHudSqueeze
    std::atomic<float> g_hudSqueezeY{1.0f}; // [gta-recomp] gsHwSetHudSqueezeVertical (Vert+)
    std::atomic<GSHwAnchorFn> g_hudClassifier{nullptr}; // [gta-recomp] gsHwSetHudClassifier
    std::atomic<bool> g_hudLayer{false};                // [gta-recomp] gsHwSetHudLayer
    std::atomic<GSHwAnchorExFn> g_hudClassifierEx{nullptr}; // [sa] gsHwSetHudClassifierEx
    std::atomic<uint64_t> g_hudClassified{0}, g_hudHidden{0}; // [sa] gsHwHudStats
    // [sa] SA_HUD_CLASSIFY=0: the HUD classifier is not asked about PATH1 draws and the ZTST rule is off (as before B2)
    const bool g_hudIm2dHook = [] {
        const char *e = std::getenv("SA_HUD_CLASSIFY");
        return !(e && e[0] == '0');
    }();
    bool hudClassifierSet()
    {
        return g_hudClassifier.load(std::memory_order_relaxed) || g_hudClassifierEx.load(std::memory_order_relaxed);
    }
    // [gta-recomp] dual world (runtime/gs/gs_dualworld.h)
    std::atomic<gsdw::BackdropSource> g_dwSource{nullptr};
    std::atomic<gsdw::FrameSink> g_dwSink{nullptr};
    std::atomic<uint32_t> g_dwSinkW{960}, g_dwSinkH{672};
    std::atomic<uint64_t> g_dwComposed{0}, g_dwSunk{0};
    std::atomic<uint32_t> g_dwComposeUs{0}, g_dwSinkUs{0};
    std::atomic<uint32_t> g_dwRectW{0}, g_dwRectH{0}; // [gta-recomp] the last composite's / sink's frame rect
    // [gta-recomp] Stories bridge (runtime/gs/gs_bridge.h)
    std::atomic<gsbridge::Source> g_bridgeSource{nullptr};
    std::atomic<uint64_t> g_bridgeFrames{0};
    std::atomic<uint32_t> g_bridgeTris{0};
    std::atomic<float> g_dwFade{0.0f}; // the crossing's fade to black over the displayed picture
    std::atomic<bool> g_dwFogAlpha{false}; // [tone] gsdw::setFogToAlpha: the background picture's far fog as alpha
    std::atomic<gsdw::GpuSink> g_dwGpuSink{nullptr};     // [stories] the GPU hand-over (one process)
    std::atomic<gsdw::GpuSource> g_dwGpuSource{nullptr};
    std::atomic<uint64_t> g_dwGpuComposed{0};
    std::mutex g_dwViewMutex;          // the depth-correct composite's view (setView)
    gsdw::View g_dwView;
    // [gta-recomp][dwlag] frame tags (gsdw::setFrameTag): the views kept per game frame, so the composite uses the view of
    // the frame it composes (the render thread runs a frame or two behind the game thread)
    std::atomic<uint64_t> g_dwFrameTag{0};
    struct DwTaggedView
    {
        uint64_t tag = 0;
        gsdw::View view;
    };
    DwTaggedView g_dwViews[16]; // under g_dwViewMutex
    std::mutex g_dwLagMutex;    // the lag statistics (gsdw::Stats lag*, err*)
    gsdw::Stats g_dwLag;
    // [farsea] composites that drew the held picture, GPU pictures offered but the lock missed, none offered
    std::atomic<uint64_t> g_dwHeld{0}, g_dwLockFail{0}, g_dwNoGpu{0};
    // STORIES_DW_FRAMELOG=<file>: one line per composite - tag, the picture's seq, its camera's front tag (the frame it
    // shows), whether it has one, GPU or CPU, how it came (0 new GPU, 1 CPU, 2 held, 3 none drawn)
    void dwFrameLog(uint64_t tag, uint64_t seq, uint64_t picTag, bool camOn, bool gpu, int how)
    {
        static std::FILE *f = [] {
            const char *p = std::getenv("STORIES_DW_FRAMELOG");
            if (!p || !*p)
                return static_cast<std::FILE *>(nullptr);
            // (each process its own file: the background game gets here too, and would truncate the front's)
            return std::fopen((std::string(p) + "." + std::to_string(static_cast<unsigned long long>(
                                  std::chrono::duration_cast<std::chrono::milliseconds>(ps2x::hostNow().time_since_epoch()).count())))
                                  .c_str(), "w");
        }();
        if (!f)
            return;
        std::fprintf(f, "%llu %llu %llu %d %d %d\n", static_cast<unsigned long long>(tag), static_cast<unsigned long long>(seq),
                     static_cast<unsigned long long>(picTag), camOn ? 1 : 0, gpu ? 1 : 0, how);
        std::fflush(f);
    }
    std::atomic<GSHwGlyphFn> g_glyphClassifier{nullptr}; // [gta-recomp] gsHwSetGlyphClassifier
    // [gta-recomp] gsHwSetGlyphAtlas: the atlas the GS stage was handed last (that thread only) and its number
    struct GlyphAtlas
    {
        uint32_t w = 0, h = 0;
        std::shared_ptr<const std::vector<uint32_t>> pixels;
        uint64_t generation = 0;
    };
    GlyphAtlas g_glyphAtlas;
    std::atomic<uint64_t> g_glyphDraws{0};
    constexpr uint64_t kGlyphAtlasKey = 0xF1F1F1F100000000ull; // its texture key: no GS texture key has these high bits
    // [sa] gsHwRegisterHostTexture: key -> pixels and their generation (any thread, under the mutex)
    struct HostTexture
    {
        uint32_t w = 0, h = 0;
        std::shared_ptr<const std::vector<uint32_t>> pixels;
        std::shared_ptr<const std::vector<uint32_t>> mips; // [sa] gsHwRegisterHostTextureMips (null: none)
        uint64_t generation = 0;
        bool reloadable = false;  // [sa] the owner can make the pixels again: they are dropped once the GPU has the texture
        bool reloadAsked = false; // [sa] the reload hook was called for this generation
    };
    std::atomic<GSHwHostReloadFn> g_hostReload{nullptr}; // [sa] gsHwSetHostTextureReload
    std::atomic<uint64_t> g_hostDropped{0}, g_hostDroppedBytes{0}, g_hostReloadsAsked{0}, g_defTexCap{0}, g_defMeshCap{0}; // [sa]
    std::mutex g_hostTexMutex;
    std::unordered_map<uint64_t, HostTexture> g_hostTextures;
    uint64_t g_hostTexGeneration = 0;
    std::atomic<uint64_t> g_hostTexChanges{0}; // [sa] bumped with every host texture registered / released (replacements recheck)
    // [sa] gsHwSetTextureReplacements: the table (under g_texReplMutex), its number, the request hook, the switch, counters
    std::mutex g_texReplMutex;
    std::shared_ptr<const GSHwTexReplaceTable> g_texRepl;
    std::atomic<uint64_t> g_texReplGen{1};
    std::atomic<GSHwTexReplaceRequestFn> g_texReplRequest{nullptr};
    std::atomic<bool> g_texReplOn{[] {
        const char *e = std::getenv("SA_TEXMOD_GS"); // SA_TEXMOD_GS=0: the GS stage never replaces (the old behaviour)
        return !(e && e[0] == '0');
    }()};
    std::unordered_map<uint32_t, uint64_t> g_texReplHits; // under g_texReplMutex: binds per id since the last reset
    uint64_t g_texReplHitTotal = 0;
    std::atomic<bool> g_texProbe{false};
    std::unordered_set<uint64_t> g_texProbeSeen; // under g_texReplMutex
    std::unordered_set<uint64_t> g_texProbeOther; // under g_texReplMutex: keys of textures that are not content-keyed
    uint64_t g_texProbeBinds[2] = {0, 0};         // under g_texReplMutex: textured draws, content-keyed / not
    std::atomic<uint64_t> g_hostMeshResets{0};
    std::atomic<uint64_t> g_worldHintMisses{0}; // [sa] SA_WORLD_MESH_HINT: a hint draw whose mesh the renderer did not have (must stay 0)
    std::atomic<uint64_t> g_nativeSkippedTex{0}; // [sa] native draws not recorded: their host texture was not registered
    std::vector<uint64_t> g_hostTexRelease, g_hostMeshRelease; // [sa] gsHwReleaseHost (under g_hostTexMutex)
    constexpr uint64_t kHostMeshTag = 0xF3ull << 56;
    std::atomic<uint32_t> g_outputW{0}, g_outputH{0};   // [gta-recomp] gsHwSetOutputSize
    std::atomic<float> g_aspectWidening{1.0f};          // [gta-recomp] gsHwSetAspectWidening
    std::atomic<int> g_motionBlurMode{1};                // [sa] gsHwSetMotionBlurMode: 0 off, 1 as the game, 2 strong
    std::atomic<uint64_t> g_mbConsumed{0}, g_mbDrawn{0}; // [sa] blended frame copies skipped / drawn (gsHwMotionBlurStats)
    std::atomic<uint64_t> g_blurHazeDraws{0};             // [sa] heat haze draws told apart from the speed blur (gsHwHeatHazeDraws)
    std::atomic<bool> g_reducedPostFx{false};           // [gta-recomp] gsHwSetReducedPostFx
    std::atomic<bool> g_postFullRes{false};             // [gta-recomp] gsHwSetPostFullResolution
    std::atomic<uint32_t> g_frameW{0}, g_frameH{0};     // [gta-recomp] gsHwSetFrameSize
    std::atomic<int> g_renderPct{100};                  // [sa] gsHwSetRenderPercent (docs/UPSCALING.md)
    std::atomic<bool> g_displayAtFrame{false};          // [sa] gsHwSetDisplayAtFrameSize
    std::atomic<bool> g_hudless{false};                 // [sa] P3 gsHwSetHudless
    std::atomic<uint64_t> g_hudlessShots{0}, g_hudlessShown{0}; // [sa] P3 snapshots taken / pictures handed over with one
    std::atomic<int> g_motionFlags{0};                  // [sa] gsHwSetMotion (docs/UPSCALING.md): GsHwMotion* bits
    std::atomic<int> g_jitterPhases{8};                 // [sa] ... the jitter's sequence length
    std::atomic<int> g_motionView{0};                   // [sa] gsHwSetMotionView
    std::atomic<float> g_motionViewPx{16.0f};
    std::atomic<int> g_motionStatsAsk{0};               // [sa] gsHwMotionStats: 1 asked (the next motion frame reads back), 2 done
    GsHwMotionFrame g_motionFrame;                      // [sa] the shown picture's (main thread)
    bool g_motionFrameValid = false;
    struct MotionCounters                               // [sa] gsHwMotionReport (main thread)
    {
        uint64_t frames = 0, draws = 0, paired = 0, camera = 0, none = 0, cuts = 0, passes = 0, published = 0, skippedFbp = 0;
        float jitterX = 0.0f, jitterY = 0.0f;
        uint32_t fbp = ~0u, width = 0, height = 0, phases = 0;
        std::string why;
        double movingPct = -1.0, meanPx = 0.0, maxPx = 0.0, objectPct = 0.0;
        bool haveCamera = false;                       // [sa] motionCamera: the last motion frame's camera
        float camNear = 0.0f, camFar = 0.0f, camFovX = 0.0f, camFovY = 0.0f;
    } g_motionCounters;
    struct TargetRole                                   // [gta-recomp] gsHwSetTargetRole
    {
        uint32_t fbp = 0, fbw = 0;
        const char *name = "";
        bool windowScale = false;
    };
    TargetRole g_targetRoles[16];
    std::atomic<uint32_t> g_targetRoleCount{0};
    const TargetRole *targetRole(uint32_t fbp, uint32_t fbw)
    {
        const uint32_t n = g_targetRoleCount.load(std::memory_order_acquire);
        for (uint32_t i = 0; i < n; ++i)
            if (g_targetRoles[i].fbp == fbp && (g_targetRoles[i].fbw == fbw || fbw == 0u))
                return &g_targetRoles[i];
        return nullptr;
    }
    struct TargetFilter                                 // [gta-recomp] gsHwSetTargetFilter
    {
        uint32_t fbp = 0, fbw = 0;
        std::atomic<int> mode{0};
    };
    TargetFilter g_targetFilters[4];
    std::atomic<uint32_t> g_targetFilterCount{0};
    std::mutex g_targetFilterMutex; // registration only (readers take the count)
    // the filter mode for draws into (fbp, fbw): 0 none, 1 always, 2 when the source is above 1x
    int targetFilter(uint32_t fbp, uint32_t fbw)
    {
        const uint32_t n = g_targetFilterCount.load(std::memory_order_acquire);
        for (uint32_t i = 0; i < n; ++i)
            if (g_targetFilters[i].fbp == fbp && g_targetFilters[i].fbw == fbw)
                return g_targetFilters[i].mode.load(std::memory_order_relaxed);
        return 0;
    }
    // [gta-recomp] any role at fbp (whatever its width) wants the window's scale
    bool windowScaleAt(uint32_t fbp)
    {
        const uint32_t n = g_targetRoleCount.load(std::memory_order_acquire);
        for (uint32_t i = 0; i < n; ++i)
            if (g_targetRoles[i].fbp == fbp && g_targetRoles[i].windowScale)
                return true;
        return false;
    }
}

namespace
{
    thread_local uint32_t t_uploadSourceAddress = 0, t_uploadSourceBytes = 0; // [gta-recomp] gsHwSetUploadSource
    std::unordered_map<uint32_t, uint64_t> g_rasterTextures;                // [gta-recomp] raster address -> texture key
}

void gsHwSetUploadSource(uint32_t address, uint32_t bytes)
{
    t_uploadSourceAddress = address;
    t_uploadSourceBytes = bytes;
}

void gsHwTakeUploadSource(uint32_t &address, uint32_t &bytes)
{
    address = t_uploadSourceAddress;
    bytes = t_uploadSourceBytes;
    t_uploadSourceAddress = t_uploadSourceBytes = 0u;
}

namespace
{
    std::atomic<bool> g_blockContentKeys{false}; // [gta-recomp][lcs] gsHwSetBlockContentKeys
    bool blockContentKeys()
    {
        static const int forced = [] {
            const char *e = std::getenv("PS2X_HW_BLOCK_KEYS");
            return e ? (*e == '0' ? 0 : 1) : -1;
        }();
        return forced >= 0 ? forced == 1 : g_blockContentKeys.load(std::memory_order_relaxed);
    }
}

void gsHwSetBlockContentKeys(bool on) { g_blockContentKeys.store(on, std::memory_order_relaxed); }

uint64_t gsHwTextureForRaster(uint32_t address)
{
    const auto it = g_rasterTextures.find(address);
    return it != g_rasterTextures.end() ? it->second : 0u;
}

void gsHwSetTargetRole(uint32_t fbp, uint32_t fbw, const char *name, bool windowScale)
{
    const uint32_t n = g_targetRoleCount.load(std::memory_order_relaxed);
    if (n >= 16u)
        return;
    g_targetRoles[n] = {fbp, fbw, name ? name : "", windowScale};
    g_targetRoleCount.store(n + 1u, std::memory_order_release);
}

void gsHwSetTargetFilter(uint32_t fbp, uint32_t fbw, int mode)
{
    std::lock_guard<std::mutex> lock(g_targetFilterMutex);
    const uint32_t n = g_targetFilterCount.load(std::memory_order_relaxed);
    for (uint32_t i = 0; i < n; ++i)
        if (g_targetFilters[i].fbp == fbp && g_targetFilters[i].fbw == fbw)
        {
            g_targetFilters[i].mode.store(mode, std::memory_order_relaxed);
            return;
        }
    if (n >= 4u)
        return;
    g_targetFilters[n].fbp = fbp;
    g_targetFilters[n].fbw = fbw;
    g_targetFilters[n].mode.store(mode, std::memory_order_relaxed);
    g_targetFilterCount.store(n + 1u, std::memory_order_release);
}

// [sa] docs/UPSCALING.md
void gsHwSetRenderPercent(int percent) { g_renderPct.store(std::clamp(percent, 25, 100), std::memory_order_relaxed); }
int gsHwRenderPercent() { return g_renderPct.load(std::memory_order_relaxed); }
void gsHwSetDisplayAtFrameSize(bool on) { g_displayAtFrame.store(on, std::memory_order_relaxed); }
void gsHwSetHudless(bool on) { g_hudless.store(on, std::memory_order_relaxed); } // [sa] P3
void gsHwHudlessStats(uint64_t &shots, uint64_t &shown)
{
    shots = g_hudlessShots.load(std::memory_order_relaxed);
    shown = g_hudlessShown.load(std::memory_order_relaxed);
}
void gsHwSetMotion(int flags, int jitterPhases)
{
    g_jitterPhases.store(std::clamp(jitterPhases, 1, 64), std::memory_order_relaxed);
    g_motionFlags.store(flags & (GsHwMotionVectors | GsHwMotionJitter), std::memory_order_relaxed);
}
int gsHwMotion() { return g_motionFlags.load(std::memory_order_relaxed); }
bool gsHwMotionFrame(GsHwMotionFrame &out)
{
    if (!g_motionFrameValid || !(g_motionFlags.load(std::memory_order_relaxed) & GsHwMotionVectors))
        return false;
    out = g_motionFrame;
    return true;
}
void gsHwSetMotionView(int mode, float px)
{
    g_motionViewPx.store(px > 0.0f ? px : 16.0f, std::memory_order_relaxed);
    g_motionView.store(mode, std::memory_order_relaxed);
}
std::string gsHwMotionReport()
{
    const MotionCounters &m = g_motionCounters;
    const double d = m.draws ? 100.0 / double(m.draws) : 0.0;
    char b[512];
    std::snprintf(b, sizeof(b),
                  "motion=%d jitter=%d phases=%u jitter_px=%.3f,%.3f mv_frames=%llu mv_draws=%llu paired_pct=%.1f camera_pct=%.1f "
                  "none_pct=%.1f cuts=%llu mv_passes=%llu mv_size=%ux%u mv_fbp=%d mv_published=%llu other_fbp_draws=%llu",
                  (g_motionFlags.load() & GsHwMotionVectors) ? 1 : 0, (g_motionFlags.load() & GsHwMotionJitter) ? 1 : 0, m.phases,
                  double(m.jitterX), double(m.jitterY), (unsigned long long)m.frames, (unsigned long long)m.draws, m.paired * d,
                  m.camera * d, m.none * d, (unsigned long long)m.cuts, (unsigned long long)m.passes, m.width, m.height,
                  m.fbp == ~0u ? -1 : int(m.fbp), (unsigned long long)m.published, (unsigned long long)m.skippedFbp);
    std::string s = b;
    if (m.haveCamera) // [sa] motionCamera
    {
        std::snprintf(b, sizeof(b), " cam_near=%.3f cam_far=%.1f cam_fov_x=%.2f cam_fov_y=%.2f", double(m.camNear), double(m.camFar),
                      double(m.camFovX), double(m.camFovY));
        s += b;
    }
    if (m.movingPct >= 0.0)
    {
        std::snprintf(b, sizeof(b), " mv_moving_pct=%.1f mv_mean_px=%.2f mv_max_px=%.1f mv_object_pct=%.1f", m.movingPct, m.meanPx,
                      m.maxPx, m.objectPct);
        s += b;
    }
    if (!m.why.empty()) // one word: the `upscale` reply ends with its own free-text why=
    {
        std::string w = m.why;
        std::replace(w.begin(), w.end(), ' ', '_');
        s += " mv_why=" + w;
    }
    return s;
}
void gsHwAskMotionStats() { g_motionStatsAsk.store(1, std::memory_order_relaxed); }
bool gsHwMotionStats(double &movingPct, double &meanPx, double &maxPx, double &objectPct)
{
    const MotionCounters &m = g_motionCounters;
    if (m.movingPct < 0.0)
        return false;
    movingPct = m.movingPct, meanPx = m.meanPx, maxPx = m.maxPx, objectPct = m.objectPct;
    return true;
}

void gsHwSetFrameSize(uint32_t width, uint32_t height)
{
    g_frameW.store(width, std::memory_order_relaxed);
    g_frameH.store(height, std::memory_order_relaxed);
}

// [sa] the factor that makes the 4:3 frame's 640x448 units square on a picture `widening` times wider than 4:3 (1 for 4:3 and narrower)
// [sa] and vertically in a picture narrower than 4:3 (the HUD layouts' Vert+ factor, whatever the layout)
static float scopeSqueezeY() { return std::min(1.0f, g_aspectWidening.load(std::memory_order_relaxed)); }
static float scopeSqueezeFactor() { return (480.0f / 448.0f) / std::max(1.0f, g_aspectWidening.load(std::memory_order_relaxed)); }
void gsHwSetAspectWidening(float widening) { g_aspectWidening.store(widening, std::memory_order_relaxed); }
void gsHwMotionBlurStats(uint64_t &consumed, uint64_t &drawn) { consumed = g_mbConsumed.load(); drawn = g_mbDrawn.load(); } // [sa]
uint64_t gsHwHeatHazeDraws() { return g_blurHazeDraws.load(); } // [sa]
void gsHwSetMotionBlurMode(int mode) { g_motionBlurMode.store(std::clamp(mode, 0, 2), std::memory_order_relaxed); } // [sa]
void gsHwSetReducedPostFx(bool on) { g_reducedPostFx.store(on, std::memory_order_relaxed); }
void gsHwSetPostFullResolution(bool on) { g_postFullRes.store(on, std::memory_order_relaxed); }

// [gta-recomp] gsHwShownInputNs (gs_hw.h)
static int64_t steadyNs()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(ps2x::hostNow().time_since_epoch()).count();
}
// [gta-recomp] gsHwFrameBuildNs: input snapshot -> frame ready for the window (game, render worker, GS stage), the 95th
// percentile of the last 64 frames - the frame lead's estimate (docs/PERFORMANCE.md 19). GS stage thread writes.
static std::atomic<int64_t> g_frameBuildNs{0};
static void noteFrameBuild(int64_t inputNs, int64_t readyNs)
{
    static int64_t recent[64] = {};
    static uint32_t count = 0;
    if (inputNs <= 0 || readyNs <= inputNs || readyNs - inputNs > 200000000ll)
        return;
    recent[count++ % 64u] = readyNs - inputNs;
    const uint32_t n = std::min<uint32_t>(count, 64u);
    int64_t sorted[64];
    std::copy(recent, recent + n, sorted);
    std::nth_element(sorted, sorted + n * 95 / 100, sorted + n);
    g_frameBuildNs.store(sorted[n * 95 / 100], std::memory_order_relaxed);
}
int64_t gsHwFrameBuildNs() { return g_frameBuildNs.load(std::memory_order_relaxed); }

// PS2X_RHI_STATS=1: where a shown frame's input delay goes before the GPU, every 5 s (the RHI reports the total)
static void noteDelayStages(int64_t inputNs, int64_t queuedNs, int64_t takenNs)
{
    static const bool on = std::getenv("PS2X_RHI_STATS") != nullptr;
    static double toQueue = 0.0, inQueue = 0.0;
    static uint64_t n = 0;
    static int64_t last = takenNs;
    if (!on || inputNs <= 0 || queuedNs < inputNs || takenNs < queuedNs)
        return;
    toQueue += (queuedNs - inputNs) / 1e6;
    inQueue += (takenNs - queuedNs) / 1e6;
    ++n;
    if (takenNs - last >= 5000000000ll)
    {
        std::fprintf(stderr, "[gs-hw] input delay by stage: input -> queued %.1f ms (game, render worker, GS stage), queued -> taken %.1f ms\n",
                     toQueue / n, inQueue / n);
        toQueue = inQueue = 0.0;
        n = 0;
        last = takenNs;
    }
}
static std::atomic<int64_t> g_shownInputNs{0};
int64_t gsHwShownInputNs() { return g_shownInputNs.load(std::memory_order_relaxed); }

// [gta-recomp] gsHwSetShowEveryFrame (gs_hw.h). PS2X_HW_QUEUE=<n> / PS2X_HW_BATCH_MAX=<n> (0: all) override either mode.
static std::atomic<bool> g_showEveryFrame{false};
void gsHwSetShowEveryFrame(bool on) { g_showEveryFrame.store(on, std::memory_order_relaxed); }

// [sa] frame interpolation (gs_hw.h)
static std::atomic<bool> g_interp{false};
// [sa] SA_INTERP_FAST=0: the pairing's sorts and searches as they were, made on the main thread (the result is the same either way).
// SA_INTERP_FAST_TOGGLE=<file>: the same while the file exists (A/B in one run; looked at every 50 ms)
static bool interpFastOn()
{
    static const bool on = [] { const char *e = std::getenv("SA_INTERP_FAST"); return !(e && e[0] == '0'); }();
    static const char *toggle = std::getenv("SA_INTERP_FAST_TOGGLE");
    if (!on)
        return false;
    if (!toggle || !toggle[0])
        return true;
    static std::atomic<int64_t> next{0};
    static std::atomic<bool> off{false};
    const int64_t now = steadyNs();
    if (now >= next.load(std::memory_order_relaxed))
    {
        next.store(now + 50000000ll, std::memory_order_relaxed);
        FILE *f = std::fopen(toggle, "rb");
        off.store(f != nullptr, std::memory_order_relaxed);
        if (f)
            std::fclose(f);
    }
    return !off.load(std::memory_order_relaxed);
}
static bool interpProduceOn() // experiment: SA_INTERP_PRODUCE_OFF=<file>: while it exists the descriptions are made on the main thread
{
    static const char *toggle = std::getenv("SA_INTERP_PRODUCE_OFF");
    if (!interpFastOn())
        return false;
    if (!toggle || !toggle[0])
        return true;
    static std::atomic<int64_t> next{0};
    static std::atomic<bool> off{false};
    const int64_t now = steadyNs();
    if (now >= next.load(std::memory_order_relaxed))
    {
        next.store(now + 50000000ll, std::memory_order_relaxed);
        FILE *f = std::fopen(toggle, "rb");
        off.store(f != nullptr, std::memory_order_relaxed);
        if (f)
            std::fclose(f);
    }
    return !off.load(std::memory_order_relaxed);
}
static std::atomic<int64_t> g_shownStampNs{0}, g_startToShowNs{0};
namespace
{
    std::mutex g_interpStatsMutex;
    struct InterpStats
    {
        uint64_t frames = 0, interpFrames = 0, replays = 0, cuts = 0, draws = 0, strict = 0, loose = 0, rejected = 0;
        double alphaSum = 0.0, prepareUs = 0.0, prepareMaxUs = 0.0, describeUs = 0.0, pairUs = 0.0, produceUs = 0.0; // [sa] prepare = describe + pair + the rest; produce: on the GS stage thread
        uint64_t produced = 0, verified = 0, verifyDiff = 0; // SA_INTERP_VERIFY=1: frames paired both ways, and those that came out different
        // [sa] pairing by class (0 = a mesh kept on the GPU: mod models, ...; 1 = vertices sent with the draw): valid draws,
        // paired by the camera's motion, paired by position only, not paired; position-only pairings by how far their matrix is
        // from D * previous (< 2e-2, < 1e-1, more); frames with / without a camera delta D
        uint64_t clsValid[2] = {}, clsVerified[2] = {}, clsNearest[2] = {}, clsNone[2] = {}, nearestErr[2][3] = {}, dFrames = 0, noDFrames = 0, guarded = 0;
        uint64_t camFilled = 0, camFilledBehind = 0; // [sa] GROUNDGAP: unpaired world batches placed by the camera's motion (of them: centre behind the camera)
        // [sa] the last 64 game frames' native draw counts (min / max / now) and the most one frame had: a game that alternates between two worlds shows here
        uint32_t natRing[64] = {}, natN = 0, natPeak = 0;
    } g_interpStats;
}
void gsHwSetFrameInterpolation(bool on)
{
    if (g_interp.exchange(on, std::memory_order_relaxed) != on)
        std::fprintf(stderr, "[gs-hw] frame interpolation %s\n", on ? "on" : "off");
}
bool gsHwFrameInterpolation() { return g_interp.load(std::memory_order_relaxed); }
bool gsHwFrameInterpolationActive() // [sa] CAMSTRAFE: as the executor decides it (interpOn)
{
    return g_interp.load(std::memory_order_relaxed) && g_showEveryFrame.load(std::memory_order_relaxed);
}
int64_t gsHwShownStampNs() { return g_shownStampNs.load(std::memory_order_relaxed); }
int64_t gsHwStartToShowNs() { return g_startToShowNs.load(std::memory_order_relaxed); }
static std::atomic<uint64_t> g_shownSerial{0};
uint64_t gsHwShownSerial() { return g_shownSerial.load(std::memory_order_relaxed); }
static std::atomic<bool> g_lastBatchBlank{false}; // [sa] CAMSTRAFE
bool gsHwLastBatchBlank() { return g_lastBatchBlank.load(std::memory_order_relaxed); }
std::string gsHwInterpReport(bool reset)
{
    std::lock_guard<std::mutex> lock(g_interpStatsMutex);
    InterpStats &t = g_interpStats;
    uint32_t natNow = 0, natMin = 0xffffffffu, natMax = 0;
    for (uint32_t i = 0; i < std::min<uint32_t>(t.natN, 64u); ++i)
        natMin = std::min(natMin, t.natRing[i]), natMax = std::max(natMax, t.natRing[i]);
    if (t.natN)
        natNow = t.natRing[(t.natN - 1) % 64u];
    else
        natMin = 0;
    char b[1400];
    std::snprintf(b, sizeof(b),
                  "interp=%d frames=%llu interp_frames=%llu replays=%llu cuts=%llu native=%llu matched_strict=%llu matched_loose=%llu "
                  "rejected=%llu alpha_avg=%.3f prepare_us=%.0f prepare_max_us=%.0f (describe_us=%.0f pair_us=%.0f; produce_us=%.0f on the GS stage for %llu frames) D_frames=%llu noD_frames=%llu "
                  "native_now=%u native_min64=%u native_max64=%u native_peak=%u skipped_no_tex=%llu mesh_resets=%llu guarded=%llu cls0=%llu/%llu/%llu/%llu cls1=%llu/%llu/%llu/%llu (valid/by_D/by_position/none) pos_err0=%llu/%llu/%llu pos_err1=%llu/%llu/%llu verified_frames=%llu verify_diff=%llu cam_filled=%llu cam_filled_behind=%llu",
                  g_interp.load() ? 1 : 0, (unsigned long long)t.frames, (unsigned long long)t.interpFrames, (unsigned long long)t.replays,
                  (unsigned long long)t.cuts, (unsigned long long)t.draws, (unsigned long long)t.strict, (unsigned long long)t.loose,
                  (unsigned long long)t.rejected, (t.interpFrames + t.replays) ? t.alphaSum / double(t.interpFrames + t.replays) : 1.0,
                  t.frames ? t.prepareUs / double(t.frames) : 0.0, t.prepareMaxUs, t.frames ? t.describeUs / double(t.frames) : 0.0,
                  t.frames ? t.pairUs / double(t.frames) : 0.0, t.produced ? t.produceUs / double(t.produced) : 0.0, (unsigned long long)t.produced,
                  (unsigned long long)t.dFrames, (unsigned long long)t.noDFrames, natNow, natMin, natMax, t.natPeak,
                  (unsigned long long)g_nativeSkippedTex.load(), (unsigned long long)g_hostMeshResets.load(), (unsigned long long)t.guarded,
                  (unsigned long long)t.clsValid[0], (unsigned long long)t.clsVerified[0], (unsigned long long)t.clsNearest[0], (unsigned long long)t.clsNone[0],
                  (unsigned long long)t.clsValid[1], (unsigned long long)t.clsVerified[1], (unsigned long long)t.clsNearest[1], (unsigned long long)t.clsNone[1],
                  (unsigned long long)t.nearestErr[0][0], (unsigned long long)t.nearestErr[0][1], (unsigned long long)t.nearestErr[0][2],
                  (unsigned long long)t.nearestErr[1][0], (unsigned long long)t.nearestErr[1][1], (unsigned long long)t.nearestErr[1][2],
                  (unsigned long long)t.verified, (unsigned long long)t.verifyDiff, (unsigned long long)t.camFilled,
                  (unsigned long long)t.camFilledBehind);
    if (reset)
        t = InterpStats{};
    return b;
}
namespace
{
    size_t envCount(const char *name, size_t fallback)
    {
        const char *e = std::getenv(name);
        return e && *e ? std::strtoul(e, nullptr, 0) : fallback;
    }
    size_t frameQueueDepth()
    {
        static const size_t forced = envCount("PS2X_HW_QUEUE", 0u);
        return forced ? forced : (g_showEveryFrame.load(std::memory_order_relaxed) ? 1u : 3u);
    }
    size_t frameBatchMax() // 0: no limit
    {
        static const size_t forced = envCount("PS2X_HW_BATCH_MAX", ~size_t(0));
        return forced != ~size_t(0) ? forced : (g_showEveryFrame.load(std::memory_order_relaxed) ? 1u : 0u);
    }
}

void gsHwSetHudSqueeze(float factor) { g_hudSqueeze.store(factor, std::memory_order_relaxed); }
void gsHwSetHudSqueezeVertical(float factor) { g_hudSqueezeY.store(factor, std::memory_order_relaxed); }
void gsHwSetHudClassifier(GSHwAnchorFn fn) { g_hudClassifier.store(fn, std::memory_order_relaxed); }
void gsHwSetHudClassifierEx(GSHwAnchorExFn fn) { g_hudClassifierEx.store(fn, std::memory_order_relaxed); }
void gsHwHudStats(uint64_t &classified, uint64_t &hidden)
{
    classified = g_hudClassified.exchange(0, std::memory_order_relaxed);
    hidden = g_hudHidden.exchange(0, std::memory_order_relaxed);
}

namespace
{
    // [gta-recomp] [android] gsHwSetHudPart: per part, cx cy dx dy scale (read per HUD draw on the GS thread)
    // [sa] HUD layout: GSHwHudParts parts (was 2: the radar and the cluster), all as the game draws them at start
    struct HudPartInit
    {
        HudPartInit()
        {
            for (auto &p : parts)
                for (int i = 0; i < 5; ++i)
                    p[i].store(i == 4 ? 1.0f : 0.0f, std::memory_order_relaxed);
        }
        std::atomic<float> parts[GSHwHudParts][5];
    } g_hudPartStore;
    auto &g_hudPart = g_hudPartStore.parts;
}

void gsHwSetHudPart(int part, float cx, float cy, float dx, float dy, float scale)
{
    if (part < 0 || part >= GSHwHudParts)
        return;
    const float v[5] = {cx, cy, dx, dy, scale > 0.05f ? scale : 1.0f};
    for (int i = 0; i < 5; ++i)
        g_hudPart[part][i].store(v[i], std::memory_order_relaxed);
}
void gsHwSetHudLayer(bool on) { g_hudLayer.store(on, std::memory_order_relaxed); }
namespace gsdw // [gta-recomp] dual world
{
    void setBackdropSource(BackdropSource source) { g_dwSource.store(source, std::memory_order_relaxed); }
    void setFrameSink(FrameSink sink, uint32_t w, uint32_t h)
    {
        g_dwSinkW.store(w ? w : 960u, std::memory_order_relaxed);
        g_dwSinkH.store(h ? h : 672u, std::memory_order_relaxed);
        g_dwSink.store(sink, std::memory_order_relaxed);
    }
    void setView(const View &view)
    {
        std::lock_guard<std::mutex> lock(g_dwViewMutex);
        g_dwView = view;
        const uint64_t tag = g_dwFrameTag.load(std::memory_order_relaxed);
        g_dwViews[tag % 16u] = {tag, view}; // [dwlag]
    }
    void setFrameTag(uint64_t tag) { g_dwFrameTag.store(tag, std::memory_order_relaxed); } // [dwlag]
    void statsReset() // [dwlag]
    {
        std::lock_guard<std::mutex> lock(g_dwLagMutex);
        g_dwLag = {};
        g_dwHeld = 0, g_dwLockFail = 0, g_dwNoGpu = 0;
    }
    void setFade(float amount) { g_dwFade.store(std::clamp(amount, 0.0f, 1.0f), std::memory_order_relaxed); }
    void setFogToAlpha(bool on) { g_dwFogAlpha.store(on, std::memory_order_relaxed); } // [tone]
    void setGpuSink(GpuSink sink) { g_dwGpuSink.store(sink, std::memory_order_relaxed); }
    void setGpuSource(GpuSource source) { g_dwGpuSource.store(source, std::memory_order_relaxed); }
    Stats stats()
    {
        Stats s;
        s.composed = g_dwComposed.load(std::memory_order_relaxed);
        s.sunk = g_dwSunk.load(std::memory_order_relaxed);
        s.composeUs = g_dwComposeUs.load(std::memory_order_relaxed);
        s.sinkUs = g_dwSinkUs.load(std::memory_order_relaxed);
        s.rectW = g_dwRectW.load(std::memory_order_relaxed);
        s.rectH = g_dwRectH.load(std::memory_order_relaxed);
        {
            std::lock_guard<std::mutex> lock(g_dwLagMutex); // [dwlag]
            std::memcpy(s.lagHist, g_dwLag.lagHist, sizeof(s.lagHist));
            s.lagN = g_dwLag.lagN, s.errPxSum = g_dwLag.errPxSum, s.errPxMax = g_dwLag.errPxMax, s.errYSum = g_dwLag.errYSum;
            s.viewMisses = g_dwLag.viewMisses;
            s.held = g_dwHeld.load(std::memory_order_relaxed), s.lockFail = g_dwLockFail.load(std::memory_order_relaxed),
            s.noGpu = g_dwNoGpu.load(std::memory_order_relaxed);
        }
        return s;
    }
}
namespace gsbridge // [gta-recomp] Stories bridge
{
    void setSource(Source source) { g_bridgeSource.store(source, std::memory_order_relaxed); }
    Stats stats()
    {
        Stats s;
        s.frames = g_bridgeFrames.load(std::memory_order_relaxed);
        s.triangles = g_bridgeTris.load(std::memory_order_relaxed);
        return s;
    }
}
void gsHwSetGlyphClassifier(GSHwGlyphFn fn) { g_glyphClassifier.store(fn, std::memory_order_relaxed); }
void gsHwSetGlyphAtlas(uint32_t width, uint32_t height, std::shared_ptr<const std::vector<uint32_t>> pixels)
{
    g_glyphAtlas.w = width;
    g_glyphAtlas.h = height;
    g_glyphAtlas.pixels = std::move(pixels);
    ++g_glyphAtlas.generation;
}
uint64_t gsHwGlyphDraws() { return g_glyphDraws.load(std::memory_order_relaxed); }
void gsHwRegisterHostTexture(uint64_t key, uint32_t width, uint32_t height, std::shared_ptr<const std::vector<uint32_t>> pixels) // [sa]
{
    std::lock_guard<std::mutex> lock(g_hostTexMutex);
    HostTexture &t = g_hostTextures[key];
    t.w = width;
    t.h = height;
    t.pixels = std::move(pixels);
    t.mips.reset();
    t.reloadable = t.reloadAsked = false;
    t.generation = ++g_hostTexGeneration;
    g_hostTexChanges.fetch_add(1, std::memory_order_release); // [sa]
}
void gsHwRegisterHostTextureMips(uint64_t key, uint32_t width, uint32_t height, std::shared_ptr<const std::vector<uint32_t>> pixels,
                                 std::shared_ptr<const std::vector<uint32_t>> mips) // [sa]
{
    std::lock_guard<std::mutex> lock(g_hostTexMutex);
    HostTexture &t = g_hostTextures[key];
    t.w = width;
    t.h = height;
    t.pixels = std::move(pixels);
    t.mips = std::move(mips);
    t.reloadable = t.reloadAsked = false;
    t.generation = ++g_hostTexGeneration;
    g_hostTexChanges.fetch_add(1, std::memory_order_release);
}
void gsHwRegisterHostTextureReloadable(uint64_t key, uint32_t width, uint32_t height, std::shared_ptr<const std::vector<uint32_t>> pixels) // [sa]
{
    static const bool drop = []() {
        const char *e = std::getenv("SA_HOST_TEX_DROP");
        return !(e && e[0] == '0');
    }();
    std::lock_guard<std::mutex> lock(g_hostTexMutex);
    HostTexture &t = g_hostTextures[key];
    t.w = width;
    t.h = height;
    t.pixels = std::move(pixels);
    t.mips.reset();
    t.reloadable = drop;
    t.reloadAsked = false;
    t.generation = ++g_hostTexGeneration;
    g_hostTexChanges.fetch_add(1, std::memory_order_release);
}
void gsHwSetHostTextureReload(GSHwHostReloadFn fn) { g_hostReload.store(fn); } // [sa]
void gsHwSetDefaultMemoryCaps(uint64_t textureBytes, uint64_t meshBytes) // [sa]
{
    g_defTexCap.store(textureBytes);
    g_defMeshCap.store(meshBytes);
}
GSHwHostTexStats gsHwHostTextureStats() // [sa]
{
    GSHwHostTexStats st;
    {
        std::lock_guard<std::mutex> lock(g_hostTexMutex);
        st.textures = g_hostTextures.size();
        for (const auto &kv : g_hostTextures)
        {
            if (kv.second.pixels)
                st.cpuBytes += kv.second.pixels->size() * 4u;
            if (kv.second.mips)
                st.cpuBytes += kv.second.mips->size() * 4u;
        }
    }
    st.droppedTextures = g_hostDropped.load();
    st.droppedBytesTotal = g_hostDroppedBytes.load();
    st.reloadsAsked = g_hostReloadsAsked.load();
    return st;
}
void gsHwSetTextureReplacements(std::shared_ptr<const GSHwTexReplaceTable> table) // [sa]
{
    std::lock_guard<std::mutex> lock(g_texReplMutex);
    g_texRepl = std::move(table);
    g_texReplGen.fetch_add(1, std::memory_order_release);
}
void gsHwSetTextureReplaceRequest(GSHwTexReplaceRequestFn fn) { g_texReplRequest.store(fn); } // [sa]
void gsHwSetTextureReplaceEnabled(bool on) // [sa]
{
    g_texReplOn.store(on);
    g_texReplGen.fetch_add(1, std::memory_order_release);
}
std::vector<std::pair<uint32_t, uint64_t>> gsHwTextureReplaceHits(bool reset, uint64_t &total) // [sa]
{
    std::lock_guard<std::mutex> lock(g_texReplMutex);
    std::vector<std::pair<uint32_t, uint64_t>> out(g_texReplHits.begin(), g_texReplHits.end());
    total = g_texReplHitTotal;
    if (reset)
    {
        g_texReplHits.clear();
        g_texReplHitTotal = 0;
    }
    return out;
}
void gsHwTextureProbe(bool on) // [sa]
{
    g_texProbe.store(on);
    g_texReplGen.fetch_add(1, std::memory_order_release); // binds made before are looked at again
}
std::vector<uint64_t> gsHwTextureProbeTake(size_t *others, uint64_t *keyedBinds, uint64_t *otherBinds) // [sa]
{
    std::lock_guard<std::mutex> lock(g_texReplMutex);
    if (keyedBinds)
        *keyedBinds = g_texProbeBinds[0];
    if (otherBinds)
        *otherBinds = g_texProbeBinds[1];
    g_texProbeBinds[0] = g_texProbeBinds[1] = 0;
    std::vector<uint64_t> out(g_texProbeSeen.begin(), g_texProbeSeen.end());
    g_texProbeSeen.clear();
    if (others)
        *others = g_texProbeOther.size();
    g_texProbeOther.clear();
    return out;
}
uint64_t gsHwHostMeshResets() { return g_hostMeshResets.load(std::memory_order_relaxed); } // [sa]
uint64_t gsHwWorldHintMisses() { return g_worldHintMisses.load(std::memory_order_relaxed); } // [sa]
void gsHwReleaseHost(const std::vector<uint64_t> &textures, const std::vector<uint64_t> &meshes) // [sa]
{
    std::lock_guard<std::mutex> lock(g_hostTexMutex);
    for (uint64_t k : textures)
    {
        g_hostTextures.erase(k);
        g_hostTexRelease.push_back(k);
    }
    g_hostTexChanges.fetch_add(1, std::memory_order_release); // [sa]
    g_hostMeshRelease.insert(g_hostMeshRelease.end(), meshes.begin(), meshes.end());
}
void gsHwSetOutputSize(uint32_t width, uint32_t height)
{
    g_outputW.store(width, std::memory_order_relaxed);
    g_outputH.store(height, std::memory_order_relaxed);
}

// [gta-recomp] gsHwSetInternalScale / gsHwSetMsaa / gsHwSetAnisotropy (gs_hw.h): the newest values (-1: never set) and a
// generation the main thread and the GS stage each compare with the one they took last
namespace
{
    std::atomic<int> g_liveScale{-1}, g_liveMsaa{-1}, g_liveAniso{-1};
    std::atomic<uint32_t> g_liveGen{0};
}
void gsHwSetInternalScale(int scale)
{
    g_liveScale.store(scale <= 0 ? 0 : std::min(scale, 8), std::memory_order_relaxed);
    g_liveGen.fetch_add(1u, std::memory_order_release);
}
void gsHwSetMsaa(int samples)
{
    g_liveMsaa.store(samples >= 8 ? 8 : samples >= 4 ? 4 : samples >= 2 ? 2 : 1, std::memory_order_relaxed);
    g_liveGen.fetch_add(1u, std::memory_order_release);
}
void gsHwSetAnisotropy(int anisotropy)
{
    g_liveAniso.store(anisotropy > 1 ? std::min(anisotropy, 16) : 0, std::memory_order_relaxed);
    g_liveGen.fetch_add(1u, std::memory_order_release);
}

GSHwOptions GSHwOptions::fromEnvironment()
{
    GSHwOptions o;
    if (const char *s = std::getenv("PS2X_HW_SCALE"))
    {
        // [gta-recomp] 0: the native frame (the picture's targets at the window's resolution, the rest at 1x)
        const int v = std::atoi(s);
        o.nativeFrame = v == 0 && s[0] == '0';
        o.scale = o.nativeFrame ? 1u : std::clamp<uint32_t>(static_cast<uint32_t>(v), 1u, 8u);
    }
    if (const char *s = std::getenv("PS2X_HW_MSAA")) // [gta-recomp] 2, 4, 8
    {
        const int v = std::atoi(s);
        o.msaa = v >= 8 ? 8u : v >= 4 ? 4u : v >= 2 ? 2u : 1u;
    }
    if (const char *s = std::getenv("PS2X_HW_ANISO")) // [gta-recomp] 2..16
        o.anisotropy = static_cast<uint32_t>(std::clamp(std::atoi(s), 0, 16));
    return o;
}

namespace
{
    // ------------------------------------------------------------------------------------------------------
    // Recorded data (game thread -> main thread)
    // ------------------------------------------------------------------------------------------------------
    struct HwVertex
    {
        float x, y, z;    // PS2 pixels in the target; depth 0..1
        float s, t, q;    // STQ, or U/V in texels with q = 1 (FST)
        uint8_t r, g, b, a;
        float fog;        // 0..1 (1 = no fog)
    };

    // Everything that selects GPU state for a draw. Compared bytewise to merge consecutive primitives.
    struct HwState
    {
        uint32_t fbp, fbw, fpsm, fbmsk;
        uint32_t zbp, zpsm;
        uint16_t scx0, scy0, scx1, scy1;
        uint8_t zte, ztst, zmsk, ate, atst, aref, afail, abe;
        uint8_t ba, bb, bc, bd, fix, tme, tfx, tcc;
        uint8_t dthe; // [sa] GS DTHE (dither enable), draw dump only
        uint8_t tpsm, tcpsm, tta0, tta1, taem; // [sa] the texture's pixel format / CLUT format / TEXA (draw dump)
        uint8_t fst, linear, wms, wmt, fge, fogR, fogG, fogB;
        uint8_t iip, mode, texIsRt, rtFull; // rtFull [gta-recomp]: 1 a render target read 1:1 (rtFullScale); 2 a
                                            // minifying copy into a filtered target (gsHwSetTargetFilter, markFiltered)
        uint8_t filterX4, filterY4;         // [gta-recomp] rtFull 2: one target pixel's footprint in source texels, x4
        uint16_t filterU, filterV;          // [gta-recomp] rtFull 2: the source's extent the copy reads (texels)
        uint8_t zFar;                       // [sa] every vertex at the largest Z (2D at the far plane: the radar's map tile)
        uint8_t filterSpare;                // (no padding: HwState is compared bytewise)
        uint16_t tw, th, minu, maxu, minv, maxv;
        uint32_t rtFbp;
        uint16_t rtOx, rtOy;
        uint64_t texKey;
        uint64_t dimx; // [sa] GS DIMX, only for a dithered draw into a 16-bit frame (else 0: HwState is compared bytewise)
    };
    static_assert(std::is_trivially_copyable_v<HwState>);

    enum class CmdType : uint8_t
    {
        Draw,
        TexCreate,
        TexDelete,
        RtUpload,
        RtDrop,
        Clear,
        DepthFill,
        MeshCreate, // [gta-recomp] packet-level HLE (GSNativeDraw)
        MeshDelete,
        NativeDraw,
        HudDraw, // [gta-recomp] a DrawCmd for the native HUD layer (gsHwSetHudLayer)
    };

    struct Cmd
    {
        CmdType type;
        uint32_t index; // into the frame's typed array
    };

    struct DrawCmd
    {
        HwState s;
        uint32_t first, count;
        uint32_t source = 0u; // [gta-recomp] gsCurrentDrawSource() when recorded (DrawSources)
        // [gta-recomp] a HudDraw's widescreen squeeze, applied in the layer after its pixel snapping (appendHudDraw):
        // x' = pivot + (x - pivot) * squeeze in GS pixel-centre coordinates, the scissor alike (1 = none)
        float hudPivot = 0.0f, hudSqueeze = 1.0f;
        // [gta-recomp] Vert+: the same vertically, y' = pivotY + (y - pivotY) * squeezeY (1 = none; 4:3 and wider)
        float hudPivotY = 0.0f, hudSqueezeY = 1.0f;
        // [gta-recomp] [android] the player's HUD layout (gsHwSetHudPart), after the squeeze: scaled by userScale about
        // the part's corner (userCX / userCY, before the squeeze), then moved by userDX / userDY (scale 1, no move: none).
        // On the HUD layer's own draws: x' = x * userScale + userDX (the corner folded in, appendHudDraw).
        float userCX = 0.0f, userCY = 0.0f, userDX = 0.0f, userDY = 0.0f, userScale = 1.0f;
        bool user() const { return userScale != 1.0f || userDX != 0.0f || userDY != 0.0f; }
        bool sameUser(const DrawCmd &o) const
        {
            return userCX == o.userCX && userCY == o.userCY && userDX == o.userDX && userDY == o.userDY && userScale == o.userScale;
        }
    };

    // [gta-recomp] A texture made on a helper thread (a free-threaded device: D3D11, Vulkan; HwBackend::makeTextureEarly): its
    // pixels go there, the texture comes back; the main thread takes it when it executes the TexCreate.
    struct EarlyTexture
    {
        uint32_t w = 0, h = 0;
        bool mipChain = false; // anisotropic filtering: buildMipChain there
        std::vector<uint32_t> pixels, mips;
        std::shared_ptr<const std::vector<uint32_t>> source; // [sa] a host texture's registered pixels, read in place (pixels empty)
        size_t bytes = 0;
        std::unique_ptr<rhi::Texture> made;
        std::atomic<bool> done{false};
    };

    struct TexCreate
    {
        uint64_t key;
        uint32_t w, h;
        std::vector<uint32_t> pixels;
        std::vector<uint32_t> mips; // [gta-recomp] anisotropic filtering: levels 1.. after each other (buildMipChain)
        std::shared_ptr<EarlyTexture> early; // [gta-recomp] being made on a helper thread (pixels moved there)
    };

    // [gta-recomp] The levels of a texture: level 0 (pixels) then its mips, as createTextureLevels takes them.
    uint32_t mipLevels(const std::vector<uint32_t> &pixels, const std::vector<uint32_t> &mips, uint32_t w, uint32_t h,
                       const void *(&levels)[16])
    {
        uint32_t count = 0;
        levels[count++] = pixels.data();
        size_t at = 0;
        for (uint32_t lw = w, lh = h; (lw > 1u || lh > 1u) && count < 16u;)
        {
            lw = std::max(1u, lw >> 1), lh = std::max(1u, lh >> 1);
            levels[count++] = mips.data() + at;
            at += size_t(lw) * lh;
        }
        return count;
    }

    // [gta-recomp] The mip chain of a w x h RGBA8 texture, levels 1.. down to 1x1 one after the other: each texel the
    // rounded mean of the 2x2 texels above it (edge texels repeated where a level is 1 wide or high) - what
    // GenerateMips / linear blits made on the GPU before, built on the GS stage instead (PERFORMANCE.md 21: a burst of new
    // textures was a burst of render-target textures and mip passes on the main thread).
    // [gta-recomp] PS2X_HW_CPU_MIPS=0: anisotropic filtering's mip chains by GenerateMips (render-target textures) instead of
    // on the CPU (buildMipChain)
    bool cpuMipsOn()
    {
        static const bool on = [] {
            const char *e = std::getenv("PS2X_HW_CPU_MIPS");
            return !(e && *e == '0');
        }();
        return on;
    }

    void buildMipChain(const std::vector<uint32_t> &base, uint32_t w, uint32_t h, std::vector<uint32_t> &out)
    {
        out.clear();
        size_t total = 0;
        for (uint32_t lw = w, lh = h; lw > 1u || lh > 1u;)
        {
            lw = std::max(1u, lw >> 1), lh = std::max(1u, lh >> 1);
            total += size_t(lw) * lh;
        }
        out.resize(total);
        const uint32_t *src = base.data();
        uint32_t *dst = out.data();
        for (uint32_t sw = w, sh = h; sw > 1u || sh > 1u;)
        {
            const uint32_t dw = std::max(1u, sw >> 1), dh = std::max(1u, sh >> 1);
            for (uint32_t y = 0; y < dh; ++y)
            {
                const uint32_t *r0 = src + size_t(std::min(2u * y, sh - 1u)) * sw;
                const uint32_t *r1 = src + size_t(std::min(2u * y + 1u, sh - 1u)) * sw;
                for (uint32_t x = 0; x < dw; ++x)
                {
                    const uint32_t x0 = std::min(2u * x, sw - 1u), x1 = std::min(2u * x + 1u, sw - 1u);
                    const uint32_t a = r0[x0], b = r0[x1], c = r1[x0], d = r1[x1];
                    // two channels at a time in 16-bit lanes: (a + b + c + d + 2) >> 2 per channel
                    const uint32_t lo = ((a & 0x00FF00FFu) + (b & 0x00FF00FFu) + (c & 0x00FF00FFu) + (d & 0x00FF00FFu) + 0x00020002u) >> 2;
                    const uint32_t hi = (((a >> 8) & 0x00FF00FFu) + ((b >> 8) & 0x00FF00FFu) + ((c >> 8) & 0x00FF00FFu) +
                                         ((d >> 8) & 0x00FF00FFu) + 0x00020002u) >> 2;
                    dst[size_t(y) * dw + x] = (lo & 0x00FF00FFu) | ((hi & 0x00FF00FFu) << 8);
                }
            }
            src = dst;
            dst += size_t(dw) * dh;
            sw = dw, sh = dh;
        }
    }

    struct RtUpload
    {
        uint32_t fbp, fbw, x, y, w, h;
        std::vector<uint32_t> pixels;
    };

    struct ClearCmd
    {
        HwState s; // target + scissor
        uint32_t rgba;
    };

    // [gta-recomp] A flat colour draw into the memory of a depth buffer, as a depth clear of the rows it covers.
    struct DepthFillCmd
    {
        uint32_t zbp, width, y0, y1; // depth-buffer pixels
        float value;                 // 0..1, same scale as HwVertex::z
    };

    // [sa] SA_WORLD_GPU_MESH: the persistent mesh of a raw d806 batch (GSNativeDraw::rawWorld). One 48-byte vertex per triangle
    // corner: position, uv, the day and night prelit colour bytes and the triangle's plane vector P (xyz, w: the minors of
    // [p;1] of its three corners). The strip triangle ending at vertex i is (i-2, i-1, i) for even i and (i-1, i-2, i) for odd
    // i (the winding the GPU gives a strip); a triangle with ADC (position w != 0) is not drawn.
    struct WorldMeshVertex
    {
        float pos[3];
        float uv[2];
        uint32_t day, night, pad;
        float plane[4];
    };
    static_assert(sizeof(WorldMeshVertex) == 48, "WorldMeshVertex must be 48 bytes");

    static uint32_t buildWorldMesh(const int32_t *raw, uint32_t count, std::vector<uint8_t> *out)
    {
        auto det3 = [](const double *r0, const double *r1, const double *r2) {
            return r0[0] * (r1[1] * r2[2] - r1[2] * r2[1]) - r0[1] * (r1[0] * r2[2] - r1[2] * r2[0]) + r0[2] * (r1[0] * r2[1] - r1[1] * r2[0]);
        };
        uint32_t tris = 0;
        for (uint32_t i = 2; i < count; ++i)
            tris += raw[i * 12 + 3] == 0;
        if (!out)
            return tris;
        out->resize(size_t(tris) * 3u * sizeof(WorldMeshVertex));
        WorldMeshVertex *w = reinterpret_cast<WorldMeshVertex *>(out->data());
        for (uint32_t i = 2; i < count; ++i)
        {
            if (raw[i * 12 + 3] != 0)
                continue;
            const uint32_t idx[3] = {(i & 1u) ? i - 1 : i - 2, (i & 1u) ? i - 2 : i - 1, i};
            double R[4][3];
            for (int k = 0; k < 3; ++k)
            {
                const int32_t *q = raw + idx[k] * 12;
                R[0][k] = q[0] * 0.0078125, R[1][k] = q[1] * 0.0078125, R[2][k] = q[2] * 0.0078125, R[3][k] = 1.0;
            }
            const float plane[4] = {float(det3(R[1], R[2], R[3])), float(det3(R[0], R[2], R[3])), float(det3(R[0], R[1], R[3])),
                                    float(det3(R[0], R[1], R[2]))};
            for (int k = 0; k < 3; ++k)
            {
                const int32_t *q = raw + idx[k] * 12;
                WorldMeshVertex &v = *w++;
                v.pos[0] = float(q[0]) * 0.0078125f, v.pos[1] = float(q[1]) * 0.0078125f, v.pos[2] = float(q[2]) * 0.0078125f;
                v.uv[0] = float(q[4]) * 0.000244140625f, v.uv[1] = float(q[5]) * 0.000244140625f;
                v.day = v.night = 0;
                for (int lane = 0; lane < 4; ++lane)
                {
                    const uint32_t word = uint32_t(q[8 + lane]);
                    v.day |= ((word >> 8) & 0xFFu) << (8 * lane);
                    v.night |= (word & 0xFFu) << (8 * lane);
                }
                v.pad = 0;
                std::memcpy(v.plane, plane, sizeof(plane));
            }
        }
        return tris;
    }

    // [gta-recomp] static vertex data of a native draw, kept on the GPU by content
    struct MeshCreate
    {
        uint64_t key = 0;
        uint32_t stride = 0, count = 0;
        std::vector<uint8_t> bytes;
    };

    struct NativeDrawCmd
    {
        HwState s;
        uint64_t meshKey = 0;
        uint32_t kind = 0, drawCount = 0;
        bool transient = false;
        bool worldMesh = false;       // [sa] a raw d806 batch drawn from a persistent mesh (GSNativeDraw::rawWorld)
        uint32_t transientOffset = 0; // bytes into the frame's nativeBytes
        float constants[128] = {};    // the kind's 124 + (XYOFFSET x, y in pixels, Z scale, 0)
        uint64_t dwTag = 0;           // [gta-recomp][dwlag] the game frame's tag when recorded (gsdw::setFrameTag)
    };

    struct Frame
    {
        uint64_t dwTag = 0; // [farsea] the game frame's tag when it was closed: frames with no native draw carry it too
        std::vector<Cmd> cmds;
        std::vector<HwVertex> vertices;
        std::vector<DrawCmd> draws;
        std::vector<TexCreate> textures;
        std::vector<uint64_t> texDeletes;
        std::vector<RtUpload> rtUploads;
        std::vector<uint32_t> rtDrops;
        std::vector<ClearCmd> clears;
        std::vector<DepthFillCmd> depthFills;
        std::vector<MeshCreate> meshes;
        std::vector<uint64_t> meshDeletes;
        std::vector<NativeDrawCmd> nativeDraws;
        std::vector<uint8_t> nativeBytes; // transient native vertices
        uint64_t nativeVertices = 0;
        bool had3d = false; // [gta-recomp] any depth-tested or native draw (widescreen presentation)
        int64_t inputNs = 0; // [gta-recomp] the input snapshot the game read for this frame (gsHwShownInputNs)
        int64_t queuedNs = 0, takenNs = 0; // [gta-recomp] put in / taken from the queue (PS2X_RHI_STATS: input delay by stage)
        int64_t builtNs = 0; // [gta-recomp] the game finished recording it (before any queue wait): the motion blur's clock
        int64_t stampNs = 0, startNs = 0; // [sa] the game time and host start of its game frame (setFrameStamp; 0 = none)
        // [sa] frame interpolation: the draw descriptions and their sorted keys, made on the GS stage thread when the frame is
        // finished (describeNative / interppair::sortedStrictKeys, pure functions of the frame); the main thread's prepareInterp takes them
        std::vector<interppair::Entry> interpEntries;
        interppair::KeyVec interpKeys;
        bool interpDescribed = false;
        int8_t wide3d = -1; // [gta-recomp] recorded for a wide picture (frameWide): draws squeezed into the buffer; -1: not asked
        int8_t shown = -1;  // [gta-recomp] its shape, decided when executed (decideShape): 1 wide, 0 4:3
        bool menu = false;  // [gta-recomp] has primitives the classifier names as the game's menu (GSHwAnchorMenu)
        uint64_t privRegs[15]{};
        // Display from CPU VRAM when no render target holds the displayed buffer.
        std::vector<uint32_t> cpuDisplay;
        uint32_t cpuDisplayW = 0, cpuDisplayH = 0;
        bool displayFromRt = false;
        uint32_t displayFbp = 0, displayX = 0, displayY = 0, displayW = 0, displayH = 0;
    };

    // [sa] Frame interpolation (gsHwSetFrameInterpolation): per native draw of a frame, the previous frame's matrix and
    // clip rows (VcsWorld constants 0..15 and 44..59) it is drawn from at an alpha below 1
    struct NativePrev
    {
        bool has = false;
        float c[32] = {};
    };
    struct ExecInterp
    {
        bool replay = false; // the frame drawn again: its resource commands (textures, meshes, target drops) are not run
        float alpha = 1.0f;  // 0 = the previous frame's matrices, 1 = the frame's own
        const std::vector<NativePrev> *prev = nullptr; // indexed like Frame::nativeDraws
        // [sa] motion vectors (gsHwSetMotion): the alpha of the picture shown before this one (a replay: the held frame's last),
        // the camera's motion between the two frames inverted (window space, column-major; interp_pair.h camD) for draws
        // without a pair, and whether the pairing called this frame a cut
        float before = 1.0f;
        bool haveCam = false, cut = false;
        float camInv[16] = {};
    };

    // [gta-recomp] Draw sources (gsHwDrawSourceReport): per executed frame, what the native renderer drew (native draws,
    // HUD layer, native post-effect passes) and what was still drawn from GS primitives, by where their GIF packets came
    // from (runtime/gs/gs_draw_source.h: a VU1 program, a C++ reproduction of one, PATH2, PATH3). Totals go to the perf
    // counters; the per-kind table is kept once asked for. Main thread (the executor and the control channel).
    class DrawSources
    {
    public:
        DrawSources()
        {
            const char *e = std::getenv("PS2X_HW_DRAW_SOURCES");
            m_log = e && e[0] && e[0] != '0';
            m_table = m_log;
            const char *sa = std::getenv("SA_DRAW_STATS"); // [sa] SA_DRAW_STATS=1
            m_saStats = sa && sa[0] && sa[0] != '0';
        }

        void gsDraw(const Frame &f, const DrawCmd &d)
        {
            if (gsDrawSourcePacked(d.source)) // recorded from whole packets, not through the GS front end
            {
                ++m_frame.packed;
                m_frame.packedVertices += d.count;
                return;
            }
            ++m_frame.gs;
            m_frame.gsVertices += d.count;
            const uint32_t path = gsDrawSourcePath(d.source);
            ++(path == 1u ? (gsDrawSourceNative(d.source) ? m_frame.hle : m_frame.vu1) : path == 2u ? m_frame.path2 : m_frame.path3);
            if (m_saStats) // [sa] SA_DRAW_STATS=1: classify draw into RenderWare PS2 pipeline bucket
            {
                const HwState &s = d.s;
                const uint32_t prog = gsDrawSourceProgram(d.source);
                // [sa] B2: post = draws that sample a render target (0xedce is not a post effect: textured, depth-tested
                // particles, falls into world); 2D = Im2D sprites (0xa2f3) and CFont text (0xcb88, ZTST ALWAYS: the
                // far-plane text; its ZTST draws elsewhere stay world)
                if (s.texIsRt)
                {
                    ++m_frame.saPostDraws;
                    m_frame.saPostVerts += d.count;
                }
                else if (path != 1u || prog == 0xa2f3u || (prog == 0xcb88u && s.ztst == 1u))
                {
                    ++m_frame.sa2dDraws;
                    m_frame.sa2dVerts += d.count;
                }
                else if (prog == 0xce54u || prog == 0xda89u)
                {
                    ++m_frame.saVehDraws;
                    m_frame.saVehVerts += d.count;
                }
                else if (prog == 0x21afu)
                {
                    ++m_frame.saPedDraws;
                    m_frame.saPedVerts += d.count;
                }
                else
                {
                    ++m_frame.saWorldDraws;
                    m_frame.saWorldVerts += d.count;
                }
            }
            if (!m_table)
                return;
            const HwState &s = d.s;
            float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
            bool far = true;
            for (uint32_t i = 0; i < d.count; ++i)
            {
                const HwVertex &v = f.vertices[d.first + i];
                x0 = std::min(x0, v.x);
                x1 = std::max(x1, v.x);
                y0 = std::min(y0, v.y);
                y1 = std::max(y1, v.y);
                far = far && v.z >= 0.99999f;
            }
            // covers its whole scissor (screen effects, fades, copies)
            const bool full = x0 <= s.scx0 + 1.0f && x1 >= s.scx1 && y0 <= s.scy0 + 1.0f && y1 >= s.scy1;
            const uint64_t key = (uint64_t(gsDrawSourceProgram(d.source)) << 48) | (uint64_t(d.source & 7u) << 45) |
                                 (uint64_t(s.fbp & 0x1FFu) << 36) | (uint64_t(s.fbw & 0x3Fu) << 30) | (uint64_t(s.tme & 1u) << 29) |
                                 (uint64_t(s.texIsRt & 1u) << 28) | (uint64_t(s.mode & 3u) << 26) | (uint64_t(s.abe & 1u) << 25) |
                                 (uint64_t(s.zte & 1u) << 24) | (uint64_t(s.ztst & 3u) << 22) | (uint64_t(s.zmsk & 1u) << 21) |
                                 (uint64_t(s.fst & 1u) << 20) | (uint64_t(s.fge & 1u) << 19) | (uint64_t(s.ate & 1u) << 18) |
                                 (uint64_t(full) << 17) | (uint64_t(far) << 16) |
                                 (uint64_t((s.ba & 3u) | (s.bb & 3u) << 2 | (s.bc & 3u) << 4 | (s.bd & 3u) << 6) << 8) |
                                 (s.zte ? uint64_t((s.zbp ^ ((s.zpsm & 3u) << 6)) & 0xFFu) : 0u); // [sa] SEETHRU2: the depth buffer (ZBP, format) a depth-tested draw uses
            Kind &k = m_kinds[key];
            ++k.draws;
            k.vertices += d.count;
            k.state = s;
        }
        void nativeDraw(uint32_t count = 0, uint32_t kind = 0)
        {
            ++m_frame.native;
            if (m_saStats) // [sa] SA_DRAW_STATS=1
            {
                if (kind == GSNativeDraw::VcsWorld)
                {
                    ++m_frame.saWorldDraws;
                    m_frame.saWorldVerts += count;
                }
            }
        }
        void hudDraw() { ++m_frame.hud; }
        void postDraws(uint32_t n) { m_frame.post += n; }

        // end of an executed frame
        void endFrame()
        {
            using C = ps2perf::Counter;
            ps2perf::add(C::GsDraws, m_frame.gs);
            ps2perf::add(C::GsVertices, m_frame.gsVertices);
            ps2perf::add(C::GsVu1, m_frame.vu1);
            ps2perf::add(C::GsHle, m_frame.hle);
            ps2perf::add(C::GsPath2, m_frame.path2);
            ps2perf::add(C::GsPath3, m_frame.path3);
            ps2perf::add(C::NativeDraws, m_frame.native);
            ps2perf::add(C::HudDraws, m_frame.hud);
            ps2perf::add(C::PostDraws, m_frame.post);
            ps2perf::add(C::PackedDraws, m_frame.packed);
            ps2perf::add(C::PackedVertices, m_frame.packedVertices);
            if (m_saStats) // [sa] SA_DRAW_STATS=1
            {
                ps2perf::add(C::SaWorldDraws, m_frame.saWorldDraws);
                ps2perf::add(C::SaWorldVertices, m_frame.saWorldVerts);
                ps2perf::add(C::SaVehicleDraws, m_frame.saVehDraws);
                ps2perf::add(C::SaVehicleVertices, m_frame.saVehVerts);
                ps2perf::add(C::SaPedDraws, m_frame.saPedDraws);
                ps2perf::add(C::SaPedVertices, m_frame.saPedVerts);
                ps2perf::add(C::Sa2dDraws, m_frame.sa2dDraws + m_frame.hud);
                ps2perf::add(C::Sa2dVertices, m_frame.sa2dVerts);
                ps2perf::add(C::SaPostDraws, m_frame.saPostDraws + m_frame.post);
                ps2perf::add(C::SaPostVertices, m_frame.saPostVerts);
                uint64_t classified = 0, hidden = 0;
                gsHwHudStats(classified, hidden);
                ps2perf::add(C::SaHudClassified, classified);
                ps2perf::add(C::SaHudHidden, hidden);
            }
            m_frame = {};
            ++m_frames;
            if (m_log)
            {
                const auto now = ps2x::hostNow();
                if (now - m_lastLog >= std::chrono::seconds(5))
                {
                    m_lastLog = now;
                    std::fprintf(stderr, "%s", report(true).c_str());
                }
            }
        }

        std::string report(bool reset)
        {
            if (!m_table)
            {
                m_table = true;
                m_frames = 0;
                m_kinds.clear();
                return "[gsdraws] collecting from now\n";
            }
            std::vector<std::pair<uint64_t, Kind>> kinds(m_kinds.begin(), m_kinds.end());
            std::sort(kinds.begin(), kinds.end(), [](const auto &a, const auto &b) { return a.second.draws > b.second.draws; });
            const double n = std::max<double>(1.0, static_cast<double>(m_frames));
            std::string out;
            char line[512];
            double draws = 0.0, vertices = 0.0;
            for (const auto &[key, k] : kinds)
            {
                draws += k.draws;
                vertices += k.vertices;
            }
            std::snprintf(line, sizeof(line), "[gsdraws] %llu frames: %.1f GS-path draws, %.0f vertices per frame, %zu kinds\n",
                          static_cast<unsigned long long>(m_frames), draws / n, vertices / n, kinds.size());
            out += line;
            for (const auto &[key, k] : kinds)
            {
                const uint32_t src = static_cast<uint32_t>(key >> 45) & 7u, prog = static_cast<uint32_t>(key >> 48);
                char from[32];
                if ((src & 3u) == 1u)
                    std::snprintf(from, sizeof(from), "%s:0x%04x", (src & 4u) ? "hle" : "vu1", prog);
                else
                    std::snprintf(from, sizeof(from), "path%u", src & 3u);
                const HwState &s = k.state;
                static const char *const kModes[] = {"tri", "line", "point", "?"};
                static const char *const kZtst[] = {"never", "always", "gequal", "greater"};
                std::snprintf(line, sizeof(line),
                              "[gsdraws] %8.2f draws %9.1f verts  %-11s fb %3u/%-2u %-5s %s%s blend %s(%u%u%u%u) z %s%s%s%s%s%s%s%s\n",
                              k.draws / n, k.vertices / n, from, s.fbp, s.fbw, kModes[s.mode & 3u],
                              s.tme ? (s.texIsRt ? "tex=rt" : "tex") : "flat", s.tme ? (s.fst ? " uv" : " stq") : "",
                              s.abe ? "on" : "off", s.ba, s.bb, s.bc, s.bd, s.zte ? kZtst[s.ztst & 3u] : "off",
                              s.zte ? (" zb=" + std::to_string(s.zbp) + (s.zpsm == GS_PSM_Z24 ? "" : s.zpsm == GS_PSM_Z32 ? "/z32" : "/z16")).c_str() : "", s.zmsk ? " nowrite" : "", s.ate ? " atest" : "", s.fge ? " fog" : "",
                              (key >> 17) & 1u ? " full" : "", (key >> 16) & 1u ? " far" : "",
                              s.texIsRt ? (" rt=" + std::to_string(s.rtFbp)).c_str() : "");
                out += line;
            }
            if (reset)
            {
                m_frames = 0;
                m_kinds.clear();
            }
            return out;
        }

    private:
        struct Kind
        {
            uint64_t draws = 0, vertices = 0;
            HwState state{}; // the latest draw's
        };
        struct Counts
        {
            uint64_t gs = 0, gsVertices = 0, vu1 = 0, hle = 0, path2 = 0, path3 = 0, native = 0, hud = 0, post = 0;
            uint64_t packed = 0, packedVertices = 0;
            uint64_t saWorldDraws = 0, saWorldVerts = 0, saVehDraws = 0, saVehVerts = 0; // [sa] SA_DRAW_STATS=1
            uint64_t saPedDraws = 0, saPedVerts = 0, sa2dDraws = 0, sa2dVerts = 0, saPostDraws = 0, saPostVerts = 0;
        };
        Counts m_frame;
        uint64_t m_frames = 0;
        bool m_log = false, m_table = false, m_saStats = false; // [sa]
        std::unordered_map<uint64_t, Kind> m_kinds;
        std::chrono::steady_clock::time_point m_lastLog = ps2x::hostNow();
    };

    std::mutex g_drawSourcesMutex;
    DrawSources g_drawSources; // guarded by g_drawSourcesMutex (the executor and gsHwDrawSourceReport)

    // [gta-recomp] The GS samples pixel X (coverage, colour, texture coordinates) at its integer position X; D3D at
    // X + 0.5. Draws move by half a pixel so each pixel samples where the GS would: without it a plain bilinear copy
    // (u = x + 0.5: texel X's centre on the GS) averaged texels X and X + 1, and VCS copies its frame every frame
    // (the shown picture, motion blur) - softer than the PS2 and shifted. PS2X_HW_PIXEL_CENTRE=0 = before.
    // [sa] PS2X_HW_RT_SNAP=0: screen effects reading a render target keep their unsnapped edges (recordPrimitive)
    bool rtSnap()
    {
        static const bool on = [] {
            const char *e = std::getenv("PS2X_HW_RT_SNAP");
            return !(e && e[0] == '0');
        }();
        return on;
    }

    float gsPixelCentreOffset()
    {
        static const float offset = [] {
            const char *e = std::getenv("PS2X_HW_PIXEL_CENTRE");
            return (e && e[0] == '0') ? 0.0f : 0.5f;
        }();
        return offset;
    }

    // GS page geometry per PSM: 8 KiB pages.
    // [gta-recomp] PS2X_HW_LOG_DROPS, read once (it is tested per upload - thousands of times a second)
    bool logDrops()
    {
        static const bool on = std::getenv("PS2X_HW_LOG_DROPS") != nullptr;
        return on;
    }
    // [gta-recomp] PS2X_HW_RT_REUSE=0: render targets re-created as before - a new texture at every drop and growth, the
    // reflection map's FBP scaled by each draw's width (HwBackend::makeTarget, scaleFor)
    bool reuseTargets()
    {
        static const bool on = [] {
            const char *e = std::getenv("PS2X_HW_RT_REUSE");
            return !(e && e[0] == '0');
        }();
        return on;
    }
    // [gta-recomp] PS2X_GPU_TIMING (the RHI's GPU timer): a marker around each draw, named by its kind and target
    bool gpuTimingMarkers()
    {
        static const bool on = std::getenv("PS2X_GPU_TIMING") != nullptr;
        return on;
    }

    void pageSize(uint32_t psm, uint32_t &w, uint32_t &h)
    {
        switch (psm)
        {
        case GS_PSM_CT16: case GS_PSM_CT16S: case GS_PSM_Z16: case GS_PSM_Z16S: w = 64; h = 64; break;
        case GS_PSM_T8: case GS_PSM_T8H: w = 128; h = 64; break;
        case GS_PSM_T4: case GS_PSM_T4HL: case GS_PSM_T4HH: w = 128; h = 128; break;
        default: w = 64; h = 32; break;
        }
        // T8H/T4HL/T4HH live in a CT32 layout
        if (psm == GS_PSM_T8H || psm == GS_PSM_T4HL || psm == GS_PSM_T4HH)
        {
            w = 64;
            h = 32;
        }
    }

    // Pages [first, first+count) touched by a w x h rect at (x,y) of a buffer at `blockBase` (256-byte blocks).
    void pageRange(uint32_t blockBase, uint32_t bufWidth64, uint32_t psm, uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                   uint32_t &first, uint32_t &last)
    {
        uint32_t pw, ph;
        pageSize(psm, pw, ph);
        const uint32_t perRow = std::max<uint32_t>(1u, (std::max<uint32_t>(bufWidth64, 1u) * 64u + pw - 1u) / pw);
        const uint32_t basePage = blockBase / 32u;
        const uint32_t row0 = y / ph, row1 = (y + std::max<uint32_t>(h, 1u) - 1u) / ph;
        (void)x;
        (void)w;
        first = basePage + row0 * perRow;
        last = basePage + (row1 + 1u) * perRow + ((blockBase % 32u) ? 1u : 0u); // exclusive
    }

    uint64_t mix64(uint64_t h, uint64_t v)
    {
        h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
        return h * 0xFF51AFD7ED558CCDull;
    }

    // ------------------------------------------------------------------------------------------------------
    // [gta-recomp] Execution on the renderer's RHI device (main thread). Render targets keep PS2 rows top-down
    // (texture row = PS2 row); the vertex shader flips Y for D3D's NDC.
    // ------------------------------------------------------------------------------------------------------
    struct DrawConstants // render/shaders/gs_draw.hlsl, cbuffer Draw
    {
        float targetRtFix[4];
        int32_t tmeTfxTccFst[4];
        int32_t linearIipFgeAte[4];
        int32_t atstArefAfailRt[4];
        int32_t texSizeWrap[4];
        int32_t region[4];
        float rtOrigin[4];
        int32_t blendCPremul[4];
        float fogColor[4];
        float filterSize[4]; // [gta-recomp] a filtered read (sampleRtFiltered): footprint xy, source size zw (texels)
        float filterDest[4]; // [gta-recomp] ... and the target's own scale xy (only its pixels a texel read takes are filtered)
        int32_t dstFormat[4]; // [sa] 16-bit frame write (SA_DISPLAY_DITHER): mode, DIMX bits 0-31, 32-63
        float dstScale[4];    // [sa] ... target pixels per PS2 pixel (the dither matrix is per PS2 pixel)
        float jitter[4];      // [sa] the temporal upscaler's sub-pixel jitter in NDC (xy; 0 = none)
    };

    struct QuadConstants // render/shaders/gs_util.hlsl, cbuffer Quad
    {
        float rect[4];
        float uvRect[4];
        float color[4];
        float params[4];
    };

    // GS blend (A - B) * C / 128 + D as a fixed-function blend (C from the shader's second output); false when not
    // expressible (drawn unblended).
    struct GsBlend
    {
        bool enable = false;
        rhi::BlendFactor src = rhi::BlendFactor::One;
        rhi::BlendFactor dst = rhi::BlendFactor::Zero;
        rhi::BlendOp op = rhi::BlendOp::Add;
        int premul = 0; // 0: none, 1: rgb *= C, 2: rgb *= 1 + C, 3: rgb = C, 4: rgb *= C/(1+C), 5: rgb = C * 2Cs
        bool pre = false; // [sa] a first pass Cd*(1+C) (premul 3, source factor DstColor), then this blend: (Cd-Cs)*C + Cd exactly
        bool post = false; // [sa] this blend, then a second pass Cd*(1+C) (premul 3, source factor DstColor): SA_DARKEN_EXACT=2
        // [android] the single-source form (toSingleSource); the defaults are the reference's
        rhi::BlendFactor srcAlpha = rhi::BlendFactor::One;
        rhi::BlendFactor dstAlpha = rhi::BlendFactor::Zero;
        bool cInAlpha = false; // the shader writes C into o0.a (DUAL_SOURCE=2 pixel shader)
        bool constant = false; // the blend uses the blend constant (singleSourceConstant)
    };

    // [android] Blending without dual-source blending (Arm Mali: no dualSrcBlend; ported from the Stories port's
    // gs_blend.h). The colour equation is the same with ordinary factors, by where C comes from (ALPHA.C):
    //   C = As (0): the shader writes min(As / 128, 1) into o0.a (DUAL_SOURCE=2); colour factors SrcAlpha / InvSrcAlpha.
    //               The alpha channel blends with srcAlpha = Constant (blend constant alpha 128 / 255), dstAlpha = Zero:
    //               stored alpha = As / 255 for As <= 0x80; As > 0x80 is stored as 0x80 (bit 7, DATE's, is still right).
    //   C = Ad (1), FIX (2): C is the same for the whole draw: colour factors Constant / InvConstant, blend constant rgb = C.
    inline bool usesSrc1(const GsBlend &b)
    {
        auto src1 = [](rhi::BlendFactor f) { return f == rhi::BlendFactor::Src1Alpha || f == rhi::BlendFactor::InvSrc1Alpha; };
        return b.enable && (src1(b.src) || src1(b.dst));
    }

    void toSingleSource(GsBlend &b, int bc)
    {
        if (!usesSrc1(b))
            return;
        using F = rhi::BlendFactor;
        const bool as = bc == 0;
        auto map = [as](F f) {
            if (f == F::Src1Alpha) return as ? F::SrcAlpha : F::Constant;
            if (f == F::InvSrc1Alpha) return as ? F::InvSrcAlpha : F::InvConstant;
            return f;
        };
        b.src = map(b.src);
        b.dst = map(b.dst);
        b.constant = true;
        if (as)
        {
            b.cInAlpha = true;
            b.srcAlpha = F::Constant;
            b.dstAlpha = F::Zero;
        }
    }

    // rgb = C as the shader computes it (Ad: 1, FIX: FIX / 128, at most 1), alpha = 128 / 255 (o0.a = As / 128 -> As / 255)
    void singleSourceConstant(int bc, uint32_t fix, float rgba[4])
    {
        const float c = bc == 2 ? std::min(static_cast<float>(fix) / 128.0f, 1.0f) : 1.0f;
        rgba[0] = rgba[1] = rgba[2] = c;
        rgba[3] = 128.0f / 255.0f;
    }

    // [sa] SA_GRAIN_BLEND (the rain grain overlay's blend, see gsBlend); control command `grainblend N` switches it in a running
    // game (A/B of the same frame), `grainblend` answers the current mode
    std::atomic<uint64_t> g_grainDraws{0}, g_grainTexKey{0}; // [sa] `grainblend` reply: grain draws so far, the last one's texture
    std::atomic<int> &grainBlendMode()
    {
        static std::atomic<int> mode{sa_env::intOr("SA_GRAIN_BLEND", 3)};
        static const bool reg = [] {
            ps2control::addCommand("grainblend", [](const std::string &args, ps2control::Reply reply) {
                int m = 0;
                if (std::sscanf(args.c_str(), "%d", &m) == 1)
                    grainBlendMode() = m;
                char out[96];
                std::snprintf(out, sizeof(out), "ok grainblend %d draws=%llu tex=%llx", grainBlendMode().load(),
                              static_cast<unsigned long long>(g_grainDraws.load()), static_cast<unsigned long long>(g_grainTexKey.load()));
                reply(out);
            });
            return true;
        }();
        (void)reg;
        return mode;
    }

    bool gsBlend(const HwState &s, GsBlend &b)
    {
        using F = rhi::BlendFactor;
        using O = rhi::BlendOp;
        b = GsBlend{};
        if (!s.abe)
            return true;
        const int A = s.ba, B = s.bb, D = s.bd;
        O op = O::Add;
        F src = F::One, dst = F::Zero;
        if (A == B)
        {
            // (X - X) * C + D = D
            if (D == 0) { src = F::One; dst = F::Zero; }
            else if (D == 1) { src = F::Zero; dst = F::One; }
            else { src = F::Zero; dst = F::Zero; }
        }
        else if (A == 0 && B == 1)
        {
            if (D == 1) { src = F::Src1Alpha; dst = F::InvSrc1Alpha; }                          // Cs*C + Cd*(1-C)
            else if (D == 0) { b.premul = 2; op = O::Subtract; src = F::One; dst = F::Src1Alpha; } // Cs*(1+C) - Cd*C
            else { src = F::Src1Alpha; dst = F::Src1Alpha; op = O::Subtract; }                 // (Cs - Cd)*C
        }
        else if (A == 0 && B == 2)
        {
            b.premul = 1; // Cs*C + D
            src = F::One;
            dst = (D == 1) ? F::One : F::Zero;
            if (D == 0) { b.premul = 2; src = F::One; dst = F::Zero; }
        }
        else if (A == 1 && B == 0)
        {
            if (D == 0) { src = F::InvSrc1Alpha; dst = F::Src1Alpha; } // Cs*(1-C) + Cd*C
            else if (D == 1)
            {
                // [sa] (Cd-Cs)*C + Cd = Cd*(1+C) - Cs*C: two passes. The GS clamps once at the end; an 8-bit target clamps every
                // pass, so the order matters: SA_DARKEN_EXACT=2 first Cd - Cs*C/(1+C) (clamped at 0 like the end result), then
                // that times (1+C) (b.post, clamped at 1 like the end result): the same value as the GS for every Cd, Cs.
                // 1 (default) = Cd*(1+C) first: clamped at 1 before the subtraction, bright pixels lose Cs*C. 2 is the GS's
                // arithmetic but measured further from PCSX2 (brighter sky / luma, see the parity notes), so 1 stays the default.
                // 0 = only Cd - Cs*C
                static const int exact = [] { const char *e = std::getenv("SA_DARKEN_EXACT"); return e ? std::atoi(e) : 1; }();
                if (exact >= 2)
                {
                    b.post = true;
                    b.premul = 4; // rgb *= C / (1+C)
                    op = O::ReverseSubtract; src = F::One; dst = F::One;
                }
                else
                {
                    b.pre = exact == 1;
                    op = O::ReverseSubtract; src = F::Src1Alpha; dst = F::One;
                }
            }
            else return false;
        }
        else if (A == 2 && B == 0)
        {
            b.premul = 1; // D - Cs*C
            if (D == 1) { op = O::ReverseSubtract; src = F::One; dst = F::One; }
            else { src = F::Zero; dst = F::Zero; }
        }
        else if (A == 2 && B == 1)
        {
            if (D == 1) { src = F::Zero; dst = F::InvSrc1Alpha; }                               // Cd*(1-C)
            else if (D == 0) { op = O::ReverseSubtract; src = F::One; dst = F::Src1Alpha; }       // Cs - Cd*C
            else return false;
        }
        else if (A == 1 && B == 2)
        {
            if (D == 0) { src = F::One; dst = F::Src1Alpha; }  // Cs + Cd*C
            else if (D == 2) { src = F::Zero; dst = F::Src1Alpha; } // Cd*C
            else if (D == 1)
            {
                // [sa] Cd*(1+C) (SA's grain / rain screen overlay, a 64x64 noise texture over the whole frame, C = the texel's
                // alpha, a random 0..strength per texel): no such factor pair. SA_GRAIN_BLEND: 0 = drawn opaque as before
                // (full-screen static), 1 = skipped (Cd), 2 = Cd + Cs*C (the first approximation), 3 (default) = exact
                // Cd*(1+C) (rgb = C, source factor DstColor), 4 = 3 with C modulated by the noise RGB (Cd + Cd*C*2Cs, the
                // default while VRNEXT wrote no register and every texel had the same alpha: see SA_VU0_RNEXT)
                const int mode = grainBlendMode().load(std::memory_order_relaxed);
                g_grainDraws.fetch_add(1, std::memory_order_relaxed);
                g_grainTexKey.store(s.texKey, std::memory_order_relaxed);
                if (mode == 0)
                    return false;
                if (mode == 3) { b.premul = 3; src = F::DstColor; dst = F::One; } // exact: Cd + Cd*C
                else if (mode == 4) { b.premul = 5; src = F::DstColor; dst = F::One; }
                else if (mode == 1) { src = F::Zero; dst = F::One; }
                else { b.premul = 1; src = F::One; dst = F::One; }
            }
            else return false;
        }
        else
        {
            return false;
        }
        b.enable = true;
        b.src = src;
        b.dst = dst;
        b.op = op;
        return true;
    }

    // [sa] `gsskip` (control channel, diagnostics; default off): skip the GS-path draws [a, b) of every frame (ordinal among the
    // frame's Draw commands), native draws [na, nb), or every draw with one texture key; `gsskip zb KEY UNITS` adds a Z offset
    // (Z24 units, + = nearer) to one texture's draws; `gsskip list` logs the next full frame's draws (> 64 commands: the small
    // interpolation / HUD batches are passed over) with their ordinals (run log, "[gsskip]" lines). Finds the one draw of a picture
    // fault by bisection and tells a depth tie (a few units fix it) from geometry (thousands needed). `gsskip off` = all off.
    struct GsSkipDbg
    {
        std::atomic<int> a{-1}, b{-1}, na{-1}, nb{-1};
        std::atomic<uint64_t> tex{0}, zbKey{0};
        std::atomic<int> list{0}, zb{0};
    };
    GsSkipDbg &gsSkipDbg()
    {
        static GsSkipDbg d;
        static const bool reg = [] {
            ps2control::addCommand("gsskip", [](const std::string &args, ps2control::Reply reply) {
                GsSkipDbg &g = gsSkipDbg();
                char w[16] = {};
                long long x = -1, y = -1;
                const int n = std::sscanf(args.c_str(), "%15s %lli %lli", w, &x, &y);
                const std::string word = n >= 1 ? w : "";
                if (word == "off")
                    g.a = g.b = g.na = g.nb = -1, g.tex = 0, g.zbKey = 0, g.zb = 0;
                else if (word == "list")
                    g.list = 1;
                else if (word == "tex" && n >= 2)
                    g.tex = std::strtoull(args.c_str() + 4, nullptr, 16);
                else if (word == "zb")
                {
                    char kb[32] = {};
                    int units = 0;
                    if (std::sscanf(args.c_str(), "%*s %31s %d", kb, &units) == 2)
                        g.zbKey = std::strtoull(kb, nullptr, 16), g.zb = units;
                    else
                        g.zbKey = 0, g.zb = 0;
                }
                else if (word == "native" && n >= 3)
                    g.na = static_cast<int>(x), g.nb = static_cast<int>(y);
                else if (n >= 2 && std::sscanf(args.c_str(), "%lli %lli", &x, &y) == 2)
                    g.a = static_cast<int>(x), g.b = static_cast<int>(y);
                else
                {
                    reply("error usage: gsskip A B | native A B | tex KEYHEX | list | off");
                    return;
                }
                char out[200];
                std::snprintf(out, sizeof(out), "ok gs=[%d,%d) native=[%d,%d) tex=%llx list=%d zb=%llx:%d", g.a.load(), g.b.load(), g.na.load(),
                              g.nb.load(), static_cast<unsigned long long>(g.tex.load()), g.list.load(),
                              static_cast<unsigned long long>(g.zbKey.load()), g.zb.load());
                reply(out);
            });
            return true;
        }();
        (void)reg;
        return d;
    }

    // F12 / PS2X_HW_DUMP: one line per draw of the dumped frame (state + bounds).
    void logDraw(const Frame &f, const DrawCmd &d)
    {
        const HwState &s = d.s;
        float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f, z0 = 1e9f, z1 = -1e9f;
        uint32_t rgbaOr = 0, fogMin = 255;
        for (uint32_t i = 0; i < d.count; ++i)
        {
            const HwVertex &v = f.vertices[d.first + i];
            x0 = std::min(x0, v.x); x1 = std::max(x1, v.x); y0 = std::min(y0, v.y); y1 = std::max(y1, v.y);
            z0 = std::min(z0, v.z); z1 = std::max(z1, v.z);
            rgbaOr |= v.r | (v.g << 8) | (v.b << 16) | (uint32_t(v.a) << 24);
            fogMin = std::min<uint32_t>(fogMin, static_cast<uint32_t>(v.fog * 255.0f));
        }
        std::fprintf(stderr,
                     "[draw] n=%u fpsm=%u dthe=%u fbp=%u zbp=%u zte=%u ztst=%u zmsk=%u tme=%u tex(psm=%u cpsm=%u texa=%u,%u,%u key=%llx %ux%u rt=%u) tfx=%u tcc=%u abe=%u blend=%u%u%u%u fix=%u ate=%u atst=%u aref=%u afail=%u fge=%u fogMin=%u fogCol=%u,%u,%u fbmsk=%x prim=%u iip=%u fst=%u lin=%u wrap=%u,%u bounds=(%.0f,%.0f)-(%.0f,%.0f) z=%.8f..%.8f rgbaOr=%08x sc=%u,%u-%u,%u\n",
                     d.count, s.fpsm, s.dthe, s.fbp, s.zbp, s.zte, s.ztst, s.zmsk, s.tme, s.tpsm, s.tcpsm, s.tta0, s.tta1, s.taem, (unsigned long long)s.texKey, s.tw, s.th, s.texIsRt,
                     s.tfx, s.tcc, s.abe, s.ba, s.bb, s.bc, s.bd, s.fix, s.ate, s.atst, s.aref, s.afail, s.fge, fogMin,
                     s.fogR, s.fogG, s.fogB, s.fbmsk, s.mode, s.iip, s.fst, s.linear, s.wms, s.wmt, x0, y0, x1, y1, z0, z1, rgbaOr,
                     s.scx0, s.scy0, s.scx1, s.scy1);
        std::fprintf(stderr, "[draw]   src path=%u prog=%x native=%u packed=%u\n", gsDrawSourcePath(d.source),
                     gsDrawSourceProgram(d.source), gsDrawSourceNative(d.source) ? 1u : 0u, gsDrawSourcePacked(d.source) ? 1u : 0u);
        if (s.texIsRt) // [gta-recomp] which render target a frame copy / screen effect reads, and where in it
            std::fprintf(stderr, "[draw]   src rt fbp=%u at %u,%u tex %ux%u tbw? st=(%.1f,%.1f)\n", s.rtFbp, s.rtOx, s.rtOy, s.tw, s.th,
                         d.count ? f.vertices[d.first].s : 0.0f, d.count ? f.vertices[d.first].t : 0.0f);
        // PS2X_HW_DUMP_ALLVERTS=1: every vertex of every draw (post-effect strips)
        static const bool allVerts = std::getenv("PS2X_HW_DUMP_ALLVERTS") != nullptr;
        if (d.count <= 96 || s.texIsRt || allVerts) // [gta-recomp] small draws (overlays, fades) and copies: their vertices
            for (uint32_t i = 0; i < (allVerts ? d.count : std::min<uint32_t>(d.count, 96u)); ++i)
            {
                const HwVertex &v = f.vertices[d.first + i];
                std::fprintf(stderr, "[draw]   v%u (%.1f, %.1f, %.6f) rgba %02x %02x %02x %02x stq %.4f %.4f %.3f\n", i, v.x, v.y, v.z,
                             v.r, v.g, v.b, v.a, v.s, v.t, v.q);
            }
    }

    void writePpm(const std::string &path, const uint8_t *rgba, uint32_t w, uint32_t h)
    {
        if (FILE *f = std::fopen(path.c_str(), "wb"))
        {
            std::fprintf(f, "P6 %u %u 255 ", w, h);
            for (size_t i = 0; i < size_t(w) * h; ++i)
                std::fwrite(&rgba[i * 4u], 1, 3, f);
            std::fclose(f);
            std::fprintf(stderr, "[gs-hw] dumped %s (%ux%u)\n", path.c_str(), w, h);
        }
    }

    class RhiExecutor
    {
    public:
        RhiExecutor(rhi::Device &device, uint32_t scale, uint32_t msaa, uint32_t anisotropy)
            : m_dev(device), m_scale(scale), m_msaa(msaa), m_anisotropy(anisotropy > 1u ? anisotropy : 0u)
        {
            const render::GsShaders &sh = shaderSet(); // [gta-recomp] the device's backend (DXBC / SPIR-V)
            m_drawCb = m_dev.createBuffer({sizeof(DrawConstants), rhi::BufferUsage::Constant, true, "gs draw constants"});
            m_quadCb = m_dev.createBuffer({sizeof(QuadConstants), rhi::BufferUsage::Constant, true, "gs quad constants"});
            m_worldCb = m_dev.createBuffer({128u * sizeof(float), rhi::BufferUsage::Constant, true, "gs native draw constants"});
            m_point = m_dev.createSampler({rhi::Filter::Nearest, rhi::Wrap::Clamp, rhi::Wrap::Clamp});
            m_linear = m_dev.createSampler({rhi::Filter::Linear, rhi::Wrap::Clamp, rhi::Wrap::Clamp});
            for (int u = 0; u < 2; ++u) // [gta-recomp] the GS bilinear's texels by Gather, per wrap mode (U, V: repeat / clamp)
                for (int v = 0; v < 2; ++v)
                    m_gatherSampler[u][v] = m_dev.createSampler({rhi::Filter::Nearest, u ? rhi::Wrap::Repeat : rhi::Wrap::Clamp,
                                                                 v ? rhi::Wrap::Repeat : rhi::Wrap::Clamp});
            for (int u = 0; u < 2; ++u) // [sa] replacement textures (trilinear over their mip chain), per wrap mode
                for (int v = 0; v < 2; ++v)
                    m_replSampler[u][v] = m_dev.createSampler({rhi::Filter::Linear, u ? rhi::Wrap::Repeat : rhi::Wrap::Clamp,
                                                               v ? rhi::Wrap::Repeat : rhi::Wrap::Clamp});
            if (m_anisotropy) // [gta-recomp] per wrap mode (U, V: repeat / clamp)
                for (int u = 0; u < 2; ++u)
                    for (int v = 0; v < 2; ++v)
                        m_anisoSampler[u][v] = m_dev.createSampler({rhi::Filter::Linear, u ? rhi::Wrap::Repeat : rhi::Wrap::Clamp,
                                                                    v ? rhi::Wrap::Repeat : rhi::Wrap::Clamp, m_anisotropy});
            rhi::PipelineDesc q;
            q.vertex = sh.quadVS;
            q.topology = rhi::Topology::TriangleStrip;
            q.pixel = sh.blitPS;
            q.name = "gs blit";
            m_blit = m_dev.createPipeline(q);
            q.pixel = sh.fillColorPS;
            q.name = "gs fill colour";
            m_fillColor = m_dev.createPipeline(q);
            q.pixel = sh.fillDepthPS;
            q.blend.writeMask = 0;
            q.depth = {true, true, rhi::Compare::Always};
            q.name = "gs fill depth";
            m_fillDepth = m_dev.createPipeline(q);
            // [gta-recomp] dual world: where the depth buffer is still clear (stored 0 <= the quad's 0: GreaterEqual)
            {
                rhi::PipelineDesc c;
                c.vertex = sh.quadVS;
                c.topology = rhi::Topology::TriangleStrip;
                c.pixel = sh.blitPS;
                c.blend.enable = true;
                c.blend.srcColor = rhi::BlendFactor::SrcAlpha;
                c.blend.dstColor = rhi::BlendFactor::InvSrcAlpha;
                c.blend.writeMask = 0x7;
                c.depth = {true, false, rhi::Compare::GreaterEqual};
                c.name = "dualworld backdrop";
                m_dwComposite = m_dev.createPipeline(c);
                if (sh.dwBackdropPS.size) // the depth-correct one: the shader writes the depth tested
                {
                    c.pixel = sh.dwBackdropPS;
                    c.name = "dualworld backdrop (depth)";
                    m_dwDeep = m_dev.createPipeline(c);
                }
                m_dwCb = m_dev.createBuffer({40u * sizeof(float), rhi::BufferUsage::Constant, true, "dualworld view"});
                c.pixel = sh.fillColorPS;
                c.blend = {};
                c.blend.writeMask = 0x8; // alpha only
                c.name = "dualworld sky alpha";
                m_dwSkyAlpha = m_dev.createPipeline(c);
                c.depth = {};
                c.name = "dualworld alpha";
                m_dwAlpha = m_dev.createPipeline(c);
                c.blend = {}; // the crossing's fade: black at the colour's alpha over the displayed picture
                c.blend.enable = true;
                c.blend.srcColor = rhi::BlendFactor::SrcAlpha;
                c.blend.dstColor = rhi::BlendFactor::InvSrcAlpha;
                c.blend.writeMask = 0x7;
                c.name = "dualworld fade";
                m_dwFade = m_dev.createPipeline(c);
                if (sh.dwFogSlicePS.size && sh.dwUnfogPS.size) // [tone] the far fog as alpha (dwFogSlices)
                {
                    c.blend = {};
                    c.blend.writeMask = 0x8; // alpha only
                    c.depth = {true, false, rhi::Compare::GreaterEqual};
                    c.pixel = sh.dwFogSlicePS;
                    c.name = "dualworld fog slice";
                    m_dwFogSlice = m_dev.createPipeline(c);
                    c.blend = {};
                    c.depth = {};
                    c.pixel = sh.dwUnfogPS;
                    c.name = "dualworld unfog";
                    m_dwUnfog = m_dev.createPipeline(c);
                }
            }
            m_ready = m_drawCb && m_quadCb && m_worldCb && m_point && m_linear && m_blit && m_fillColor && m_fillDepth;
            // [android] the blend path: dual-source when the device has it, unless PS2X_NO_DUAL_SOURCE=1
            const char *noDual = std::getenv("PS2X_NO_DUAL_SOURCE");
            const bool forced = noDual && *noDual && *noDual != '0';
            m_dualSource = m_dev.dualSourceBlend() && !forced;
            if (!m_dualSource)
                std::fprintf(stderr, "[gs-hw] blend path: single-source (%s; As > 0x80 stored as 0x80 where C = As)\n",
                             forced ? "PS2X_NO_DUAL_SOURCE=1" : "the GPU has no dual-source blend");
        }

        bool ready() const { return m_ready; }

        // [gta-recomp] The options changed while playing (gsHwSetInternalScale / Msaa / Anisotropy), between two frames:
        // the targets take the new scale and samples on their next use (growRt rescales their contents); the depth
        // buffers (cleared when re-made anyway), the spare targets and the dropped sizes of the old ones are let go, so
        // switching back and forth keeps no textures of the earlier sizes
        void setOptions(uint32_t scale, uint32_t msaa, uint32_t anisotropy)
        {
            endPass();
            anisotropy = anisotropy > 1u ? anisotropy : 0u;
            if (scale != m_scale || msaa != m_msaa)
            {
                m_scale = scale;
                m_msaa = msaa;
                m_depth.clear();
                m_dwDepthOf.clear(); // [gta-recomp] dual world: pointers into m_depth
                m_spareTargets.clear();
                m_droppedSize.clear();
                m_hudDepth.reset();
            }
            if (anisotropy != m_anisotropy)
            {
                m_anisotropy = anisotropy;
                for (int u = 0; u < 2; ++u)
                    for (int v = 0; v < 2; ++v)
                        m_anisoSampler[u][v] = m_anisotropy ? m_dev.createSampler({rhi::Filter::Linear, u ? rhi::Wrap::Repeat : rhi::Wrap::Clamp,
                                                                                   v ? rhi::Wrap::Repeat : rhi::Wrap::Clamp, m_anisotropy})
                                                            : nullptr;
            }
        }

        // [gta-recomp] Native frame: the picture's targets at w x h (0: the integer scale like every other target)
        void setFrameSize(uint32_t w, uint32_t h)
        {
            m_frameScale = (w >= 64u && h >= 64u && w <= 8192u && h <= 8192u) ? Scale{w / 640.0f, h / 448.0f} : Scale{0.0f, 0.0f};
        }
        rhi::Device &device() { return m_dev; }
        rhi::Texture *display() const { return m_display.get(); }
        uint32_t displayWidth() const { return m_display ? m_display->desc().width : m_displayW * m_scale; }
        uint32_t displayHeight() const { return m_display ? m_display->desc().height : m_displayH * m_scale; }

        // [sa] frame interpolation: texture / mesh deletes held until flushDeferred (the frame may be drawn again)
        void setDeferDeletes(bool on) { m_deferDeletes = on; }
        void flushDeferred()
        {
            for (uint64_t k : m_deferTex)
                m_textures.erase(k);
            for (uint64_t k : m_deferMesh)
                m_meshes.erase(k);
            m_deferTex.clear();
            m_deferMesh.clear();
        }

        uint32_t natExec() const { return m_natExec; }
        uint32_t natSkipped() const { return m_natSkipped; }
        // [sa] PS2X_MEM_STATS=1: where the process memory is, every 10 s (RSS growth hunt): the
        // process footprint and malloc heap, what the graphics driver holds (Metal: unified memory), and what the executor's
        // texture / mesh maps and the host-texture table account for. Main thread.
        void reportMemory()
        {
            static const bool on = std::getenv("PS2X_MEM_STATS") != nullptr;
            static auto last = ps2x::hostNow();
            if (!on || ps2x::hostNow() - last < std::chrono::seconds(10))
                return;
            last = ps2x::hostNow();
            uint64_t texBytes = 0, texMips = 0, meshBytes = 0, meshDyn = 0;
            for (const auto &kv : m_textures)
            {
                if (!kv.second)
                    continue;
                const auto &td = kv.second->desc();
                const uint64_t b = uint64_t(td.width) * td.height * 4u;
                texBytes += b;
                if (td.mipLevels != 1u)
                    texMips += b / 3u;
            }
            for (const auto &kv : m_meshes)
                if (kv.second)
                    meshBytes += kv.second->desc().size;
            uint64_t hostN = 0, hostBytes = 0;
            {
                std::lock_guard<std::mutex> lock(g_hostTexMutex);
                hostN = g_hostTextures.size();
                for (const auto &kv : g_hostTextures)
                {
                    if (kv.second.pixels)
                        hostBytes += kv.second.pixels->size() * 4u;
                    if (kv.second.mips)
                        hostBytes += kv.second.mips->size() * 4u;
                }
            }
            double footprintMb = 0, residentMb = 0, mallocUseMb = 0, mallocAllocMb = 0;
#if defined(__APPLE__)
            task_vm_info_data_t info{};
            mach_msg_type_number_t cnt = TASK_VM_INFO_COUNT;
            if (task_info(mach_task_self(), TASK_VM_INFO, reinterpret_cast<task_info_t>(&info), &cnt) == KERN_SUCCESS)
            {
                footprintMb = double(info.phys_footprint) / 1048576.0;
                residentMb = double(info.resident_size) / 1048576.0;
            }
            malloc_statistics_t ms{};
            malloc_zone_statistics(nullptr, &ms);
            mallocUseMb = double(ms.size_in_use) / 1048576.0;
            mallocAllocMb = double(ms.size_allocated) / 1048576.0;
#endif
            std::fprintf(stderr,
                         "[mem] footprint %.0f MB, resident %.0f MB, malloc in use %.0f MB (zones hold %.0f MB), gpu allocated %.0f MB | "
                         "executor textures %zu = %.0f MB (+%.0f MB mips), meshes %zu = %.1f MB (%zu KB average) | host textures %llu = %.0f MB, "
                         "frame-delete queues tex %zu mesh %zu\n",
                         footprintMb, residentMb, mallocUseMb, mallocAllocMb, double(m_dev.allocatedBytes()) / 1048576.0, m_textures.size(),
                         double(texBytes) / 1048576.0, double(texMips) / 1048576.0, m_meshes.size(), double(meshBytes) / 1048576.0,
                         m_meshes.empty() ? size_t(0) : size_t(meshBytes / m_meshes.size() / 1024u), (unsigned long long)hostN,
                         double(hostBytes) / 1048576.0, m_deferTex.size(), m_deferMesh.size());
            (void)meshDyn;
        }

        // [sa] SA_MALLOC_RELIEF_SEC=<n>: every n seconds the malloc zones hand their free pages back to the OS (macOS / iOS:
        // malloc_zone_pressure_relief; the large freed frame / texture vectors otherwise stay resident for a long time)
        void mallocRelief()
        {
#if defined(__APPLE__)
            static const int every = [] {
                const char *e = std::getenv("SA_MALLOC_RELIEF_SEC");
                return e && *e ? std::atoi(e) : 0;
            }();
            static auto last = ps2x::hostNow();
            if (every <= 0 || ps2x::hostNow() - last < std::chrono::seconds(every))
                return;
            last = ps2x::hostNow();
            malloc_zone_pressure_relief(nullptr, 0);
#endif
        }

        void execute(const Frame &f, bool logDraws, const ExecInterp *ip = nullptr)
        {
            reportMemory();
            mallocRelief();
            m_replaying = ip && ip->replay; // [sa] frame interpolation
            m_natExec = m_natSkipped = 0;
            if (f.dwTag) // [farsea] the tag of a frame that drew nothing natively too (its picture's camera): the native draws set the same
                m_dwTag = f.dwTag;
            m_execWide = f.shown != 0; // [gta-recomp] the shape the frame's drawing is for (shapeOf)
            m_curFrame = &f;           // [gta-recomp] passArea: draw bounds from its vertices
            beginMotionFrame(ip);      // [sa] motion vectors / jitter (gsHwSetMotion; off: nothing)
            m_dev.pushMarker("gs frame");
            const size_t bytes = f.vertices.size() * sizeof(HwVertex);
            if (bytes)
            {
                if (!m_vb || m_vbCapacity < bytes)
                {
                    m_vbCapacity = std::max<size_t>(bytes + bytes / 2, 1u << 20);
                    m_vb = m_dev.createBuffer({m_vbCapacity, rhi::BufferUsage::Vertex, true, "gs vertices"});
                }
                m_dev.updateBuffer(*m_vb, f.vertices.data(), bytes);
            }
            if (!f.nativeBytes.empty())
            {
                if (!m_nativeVb || m_nativeVbCapacity < f.nativeBytes.size())
                {
                    m_nativeVbCapacity = std::max<size_t>(f.nativeBytes.size() + f.nativeBytes.size() / 2, 1u << 20);
                    m_nativeVb = m_dev.createBuffer({m_nativeVbCapacity, rhi::BufferUsage::Vertex, true, "gs native transient vertices"});
                }
                m_dev.updateBuffer(*m_nativeVb, f.nativeBytes.data(), f.nativeBytes.size());
            }
            std::lock_guard<std::mutex> sourcesLock(g_drawSourcesMutex); // [gta-recomp] DrawSources
            DrawSources &sources = g_drawSources;
            GsSkipDbg &skipDbg = gsSkipDbg(); // [sa] gsskip (diagnostics)
            (void)grainBlendMode(); // [sa] registers `grainblend` before the first rain frame
            int dbgOrd = 0, dbgNat = 0;
            const bool dbgList = f.cmds.size() > 64u && skipDbg.list.load(std::memory_order_relaxed) && skipDbg.list.exchange(0);
            if (dbgList)
                std::fprintf(stderr, "[gsskip] --- frame %zu cmds ---\n", f.cmds.size());
            for (size_t ci = 0; ci < f.cmds.size(); ++ci)
            {
                const Cmd &c = f.cmds[ci];
                if (!m_motionDraws.empty() && motionEnds(f, c)) // [sa] the frame's 3D is complete: its motion vectors now
                    flushMotion();
                // [gta-recomp] VCS's bloom / trails chains as native passes (nativePost): the commands it took are done
                if (c.type == CmdType::Draw)
                    if (const size_t taken = nativePost(f, ci, logDraws))
                    {
                        uint32_t draws = 0;
                        for (size_t i = ci; i < ci + taken && i < f.cmds.size(); ++i)
                            draws += f.cmds[i].type == CmdType::Draw ? 1u : 0u;
                        sources.postDraws(draws);
                        ci += taken - 1;
                        continue;
                    }
                if (m_replaying && (c.type == CmdType::TexCreate || c.type == CmdType::TexDelete || c.type == CmdType::RtDrop ||
                                    c.type == CmdType::MeshCreate || c.type == CmdType::MeshDelete))
                    continue; // [sa] done when the frame first ran
                switch (c.type)
                {
                case CmdType::TexCreate:
                {
                    const TexCreate &t = f.textures[c.index];
                    if (!m_deferTex.empty()) // [sa] made again: not deleted by the held delete
                        m_deferTex.erase(std::remove(m_deferTex.begin(), m_deferTex.end(), t.key), m_deferTex.end());
                    rhi::TextureDesc d;
                    d.width = t.w;
                    d.height = t.h;
                    d.usage = rhi::UsageSampled;
                    d.name = "gs texture";
                    d.mipLevels = m_anisotropy ? 0u : 1u; // [gta-recomp] anisotropic filtering samples a mip chain
                    const auto createStart = ps2x::hostNow(); // [gta-recomp] tex_create_us / tex_kb
                    if (t.early) // [gta-recomp] made on a helper thread (makeTextureEarly): usually done long before
                    {
                        t.early->done.wait(false);
                        m_textures[t.key] = std::move(t.early->made);
                    }
                    else if (!t.mips.empty()) // [gta-recomp] the chain built on the GS stage: one plain creation (buildMipChain)
                    {
                        const void *levels[16];
                        m_textures[t.key] = m_dev.createTextureLevels(d, levels, mipLevels(t.pixels, t.mips, t.w, t.h, levels));
                    }
                    else
                        m_textures[t.key] = m_dev.createTexture(d, t.pixels.data(), t.w * 4u);
                    ps2perf::add(ps2perf::Counter::TexCreateUs, static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                                                                    ps2x::hostNow() - createStart).count()));
                    ps2perf::add(ps2perf::Counter::TexKBytes,
                                 ((t.early ? t.early->bytes : (t.pixels.size() + t.mips.size()) * 4u) + 1023u) / 1024u);
                    // [gta-recomp] PS2X_HW_DUMP_TEX=<key hex>: write that decoded texture (hw_tex_<key>.ppm, alpha dropped)
                    static const uint64_t dumpTex = std::getenv("PS2X_HW_DUMP_TEX") ? std::strtoull(std::getenv("PS2X_HW_DUMP_TEX"), nullptr, 16) : 0u;
                    static const uint32_t dumpTexSize = std::getenv("PS2X_HW_DUMP_TEX_SIZE") ? std::strtoul(std::getenv("PS2X_HW_DUMP_TEX_SIZE"), nullptr, 0) : 0u; // [sa] every texture of that width
                    // [sa] a texture made on a helper thread has no pixels here (it crashed the dump): PS2X_HW_EARLY_TEXTURES=0 to see it
                    if (((dumpTex && t.key == dumpTex) || (dumpTexSize && t.w == dumpTexSize && t.h == dumpTexSize)) &&
                        t.pixels.size() >= size_t(t.w) * t.h)
                    {
                        char name[64];
                        std::snprintf(name, sizeof(name), "hw_tex_%llx.ppm", static_cast<unsigned long long>(t.key));
                        writePpm(name, reinterpret_cast<const uint8_t *>(t.pixels.data()), t.w, t.h);
                        std::vector<uint32_t> alpha(t.pixels.size());
                        for (size_t i = 0; i < alpha.size(); ++i)
                            alpha[i] = (t.pixels[i] >> 24) * 0x010101u; // alpha as grey
                        std::snprintf(name, sizeof(name), "hw_tex_%llx_alpha.ppm", static_cast<unsigned long long>(t.key));
                        writePpm(name, reinterpret_cast<const uint8_t *>(alpha.data()), t.w, t.h);
                    }
                    break;
                }
                case CmdType::TexDelete:
                {
                    const auto deleteStart = ps2x::hostNow(); // [gta-recomp] tex_create_us: releases too
                    if (m_deferDeletes)
                        m_deferTex.push_back(f.texDeletes[c.index]);
                    else if (!m_motionDraws.empty()) // [sa] a recorded motion draw may still read it (flushMotion releases it)
                    {
                        auto it = m_textures.find(f.texDeletes[c.index]);
                        if (it != m_textures.end())
                        {
                            m_motionKeepTex.push_back(std::move(it->second));
                            m_textures.erase(it);
                        }
                    }
                    else
                        m_textures.erase(f.texDeletes[c.index]);
                    ps2perf::add(ps2perf::Counter::TexCreateUs, static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                                                                    ps2x::hostNow() - deleteStart).count()));
                    break;
                }
                case CmdType::RtDrop:
                    endPass();
                    dropRt(f.rtDrops[c.index]);
                    m_hud.erase(f.rtDrops[c.index]);
                    break;
                case CmdType::RtUpload:
                    hudSceneDraw(f.rtUploads[c.index].fbp);
                    hudlessScene(f.rtUploads[c.index].fbp); // [sa] P3
                    rtUpload(f.rtUploads[c.index]);
                    break;
                case CmdType::Clear:
                    hudSceneDraw(f.clears[c.index].s.fbp);
                    hudlessScene(f.clears[c.index].s.fbp); // [sa] P3
                    clear(f.clears[c.index]);
                    break;
                case CmdType::HudDraw:
                {
                    const DrawCmd &d = f.draws[c.index];
                    sources.hudDraw();
                    if (logDraws)
                    {
                        std::fprintf(stderr, "[draw] (hud layer)\n");
                        logDraw(f, d);
                    }
                    m_shapeOf[d.s.fbp] = m_execWide; // [gta-recomp] the pause menu draws only into the layer
                    HudLayer &layer = m_hud[d.s.fbp];
                    if (layer.stale || layer.closed)
                    {
                        layer.vertices.clear();
                        layer.draws.clear();
                        layer.stale = layer.closed = false;
                    }
                    appendHudDraw(layer, f, d);
                    break;
                }
                case CmdType::DepthFill:
                    depthFill(f.depthFills[c.index], logDraws);
                    break;
                case CmdType::Draw:
                {
                    if (logDraws)
                        logDraw(f, f.draws[c.index]);
                    // [gta-recomp] PS2X_HW_SKIP=<mask> (diagnostics): 1 skips draws that sample a render target (frame
                    // copies, screen effects), 2 skips untextured full-screen draws, 4 skips everything but native draws
                    static const unsigned skip = std::getenv("PS2X_HW_SKIP") ? std::strtoul(std::getenv("PS2X_HW_SKIP"), nullptr, 0) : 0u;
                    const HwState &ds = f.draws[c.index].s;
                    hudOnDraw(ds);
                    hudlessBeforeDraw(f, f.draws[c.index]); // [sa] P3
                    { // [sa] gsskip (diagnostics)
                        const int ord = dbgOrd++;
                        if (dbgList)
                        {
                            std::fprintf(stderr, "[gsskip] #%d ", ord);
                            logDraw(f, f.draws[c.index]);
                        }
                        const int a = skipDbg.a.load(std::memory_order_relaxed);
                        const uint64_t tk = skipDbg.tex.load(std::memory_order_relaxed);
                        if ((a >= 0 && ord >= a && ord < skipDbg.b.load(std::memory_order_relaxed)) || (tk && ds.tme && ds.texKey == tk))
                            break;
                    }
                    if (skip && (((skip & 1u) && ds.texIsRt) || (skip & 4u)))
                        break;
                    // [sa] 16 skips draws that sample render target FBP 210 (SA's screen-effect buffer) into the frame (FBP 70)
                    if ((skip & 16u) && ds.texIsRt && ds.rtFbp == 210u && ds.fbp == 70u)
                        break;
                    // [sa] SA_SUN_CONE=0 (diagnostics): skip the white / alpha-gradient 32x32 PSMT8 cone (alpha tested, GEQUAL without
                    // Z write). It is SA's own 3D arrow marker (the rotating, bobbing objective arrow over a target, here the BMX of
                    // the first mission: "Press Triangle to jump on the bike"), legit geometry, so the default draws it. Hiding it
                    // also hides every objective arrow
                    static const bool sunCone = [] { const char *e = std::getenv("SA_SUN_CONE"); return !(e && e[0] == '0'); }();
                    if (!sunCone && ds.tme && ds.tpsm == 19u && ds.tw == 32u && ds.th == 32u && ds.zte && ds.ztst == 2u && ds.zmsk && ds.abe && ds.ate)
                        break;
                    // [sa] SA's speed blur: the screen-effect buffer (FBP 210, a copy of the frame drawn offset / zoomed by the
                    // speed) blended over the frame with (Cs - Cd) * FIX + Cd, FIX growing with the speed (24 at ~100 km/h). The
                    // colour grade (FIX 0 or Cs-0 adds) and the glare / light smear are other draws and stay.
                    // gsHwSetMotionBlurMode: 0 skips it, 1 as the game, 2 FIX x 3.
                    // [sa] The heat haze (CPostEffects::HeatHazeFX) draws with the same state - FBP 210 into FBP 70, (Cs - Cd) * FIX
                    // + Cd - but as 120 small squares (47 -> 50 px, FIX 40). Matched as the speed blur, Strong tripled its FIX to
                    // ~94 % (hard, shifted squares over the whole picture on hot afternoons) and Off (the default) removed it.
                    // A draw whose first primitive is under 128 GS pixels both ways is the haze and is drawn as the game draws
                    // it (Graphics > Heat haze turns it off). SA_HEAT_HAZE_SPLIT=0: matched as the speed blur, as before.
                    static const bool hazeSplit = sa_env::defaultOn("SA_HEAT_HAZE_SPLIT");
                    const HwState *dsp = &ds;
                    HwState strong;
                    if (ds.tme && ds.texIsRt && ds.rtFbp == 210u && ds.fbp == 70u && ds.abe && ds.ba == 0u && ds.bb == 1u && ds.bc == 2u &&
                        ds.bd == 1u && ds.fix > 0u && hazeSplit && smallSquares(f, f.draws[c.index]))
                        g_blurHazeDraws.fetch_add(1, std::memory_order_relaxed);
                    else if (ds.tme && ds.texIsRt && ds.rtFbp == 210u && ds.fbp == 70u && ds.abe && ds.ba == 0u && ds.bb == 1u && ds.bc == 2u &&
                        ds.bd == 1u && ds.fix > 0u)
                    {
                        const int mode = g_motionBlurMode.load(std::memory_order_relaxed);
                        if (mode == 0)
                        {
                            g_mbConsumed.fetch_add(1, std::memory_order_relaxed);
                            break;
                        }
                        g_mbDrawn.fetch_add(1, std::memory_order_relaxed);
                        if (mode == 2)
                        {
                            strong = ds;
                            strong.fix = static_cast<decltype(strong.fix)>(std::min<unsigned>(128u, static_cast<unsigned>(ds.fix) * 3u));
                            dsp = &strong;
                        }
                    }
                    sources.gsDraw(f, f.draws[c.index]);
                    const bool timed = gpuTimingMarkers();
                    if (timed)
                    {
                        char name[96];
                        std::snprintf(name, sizeof(name), "gs draw fbp %u%s%s tex %llx %ux%u", ds.fbp,
                                      ds.tme ? (ds.texIsRt ? " tex=rt" : " tex") : "", ds.abe ? " blend" : "",
                                      static_cast<unsigned long long>(ds.tme ? ds.texKey : 0u), ds.tw, ds.th);
                        m_dev.pushMarker(name);
                    }
                    // [sa] A draw that reads the target it writes (FBP 210 downsample chain) is several sprites on the GS, the later
                    // ones reading what the earlier wrote; the feedback copy is made once per draw call, so they read the stale
                    // pre-draw image (SA's glare then showed a 2x zoomed copy of the screen's top-left quarter, the "ghost").
                    // One call per sprite (6 vertices) restores that order. SA_FEEDBACK_SPLIT=0: before.
                    static const bool fbSplit = [] { const char *e = std::getenv("SA_FEEDBACK_SPLIT"); return !(e && e[0] == '0'); }();
                    if (fbSplit && ds.tme && ds.texIsRt && ds.rtFbp == ds.fbp && f.draws[c.index].count > 6u &&
                        f.draws[c.index].count % 6u == 0u)
                    {
                        for (uint32_t k = 0; k < f.draws[c.index].count; k += 6u)
                            draw(ds, f.draws[c.index].first + k, 6u, nullptr);
                    }
                    else
                    draw(*dsp, f.draws[c.index].first, f.draws[c.index].count, nullptr);
                    if (timed)
                    {
                        endPass();
                        m_dev.popMarker();
                    }
                    // [gta-recomp] PS2X_HW_DUMP_STEPS=1: while draws are logged, write the target after every draw that
                    // covers the whole screen or reads a render target (where a frame goes black, step by step)
                    static const bool steps = std::getenv("PS2X_HW_DUMP_STEPS") != nullptr;
                    if (steps && logDraws)
                    {
                        const DrawCmd &dc = f.draws[c.index];
                        float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
                        for (uint32_t i = 0; i < dc.count; ++i)
                        {
                            const HwVertex &v = f.vertices[dc.first + i];
                            x0 = std::min(x0, v.x), x1 = std::max(x1, v.x), y0 = std::min(y0, v.y), y1 = std::max(y1, v.y);
                        }
                        const bool full = x0 <= 1.0f && x1 >= 639.0f && y0 <= 1.0f && y1 >= 447.0f;
                        auto it = m_rts.find(ds.fbp);
                        if ((full || ds.texIsRt) && it != m_rts.end())
                        {
                            endPass();
                            static int step = 0;
                            dumpTexture(readable(it->second), "step" + std::to_string(step++) + "_fbp" + std::to_string(ds.fbp));
                        }
                    }
                    break;
                }
                case CmdType::MeshCreate:
                {
                    const MeshCreate &m = f.meshes[c.index];
                    if (!m_deferMesh.empty())
                        m_deferMesh.erase(std::remove(m_deferMesh.begin(), m_deferMesh.end(), m.key), m_deferMesh.end());
                    m_meshes[m.key] = m_dev.createBuffer({m.bytes.size(), rhi::BufferUsage::Vertex, false, "gs native mesh"}, m.bytes.data());
                    break;
                }
                case CmdType::MeshDelete:
                    if (m_deferDeletes)
                        m_deferMesh.push_back(f.meshDeletes[c.index]);
                    else if (!m_motionDraws.empty()) // [sa] see TexDelete
                    {
                        auto it = m_meshes.find(f.meshDeletes[c.index]);
                        if (it != m_meshes.end())
                        {
                            m_motionKeepMesh.push_back(std::move(it->second));
                            m_meshes.erase(it);
                        }
                    }
                    else
                        m_meshes.erase(f.meshDeletes[c.index]);
                    break;
                case CmdType::NativeDraw:
                {
                    const NativeDrawCmd &n0 = f.nativeDraws[c.index];
                    hudlessScene(n0.s.fbp); // [sa] P3: 3D after the snapshot: it is not the finished world
                    // [sa] frame interpolation: the matrix and clip rows between the previous frame's and this one's
                    const NativeDrawCmd *use = &n0;
                    if (ip && ip->prev && ip->alpha < 1.0f && c.index < ip->prev->size() && (*ip->prev)[c.index].has)
                    {
                        m_lerped = n0;
                        const float *p = (*ip->prev)[c.index].c, a = ip->alpha;
                        for (int i = 0; i < 16; ++i)
                        {
                            m_lerped.constants[i] = p[i] + (n0.constants[i] - p[i]) * a;
                            m_lerped.constants[44 + i] = p[16 + i] + (n0.constants[44 + i] - p[16 + i]) * a;
                        }
                        use = &m_lerped;
                    }
                    const NativeDrawCmd &n = *use;
                    if (m_motionOn) // [sa] where this draw was in the picture before (recordMotion)
                        motionPrevOf(n0, n, c.index, ip);
                    if (logDraws)
                        std::fprintf(stderr, "[draw] native kind=%u n=%u mesh=%016llx fbp=%u zbp=%u tme=%u abe=%u fge=%u\n", n.kind, n.drawCount,
                                     (unsigned long long)n.meshKey, n.s.fbp, n.s.zbp, n.s.tme, n.s.abe, n.s.fge);
                    { // [sa] gsskip native A B (diagnostics)
                        const int ord = dbgNat++;
                        if (dbgList)
                            std::fprintf(stderr, "[gsskip] N%d kind=%u n=%u mesh=%016llx zte=%u ztst=%u zmsk=%u abe=%u ate=%u tex=%llx\n", ord, n.kind,
                                         n.drawCount, (unsigned long long)n.meshKey, n.s.zte, n.s.ztst, n.s.zmsk, n.s.abe, n.s.ate,
                                         (unsigned long long)n.s.texKey);
                        const int a = skipDbg.na.load(std::memory_order_relaxed);
                        if (a >= 0 && ord >= a && ord < skipDbg.nb.load(std::memory_order_relaxed))
                            break;
                    }
                    hudSceneDraw(n.s.fbp);
                    ++m_natExec;
                    sources.nativeDraw(n.drawCount, n.kind);
                    const bool timed = gpuTimingMarkers();
                    if (timed)
                    {
                        char name[96];
                        std::snprintf(name, sizeof(name), "native kind %u fbp %u%s%s%s", n.kind, n.s.fbp, n.s.tme ? " tex" : "",
                                      n.s.abe ? " blend" : "", n.s.zte ? "" : " noz");
                        m_dev.pushMarker(name);
                    }
                    draw(n.s, 0, n.drawCount, &n);
                    if (timed)
                    {
                        endPass();
                        m_dev.popMarker();
                    }
                    break;
                }
                }
            }
            flushMotion(); // [sa] (nothing recorded: nothing)
            endMotionFrame();
            sources.endFrame();
            endPass();
            m_curFrame = nullptr;
            m_dev.popMarker();
            m_replaying = false;
        }

        void composeDisplay(const Frame &f)
        {
            m_hlShown = false; // [sa] P3
            m_displayW = f.displayW;
            m_displayH = f.displayH;
            uint32_t w = m_displayW * m_scale, h = m_displayH * m_scale;
            // [gta-recomp] native HUD layer: the picture at the output size (its aspect), the HUD drawn over it there
            const HudLayer *layer = nullptr;
            // [sa] a frame sized by setFrameSize (the native frame, or an integer scale widened for widescreen) without the HUD
            // layer, drawn below the window's resolution (gsHwSetRenderPercent < 100) or with an upscaler on
            // (gsHwSetDisplayAtFrameSize): the display keeps the frame's own size and the presenter enlarges it (its upscaler,
            // docs/UPSCALING.md) instead of the bilinear blit here
            const bool atRenderSize = m_frameScale.x > 0.0f && !g_hudLayer.load(std::memory_order_relaxed) &&
                                      (g_renderPct.load(std::memory_order_relaxed) < 100 ||
                                       g_displayAtFrame.load(std::memory_order_relaxed));
            if (atRenderSize && w && h)
            {
                auto rt = m_rts.find(f.displayFbp);
                if (f.displayFromRt && rt != m_rts.end())
                {
                    w = static_cast<uint32_t>(std::lround(m_displayW * rt->second.scale.x));
                    h = static_cast<uint32_t>(std::lround(m_displayH * rt->second.scale.y));
                }
            }
            else if ((g_hudLayer.load(std::memory_order_relaxed) || m_frameScale.x > 0.0f) && w && h)
            {
                uint32_t ow = g_outputW.load(std::memory_order_relaxed), oh = g_outputH.load(std::memory_order_relaxed);
                // PS2X_HW_OUTPUT=WxH (testing): the output size of a full-screen window whatever the window
                static const std::pair<uint32_t, uint32_t> forced = [] {
                    unsigned fw = 0, fh = 0;
                    if (const char *e = std::getenv("PS2X_HW_OUTPUT"))
                        if (std::sscanf(e, "%ux%u", &fw, &fh) != 2)
                            fw = fh = 0;
                    return std::pair<uint32_t, uint32_t>(fw, fh);
                }();
                if (forced.first && forced.second)
                {
                    ow = forced.first;
                    oh = forced.second;
                }
                if (ow >= 64u && oh >= 64u && ow <= 8192u && oh <= 8192u)
                {
                    // never below the render targets' resolution (a small window; screenshots are taken larger)
                    const double up = std::max(1.0, static_cast<double>(h) / oh);
                    w = static_cast<uint32_t>(std::lround(ow * up));
                    h = static_cast<uint32_t>(std::lround(oh * up));
                }
                auto it = m_hud.find(f.displayFbp);
                if (f.displayFromRt && it != m_hud.end() && !it->second.stale && !it->second.draws.empty())
                    layer = &it->second;
                static const bool rtLog = std::getenv("PS2X_HW_RT_LOG") != nullptr; // [gta-recomp] the targets, every 5 s
                static auto rtLast = ps2x::hostNow();
                if (rtLog && ps2x::hostNow() - rtLast > std::chrono::seconds(5))
                {
                    rtLast = ps2x::hostNow();
                    for (const auto &[fbp, rt] : m_rts)
                    {
                        const TargetRole *role = targetRole(fbp, 0u);
                        std::fprintf(stderr, "[gs-hw] target fbp %u: %ux%u PS2 pixels, %ux%u texels (scale %.2f x %.2f, %u samples)%s%s\n", fbp,
                                     rt.w, rt.h, rt.color ? rt.color->desc().width : 0u, rt.color ? rt.color->desc().height : 0u, rt.scale.x,
                                     rt.scale.y, rt.samples, role ? " - " : "", role ? role->name : "");
                    }
                }
                static const bool log = std::getenv("PS2X_HW_HUD_LOG") != nullptr; // the layers, every 2 s
                static auto last = ps2x::hostNow();
                if (log && ps2x::hostNow() - last > std::chrono::seconds(2))
                {
                    last = ps2x::hostNow();
                    std::string s;
                    for (const auto &[fbp, l] : m_hud)
                        s += " " + std::to_string(fbp) + (l.stale ? "(stale," : "(") + std::to_string(l.draws.size()) + " draws)";
                    std::fprintf(stderr, "[gs-hw] hud layer: display fbp %u at %u,%u fromRt %d, output %ux%u, layers:%s\n", f.displayFbp,
                                 f.displayX, f.displayY, f.displayFromRt ? 1 : 0, w, h, s.c_str());
                }
            }
            if (!w || !h)
                return;
            if (!m_display || m_display->desc().width != w || m_display->desc().height != h)
            {
                endPass();
                m_display = m_dev.createTexture({w, h, rhi::Format::RGBA8, rhi::UsageRenderTarget | rhi::UsageSampled, "gs display"});
            }
            auto it = m_rts.find(f.displayFbp);
            if (f.displayFromRt && it != m_rts.end())
            {
                // the PS2 frame buffer's alpha is not shown: written as 1
                Rt &rt = it->second;
                rhi::Texture &shown = readable(rt);
                const float tw = static_cast<float>(shown.desc().width), th = static_cast<float>(shown.desc().height);
                const Scale rs = rt.scale;
                const float x0 = f.displayX * rs.x, y0 = f.displayY * rs.y;
                const float sw = m_displayW * rs.x, sh = m_displayH * rs.y;
                const bool scaled = std::fabs(w - sw) > 0.5f || std::fabs(h - sh) > 0.5f;
                if (dualWorld(f, rt, x0, y0, sw, sh)) // [gta-recomp] composited into the target: read it again
                {
                    rhi::Texture &again = readable(rt);
                    blit(again, {x0 / tw, y0 / th, (x0 + sw) / tw, (y0 + sh) / th}, *m_display, 0, 0, w, h, scaled, true);
                }
                else
                {
                    blit(shown, {x0 / tw, y0 / th, (x0 + sw) / tw, (y0 + sh) / th}, *m_display, 0, 0, w, h, scaled, true);
                    // [sa] P3: the same region of the picture as it was before the HUD (gsHwSetHudless)
                    // [sa] M1: the snapshot may be smaller than the shown buffer (4:3: the scene target is 1280x896 texels, the buffer it is
                    // copied into 2048x4096): it holds the shown region at the same origin, so the region is cut from it by its own size
                    const float hw = m_hlTex ? static_cast<float>(m_hlTex->desc().width) : 0.0f, hh = m_hlTex ? static_cast<float>(m_hlTex->desc().height) : 0.0f;
                    if (g_hudless.load(std::memory_order_relaxed) && m_hlValid && m_hlFbp == f.displayFbp && m_hlTex && !scaled && !layer &&
                        f.had3d && x0 + sw <= hw + 0.5f && y0 + sh <= hh + 0.5f)
                    {
                        if (!m_hlDisplay || m_hlDisplay->desc().width != w || m_hlDisplay->desc().height != h)
                        {
                            endPass();
                            m_hlDisplay = m_dev.createTexture({w, h, rhi::Format::RGBA8, rhi::UsageRenderTarget | rhi::UsageSampled, "gs display hudless"});
                        }
                        if (m_hlDisplay)
                        {
                            blit(*m_hlTex, {x0 / hw, y0 / hh, (x0 + sw) / hw, (y0 + sh) / hh}, *m_hlDisplay, 0, 0, w, h, false, true);
                            m_hlShown = true;
                        }
                    }
                }
                if (layer)
                    drawHudLayer(*layer, f.displayX, f.displayY);
                if (m_motionOn) // [sa] the temporal upscaler's inputs for this picture (gsHwMotionFrame)
                    publishMotion(static_cast<uint32_t>(std::lround(x0)), static_cast<uint32_t>(std::lround(y0)), w, h,
                                  scaled || layer);
                else
                    g_motionFrameValid = false;
            }
            else if (!f.cpuDisplay.empty())
            {
                g_motionFrameValid = false; // [sa] no motion inputs for this picture
                static int logged = 0; // [gta-recomp] normal for uploaded images (loading screens), suspicious in play
                if (logged < 50 && f.had3d)
                {
                    ++logged;
                    std::fprintf(stderr, "[gs-hw] 3D frame displayed from CPU VRAM: fbp=%u fromRt=%d; targets:%s\n", f.displayFbp,
                                 f.displayFromRt ? 1 : 0, describeTargets().c_str());
                }
                auto tmp = m_dev.createTexture({f.cpuDisplayW, f.cpuDisplayH, rhi::Format::RGBA8, rhi::UsageSampled, "gs cpu display"},
                                               f.cpuDisplay.data(), f.cpuDisplayW * 4u);
                if (tmp)
                    blit(*tmp, {0.0f, 0.0f, 1.0f, 1.0f}, *m_display, 0, 0, w, h, true, true);
            }
            else
            {
                // [gta-recomp] nothing to show: a black frame. Logged - a candidate for the black-flash bug
                g_motionFrameValid = false; // [sa]
                static int logged = 0;
                if (logged < 50)
                {
                    ++logged;
                    std::fprintf(stderr, "[gs-hw] display filled black: fbp=%u fromRt=%d %ux%u at %u,%u; targets:%s\n", f.displayFbp,
                                 f.displayFromRt ? 1 : 0, f.displayW, f.displayH, f.displayX, f.displayY, describeTargets().c_str());
                }
                fill(m_display.get(), nullptr, 0, 0, w, h, {0.0f, 0.0f, 0.0f, 1.0f}, 0.0f);
            }
            // [gta-recomp] dual world: the crossing's fade, over the picture and its HUD
            if (const float fade = g_dwFade.load(std::memory_order_relaxed); fade > 0.002f && m_dwFade)
            {
                endPass();
                bindPass(m_display.get(), nullptr);
                m_dev.setScissor(0, 0, static_cast<int>(w), static_cast<int>(h));
                QuadConstants q{};
                q.rect[0] = -1.0f; q.rect[1] = 1.0f; q.rect[2] = 1.0f; q.rect[3] = -1.0f;
                q.color[3] = fade;
                m_dev.setPipeline(*m_dwFade);
                m_dev.updateBuffer(*m_quadCb, &q, sizeof(q));
                m_dev.setConstants(0, *m_quadCb);
                m_dev.draw(4);
            }
            endPass();
        }

        // F12 / PS2X_HW_DUMP: render targets and the display as PPM files.
        void dump()
        {
            endPass();
            std::vector<uint8_t> px;
            for (auto &[fbp, rt] : m_rts)
                dumpTexture(readable(rt), "rt_" + std::to_string(fbp));
            if (m_display)
                dumpTexture(*m_display, "display");
        }

        std::string describeTargets() const
        {
            std::string s;
            for (const auto &[fbp, rt] : m_rts)
                s += " " + std::to_string(fbp) + "(" + std::to_string(rt.w) + "x" + std::to_string(rt.h) + ")";
            return s;
        }

    private:
        // [gta-recomp] target pixels per PS2 pixel: the integer internal scale, or for the picture's own targets in the
        // native frame the window's size over 640x448 (setFrameSize)
        struct Scale
        {
            float x = 1.0f, y = 1.0f;
            bool operator==(const Scale &o) const { return x == o.x && y == o.y; }
            bool operator!=(const Scale &o) const { return !(*this == o); }
        };
        struct Rt
        {
            std::unique_ptr<rhi::Texture> color;
            uint32_t w = 0, h = 0; // PS2 pixels
            Scale scale;
            uint32_t samples = 1;                    // [gta-recomp] MSAA (GSHwOptions::msaa)
            std::unique_ptr<rhi::Texture> resolved;  // multisampled: what reads see (readable)
            bool dirty = false;                      // multisampled: drawn since the last resolve
            uint32_t extW = 0, extH = 0;             // [gta-recomp] texels written so far from (0, 0) (passArea)
        };
        struct Depth
        {
            std::unique_ptr<rhi::Texture> tex;
            uint32_t w = 0, h = 0; // PS2 pixels
            Scale scale;
            uint32_t samples = 1; // [gta-recomp]
        };

        // ---- [sa] motion vectors and jitter for a temporal upscaler / frame generator (gsHwSetMotion, docs/UPSCALING.md) -------
        // execute() records each native draw that writes the frame target's depth (recordMotion, from draw(), with where it was
        // before: motionPrevOf); flushMotion draws them again into the motion target once the frame's 3D is complete (before a
        // draw reads the frame, a depth fill, the end of the frame); composeDisplay hands the shown part over (publishMotion).
        // Off (gsHwSetMotion(0), the default): beginMotionFrame clears two flags and nothing else here runs.
        void beginMotionFrame(const ExecInterp *ip)
        {
            const int flags = g_motionFlags.load(std::memory_order_relaxed);
            m_motionOn = (flags & GsHwMotionVectors) != 0;
            m_jitterOn = (flags & GsHwMotionJitter) != 0;
            m_motionNext.set = false;
            m_motionDrawn = m_motionCamDone = false;
            m_motionCamSet = false;
            if (!m_motionOn && !m_jitterOn)
            {
                if (m_mvTex) // switched off: the targets go
                {
                    m_mvTex.reset(), m_mvDepth.reset(), m_mvOut.reset(), m_mvDepthOut.reset();
                    g_motionFrameValid = false;
                }
                m_jitterPx[0] = m_jitterPx[1] = 0.0f;
                return;
            }
            m_motionDraws.clear();
            m_motionFbpCount.clear();
            m_motionDepth = nullptr;
            m_motionHaveCam = ip && ip->haveCam;
            if (m_motionHaveCam)
                std::memcpy(m_motionCamInv, ip->camInv, sizeof(m_motionCamInv));
            m_motionCut = !ip || ip->cut;
            if (m_jitterOn)
            {
                // Halton (2, 3) over `phases` frames, centred: -0.5 .. 0.5 target pixels
                const uint32_t phases = static_cast<uint32_t>(std::max(1, g_jitterPhases.load(std::memory_order_relaxed)));
                const uint32_t k = (m_jitterIndex++ % phases) + 1u;
                m_jitterPx[0] = sa_util::halton(k, 2u) - 0.5f;
                m_jitterPx[1] = sa_util::halton(k, 3u) - 0.5f;
                g_motionCounters.phases = phases;
            }
            else
                m_jitterPx[0] = m_jitterPx[1] = 0.0f;
            g_motionCounters.jitterX = m_jitterPx[0], g_motionCounters.jitterY = m_jitterPx[1];
        }

        void endMotionFrame()
        {
            if (!m_motionOn && !m_jitterOn)
                return;
            // the target the most depth-writing native draws went to is next frame's (the reflection map's draws go elsewhere)
            uint32_t best = 0;
            for (const auto &[fbp, n] : m_motionFbpCount)
                if (n > best)
                    best = n, m_motionFbp = fbp;
            if (m_motionOn)
                ++g_motionCounters.frames;
            g_motionCounters.cuts += m_motionCut ? 1u : 0u;
            g_motionCounters.fbp = m_motionFbp;
        }

        // where native draw `index` (n0 as recorded, n as drawn: lerped by the frame interpolation) was in the picture before
        void motionPrevOf(const NativeDrawCmd &n0, const NativeDrawCmd &n, uint32_t index, const ExecInterp *ip)
        {
            MotionNext &m = m_motionNext;
            m.set = true;
            m.lerped = &n != &n0;
            if (m.lerped)
            {
                std::memcpy(m.cur, n.constants, 16 * sizeof(float));
                std::memcpy(m.cur + 16, n.constants + 44, 16 * sizeof(float));
            }
            const bool paired = ip && ip->prev && index < ip->prev->size() && (*ip->prev)[index].has;
            if (paired)
            {
                // the paired draw of the previous frame; a replay of the held frame: the alpha it was shown at last
                const float *p = (*ip->prev)[index].c;
                if (ip->replay && ip->before < 1.0f)
                    for (int i = 0; i < 16; ++i)
                        m.prev[i] = p[i] + (n0.constants[i] - p[i]) * ip->before;
                else
                    std::memcpy(m.prev, p, sizeof(m.prev));
                m.from = 0;
            }
            else if (m_motionHaveCam && !(ip && ip->replay))
            {
                // no pair (new in view, a mod's lit model): the camera's motion only, prev = camD^-1 * M (column by column)
                for (int c = 0; c < 4; ++c)
                    for (int r = 0; r < 4; ++r)
                    {
                        float v = 0.0f;
                        for (int k = 0; k < 4; ++k)
                            v += m_motionCamInv[k * 4 + r] * n.constants[c * 4 + k];
                        m.prev[c * 4 + r] = v;
                    }
                m.from = 1;
            }
            else
            {
                std::memcpy(m.prev, n.constants, sizeof(m.prev));
                m.from = 2;
            }
        }

        void recordMotion(const HwState &s, const NativeDrawCmd &n, const DrawConstants &c, rhi::Texture *tex, rhi::Sampler *sampler,
                          rhi::Buffer *vertices, uint32_t vertexOffset, uint32_t count, int x0, int y0, int x1, int y1, Rt &rt,
                          Depth &depth)
        {
            ++m_motionFbpCount[s.fbp];
            if (!m_motionOn)
                return;
            if (s.fbp != m_motionFbp)
            {
                ++g_motionCounters.skippedFbp;
                return;
            }
            if (rt.samples > 1u || depth.samples > 1u)
            {
                g_motionCounters.why = "the motion vectors need multisampling (MSAA) off";
                return;
            }
            if (m_motionDepth && m_motionDepth != &depth)
                return; // another depth buffer than the frame's first: not this picture's
            m_motionDepth = &depth;
            std::memcpy(m_motionNat31, n.constants + 124, sizeof(m_motionNat31));
            m_motionDraws.emplace_back();
            MotionDraw &d = m_motionDraws.back();
            d.n = &n;
            d.mode = s.mode;
            d.from = m_motionNext.from;
            d.lerped = m_motionNext.lerped;
            std::memcpy(d.prev, m_motionNext.prev, sizeof(d.prev));
            if (d.lerped)
                std::memcpy(d.cur, m_motionNext.cur, sizeof(d.cur));
            d.c = c;
            d.c.linearIipFgeAte[3] = (s.ate && s.atst != 1u) ? 1 : 0; // its alpha test (the passing pixels write the depth)
            d.c.atstArefAfailRt[2] = 0;
            d.tex = tex;
            d.sampler = sampler;
            d.vertices = vertices;
            d.vertexOffset = vertexOffset;
            d.count = count;
            d.sc[0] = x0, d.sc[1] = y0, d.sc[2] = x1, d.sc[3] = y1;
            ++g_motionCounters.draws;
            ++(d.from == 0 ? g_motionCounters.paired : d.from == 1 ? g_motionCounters.camera : g_motionCounters.none);
        }

        // the command ends the frame's 3D for the motion target: it reads the frame, fills its depth or drops it
        bool motionEnds(const Frame &f, const Cmd &c) const
        {
            switch (c.type)
            {
            case CmdType::Draw:
            case CmdType::HudDraw:
            {
                const HwState &s = f.draws[c.index].s;
                return s.tme && s.texIsRt && s.rtFbp == m_motionFbp;
            }
            case CmdType::DepthFill: return m_motionDraws.front().n->s.zbp == f.depthFills[c.index].zbp;
            case CmdType::RtDrop: return f.rtDrops[c.index] == m_motionFbp;
            default: return false;
            }
        }

        bool ensureMotionPipelines()
        {
            if (m_motionPipe[0])
                return true;
            if (m_motionPipesFailed)
                return false;
            const render::GsShaders &sh = shaderSet();
            if (!sh.motionPS.size || !sh.motionCameraPS.size || !sh.worldMotionVS.size)
            {
                m_motionPipesFailed = true;
                g_motionCounters.why = "this build has no motion-vector shaders";
                return false;
            }
            const uint8_t modes[3] = {3, 4, 5};
            for (int i = 0; i < 3; ++i)
            {
                rhi::PipelineDesc d;
                d.pixel = sh.motionPS;
                drawLayout(d, sh, modes[i], true);
                d.depth = {true, false, rhi::Compare::GreaterEqual};
                d.scissor = true;
                d.name = "gs motion";
                m_motionPipe[i] = m_dev.createPipeline(d);
            }
            rhi::PipelineDesc q;
            q.vertex = sh.quadVS;
            q.topology = rhi::Topology::TriangleStrip;
            q.pixel = sh.motionCameraPS;
            q.name = "gs motion camera";
            m_motionCamPipe = m_dev.createPipeline(q);
            q.pixel = sh.motionViewPS;
            q.name = "gs motion view";
            m_motionViewPipe = m_dev.createPipeline(q);
            m_motionCb = m_dev.createBuffer({20u * sizeof(float), rhi::BufferUsage::Constant, true, "gs motion constants"});
            m_motionCamCb = m_dev.createBuffer({24u * sizeof(float), rhi::BufferUsage::Constant, true, "gs motion camera"});
            if (!m_motionPipe[0] || !m_motionPipe[1] || !m_motionPipe[2] || !m_motionCamPipe || !m_motionViewPipe || !m_motionCb ||
                !m_motionCamCb)
            {
                m_motionPipe[0].reset();
                m_motionPipesFailed = true;
                g_motionCounters.why = "the motion-vector pipelines could not be made";
                return false;
            }
            return true;
        }

        // [sa] The camera of a native draw (DLSS's near / far / field of view): its GS window matrix S = M * p (columns
        // n[0..3], rows x, y, z, w) is viewport * projection * view * world. S.w is the camera depth zc; the x / y rows are
        // fx * camera-x + cx * zc (and y), so fx = |X - cx W| / |W| over the 3x3 part (the world's scale cancels); the z row is
        // a * zc + b, and the depth written is zscale * S.z / S.w (nativePosition): 1 at zc = b / (1 / zscale - a), 0 at -b / a.
        // The fields of view over the shown frame (displayW x displayH PS2 pixels). False for a matrix that is not a perspective.
        bool motionCamera(const float *n, float &nearZ, float &farZ, float &fovX, float &fovY) const
        {
            const auto row = [&](int r, float o[4]) {
                for (int c = 0; c < 4; ++c)
                    o[c] = n[c * 4 + r];
            };
            float X[4], Y[4], Z[4], W[4];
            row(0, X), row(1, Y), row(2, Z), row(3, W);
            const double ww = double(W[0]) * W[0] + double(W[1]) * W[1] + double(W[2]) * W[2];
            const float zscale = n[31 * 4 + 2];
            if (ww < 1e-12 || zscale <= 0.0f || !m_curFrame || !m_curFrame->displayW || !m_curFrame->displayH)
                return false;
            const auto focal = [&](const float R[4]) {
                const double c = (double(R[0]) * W[0] + double(R[1]) * W[1] + double(R[2]) * W[2]) / ww;
                const double a = R[0] - c * W[0], b = R[1] - c * W[1], d = R[2] - c * W[2];
                return std::sqrt((a * a + b * b + d * d) / ww);
            };
            const double fx = focal(X), fy = focal(Y);
            const double a = (double(Z[0]) * W[0] + double(Z[1]) * W[1] + double(Z[2]) * W[2]) / ww;
            const double b = Z[3] - a * W[3];
            if (fx <= 0.0 || fy <= 0.0 || std::abs(1.0 / zscale - a) < 1e-12)
                return false;
            nearZ = float(b / (1.0 / zscale - a));
            farZ = a != 0.0 ? float(-b / a) : 1e9f;
            constexpr double kDeg = 57.29577951308232;
            fovX = float(2.0 * std::atan(0.5 * m_curFrame->displayW / fx) * kDeg);
            fovY = float(2.0 * std::atan(0.5 * m_curFrame->displayH / fy) * kDeg);
            return nearZ > 0.0f && farZ > nearZ && fovY > 1.0f && fovY < 179.0f;
        }

        // the recorded draws into the motion target (and, first in the frame, every pixel's camera motion from the depth)
        void flushMotion()
        {
            if (m_motionDraws.empty())
                return;
            if (!m_motionCamSet) // [sa] the frame's camera, from its first native draw (motionCamera)
            {
                MotionCounters &mc = g_motionCounters;
                m_motionCamSet = true;
                mc.haveCamera = motionCamera(m_motionDraws.front().n->constants, mc.camNear, mc.camFar, mc.camFovX, mc.camFovY);
            }
            auto it = m_rts.find(m_motionFbp);
            if (!m_motionDepth || !m_motionDepth->tex || it == m_rts.end() || !it->second.color || !ensureMotionPipelines())
            {
                m_motionDraws.clear();
                m_motionKeepTex.clear(), m_motionKeepMesh.clear();
                return;
            }
            Rt &rt = it->second;
            endPass();
            const rhi::TextureDesc &cd = rt.color->desc();
            const rhi::TextureDesc &dd = m_motionDepth->tex->desc();
            // the picture's rows of the (tall) target: the shown part (the display region's bottom), not the GS's 2048
            const uint32_t rows = m_curFrame ? std::max<uint32_t>(448u, m_curFrame->displayY + m_curFrame->displayH) : 448u;
            const uint32_t W = std::min(cd.width, dd.width), H = std::min({cd.height, dd.height, px(static_cast<float>(rows), rt.scale.y)});
            if (!m_mvTex || m_mvTex->desc().width != W || m_mvTex->desc().height != H)
            {
                m_mvTex = m_dev.createTexture({W, H, rhi::Format::RG16F, rhi::UsageRenderTarget | rhi::UsageSampled, "gs motion vectors"});
                m_mvDepth = m_dev.createTexture({W, H, rhi::Format::D32F, rhi::UsageDepth | rhi::UsageSampled, "gs motion depth"});
                m_motionReset = true;
                if (!m_mvTex || !m_mvDepth)
                {
                    m_mvTex.reset(), m_mvDepth.reset();
                    m_motionDraws.clear();
                    return;
                }
            }
            m_dev.copyTexture(*m_mvDepth, 0, 0, *m_motionDepth->tex, 0, 0, W, H);
            const int stats = g_motionStatsAsk.load(std::memory_order_relaxed);
            if (!m_motionCamDone)
            {
                rhi::PassDesc p;
                p.color = m_mvTex.get();
                p.name = "gs motion camera";
                m_dev.beginPass(p);
                QuadConstants q{};
                q.rect[0] = -1.0f, q.rect[1] = 1.0f, q.rect[2] = 1.0f, q.rect[3] = -1.0f;
                q.uvRect[2] = q.uvRect[3] = 1.0f;
                m_dev.updateBuffer(*m_quadCb, &q, sizeof(q));
                float cam[24] = {};
                std::memcpy(cam, m_motionCamInv, sizeof(m_motionCamInv));
                const float o = pixelCentreOffset();
                cam[16] = rt.scale.x, cam[17] = rt.scale.y, cam[18] = m_motionNat31[0] - o, cam[19] = m_motionNat31[1] - o;
                cam[20] = m_motionNat31[2] != 0.0f ? 1.0f / m_motionNat31[2] : 0.0f;
                cam[21] = stats == 1 ? 2.0f : (m_motionHaveCam && !m_motionCut) ? 1.0f : 0.0f;
                m_dev.updateBuffer(*m_motionCamCb, cam, sizeof(cam));
                m_dev.setPipeline(*m_motionCamPipe);
                m_dev.setConstants(0, *m_quadCb);
                m_dev.setConstants(1, *m_motionCamCb);
                m_dev.setTexture(0, m_mvDepth.get(), m_point.get());
                m_dev.draw(4);
                m_dev.setTexture(0, nullptr, nullptr);
                m_dev.endPass();
                m_motionCamDone = true;
            }
            {
                rhi::PassDesc p;
                p.color = m_mvTex.get();
                p.depth = m_motionDepth->tex.get();
                p.name = "gs motion objects";
                m_dev.beginPass(p);
                // a depth offset towards the camera: the depth is the colour draw's, the rasteriser's rounding of it in a target of
                // another height need not be (SA_MV_ZBIAS, 1e-7 units of the 0..1 depth; default 10)
                static const float zbias = static_cast<float>(sa_env::intClamped("SA_MV_ZBIAS", 10, 0, 100000)) * 1e-7f;
                const float yk = static_cast<float>(cd.height) / static_cast<float>(H);
                std::vector<float> &tmp = m_motionTmp;
                tmp.resize(128);
                for (const MotionDraw &d : m_motionDraws)
                {
                    m_dev.setPipeline(*m_motionPipe[d.mode == 4 ? 1 : d.mode == 5 ? 2 : 0]);
                    const int x0 = std::min<int>(d.sc[0], int(W)), y0 = std::min<int>(d.sc[1], int(H));
                    const int x1 = std::min<int>(d.sc[2], int(W)), y1 = std::min<int>(d.sc[3], int(H));
                    if (x1 <= x0 || y1 <= y0)
                        continue;
                    m_dev.setScissor(x0, y0, x1 - x0, y1 - y0);
                    DrawConstants mc = d.c; // the same PS2 pixel -> texel mapping in a target H rows tall
                    mc.targetRtFix[1] = d.c.targetRtFix[1] / yk;
                    mc.jitter[1] = d.c.jitter[1] * yk;
                    updateConstants(*m_drawCb, &mc, sizeof(mc), m_drawCbLast, 0);
                    const float *nat = d.n->constants;
                    if (d.lerped)
                    {
                        std::memcpy(tmp.data(), d.n->constants, 128 * sizeof(float));
                        std::memcpy(tmp.data(), d.cur, 16 * sizeof(float));
                        std::memcpy(tmp.data() + 44, d.cur + 16, 16 * sizeof(float));
                        nat = tmp.data();
                    }
                    updateConstants(*m_worldCb, nat, 128 * sizeof(float), m_worldCbLast, 1);
                    float mcb[20];
                    std::memcpy(mcb, d.prev, sizeof(d.prev));
                    mcb[16] = rt.scale.x, mcb[17] = rt.scale.y, mcb[18] = zbias, mcb[19] = d.from == 2 ? 1.0f : 0.0f;
                    m_dev.updateBuffer(*m_motionCb, mcb, sizeof(mcb));
                    m_dev.setConstants(0, *m_drawCb);
                    m_dev.setConstants(1, *m_worldCb);
                    m_dev.setConstants(2, *m_motionCb);
                    m_dev.setTexture(0, d.tex, d.sampler);
                    m_dev.setVertexBuffer(*d.vertices, d.vertexOffset);
                    m_dev.draw(d.count, 0);
                }
                m_dev.setTexture(0, nullptr, nullptr);
                m_dev.endPass();
            }
            ++g_motionCounters.passes;
            g_motionCounters.width = W, g_motionCounters.height = H;
            m_motionW = W, m_motionH = H;
            m_motionDraws.clear();
            m_motionKeepTex.clear(), m_motionKeepMesh.clear();
            m_motionDrawn = true;
            if (stats == 1)
                readMotionStats(W, H);
        }

        // gsHwMotionStats: the motion target read back (the camera pass wrote 30000 where no native draw would): moving share,
        // mean / largest length, the share native draws wrote
        void readMotionStats(uint32_t W, uint32_t H)
        {
            std::vector<uint16_t> px(size_t(W) * H * 2u);
            if (!m_dev.readTexture(*m_mvTex, 0, 0, W, H, px.data(), W * 4u))
                return;
            uint64_t moving = 0, object = 0, n = 0;
            double sum = 0.0, mx = 0.0;
            for (size_t i = 0; i < size_t(W) * H; ++i)
            {
                const float x = sa_util::halfToFloat(px[i * 2]), y = sa_util::halfToFloat(px[i * 2 + 1]);
                ++n;
                if (x > 29999.0f)
                    continue; // no native draw here: the camera pass's marker
                ++object;
                const double l = std::sqrt(double(x) * x + double(y) * y);
                sum += l;
                mx = std::max(mx, l);
                moving += l > 0.05 ? 1u : 0u;
            }
            MotionCounters &m = g_motionCounters;
            m.objectPct = n ? 100.0 * double(object) / double(n) : 0.0;
            m.movingPct = object ? 100.0 * double(moving) / double(object) : 0.0;
            m.meanPx = object ? sum / double(object) : 0.0;
            m.maxPx = mx;
            g_motionStatsAsk.store(2, std::memory_order_relaxed);
            m_motionReset = true; // this frame's camera motion is the marker: no history from it
        }

        // composeDisplay: the shown region (x0, y0, w x h texels of the target the picture came from) of the motion target and
        // its depth, copied to the display's size for the upscaler (gsHwMotionFrame); `upscale mv`: drawn instead of the picture
        void publishMotion(uint32_t x0, uint32_t y0, uint32_t w, uint32_t h, bool scaled)
        {
            if (!m_motionOn || !m_motionDrawn || scaled || !m_mvTex || x0 + w > m_motionW || y0 + h > m_motionH || !m_display)
            {
                if (m_motionOn && m_motionDrawn && !m_motionRegionLogged)
                {
                    m_motionRegionLogged = true;
                    std::fprintf(stderr, "[gs-hw] motion vectors: the shown region %u,%u %ux%u (scaled %d) is not inside the motion target "
                                         "%ux%u: none handed over\n", x0, y0, w, h, scaled ? 1 : 0, m_motionW, m_motionH);
                }
                g_motionFrameValid = false;
                return;
            }
            endPass();
            if (!m_mvOut || m_mvOut->desc().width != w || m_mvOut->desc().height != h)
            {
                m_mvOut = m_dev.createTexture({w, h, rhi::Format::RG16F, rhi::UsageRenderTarget | rhi::UsageSampled, "gs motion shown"});
                m_mvDepthOut = m_dev.createTexture({w, h, rhi::Format::D32F, rhi::UsageDepth | rhi::UsageSampled, "gs motion depth shown"});
                m_motionReset = true;
                if (!m_mvOut || !m_mvDepthOut)
                {
                    m_mvOut.reset(), m_mvDepthOut.reset();
                    g_motionFrameValid = false;
                    return;
                }
            }
            m_dev.copyTexture(*m_mvOut, 0, 0, *m_mvTex, x0, y0, w, h);
            m_dev.copyTexture(*m_mvDepthOut, 0, 0, *m_mvDepth, x0, y0, w, h);
            GsHwMotionFrame &o = g_motionFrame;
            o.color = m_display.get();
            o.motion = m_mvOut.get();
            o.depth = m_mvDepthOut.get();
            o.width = w, o.height = h;
            o.jitterX = m_jitterPx[0], o.jitterY = m_jitterPx[1];
            o.reset = m_motionReset || m_motionCut;
            o.serial = ++m_motionSerial;
            o.hudless = m_hlShown ? m_hlDisplay.get() : nullptr; // [sa] P3
            if (m_hlShown)
                g_hudlessShown.fetch_add(1, std::memory_order_relaxed);
            const MotionCounters &mc = g_motionCounters; // [sa] motionCamera
            o.haveCamera = mc.haveCamera;
            o.nearPlane = mc.camNear, o.farPlane = mc.camFar, o.fovX = mc.camFovX, o.fovY = mc.camFovY;
            m_motionReset = false;
            g_motionFrameValid = true;
            ++g_motionCounters.published;
            if (const int view = g_motionView.load(std::memory_order_relaxed); view > 0 && m_motionViewPipe)
            {
                bindPass(m_display.get(), nullptr);
                m_dev.setScissor(0, 0, static_cast<int>(w), static_cast<int>(h));
                QuadConstants q{};
                ndcRect(0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), static_cast<float>(m_display->desc().width),
                        static_cast<float>(m_display->desc().height), q.rect);
                q.uvRect[2] = q.uvRect[3] = 1.0f;
                q.params[0] = g_motionViewPx.load(std::memory_order_relaxed);
                q.params[1] = view == 2 ? 1.0f : 0.0f;
                m_dev.updateBuffer(*m_quadCb, &q, sizeof(q));
                m_dev.setPipeline(*m_motionViewPipe);
                m_dev.setConstants(0, *m_quadCb);
                m_dev.setTexture(0, m_mvOut.get(), m_point.get());
                m_dev.draw(4);
                m_dev.setTexture(0, nullptr, nullptr);
                endPass();
            }
        }


        // the picture's targets (640 wide: the drawn frame, the shown copy, the Z buffer) take the native frame's scale;
        // [gta-recomp] so do the targets the game names windowScale (gsHwSetTargetRole: the reflection map), unless the GS
        // bloom draws into the same memory (its look is its 1x buffers). One scale per FBP (the GPU target is one per FBP):
        // the native bloom's write-back into FBP 420 at width 4 takes the reflection map's scale too - by its own width's
        // role it flipped the target between the two scales, a new texture and a rescaling blit each time, several times a
        // frame (PS2X_HW_RT_REUSE=0: by the draw's width as before)
        Scale scaleFor(uint32_t fbp, uint32_t fbw) const
        {
            if (m_frameScale.x > 0.0f && fbw == 10u)
                return m_frameScale;
            static const bool roles = [] {
                const char *e = std::getenv("PS2X_HW_REFLECTION_SCALE");
                return !(e && e[0] == '0');
            }();
            if (m_frameScale.x > 0.0f && roles && (postNative() & 1u))
            {
                if (reuseTargets() ? windowScaleAt(fbp) : [&] {
                        const TargetRole *r = targetRole(fbp, fbw);
                        return r && r->windowScale;
                    }())
                    return m_frameScale;
            }
            return {static_cast<float>(m_scale), static_cast<float>(m_scale)};
        }
        // [gta-recomp] MSAA (GSHwOptions::msaa): the picture's targets and their depth buffers are multisampled; reads
        // of such a target (render-target textures, copies, the display) see a resolved copy, made when it was drawn to
        // since the last read
        // [gta-recomp] only the targets 3D draws (Z tested or written) have gone into: SA's screen-effect buffer (FBP 210, its
        // downsample reads itself sprite by sprite) and the shown copy (FBP 0) stayed multisampled for nothing, each read a
        // resolve of the whole target - at 2x with MSAA more GPU time than the world. A target takes MSAA at its first 3D
        // draw (growRt keeps its contents). PS2X_HW_MSAA_3D=0: every 640-wide target, as before
        static bool msaa3dOnly()
        {
            static const bool on = [] {
                const char *e = std::getenv("PS2X_HW_MSAA_3D");
                return !(e && e[0] == '0');
            }();
            return rhi::tuned(rhi::tuning().msaa3d, on);
        }
        uint32_t samplesFor(uint32_t fbp, uint32_t fbw) const
        {
            if (fbw != 10u || m_msaa <= 1u)
                return 1u;
            return !msaa3dOnly() || m_msaaFbps.count(fbp) ? m_msaa : 1u;
        }
        void noteMsaa3d(uint32_t fbp)
        {
            if (m_msaa > 1u && msaa3dOnly() && m_msaaFbps.insert(fbp).second)
                std::fprintf(stderr, "[gs-hw] MSAA %ux for fbp %u (3D draws)\n", m_msaa, fbp);
        }

        rhi::Texture &readable(Rt &rt)
        {
            if (rt.samples <= 1u)
                return *rt.color;
            const rhi::TextureDesc &cd = rt.color->desc();
            if (!rt.resolved || rt.resolved->desc().width != cd.width || rt.resolved->desc().height != cd.height)
            {
                endPass();
                rt.resolved = m_dev.createTexture({cd.width, cd.height, rhi::Format::RGBA8, rhi::UsageSampled | rhi::UsageRenderTarget,
                                                   "gs target resolved"});
                rt.dirty = true;
            }
            if (rt.dirty)
            {
                endPass();
                if (passArea()) // [gta-recomp] only what was drawn (the rest of both is still clear)
                    m_dev.resolveTexture(*rt.resolved, *rt.color, rt.extW, rt.extH);
                else
                    m_dev.resolveTexture(*rt.resolved, *rt.color);
                rt.dirty = false;
            }
            return *rt.resolved;
        }

        // [gta-recomp] Dual world (runtime/gs/gs_dualworld.h). The front game: the background game's picture into the
        // frame target where its depth buffer is still clear (blended by the picture's alpha); the background game: the
        // frame's picture with its sky as alpha 0, scaled into the sink and read back. Done once per frame when the world
        // is complete: at the game's full-screen Z clear before its HUD (dwBeforeDraw; the clear would wipe the depth
        // the composite needs), else at display (dualWorld). x0, y0, sw, sh: the picture's rect in target pixels.
        bool dwApply(Rt &rt, Depth *depth, float x0, float y0, float sw, float sh)
        {
            const gsdw::BackdropSource source = g_dwSource.load(std::memory_order_relaxed);
            const gsdw::FrameSink sink = g_dwSink.load(std::memory_order_relaxed);
            if (!depth || !depth->tex || !rt.color || depth->tex->desc().width != rt.color->desc().width ||
                depth->tex->desc().height != rt.color->desc().height)
            {
                static int logged = 0;
                if (logged++ < 10)
                    std::fprintf(stderr, "[dualworld] no depth buffer of the target's size (%s)\n", depth ? "size differs" : "none");
                return false;
            }
            m_dwDone = true;
            const auto start = ps2x::hostNow();
            const int rx = static_cast<int>(x0), ry = static_cast<int>(y0), rw = static_cast<int>(sw), rh = static_cast<int>(sh);
            g_dwRectW.store(static_cast<uint32_t>(std::max(rw, 0)), std::memory_order_relaxed);
            g_dwRectH.store(static_cast<uint32_t>(std::max(rh, 0)), std::memory_order_relaxed);
            const float cw = static_cast<float>(rt.color->desc().width), ch = static_cast<float>(rt.color->desc().height);
            QuadConstants q{};
            ndcRect(x0, y0, sw, sh, cw, ch, q.rect);
            const gsdw::GpuSource gpuSource = g_dwGpuSource.load(std::memory_order_relaxed);
            if (source || gpuSource)
            {
                gsdw::Picture pic;
                // [stories] the GPU hand-over first (one process: the background game's texture, sampled as it is)
                rhi::Texture *shared = nullptr;
                float opacity = 0.0f; // 0: the CPU picture's alpha as it is
                gsdw::GpuPicture gp;
                bool holdOk = false; // [farsea]
                gp.composing = m_dwTag;
                if (gpuSource && gpuSource(gp) && gp.handle && gp.w && gp.h)
                {
                    SharedIn &in = m_dwSharedIn[gp.slot & 1u];
                    if (!in.tex || in.handle != gp.handle || in.w != gp.w || in.h != gp.h)
                    {
                        endPass();
                        in.tex = m_dev.openSharedTexture(gp.handle, {gp.w, gp.h, rhi::Format::RGBA8, rhi::UsageSampled, "dualworld shared in"});
                        in.handle = gp.handle, in.w = gp.w, in.h = gp.h;
                    }
                    if (in.tex && m_dev.lockShared(*in.tex, 4))
                    {
                        shared = in.tex.get();
                        pic.w = gp.w, pic.h = gp.h, pic.seq = gp.seq, pic.camera = gp.camera;
                        opacity = std::clamp(gp.opacity, 0.001f, 1.0f);
                    }
                    else
                    {
                        g_dwLockFail.fetch_add(1, std::memory_order_relaxed); // [farsea]
                        holdOk = true;
                    }
                }
                else if (gpuSource)
                {
                    g_dwNoGpu.fetch_add(1, std::memory_order_relaxed); // [farsea] the GPU picture was not offered
                    holdOk = gp.contended; // (not for a picture left out on purpose: fog, an interior, the backdrop hidden)
                }
                // [farsea] no picture to take this frame (the GPU one is being written / held by the other game, the
                // handover asked for none): the last one good is drawn again, reprojected, instead of a frame with no far
                // city (a one-frame flicker); STORIES_DW_HOLD=0 / hold frames 0: as before
                bool held = false;
                if (!shared && (!source || !source(pic) || !pic.rgba || !pic.w || !pic.h))
                {
                    static const uint64_t holdMax = [] {
                        const char *e = std::getenv("STORIES_DW_HOLD");
                        return e && *e ? static_cast<uint64_t>(std::atoi(e)) : 30ull;
                    }();
                    if (!holdOk || !m_dwHold || !m_dwHoldW || m_dwTag < m_dwHoldTag || m_dwTag - m_dwHoldTag > holdMax)
                    {
                        dwFrameLog(m_dwTag, gp.seq, 0, false, false, 3);
                        return false;
                    }
                    held = true;
                    pic.w = m_dwHoldW, pic.h = m_dwHoldH, pic.seq = m_dwHoldSeq, pic.camera = m_dwHoldCam;
                    g_dwHeld.fetch_add(1, std::memory_order_relaxed);
                }
                if (shared || held)
                    ;
                else if (!m_dwBackdrop || m_dwBackdrop->desc().width != pic.w || m_dwBackdrop->desc().height != pic.h)
                {
                    endPass();
                    // [gta-recomp][robust] dynamic: each new picture is written whole into the mapped texture (D3D11
                    // WRITE_DISCARD, one copy from the shared memory) instead of UpdateSubresource's extra staging copy
                    m_dwBackdrop = m_dev.createTexture({pic.w, pic.h, rhi::Format::RGBA8, rhi::UsageSampled | rhi::UsageDynamic, "dualworld backdrop"},
                                                       pic.rgba, pic.w * 4u);
                    m_dwBackdropSeq = pic.seq;
                }
                else if (pic.seq != m_dwBackdropSeq)
                {
                    endPass();
                    m_dev.updateTexture(*m_dwBackdrop, 0, 0, pic.w, pic.h, pic.rgba, pic.w * 4u);
                    m_dwBackdropSeq = pic.seq;
                }
                if (!shared && !held && !m_dwBackdrop)
                    return false;
                if (shared && m_dwHoldOn && (pic.seq != m_dwHoldSeq || !m_dwHold))
                {
                    // [farsea] keep this picture (a GPU copy, while the other game's lock is ours) to draw again if the
                    // next frame gets none
                    if (!m_dwHold || m_dwHold->desc().width != pic.w || m_dwHold->desc().height != pic.h)
                    {
                        endPass();
                        m_dwHold = m_dev.createTexture({pic.w, pic.h, rhi::Format::RGBA8, rhi::UsageSampled, "dualworld hold"});
                    }
                    if (m_dwHold)
                    {
                        endPass();
                        m_dev.copyTexture(*m_dwHold, 0, 0, *shared, 0, 0, pic.w, pic.h);
                        m_dwHoldW = pic.w, m_dwHoldH = pic.h, m_dwHoldSeq = pic.seq, m_dwHoldCam = pic.camera, m_dwHoldTag = m_dwTag;
                    }
                }
                dwFrameLog(m_dwTag, pic.seq, pic.camera.frontTag, pic.camera.on, shared != nullptr, held ? 2 : (shared ? 0 : 1));
                {
                    // [dwlag] the sizes, when they change: the picture is drawn over sw x sh target pixels (bilinear)
                    static uint32_t lastKey = 0;
                    const uint32_t key = pic.w * 7919u + pic.h * 31u + static_cast<uint32_t>(sw) * 131u + static_cast<uint32_t>(sh);
                    if (key != lastKey)
                    {
                        lastKey = key;
                        std::fprintf(stderr, "[dualworld] picture %ux%u drawn over %dx%d target pixels (scale %.2f x %.2f)\n", pic.w, pic.h,
                                     rw, rh, sw / static_cast<float>(pic.w), sh / static_cast<float>(pic.h));
                    }
                }
                endPass();
                bindPass(rt.color.get(), depth->tex.get());
                q.uvRect[0] = 0.0f, q.uvRect[1] = 0.0f, q.uvRect[2] = 1.0f, q.uvRect[3] = 1.0f;
                q.params[1] = 0.0f; // the picture's alpha: 0 where the other game shows its sky
                q.params[2] = opacity; // [stories] > 0: its alpha scaled (the GPU picture's haze; gs_util.hlsl ps_blit)
                m_dev.setScissor(rx, ry, rw, rh);
                gsdw::View view;
                bool viewMiss = false;
                {
                    // [dwlag] the view of the frame being composed (its world's draws carried its tag), else the newest
                    std::lock_guard<std::mutex> lock(g_dwViewMutex);
                    const DwTaggedView &tv = g_dwViews[m_dwTag % 16u];
                    viewMiss = !m_dwTag || tv.tag != m_dwTag;
                    view = viewMiss ? g_dwView : tv.view;
                }
                static const bool deepOn = [] {
                    const char *e = std::getenv("STORIES_DW_DEPTH");
                    return !(e && e[0] == '0');
                }();
                const bool zReady = deepOn && view.depth && m_dwProjN && m_dwProj.b > 0.0f && m_dwProj.zs > 0.0f;
                // [dwlag] reprojection: the picture's own camera into this frame's (gsdw::PictureCamera)
                const gsdw::PictureCamera &pc = pic.camera;
                const bool reproj = view.on && view.reproject && pc.on;
                const bool deep = view.on && m_dwDeep && m_dwCb && (zReady || reproj);
                if (view.on && pc.on) // [dwlag] the lag statistics: frames behind, and where the picture's centre lands
                {
                    const float *f = view.front, *r = view.right, *u = view.up;
                    const float z = f[0] * pc.front[0] + f[1] * pc.front[1] + f[2] * pc.front[2];
                    const float rr = r[0] * r[0] + r[1] * r[1] + r[2] * r[2], uu = u[0] * u[0] + u[1] * u[1] + u[2] * u[2];
                    std::lock_guard<std::mutex> lock(g_dwLagMutex);
                    if (z > 0.1f && rr > 1e-6f && uu > 1e-6f)
                    {
                        // in pixels of a 1280 x 720 picture (the tests' window)
                        const double ex = (r[0] * pc.front[0] + r[1] * pc.front[1] + r[2] * pc.front[2]) / (z * rr) * 640.0;
                        const double ey = (u[0] * pc.front[0] + u[1] * pc.front[1] + u[2] * pc.front[2]) / (z * uu) * 360.0;
                        const double e = std::sqrt(ex * ex + ey * ey);
                        g_dwLag.errPxSum += e, g_dwLag.errYSum += std::fabs(ey);
                        g_dwLag.errPxMax = std::max(g_dwLag.errPxMax, e);
                    }
                    const uint64_t lag = m_dwTag >= pc.frontTag ? m_dwTag - pc.frontTag : 0u;
                    ++g_dwLag.lagHist[std::min<uint64_t>(lag, 7u)];
                    ++g_dwLag.lagN;
                    g_dwLag.viewMisses += viewMiss ? 1u : 0u;
                }
                if (deep)
                {
                    float pr = 0.0f, pu = 0.0f;
                    for (int k = 0; k < 3; ++k)
                        pr += pc.right[k] * pc.right[k], pu += pc.up[k] * pc.up[k];
                    // the other city's stand-in depth for the camera's move since the picture: the plane x = proxyX
                    const float proxyX = view.borderX + view.side * view.proxyPast;
                    const float cb[40] = {view.cam[0], view.cam[1], view.cam[2], view.borderX,
                                          view.right[0], view.right[1], view.right[2], view.side,
                                          view.up[0], view.up[1], view.up[2], view.blend,
                                          view.front[0], view.front[1], view.front[2], view.seaZ,
                                          m_dwProj.a, m_dwProj.b, m_dwProj.zs, zReady ? 1.0f : 0.0f,
                                          pc.cam[0], pc.cam[1], pc.cam[2], reproj ? 1.0f : 0.0f,
                                          pc.right[0], pc.right[1], pc.right[2], pr > 1e-8f ? 1.0f / pr : 0.0f,
                                          pc.up[0], pc.up[1], pc.up[2], pu > 1e-8f ? 1.0f / pu : 0.0f,
                                          pc.front[0], pc.front[1], pc.front[2], proxyX,
                                          opacity, 0.0f, 0.0f, 0.0f}; // [stories] dwPad.x: the GPU picture's haze
                    m_dev.updateBuffer(*m_dwCb, cb, sizeof(cb));
                    m_dev.setConstants(1, *m_dwCb);
                }
                m_dev.setPipeline(deep ? *m_dwDeep : *m_dwComposite);
                m_dev.updateBuffer(*m_quadCb, &q, sizeof(q));
                m_dev.setConstants(0, *m_quadCb);
                // [gta-recomp] a picture of the rect's own size is drawn 1:1 (point: no filtering blur); else scaled
                const bool oneToOne = pic.w == static_cast<uint32_t>(rw) && pic.h == static_cast<uint32_t>(rh);
                m_dev.setTexture(0, shared ? shared : held ? m_dwHold.get() : m_dwBackdrop.get(), oneToOne ? m_point.get() : m_linear.get());
                m_dev.draw(4);
                m_dev.setTexture(0, nullptr, nullptr);
                endPass();
                if (shared)
                {
                    m_dev.unlockShared(*shared);
                    g_dwGpuComposed.fetch_add(1, std::memory_order_relaxed);
                }
                rt.dirty = true;
                g_dwComposed.fetch_add(1, std::memory_order_relaxed);
                g_dwComposeUs.store(static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::microseconds>(ps2x::hostNow() - start).count()),
                                    std::memory_order_relaxed);
                return true;
            }
            const gsdw::GpuSink gpuSink = m_dwSharedFailed ? nullptr : g_dwGpuSink.load(std::memory_order_relaxed);
            if (!sink && !gpuSink)
                return false;
            // background game: alpha 1 everywhere, then 0 where the depth is clear; scaled into the sink and read back
            endPass();
            bindPass(rt.color.get(), depth->tex.get());
            m_dev.setScissor(rx, ry, rw, rh);
            q.color[3] = 1.0f;
            m_dev.setPipeline(*m_dwAlpha);
            m_dev.updateBuffer(*m_quadCb, &q, sizeof(q));
            m_dev.setConstants(0, *m_quadCb);
            m_dev.draw(4);
            const bool unfog = dwFogSlices(q); // [tone] the far fog as alpha
            q.color[3] = 0.0f;
            m_dev.setPipeline(*m_dwSkyAlpha);
            m_dev.updateBuffer(*m_quadCb, &q, sizeof(q));
            m_dev.setConstants(0, *m_quadCb);
            m_dev.draw(4);
            endPass();
            rt.dirty = true;
            // [stories] the GPU hand-over (one process): the rect at its own size (no scaling: sharp) into a texture the
            // front game's device opens, two of them taken in turn (the front may be drawing from the other)
            if (gpuSink && rw > 0 && rh > 0)
            {
                const uint32_t w = static_cast<uint32_t>(rw), h = static_cast<uint32_t>(rh);
                m_dwSharedSlot ^= 1u;
                SharedOut &out = m_dwSharedOut[m_dwSharedSlot];
                if (!out.tex || out.tex->desc().width != w || out.tex->desc().height != h)
                {
                    out.tex = m_dev.createSharedTexture({w, h, rhi::Format::RGBA8, rhi::UsageSampled | rhi::UsageRenderTarget,
                                                         "dualworld shared out"},
                                                        out.handle);
                    if (!out.tex)
                    {
                        m_dwSharedFailed = true; // this renderer can't share: the CPU read-back from now on
                        std::fprintf(stderr, "[dualworld] no shared textures here: the picture is read back\n");
                    }
                }
                if (out.tex && m_dev.lockShared(*out.tex, 4))
                {
                    rhi::Texture &src = readable(rt);
                    blit(src, {x0 / cw, y0 / ch, (x0 + sw) / cw, (y0 + sh) / ch}, *out.tex, 0, 0, w, h, false, false,
                         unfog ? m_dwUnfog.get() : nullptr, m_dwFogColor); // [tone]
                    endPass();
                    m_dev.unlockShared(*out.tex);
                    gpuSink(out.handle, w, h, m_dwSharedSlot, m_dwTag); // the frame's tag: the camera it was rendered with
                    g_dwSunk.fetch_add(1, std::memory_order_relaxed);
                    g_dwSinkUs.store(static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::microseconds>(ps2x::hostNow() - start).count()),
                                     std::memory_order_relaxed);
                    return true;
                }
                if (out.tex)
                    return true; // the front holds it this moment: this frame's picture skipped
            }
            if (!sink)
                return true;
            const uint32_t w = g_dwSinkW.load(std::memory_order_relaxed), h = g_dwSinkH.load(std::memory_order_relaxed);
            if (!m_dwSinkTex || m_dwSinkTex->desc().width != w || m_dwSinkTex->desc().height != h)
                m_dwSinkTex = m_dev.createTexture({w, h, rhi::Format::RGBA8, rhi::UsageRenderTarget | rhi::UsageSampled, "dualworld sink"});
            if (!m_dwSinkTex)
                return true;
            rhi::Texture &src = readable(rt);
            {
                static uint32_t lastKey = 0; // [dwlag] the sizes, when they change (one bilinear tap per picture pixel)
                const uint32_t key = w * 7919u + h * 31u + static_cast<uint32_t>(sw) * 131u + static_cast<uint32_t>(sh);
                if (key != lastKey)
                {
                    lastKey = key;
                    std::fprintf(stderr, "[dualworld] frame %dx%d target pixels scaled into the picture %ux%u\n", rw, rh, w, h);
                }
            }
            // [gta-recomp] the frame's rect at the sink's size: a plain copy when they match (point), else filtered
            blit(src, {x0 / cw, y0 / ch, (x0 + sw) / cw, (y0 + sh) / ch}, *m_dwSinkTex, 0, 0, w, h,
                 !(w == static_cast<uint32_t>(rw) && h == static_cast<uint32_t>(rh)), false, unfog ? m_dwUnfog.get() : nullptr,
                 m_dwFogColor); // [tone]
            endPass();
            m_dwSinkPixels.resize(size_t(w) * h * 4u);
            if (m_dev.readTexture(*m_dwSinkTex, 0, 0, w, h, m_dwSinkPixels.data()))
            {
                sink(m_dwSinkPixels.data(), w, h, m_dwTag); // [dwlag] the frame's tag: the camera it was rendered with
                g_dwSunk.fetch_add(1, std::memory_order_relaxed);
            }
            g_dwSinkUs.store(static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::microseconds>(ps2x::hostNow() - start).count()),
                             std::memory_order_relaxed);
            return true;
        }

        // [gta-recomp] Stories bridge (runtime/gs/gs_bridge.h): the source's triangles into the frame target, untextured
        // and Gouraud-coloured, depth-tested GEQUAL against the game's depth and written into it. `s`: the frame's Z clear
        // (its frame / Z buffers), turned into a plain depth-tested triangle draw.
        void bridgeDraw(const HwState &s, Rt &rt, Depth *depth)
        {
            const gsbridge::Source source = g_bridgeSource.load(std::memory_order_relaxed);
            if (!source || !depth || !depth->tex || !rt.color)
                return;
            thread_local std::vector<gsbridge::Vert> tris;
            tris.clear();
            if (!source(tris, m_dwTag) || tris.size() < 3u) // [dwlag] the frame tag being composed
                return;
            const float w = static_cast<float>(m_displayW), h = static_cast<float>(m_displayH);
            m_bridgeVerts.resize(tris.size());
            for (size_t i = 0; i < tris.size(); ++i)
            {
                const gsbridge::Vert &t = tris[i];
                HwVertex &v = m_bridgeVerts[i];
                v.x = t.x * w;
                v.y = t.y * h;
                // the frame's own projection when the native draws gave one (dwProjection: Z = a + b / view depth, in
                // units of zs), else the source's depth
                const bool proj = m_dwProjN && m_dwProj.b > 0.0f && m_dwProj.zs > 0.0f && t.w > 0.0f;
                v.z = std::clamp(proj ? (m_dwProj.a + m_dwProj.b / t.w) * m_dwProj.zs : t.depth, 0.0f, 1.0f);
                v.s = v.t = 0.0f;
                v.q = 1.0f;
                v.r = static_cast<uint8_t>(t.rgba & 0xFFu);
                v.g = static_cast<uint8_t>((t.rgba >> 8) & 0xFFu);
                v.b = static_cast<uint8_t>((t.rgba >> 16) & 0xFFu);
                v.a = 0x80u;
                v.fog = std::clamp(t.fog, 0.0f, 1.0f); // [gta-recomp] the game's fog (FOGCOL of the frame, d.fge)
            }
            const size_t bytes = m_bridgeVerts.size() * sizeof(HwVertex);
            endPass();
            if (!m_bridgeVb || m_bridgeVbCapacity < bytes)
            {
                m_bridgeVbCapacity = std::max<size_t>(bytes + bytes / 2, 64u << 10);
                m_bridgeVb = m_dev.createBuffer({m_bridgeVbCapacity, rhi::BufferUsage::Vertex, true, "bridge vertices"});
            }
            if (!m_bridgeVb)
                return;
            m_dev.updateBuffer(*m_bridgeVb, m_bridgeVerts.data(), bytes);
            HwState d = s;
            d.zte = 1, d.ztst = 2, d.zmsk = 0; // GEQUAL, Z written
            d.tme = 0, d.abe = 0, d.ate = 0, d.fge = 1, d.iip = 1, d.mode = 0, d.texIsRt = 0, d.rtFull = 0;
            d.fbmsk = 0;
            d.scx0 = 0, d.scy0 = 0;
            d.scx1 = static_cast<uint16_t>(m_displayW - 1u), d.scy1 = static_cast<uint16_t>(m_displayH - 1u);
            LayerTarget layer;
            layer.color = rt.color.get();
            layer.depth = depth->tex.get();
            layer.scaleX = rt.scale.x;
            layer.scaleY = rt.scale.y;
            layer.vertices = m_bridgeVb.get();
            layer.opaque = true;
            draw(d, 0, static_cast<uint32_t>(m_bridgeVerts.size()), nullptr, &layer);
            endPass();
            rt.dirty = true;
            g_bridgeFrames.fetch_add(1, std::memory_order_relaxed);
            g_bridgeTris.store(static_cast<uint32_t>(m_bridgeVerts.size() / 3u), std::memory_order_relaxed);
        }

        // [tone] The background game's far fog as alpha (gsdw::setFogToAlpha), in the pass that marks its sky: the depth
        // buffer is not sampled, so the fog factor is laid down in kSlices slices, near to far, each a full-screen quad at
        // the depth where the fog reaches its value, tested GreaterEqual (on every pixel at least that far) and writing
        // only alpha: a pixel ends with the fog factor of the farthest slice in front of it (1 / kSlices steps, rounded
        // towards less fog). The fog is the frame's own (the last fogged native world draw of this frame: dwProjection).
        // True: done, the copy takes the fog colour out (ps_dw_unfog)
        bool dwFogSlices(QuadConstants &q)
        {
            if (!g_dwFogAlpha.load(std::memory_order_relaxed) || !m_dwFogSlice || !m_dwUnfog || m_dwFogTag != m_dwTag ||
                !(m_dwFog.b > 0.0f) || !(m_dwFog.zs > 0.0f) || !(m_dwFog.fz < 0.0f))
                return false;
            constexpr int kSlices = 48;
            m_dev.setPipeline(*m_dwFogSlice);
            for (int k = 1; k <= kSlices; ++k)
            {
                // fog factor f (1 none, 0 all fog) at w: 255 f = fz w + fy
                const float f = 1.0f - static_cast<float>(k) / kSlices;
                const float w = (f * 255.0f - m_dwFog.fy) / m_dwFog.fz;
                if (!(w > 0.0f))
                    continue; // the fog this thick already at the camera
                q.params[0] = std::clamp((m_dwFog.a + m_dwFog.b / w) * m_dwFog.zs, 0.0f, 1.0f);
                q.color[3] = f;
                m_dev.updateBuffer(*m_quadCb, &q, sizeof(q));
                m_dev.setConstants(0, *m_quadCb);
                m_dev.draw(4);
            }
            q.params[0] = 0.0f;
            static int logged = 0;
            if (logged < 3)
            {
                ++logged;
                std::fprintf(stderr, "[dualworld] far fog as alpha: no fog to w %.1f, all fog from w %.1f; colour %.0f %.0f %.0f\n",
                             (255.0f - m_dwFog.fy) / m_dwFog.fz, -m_dwFog.fy / m_dwFog.fz, m_dwFogColor[0] * 255.0f,
                             m_dwFogColor[1] * 255.0f, m_dwFogColor[2] * 255.0f);
            }
            return true;
        }

        // From draw(): a native draw into the frame with depth writes. Its GS window matrix (constants 0-3: columns for
        // x, y, z, 1 of S; XYZ = S.xyz / S.w) is P * V * M; its z row is a * w row + b (perspective), so the frame's Z of
        // a point at view depth d is a + b / (kw * d), kw the w row's length (the model's scale times the projection's w
        // scale). The rest is per frame for the composite (dwApply).
        void dwProjection(const NativeDrawCmd &n)
        {
            static const bool log = std::getenv("PS2X_DW_PROJLOG") != nullptr; // tests: the mapping, twice a second
            m_dwTag = n.dwTag; // [dwlag] the game frame being composed: its world's draws carry its tag
            const bool fogAlpha = g_dwFogAlpha.load(std::memory_order_relaxed) &&
                                  (g_dwSink.load(std::memory_order_relaxed) || g_dwGpuSink.load(std::memory_order_relaxed)); // [tone]
            if (!g_dwSource.load(std::memory_order_relaxed) && !g_bridgeSource.load(std::memory_order_relaxed) && !log && !fogAlpha)
                return; // [gta-recomp] (also for the Stories bridge's depth, bridgeDraw)
            const float *c = n.constants;
            const float wx = c[3], wy = c[7], wz = c[11], ww = c[15];
            const float w2 = wx * wx + wy * wy + wz * wz;
            if (!(w2 > 1e-12f))
                return;
            const float a = (c[2] * wx + c[6] * wy + c[10] * wz) / w2;
            const float b = c[14] - a * ww;
            ++m_dwProjN;
            m_dwProj.a = a, m_dwProj.b = b, m_dwProj.zs = c[126];
            // [tone] the draw's fog (gs_draw.hlsl nativeFog: 0..255 = fog.z * w + fog.y, w the window matrix's w row as
            // above; world draws carry it in constant row 10, lit ones in row 7), kept with this draw's own a and b (both
            // scale with the model like w): a pixel's Z then gives its fog factor
            if (fogAlpha && n.s.fge && (n.kind == GSNativeDraw::VcsWorld || n.kind == GSNativeDraw::VcsLit))
            {
                const float *fog = c + (n.kind == GSNativeDraw::VcsWorld ? 40 : 28);
                if (fog[0] > 0.5f && fog[2] < 0.0f)
                {
                    m_dwFog = {a, b, c[126], fog[2], fog[1]};
                    m_dwFogTag = n.dwTag;
                    m_dwFogColor[0] = n.s.fogR / 255.0f, m_dwFogColor[1] = n.s.fogG / 255.0f, m_dwFogColor[2] = n.s.fogB / 255.0f;
                    m_dwFogColor[3] = 1.0f;
                }
            }
            static auto last = ps2x::hostNow();
            if (log && ps2x::hostNow() - last > std::chrono::milliseconds(500))
            {
                last = ps2x::hostNow();
                // and the focal lengths (scale free for a model of even scale: LCS's CPU-skinned models, kw 1)
                const float kw = std::sqrt(w2);
                const float cx = (c[0] * wx + c[4] * wy + c[8] * wz) / w2, cy = (c[1] * wx + c[5] * wy + c[9] * wz) / w2;
                const float fx = std::sqrt(std::pow(c[0] - cx * wx, 2.0f) + std::pow(c[4] - cx * wy, 2.0f) + std::pow(c[8] - cx * wz, 2.0f)) / kw;
                const float fy = std::sqrt(std::pow(c[1] - cy * wx, 2.0f) + std::pow(c[5] - cy * wy, 2.0f) + std::pow(c[9] - cy * wz, 2.0f)) / kw;
                std::fprintf(stderr, "[dualworld] proj kind %u: a %.6g b %.6g kw %.6g fx %.4g fy %.4g cx %.4g cy %.4g zs %.4g\n", n.kind, a, b, kw, fx,
                             fy, cx - c[124], cy - c[125], c[126]);
            }
        }

        // From draw(), before a draw into a frame target: the game's full-screen Z clear (ZTST ALWAYS, Z written, the
        // whole screen in the scissor) after the frame's world (many Z-writing draws) is where the world is complete.
        void dwBeforeDraw(const HwState &s, Rt &rt, Depth *depth)
        {
            if (m_dwDone || !depth || (!g_dwSource.load(std::memory_order_relaxed) && !g_dwSink.load(std::memory_order_relaxed)))
                return;
            if (s.ztst != 1u || s.zmsk || s.scx0 > 0.5f || s.scy0 > 0.5f || s.scx1 < 600.0f || s.scy1 < 400.0f)
                return;
            auto it = m_dwZDraws.find(s.fbp);
            const uint32_t n = it != m_dwZDraws.end() ? it->second : 0u;
            static int logged = 0;
            if (logged < 12)
            {
                ++logged;
                std::fprintf(stderr, "[dualworld] full-screen Z-always draw: fbp %u zbp %u fbmsk %08x tme %u, %u Z draws before%s\n", s.fbp,
                             s.zbp, s.fbmsk, s.tme, n, n >= 50u ? ": the world is complete here" : "");
            }
            if (n < 50u)
                return;
            bridgeDraw(s, rt, depth); // [gta-recomp] Stories bridge: its deck into the world (and its depth) first
            dwApply(rt, depth, 0.0f, 0.0f, static_cast<float>(m_displayW) * rt.scale.x, static_cast<float>(m_displayH) * rt.scale.y);
        }

        // At display (composeDisplay): when no Z clear came this frame. True: the displayed target changed.
        bool dualWorld(const Frame &f, Rt &displayRt, float x0, float y0, float sw, float sh)
        {
            std::unordered_map<uint32_t, uint32_t> zDraws;
            zDraws.swap(m_dwZDraws);
            const bool done = m_dwDone;
            m_dwDone = false;
            if (done || (!g_dwSource.load(std::memory_order_relaxed) && !g_dwSink.load(std::memory_order_relaxed)) || !f.had3d ||
                !m_dwComposite || !m_dwSkyAlpha || !m_dwAlpha)
                return false;
            // the target the world was drawn into: the displayed one, or (a game that shows a copy of the last frame,
            // made at the start of the next: LCS, VCS) the one with the most Z-writing draws - composited there, it
            // reaches the screen with that copy, a frame later
            uint32_t fbp = f.displayFbp;
            if (!zDraws.count(fbp))
            {
                uint32_t most = 0;
                for (const auto &[k, n] : zDraws)
                    if (n > most)
                        most = n, fbp = k;
            }
            auto ri = m_rts.find(fbp);
            if (ri == m_rts.end() || !ri->second.color)
                return false;
            Rt &rt = ri->second;
            const bool shown = &rt == &displayRt;
            if (!shown)
            {
                x0 = 0.0f, y0 = 0.0f;
                sw = static_cast<float>(m_displayW) * rt.scale.x, sh = static_cast<float>(m_displayH) * rt.scale.y;
            }
            static bool told = false;
            if (!told)
            {
                told = true;
                std::fprintf(stderr, "[dualworld] at display: world target fbp %u (display fbp %u%s)\n", fbp, f.displayFbp,
                             shown ? "" : ": a frame later");
            }
            auto di = m_dwDepthOf.find(fbp);
            const bool changed = dwApply(rt, di != m_dwDepthOf.end() ? di->second : nullptr, x0, y0, sw, sh);
            m_dwDone = false;
            return changed && shown;
        }

        // a PS2 coordinate (an edge) in target pixels
        static uint32_t px(float v, float scale) { return static_cast<uint32_t>(std::max(0l, std::lround(v * scale))); }

        void dumpTexture(rhi::Texture &t, const std::string &name)
        {
            const uint32_t w = t.desc().width, h = t.desc().height;
            std::vector<uint8_t> px(size_t(w) * h * 4u);
            if (m_dev.readTexture(t, 0, 0, w, h, px.data()))
                writePpm("hw_" + name + ".ppm", px.data(), w, h);
        }

        void endPass()
        {
            if (m_inPass)
                m_dev.endPass();
            m_inPass = false;
            m_passColor = m_passDepth = nullptr;
        }

        // [gta-recomp] "gs fbp N": a stable name per target for the pass label
        const char *passNameFor(uint32_t fbp)
        {
            auto it = m_passNames.find(fbp);
            if (it == m_passNames.end())
                it = m_passNames.emplace(fbp, "gs fbp " + std::to_string(fbp)).first;
            return it->second.c_str();
        }

        // [gta-recomp] Passes into a target cover only the part drawn into so far (Rt::extW / extH, from (0, 0)), grown by
        // each draw's bound (its scissor and vertices) before it: the targets are as tall as the GS scissor or a shared
        // depth buffer makes them (SA: the frame 640x2048, the shown copy 1024x2048 for a 640x448 picture), and a
        // tile-based GPU loaded and stored all of it at every pass, resume and resolve - 4.5x the pixels, x scale^2, x
        // samples. PS2X_HW_PASS_AREA=0: the whole target, as before
        static bool passArea()
        {
            static const bool on = [] {
                const char *e = std::getenv("PS2X_HW_PASS_AREA");
                return !(e && e[0] == '0');
            }();
            return rhi::tuned(rhi::tuning().passArea, on);
        }
        Rt *rtOfColor(const rhi::Texture *color)
        {
            for (auto &[fbp, rt] : m_rts)
                if (rt.color.get() == color)
                    return &rt;
            return nullptr;
        }

        // color null + depth: depth only. bx, by: the draw's bound in the colour target's texels (~0u: anywhere)
        void bindPass(rhi::Texture *color, rhi::Texture *depth, uint32_t bx = ~0u, uint32_t by = ~0u, Rt *rt = nullptr)
        {
            // [gta-recomp] a draw without Z into the open pass's colour target keeps the pass's depth buffer bound (its
            // pipeline neither tests nor writes it): SA's frame alternates 3D and 2D / Z-less draws, and each switch ended
            // the pass - a store and reload of the colour and depth targets, at the scale and MSAA. PS2X_HW_KEEP_DEPTH=0:
            // a new pass without it, as before
            static const bool keepDepth = [] {
                const char *e = std::getenv("PS2X_HW_KEEP_DEPTH");
                return !(e && e[0] == '0');
            }();
            if (rhi::tuned(rhi::tuning().keepDepth, keepDepth) && !depth && color && m_inPass && color == m_passColor && m_passDepth)
                depth = m_passDepth;
            uint32_t aw = 0, ah = 0; // [gta-recomp] passArea (0: the whole target); the extent is kept either way
            if (color)
            {
                if (!rt || rt->color.get() != color)
                    rt = rtOfColor(color);
                if (rt)
                {
                    const uint32_t cw = color->desc().width, ch = color->desc().height;
                    rt->extW = std::min(cw, std::max({rt->extW, bx, 1u}));
                    rt->extH = std::min(ch, std::max({rt->extH, by, 1u}));
                    if ((rt->extW < cw || rt->extH < ch) && passArea())
                        aw = rt->extW, ah = rt->extH;
                }
            }
            if (m_inPass && color == m_passColor && depth == m_passDepth &&
                (!m_passAreaW || (aw && aw <= m_passAreaW && ah <= m_passAreaH)))
                return;
            endPass();
            rhi::PassDesc p;
            p.color = color;
            p.depth = depth;
            p.depthOnly = color == nullptr;
            p.name = m_passName; // [gta-recomp] what the pass draws (GPU captures, PS2X_RHI_GPU_TIMING)
            p.areaWidth = aw;
            p.areaHeight = ah;
            m_dev.beginPass(p);
            m_inPass = true;
            m_passColor = color;
            m_passDepth = depth;
            m_passAreaW = aw;
            m_passAreaH = ah;
        }

        static void ndcRect(float x, float y, float w, float h, float targetW, float targetH, float out[4])
        {
            out[0] = x / targetW * 2.0f - 1.0f;
            out[1] = 1.0f - y / targetH * 2.0f;
            out[2] = (x + w) / targetW * 2.0f - 1.0f;
            out[3] = 1.0f - (y + h) / targetH * 2.0f;
        }

        // src (uv rect, 0..1) -> dst pixel rect, point or bilinear; opaque: alpha written as 1
        // [tone] pipeline / color: another quad shader (the dual world's unfog: its fog colour in `color`)
        void blit(rhi::Texture &src, std::array<float, 4> uv, rhi::Texture &dst, uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                  bool linear, bool opaque, rhi::Pipeline *pipeline = nullptr, const float *color = nullptr)
        {
            m_passName = "gs blit";
            bindPass(&dst, nullptr, x + w, y + h);
            QuadConstants q{};
            ndcRect(static_cast<float>(x), static_cast<float>(y), static_cast<float>(w), static_cast<float>(h),
                    static_cast<float>(dst.desc().width), static_cast<float>(dst.desc().height), q.rect);
            std::memcpy(q.uvRect, uv.data(), sizeof(q.uvRect));
            q.params[1] = opaque ? 1.0f : 0.0f;
            if (color)
                std::memcpy(q.color, color, sizeof(q.color));
            m_dev.setScissor(0, 0, static_cast<int>(dst.desc().width), static_cast<int>(dst.desc().height));
            m_dev.setPipeline(pipeline ? *pipeline : *m_blit);
            m_dev.updateBuffer(*m_quadCb, &q, sizeof(q));
            m_dev.setConstants(0, *m_quadCb);
            m_dev.setTexture(0, &src, linear ? m_linear.get() : m_point.get());
            m_dev.draw(4);
            m_dev.setTexture(0, nullptr, nullptr);
        }

        // solid colour into `color`, or a depth value into `depth` (depth-only), inside a pixel rect
        void fill(rhi::Texture *color, rhi::Texture *depth, uint32_t x, uint32_t y, uint32_t w, uint32_t h, std::array<float, 4> rgba,
                  float depthValue)
        {
            rhi::Texture *target = color ? color : depth;
            m_passName = "gs fill";
            bindPass(color, color ? nullptr : depth, x + w, y + h);
            const int tw = static_cast<int>(target->desc().width), th = static_cast<int>(target->desc().height);
            const int x0 = std::min<int>(static_cast<int>(x), tw), y0 = std::min<int>(static_cast<int>(y), th);
            m_dev.setScissor(x0, y0, std::min<int>(static_cast<int>(w), tw - x0), std::min<int>(static_cast<int>(h), th - y0));
            QuadConstants q{};
            q.rect[0] = -1.0f; q.rect[1] = 1.0f; q.rect[2] = 1.0f; q.rect[3] = -1.0f;
            std::memcpy(q.color, rgba.data(), sizeof(q.color));
            q.params[0] = depthValue;
            m_dev.setPipeline(color ? *m_fillColor : *m_fillDepth);
            m_dev.updateBuffer(*m_quadCb, &q, sizeof(q));
            m_dev.setConstants(0, *m_quadCb);
            m_dev.draw(4);
        }

        std::unique_ptr<rhi::Texture> makeTarget(uint32_t w, uint32_t h, bool depth, Scale s, uint32_t samples = 1)
        {
            rhi::TextureDesc d;
            d.samples = samples;
            d.width = std::max(1u, px(static_cast<float>(w), s.x));
            d.height = std::max(1u, px(static_cast<float>(h), s.y));
            d.format = depth ? rhi::Format::D32F : rhi::Format::RGBA8;
            d.usage = depth ? rhi::UsageDepth : (rhi::UsageRenderTarget | rhi::UsageSampled);
            d.name = depth ? "gs depth" : "gs target";
            // [gta-recomp] a colour target of this size given back by a drop or a growth (spareTarget), cleared below like
            // a new one: VCS drops its effect buffers every frame (a CLUT uploaded into them), and each re-creation was a
            // new texture of up to 1536x1536 at 3x
            std::unique_ptr<rhi::Texture> t;
            if (!depth && reuseTargets())
                for (auto it = m_spareTargets.begin(); it != m_spareTargets.end(); ++it)
                {
                    const rhi::TextureDesc &sd = (*it)->desc();
                    if (sd.width == d.width && sd.height == d.height && sd.samples == d.samples)
                    {
                        t = std::move(*it);
                        m_spareTargets.erase(it);
                        break;
                    }
                }
            if (!t)
                t = m_dev.createTexture(d);
            endPass();
            rhi::PassDesc p;
            p.name = "gs target clear";
            if (depth)
            {
                p.depth = t.get();
                p.depthOnly = true;
                p.clearDepth = true;
                p.clearDepthValue = 0.0f;
            }
            else
            {
                p.color = t.get();
                p.clearColor = true;
                p.clearRgba[3] = 0.0f;
            }
            m_dev.beginPass(p);
            m_dev.endPass();
            return t;
        }

        // grows the target to at least w x h (PS2 pixels) at scale s, keeping its contents (rescaled when s changed:
        // the native frame follows the window)
        void growRt(Rt &rt, uint32_t w, uint32_t h, Scale s, uint32_t samples)
        {
            if (rt.color && rt.w >= w && rt.h >= h && rt.scale == s && rt.samples == samples)
                return;
            Rt grown;
            grown.w = std::max(rt.w, w);
            grown.h = std::max(rt.h, h);
            grown.scale = s;
            grown.samples = samples;
            grown.color = makeTarget(grown.w, grown.h, false, s, samples);
            grown.dirty = true;
            if (rt.color && rt.scale == s && rt.samples == 1u && samples == 1u)
            {
                m_dev.copyTexture(*grown.color, 0, 0, *rt.color, 0, 0, rt.color->desc().width, rt.color->desc().height);
                grown.extW = rt.extW, grown.extH = rt.extH; // [gta-recomp] passArea
            }
            else if (rt.color && passArea() && (rt.extW == 0u || rt.extH == 0u))
            {
                // [gta-recomp] passArea: nothing written into it yet - the new one is as clear
            }
            else if (rt.color && passArea())
            {
                // [gta-recomp] passArea: only the part written (MSAA turned on at the frame's first 3D draw: the
                // whole 640x2048 target made the pass area all of it)
                const uint32_t ow = rt.color->desc().width, oh = rt.color->desc().height;
                const uint32_t ew = std::min(rt.extW, ow), eh = std::min(rt.extH, oh);
                rhi::Texture &old = readable(rt);
                const bool same = rt.scale == s;
                const uint32_t dw = same ? ew : std::max(1u, px(ew / rt.scale.x, s.x)), dh = same ? eh : std::max(1u, px(eh / rt.scale.y, s.y));
                blit(old, {0.0f, 0.0f, static_cast<float>(ew) / ow, static_cast<float>(eh) / oh}, *grown.color, 0, 0,
                     std::min(dw, grown.color->desc().width), std::min(dh, grown.color->desc().height), !same, false);
                grown.extW = std::min(dw, grown.color->desc().width), grown.extH = std::min(dh, grown.color->desc().height);
            }
            else if (rt.color)
            {
                const uint32_t ow = rt.color->desc().width, oh = rt.color->desc().height;
                rhi::Texture &old = readable(rt);
                const bool same = rt.scale == s;
                const uint32_t dw = same ? ow : px(static_cast<float>(rt.w), s.x), dh = same ? oh : px(static_cast<float>(rt.h), s.y);
                blit(old, {0.0f, 0.0f, 1.0f, 1.0f}, *grown.color, 0, 0, dw, dh, !same, false);
                grown.extW = std::min(dw, grown.color->desc().width), grown.extH = std::min(dh, grown.color->desc().height);
            }
            spareTarget(std::move(rt.color)); // [gta-recomp] its texture for the next target of its size
            rt = std::move(grown);
        }

        Rt &rtFor(uint32_t fbp, uint32_t fbw, uint32_t minH)
        {
            Rt &rt = m_rts[fbp];
            uint32_t w = std::max<uint32_t>(fbw, 1u) * 64u, h = std::max<uint32_t>(minH, 512u);
            const Scale s = scaleFor(fbp, fbw);
            // [gta-recomp] re-made after a drop: at the size it had (the frame grows it there anyway, a copy at each step)
            if (!rt.color && reuseTargets())
                if (auto it = m_droppedSize.find(fbp); it != m_droppedSize.end() && it->second.scale == s)
                {
                    w = std::max(w, it->second.w);
                    h = std::max(h, it->second.h);
                }
            growRt(rt, w, h, s, samplesFor(fbp, fbw));
            return rt;
        }

        // [gta-recomp] a colour target no longer used (dropped, outgrown) kept for makeTarget; a few, the oldest let go
        void spareTarget(std::unique_ptr<rhi::Texture> t)
        {
            if (!t || !reuseTargets() || t->desc().format != rhi::Format::RGBA8)
                return;
            m_spareTargets.push_back(std::move(t));
            if (m_spareTargets.size() > 8u)
                m_spareTargets.erase(m_spareTargets.begin());
        }

        // [gta-recomp] a dropped target: its texture kept for reuse, its size remembered for its re-creation
        void dropRt(uint32_t fbp)
        {
            auto it = m_rts.find(fbp);
            if (it == m_rts.end())
                return;
            if (it->second.color)
                m_droppedSize[fbp] = {it->second.w, it->second.h, it->second.scale};
            spareTarget(std::move(it->second.color));
            m_rts.erase(it);
        }

        // grows (recreated, cleared to 0) to at least w x h at scale s; one depth buffer per scale (the picture's
        // targets and the effect buffers may share a Z address at different scales)
        Depth &depthFor(uint32_t zbp, uint32_t w, uint32_t h, Scale s, uint32_t samples)
        {
            const bool frame = m_frameScale.x > 0.0f && s == m_frameScale;
            Depth &d = m_depth[zbp | (frame ? 0x80000000u : 0u) | (samples > 1u ? 0x40000000u : 0u)];
            if (d.tex && d.w >= w && d.h >= h && d.scale == s && d.samples == samples)
                return d;
            d.w = std::max(d.w, w);
            d.h = std::max(d.h, h);
            d.scale = s;
            d.samples = samples; // [gta-recomp] 2x / 4x / 8x share a key: MSAA changed while playing (setOptions)
            d.tex = makeTarget(d.w, d.h, true, s, samples);
            return d;
        }

        void rtUpload(const RtUpload &u)
        {
            Rt &rt = rtFor(u.fbp, u.fbw, u.y + u.h);
            rt.dirty = true;
            // uploaded at 1x, then drawn into the target at its scale
            auto tmp = m_dev.createTexture({u.w, u.h, rhi::Format::RGBA8, rhi::UsageSampled, "gs rt upload"}, u.pixels.data(), u.w * 4u);
            const Scale s = rt.scale;
            const uint32_t x0 = px(static_cast<float>(u.x), s.x), y0 = px(static_cast<float>(u.y), s.y);
            if (tmp)
                blit(*tmp, {0.0f, 0.0f, 1.0f, 1.0f}, *rt.color, x0, y0, px(static_cast<float>(u.x + u.w), s.x) - x0,
                     px(static_cast<float>(u.y + u.h), s.y) - y0, false, false);
        }

        void clear(const ClearCmd &cl)
        {
            Rt &rt = rtFor(cl.s.fbp, cl.s.fbw, cl.s.scy1 + 1u);
            rt.dirty = true;
            const std::array<float, 4> rgba = {(cl.rgba & 0xFF) / 255.0f, ((cl.rgba >> 8) & 0xFF) / 255.0f, ((cl.rgba >> 16) & 0xFF) / 255.0f,
                                               ((cl.rgba >> 24) & 0xFF) / 255.0f};
            const Scale s = rt.scale;
            const uint32_t x0 = px(cl.s.scx0, s.x), y0 = px(cl.s.scy0, s.y);
            fill(rt.color.get(), nullptr, x0, y0, px(cl.s.scx1 + 1.0f, s.x) - x0, px(cl.s.scy1 + 1.0f, s.y) - y0, rgba, 0.0f);
        }

        void depthFill(const DepthFillCmd &f, bool log)
        {
            for (auto &[key, d] : m_depth) // created (cleared) on first use
            {
                if ((key & 0x3FFFFFFFu) != f.zbp || !d.tex)
                    continue;
                const uint32_t y0 = px(static_cast<float>(f.y0), d.scale.y);
                fill(nullptr, d.tex.get(), 0, y0, px(static_cast<float>(f.width), d.scale.x), px(static_cast<float>(f.y1), d.scale.y) - y0,
                     {0, 0, 0, 0}, f.value);
            }
            if (log)
                std::fprintf(stderr, "[draw] depth fill zbp=%u rows %u..%u width %u value %.6f\n", f.zbp, f.y0, f.y1, f.width, f.value);
        }

        // [gta-recomp] The pixel shader variant for a draw's texture read (gs_draw.hlsl SAMPLE_MODE), from the constants the
        // full shader branches on - the same path, so the same pixels; only the path's code, so fewer registers.
        // PS2X_HW_SPECIALISE=0: the full shader for every draw but the Gather ones (as before 2026-10-30)
        static uint8_t drawSampleMode(const DrawConstants &c)
        {
            static const bool specialise = [] {
                const char *e = std::getenv("PS2X_HW_SPECIALISE");
                return !(e && e[0] == '0');
            }();
            const int linear = c.linearIipFgeAte[0];
            if (linear == 3)
                return 5;                   // Gather
            if (!specialise || linear == 4) // PS2X_HW_GATHER=verify needs the full shader
                return 0;
            if (c.tmeTfxTccFst[0] != 1)
                return 1;                   // no texture
            if (c.atstArefAfailRt[3] == 2)
                return 6;                   // a render target 1:1 at full resolution
            if (c.atstArefAfailRt[3] == 3)
                return 0;                   // [gta-recomp] a filtered copy (sampleRtFiltered): the full shader has it
            if (linear == 2)
                return 4;                   // the hardware sampler
            return linear == 0 ? 2 : 3;     // nearest / the GS's bilinear by four loads
        }

        // [gta-recomp] Does the GS pixel shader write the depth (SV_Depth)? A shader depth turns early depth rejection off:
        // every hidden pixel of the city's overdraw shaded and textured (on the laptop's HD 520 ~1.8 of ~10.7 ms of the
        // frame, PERFORMANCE.md 26). D3D / Vulkan take the 0..1 depth as given, so the rasterised value is the shader's
        // (the explicit write was GL's: its NDC lost the precision). PS2X_HW_SHADER_DEPTH=1 forces it; unset: off with
        // every backend. [gta-recomp] D3D11 too since 2026-11-04 (issue 4): on AMD (RX 6600, a Radeon iGPU) fire and
        // explosions - recorded sprites, depth tested against the native world - were hidden by everything but the
        // sky, as if their exported depth lost to any written one; NVIDIA and WARP drew them. The rasterised depth is
        // the plain path every driver takes, and better defined where the hardware clips a native triangle (its
        // noperspective depth attribute at the new vertices is the driver's choice)
        bool shaderDepth() const
        {
            static const int forced = [] {
                const char *e = std::getenv("PS2X_HW_SHADER_DEPTH");
                return e && *e ? (*e == '0' ? 0 : 1) : -1;
            }();
            return forced == 1;
        }

        // The vertex shader, vertex layout and topology of a draw mode: 0-2 GS triangles / lines / points, 3 [gta-recomp] native
        // world strips, 4 native lit models, 5 [sa] native world meshes; [sa] motion: the native modes' motion-vector variants
        // (gs_draw.hlsl vs_*_motion, flushMotion)
        static void drawLayout(rhi::PipelineDesc &d, const render::GsShaders &sh, uint8_t mode, bool motion = false)
        {
            if (mode == 4)
            {
                // [gta-recomp] native VCS lit model (GSNativeDraw::VcsLit): skinned on the CPU, lit / transformed here
                d.vertex = motion ? sh.litMotionVS : sh.litVS;
                d.attributes = {
                    {"POSITION", 0, rhi::VertexFormat::Float3, 0},
                    {"TEXCOORD", 0, rhi::VertexFormat::Float3, 12},
                    {"NORMAL", 0, rhi::VertexFormat::Float3, 24},
                };
                d.stride = 48;
                d.topology = rhi::Topology::TriangleStrip;
                d.depthClip = false;
            }
            else if (mode == 5)
            {
                // [sa] native world draw from a persistent mesh (GSNativeDraw::rawWorld, vs_world_mesh): triangle list
                d.vertex = motion ? sh.worldMeshMotionVS : sh.worldMeshVS;
                d.attributes = {
                    {"POSITION", 0, rhi::VertexFormat::Float3, 0},
                    {"TEXCOORD", 0, rhi::VertexFormat::Float2, 12},
                    {"COLOR", 0, rhi::VertexFormat::UInt1, 20},
                    {"COLOR", 1, rhi::VertexFormat::UInt1, 24},
                    {"TEXCOORD", 1, rhi::VertexFormat::Float4, 32},
                };
                d.stride = 48;
                d.topology = rhi::Topology::Triangles;
                d.depthClip = false;
            }
            else if (mode == 3)
            {
                // [gta-recomp] native VCS world draw (GSNativeDraw::VcsWorld): 32-byte vertices, transformed on the GPU
                d.vertex = motion ? sh.worldMotionVS : sh.worldVS;
                d.attributes = {
                    {"POSITION", 0, rhi::VertexFormat::Float3, 0},
                    {"TEXCOORD", 0, rhi::VertexFormat::Float3, 12},
                    {"COLOR", 0, rhi::VertexFormat::UInt1, 24},
                };
                d.stride = 32;
                d.topology = rhi::Topology::TriangleStrip;
                d.depthClip = false; // the PS2 clip planes come as clip distances
            }
            else
            {
                // [android] Vulkan: points take the vertex shader with a point size output, the others have none (the
                // stock Adreno 840 driver refuses a pipeline whose vertex shader writes PointSize, gs_draw.hlsl)
                d.vertex = mode == 2 && sh.drawPointVS.size ? sh.drawPointVS : sh.drawVS;
                d.attributes = {
                    {"POSITION", 0, rhi::VertexFormat::Float3, static_cast<uint32_t>(offsetof(HwVertex, x))},
                    {"TEXCOORD", 0, rhi::VertexFormat::Float3, static_cast<uint32_t>(offsetof(HwVertex, s))},
                    {"COLOR", 0, rhi::VertexFormat::UByte4Norm, static_cast<uint32_t>(offsetof(HwVertex, r))},
                    {"TEXCOORD", 1, rhi::VertexFormat::Float1, static_cast<uint32_t>(offsetof(HwVertex, fog))},
                };
                d.stride = sizeof(HwVertex);
                d.topology = mode == 1 ? rhi::Topology::Lines : mode == 2 ? rhi::Topology::Points : rhi::Topology::Triangles;
            }
        }

        rhi::Pipeline &drawPipeline(const GsBlend &b, uint8_t mask, bool depthTest, uint32_t ztst, bool zwrite, uint8_t mode,
                                    uint8_t sample = 0)
        {
            const bool dual = usesSrc1(b);
            const uint32_t key = (b.enable ? 1u : 0u) | (static_cast<uint32_t>(b.src) << 1) | (static_cast<uint32_t>(b.dst) << 5) |
                                 (static_cast<uint32_t>(b.op) << 9) | (uint32_t(mask & 0xF) << 12) | ((depthTest ? 1u : 0u) << 16) |
                                 ((ztst & 3u) << 17) | ((zwrite ? 1u : 0u) << 19) | (uint32_t(mode & 7u) << 20) | ((dual ? 1u : 0u) << 23) |
                                 (uint32_t(sample & 7u) << 24) |
                                 ((b.cInAlpha ? 1u : 0u) << 27); // [android] single-source, C in o0.a (alpha factors follow)
            std::unique_ptr<rhi::Pipeline> &p = m_drawPipelines[key];
            if (!p)
            {
                const render::GsShaders &sh = shaderSet(); // [gta-recomp] the device's backend (DXBC / SPIR-V)
                rhi::PipelineDesc d;
                // [gta-recomp] the pixel shader built for the draw's texture read (drawSampleMode)
                // [gta-recomp] ... and without the depth output where the rasterised depth does (shaderDepth)
                d.pixel = (shaderDepth() ? sh.drawPS : sh.drawPSNoDepth)[sample < render::GsShaders::kSampleModes ? sample : 0]
                                                                             [b.cInAlpha ? 2 : dual ? 1 : 0]; // [android] 2: C in o0.a
                drawLayout(d, sh, mode);
                d.blend.enable = b.enable;
                d.blend.srcColor = b.src;
                d.blend.dstColor = b.dst;
                d.blend.colorOp = b.op;
                d.blend.srcAlpha = b.srcAlpha; // [android] One / Zero but on the single-source C = As path (toSingleSource)
                d.blend.dstAlpha = b.dstAlpha;
                d.blend.writeMask = mask;
                d.depth.test = depthTest;
                d.depth.write = depthTest && zwrite;
                d.depth.func = ztst == 1 ? rhi::Compare::Always : ztst == 2 ? rhi::Compare::GreaterEqual : rhi::Compare::Greater;
                d.name = "gs draw";
                const auto made = ps2x::hostNow();
                p = m_dev.createPipeline(d);
                // [gta-recomp] PS2X_HW_LOG_PIPELINES=1: each draw pipeline as it is made, with the time it took (a first
                // use mid-game is a main-thread stall)
                static const bool logPipelines = std::getenv("PS2X_HW_LOG_PIPELINES") != nullptr;
                if (logPipelines)
                    std::fprintf(stderr, "[gs-hw] pipeline %08x (sample %u, mode %u) made in %.2f ms, %zu so far\n", key, sample, mode,
                                 std::chrono::duration<double, std::milli>(ps2x::hostNow() - made).count(),
                                 m_drawPipelines.size());
            }
            return *p;
        }

        // [gta-recomp] Native HUD layer (gsHwSetHudLayer): per frame buffer, the HUD primitives of the latest frame drawn
        // into it, drawn over the displayed picture at its output size (composeDisplay). Any other drawing into the
        // buffer is the next frame's scene: the layer is stale, and the next HUD draw starts it afresh.
        struct HudLayer
        {
            std::vector<HwVertex> vertices;
            std::vector<DrawCmd> draws;
            bool stale = false;  // the buffer has new drawing: this HUD is gone
            bool closed = false; // copied out as a finished frame: still shown from the copy, the next HUD replaces it
        };
        struct LayerTarget // where draw() puts a HUD layer draw, or a native post-effect pass (see nativePost)
        {
            rhi::Texture *color = nullptr, *depth = nullptr; // null color: the draw's own render target
            float scaleX = 1.0f, scaleY = 1.0f; // target pixels per PS2 pixel
            int originX = 0, originY = 0;       // the PS2 pixel at the target's top-left (vertices come shifted by it)
            float scissorScaleX = 1.0f;         // the draw's scissor x in target units (a widened native buffer)
            float squeezePivot = 0.0f, squeeze = 1.0f; // a HUD layer draw's widescreen squeeze (DrawCmd::hudSqueeze)
            float squeezePivotY = 0.0f, squeezeY = 1.0f; // [gta-recomp] its Vert+ squeeze (DrawCmd::hudSqueezeY)
            // [gta-recomp] [android] the player's HUD layout (DrawCmd::user*), after the squeeze: x' = x * userK + userX
            float userK = 1.0f, userX = 0.0f, userY = 0.0f;
            bool opaque = true;                 // alpha not written (the shown picture)
            rhi::Texture *texture = nullptr;    // read instead of the draw's texture, as a plain texture
            rhi::Texture *rtTexture = nullptr;  // read instead of render target s.rtFbp, as it (same scale): blurHistoryPick
            rhi::Buffer *vertices = nullptr;    // null: the HUD layer's
        };

        // A HUD draw into its layer. Textured quads (two triangles over one rectangle of a clamped texture) sample only
        // the texels inside their own rectangle (REGION_CLAMP): the HUD's fonts and icons are atlases with cells side by
        // side, and drawn larger than the PS2's 640x448 the pixels along a quad's edge sample within half a texel of
        // the cell border, where bilinear filtering pulls in the next cell's outline (lines under the clock's digits,
        // beside its colon). At 640x448 the PS2's samples stay further inside.
        void appendHudDraw(HudLayer &layer, const Frame &f, const DrawCmd &d)
        {
            const HwVertex *v = f.vertices.data() + d.first;
            const bool clampable = d.s.tme && !d.s.texIsRt && d.s.mode == 0 && d.s.wms == 1u && d.s.wmt == 1u && d.s.tw && d.s.th;
            auto add = [&](const HwState &s, const HwVertex *from, uint32_t count) {
                const size_t start = layer.vertices.size();
                layer.vertices.insert(layer.vertices.end(), from, from + count);
                const uint32_t kept = snapToPixels(layer.vertices, start, s.mode);
                layer.vertices.resize(start + kept);
                if (!kept)
                    return;
                const float squeeze = f.shown != 0 ? d.hudSqueeze : 1.0f; // [gta-recomp] a frame shown at 4:3: none
                const float squeezeY = f.shown != 0 ? d.hudSqueezeY : 1.0f; // [gta-recomp] Vert+
                if (squeeze != 1.0f)
                {
                    // widescreen: squeezed after the snap, so the pieces keep the 4:3 picture's pixel edges (the
                    // radar's mask and scissor meet), in the GS pixel-centre coordinates the scissor uses too (draw)
                    const float o = pixelCentreOffset();
                    for (size_t k = start; k < layer.vertices.size(); ++k)
                        layer.vertices[k].x = d.hudPivot + (layer.vertices[k].x + o - d.hudPivot) * squeeze - o;
                }
                if (squeezeY != 1.0f) // [gta-recomp] Vert+: the same vertically
                {
                    const float o = pixelCentreOffset();
                    for (size_t k = start; k < layer.vertices.size(); ++k)
                        layer.vertices[k].y = d.hudPivotY + (layer.vertices[k].y + o - d.hudPivotY) * squeezeY - o;
                }
                // [gta-recomp] [android] the player's HUD layout: about the part's corner where the squeeze put it, then
                // moved; kept on the layer's draw as x' = x * k + ax (its scissor alike, draw())
                DrawCmd rec{s, static_cast<uint32_t>(start), kept, d.source, d.hudPivot, squeeze, d.hudPivotY, squeezeY};
                if (d.user())
                {
                    const float o = pixelCentreOffset();
                    const float cx = squeeze != 1.0f ? d.hudPivot + (d.userCX - d.hudPivot) * squeeze : d.userCX;
                    const float cy = squeezeY != 1.0f ? d.hudPivotY + (d.userCY - d.hudPivotY) * squeezeY : d.userCY;
                    const float k = d.userScale, ax = cx * (1.0f - k) + d.userDX, ay = cy * (1.0f - k) + d.userDY;
                    for (size_t v = start; v < layer.vertices.size(); ++v)
                    {
                        layer.vertices[v].x = (layer.vertices[v].x + o) * k + ax - o;
                        layer.vertices[v].y = (layer.vertices[v].y + o) * k + ay - o;
                    }
                    rec.userScale = k;
                    rec.userDX = ax;
                    rec.userDY = ay;
                }
                const DrawCmd &last = layer.draws.empty() ? d : layer.draws.back();
                if (!layer.draws.empty() && std::memcmp(&last.s, &s, sizeof(HwState)) == 0 && last.hudPivot == d.hudPivot &&
                    last.hudSqueeze == squeeze && last.hudPivotY == d.hudPivotY && last.hudSqueezeY == squeezeY &&
                    last.sameUser(rec) && last.first + last.count == start)
                    layer.draws.back().count += kept;
                else
                    layer.draws.push_back(rec);
            };
            if (!clampable)
            {
                add(d.s, v, d.count);
                return;
            }
            const float su = d.s.fst ? 1.0f : static_cast<float>(d.s.tw), sv = d.s.fst ? 1.0f : static_cast<float>(d.s.th);
            uint32_t i = 0;
            for (; i + 6u <= d.count; i += 6u)
            {
                // a quad: both triangles cover the same position and texel rectangle, no perspective
                float b[2][8];
                bool ok = true;
                for (int tri = 0; tri < 2 && ok; ++tri)
                {
                    float *r = b[tri];
                    r[0] = r[2] = r[4] = r[6] = 1e30f;
                    r[1] = r[3] = r[5] = r[7] = -1e30f;
                    for (int k = 0; k < 3; ++k)
                    {
                        const HwVertex &p = v[i + tri * 3 + k];
                        if (!d.s.fst && p.q != 1.0f)
                            ok = false;
                        const float vals[4] = {p.x, p.y, p.s * su, p.t * sv};
                        for (int c = 0; c < 4; ++c)
                        {
                            r[2 * c] = std::min(r[2 * c], vals[c]);
                            r[2 * c + 1] = std::max(r[2 * c + 1], vals[c]);
                        }
                    }
                }
                if (ok)
                    for (int c = 0; c < 8; ++c)
                        ok = ok && b[0][c] == b[1][c];
                if (!ok)
                {
                    add(d.s, v + i, 6u);
                    continue;
                }
                // texels whose centres lie inside the rectangle
                auto range = [](float lo, float hi, uint16_t size, uint16_t &mn, uint16_t &mx) {
                    int a = static_cast<int>(std::ceil(lo - 0.5f)), z = static_cast<int>(std::floor(hi - 0.5f));
                    if (a > z)
                        a = z = static_cast<int>(std::floor((lo + hi) * 0.5f));
                    mn = static_cast<uint16_t>(std::clamp(a, 0, size - 1));
                    mx = static_cast<uint16_t>(std::clamp(z, 0, size - 1));
                };
                HwState s = d.s;
                s.wms = s.wmt = 2u; // REGION_CLAMP
                range(b[0][4], b[0][5], s.tw, s.minu, s.maxu);
                range(b[0][6], b[0][7], s.th, s.minv, s.maxv);
                add(s, v + i, 6u);
            }
            if (i < d.count)
                add(d.s, v + i, d.count - i);
        }

        // The PS2 at 640x448 covers whole pixels: pixel X is drawn when its centre X + 0.5 is inside. Drawn larger, the
        // fraction of a pixel between an edge and the next pixel boundary gets pixels of its own, and the HUD's pieces
        // stop lining up: the radar map is scissored from pixel 27, the mask that hides its corners starts at x 27.4,
        // and at 1080p the map showed in a line of pixels between them. So the layer's vertices move to the pixel
        // boundaries the PS2's coverage gives (x' = ceil(x - 0.5)), each triangle's other values (STQ, colour, Z, fog)
        // re-evaluated there from the original triangle, so a covered pixel samples what it sampled before. Triangles
        // that cover nothing then are dropped. Returns the vertices kept from `start` on.
        static uint32_t snapToPixels(std::vector<HwVertex> &vs, size_t start, uint8_t mode)
        {
            // the first pixel an edge at x covers is ceil(x) on the GS (its pixels sample at integer positions); the
            // boundary of that pixel's area, in drawing coordinates, is half a pixel before it (pixelCentreOffset)
            const float o = pixelCentreOffset();
            auto snap = [o](float x) { return std::ceil(x - 0.5f + o) - o; };
            const uint32_t count = static_cast<uint32_t>(vs.size() - start);
            if (mode != 0 || count % 3u != 0u)
            {
                for (size_t i = start; i < vs.size(); ++i)
                {
                    vs[i].x = snap(vs[i].x);
                    vs[i].y = snap(vs[i].y);
                }
                return count;
            }
            size_t out = start;
            for (size_t i = start; i + 3 <= vs.size(); i += 3)
            {
                const HwVertex t[3] = {vs[i], vs[i + 1], vs[i + 2]};
                const double area = (double(t[1].x) - t[0].x) * (double(t[2].y) - t[0].y) - (double(t[2].x) - t[0].x) * (double(t[1].y) - t[0].y);
                float sx[3], sy[3];
                for (int k = 0; k < 3; ++k)
                {
                    sx[k] = snap(t[k].x);
                    sy[k] = snap(t[k].y);
                }
                const double snappedArea = (double(sx[1]) - sx[0]) * (double(sy[2]) - sy[0]) - (double(sx[2]) - sx[0]) * (double(sy[1]) - sy[0]);
                if (std::fabs(area) < 1e-6 || snappedArea == 0.0)
                    continue; // covers no pixel
                for (int k = 0; k < 3; ++k)
                {
                    // barycentric coordinates of the snapped position in the original triangle
                    const double px = sx[k] - t[0].x, py = sy[k] - t[0].y;
                    const double l1 = (px * (double(t[2].y) - t[0].y) - py * (double(t[2].x) - t[0].x)) / area;
                    const double l2 = (py * (double(t[1].x) - t[0].x) - px * (double(t[1].y) - t[0].y)) / area;
                    const double l0 = 1.0 - l1 - l2;
                    auto lerp3 = [&](float a, float b, float c) { return static_cast<float>(l0 * a + l1 * b + l2 * c); };
                    auto lerpByte = [&](uint8_t a, uint8_t b, uint8_t c) {
                        return static_cast<uint8_t>(std::clamp(std::lround(l0 * a + l1 * b + l2 * c), 0l, 255l));
                    };
                    HwVertex v = t[k];
                    v.x = sx[k];
                    v.y = sy[k];
                    v.z = std::clamp(lerp3(t[0].z, t[1].z, t[2].z), 0.0f, 1.0f);
                    v.s = lerp3(t[0].s, t[1].s, t[2].s);
                    v.t = lerp3(t[0].t, t[1].t, t[2].t);
                    v.q = lerp3(t[0].q, t[1].q, t[2].q);
                    v.r = lerpByte(t[0].r, t[1].r, t[2].r);
                    v.g = lerpByte(t[0].g, t[1].g, t[2].g);
                    v.b = lerpByte(t[0].b, t[1].b, t[2].b);
                    v.a = lerpByte(t[0].a, t[1].a, t[2].a);
                    v.fog = std::clamp(lerp3(t[0].fog, t[1].fog, t[2].fog), 0.0f, 1.0f);
                    vs[out + k] = v;
                }
                out += 3;
            }
            return static_cast<uint32_t>(out - start);
        }

        static float pixelCentreOffset() { return gsPixelCentreOffset(); }

        // ---- [gta-recomp] Native post effects (docs/NATIVE_RENDERER.md "Post effects") ----------------------------
        // VCS's bloom and trails are chains of draws through effect buffers inside VRAM (bloom: 256x256 at FBP 420 /
        // 452, trails: 512x512 at FBP 384; game-internals.md 6g). Recognised here, they run against buffers of our own
        // instead, with the same draws, shaders and blend states - so at 4:3 the result is the emulation's - and the
        // buffers widened by the display's widening w: positions in a buffer scale by w, texture coordinates into it
        // become u + (w - 1) * s * x (s: buffer texels per target unit at 4:3), so the bloom's +-1 texel taps and the
        // trails' warp offsets (in texels) cover the same distance on screen as at 4:3 instead of w times more.
        // PS2X_HW_POSTFX=0: the draws run as recorded; else the letters of those to run natively: b bloom, t trails,
        // c frame copies / motion blur (default all).
        static unsigned postNative() // bit 0 bloom, bit 1 trails, bit 2 frame copies
        {
            static const unsigned on = [] {
                const char *e = std::getenv("PS2X_HW_POSTFX");
                if (!e || !e[0])
                    return 7u;
                if (e[0] == '0')
                    return 0u;
                unsigned m = 0;
                for (const char *p = e; *p; ++p)
                    m |= *p == 'b' ? 1u : *p == 't' ? 2u : *p == 'c' ? 4u : 0u;
                return m;
            }();
            return on;
        }

        static bool blendIs(const HwState &s, unsigned a, unsigned b, unsigned c, unsigned d)
        {
            return s.abe && s.ba == a && s.bb == b && s.bc == c && s.bd == d;
        }

        const DrawCmd *drawAt(const Frame &f, size_t k) const
        {
            return k < f.cmds.size() && f.cmds[k].type == CmdType::Draw ? &f.draws[f.cmds[k].index] : nullptr;
        }

        struct PostItem
        {
            const DrawCmd *d;
            HwState s;              // the draw's state, texture size adjusted for a native buffer it reads
            uint32_t first;         // into m_postVerts
            rhi::Texture *target;   // a native buffer, or null: the draw's own render target
            rhi::Texture *texture;  // a native buffer read instead of the draw's texture, or null
            float targetScaleX = 1.0f, targetScaleY = 1.0f; // [gta-recomp] a native target's pixels per buffer unit
        };

        // Adds a draw to the pass list: its vertices copied into m_postVerts, positions widened when it draws into a
        // native buffer, texture coordinates remapped when it reads one (texWBase: that buffer's width at 4:3).
        // [gta-recomp] targetScale: the native target's pixels per unit (gsHwSetPostFullResolution, else 1); texScale:
        // the native texture's, its texture coordinates (in units) scaled to its texels, region clamps with them.
        void postAdd(std::vector<PostItem> &items, const Frame &f, const DrawCmd *d, rhi::Texture *target, rhi::Texture *texture,
                     float w, float texWBase, float targetScaleX = 1.0f, float targetScaleY = 1.0f, float texScaleX = 1.0f,
                     float texScaleY = 1.0f)
        {
            PostItem it{d, d->s, static_cast<uint32_t>(m_postVerts.size()), target, texture, targetScaleX, targetScaleY};
            const float targetUnits = static_cast<float>(d->s.fbw) * 64.0f; // target width at 4:3
            const float slope = texture ? texWBase / targetUnits : 0.0f;
            const float su = d->s.fst ? 1.0f : static_cast<float>(d->s.tw);
            if (texture)
            {
                it.s.tw = static_cast<uint16_t>(texture->desc().width);
                it.s.th = static_cast<uint16_t>(texture->desc().height);
                if (texScaleX != 1.0f && it.s.wms == 2u) // REGION_CLAMP in texels
                {
                    it.s.minu = static_cast<decltype(it.s.minu)>(std::lround(d->s.minu * texScaleX));
                    it.s.maxu = static_cast<decltype(it.s.maxu)>(std::lround((d->s.maxu + 1.0f) * texScaleX) - 1);
                }
                if (texScaleY != 1.0f && it.s.wmt == 2u)
                {
                    it.s.minv = static_cast<decltype(it.s.minv)>(std::lround(d->s.minv * texScaleY));
                    it.s.maxv = static_cast<decltype(it.s.maxv)>(std::lround((d->s.maxv + 1.0f) * texScaleY) - 1);
                }
            }
            for (uint32_t i = 0; i < d->count; ++i)
            {
                HwVertex v = f.vertices[d->first + i];
                if (texture)
                {
                    const float u = (v.s / v.q * su + (w - 1.0f) * slope * v.x) * texScaleX; // texels
                    v.s = d->s.fst ? u : u / static_cast<float>(it.s.tw) * v.q;
                    if (d->s.fst)
                        v.t *= texScaleY;
                    else
                        v.t = v.t / v.q * static_cast<float>(d->s.th) * texScaleY / static_cast<float>(it.s.th) * v.q;
                }
                if (target)
                    v.x *= w;
                m_postVerts.push_back(v);
            }
            items.push_back(it);
        }

        rhi::Texture *postBuffer(std::unique_ptr<rhi::Texture> &t, uint32_t w, uint32_t h, const char *name)
        {
            if (!t || t->desc().width != w || t->desc().height != h)
            {
                endPass();
                t = m_dev.createTexture({w, h, rhi::Format::RGBA8, rhi::UsageRenderTarget | rhi::UsageSampled, name});
            }
            return t.get();
        }

        void postRun(const std::vector<PostItem> &items, float w, bool log, const char *what)
        {
            const size_t bytes = m_postVerts.size() * sizeof(HwVertex);
            if (!m_postVb || m_postVbCapacity < bytes)
            {
                m_postVbCapacity = std::max<size_t>(bytes + bytes / 2, 64u << 10);
                m_postVb = m_dev.createBuffer({m_postVbCapacity, rhi::BufferUsage::Vertex, true, "gs post vertices"});
            }
            if (!m_postVb)
                return;
            m_dev.updateBuffer(*m_postVb, m_postVerts.data(), bytes);
            m_dev.pushMarker(what);
            for (const PostItem &it : items)
            {
                hudSceneDraw(it.d->s.fbp);
                LayerTarget t;
                t.color = it.target;
                t.scaleX = it.targetScaleX, t.scaleY = it.targetScaleY;
                t.scissorScaleX = it.target ? w : 1.0f;
                t.opaque = false;
                t.texture = it.texture;
                t.vertices = m_postVb.get();
                draw(it.s, it.first, it.d->count, nullptr, &t);
            }
            m_dev.popMarker();
            if (log)
                std::fprintf(stderr, "[draw] native %s: %zu draws, widening %.3f\n", what, items.size(), w);
        }

        // what the recorded chain leaves in the effect buffers (VRAM) for later readers: the native buffer, squeezed
        void postWriteBack(rhi::Texture *native, uint32_t fbp, uint32_t fbw, uint32_t w, uint32_t h)
        {
            Rt &rt = rtFor(fbp, fbw, h);
            rt.dirty = true;
            blit(*native, {0.0f, 0.0f, 1.0f, 1.0f}, *rt.color, 0, 0, px(static_cast<float>(w), rt.scale.x), px(static_cast<float>(h), rt.scale.y),
                 false, false);
        }

        // [sa] the heat haze's draw: small squares (its first primitive under 128 GS pixels wide and high; HeatHazeFX's squares
        // are at most 100 x 60), where the speed blur covers the screen
        static bool smallSquares(const Frame &f, const DrawCmd &d)
        {
            if (d.count < 3u || d.first + 3u > f.vertices.size())
                return false;
            const HwVertex *v = f.vertices.data() + d.first;
            const float w = std::max({v[0].x, v[1].x, v[2].x}) - std::min({v[0].x, v[1].x, v[2].x});
            const float h = std::max({v[0].y, v[1].y, v[2].y}) - std::min({v[0].y, v[1].y, v[2].y});
            return w < 128.0f && h < 128.0f;
        }

        size_t nativePost(const Frame &f, size_t ci, bool log)
        {
            const unsigned on = postNative();
            if (on & 1u)
                if (const size_t n = nativeBloom(f, ci, log))
                    return n;
            if (on & 2u)
                if (const size_t n = nativeTrails(f, ci, log))
                    return n;
            return (on & 4u) ? nativeFrameCopy(f, ci, log) : 0u;
        }

        // [gta-recomp] The motion blur ("light trails", game-internals.md 6g) blends the previous shown picture into the
        // new one at FIX 16, once per frame: on the PS2 a ghost one frame - 33 ms - behind. Above 30 fps the same blend
        // per frame put the ghost a few ms behind, inside the object's own edge, and the trails were gone (144 fps: ~5x
        // shorter). The history keeps the finished pictures (each a copy of the frame target taken where the game copies
        // it into the shown buffer) with the time their frame was built; the blend reads the one nearest to a PS2 frame
        // before its own frame instead of the last one. Each kept picture holds its own blend, so the trail is the PS2's
        // at any frame rate: 12.5% at 33 ms, 1.6% at 66 ms. At 30 fps the nearest is the last picture: the shown buffer
        // is read as before. PS2X_HW_BLUR_HISTORY=0: the last picture at any frame rate (before 2026-11-13).
        static bool blurHistoryOn()
        {
            static const bool on = [] {
                const char *e = std::getenv("PS2X_HW_BLUR_HISTORY");
                return !(e && e[0] == '0');
            }();
            return on && !g_reducedPostFx.load(std::memory_order_relaxed); // gsHwSetReducedPostFx: as before
        }
        static constexpr int64_t kPs2FrameNs = 33366667; // NTSC: two fields of 59.94 Hz
        // the motion blur's strength above 30 fps or 1x, over the game's (nativeFrameCopy)
        static float blurStrength()
        {
            static const float k = [] {
                const char *e = std::getenv("PS2X_HW_BLUR_STRENGTH");
                const float v = e && e[0] ? static_cast<float>(std::atof(e)) : 0.75f;
                return std::clamp(v, 0.0f, 2.0f);
            }();
            return k;
        }

        struct BlurPicture
        {
            std::unique_ptr<rhi::Texture> tex;
            int64_t ns = 0; // when the frame that finished this picture was built; 0: free
            Scale scale;
        };

        // the frame target's finished picture (frame `src`, built at m_blurLastNs) kept, at the copy into the shown buffer
        void blurHistoryKeep(const Frame &f, Rt &src, uint32_t srcFbp, uint32_t shownFbp)
        {
            if (!blurHistoryOn() || f.builtNs <= 0 || m_replaying) // [sa] a frame drawn again (interpolation) is not kept
                return;
            const int64_t pictureNs = m_blurLastNs;
            if (srcFbp != m_blurSrcFbp || shownFbp != m_blurShownFbp)
                for (BlurPicture &p : m_blurHistory) // another pair of buffers: start over
                    p.ns = 0;
            m_blurSrcFbp = srcFbp, m_blurShownFbp = shownFbp, m_blurLastNs = f.builtNs, m_blurShownNs = pictureNs;
            if (pictureNs <= 0)
                return;
            // the slot to fill: a free one, else the oldest. A picture more than a PS2 frame and a quarter older than this
            // one is never the nearest again (the next blends want a PS2 frame before frames newer than this): free
            BlurPicture *slot = nullptr;
            for (BlurPicture &p : m_blurHistory)
            {
                if (p.ns && pictureNs - p.ns > kPs2FrameNs + kPs2FrameNs / 4)
                    p.ns = 0;
                if (!slot || (slot->ns && (!p.ns || p.ns < slot->ns)))
                    slot = &p;
            }
            if (!slot || (slot->ns && m_blurHistory.size() < 24u)) // grows with the frame rate (144 fps: 6-7 in use)
                slot = &m_blurHistory.emplace_back();
            rhi::Texture &from = readable(src);
            const rhi::TextureDesc &d = from.desc();
            if (!slot->tex || slot->tex->desc().width != d.width || slot->tex->desc().height != d.height)
            {
                endPass();
                slot->tex = m_dev.createTexture({d.width, d.height, rhi::Format::RGBA8, rhi::UsageSampled, "gs blur history"});
                if (!slot->tex)
                {
                    slot->ns = 0;
                    return;
                }
            }
            endPass();
            m_dev.copyTexture(*slot->tex, 0, 0, from, 0, 0, d.width, d.height);
            slot->ns = pictureNs;
            slot->scale = src.scale;
        }

        // the kept picture for the blend of frame f reading the shown buffer: the one finished nearest to a PS2 frame
        // before f; null when that is the newest (the shown buffer holds it) or none fits
        rhi::Texture *blurHistoryPick(const Frame &f, const HwState &s, const Rt &shown)
        {
            if (!blurHistoryOn() || f.builtNs <= 0 || s.rtFbp != m_blurShownFbp || s.fbp != m_blurSrcFbp)
                return nullptr;
            const int64_t want = f.builtNs - kPs2FrameNs;
            const BlurPicture *best = nullptr;
            for (const BlurPicture &p : m_blurHistory)
                if (p.ns && p.tex && p.scale == shown.scale && p.ns < m_blurShownNs &&
                    (!best || std::llabs(p.ns - want) < std::llabs(best->ns - want)))
                    best = &p;
            // the shown buffer holds the picture finished at m_blurShownNs: read it (as before) unless an older one is nearer
            // At 30 fps and a little above (the shown picture 3/4 of a PS2 frame old or more) it is read as before; at a
            // 30 fps cap only a frame that comes early after a hitch (~1%) reads an older picture
            m_blurAgeNs = m_blurShownNs > 0 ? f.builtNs - m_blurShownNs : 0;
            if (!best || m_blurShownNs <= 0 || m_blurAgeNs >= kPs2FrameNs * 3 / 4 ||
                std::llabs(m_blurShownNs - want) <= std::llabs(best->ns - want))
                return nullptr;
            m_blurAgeNs = f.builtNs - best->ns;
            return best->tex.get();
        }

        // every 10 s: the blends, how many read the history, the ghost's mean age (the PS2: 33 ms)
        void blurHistoryStats(bool fromHistory)
        {
            ++m_blurBlends;
            m_blurFromHistory += fromHistory ? 1u : 0u;
            m_blurAgeSumMs += m_blurAgeNs / 1e6;
            const int64_t now = steadyNs();
            if (!m_blurStatsNs)
                m_blurStatsNs = now;
            if (now - m_blurStatsNs < 10'000'000'000ll)
                return;
            std::fprintf(stderr, "[gs-hw] motion blur: %llu blends, %llu from the history (%zu pictures kept), ghost %.1f ms behind\n",
                         (unsigned long long)m_blurBlends, (unsigned long long)m_blurFromHistory, m_blurHistory.size(),
                         m_blurAgeSumMs / static_cast<double>(m_blurBlends));
            m_blurBlends = m_blurFromHistory = 0;
            m_blurAgeSumMs = 0.0;
            m_blurStatsNs = now;
        }

        // Frame copy / motion blur: a full-screen 1:1 read of another 640-wide target, u = x + 0.5 (on the GS an exact
        // copy), which the game draws as 40 strips. A plain copy (the shown buffer) becomes a texture copy; a blended
        // one (motion blur: the previous picture at FIX 16, colour 127/128) one full-screen quad with the draw's state.
        size_t nativeFrameCopy(const Frame &f, size_t ci, bool log)
        {
            const DrawCmd *d = drawAt(f, ci);
            if (!d || d->count < 3u)
                return 0;
            const HwState &s = d->s;
            if (std::getenv("MB_DBG") && s.tme && s.texIsRt && d->count >= 3u) // TEMP
            if (!s.tme || !s.texIsRt || s.rtFull != 1u || !s.fst || s.fbw != 10u || s.rtFbp == s.fbp || s.rtOx || s.rtOy || s.fbmsk ||
                s.mode != 0u || s.scx0 != 0u || s.scy0 != 0u || s.scx1 < 639u || s.scy1 < 447u)
                return 0;
            auto src = m_rts.find(s.rtFbp);
            if (src == m_rts.end() || !src->second.color)
                return 0;
            // the whole screen, texel = position + 0.5
            const HwVertex *v = f.vertices.data() + d->first;
            float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
            bool mapped = true;
            for (uint32_t i = 0; i < d->count && mapped; ++i)
            {
                x0 = std::min(x0, v[i].x), x1 = std::max(x1, v[i].x), y0 = std::min(y0, v[i].y), y1 = std::max(y1, v[i].y);
                mapped = std::fabs(v[i].s - v[i].x - 0.5f) < 0.01f && std::fabs(v[i].t - v[i].y - 0.5f) < 0.01f &&
                         std::memcmp(&v[i].r, &v[0].r, 4) == 0;
            }
            if (!mapped || x0 > 0.0f || y0 > 0.0f || x1 < 640.0f || y1 < 448.0f)
                return 0;
            // [sa] PS2X_HW_SKIP bit 8 (diagnostics): the blended frame copy (SA: FBP 210 added over the frame) is consumed, not drawn
            static const bool skipBlend = (std::getenv("PS2X_HW_SKIP") ? std::strtoul(std::getenv("PS2X_HW_SKIP"), nullptr, 0) : 0u) & 8u;
            // [sa] gsHwSetMotionBlurMode(0): the same, as a setting (Graphics > Motion blur: Off)
            const int blurMode = g_motionBlurMode.load(std::memory_order_relaxed);
            if ((skipBlend || blurMode == 0) && s.abe)
            {
                g_mbConsumed.fetch_add(1, std::memory_order_relaxed);
                return 1;
            }
            if (s.abe)
                g_mbDrawn.fetch_add(1, std::memory_order_relaxed);
            const bool decal = s.tfx == 1u && s.tcc;
            const bool plain = !s.abe && !s.ate && !s.fge && decal && (!s.zte || (s.ztst == 1u && s.zmsk));
            Rt &dst = rtFor(s.fbp, s.fbw, s.scy1 + 1u);
            hudOnDraw(s);
            if (plain)
                blurHistoryKeep(f, src->second, s.rtFbp, s.fbp); // [gta-recomp] the finished picture, for the motion blur
            if (plain && dst.scale == src->second.scale && dst.samples == 1u) // a multisampled copy is drawn (below)
            {
                rhi::Texture &from = readable(src->second);
                endPass();
                const uint32_t w = std::min(px(640.0f, dst.scale.x), std::min(dst.color->desc().width, from.desc().width));
                const uint32_t h = std::min(px(448.0f, dst.scale.y), std::min(dst.color->desc().height, from.desc().height));
                m_dev.copyTexture(*dst.color, 0, 0, from, 0, 0, w, h);
                dst.dirty = true;
                dst.extW = std::max(dst.extW, w), dst.extH = std::max(dst.extH, h); // [gta-recomp] passArea
                if (log)
                    std::fprintf(stderr, "[draw] native frame copy %u -> %u\n", s.rtFbp, s.fbp);
                return 1;
            }
            // one quad over the screen with the draw's own state and colour
            m_postVerts.clear();
            const float xs[6] = {0, 640, 0, 640, 640, 0}, ys[6] = {0, 0, 448, 0, 448, 448};
            for (int i = 0; i < 6; ++i)
            {
                HwVertex q = v[0];
                q.x = xs[i], q.y = ys[i], q.s = xs[i] + 0.5f, q.t = ys[i] + 0.5f, q.q = 1.0f;
                m_postVerts.push_back(q);
            }
            const size_t bytes = m_postVerts.size() * sizeof(HwVertex);
            if (!m_postVb || m_postVbCapacity < bytes)
            {
                m_postVbCapacity = std::max<size_t>(bytes + bytes / 2, 64u << 10);
                m_postVb = m_dev.createBuffer({m_postVbCapacity, rhi::BufferUsage::Vertex, true, "gs post vertices"});
            }
            if (!m_postVb)
                return 0;
            m_dev.updateBuffer(*m_postVb, m_postVerts.data(), bytes);
            LayerTarget t;
            t.opaque = false;
            t.vertices = m_postVb.get();
            HwState bs = s;
            if (s.abe)
            {
                t.rtTexture = blurHistoryPick(f, s, src->second); // [gta-recomp] a PS2 frame back, not one frame
                // [gta-recomp] Above the PS2's 30 fps (the history in use) or its resolution, the ghost is a sharp copy
                // over a smooth, sharp picture - at speed it stood out more than the PS2's, whose 640x448 picture and
                // 30 fps judder softened it. There its strength (FIX 16, 12.5%) is scaled by PS2X_HW_BLUR_STRENGTH
                // (default 0.75: FIX 12, ~9.4%; 1 = the PS2's everywhere). At 30 fps and 1x it is the game's own.
                const Scale &sc = src->second.scale;
                if (blurMode == 2 && s.bc == 2u) // [sa] Strong: three times the game's blend, at any frame rate / resolution
                    bs.fix = static_cast<decltype(bs.fix)>(std::min(127l, std::lround(static_cast<float>(s.fix) * 3.0f)));
                else if (s.bc == 2u && (t.rtTexture || sc.x > 1.01f || sc.y > 1.01f) && !g_reducedPostFx.load(std::memory_order_relaxed))
                    bs.fix = static_cast<decltype(bs.fix)>(std::lround(static_cast<float>(s.fix) * blurStrength()));
            }
            draw(bs, 0u, 6u, nullptr, &t);
            if (log)
                std::fprintf(stderr, "[draw] native frame %s %u -> %u fix %u%s\n", s.abe ? "blend" : "copy (quad)", s.rtFbp, s.fbp,
                             bs.fix, t.rtTexture ? " (from the blur history)" : "");
            if (s.abe)
                blurHistoryStats(t.rtTexture != nullptr);
            return 1;
        }

        // Bloom: downsample the frame into a 256x256 buffer, subtract a threshold, n passes of a 4-tap cross blur
        // (ping-pong: clear, add the taps), added back into the frame.
        size_t nativeBloom(const Frame &f, size_t ci, bool log)
        {
            const DrawCmd *down = drawAt(f, ci);
            if (!down || !down->s.tme || !down->s.texIsRt || down->s.abe || down->s.fbw != 4u || down->s.rtFbp == down->s.fbp)
                return 0;
            const uint32_t frame = down->s.rtFbp, first = down->s.fbp;
            const DrawCmd *thr = drawAt(f, ci + 1);
            if (!thr || thr->s.fbp != first || thr->s.tme || !blendIs(thr->s, 2u, 0u, 2u, 1u))
                return 0;
            std::vector<std::pair<const DrawCmd *, const DrawCmd *>> passes; // (clear, taps)
            size_t k = ci + 2;
            uint32_t last = first;
            for (;;)
            {
                const DrawCmd *clr = drawAt(f, k), *taps = drawAt(f, k + 1);
                if (!clr || !taps || clr->s.tme || clr->s.fbw != 4u || !blendIs(clr->s, 0u, 2u, 2u, 2u))
                    break;
                if (taps->s.fbp != clr->s.fbp || !taps->s.tme || !taps->s.texIsRt || taps->s.rtFbp != last || !blendIs(taps->s, 0u, 2u, 2u, 1u))
                    break;
                passes.push_back({clr, taps});
                last = clr->s.fbp;
                k += 2;
            }
            const DrawCmd *add = drawAt(f, k);
            if (passes.empty() || !add || add->s.fbp != frame || !add->s.tme || !add->s.texIsRt || add->s.rtFbp != last ||
                !blendIs(add->s, 0u, 2u, 2u, 1u))
                return 0;
            const float w = std::max(1.0f, g_aspectWidening.load(std::memory_order_relaxed));
            const uint32_t bw = static_cast<uint32_t>(std::lround(256.0f * w)), bh = 256u;
            rhi::Texture *bufs[2] = {postBuffer(m_postBloom[0], bw, bh, "gs post bloom 0"), postBuffer(m_postBloom[1], bw, bh, "gs post bloom 1")};
            if (!bufs[0] || !bufs[1])
                return 0;
            const uint32_t other = passes[0].first->s.fbp == first ? passes[0].second->s.rtFbp : passes[0].first->s.fbp;
            auto buf = [&](uint32_t fbp) { return fbp == first ? bufs[0] : bufs[1]; };
            m_postVerts.clear();
            std::vector<PostItem> items;
            postAdd(items, f, down, buf(first), nullptr, w, 0.0f);
            postAdd(items, f, thr, buf(first), nullptr, w, 0.0f);
            for (const auto &[clr, taps] : passes)
            {
                postAdd(items, f, clr, buf(clr->s.fbp), nullptr, w, 0.0f);
                postAdd(items, f, taps, buf(taps->s.fbp), buf(taps->s.rtFbp), w, 256.0f);
            }
            postAdd(items, f, add, nullptr, buf(last), w, 256.0f);
            postRun(items, w, log, "bloom");
            postWriteBack(buf(first), first, 4u, 256u, 256u);
            if (other != first)
                postWriteBack(buf(other), other, 4u, 256u, 256u);
            return k + 1 - ci;
        }

        // Trails: downsample the frame into a 512x512 buffer, blend it back through warped strips (FIX ~8) and add it
        // with a tint.
        size_t nativeTrails(const Frame &f, size_t ci, bool log)
        {
            const DrawCmd *down = drawAt(f, ci);
            if (!down || !down->s.tme || !down->s.texIsRt || down->s.abe || down->s.fbw != 8u || down->s.rtFbp == down->s.fbp)
                return 0;
            const uint32_t frame = down->s.rtFbp, buffer = down->s.fbp;
            auto back = [&](const DrawCmd *d) { return d && d->s.fbp == frame && d->s.tme && d->s.texIsRt && d->s.rtFbp == buffer; };
            const DrawCmd *blend = drawAt(f, ci + 1);
            if (!back(blend) || !blendIs(blend->s, 0u, 1u, 2u, 1u))
                return 0;
            const DrawCmd *tint = drawAt(f, ci + 2);
            if (!back(tint) || !blendIs(tint->s, 0u, 2u, 2u, 1u))
                tint = nullptr;
            const float w = std::max(1.0f, g_aspectWidening.load(std::memory_order_relaxed));
            const uint32_t th = std::max<uint32_t>(down->s.scy1, 1u);
            // [gta-recomp] [lcs] gsHwSetPostFullResolution: the buffer as many pixels as the frame target (at least its
            // PS2 size), the downsample reading the frame at full resolution (sampleRtFull, bilinear at the target's
            // pixels). REGION_REPEAT reads (masks in PS2 texels) keep the PS2 size.
            float bsx = 1.0f, bsy = 1.0f;
            const uint32_t baseW = static_cast<uint32_t>(std::lround(512.0f * w));
            if (g_postFullRes.load(std::memory_order_relaxed) && blend->s.wms != 3u && blend->s.wmt != 3u &&
                (!tint || (tint->s.wms != 3u && tint->s.wmt != 3u)))
                if (auto fr = m_rts.find(frame); fr != m_rts.end() && fr->second.color)
                {
                    const float fw = 640.0f * fr->second.scale.x, fh = 448.0f * fr->second.scale.y; // the frame's pixels
                    bsx = std::max(1.0f, std::round(fw) / static_cast<float>(baseW));
                    bsy = std::max(1.0f, std::round(fh) / static_cast<float>(th));
                }
            const uint32_t bw = static_cast<uint32_t>(std::lround(baseW * bsx)), bh = static_cast<uint32_t>(std::lround(th * bsy));
            rhi::Texture *t = postBuffer(m_postTrails, bw, bh, "gs post trails");
            if (!t)
                return 0;
            m_postVerts.clear();
            std::vector<PostItem> items;
            postAdd(items, f, down, t, nullptr, w, 0.0f, bsx, bsy);
            if (bsx != 1.0f || bsy != 1.0f)
                items.back().s.rtFull = 1u; // the frame read at its own resolution, not once per PS2 texel
            postAdd(items, f, blend, nullptr, t, w, 512.0f, 1.0f, 1.0f, bsx, bsy);
            if (tint)
                postAdd(items, f, tint, nullptr, t, w, 512.0f, 1.0f, 1.0f, bsx, bsy);
            postRun(items, w, log, "trails");
            postWriteBack(t, buffer, 8u, 512u, th);
            return tint ? 3u : 2u;
        }

        // the HUD layers' bookkeeping for a draw into the frame's buffers: a new scene makes the target's layer stale; a
        // plain copy of another buffer takes its HUD along (VCS draws into one buffer and copies the finished frame into
        // the displayed one at the start of the next)
        void hudOnDraw(const HwState &ds)
        {
            hudSceneDraw(ds.fbp);
            if (ds.tme && ds.texIsRt && !ds.abe && ds.rtFbp != ds.fbp) // [gta-recomp] a copy takes its picture's shape along
                if (auto it = m_shapeOf.find(ds.rtFbp); it != m_shapeOf.end())
                    m_shapeOf[ds.fbp] = it->second;
            if (ds.tme && ds.texIsRt && !ds.abe && ds.rtFbp != ds.fbp && !m_hud.empty())
                if (auto it = m_hud.find(ds.rtFbp); it != m_hud.end() && !it->second.stale)
                {
                    it->second.closed = true; // the copied frame is finished: the next HUD draw starts afresh
                    HudLayer copy = it->second;
                    copy.closed = false;
                    m_hud[ds.fbp] = std::move(copy);
                }
        }

        // [sa] P3 (gsHwSetHudless, docs/UPSCALING.md "The HUD after the upscaler"): the picture as it is just before the game's
        // HUD, kept for the upscaler / frame generation. Before a draw of the game's 2D (PATH2, or PATH1 Im2D / CFont / sprites,
        // not reading a render target) into a frame target of a 3D frame, with no snapshot of that target since its last other
        // drawing: the target copied (the copy goes on to the next frame's buffer with a plain buffer copy). Any other drawing
        // into the target (3D, a clear, the colour grade) drops it, so the snapshot is always the last moment before the 2D.
        void hudlessBeforeDraw(const Frame &f, const DrawCmd &d)
        {
            if (!g_hudless.load(std::memory_order_relaxed))
                return;
            const HwState &ds = d.s;
            const uint32_t path = gsDrawSourcePath(d.source);
            const bool twoD = f.had3d && !ds.texIsRt && ds.fbw == 10u && (path == 2u || gsDrawSourceIm2D(d.source) || gsDrawSourceSprite(d.source));
            if (!twoD)
            {
                // a plain copy of the snapshot's buffer into another one carries the snapshot along
                if (m_hlValid && ds.tme && ds.texIsRt && !ds.abe && ds.rtFbp == m_hlFbp && ds.fbp != m_hlFbp)
                    m_hlFbp = ds.fbp;
                else
                    hudlessScene(ds.fbp);
                return;
            }
            if (m_hlValid && m_hlFbp == ds.fbp)
                return;
            auto it = m_rts.find(ds.fbp);
            if (it == m_rts.end() || !it->second.color)
                return;
            endPass();
            rhi::Texture &src = readable(it->second);
            const rhi::TextureDesc &sd = src.desc();
            if (!m_hlTex || m_hlTex->desc().width != sd.width || m_hlTex->desc().height != sd.height)
                m_hlTex = m_dev.createTexture({sd.width, sd.height, rhi::Format::RGBA8, rhi::UsageRenderTarget | rhi::UsageSampled, "gs hudless"});
            if (!m_hlTex)
                return;
            m_dev.copyTexture(*m_hlTex, 0, 0, src, 0, 0, sd.width, sd.height);
            m_hlValid = true;
            m_hlFbp = ds.fbp;
            g_hudlessShots.fetch_add(1, std::memory_order_relaxed);
        }
        void hudlessScene(uint32_t fbp)
        {
            if (m_hlValid && fbp == m_hlFbp)
                m_hlValid = false;
        }

        void hudSceneDraw(uint32_t fbp)
        {
            m_shapeOf[fbp] = m_execWide; // [gta-recomp] drawn for the executing frame's shape
            if (!m_hud.empty())
                if (auto it = m_hud.find(fbp); it != m_hud.end())
                    it->second.stale = true;
        }

        // the layer over m_display, which shows the buffer from PS2 pixel (displayX, displayY)
        void drawHudLayer(const HudLayer &layer, uint32_t displayX, uint32_t displayY)
        {
            const size_t bytes = layer.vertices.size() * sizeof(HwVertex);
            if (!bytes || !m_display)
                return;
            const std::vector<HwVertex> *vertices = &layer.vertices;
            if (displayX || displayY)
            {
                m_hudShifted = layer.vertices;
                for (HwVertex &v : m_hudShifted)
                {
                    v.x -= static_cast<float>(displayX);
                    v.y -= static_cast<float>(displayY);
                }
                vertices = &m_hudShifted;
            }
            if (!m_hudVb || m_hudVbCapacity < bytes)
            {
                m_hudVbCapacity = std::max<size_t>(bytes + bytes / 2, 256u << 10);
                m_hudVb = m_dev.createBuffer({m_hudVbCapacity, rhi::BufferUsage::Vertex, true, "gs hud vertices"});
            }
            if (!m_hudVb)
                return;
            m_dev.updateBuffer(*m_hudVb, vertices->data(), bytes);
            const uint32_t w = m_display->desc().width, h = m_display->desc().height;
            if (!m_hudDepth || m_hudDepth->desc().width != w || m_hudDepth->desc().height != h)
            {
                endPass();
                m_hudDepth = m_dev.createTexture({w, h, rhi::Format::D32F, rhi::UsageDepth, "gs hud depth"});
            }
            if (!m_hudDepth)
                return;
            // the game clears Z to 0 just before its HUD (a full-screen Z-only draw); the HUD's depth tests start there
            fill(nullptr, m_hudDepth.get(), 0, 0, w, h, {0, 0, 0, 0}, 0.0f);
            LayerTarget t;
            t.color = m_display.get();
            t.depth = m_hudDepth.get();
            t.scaleX = static_cast<float>(w) / static_cast<float>(std::max(m_displayW, 1u));
            t.scaleY = static_cast<float>(h) / static_cast<float>(std::max(m_displayH, 1u));
            t.originX = static_cast<int>(displayX);
            t.originY = static_cast<int>(displayY);
            m_dev.pushMarker("gs hud layer");
            for (const DrawCmd &d : layer.draws)
            {
                t.squeezePivot = d.hudPivot;
                t.squeeze = d.hudSqueeze;
                t.squeezePivotY = d.hudPivotY;
                t.squeezeY = d.hudSqueezeY;
                t.userK = d.userScale; // [gta-recomp] [android] the player's HUD layout (appendHudDraw: x * k + ax)
                t.userX = d.userDX;
                t.userY = d.userDY;
                draw(d.s, d.first, d.count, nullptr, &t);
            }
            m_dev.popMarker();
            endPass();
        }

        // [gta-recomp] A constant buffer written only when its contents change: consecutive draws often share them (a
        // model's meshes its world constants, a run of draws its draw state). Each write was a new slice and descriptor
        // push per draw on Vulkan and a Map(DISCARD) on D3D11, and on the GPU a constant reload (PERFORMANCE.md 26).
        // `last` holds what the buffer has now. PS2X_HW_CB_DEDUPE=0: every draw writes, as before; PS2X_HW_CB_LOG=1:
        // writes and skips every 5 s.
        void updateConstants(rhi::Buffer &buffer, const void *data, size_t size, std::vector<uint8_t> &last, int which)
        {
            static const bool dedupe = [] {
                const char *e = std::getenv("PS2X_HW_CB_DEDUPE");
                return !(e && *e == '0');
            }();
            static const bool log = std::getenv("PS2X_HW_CB_LOG") != nullptr;
            const bool same = dedupe && last.size() == size && std::memcmp(last.data(), data, size) == 0;
            if (log)
            {
                static uint64_t n[2][2] = {};
                static auto since = ps2x::hostNow();
                ++n[which][same ? 1 : 0];
                if (ps2x::hostNow() - since > std::chrono::seconds(5))
                {
                    since = ps2x::hostNow();
                    std::fprintf(stderr, "[gs-hw] constants: draw %llu written, %llu skipped; world %llu written, %llu skipped\n",
                                 (unsigned long long)n[0][0], (unsigned long long)n[0][1], (unsigned long long)n[1][0],
                                 (unsigned long long)n[1][1]);
                    std::memset(n, 0, sizeof(n));
                }
            }
            if (same)
                return;
            m_dev.updateBuffer(buffer, data, size);
            last.assign(static_cast<const uint8_t *>(data), static_cast<const uint8_t *>(data) + size);
        }

        void draw(const HwState &s, uint32_t first, uint32_t count, const NativeDrawCmd *native, const LayerTarget *layer = nullptr)
        {
            rhi::Buffer *vertices = layer ? (layer->vertices ? layer->vertices : m_hudVb.get()) : m_vb.get();
            uint32_t vertexOffset = 0;
            if (native && !layer && s.fbw == 10u && s.zte && !s.zmsk) // [gta-recomp] dual world: the frame's projection
                dwProjection(*native);
            if (native && native->transient)
            {
                vertices = m_nativeVb.get();
                vertexOffset = native->transientOffset;
                if (vertices)
                    updateConstants(*m_worldCb, native->constants, sizeof(native->constants), m_worldCbLast, 1);
            }
            else if (native)
            {
                auto mesh = m_meshes.find(native->meshKey);
                vertices = mesh != m_meshes.end() ? mesh->second.get() : nullptr;
                if (vertices)
                    updateConstants(*m_worldCb, native->constants, sizeof(native->constants), m_worldCbLast, 1);
            }
            if (!count || !vertices)
            {
                if (native)
                    ++m_natSkipped; // [sa] a native draw dropped: its mesh / vertex buffer is not there (burst.txt skip=)
                return;
            }
            // [gta-recomp] ZTST ALWAYS without Z writes needs no depth buffer (the effect buffers carry the frame's ZBP)
            const bool depthOn = s.zte != 0u && !(s.ztst == 1u && s.zmsk);
            rhi::Texture *colorTarget = nullptr, *depthTarget = nullptr;
            float targetW = 0.0f, targetH = 0.0f; // PS2 pixels
            Scale targetScale;
            const LayerTarget *target = layer && layer->color ? layer : nullptr; // a target other than the draw's own
            Rt *drawRt = nullptr; // [gta-recomp] passArea
            Depth *drawDepth = nullptr; // [sa] motion vectors (recordMotion)
            if (target)
            {
                colorTarget = target->color;
                depthTarget = depthOn ? target->depth : nullptr;
                targetW = static_cast<float>(target->color->desc().width) / target->scaleX;
                targetH = static_cast<float>(target->color->desc().height) / target->scaleY;
            }
            else
            {
                if (depthOn && s.fbw == 10u) // [gta-recomp] msaa3dOnly
                    noteMsaa3d(s.fbp);
                Rt &rt = rtFor(s.fbp, s.fbw, s.scy1 + 1u);
                Depth *depth = nullptr;
                if (depthOn)
                {
                    // D3D binds a depth buffer only with a colour target of the same size: grow whichever is smaller
                    depth = &depthFor(s.zbp, rt.w, rt.h, rt.scale, rt.samples);
                    growRt(rt, depth->w, depth->h, rt.scale, rt.samples);
                    if (!s.zmsk)
                    {
                        dwBeforeDraw(s, rt, depth); // [gta-recomp] dual world: the world complete before the HUD's Z clear
                        m_dwDepthOf[s.fbp] = depth; // [gta-recomp] dual world: the frame's depth buffer (dualWorld)
                        ++m_dwZDraws[s.fbp];
                    }
                }
                rt.dirty = true;
                drawRt = &rt;
                drawDepth = depth;
                colorTarget = rt.color.get();
                depthTarget = depth ? depth->tex.get() : nullptr;
                targetW = static_cast<float>(rt.w);
                targetH = static_cast<float>(rt.h);
                targetScale = rt.scale;
            }

            // texture: decoded VRAM, another render target, or this target itself (sampled from a copy)
            rhi::Texture *tex = nullptr;
            Scale rtScale; // the render target read: its pixels per PS2 pixel
            const bool plainTexture = layer && layer->texture; // a native buffer, read like decoded VRAM
            if (s.tme && plainTexture)
                tex = layer->texture;
            else if (s.tme)
            {
                if (s.texIsRt)
                {
                    auto it = m_rts.find(s.rtFbp);
                    if (it != m_rts.end())
                    {
                        rtScale = it->second.scale;
                        if (layer && layer->rtTexture)
                            tex = layer->rtTexture; // [gta-recomp] an older copy of that target (blurHistoryPick)
                        else
                        {
                            tex = &readable(it->second); // multisampled: a resolved copy, not the bound target
                            if (s.rtFbp == s.fbp && it->second.samples <= 1u)
                                tex = feedbackCopy(*tex);
                        }
                    }
                }
                else
                {
                    auto it = m_textures.find(s.texKey);
                    tex = it != m_textures.end() ? it->second.get() : nullptr;
                }
            }

            m_passName = target ? "gs layer" : passNameFor(s.fbp);
            int scX0 = 0, scY0 = 0, scX1 = 0, scY1 = 0; // the scissor in target texels
            {
                // [gta-recomp] the scissor passes GS pixels scx0..scx1, sampled at their integer positions: moved by the
                // pixel-centre offset like the geometry, a target pixel passes when its centre does. Above 640x448 a GS
                // pixel X stands for the target pixels whose centres are nearest to X - [X - 0.5, X + 0.5) once the
                // geometry is offset - so the edges are scx0 - o and scx1 + 1 - o: at 1x the same pixels as before;
                // scx0 + 0 / scx1 + 1 (until 2026-11-06) cut half a GS pixel off the left / top and passed half of one
                // more on the right / bottom: the first glyph of a menu label scissored to its own text ("stats")
                // lost its left edge
                const float o = pixelCentreOffset();
                const float sx = target ? target->scaleX : targetScale.x, sy = target ? target->scaleY : targetScale.y;
                const float ox = target ? static_cast<float>(target->originX) : 0.0f, oy = target ? static_cast<float>(target->originY) : 0.0f;
                const float scw = target ? target->scissorScaleX : 1.0f;
                const int tw = static_cast<int>(colorTarget->desc().width), th = static_cast<int>(colorTarget->desc().height);
                auto edge = [&](float e, float scale, float origin, int size) {
                    return std::clamp(static_cast<int>(std::ceil((e + o - origin) * scale - 0.5f)), 0, size);
                };
                // a squeezed HUD layer draw: its scissor edges go where its vertices went (appendHudDraw), unrounded
                const float pv = target ? target->squeezePivot : 0.0f, sq = target ? target->squeeze : 1.0f;
                const float uk = target ? target->userK : 1.0f, ux = target ? target->userX : 0.0f, uy = target ? target->userY : 0.0f;
                auto userX = [&](float e) { return uk == 1.0f && ux == 0.0f ? e : (e + o) * uk + ux - o; }; // [android]
                auto userY = [&](float e) { return uk == 1.0f && uy == 0.0f ? e : (e + o) * uk + uy - o; };
                auto edgeX = [&](float e) { return userX(sq == 1.0f ? e : pv + (e + o - pv) * sq - o); };
                const int x0 = edge(edgeX(s.scx0 * scw - o), sx, ox, tw), x1 = std::max(x0, edge(edgeX((s.scx1 + 1.0f) * scw - o), sx, ox, tw));
                // [gta-recomp] Vert+: the same vertically
                const float pvy = target ? target->squeezePivotY : 0.0f, sqy = target ? target->squeezeY : 1.0f;
                auto edgeY = [&](float e) { return userY(sqy == 1.0f ? e : pvy + (e + o - pvy) * sqy - o); };
                const int y0 = edge(edgeY(s.scy0 - o), sy, oy, th), y1 = std::max(y0, edge(edgeY(s.scy1 + 1.0f - o), sy, oy, th));
                scX0 = x0, scY0 = y0, scX1 = x1, scY1 = y1;
            }
            // [gta-recomp] passArea: the draw's bound - its scissor, inside it its vertices' box when they are on the CPU
            uint32_t boundX = static_cast<uint32_t>(scX1), boundY = static_cast<uint32_t>(scY1);
            if (drawRt && passArea() && (boundX > drawRt->extW || boundY > drawRt->extH) && !native && m_curFrame &&
                vertices == m_vb.get() && first + count <= m_curFrame->vertices.size())
            {
                float mx = -1e30f, my = -1e30f;
                const HwVertex *v = m_curFrame->vertices.data() + first;
                for (uint32_t i = 0; i < count; ++i)
                    mx = std::max(mx, v[i].x), my = std::max(my, v[i].y);
                // pixel centres, rounding, wide points / lines: a few texels of margin
                const float m = 2.0f + 2.0f * std::max(targetScale.x, targetScale.y);
                if (std::isfinite(mx) && std::isfinite(my) && mx > -1e29f)
                {
                    boundX = std::min(boundX, static_cast<uint32_t>(std::clamp(std::ceil((mx + 1.0f) * targetScale.x + m), 1.0f, 65536.0f)));
                    boundY = std::min(boundY, static_cast<uint32_t>(std::clamp(std::ceil((my + 1.0f) * targetScale.y + m), 1.0f, 65536.0f)));
                }
            }
            bindPass(colorTarget, depthTarget, boundX, boundY, drawRt);
            m_dev.setScissor(scX0, scY0, scX1 - scX0, scY1 - scY0);

            DrawConstants c{};
            c.targetRtFix[0] = targetW;
            c.targetRtFix[1] = targetH;
            c.targetRtFix[2] = rtScale.x;
            c.targetRtFix[3] = s.fix;
            c.tmeTfxTccFst[0] = s.tme;
            c.tmeTfxTccFst[1] = s.tfx;
            c.tmeTfxTccFst[2] = s.tcc;
            c.tmeTfxTccFst[3] = s.fst;
            c.linearIipFgeAte[0] = s.linear;
            // [gta-recomp] anisotropic filtering (GSHwOptions::anisotropy): a bilinear-filtered game texture with plain
            // repeat / clamp wrapping is sampled by the hardware - trilinear over a mip chain, anisotropic - instead of
            // the GS's own bilinear; region wraps, render targets and nearest filtering keep the exact GS path
            // [sa] SA_ANISO_3D=0: every such draw (before). Default: only 3D draws - native meshes and depth-tested draws (the
            // world, cars, peds, 3D particles); the HUD, radar, text, menus and 2D sprites (no Z test) keep the GS's own
            // bilinear at level 0 (gs_draw.hlsl mode 3) as without the option: no mip blur on scaled-down 2D, same look as off
            static const bool aniso3dOnly = [] {
                const char *e = std::getenv("SA_ANISO_3D");
                return !(e && e[0] == '0');
            }();
            const bool anisoDraw = !aniso3dOnly || native || (s.zte && s.ztst >= 2u);
            rhi::Sampler *hwSampler = nullptr;
            if (m_anisotropy && anisoDraw && s.tme && s.linear && !s.texIsRt && !plainTexture && tex && s.wms <= 1u && s.wmt <= 1u &&
                tex->desc().mipLevels != 1u)
            {
                hwSampler = m_anisoSampler[s.wms == 0u ? 1 : 0][s.wmt == 0u ? 1 : 0].get();
                if (hwSampler)
                {
                    c.linearIipFgeAte[0] = 2;
                    // [sa] SA_TEX1_MIPS=0: the natural LOD whatever TEX1 says (before). Default: the game's TEX1 picks the level -
                    // MXL 0 / MMIN without mipmaps = level 0 only, K = the LOD bias (SA's -4 keeps level 0 but for very small
                    // views): the PS2 shows these textures sharp, the mip chain at the natural LOD blurred roads and ground
                    // `tex1mips 0|1` on the control channel switches it at run time (A/B in one session)
                    static std::atomic<bool> tex1Mips{[] {
                        const char *e = std::getenv("SA_TEX1_MIPS");
                        ps2control::addCommand("tex1mips", [](const std::string &args, ps2control::Reply reply) {
                            tex1Mips.store(!(args.size() && args[0] == '0'));
                            reply(tex1Mips.load() ? "ok tex1mips on" : "ok tex1mips off");
                        });
                        return !(e && e[0] == '0');
                    }()};
                    if (tex1Mips.load())
                        c.dstScale[2] = static_cast<float>(static_cast<int8_t>(s.filterSpare)) * 0.5f;
                }
            }
            // [sa] a replacement texture's full variant (gsHwSetTextureReplacements, key 0xF2F4...): any size, with its mip chain,
            // read by the hardware trilinear sampler - normalised coordinates, so the game's coordinates for the original's
            // size map onto it; anisotropic when that option is on (above)
            if (!hwSampler && s.tme && !s.texIsRt && !plainTexture && tex && (s.texKey >> 48) == 0xF2F4u && s.wms <= 1u && s.wmt <= 1u)
            {
                hwSampler = m_replSampler[s.wms == 0u ? 1 : 0][s.wmt == 0u ? 1 : 0].get();
                if (hwSampler)
                    c.linearIipFgeAte[0] = 2;
            }
            // [gta-recomp] the same bilinear-filtered textures (power-of-two, no mip chain) on the exact path: the 2x2 texels by
            // Gather through a nearest sampler with their wrapping instead of four loads with the wrap worked out per tap -
            // the same values, a fraction of the shader (gs_draw.hlsl mode 3). PS2X_HW_GATHER=0: the four loads; =verify: both,
            // a pixel whose texels differ drawn magenta (mode 4)
            static const int gather = [] {
                const char *e = std::getenv("PS2X_HW_GATHER");
                return (e && e[0] == '0') ? 0 : (e && e[0] == 'v') ? 4 : 3;
            }();
            if (gather && !hwSampler && s.tme && s.linear && !s.texIsRt && !plainTexture && tex && s.wms <= 1u && s.wmt <= 1u &&
                tex->desc().mipLevels == 1u && tex->desc().width == s.tw && tex->desc().height == s.th && s.tw &&
                !(s.tw & (s.tw - 1u)) && s.th && !(s.th & (s.th - 1u)))
            {
                hwSampler = m_gatherSampler[s.wms == 0u ? 1 : 0][s.wmt == 0u ? 1 : 0].get();
                if (hwSampler)
                    c.linearIipFgeAte[0] = gather;
            }
            static const bool afLog = std::getenv("PS2X_HW_ANISO_LOG") != nullptr; // which textured draws take it
            if (afLog && s.tme && !s.texIsRt)
            {
                static uint64_t n[5] = {}, total = 0;
                ++n[c.linearIipFgeAte[0] == 2 ? 0 : c.linearIipFgeAte[0] >= 3 ? 4 : !s.linear ? 1 : (s.wms > 1u || s.wmt > 1u) ? 2 : 3];
                if (++total % 20000u == 0u)
                    std::fprintf(stderr, "[gs-hw] aniso: hw %llu, gather %llu, nearest %llu, region wrap %llu, other %llu\n",
                                 (unsigned long long)n[0], (unsigned long long)n[4], (unsigned long long)n[1], (unsigned long long)n[2],
                                 (unsigned long long)n[3]);
            }
            // [sa] The game's projected shadows and decals (textured, blended, depth-tested GEQUAL, no Z write) lie almost in the plane of
            // the ground they land on, so a tie in Z24 units decides: on the GS equal passes (GEQUAL), here the native ground's float
            // depth interpolation could come out a unit nearer and cut the shadow along a triangle / slab edge (shadow "clipping through
            // the floor"). A small Z offset (SA_SHADOW_ZBIAS=<Z24 units>, default 128, 0 = off) keeps them on top of coplanar ground.
            // Not for 2D at the far plane (s.zFar): the radar's map tile is GEQUAL at Z max - 1 against its mask's corners at Z max,
            // one Z24 unit apart; the offset let the tile pass there and the round radar showed as a square (SA_SHADOW_ZBIAS_2D=1 = as before)
            {
                static const float zb = [] { const char *e = std::getenv("SA_SHADOW_ZBIAS"); return e ? static_cast<float>(std::atof(e)) : 128.0f; }();
                static const bool on2d = [] { const char *e = std::getenv("SA_SHADOW_ZBIAS_2D"); return e && e[0] == '1'; }();
                if (zb != 0.0f && !native && s.zte && s.ztst == 2u && s.zmsk && s.tme && s.abe && (on2d || !s.zFar))
                    c.filterDest[2] = zb / 16777216.0f;
                const GsSkipDbg &dbg = gsSkipDbg(); // [sa] gsskip zb KEY UNITS (diagnostics): a Z offset for one texture's draws
                if (dbg.zbKey.load(std::memory_order_relaxed) && s.tme && s.texKey == dbg.zbKey.load(std::memory_order_relaxed))
                    c.filterDest[2] = static_cast<float>(dbg.zb.load(std::memory_order_relaxed)) / 16777216.0f;
            }
            c.linearIipFgeAte[1] = s.iip;
            c.linearIipFgeAte[2] = s.fge;
            c.linearIipFgeAte[3] = s.ate;
            c.atstArefAfailRt[0] = s.atst;
            c.atstArefAfailRt[1] = s.aref;
            c.atstArefAfailRt[2] = 0;
            c.atstArefAfailRt[3] = (s.texIsRt && !plainTexture) ? (s.rtFull == 1u ? 2 : 1) : 0; // [gta-recomp] 2: read 1:1 at full resolution
            // [gta-recomp] 3: a filtered copy (markFiltered, gsHwSetTargetFilter) - when the target's mode asks for it now:
            // always, or with the source above 1x - by its height: 1x at 16:9 is 853x448, x 1.33 for the wider view at the
            // PS2's own pixel density. Off, the GS's read as before
            if (s.texIsRt && !plainTexture && s.rtFull == 2u && tex)
            {
                const int mode = targetFilter(s.fbp, s.fbw);
                if (mode == 1 || (mode == 2 && rtScale.y > 1.001f))
                {
                    c.atstArefAfailRt[3] = 3;
                    c.filterSize[0] = s.filterX4 * 0.25f;
                    c.filterSize[1] = s.filterY4 * 0.25f;
                    c.filterSize[2] = s.filterU;
                    c.filterSize[3] = s.filterV;
                    c.filterDest[0] = targetScale.x;
                    c.filterDest[1] = targetScale.y;
                    if (!m_filterReported)
                    {
                        m_filterReported = true;
                        std::fprintf(stderr, "[gs-hw] filtered copy into fbp %u (fbw %u) from fbp %u at %.2fx%.2f, footprint %.2fx%.2f\n",
                                     s.fbp, s.fbw, s.rtFbp, rtScale.x, rtScale.y, c.filterSize[0], c.filterSize[1]);
                    }
                }
            }
            c.texSizeWrap[0] = s.tw;
            c.texSizeWrap[1] = s.th;
            c.texSizeWrap[2] = s.wms;
            c.texSizeWrap[3] = s.wmt;
            c.region[0] = s.minu;
            c.region[1] = s.maxu;
            c.region[2] = s.minv;
            c.region[3] = s.maxv;
            c.rtOrigin[0] = s.rtOx;
            c.rtOrigin[1] = s.rtOy;
            c.rtOrigin[2] = pixelCentreOffset();
            c.rtOrigin[3] = rtScale.y;
            c.fogColor[0] = s.fogR;
            c.fogColor[1] = s.fogG;
            c.fogColor[2] = s.fogB;
            // [sa] temporal upscaler (gsHwSetMotion): the 3D of the frame's own target drawn at this frame's sub-pixel jitter - native
            // draws and depth-tested GS draws; not the HUD / 2D (no Z test), the radar at the far plane, the screen effects
            if (m_jitterOn && !target && drawRt && s.fbp == m_motionFbp && (native || (s.zte && s.ztst >= 2u)) && !s.zFar)
            {
                c.jitter[0] = 2.0f * m_jitterPx[0] / static_cast<float>(colorTarget->desc().width);
                c.jitter[1] = -2.0f * m_jitterPx[1] / static_cast<float>(colorTarget->desc().height);
            }

            GsBlend b;
            if (!gsBlend(s, b))
            {
                b.enable = false;
                if (m_reportedBlend.insert(s.ba | (s.bb << 2) | (s.bd << 6)).second)
                    std::fprintf(stderr, "[gs-hw] unsupported blend A=%u B=%u C=%u D=%u (drawn opaque)\n", s.ba, s.bb, s.bc, s.bd);
            }
            c.blendCPremul[0] = s.bc;
            c.blendCPremul[1] = b.premul;
            if (!m_dualSource) // [android] no dual-source blending: the same blend with ordinary factors (toSingleSource)
            {
                toSingleSource(b, s.bc);
                if (b.constant)
                {
                    float k[4];
                    singleSourceConstant(s.bc, s.fix, k);
                    m_dev.setBlendConstant(k);
                }
            }
            // [sa] A 16-bit frame (PSMCT16 / PSMCT16S) keeps 5 bits per channel: the GS adds the DIMX dither (DTHE) and drops
            // the low 3 bits, and the CRTC shows 5-bit values << 3. SA copies its 32-bit frame (FBP 70) into a dithered
            // PSMCT16S display buffer (FBP 0) every frame, so a PS2 / PCSX2 picture is ~4 levels darker than the 32-bit frame
            // (the "lifted blacks" and part of the lower saturation vs PCSX2). Unblended writes only (blended ones would need
            // the truncation after the blend). SA_DISPLAY_DITHER: 0 = 8 bits kept (before), 1 = the GS's dither + truncation
            // (exact, 4x4 pattern per PS2 pixel), 2 (default) = the mean of 1 over the dither matrix (same colour, no pattern
            // or 16-bit banding at high resolution)
            {
                static const int mode = [] { const char *e = std::getenv("SA_DISPLAY_DITHER"); return e ? std::atoi(e) : 2; }();
                if (mode > 0 && !b.enable && (s.fpsm == 2u || s.fpsm == 10u))
                {
                    c.dstFormat[0] = s.dthe ? mode : 3; // 3: truncation only (no dither)
                    c.dstFormat[1] = static_cast<int32_t>(static_cast<uint32_t>(s.dimx));
                    c.dstFormat[2] = static_cast<int32_t>(static_cast<uint32_t>(s.dimx >> 32));
                    c.dstScale[0] = target ? target->scaleX : targetScale.x;
                    c.dstScale[1] = target ? target->scaleY : targetScale.y;
                }
            }

            // frame write mask (whole channels only)
            const uint8_t mr = (s.fbmsk & 0xFFu) != 0xFFu, mg = (s.fbmsk & 0xFF00u) != 0xFF00u, mb = (s.fbmsk & 0xFF0000u) != 0xFF0000u,
                          ma = (s.fbmsk & 0xFF000000u) != 0xFF000000u;
            uint8_t mask = static_cast<uint8_t>(mr | (mg << 1) | (mb << 2) | (ma << 3));
            if (layer && layer->opaque)
                mask &= 7u; // the shown picture stays opaque (the GS writes the source alpha, the window would show it)
            bool zwrite = depthOn && !s.zmsk;
            if (native && m_motionNext.set) // [sa] motion vectors: drawn again into the motion target after the frame's 3D
            {
                m_motionNext.set = false;
                if (!target && drawRt && drawDepth && zwrite && s.fbw == 10u)
                    recordMotion(s, *native, c, tex, hwSampler, vertices, vertexOffset, count, scX0, scY0, scX1, scY1, *drawRt, *drawDepth);
            }

            // pass 1: pixels passing the alpha test (or all of them)
            auto submit = [&](rhi::Pipeline &pipeline)
            {
                m_dev.setPipeline(pipeline);
                m_dev.setVertexBuffer(*vertices, vertexOffset);
                updateConstants(*m_drawCb, &c, sizeof(c), m_drawCbLast, 0);
                m_dev.setConstants(0, *m_drawCb);
                if (native)
                    m_dev.setConstants(1, *m_worldCb);
                m_dev.setTexture(0, tex, hwSampler);
                m_dev.draw(count, first);
            };
            if (s.ate && s.atst != 1u && s.afail != 0u)
            {
                // AFAIL other than KEEP: draw the passing pixels normally, the failing ones with the AFAIL mask
                submit(drawPipeline(b, mask, depthOn, s.ztst, zwrite, s.mode, drawSampleMode(c)));
                c.atstArefAfailRt[2] = 1;
                if (s.afail == 1u) zwrite = false;                      // FB_ONLY
                else if (s.afail == 2u) mask = 0;                       // ZB_ONLY
                else { mask = static_cast<uint8_t>(mask & 7u); zwrite = false; } // RGB_ONLY
            }
            else if (!(s.ate && s.atst != 1u))
            {
                c.linearIipFgeAte[3] = 0; // no alpha test (ATST ALWAYS)
            }
            if (b.pre && b.enable)
            {
                GsBlend p = b;
                p.pre = false;
                p.premul = 3;
                p.op = rhi::BlendOp::Add;
                p.src = rhi::BlendFactor::DstColor;
                p.dst = rhi::BlendFactor::One;
                const int keep = c.blendCPremul[1];
                c.blendCPremul[1] = 3;
                submit(drawPipeline(p, mask, depthOn, s.ztst, false, s.mode, drawSampleMode(c)));
                c.blendCPremul[1] = keep;
            }
            if (b.post && b.enable) // [sa] SA_DARKEN_EXACT=2: the subtraction first (no Z write), then Cd*(1+C) below
            {
                GsBlend p = b;
                p.post = false;
                submit(drawPipeline(p, mask, depthOn, s.ztst, false, s.mode, drawSampleMode(c)));
                b.premul = 3;
                b.op = rhi::BlendOp::Add;
                b.src = rhi::BlendFactor::DstColor;
                b.dst = rhi::BlendFactor::One;
                c.blendCPremul[1] = 3;
            }
            submit(drawPipeline(b, mask, depthOn, s.ztst, zwrite, s.mode, drawSampleMode(c)));
        }

        // a draw that samples its own target reads a copy (D3D cannot sample a bound render target)
        rhi::Texture *feedbackCopy(rhi::Texture &target)
        {
            const rhi::TextureDesc &td = target.desc();
            if (!m_feedback || m_feedback->desc().width != td.width || m_feedback->desc().height != td.height)
                m_feedback = m_dev.createTexture({td.width, td.height, rhi::Format::RGBA8, rhi::UsageSampled, "gs feedback copy"});
            m_dev.copyTexture(*m_feedback, 0, 0, target, 0, 0, td.width, td.height);
            if (m_feedbackReported++ == 0)
                std::fprintf(stderr, "[gs-hw] a draw samples its own render target: reading a copy\n");
            return m_feedback.get();
        }

        rhi::Device &m_dev;
        uint32_t m_scale;
        bool m_ready = false;
        // [android] GS blends that need C as a factor use dual-source blending (the reference) when the device has it;
        // without (Arm Mali), or with PS2X_NO_DUAL_SOURCE=1 (to compare on a device that has it), toSingleSource
        bool m_dualSource = true;
        // [sa] the shaders the device can take: without clip distances (Arm Mali), or with PS2X_NO_CLIP_DISTANCE=1 (to try
        // the path on a device that has them), the pixel shader clips (gs_draw.hlsl NO_CLIP_DISTANCE)
        const render::GsShaders &shaderSet()
        {
            if (m_clipDistance < 0)
            {
                const char *off = std::getenv("PS2X_NO_CLIP_DISTANCE");
                const bool forced = off && *off && *off != '0';
                m_clipDistance = m_dev.clipDistance() && !forced ? 1 : 0;
                if (!m_clipDistance)
                    std::fprintf(stderr, "[gs-hw] clip path: pixel shader (%s)\n",
                                 forced ? "PS2X_NO_CLIP_DISTANCE=1" : "the GPU has no clip distances");
            }
            return m_clipDistance ? render::gsShaders(m_dev.backend()) : render::gsShadersNoClip(m_dev.backend());
        }
        int m_clipDistance = -1;
        std::unique_ptr<rhi::Buffer> m_vb, m_drawCb, m_quadCb, m_worldCb;
        std::vector<uint8_t> m_drawCbLast, m_worldCbLast; // [gta-recomp] updateConstants: what the two buffers hold
        std::unordered_map<uint64_t, std::unique_ptr<rhi::Buffer>> m_meshes; // native draws' vertex data
        std::unique_ptr<rhi::Buffer> m_nativeVb; // transient native vertices of the frame
        size_t m_nativeVbCapacity = 0;
        size_t m_vbCapacity = 0;
        std::unique_ptr<rhi::Sampler> m_point, m_linear;
        uint32_t m_msaa = 1, m_anisotropy = 0;           // [gta-recomp] GSHwOptions
        std::unordered_set<uint32_t> m_msaaFbps;           // [gta-recomp] msaa3dOnly: the targets 3D draws went into
        const char *m_passName = nullptr;                  // [gta-recomp] the next pass's label (bindPass)
        std::unordered_map<uint32_t, std::string> m_passNames; // passNameFor
        std::unique_ptr<rhi::Sampler> m_anisoSampler[2][2]; // [gta-recomp] [U repeat][V repeat]
        std::unique_ptr<rhi::Sampler> m_gatherSampler[2][2]; // [gta-recomp] nearest, [U repeat][V repeat]: gs_draw.hlsl mode 3
        std::unique_ptr<rhi::Sampler> m_replSampler[2][2];   // [sa] replacement textures: trilinear, [U repeat][V repeat]
        std::unique_ptr<rhi::Pipeline> m_blit, m_fillColor, m_fillDepth;
        // [gta-recomp] dual world (dualWorld)
        std::unique_ptr<rhi::Pipeline> m_dwComposite, m_dwSkyAlpha, m_dwAlpha, m_dwFade, m_dwDeep;
        std::unique_ptr<rhi::Pipeline> m_dwFogSlice, m_dwUnfog; // [tone] dwFogSlices
        struct DwFog
        {
            float a, b, zs, fz, fy; // [tone] a fogged draw's Z = a + b / w (units of zs) and fog 0..255 = fz * w + fy
        } m_dwFog{};
        uint64_t m_dwFogTag = 0; // [tone] the frame tag m_dwFog came from (none this frame: no fog taken out)
        float m_dwFogColor[4]{}; // [tone] its FOGCOL, 0..1
        std::unique_ptr<rhi::Buffer> m_dwCb;
        struct DwProj
        {
            float a, b, zs; // dwProjection: the frame's Z = a + b / view depth, in units of zs (0..1)
        } m_dwProj{};
        uint32_t m_dwProjN = 0;
        uint64_t m_dwTag = 0; // [gta-recomp][dwlag] the tag of the game frame whose world draws ran last (dwProjection)
        std::unordered_map<uint32_t, Depth *> m_dwDepthOf; // per FBP: the depth buffer its last Z-writing draw used
        std::unordered_map<uint32_t, uint32_t> m_dwZDraws; // per FBP: Z-writing draws this frame
        bool m_dwDone = false;                              // this frame's composite / read-back made
        std::unique_ptr<rhi::Texture> m_dwBackdrop, m_dwSinkTex;
        // [farsea] the last good GPU picture, kept on this device (drawn again when a frame gets none)
        std::unique_ptr<rhi::Texture> m_dwHold;
        uint32_t m_dwHoldW = 0, m_dwHoldH = 0;
        uint64_t m_dwHoldSeq = 0, m_dwHoldTag = 0;
        gsdw::PictureCamera m_dwHoldCam{};
        bool m_dwHoldOn = [] {
            const char *e = std::getenv("STORIES_DW_HOLD");
            return !(e && e[0] == '0');
        }();
        // [stories] the GPU hand-over: the background game's two shared textures (out), the front's opened ones (in)
        struct SharedOut
        {
            std::unique_ptr<rhi::Texture> tex;
            uint64_t handle = 0;
        };
        struct SharedIn
        {
            std::unique_ptr<rhi::Texture> tex;
            uint64_t handle = 0;
            uint32_t w = 0, h = 0;
        };
        SharedOut m_dwSharedOut[2];
        SharedIn m_dwSharedIn[2];
        uint32_t m_dwSharedSlot = 0;
        bool m_dwSharedFailed = false;
        std::unique_ptr<rhi::Buffer> m_bridgeVb; // [gta-recomp] Stories bridge
        size_t m_bridgeVbCapacity = 0;
        std::vector<HwVertex> m_bridgeVerts;
        uint64_t m_dwBackdropSeq = ~0ull;
        std::vector<uint8_t> m_dwSinkPixels;
        std::unordered_map<uint32_t, std::unique_ptr<rhi::Pipeline>> m_drawPipelines;
        std::unordered_map<uint32_t, Rt> m_rts;
        std::vector<std::unique_ptr<rhi::Texture>> m_spareTargets; // [gta-recomp] spareTarget / makeTarget
        struct DroppedSize
        {
            uint32_t w = 0, h = 0;
            Scale scale;
        };
        std::unordered_map<uint32_t, DroppedSize> m_droppedSize; // [gta-recomp] dropRt / rtFor
        std::unordered_map<uint32_t, Depth> m_depth;
        std::unordered_map<uint64_t, std::unique_ptr<rhi::Texture>> m_textures;
        // [sa] frame interpolation (setDeferDeletes / execute's ExecInterp)
        bool m_deferDeletes = false, m_replaying = false;
        uint32_t m_natExec = 0, m_natSkipped = 0; // [sa] native draws run / dropped in the last execute()
        std::vector<uint64_t> m_deferTex, m_deferMesh;
        NativeDrawCmd m_lerped;
        std::unique_ptr<rhi::Texture> m_display, m_feedback;
        std::unordered_map<uint32_t, HudLayer> m_hud; // [gta-recomp] native HUD layer per frame buffer
        // [gta-recomp] Per frame buffer, the shape (wide or 4:3) of the frame that last drew into it; a plain copy carries
        // it along like the HUD layer. VCS shows the previous frame (its finished picture is copied into the displayed
        // buffer at the start of the next), so the picture on screen at a switch is the other shape's.
        std::unordered_map<uint32_t, bool> m_shapeOf;
        bool m_execWide = true;

    public:
        bool shapeOf(uint32_t fbp, bool fallback) const
        {
            auto it = m_shapeOf.find(fbp);
            return it != m_shapeOf.end() ? it->second : fallback;
        }
        // [sa] the recording side's screen-effect snap (recordPrimitive)
        static uint32_t snapVertices(std::vector<HwVertex> &vs, size_t start, uint8_t mode) { return snapToPixels(vs, start, mode); }

    private:
        std::unique_ptr<rhi::Buffer> m_hudVb;
        std::vector<HwVertex> m_hudShifted;
        Scale m_frameScale{0.0f, 0.0f}; // [gta-recomp] the native frame's scale (x 0: off; setFrameSize)
        std::unique_ptr<rhi::Texture> m_postBloom[2], m_postTrails; // [gta-recomp] native post-effect buffers
        // [gta-recomp] the motion blur's frame history (blurHistoryKeep / blurHistoryPick)
        std::vector<BlurPicture> m_blurHistory;
        uint32_t m_blurSrcFbp = ~0u, m_blurShownFbp = ~0u;
        int64_t m_blurLastNs = 0, m_blurShownNs = 0, m_blurAgeNs = 0, m_blurStatsNs = 0;
        uint64_t m_blurBlends = 0, m_blurFromHistory = 0;
        double m_blurAgeSumMs = 0.0;
        std::unique_ptr<rhi::Buffer> m_postVb;
        size_t m_postVbCapacity = 0;
        std::vector<HwVertex> m_postVerts;
        size_t m_hudVbCapacity = 0;
        std::unique_ptr<rhi::Texture> m_hudDepth;
        // [sa] P3: hudlessBeforeDraw / composeDisplay
        std::unique_ptr<rhi::Texture> m_hlTex, m_hlDisplay;
        uint32_t m_hlFbp = ~0u;
        bool m_hlValid = false, m_hlShown = false;
        uint32_t m_displayW = 640, m_displayH = 448;
        std::unordered_set<uint32_t> m_reportedBlend;
        uint64_t m_feedbackReported = 0;
        bool m_filterReported = false; // [gta-recomp] the first filtered copy (gsHwSetTargetFilter) logged
        bool m_inPass = false;
        rhi::Texture *m_passColor = nullptr, *m_passDepth = nullptr;
        uint32_t m_passAreaW = 0, m_passAreaH = 0; // [gta-recomp] passArea: the open pass's (0: the whole target)
        const Frame *m_curFrame = nullptr;          // [gta-recomp] the frame execute() runs (draw bounds)
        // [sa] motion vectors / jitter (beginMotionFrame ... publishMotion)
        struct MotionDraw
        {
            const NativeDrawCmd *n = nullptr; // in the frame (it outlives the flush)
            uint8_t mode = 3;
            uint8_t from = 2;                 // 0 the paired draw, 1 the camera's motion, 2 none (zero)
            bool lerped = false;
            float prev[16];                   // the previous window matrix (columns)
            float cur[32];                    // lerped: the constants 0..15 and 44..59 it was drawn with
            DrawConstants c;                  // the colour draw's (texture, alpha test, jitter)
            rhi::Texture *tex = nullptr;
            rhi::Sampler *sampler = nullptr;
            rhi::Buffer *vertices = nullptr;
            uint32_t vertexOffset = 0, count = 0;
            int sc[4] = {};
        };
        struct MotionNext // execute() -> draw(): where the native draw about to be drawn was before (motionPrevOf)
        {
            bool set = false, lerped = false;
            uint8_t from = 2;
            float prev[16];
            float cur[32];
        } m_motionNext;
        std::vector<MotionDraw> m_motionDraws;
        std::unordered_map<uint32_t, uint32_t> m_motionFbpCount; // this frame: depth-writing native draws per target
        uint32_t m_motionFbp = ~0u;    // the frame's own target (last frame's most drawn)
        Depth *m_motionDepth = nullptr;
        bool m_motionOn = false, m_jitterOn = false, m_motionDrawn = false, m_motionCamDone = false, m_motionCut = true;
        bool m_motionCamSet = false; // [sa] motionCamera ran for this frame
        bool m_motionReset = true, m_motionPipesFailed = false, m_motionRegionLogged = false, m_motionHaveCam = false;
        float m_jitterPx[2] = {0.0f, 0.0f};
        uint32_t m_jitterIndex = 0, m_motionW = 0, m_motionH = 0;
        uint64_t m_motionSerial = 0;
        float m_motionCamInv[16] = {};
        float m_motionNat31[4] = {}; // XYOFFSET x / y and the Z scale of the recorded draws (constants 124..127)
        std::vector<float> m_motionTmp;
        std::unique_ptr<rhi::Texture> m_mvTex, m_mvDepth, m_mvOut, m_mvDepthOut;
        std::unique_ptr<rhi::Buffer> m_motionCb, m_motionCamCb;
        std::unique_ptr<rhi::Pipeline> m_motionPipe[3], m_motionCamPipe, m_motionViewPipe;
        std::vector<std::unique_ptr<rhi::Texture>> m_motionKeepTex; // deleted while recorded draws used them (flushMotion frees)
        std::vector<std::unique_ptr<rhi::Buffer>> m_motionKeepMesh;
    };

    // [gta-recomp][lcs] uint64 -> uint64 map, open addressing (linear probing, backward-shift erase), for the GS stage's
    // per-draw lookups (the native draws' mesh LRU): an unordered_map's find there - a division and a node pointer chase
    // per draw, the node cold in cache with ~10,000 meshes - was ~6% of the GS stage in Fort Staunton. The table grows
    // at half full. Key 0 has its own slot. Iteration order differs from unordered_map's (only evictMeshes iterates: it
    // sorts by age, and which of equally old meshes goes first was never fixed - a cache either way).
    class FlatMap64
    {
    public:
        uint64_t *find(uint64_t key)
        {
            if (key == 0u)
                return m_hasZero ? &m_zero : nullptr;
            if (m_slots.empty())
                return nullptr;
            for (size_t i = slot(key);; i = (i + 1u) & m_mask)
            {
                if (m_slots[i].first == key)
                    return &m_slots[i].second;
                if (m_slots[i].first == 0u)
                    return nullptr;
            }
        }
        uint64_t &operator[](uint64_t key)
        {
            if (uint64_t *v = find(key))
                return *v;
            if (key == 0u)
            {
                m_hasZero = true;
                ++m_count;
                m_zero = 0u;
                return m_zero;
            }
            if ((m_count + 1u) * 2u > m_slots.size())
                grow();
            size_t i = slot(key);
            while (m_slots[i].first != 0u)
                i = (i + 1u) & m_mask;
            m_slots[i] = {key, 0u};
            ++m_count;
            return m_slots[i].second;
        }
        void erase(uint64_t key)
        {
            if (key == 0u)
            {
                if (m_hasZero)
                    --m_count;
                m_hasZero = false;
                return;
            }
            if (m_slots.empty())
                return;
            size_t i = slot(key);
            while (m_slots[i].first != key)
            {
                if (m_slots[i].first == 0u)
                    return;
                i = (i + 1u) & m_mask;
            }
            --m_count;
            for (size_t j = (i + 1u) & m_mask;; j = (j + 1u) & m_mask) // backward shift: no tombstones
            {
                if (m_slots[j].first == 0u)
                    break;
                const size_t home = slot(m_slots[j].first);
                // j's entry may move to the hole at i unless its home lies cyclically in (i, j]
                if (((j - home) & m_mask) >= ((j - i) & m_mask))
                {
                    m_slots[i] = m_slots[j];
                    i = j;
                }
            }
            m_slots[i] = {0u, 0u};
        }
        size_t size() const { return m_count; }
        template <class F> void forEach(F f) const
        {
            if (m_hasZero)
                f(uint64_t(0), m_zero);
            for (const auto &s : m_slots)
                if (s.first != 0u)
                    f(s.first, s.second);
        }

    private:
        size_t slot(uint64_t key) const { return static_cast<size_t>((key * 0x9E3779B97F4A7C15ull) >> 32) & m_mask; }
        void grow()
        {
            std::vector<std::pair<uint64_t, uint64_t>> old = std::move(m_slots);
            m_slots.assign(old.empty() ? 1024u : old.size() * 2u, {0u, 0u});
            m_mask = m_slots.size() - 1u;
            for (const auto &s : old)
                if (s.first != 0u)
                {
                    size_t i = slot(s.first);
                    while (m_slots[i].first != 0u)
                        i = (i + 1u) & m_mask;
                    m_slots[i] = s;
                }
        }
        std::vector<std::pair<uint64_t, uint64_t>> m_slots;
        size_t m_mask = 0, m_count = 0;
        bool m_hasZero = false;
        uint64_t m_zero = 0;
    };

    // ------------------------------------------------------------------------------------------------------
    class HwBackend final : public GSHwBackendHandle, public GSHwPresenter
    {
    public:
        explicit HwBackend(const GSHwOptions &o)
            : m_scale(o.scale), m_nativeFrame(o.nativeFrame), m_msaa(o.msaa), m_anisotropy(o.anisotropy), m_anisoMain(o.anisotropy)
        {
            m_frame = std::make_unique<Frame>();
        }
        ~HwBackend() override { stopTextureMakers(); } // [gta-recomp]

        // ---- GSRasterBackend (game thread) ----------------------------------------------------------------
        void Initialize(uint8_t *vram, uint32_t vramSize) override { m_cpu.Initialize(vram, vramSize); }
        void Reset() override { m_cpu.Reset(); }

        void Submit(const GSPrimitiveBatch &batch) override
        {
            if (batch.vertexCount == 0u)
                return;
            HwState s{};
            if (!buildState(batch, s))
                return;
            const uint8_t type = batch.state.prim.type;
            const auto &ctx = batch.state.context;
            const float ofx = ctx.xyoffset.ofx / 16.0f, ofy = ctx.xyoffset.ofy / 16.0f;
            const float zs = (ctx.zbuf.psm == GS_PSM_Z32) ? (1.0f / 4294967296.0f)
                           : (ctx.zbuf.psm == GS_PSM_Z16 || ctx.zbuf.psm == GS_PSM_Z16S) ? (1.0f / 65536.0f)
                                                                                         : (1.0f / 16777216.0f);
            auto mk = [&](const GSVertex &v) { return hwVertex(batch.state, v, ofx, ofy, zs); };
            HwVertex out[6];
            uint32_t n = 0;
            if (type == GS_PRIM_SPRITE && batch.vertexCount >= 2)
            {
                // Sprite: corners from v0/v1, everything else from v1.
                HwVertex a = mk(batch.vertices[0]), b = mk(batch.vertices[1]);
                HwVertex c = b, d = b;
                c.x = a.x; c.s = a.s; d.y = a.y; d.t = a.t;
                a.r = b.r; a.g = b.g; a.b = b.b; a.a = b.a; a.z = b.z; a.fog = b.fog; a.q = b.q;
                c.q = b.q; d.q = b.q;
                out[0] = a; out[1] = d; out[2] = c; out[3] = d; out[4] = b; out[5] = c;
                n = 6;
                s.mode = 0;
            }
            else if ((type == GS_PRIM_LINE || type == GS_PRIM_LINESTRIP) && batch.vertexCount >= 2)
            {
                out[0] = mk(batch.vertices[0]);
                out[1] = mk(batch.vertices[1]);
                n = 2;
                s.mode = 1;
            }
            else if (type == GS_PRIM_POINT)
            {
                out[0] = mk(batch.vertices[0]);
                n = 1;
                s.mode = 2;
            }
            else if (batch.vertexCount >= 3)
            {
                out[0] = mk(batch.vertices[0]);
                out[1] = mk(batch.vertices[1]);
                out[2] = mk(batch.vertices[2]);
                n = 3;
                s.mode = 0;
            }
            if (!n)
                return;
            recordPrimitive(s, out, n, &batch, ofx, ofy, gsCurrentDrawSource(), true);
        }

        static float depthScale(const GSContext &ctx)
        {
            return (ctx.zbuf.psm == GS_PSM_Z32) ? (1.0f / 4294967296.0f)
                 : (ctx.zbuf.psm == GS_PSM_Z16 || ctx.zbuf.psm == GS_PSM_Z16S) ? (1.0f / 65536.0f)
                                                                               : (1.0f / 16777216.0f);
        }

        static HwVertex hwVertex(const GSDrawState &state, const GSVertex &v, float ofx, float ofy, float zs)
        {
            HwVertex h{};
            h.x = v.x - ofx;
            h.y = v.y - ofy;
            h.z = std::min(static_cast<float>(v.z * zs), 1.0f);
            if (state.prim.fst)
            {
                h.s = v.u / 16.0f;
                h.t = v.v / 16.0f;
                h.q = 1.0f;
            }
            else
            {
                h.s = v.s;
                h.t = v.t;
                h.q = v.q;
            }
            h.r = v.r; h.g = v.g; h.b = v.b; h.a = v.a;
            h.fog = v.fog / 255.0f;
            return h;
        }

        // [gta-recomp] A strip / fan / triangle list at once (GS::submitPackedKick, the C++ reproductions' packets): the
        // primitives Submit would get one vertex kick at a time, recorded by the same code (recordPrimitive) - same
        // vertices, state and merging. Not asked: the HUD classifier (3D packets are never HUD), and the depth buffer /
        // target bookkeeping runs once for the packet. Draws that could be depth fills go the per-vertex way.
        bool SubmitPacked(const GSDrawState &state, const GSVertex *vertices, const uint8_t *kick, uint32_t count) override
        {
            static const bool verify = std::getenv("PS2X_HW_PACKED_VERIFY") != nullptr;
            const bool handled = recordPacked(state, vertices, kick, count);
            if (verify && handled) // after the real recording: texture uploads stay in the real frame
                verifyPacked(state, vertices, kick, count);
            return handled;
        }

        // PS2X_HW_PACKED_VERIFY=1: the packet recorded both ways into scratch frames - packed, and one Submit per
        // primitive as the GS front end would - and every vertex with its draw state compared (the source tag aside)
        struct PackedCheck
        {
            uint64_t packets = 0, exact = 0, bad = 0, split = 0;
        } m_packedCheck;

        void verifyPacked(const GSDrawState &state, const GSVertex *vertices, const uint8_t *kick, uint32_t count)
        {
            std::unique_ptr<Frame> real = std::move(m_frame);
            m_frame = std::make_unique<Frame>();
            const bool handled = recordPacked(state, vertices, kick, count);
            std::unique_ptr<Frame> packed = std::move(m_frame);
            m_frame = std::make_unique<Frame>();
            const uint8_t type = state.prim.type;
            for (uint32_t i = 1; handled && (type == GS_PRIM_LINE || type == GS_PRIM_LINESTRIP) && i < count; ++i)
            {
                if ((type == GS_PRIM_LINE && i % 2u != 1u) || !kick[i])
                    continue;
                GSPrimitiveBatch batch{};
                batch.state = state;
                batch.vertexCount = 2;
                batch.vertices[0] = vertices[i - 1u];
                batch.vertices[1] = vertices[i];
                Submit(batch);
            }
            for (uint32_t i = 2; handled && type != GS_PRIM_LINE && type != GS_PRIM_LINESTRIP && i < count; ++i)
            {
                if ((type == GS_PRIM_TRIANGLE && i % 3u != 2u) || !kick[i])
                    continue;
                GSPrimitiveBatch batch{};
                batch.state = state;
                batch.vertexCount = 3;
                batch.vertices[0] = vertices[type == GS_PRIM_TRIFAN ? 0u : i - 2u];
                batch.vertices[1] = vertices[i - 1u];
                batch.vertices[2] = vertices[i];
                Submit(batch);
            }
            const std::unique_ptr<Frame> perVertex = std::move(m_frame);
            m_frame = std::move(real);
            if (!handled)
                return;
            const Frame &a = *packed, &b = *perVertex;
            // [gta-recomp] each vertex with its state and whether it went to the HUD layer (PATH2 packets are classified)
            const auto expand = [](const Frame &f) {
                std::vector<std::tuple<HwState, HwVertex, bool>> out;
                for (const Cmd &c : f.cmds)
                    if (c.type == CmdType::Draw || c.type == CmdType::HudDraw)
                    {
                        const DrawCmd &d = f.draws[c.index];
                        for (uint32_t k = 0; k < d.count; ++k)
                            out.push_back({d.s, f.vertices[d.first + k], c.type == CmdType::HudDraw});
                    }
                return out;
            };
            const auto drawCmds = [](const Frame &f) {
                return std::count_if(f.cmds.begin(), f.cmds.end(), [](const Cmd &c) { return c.type == CmdType::Draw || c.type == CmdType::HudDraw; });
            };
            const auto ea = expand(a), eb = expand(b);
            bool same = ea.size() == eb.size();
            for (size_t k = 0; same && k < ea.size(); ++k)
                same = std::memcmp(&std::get<0>(ea[k]), &std::get<0>(eb[k]), sizeof(HwState)) == 0 &&
                       std::memcmp(&std::get<1>(ea[k]), &std::get<1>(eb[k]), sizeof(HwVertex)) == 0 &&
                       std::get<2>(ea[k]) == std::get<2>(eb[k]);
            ++m_packedCheck.packets;
            (same ? m_packedCheck.exact : m_packedCheck.bad) += 1;
            if (same && drawCmds(a) != drawCmds(b)) // the same vertices and states, split into more draw calls
                ++m_packedCheck.split;
            if (!same && m_packedCheck.bad <= 8)
            {
                std::fprintf(stderr, "[gs-hw] packed draw differs: %zu / %zu vertices, %zu / %zu draw commands (prim %u, %u vertices, path %u)",
                             ea.size(), eb.size(), static_cast<size_t>(drawCmds(a)), static_cast<size_t>(drawCmds(b)), type, count, gsDrawSourcePath(gsCurrentDrawSource()));
                for (size_t k = 0; k < std::min(ea.size(), eb.size()); ++k)
                {
                    const bool st = std::memcmp(&std::get<0>(ea[k]), &std::get<0>(eb[k]), sizeof(HwState)) != 0;
                    const bool vx = std::memcmp(&std::get<1>(ea[k]), &std::get<1>(eb[k]), sizeof(HwVertex)) != 0;
                    const bool hud = std::get<2>(ea[k]) != std::get<2>(eb[k]);
                    if (!st && !vx && !hud)
                        continue;
                    std::fprintf(stderr, ": vertex %zu differs in%s%s%s, packed (%.3f, %.3f) hud %d, per vertex (%.3f, %.3f) hud %d", k,
                                 st ? " state" : "", vx ? " vertex" : "", hud ? " HUD layer" : "", std::get<1>(ea[k]).x,
                                 std::get<1>(ea[k]).y, int(std::get<2>(ea[k])), std::get<1>(eb[k]).x, std::get<1>(eb[k]).y,
                                 int(std::get<2>(eb[k])));
                    break;
                }
                std::fprintf(stderr, "\n");
            }
            if (m_packedCheck.packets % 20000u == 0u)
                std::fprintf(stderr, "[gs-hw] packed draws checked: %llu packets, %llu exact (%llu split differently), %llu differ\n",
                             (unsigned long long)m_packedCheck.packets, (unsigned long long)m_packedCheck.exact,
                             (unsigned long long)m_packedCheck.split, (unsigned long long)m_packedCheck.bad);
        }

        bool recordPacked(const GSDrawState &state, const GSVertex *vertices, const uint8_t *kick, uint32_t count)
        {
            const uint8_t type = state.prim.type;
            const bool lines = type == GS_PRIM_LINE || type == GS_PRIM_LINESTRIP; // [gta-recomp] Im2D's lines (FULLY_NATIVE.md 5e)
            if (type != GS_PRIM_TRIANGLE && type != GS_PRIM_TRISTRIP && type != GS_PRIM_TRIFAN && !lines)
                return false;
            GSPrimitiveBatch batch{};
            batch.state = state;
            HwState s{};
            if (!buildState(batch, s))
                return true; // ZTST NEVER: Submit draws nothing either
            if (lines) // as Submit draws a line: its two vertices, mode 1, one primitive at a time
            {
                const auto &lctx = state.context;
                const float lofx = lctx.xyoffset.ofx / 16.0f, lofy = lctx.xyoffset.ofy / 16.0f, lzs = depthScale(lctx);
                const uint32_t lsource = gsCurrentDrawSource() | kGsDrawSourcePacked;
                const bool lclassify = gsDrawSourcePath(lsource) == 2u || (g_hudIm2dHook && gsDrawSourceIm2D(lsource) && hudClassifierSet());
                s.mode = 1;
                GSPrimitiveBatch prim{};
                prim.state = state;
                prim.vertexCount = 2;
                thread_local std::vector<HwVertex> lhv;
                lhv.resize(count);
                bool any = false;
                for (uint32_t i = 0; i < count; ++i)
                    lhv[i] = hwVertex(state, vertices[i], lofx, lofy, lzs);
                for (uint32_t i = 1; i < count; ++i)
                {
                    if ((type == GS_PRIM_LINE && i % 2u != 1u) || !kick[i])
                        continue;
                    HwVertex out[2] = {lhv[i - 1u], lhv[i]};
                    any = true;
                    if (lclassify)
                    {
                        prim.vertices[0] = vertices[i - 1u];
                        prim.vertices[1] = vertices[i];
                    }
                    recordPrimitive(s, out, 2u, lclassify ? &prim : nullptr, lofx, lofy, lsource, false);
                }
                if (any)
                {
                    if (s.zte && s.ztst != 1u && s.zbp != s.fbp)
                        noteDepthBuffer(s);
                    noteTarget(s.fbp, s.fbw, s.fpsm, lhv.data(), count, s.scy1);
                }
                return true;
            }
            if (!s.tme && !s.abe && s.fbmsk == 0u && depthBufferAt(s.fbp))
                return false;
            s.mode = 0;
            const auto &ctx = state.context;
            const float ofx = ctx.xyoffset.ofx / 16.0f, ofy = ctx.xyoffset.ofy / 16.0f, zs = depthScale(ctx);
            thread_local std::vector<HwVertex> hv;
            hv.resize(count);
            for (uint32_t i = 0; i < count; ++i)
                hv[i] = hwVertex(state, vertices[i], ofx, ofy, zs);
            const uint32_t source = gsCurrentDrawSource() | kGsDrawSourcePacked;
            // [gta-recomp] PATH2 (the game's Im2D: HUD, text, menus, sprites) is asked about by the HUD classifier, with each
            // primitive's GS vertices as the front end's Submit gives them; the VU1 reproductions' 3D packets are never HUD
            const bool classify = gsDrawSourcePath(source) == 2u || (g_hudIm2dHook && (gsDrawSourceIm2D(source) || gsDrawSourceSprite(source)) && hudClassifierSet());
            // [gta-recomp] The 3D packets (not PATH2, no render-target texture, no widescreen HUD squeeze to decide per
            // primitive): what recordPrimitive does per triangle - flat colour, the 3D flag - inline, then one state
            // check for the whole packet and its triangles appended at once (was a state copy + memcmp per triangle,
            // ~10% of the render worker in the city). The same draws and vertices as the per-primitive path.
            const bool wide = (g_hudSqueeze.load(std::memory_order_relaxed) < 0.9999f ||
                               g_hudSqueezeY.load(std::memory_order_relaxed) < 0.9999f) && frameWide(); // [gta-recomp] or Vert+
            if (!classify && !s.texIsRt && !(wide && s.fbw == 10u))
            {
                Frame &f = *m_frame;
                const size_t firstVertex = f.vertices.size();
                const bool depthTested = s.zte && s.ztst >= 2u;
                bool had3d = false;
                for (uint32_t i = 2; i < count; ++i)
                {
                    if ((type == GS_PRIM_TRIANGLE && i % 3u != 2u) || !kick[i])
                        continue;
                    const uint32_t a = type == GS_PRIM_TRIFAN ? 0u : i - 2u;
                    HwVertex out[3] = {hv[a], hv[i - 1u], hv[i]};
                    if (!s.iip)
                        for (int k = 0; k < 2; ++k)
                        {
                            out[k].r = out[2].r;
                            out[k].g = out[2].g;
                            out[k].b = out[2].b;
                            out[k].a = out[2].a;
                        }
                    if (depthTested && !(out[0].z >= 0.99999f && out[1].z >= 0.99999f && out[2].z >= 0.99999f))
                        had3d = true;
                    f.vertices.insert(f.vertices.end(), out, out + 3);
                }
                const uint32_t added = static_cast<uint32_t>(f.vertices.size() - firstVertex);
                if (added == 0u)
                    return true;
                if (had3d)
                    f.had3d = true;
                if (f.draws.empty() || f.cmds.empty() || f.cmds.back().type != CmdType::Draw || f.draws.back().source != source ||
                    std::memcmp(&f.draws.back().s, &s, sizeof(HwState)) != 0)
                {
                    f.cmds.push_back({CmdType::Draw, static_cast<uint32_t>(f.draws.size())});
                    f.draws.push_back({s, static_cast<uint32_t>(firstVertex), 0u, source});
                }
                f.draws.back().count += added;
                ps2hle::g_gsVerticesRecorded += added;
                if (s.zte && s.ztst != 1u && s.zbp != s.fbp)
                    noteDepthBuffer(s);
                noteTarget(s.fbp, s.fbw, s.fpsm, hv.data(), count, s.scy1);
                return true;
            }
            GSPrimitiveBatch prim{};
            prim.state = state;
            prim.vertexCount = 3;
            bool any = false;
            for (uint32_t i = 2; i < count; ++i)
            {
                if (type == GS_PRIM_TRIANGLE && i % 3u != 2u)
                    continue;
                if (!kick[i])
                    continue;
                const uint32_t a = type == GS_PRIM_TRIFAN ? 0u : i - 2u;
                HwVertex out[3] = {hv[a], hv[i - 1u], hv[i]};
                any = true;
                if (classify)
                {
                    prim.vertices[0] = vertices[a];
                    prim.vertices[1] = vertices[i - 1u];
                    prim.vertices[2] = vertices[i];
                }
                recordPrimitive(s, out, 3u, classify ? &prim : nullptr, ofx, ofy, source, false);
            }
            if (any)
            {
                if (s.zte && s.ztst != 1u && s.zbp != s.fbp)
                    noteDepthBuffer(s);
                noteTarget(s.fbp, s.fbw, s.fpsm, hv.data(), count, s.scy1);
            }
            return true;
        }

        void noteDepthBuffer(const HwState &s) // a depth buffer in real use (tested against)
        {
            DepthInfo &di = m_depthBufs[s.zbp];
            di.zpsm = s.zpsm;
            di.fbw = s.fbw;
            di.height = std::max<uint32_t>(di.height, std::min<uint32_t>(s.scy1 + 1u, 1024u));
        }

        // One primitive's vertices (out, n) into the frame: flat colour, render-target sampling, the widescreen HUD
        // squeeze / native HUD layer (batch: the GS vertices for the HUD classifier; nullptr = not asked), then merged
        // into the current draw. bookkeeping: depth buffer and target size here (SubmitPacked does them per packet).
        // [gta-recomp] A glyph primitive (recordPrimitive): its texture is the glyph atlas - handed to the executor first
        // when it is new (a TexCreate under its own key, never evicted) -, its texture coordinates the glyph's cell,
        // bilinear and clamped; the colour white (the texture's own) or, for the text's drop shadow, black. The game's
        // blending, depth, scissor, alpha (fades) and the HUD layer stay as they were.
        void glyphDraw(HwState &s, HwVertex *out, uint32_t n, const GSHwGlyphHit &hit)
        {
            if (m_glyphGeneration != g_glyphAtlas.generation)
            {
                m_glyphGeneration = g_glyphAtlas.generation;
                TexCreate tc;
                tc.key = kGlyphAtlasKey;
                tc.w = g_glyphAtlas.w;
                tc.h = g_glyphAtlas.h;
                tc.pixels = *g_glyphAtlas.pixels;
                if (m_anisotropy > 1u) // the executor makes these textures with a mip chain (TexCreate)
                    buildMipChain(tc.pixels, tc.w, tc.h, tc.mips);
                Frame &f = *m_frame;
                f.cmds.push_back({CmdType::TexCreate, static_cast<uint32_t>(f.textures.size())});
                f.textures.push_back(std::move(tc));
            }
            s.texKey = kGlyphAtlasKey;
            s.tw = static_cast<uint16_t>(g_glyphAtlas.w);
            s.th = static_cast<uint16_t>(g_glyphAtlas.h);
            s.fst = 0;
            s.tfx = 0; // modulate
            s.tcc = 1;
            s.linear = 1;
            s.wms = s.wmt = 1; // clamp
            s.minu = s.minv = 0;
            s.maxu = static_cast<uint16_t>(g_glyphAtlas.w - 1u);
            s.maxv = static_cast<uint16_t>(g_glyphAtlas.h - 1u);
            for (uint32_t i = 0; i < n; ++i)
            {
                out[i].s = hit.u[i];
                out[i].t = hit.v[i];
                out[i].q = 1.0f;
                out[i].x += hit.dx[i];
                const uint8_t c = hit.shadow ? 0u : 128u;
                out[i].r = out[i].g = out[i].b = c;
            }
            g_glyphDraws.fetch_add(1, std::memory_order_relaxed);
        }

        void recordPrimitive(HwState s, HwVertex *out, uint32_t n, const GSPrimitiveBatch *batch, float ofx, float ofy,
                             uint32_t source, bool bookkeeping)
        {
            if (!s.iip) // [gta-recomp] flat: the GS colours with the last vertex; give every vertex that colour
                for (uint32_t i = 0; i + 1 < n; ++i)
                {
                    out[i].r = out[n - 1].r;
                    out[i].g = out[n - 1].g;
                    out[i].b = out[n - 1].b;
                    out[i].a = out[n - 1].a;
                }
            // [gta-recomp] a button prompt glyph (gsHwSetGlyphClassifier): the same primitive, drawn from the glyph atlas
            if (batch && s.tme && !s.texIsRt && batch->vertexCount == n && n <= 8u && gsDrawSourcePath(source) == 2u)
                if (const GSHwGlyphFn glyph = g_glyphClassifier.load(std::memory_order_relaxed); glyph && g_glyphAtlas.pixels)
                {
                    float xy[2 * 8];
                    for (uint32_t i = 0; i < n; ++i)
                    {
                        xy[2 * i] = batch->vertices[i].x - ofx;
                        xy[2 * i + 1] = batch->vertices[i].y - ofy;
                    }
                    GSHwGlyphHit hit{};
                    if (glyph(xy, n, hit))
                        glyphDraw(s, out, n, hit);
                }
            if (s.texIsRt && rtFullScale())
                s.rtFull = isOneToOne(s, out, n) ? 1u : 0u;
            if (s.texIsRt && s.rtFull == 0u && s.rtFbp != s.fbp && targetFilter(s.fbp, s.fbw) != 0)
                markFiltered(s, out, n);
            // [gta-recomp] VCS draws its HUD, text, radar and menus (RwIm2D) at the largest Z, whatever the depth test
            // (RenderWare keeps ZTE on: ZTE=0 is prohibited on the GS); projected sprites (clouds, coronas) take the
            // same path at their real depth.
            bool far = true;
            float x0 = out[0].x, x1 = out[0].x;
            for (uint32_t i = 0; i < n; ++i)
            {
                x0 = std::min(x0, out[i].x);
                x1 = std::max(x1, out[i].x);
                far = far && out[i].z >= 0.99999f; // the largest Z24 / Z32 value
            }
            s.zFar = far ? 1u : 0u; // [sa] no shadow Z offset for these (draw(): the radar's map tile vs its mask)
            // 3D (widescreen presentation): depth-tested, not at the far plane
            if (s.zte && s.ztst >= 2u && !far)
                m_frame->had3d = true;
            // widescreen: the HUD keeps its 4:3 shape in the middle (gsHwSetHudSqueeze) while the picture is shown
            // wide - draws at the far plane, except full-width ones (sky, fades) and the screen effects that sample the
            // frame (drawn in strips). The scissor goes with them (the radar and menu labels are clipped by it).
            // [gta-recomp] With a HUD classifier (gsHwSetHudClassifier) the game's own HUD primitives are squeezed towards their
            // element's anchor instead, whatever their depth.
            const float squeeze = g_hudSqueeze.load(std::memory_order_relaxed);
            const float squeezeY = g_hudSqueezeY.load(std::memory_order_relaxed); // [gta-recomp] Vert+ (1: 4:3 and wider)
            const GSHwAnchorFn classifyGeo = g_hudClassifier.load(std::memory_order_relaxed);
            const GSHwAnchorExFn classifyEx = g_hudClassifierEx.load(std::memory_order_relaxed);
            const bool classify = classifyGeo || classifyEx;
            // [sa] the game's PATH1 2D (Im2D 0xa2f3, CFont 0xcb88): asked unless they sample a render target (the post chain); the classifier tells
            // the depth-tested ones (coronas) from the radar's map tile; PATH2 as before
            const bool im2dAsk = g_hudIm2dHook && gsDrawSourcePath(source) == 1u && gsDrawSourceIm2D(source) && !s.texIsRt;
            const bool im2d = im2dAsk && s.ztst == 1u; // the ZTST rule below
            const bool spriteAsk = g_hudIm2dHook && gsDrawSourceSprite(source) && !s.texIsRt; // [sa] the screen-space sprites (cb2d)
            bool hud = false; // a HUD primitive for the native layer
            float hudPivot = 0.0f, hudSqueeze = 1.0f; // its squeeze, applied in the layer (DrawCmd::hudSqueeze)
            float hudPivotY = 0.0f, hudSqueezeY = 1.0f; // [gta-recomp] Vert+ (DrawCmd::hudSqueezeY)
            // the classifier also names menus in frames without 3D (the pause menu); the squeeze is for 3D frames only.
            // [gta-recomp] A HUD layer draw records its squeeze in any widescreen frame and the layer applies it when the
            // frame turns out wide (decideShape); a draw squeezed into the buffer goes by the recording-time guess
            const bool widescreen = squeeze < 0.9999f || squeezeY < 0.9999f; // [gta-recomp] or Vert+
            const bool wide = widescreen && frameWide();
            bool keep = false; // [sa] the classifier kept the primitive out of the HUD rules
            int userPart = -1;                                    // [gta-recomp] [android] gsHwSetHudPart's part
            float appliedPivotX = 0.0f, appliedSqueezeX = 1.0f;   // what the direct path did to out[] (not the layer)
            float appliedPivotY = 0.0f, appliedSqueezeY = 1.0f;
            if ((wide || classify) && s.fbw == 10u)
            {
                uint16_t anchor = GSHwAnchorNone;
                // [gta-recomp] only PATH2 (the game's Im2D) is HUD: a 3D triangle whose corners happen to land on HUD vertex
                // positions was taken into the HUD layer and squeezed (seen at 16:9 with the per-vertex path)
                if (classify && batch && (gsDrawSourcePath(source) == 2u || im2dAsk || spriteAsk))
                {
                    float xy[2 * 8];
                    const uint32_t count = std::min<uint32_t>(batch->vertexCount, 8u);
                    for (uint32_t i = 0; i < count; ++i)
                    {
                        xy[2 * i] = batch->vertices[i].x - ofx;
                        xy[2 * i + 1] = batch->vertices[i].y - ofy;
                    }
                    if (classifyEx)
                    {
                        const GSHwDrawInfo info{gsDrawSourceProgram(source), static_cast<uint8_t>(s.ztst), static_cast<uint8_t>(s.texIsRt ? 1 : 0),
                                                static_cast<uint8_t>(m_frame->had3d ? 1 : 0), static_cast<uint8_t>(s.tme ? 1 : 0),
                                                static_cast<uint8_t>(far ? 1 : 0), static_cast<uint16_t>(s.tw), static_cast<uint16_t>(s.th),
                                                static_cast<uint16_t>(s.scx0), static_cast<uint16_t>(s.scx1), static_cast<uint16_t>(s.scy0), static_cast<uint16_t>(s.scy1)};
                        anchor = classifyEx(xy, count, info);
                    }
                    else
                        anchor = classifyGeo(xy, count);
                    if (anchor != GSHwAnchorNone)
                        g_hudClassified.fetch_add(1, std::memory_order_relaxed);
                    if ((anchor & GSHwAnchorHorizontal) == GSHwAnchorHide) // [sa] a hidden element: as if never drawn
                    {
                        g_hudHidden.fetch_add(1, std::memory_order_relaxed);
                        return;
                    }
                    if ((anchor & GSHwAnchorHorizontal) == GSHwAnchorKeep) // [sa] the sun / moon: left alone below as well
                    {
                        keep = true;
                        anchor = GSHwAnchorNone;
                    }
                    if (anchor & GSHwAnchorMenu) // [gta-recomp] the game's menu: the frame may switch to 4:3 at once
                    {
                        m_frame->menu = true;
                        anchor &= static_cast<uint16_t>(~GSHwAnchorMenu);
                    }
                    if ((anchor & GSHwAnchorHorizontal) == GSHwAnchorFill) // [sa] the scope's black surround, out to the picture's edges
                    {
                        // an outer edge (0 / 640, 0 / 448) goes to the picture's edge, an inner one to where the scope's own squeeze puts it,
                        // so the pieces still meet the scope square (the scope's circle is cut out of its texture: the world shows through)
                        const float fx = scopeSqueezeFactor(), fy = scopeSqueezeY();
                        for (uint32_t i = 0; i < n; ++i)
                        {
                            const float x = out[i].x, y = out[i].y;
                            out[i].x = x <= 1.0f ? 0.0f : x >= 639.0f ? 640.0f : 320.0f + (x - 320.0f) * fx;
                            out[i].y = y <= 1.0f ? 0.0f : y >= 447.0f ? 448.0f : 224.0f + (y - 224.0f) * fy;
                        }
                        x0 = 0.0f;
                        x1 = 640.0f;
                        anchor = static_cast<uint16_t>((anchor & ~GSHwAnchorHorizontal) | GSHwAnchorStretch);
                    }
                    if ((anchor & GSHwAnchorHorizontal) == GSHwAnchorSprite) // [sa] a corona-like sprite: squeezed about its own middle
                    {
                        keep = true;
                        anchor = GSHwAnchorNone;
                        float sx = g_hudSqueeze.load(std::memory_order_relaxed), sy = g_hudSqueezeY.load(std::memory_order_relaxed);
                        if (wide && (sx < 0.9999f || sy < 0.9999f))
                        {
                            float ya = out[0].y, yb = out[0].y;
                            for (uint32_t i = 1; i < n; ++i)
                            {
                                ya = std::min(ya, out[i].y);
                                yb = std::max(yb, out[i].y);
                            }
                            float cx = 0.5f * (x0 + x1), cy = 0.5f * (ya + yb);
                            if (spriteAsk && n == 3u) // a cb2d quad's triangles are (A,B,C) and (C,D,A), possibly turned: the middle of A-C
                            {
                                cx = 0.5f * (out[0].x + out[2].x);
                                cy = 0.5f * (out[0].y + out[2].y);
                            }
                            sx = std::min(sx, 1.0f);
                            sy = std::min(sy, 1.0f);
                            for (uint32_t i = 0; i < n; ++i)
                            {
                                out[i].x = cx + (out[i].x - cx) * sx;
                                out[i].y = cy + (out[i].y - cy) * sy;
                            }
                        }
                    }
                    hud = anchor != GSHwAnchorNone && g_hudLayer.load(std::memory_order_relaxed);
                    // [sa] HUD layout: a numbered part first (GSHwAnchorPartIndex)
                    userPart = (anchor & GSHwAnchorPartIndex) ? (anchor & GSHwAnchorPartIndex) >> GSHwAnchorPartShift
                               : (anchor & GSHwAnchorPartRadar) ? 0 : (anchor & GSHwAnchorPartCluster) ? 1 : -1;
                }
                // [sa] and the game's 2D at ZTST ALWAYS, whatever its Z (the gun icons sit at 0.0998, not at the far plane)
                if (anchor == GSHwAnchorNone && !keep && (far || im2d) && !s.texIsRt && !(x0 <= 1.0f && x1 >= 639.0f) && wide)
                    anchor = GSHwAnchorCentre;
                // [gta-recomp] the vertical anchor (Vert+) in the high bits
                uint16_t across = static_cast<uint16_t>(anchor & GSHwAnchorHorizontal);
                // [sa] the scope: about the middle with its own factor (round whatever the widening; Vert+ squeezes it vertically as the rest)
                const bool scopeAnchor = across == GSHwAnchorScope;
                float scopeSqueeze = 1.0f;
                if (scopeAnchor)
                {
                    across = GSHwAnchorCentre;
                    scopeSqueeze = scopeSqueezeFactor();
                }
                if (across != GSHwAnchorNone && across != GSHwAnchorStretch && (scopeAnchor ? scopeSqueezeY() != 1.0f : ((hud ? widescreen : wide) && squeezeY != 1.0f)))
                {
                    const float squeezeY = scopeAnchor ? scopeSqueezeY() : g_hudSqueezeY.load(std::memory_order_relaxed); // [sa] the scope: round in a stretched HUD too
                    // Vert+: y' = pivot + (y - pivot) * squeezeY, the pivot the top or bottom edge or the middle
                    const float pivotY = (anchor & GSHwAnchorTop) ? 0.0f : (anchor & GSHwAnchorBottom) ? 448.0f : 224.0f;
                    if (hud)
                    {
                        hudPivotY = pivotY;
                        hudSqueezeY = squeezeY;
                    }
                    if (!hud)
                    {
                        appliedPivotY = pivotY;
                        appliedSqueezeY = squeezeY;
                    }
                    for (uint32_t i = 0; i < n && !hud; ++i)
                        out[i].y = pivotY + (out[i].y - pivotY) * squeezeY;
                    if (!hud && (s.scy0 > 0u || s.scy1 < 447u))
                    {
                        const float a = pivotY + (s.scy0 - pivotY) * squeezeY, b = pivotY + (s.scy1 + 1.0f - pivotY) * squeezeY;
                        const bool gs = gsPixelCentreOffset() > 0.0f;
                        s.scy0 = static_cast<uint16_t>(std::max(0.0f, gs ? std::ceil(a) : std::floor(a)));
                        s.scy1 = static_cast<uint16_t>(std::max(static_cast<float>(s.scy0), std::ceil(b) - 1.0f));
                    }
                }
                if (across != GSHwAnchorNone && across != GSHwAnchorStretch && (scopeAnchor ? scopeSqueeze != 1.0f : ((hud ? widescreen : wide) && squeeze != 1.0f)))
                {
                    const float squeeze = scopeAnchor ? scopeSqueeze : g_hudSqueeze.load(std::memory_order_relaxed);
                    // x' = pivot + (x - pivot) * squeeze: the pivot stays where it is (an edge or the middle)
                    const float pivot = across == GSHwAnchorLeft ? 0.0f : across == GSHwAnchorRight ? 640.0f : 320.0f;
                    // [gta-recomp] the native layer squeezes after snapping to the PS2's pixels: squeezed first, a PS2 pixel
                    // spans several screen pixels (6 at 32:9) and the radar's scissor and corner mask rounded to different
                    // ones - a column of map beside the circle
                    if (hud)
                    {
                        hudPivot = pivot;
                        hudSqueeze = squeeze;
                    }
                    if (!hud)
                    {
                        appliedPivotX = pivot;
                        appliedSqueezeX = squeeze;
                    }
                    for (uint32_t i = 0; i < n && !hud; ++i)
                        out[i].x = pivot + (out[i].x - pivot) * squeeze;
                    if (!hud && (s.scx0 > 0u || s.scx1 < 639u))
                    {
                        // the squeezed scissor passes the pixels whose sample position falls in the squeezed span of
                        // the original pixels (GS: pixel X samples at X); outward rounding let the radar map show in
                        // a pixel column beside its corner mask
                        const float a = pivot + (s.scx0 - pivot) * squeeze, b = pivot + (s.scx1 + 1.0f - pivot) * squeeze;
                        const bool gs = gsPixelCentreOffset() > 0.0f;
                        s.scx0 = static_cast<uint16_t>(std::max(0.0f, gs ? std::ceil(a) : std::floor(a)));
                        s.scx1 = static_cast<uint16_t>(std::min(639.0f, std::ceil(b) - 1.0f));
                    }
                }
            }
            // [gta-recomp] [android] the player's HUD layout (gsHwSetHudPart): the radar or the top-right cluster scaled about
            // its corner and moved, after the squeeze. The native HUD layer applies it (appendHudDraw); else here.
            float userCX = 0.0f, userCY = 0.0f, userDX = 0.0f, userDY = 0.0f, userK = 1.0f;
            if (userPart >= 0)
            {
                userCX = g_hudPart[userPart][0].load(std::memory_order_relaxed);
                userCY = g_hudPart[userPart][1].load(std::memory_order_relaxed);
                userDX = g_hudPart[userPart][2].load(std::memory_order_relaxed);
                userDY = g_hudPart[userPart][3].load(std::memory_order_relaxed);
                userK = g_hudPart[userPart][4].load(std::memory_order_relaxed);
                if (!hud && (userK != 1.0f || userDX != 0.0f || userDY != 0.0f))
                {
                    const float cx = appliedPivotX + (userCX - appliedPivotX) * appliedSqueezeX;
                    const float cy = appliedPivotY + (userCY - appliedPivotY) * appliedSqueezeY;
                    for (uint32_t i = 0; i < n; ++i)
                    {
                        out[i].x = cx + (out[i].x - cx) * userK + userDX;
                        out[i].y = cy + (out[i].y - cy) * userK + userDY;
                    }
                    if (s.scx0 > 0u || s.scx1 < 639u || s.scy0 > 0u || s.scy1 < 447u)
                    {
                        const float ax = cx + (s.scx0 - cx) * userK + userDX, bx = cx + (s.scx1 + 1.0f - cx) * userK + userDX;
                        const float ay = cy + (s.scy0 - cy) * userK + userDY, by = cy + (s.scy1 + 1.0f - cy) * userK + userDY;
                        s.scx0 = static_cast<uint16_t>(std::clamp(std::floor(ax), 0.0f, 639.0f));
                        s.scx1 = static_cast<uint16_t>(std::clamp(std::ceil(bx) - 1.0f, static_cast<float>(s.scx0), 639.0f));
                        s.scy0 = static_cast<uint16_t>(std::clamp(std::floor(ay), 0.0f, 447.0f));
                        s.scy1 = static_cast<uint16_t>(std::clamp(std::ceil(by) - 1.0f, static_cast<float>(s.scy0), 447.0f));
                    }
                }
            }
            if (bookkeeping)
            {
                if (s.zte && s.ztst != 1u && s.zbp != s.fbp)
                    noteDepthBuffer(s);
                if (batch && depthFill(*batch, s, out, n))
                    return;
                noteTarget(s.fbp, s.fbw, s.fpsm, out, n, s.scy1);
            }
            Frame &f = *m_frame;
            const CmdType cmdType = hud ? CmdType::HudDraw : CmdType::Draw;
            DrawCmd rec{s, static_cast<uint32_t>(f.vertices.size()), 0u, source, hudPivot, hudSqueeze, hudPivotY, hudSqueezeY};
            if (hud) // [gta-recomp] [android] the layer applies the player's HUD layout (appendHudDraw)
            {
                rec.userCX = userCX;
                rec.userCY = userCY;
                rec.userDX = userDX;
                rec.userDY = userDY;
                rec.userScale = userK;
            }
            if (f.draws.empty() || f.cmds.empty() || f.cmds.back().type != cmdType || f.draws.back().source != source ||
                f.draws.back().hudPivot != hudPivot || f.draws.back().hudSqueeze != hudSqueeze ||
                f.draws.back().hudPivotY != hudPivotY || f.draws.back().hudSqueezeY != hudSqueezeY ||
                !f.draws.back().sameUser(rec) || std::memcmp(&f.draws.back().s, &s, sizeof(HwState)) != 0)
            {
                f.cmds.push_back({cmdType, static_cast<uint32_t>(f.draws.size())});
                f.draws.push_back(rec);
            }
            const size_t firstOut = f.vertices.size();
            f.vertices.insert(f.vertices.end(), out, out + n);
            // [sa] A screen effect reading a render target (the colour grade, the copies into the shown buffer) above
            // 1x: its edges go to the GS pixel boundaries (snapToPixels), so the first target pixels of the GS pixel at
            // the left / top edge are drawn too. Unsnapped, the pixel-centre offset puts an edge at GS x 0 half a GS
            // pixel into that pixel's target pixels (1 at 3x, 1-2 at the widened 3.9x): every pass left a line of them
            // unwritten at the top and the left, showing what the buffer held before (a grey line, or a line of an older
            // picture that changed from frame to frame). At 1x the same pixels as before. PS2X_HW_RT_SNAP=0: as before
            if (s.texIsRt && !hud && rtSnap())
            {
                const uint32_t kept = RhiExecutor::snapVertices(f.vertices, firstOut, s.mode);
                f.vertices.resize(firstOut + kept);
                n = kept;
                if (!n)
                {
                    if (f.draws.back().count == 0u && f.cmds.back().type == cmdType && f.cmds.back().index + 1u == f.draws.size())
                    {
                        f.cmds.pop_back();
                        f.draws.pop_back();
                    }
                    return;
                }
            }
            f.draws.back().count += n;
            ps2hle::g_gsVerticesRecorded += n; // [gta-recomp] PS2X_HLE_SURVEY
        }

        // [gta-recomp] A render target read 1:1: one texel per pixel, no rotation (VCS's copies of its picture: the shown
        // buffer, the self-copy over the sky, motion blur). The shader then reads the target at its own resolution
        // (sampleRtFull) - otherwise every copy brought the picture back to 640x448 and a higher internal resolution
        // was lost. Resampling reads (the bloom and trails downsamples, their blends back) keep PS2-texel sampling, so
        // those effects look as at 640x448. PS2X_HW_RT_FULL=0 = PS2-texel sampling everywhere.
        static bool rtFullScale()
        {
            static const bool on = [] {
                const char *e = std::getenv("PS2X_HW_RT_FULL");
                return !(e && e[0] == '0');
            }();
            return on;
        }

        static bool isOneToOne(const HwState &s, const HwVertex *v, uint32_t n)
        {
            if (n < 3u || s.mode != 0u)
                return false;
            const float su = s.fst ? 1.0f : static_cast<float>(s.tw), sv = s.fst ? 1.0f : static_cast<float>(s.th);
            auto u = [&](const HwVertex &p) { return p.s / p.q * su; };
            auto w = [&](const HwVertex &p) { return p.t / p.q * sv; };
            const double x1 = v[1].x - v[0].x, y1 = v[1].y - v[0].y, x2 = v[2].x - v[0].x, y2 = v[2].y - v[0].y;
            const double det = x1 * y2 - x2 * y1;
            if (std::fabs(det) < 1e-6)
                return false;
            const double u1 = u(v[1]) - u(v[0]), u2 = u(v[2]) - u(v[0]), v1 = w(v[1]) - w(v[0]), v2 = w(v[2]) - w(v[0]);
            const double dudx = (u1 * y2 - u2 * y1) / det, dudy = (u2 * x1 - u1 * x2) / det;
            const double dvdx = (v1 * y2 - v2 * y1) / det, dvdy = (v2 * x1 - v1 * x2) / det;
            constexpr double tol = 0.01; // the self-copy maps 448 rows to 450 texels (1.004)
            return std::fabs(dudx - 1.0) < tol && std::fabs(dvdy - 1.0) < tol && std::fabs(dudy) < tol && std::fabs(dvdx) < tol;
        }

        // [gta-recomp] A minifying, axis-aligned copy of another render target into a target named for filtering
        // (gsHwSetTargetFilter: VCS's reflection map, 640x448 onto 128x128): rtFull 2 with one target pixel's footprint
        // in source texels and the extent it reads. The executor's draw reads it filtered when the target's mode says so
        // (atstArefAfailRt.w 3); otherwise it is drawn as before.
        static void markFiltered(HwState &s, const HwVertex *v, uint32_t n)
        {
            if (n < 3u || s.mode != 0u)
                return;
            const float su = s.fst ? 1.0f : static_cast<float>(s.tw), sv = s.fst ? 1.0f : static_cast<float>(s.th);
            auto u = [&](const HwVertex &p) { return p.s / p.q * su; };
            auto w = [&](const HwVertex &p) { return p.t / p.q * sv; };
            const double x1 = v[1].x - v[0].x, y1 = v[1].y - v[0].y, x2 = v[2].x - v[0].x, y2 = v[2].y - v[0].y;
            const double det = x1 * y2 - x2 * y1;
            if (std::fabs(det) < 1e-6)
                return;
            const double u1 = u(v[1]) - u(v[0]), u2 = u(v[2]) - u(v[0]), v1 = w(v[1]) - w(v[0]), v2 = w(v[2]) - w(v[0]);
            const double dudx = (u1 * y2 - u2 * y1) / det, dudy = (u2 * x1 - u1 * x2) / det;
            const double dvdx = (v1 * y2 - v2 * y1) / det, dvdy = (v2 * x1 - v1 * x2) / det;
            if (std::fabs(dudy) > 0.01 || std::fabs(dvdx) > 0.01 || (std::fabs(dudx) < 1.5 && std::fabs(dvdy) < 1.5))
                return; // rotated, or not a reduction
            float umax = 0.0f, vmax = 0.0f;
            for (uint32_t i = 0; i < n; ++i)
            {
                umax = std::max(umax, u(v[i]));
                vmax = std::max(vmax, w(v[i]));
            }
            s.rtFull = 2u;
            s.filterX4 = static_cast<uint8_t>(std::clamp(std::lround(std::fabs(dudx) * 4.0), 1l, 255l));
            s.filterY4 = static_cast<uint8_t>(std::clamp(std::lround(std::fabs(dvdy) * 4.0), 1l, 255l));
            s.filterU = static_cast<uint16_t>(std::clamp(std::lround(umax), 1l, 2048l));
            s.filterV = static_cast<uint16_t>(std::clamp(std::lround(vmax), 1l, 2048l));
        }

        struct DepthInfo // [gta-recomp] depth buffers seen in use (see depthFill)
        {
            uint32_t zpsm = 0, fbw = 1, height = 1; // height: lowest scissor row + 1 of the draws using it
        };

        // [gta-recomp] Games clear Z by drawing a flat colour sprite into the depth buffer's memory. VCS (Z24 640x448
        // at zbp 280) draws one 640x224 CT32 sprite with FBP = 280 and ZBP = 350, Z test ALWAYS, Z write on: the colour
        // write clears the first half of the Z buffer's pages, its own depth write (Z 0 at page 350 onwards) the second
        // half. Our depth buffers are GPU textures, not VRAM, so both writes become depth clears of the rows of the real
        // depth buffer whose pages they cover. Without this the bottom half of the Z buffer kept stale depth: the world
        // vanished wherever the camera had moved (ground and sky gone when driving, after camera cuts).
        bool depthFill(const GSPrimitiveBatch &batch, const HwState &s, const HwVertex *v, uint32_t n)
        {
            if (!depthBufferAt(s.fbp) || s.tme || s.abe || s.fbmsk != 0u)
                return false;
            if (s.fpsm != GS_PSM_CT32 && s.fpsm != GS_PSM_CT24 && s.fpsm != GS_PSM_CT16 && s.fpsm != GS_PSM_CT16S)
                return false;
            float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
            for (uint32_t i = 0; i < n; ++i)
            {
                x0 = std::min(x0, v[i].x);
                x1 = std::max(x1, v[i].x);
                y0 = std::min(y0, v[i].y);
                y1 = std::max(y1, v[i].y);
            }
            // VCS draws the clear as 40 narrow column strips; each clears whole rows here (the strips together
            // cover them anyway), so the x extent is not checked
            (void)x0;
            (void)x1;
            y0 = std::max(y0, static_cast<float>(s.scy0));
            y1 = std::min(y1, static_cast<float>(s.scy1) + 1.0f);
            if (y1 <= y0)
                return true;
            const GSVertex &last = batch.vertices[batch.vertexCount - 1u];
            const uint32_t rgba = last.r | (uint32_t(last.g) << 8) | (uint32_t(last.b) << 16) | (uint32_t(last.a) << 24);
            // the colour write
            fillDepthPages(s.fbp, s.fbw, s.fpsm, y0, y1, [&](uint32_t zpsm) {
                return (zpsm == GS_PSM_Z32) ? static_cast<float>(rgba / 4294967296.0)
                     : (zpsm == GS_PSM_Z16 || zpsm == GS_PSM_Z16S) ? (rgba & 0xFFFFu) / 65536.0f
                                                                   : (rgba & 0xFFFFFFu) / 16777216.0f;
            });
            // the draw's own depth write, when it lands inside a depth buffer too
            if (s.zte && s.ztst == 1u && !s.zmsk)
            {
                const float z = v[n - 1u].z;
                fillDepthPages(s.zbp, s.fbw, s.zpsm, y0, y1, [&](uint32_t) { return z; });
            }
            return true;
        }

        // The depth buffer whose pages contain `page`, if any.
        const std::pair<const uint32_t, DepthInfo> *depthBufferAt(uint32_t page) const
        {
            for (const auto &entry : m_depthBufs)
            {
                uint32_t zpw, zph;
                pageSize(entry.second.zpsm, zpw, zph);
                const uint32_t perRow = std::max<uint32_t>(1u, (std::max<uint32_t>(entry.second.fbw, 1u) * 64u + zpw - 1u) / zpw);
                if (page >= entry.first && page < entry.first + perRow * ((entry.second.height + zph - 1u) / zph))
                    return &entry;
            }
            return nullptr;
        }

        // Rows y0..y1 of a buffer at `base` (width fbw, format psm) as a depth clear of the depth buffer holding them.
        template <typename ValueFn>
        void fillDepthPages(uint32_t base, uint32_t fbw, uint32_t psm, float y0, float y1, ValueFn value)
        {
            const auto *depth = depthBufferAt(base);
            if (!depth)
                return;
            const DepthInfo &di = depth->second;
            uint32_t pw, ph, zpw, zph;
            pageSize(psm, pw, ph);
            pageSize(di.zpsm, zpw, zph);
            const uint32_t perRow = std::max<uint32_t>(1u, (std::max<uint32_t>(fbw, 1u) * 64u + pw - 1u) / pw);
            const uint32_t depthPerRow = std::max<uint32_t>(1u, (std::max<uint32_t>(di.fbw, 1u) * 64u + zpw - 1u) / zpw);
            const uint32_t pageFirst = base - depth->first + static_cast<uint32_t>(y0) / ph * perRow;
            const uint32_t pageLast = base - depth->first + (static_cast<uint32_t>(y1) + ph - 1u) / ph * perRow; // exclusive
            DepthFillCmd fill;
            fill.zbp = depth->first;
            fill.width = di.fbw * 64u;
            fill.y0 = pageFirst / depthPerRow * zph;
            fill.y1 = (pageLast + depthPerRow - 1u) / depthPerRow * zph;
            fill.value = value(di.zpsm);
            static int logged = 0;
            static const bool hwDebug = std::getenv("PS2X_HW_DEBUG") != nullptr; // [gta-recomp] read once
            if (hwDebug && logged++ < 8)
                std::fprintf(stderr, "[gs-hw] depth fill: base=%u fbw=%u psm=%u y=%.0f..%.0f -> zbp=%u zpsm=%u rows %u..%u value %f\n", base,
                             fbw, psm, y0, y1, fill.zbp, di.zpsm, fill.y0, fill.y1, fill.value);
            Frame &f = *m_frame;
            f.cmds.push_back({CmdType::DepthFill, static_cast<uint32_t>(f.depthFills.size())});
            f.depthFills.push_back(fill);
            static int extra = 0; // a clear is two fills per frame; more would be a misread draw
            if (f.depthFills.size() > 2u && hwDebug && extra++ < 20)
                std::fprintf(stderr, "[gs-hw] unexpected depth fill #%zu this frame: base=%u fbw=%u psm=%u rows %u..%u\n", f.depthFills.size(),
                             base, fbw, psm, fill.y0, fill.y1);
        }

        void LoadClut(const GSTex0Reg &tex0, const GSTexClutReg &texclut) override
        {
            static const bool debug = std::getenv("PS2X_HW_DEBUG") != nullptr;
            if (debug && tex0.cld != 0u && m_loggedTransfers < 400u)
            {
                ++m_loggedTransfers;
                std::fprintf(stderr, "[gs-hw] clut cld=%u cbp=%u cpsm=%u csm=%u csa=%u psm=%u\n", tex0.cld, tex0.cbp, tex0.cpsm, tex0.csm,
                             tex0.csa, tex0.psm);
            }
            if (tex0.cld != 0u && loadClutFromQueuedUpload(tex0, texclut))
            {
                ++m_texStateVersion;
                return;
            }
            if (tex0.cld != 0u)
            {
                const bool eightBit = tex0.psm == GS_PSM_T8 || tex0.psm == GS_PSM_T8H;
                if (materializeRectKeepTransfer(tex0.cpsm, tex0.cbp, 1u, 0u, 0u, eightBit ? 16u : 8u, eightBit ? 16u : 2u))
                    ++m_lazyWhy[0];
            }
            m_cpu.LoadClut(tex0, texclut);
            ++m_texStateVersion;
        }

        // [gta-recomp] docs/FULLY_NATIVE.md step 3c: a texture decoded on a cache miss from the queued upload that wrote it,
        // not from CPU VRAM. Each texel is read at its own VRAM address (GSMem::PixelBits) out of the upload's pixels at
        // theirs - the GS's own relation between the two formats, so a T8 texture the game sent as CT32 decodes too -
        // then converted as DecodeTexture does (CLUT / TEXA). Used when one queued upload is the latest writer of every
        // block the texture reads and holds every texel; otherwise VRAM as before. PS2X_HW_DECODE_FROM_UPLOAD=0: always
        // VRAM. PS2X_HW_DECODE_VERIFY=1: the VRAM decode runs as well and every pixel is compared.
        // [sa] decodeFromQueuedUpload's texel -> upload bit position mapping (kept per layout pair)
        struct TexMapKey
        {
            // the texture base relative to the upload's: both layouts move with their base (the mapping does not depend on
            // where the pair sits, as long as neither wraps around the 4 MB: TexMap::ok / relUpMax / relTexMax)
            uint32_t dpsm, dbw, dsax, dsay, uw, uh, psm, tbw, w, h;
            int64_t delta;
            bool operator==(const TexMapKey &o) const
            {
                return dpsm == o.dpsm && dbw == o.dbw && dsax == o.dsax && dsay == o.dsay && uw == o.uw && uh == o.uh &&
                       psm == o.psm && tbw == o.tbw && w == o.w && h == o.h && delta == o.delta;
            }
        };
        struct TexMapKeyHash
        {
            size_t operator()(const TexMapKey &k) const
            {
                uint64_t h = 1469598103934665603ull;
                for (uint64_t v : {uint64_t{k.dpsm}, uint64_t{k.dbw}, uint64_t{k.dsax}, uint64_t{k.dsay}, uint64_t{k.uw}, uint64_t{k.uh}, uint64_t{k.psm},
                                   uint64_t{k.tbw}, uint64_t{k.w}, uint64_t{k.h}, static_cast<uint64_t>(k.delta)})
                    h = (h ^ v) * 1099511628211ull;
                return static_cast<size_t>(h);
            }
        };
        struct TexMap
        {
            bool valid = false;
            uint32_t width = 0;     // bits of one texel
            uint64_t needBits = 0;  // the upload must hold this many bits
            bool ok = false;        // no pixel of either layout wrapped around the 4 MB when it was built
            uint64_t relUpMax = 0, relTexMax = 0; // highest bit of the upload's / the texture's pixels from their base
            std::vector<uint32_t> at; // per texel (y * w + x): the bit position in the upload's data
        };
        std::unordered_map<TexMapKey, TexMap, TexMapKeyHash> m_texMaps;

        // The general mapping (unchanged rules): the upload's pixels by VRAM address, then each texel's bits.
        void buildTexMap(TexMap &map, const GSTransferCommand &c, const GSTex0Reg &t, uint32_t ubits, uint32_t uw, uint32_t uh,
                         uint32_t w, uint32_t h)
        {
            map.valid = false;
            map.ok = false;
            map.at.clear();
            const uint64_t upBase = static_cast<uint64_t>(c.bitbltbuf.dbp) * 2048u, texBase = static_cast<uint64_t>(t.tbp0) * 2048u;
            bool wrapped = false;
            uint64_t relUp = 0, relTex = 0;
            uint32_t lo = ~0u, hi = 0u;
            for (uint32_t pass = 0; pass < 2u; ++pass)
            {
                for (uint32_t v = 0; v < uh; ++v)
                    for (uint32_t u = 0; u < uw; ++u)
                    {
                        uint32_t bit = 0, width = 0;
                        if (!GSMem::PixelBits(c.bitbltbuf.dpsm, c.bitbltbuf.dbp, c.bitbltbuf.dbw, c.trxpos.dsax + u, c.trxpos.dsay + v, bit, width))
                            return;
                        const uint32_t key = bit / ubits;
                        if (pass == 0u)
                        {
                            if (bit < upBase)
                                wrapped = true;
                            else
                                relUp = std::max<uint64_t>(relUp, bit - upBase);
                            lo = std::min(lo, key);
                            hi = std::max(hi, key);
                        }
                        else
                            m_scratchPixelAt[key - lo] = static_cast<int32_t>(v * uw + u);
                    }
                if (pass == 0u)
                {
                    if (lo > hi || hi - lo > (64u << 20) / 4u)
                        return;
                    m_scratchPixelAt.assign(hi - lo + 1u, -1);
                }
            }
            map.at.resize(static_cast<size_t>(w) * h);
            uint64_t need = 0;
            uint32_t texelWidth = 0;
            for (uint32_t y = 0; y < h; ++y)
                for (uint32_t x = 0; x < w; ++x)
                {
                    uint32_t bit = 0, width = 0;
                    if (!GSMem::PixelBits(t.psm, t.tbp0, t.tbw, x, y, bit, width) || width > 32u)
                        return;
                    const uint32_t key = bit / ubits, within = bit % ubits;
                    if (bit < texBase)
                        wrapped = true;
                    else
                        relTex = std::max<uint64_t>(relTex, bit - texBase);
                    if (key < lo || key > hi || within + width > ubits || m_scratchPixelAt[key - lo] < 0)
                        return; // a texel the upload does not hold
                    const uint64_t at = static_cast<uint64_t>(m_scratchPixelAt[key - lo]) * ubits + within;
                    if (at > 0xFFFFFFFFull)
                        return;
                    map.at[static_cast<size_t>(y) * w + x] = static_cast<uint32_t>(at);
                    need = std::max<uint64_t>(need, at + width);
                    texelWidth = width; // (one format: the same for every texel)
                }
            map.width = texelWidth;
            map.needBits = need;
            map.ok = !wrapped && upBase + relUp < (1ull << 25) && texBase + relTex < (1ull << 25);
            map.relUpMax = relUp;
            map.relTexMax = relTex;
            map.valid = true;
        }

        bool decodeFromQueuedUpload(const GSDrawState &d, std::vector<uint32_t> &out)
        {
            static const bool on = [] {
                const char *e = std::getenv("PS2X_HW_DECODE_FROM_UPLOAD");
                return !(e && e[0] == '0');
            }();
            static const bool verify = std::getenv("PS2X_HW_DECODE_VERIFY") != nullptr;
            if (!on || m_pendingUploads.empty())
                return false;
            const GSTex0Reg &t = d.context.tex0;
            const uint32_t w = d.textureWidth, h = d.textureHeight;
            m_scratchRead.clear();
            rectBlocks(t.psm, t.tbp0, t.tbw, 0u, 0u, w, h, m_scratchRead, nullptr);
            const PendingUpload *source = soleQueuedWriter(m_scratchRead);
            if (!source)
                return false;
            const GSTransferCommand &c = source->cmd;
            const uint32_t ubits = static_cast<uint32_t>(transferBitsPerPixel(c.bitbltbuf.dpsm));
            if (ubits != 32u && ubits != 16u && ubits != 8u && ubits != 4u)
                return false;
            const uint32_t uw = c.trxreg.rrw, uh = c.trxreg.rrh;
            // [gta-recomp] (2026-10-26) the upload wrote the texture in its own format, at its base, width and origin: the
            // texel at (x, y) is the upload's pixel at (x, y) - the swizzle maps both to the same VRAM bits - as long as no
            // row is wider than the buffer (where addresses alias). The texels straight from the pixels, without three
            // GSMem::PixelBits per texel (most of the GS stage's time in a texture-streaming burst). PS2X_HW_DECODE_FAST=0:
            // the general mapping always.
            static const bool fast = [] {
                const char *e = std::getenv("PS2X_HW_DECODE_FAST");
                return !(e && e[0] == '0');
            }();
            if (fast && c.bitbltbuf.dpsm == t.psm && c.bitbltbuf.dbp == t.tbp0 && c.bitbltbuf.dbw == t.tbw && c.trxpos.dsax == 0u &&
                c.trxpos.dsay == 0u && uw >= w && uh >= h && t.tbw != 0u && uw <= t.tbw * 64u &&
                static_cast<uint64_t>(uw) * uh * ubits <= static_cast<uint64_t>(source->size()) * 8u)
            {
                uint32_t width = 0, bit = 0;
                if (!GSMem::PixelBits(t.psm, t.tbp0, t.tbw, 0u, 0u, bit, width) || width != ubits)
                    goto general; // (a format whose texels are not the upload's whole pixels: P8H / P4HL / P4HH)
                thread_local std::vector<uint32_t> direct;
                direct.resize(static_cast<size_t>(w) * h);
                const uint8_t *px = source->bytes();
                for (uint32_t y = 0; y < h; ++y)
                {
                    const size_t row = static_cast<size_t>(y) * uw;
                    uint32_t *o = direct.data() + static_cast<size_t>(y) * w;
                    if (ubits == 32u)
                        std::memcpy(o, px + row * 4u, static_cast<size_t>(w) * 4u);
                    else if (ubits == 16u)
                        for (uint32_t x = 0; x < w; ++x)
                        {
                            uint16_t v;
                            std::memcpy(&v, px + (row + x) * 2u, 2);
                            o[x] = v;
                        }
                    else if (ubits == 8u)
                        for (uint32_t x = 0; x < w; ++x)
                            o[x] = px[row + x];
                    else // 4 bits, low nibble first
                        for (uint32_t x = 0; x < w; ++x)
                            o[x] = (px[(row + x) >> 1] >> (((row + x) & 1u) * 4u)) & 0xFu;
                }
                m_cpu.DecodeTextureFromTexels(d, direct, out);
                ++m_decodeFromUpload;
                ++m_decodeFast;
                if (verify)
                {
                    std::vector<uint32_t> fromVram;
                    materializeRectKeepTransfer(t.psm, t.tbp0, t.tbw, 0u, 0u, w, h);
                    m_cpu.DecodeTexture(d, fromVram);
                    ++(fromVram == out ? m_decodeVerifySame : m_decodeVerifyDiffer);
                    if ((m_decodeVerifySame + m_decodeVerifyDiffer) % 500u == 0u)
                        std::fprintf(stderr, "[gs-hw] textures from upload checked: %llu the same as from VRAM, %llu differ\n",
                                     (unsigned long long)m_decodeVerifySame, (unsigned long long)m_decodeVerifyDiffer);
                }
                return true;
            }
        general:
            // [sa] the mapping texel -> bit position in the upload's pixels depends only on the two layouts (formats, bases,
            // widths, sizes), not on the data: kept between decodes (it was two GSMem::PixelBits per texel and one per
            // upload pixel on every texture a frame re-sends in another format). SA_GS_TEXMAP_CACHE=0: computed every time.
            thread_local std::vector<uint32_t> texels;
            {
                static const bool cacheOn = [] {
                    const char *e = std::getenv("SA_GS_TEXMAP_CACHE");
                    return !(e && e[0] == '0');
                }();
                const TexMapKey key{c.bitbltbuf.dpsm, c.bitbltbuf.dbw, c.trxpos.dsax, c.trxpos.dsay, uw, uh, t.psm, t.tbw, w, h,
                                    static_cast<int64_t>(t.tbp0) - static_cast<int64_t>(c.bitbltbuf.dbp)};
                const TexMap *map = nullptr;
                TexMap fresh;
                if (cacheOn)
                {
                    auto it = m_texMaps.find(key);
                    if (it == m_texMaps.end())
                    {
                        if (m_texMaps.size() >= 256u)
                            m_texMaps.clear();
                        it = m_texMaps.emplace(key, TexMap{}).first;
                        buildTexMap(it->second, c, t, ubits, uw, uh, w, h);
                        map = &it->second;
                    }
                    else
                    {
                        map = &it->second;
                        // a stored mapping serves any base pair of the same distance as long as neither layout wraps
                        if (map->valid && (!map->ok || static_cast<uint64_t>(c.bitbltbuf.dbp) * 2048u + map->relUpMax >= (1ull << 25) ||
                                           static_cast<uint64_t>(t.tbp0) * 2048u + map->relTexMax >= (1ull << 25)))
                            map = nullptr;
                    }
                }
                if (!map)
                {
                    buildTexMap(fresh, c, t, ubits, uw, uh, w, h);
                    map = &fresh;
                }
                if (!map->valid || map->needBits > static_cast<uint64_t>(source->size()) * 8u)
                    return false;
                // each texel's bits out of the upload's pixel holding them
                const size_t count = static_cast<size_t>(w) * h;
                texels.resize(count);
                const uint8_t *bytes = source->bytes();
                const uint64_t mask = (map->width >= 32u) ? 0xFFFFFFFFull : ((1ull << map->width) - 1ull);
                const size_t total = source->size();
                const uint32_t *atBits = map->at.data();
                for (size_t k = 0; k < count; ++k)
                {
                    const size_t at = atBits[k];
                    uint64_t word = 0;
                    std::memcpy(&word, bytes + at / 8u, std::min<size_t>(8u, total - at / 8u));
                    texels[k] = static_cast<uint32_t>((word >> (at % 8u)) & mask);
                }
            }
            m_cpu.DecodeTextureFromTexels(d, texels, out);
            ++m_decodeFromUpload;
            if (c.bitbltbuf.dpsm != t.psm)
                ++m_decodeCrossFormat;
            if (verify)
            {
                std::vector<uint32_t> fromVram;
                materializeRectKeepTransfer(t.psm, t.tbp0, t.tbw, 0u, 0u, w, h);
                m_cpu.DecodeTexture(d, fromVram);
                const bool same = fromVram == out;
                ++(same ? m_decodeVerifySame : m_decodeVerifyDiffer);
                if (!same && m_decodeVerifyDiffer <= 8u)
                {
                    size_t k = 0;
                    while (k < out.size() && k < fromVram.size() && out[k] == fromVram[k])
                        ++k;
                    std::fprintf(stderr, "[gs-hw] texture from upload differs: tbp %u tbw %u psm %u %ux%u from upload dpsm %u %ux%u at (%u, %u); "
                                         "first at texel %zu: %08x vs VRAM %08x\n", t.tbp0, t.tbw, t.psm, w, h, c.bitbltbuf.dpsm, uw, uh,
                                 c.trxpos.dsax, c.trxpos.dsay, k, k < out.size() ? out[k] : 0u, k < fromVram.size() ? fromVram[k] : 0u);
                }
                if ((m_decodeVerifySame + m_decodeVerifyDiffer) % 500u == 0u)
                    std::fprintf(stderr, "[gs-hw] textures from upload checked: %llu the same as from VRAM, %llu differ\n",
                                 (unsigned long long)m_decodeVerifySame, (unsigned long long)m_decodeVerifyDiffer);
            }
            return true;
        }

        // [gta-recomp] docs/FULLY_NATIVE.md step 3: a CLUT load reads its palette from the queued upload that wrote it - the
        // linear rectangle the game sent - instead of writing that upload (and every queued upload overlapping it) into
        // CPU VRAM to read it back. VCS uploads each texture's CLUT with the texture on every bind, so this was ~80% of
        // the swizzled VRAM writes while driving. Used when one queued whole upload at the CLUT's base, in its format,
        // is the latest writer of every block the load reads and covers the pixels it reads; otherwise VRAM as before.
        // PS2X_HW_CLUT_FROM_UPLOAD=0: always VRAM. PS2X_HW_CLUT_VERIFY=1: the VRAM load runs as well and the 512 CLUT
        // entries are compared.
        bool loadClutFromQueuedUpload(const GSTex0Reg &tex0, const GSTexClutReg &texclut)
        {
            static const bool on = [] {
                const char *e = std::getenv("PS2X_HW_CLUT_FROM_UPLOAD");
                return !(e && e[0] == '0');
            }();
            static const bool verify = std::getenv("PS2X_HW_CLUT_VERIFY") != nullptr;
            if (!on || m_pendingUploads.empty())
                return false;
            const bool eightBit = tex0.psm == GS_PSM_T8 || tex0.psm == GS_PSM_T8H;
            const bool csm2 = tex0.csm != 0u;
            const uint32_t bw = csm2 ? std::max<uint32_t>(texclut.cbw, 1u) : 1u;
            const uint32_t x0 = csm2 ? texclut.cou * 16u : 0u, y0 = csm2 ? texclut.cov : 0u;
            const uint32_t w = csm2 ? (eightBit ? 256u : 16u) : (eightBit ? 16u : 8u), h = csm2 ? 1u : (eightBit ? 16u : 2u);
            m_scratchRead.clear();
            rectBlocks(tex0.cpsm, tex0.cbp, bw, x0, y0, w, h, m_scratchRead, nullptr);
            const PendingUpload *source = soleQueuedWriter(m_scratchRead);
            if (!source)
                return false;
            const GSTransferCommand &c = source->cmd;
            if (c.bitbltbuf.dbp != tex0.cbp || c.bitbltbuf.dpsm != tex0.cpsm || c.trxpos.dsax != 0u || c.trxpos.dsay != 0u ||
                (c.bitbltbuf.dpsm != GS_PSM_CT32 && c.bitbltbuf.dpsm != GS_PSM_CT16))
                return false;
            const int loaded = m_cpu.LoadClutFromRect(tex0, texclut, source->bytes(), c.trxreg.rrw, c.trxreg.rrh);
            if (loaded < 0)
                return false;
            ++m_clutFromUpload;
            if (verify && loaded > 0)
            {
                const std::array<uint16_t, 512> fromUpload = m_cpu.ClutEntries();
                materializeRectKeepTransfer(tex0.cpsm, tex0.cbp, bw, x0, y0, w, h);
                m_cpu.ReloadClutFromVram(tex0, texclut);
                const bool same = fromUpload == m_cpu.ClutEntries();
                ++(same ? m_clutVerifySame : m_clutVerifyDiffer);
                if (!same && m_clutVerifyDiffer <= 8u)
                    std::fprintf(stderr, "[gs-hw] clut from upload differs: cbp %u cpsm %u csm %u csa %u psm %u upload %ux%u\n", tex0.cbp,
                                 tex0.cpsm, tex0.csm, tex0.csa, tex0.psm, c.trxreg.rrw, c.trxreg.rrh);
                if ((m_clutVerifySame + m_clutVerifyDiffer) % 100000u == 0u)
                    std::fprintf(stderr, "[gs-hw] clut from upload checked: %llu the same as from VRAM, %llu differ\n",
                                 (unsigned long long)m_clutVerifySame, (unsigned long long)m_clutVerifyDiffer);
            }
            return true;
        }

        void BeginTransfer(const GSTransferCommand &command) override
        {
            if (command.direction != 0u) // local -> host / local -> local read VRAM right away
                materializeAll();
            m_transfer = command;
            m_cpu.BeginTransfer(command);
            static const bool debug = std::getenv("PS2X_HW_DEBUG") != nullptr;
            if (debug && m_loggedTransfers < 400u)
            {
                ++m_loggedTransfers;
                std::fprintf(stderr, "[gs-hw] transfer dir=%u sbp=%u sbw=%u spsm=%u ss=%u,%u -> dbp=%u dbw=%u dpsm=%u ds=%u,%u size=%ux%u\n",
                             command.direction, command.bitbltbuf.sbp, command.bitbltbuf.sbw, command.bitbltbuf.spsm,
                             command.trxpos.ssax, command.trxpos.ssay, command.bitbltbuf.dbp, command.bitbltbuf.dbw,
                             command.bitbltbuf.dpsm, command.trxpos.dsax, command.trxpos.dsay, command.trxreg.rrw, command.trxreg.rrh);
            }
            if (command.direction == 2u) // local -> local: destination pages change
                touchTransferDest();
        }

        void UploadImage(const uint8_t *data, uint32_t sizeBytes) override { uploadImage(data, sizeBytes, nullptr); }

        // [gta-recomp] an interned image (the chain walker's, gsSubmitImageShared): its hash known, its bytes kept by reference
        // in a queued upload instead of copied
        void UploadImageShared(GSImageBytes *image) override
        {
            uploadImage(image->bytes.data(), static_cast<uint32_t>(image->bytes.size()), image);
            image->release();
        }

        void uploadImage(const uint8_t *data, uint32_t sizeBytes, GSImageBytes *image)
        {
            static const bool debug = std::getenv("PS2X_HW_DEBUG") != nullptr;
            if (debug && m_transfer.bitbltbuf.dbp >= 13584u && m_transfer.bitbltbuf.dbp < 13600u && m_loggedTransfers < 400u)
            {
                std::fprintf(stderr, "[gs-hw]   data %u bytes: %02x%02x%02x%02x %02x%02x%02x%02x\n", sizeBytes, data[0], data[1], data[2],
                             data[3], data[4], data[5], data[6], data[7]);
                static int dumpedCluts = 0;
                if (sizeBytes == 1024u && dumpedCluts < 8)
                {
                    char name[32];
                    std::snprintf(name, sizeof(name), "hw_clut%d.bin", dumpedCluts++);
                    if (FILE *f = std::fopen(name, "wb"))
                    {
                        std::fwrite(data, 1, sizeBytes, f);
                        std::fclose(f);
                    }
                }
            }
            if (debug && sizeBytes >= 65536u)
            {
                uint64_t h = 1469598103934665603ull;
                for (uint32_t i = 0; i < sizeBytes; ++i)
                    h = (h ^ data[i]) * 1099511628211ull;
                std::fprintf(stderr, "[gs-hw] upload %u bytes dpsm=%u fnv=%016llx first=%02x%02x%02x%02x%02x%02x%02x%02x\n", sizeBytes,
                             m_transfer.bitbltbuf.dpsm, static_cast<unsigned long long>(h), data[0], data[1], data[2], data[3], data[4],
                             data[5], data[6], data[7]);
                static int dumped = 0;
                if (dumped < 8 && sizeBytes == 262144u)
                {
                    char name[32];
                    std::snprintf(name, sizeof(name), "hw_upload%d.bin", dumped++);
                    if (FILE *f = std::fopen(name, "wb"))
                    {
                        std::fwrite(data, 1, sizeBytes, f);
                        std::fclose(f);
                    }
                }
            }
            // [gta-recomp] No data: VCS's upload header packet ends with the IMAGE tag and the pixels follow in the next DIRECT
            // (PS2Memory::submitVif1DirectData), so the front end hands over 0 bytes first. Nothing is written - and nothing
            // queued may be forced out or have its page generations bumped for it (it was ~240k forced writes / 5 s driving).
            if (sizeBytes == 0u)
                return;
            // [gta-recomp] the raster this upload sends (gsHwSetUploadSource), when its size says it is that one
            const uint32_t raster = t_uploadSourceBytes == sizeBytes ? t_uploadSourceAddress : 0u;
            t_uploadSourceBytes = 0u;
            // [gta-recomp] Games re-send the same textures every frame. A whole-transfer upload identical to the last
            // one to the same place, with nothing else written to those pages since, changes nothing: skip the
            // swizzled write and keep the page generations (so cached GPU textures stay valid).
            const GSTransferCommand &t = m_transfer;
            uint32_t first = 0, last = 0;
            pageRange(t.bitbltbuf.dbp, t.bitbltbuf.dbw, t.bitbltbuf.dpsm, t.trxpos.dsax, t.trxpos.dsay, t.trxreg.rrw, t.trxreg.rrh,
                      first, last);
            const uint64_t bitsPerPixel = transferBitsPerPixel(t.bitbltbuf.dpsm);
            const bool wholeTransfer = bitsPerPixel != 0u && last <= kPages &&
                                       static_cast<uint64_t>(t.trxreg.rrw) * t.trxreg.rrh * bitsPerPixel / 8u == sizeBytes;
            uint64_t uploadKey = 0, dataHash = 0;
            { // PS2X_HW_UPSTATS=1: upload kinds every 5 s
                static const bool stats = std::getenv("PS2X_HW_UPSTATS") != nullptr;
                static uint64_t whole = 0, partial = 0, bytesWhole = 0, bytesPartial = 0;
                static auto last = ps2x::hostNow();
                if (stats)
                {
                    (wholeTransfer ? whole : partial) += 1;
                    (wholeTransfer ? bytesWhole : bytesPartial) += sizeBytes;
                    if (!wholeTransfer && partial < 20)
                        std::fprintf(stderr, "[upload] partial: %u bytes, rect %ux%u psm %u (expects %llu)\n", sizeBytes, t.trxreg.rrw,
                                     t.trxreg.rrh, t.bitbltbuf.dpsm,
                                     static_cast<unsigned long long>(uint64_t(t.trxreg.rrw) * t.trxreg.rrh * bitsPerPixel / 8u));
                    const auto now = ps2x::hostNow();
                    if (now - last > std::chrono::seconds(5))
                    {
                        last = now;
                        std::fprintf(stderr, "[upload] whole %llu (%llu KB) partial %llu (%llu KB) skipped %llu\n",
                                     (unsigned long long)whole, (unsigned long long)(bytesWhole >> 10), (unsigned long long)partial,
                                     (unsigned long long)(bytesPartial >> 10), (unsigned long long)m_skippedUploads);
                        whole = partial = bytesWhole = bytesPartial = 0;
                        m_skippedUploads = 0;
                    }
                }
            }
            if (wholeTransfer)
            {
                uploadKey = mix64(mix64(0x51ull, t.bitbltbuf.dbp | (uint64_t(t.bitbltbuf.dbw) << 16) | (uint64_t(t.bitbltbuf.dpsm) << 24) |
                                                     (uint64_t(t.trxpos.dsax) << 32) | (uint64_t(t.trxpos.dsay) << 48)),
                                  t.trxreg.rrw | (uint64_t(t.trxreg.rrh) << 16) | (uint64_t(sizeBytes) << 32));
                dataHash = image ? image->hash : hashBytes(data, sizeBytes); // [gta-recomp] (interned: hashed once, when interned)
                // [gta-recomp][lcs] not with block content keys: LCS refills one VRAM area before every draw, so an upload
                // identical to the last one at its place with nothing written since never comes (0 of ~700k a second) and the
                // map's lookup and update per upload were spent for nothing
                auto it = blockContentKeys() ? m_uploads.end() : m_uploads.find(uploadKey);
                if (it != m_uploads.end() && it->second.hash == dataHash && it->second.first == first && it->second.gens.size() == last - first)
                {
                    bool untouched = true;
                    for (uint32_t p = first; p < last && untouched; ++p)
                        untouched = m_pageGen[p] == it->second.gens[p - first];
                    if (untouched)
                    {
                        ++m_skippedUploads;
                        return;
                    }
                }
            }
            const uint32_t dpsm = t.bitbltbuf.dpsm;
            if (wholeTransfer && sizeBytes != 0u && lazyUploadsEnabled() &&
                (dpsm == GS_PSM_T4 || dpsm == GS_PSM_T8 || dpsm == GS_PSM_CT32 || dpsm == GS_PSM_CT16) && !overlapsRenderTarget(first, last))
            {
                m_uploadRaster = raster;
                deferUpload(data, sizeBytes, image);
            }
            else
            {
                { // PS2X_HW_UPSTATS=1: why an upload is written straight away
                    static const bool stats = std::getenv("PS2X_HW_UPSTATS") != nullptr;
                    if (stats)
                    {
                        static std::map<std::string, uint64_t> why;
                        static auto lastWhy = ps2x::hostNow();
                        char key[96];
                        std::snprintf(key, sizeof(key), "%s psm %u %ux%u %u bytes%s", !wholeTransfer ? "partial" : "whole", dpsm, t.trxreg.rrw, t.trxreg.rrh, sizeBytes,
                                      wholeTransfer && overlapsRenderTarget(first, last) ? " over a render target" : "");
                        ++why[key];
                        if (ps2x::hostNow() - lastWhy > std::chrono::seconds(5))
                        {
                            lastWhy = ps2x::hostNow();
                            std::vector<std::pair<uint64_t, std::string>> top;
                            for (const auto &[k, n] : why)
                                top.push_back({n, k});
                            std::sort(top.rbegin(), top.rend());
                            for (size_t i = 0; i < top.size() && i < 8u; ++i)
                                std::fprintf(stderr, "[upload] direct %llu: %s\n", (unsigned long long)top[i].first, top[i].second.c_str());
                            why.clear();
                        }
                    }
                }
                if (prepareDirectUpload() && ++m_lazyWhy[2])
                    m_cpu.BeginTransfer(m_transfer); // replaying queued uploads replaced the CPU backend's transfer state
                m_cpu.UploadImage(data, sizeBytes);
            }
            touchTransferDest();
            if (wholeTransfer)
            {
                UploadInfo &info = m_uploadAt[t.bitbltbuf.dbp];
                // [sa] an upload to another position of the same base pointer (SA sends a T8 raster's palette to (0, h/2) of the
                // raster's own base right after its pixels) keeps the one at the origin for the block-level keys (originUploads)
                if ((t.trxpos.dsax | t.trxpos.dsay) && info.x == 0u && info.y == 0u && !info.blocks.empty() && blockContentKeys() &&
                    originUploads())
                    m_uploadAtOrigin[t.bitbltbuf.dbp] = std::move(info);
                info.hash = dataHash;
                info.raster = raster;
                info.dbw = t.bitbltbuf.dbw;
                info.dpsm = t.bitbltbuf.dpsm;
                info.x = t.trxpos.dsax;
                info.y = t.trxpos.dsay;
                info.w = t.trxreg.rrw;
                info.h = t.trxreg.rrh;
                info.first = first;
                info.gens.assign(m_pageGen + first, m_pageGen + last);
                if (blockContentKeys()) // [gta-recomp][lcs] the blocks it wrote and their generations now (bindTextureUncached)
                {
                    info.blocks = m_lastUploadBlocks;
                    info.blockGens.resize(info.blocks.size());
                    for (size_t i = 0; i < info.blocks.size(); ++i)
                        info.blockGens[i] = m_blockGen[info.blocks[i] % kBlocks];
                }
                if (!blockContentKeys()) // [gta-recomp][lcs] (the skip above)
                {
                    if (m_uploads.size() > 4096u)
                        m_uploads.clear();
                    UploadRecord &rec = m_uploads[uploadKey];
                    rec.hash = dataHash;
                    rec.first = first;
                    rec.gens.assign(m_pageGen + first, m_pageGen + last);
                }
            }
        }

        static uint64_t transferBitsPerPixel(uint32_t psm)
        {
            switch (psm)
            {
            case GS_PSM_CT32: case GS_PSM_Z32: return 32u;
            case GS_PSM_CT24: case GS_PSM_Z24: return 24u;
            case GS_PSM_CT16: case GS_PSM_CT16S: case GS_PSM_Z16: case GS_PSM_Z16S: return 16u;
            case GS_PSM_T8: case GS_PSM_T8H: return 8u;
            case GS_PSM_T4: case GS_PSM_T4HL: case GS_PSM_T4HH: return 4u;
            default: return 0u;
            }
        }

        static uint64_t hashBytes(const uint8_t *data, uint32_t size)
        {
            // [gta-recomp] four independent lanes (one multiply chain was the cost of hashing every streamed upload)
            uint64_t h[4] = {0x9E3779B97F4A7C15ull ^ size, 0xC2B2AE3D27D4EB4Full, 0x165667B19E3779F9ull, 0x27D4EB2F165667C5ull};
            uint32_t i = 0;
            for (; i + 32u <= size; i += 32u)
                for (int l = 0; l < 4; ++l)
                {
                    uint64_t v;
                    std::memcpy(&v, data + i + l * 8u, 8);
                    h[l] = (h[l] ^ (v * 0xBF58476D1CE4E5B9ull)) * 0x94D049BB133111EBull;
                    h[l] ^= h[l] >> 29;
                }
            for (; i + 8u <= size; i += 8u)
            {
                uint64_t v;
                std::memcpy(&v, data + i, 8);
                h[0] = (h[0] ^ (v * 0xBF58476D1CE4E5B9ull)) * 0x94D049BB133111EBull;
                h[0] ^= h[0] >> 29;
            }
            for (; i < size; ++i)
                h[0] = (h[0] ^ data[i]) * 0x100000001B3ull;
            return mix64(mix64(mix64(h[0], h[1]), h[2]), h[3]);
        }

        // [gta-recomp] queued uploads' data buffers, kept with their capacity (an allocation and a free per streamed
        // texture before)
        std::vector<std::vector<uint8_t>> m_uploadBufferPool;
        void recycleUploadData(std::vector<uint8_t> &data)
        {
            if (m_uploadBufferPool.size() < 256u && data.capacity() <= (1u << 20))
            {
                data.clear();
                m_uploadBufferPool.push_back(std::move(data));
            }
            std::vector<uint8_t>().swap(data);
        }

        std::vector<std::vector<uint16_t>> m_blockListPool; // [gta-recomp] queued uploads' block lists (deferUpload)
        void recycleBlockList(std::vector<uint16_t> &blocks)
        {
            if (m_blockListPool.size() < 1024u && blocks.capacity() <= 4096u)
            {
                blocks.clear();
                m_blockListPool.push_back(std::move(blocks));
            }
            std::vector<uint16_t>().swap(blocks);
        }

        void Flush() override { m_cpu.Flush(); }
        void TextureFlush() override { m_cpu.TextureFlush(); }
        void Sync(GSSyncReason reason) override { m_cpu.Sync(reason); }
        PresentationFrame Present(const GSPresentationRequest &request) override { return m_cpu.Present(request); }

        bool ClearFramebuffer(const GSContext &context, uint32_t rgba) override
        {
            materializeAllKeepTransfer();
            HwState s{};
            s.fbp = context.frame.fbp;
            s.fbw = context.frame.fbw;
            s.fpsm = context.frame.psm;
            s.scx0 = context.scissor.x0;
            s.scy0 = context.scissor.y0;
            s.scx1 = context.scissor.x1;
            s.scy1 = context.scissor.y1;
            Frame &f = *m_frame;
            f.cmds.push_back({CmdType::Clear, static_cast<uint32_t>(f.clears.size())});
            f.clears.push_back({s, rgba});
            m_cpu.ClearFramebuffer(context, rgba);
            return true;
        }

        uint32_t ConsumeLocalToHostBytes(uint8_t *dst, uint32_t maxBytes) override
        {
            materializeAllKeepTransfer();
            return m_cpu.ConsumeLocalToHostBytes(dst, maxBytes);
        }
        uint32_t ReadVram(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y) const override
        {
            const_cast<HwBackend *>(this)->materializeAllKeepTransfer();
            return m_cpu.ReadVram(psm, base, bw, x, y);
        }
        void WriteVram(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y, uint32_t value) override
        {
            materializeAllKeepTransfer();
            m_cpu.WriteVram(psm, base, bw, x, y, value);
        }
        void SnapshotVram(std::vector<uint8_t> &out) const override
        {
            const_cast<HwBackend *>(this)->materializeAllKeepTransfer();
            m_cpu.SnapshotVram(out);
        }
        GSTransferSnapshot GetTransferSnapshot() const override
        {
            const_cast<HwBackend *>(this)->materializeAllKeepTransfer();
            return m_cpu.GetTransferSnapshot();
        }

        // ---- [gta-recomp] lazy texture uploads ---------------------------------------------------------------------
        // VCS re-sends its T4/T8 model textures into shared VRAM every frame (~20 MB/s). The GPU side finds them in
        // its content-keyed texture cache, so the swizzled copy in CPU VRAM is only needed when something reads those
        // bytes: a texture decode on a cache miss, a CLUT load, a readback, a local transfer, a clear. Whole T4/T8
        // uploads (not over a render target) are therefore queued and written into CPU VRAM - in order, together with
        // every earlier queued upload overlapping them - only when such a read touches their 256-byte blocks. Blocks,
        // not pages: VCS keeps each texture's CLUT in the same page. A queued upload whose blocks have all been
        // completely overwritten by later uploads is dropped (the steady state: the same slots refilled each frame).
        // PS2X_HW_LAZY_UPLOADS=0 writes every upload immediately (as before).
        static constexpr uint32_t kBlocks = 16384u; // 4 MiB / 256 B

        struct PendingUpload
        {
            GSTransferCommand cmd;
            std::vector<uint8_t> data;
            std::vector<uint16_t> blocks; // touched
            uint32_t live = 0;            // blocks not yet completely overwritten by a later upload
            bool done = false;            // written or dropped
            uint32_t takeStamp = 0;       // == m_wantGeneration: chosen by the current materializeBlocks
            uint32_t raster = 0;          // [gta-recomp] the game's raster it sends (step 3d), 0 unknown
            GSImageBytes *shared = nullptr; // [gta-recomp] interned bytes (one reference) instead of `data`
            const uint8_t *bytes() const { return shared ? shared->bytes.data() : data.data(); }
            size_t size() const { return shared ? shared->bytes.size() : data.size(); }
        };

        void releaseUploadData(PendingUpload &u) // [gta-recomp] its copy back to the pool, or its interned reference
        {
            if (u.shared)
            {
                u.shared->release();
                u.shared = nullptr;
            }
            else
                recycleUploadData(u.data);
        }
        uint32_t m_uploadRaster = 0; // [gta-recomp] UploadImage -> deferUpload

        static bool flatMapsEnabled() // [gta-recomp][lcs] PS2X_HW_FLAT_MAPS=0: RectMap / UploadAtTable as unordered_maps
        {
            static const bool on = [] {
                const char *v = std::getenv("PS2X_HW_FLAT_MAPS");
                return !(v && v[0] == '0');
            }();
            return on;
        }

        static bool lazyUploadsEnabled()
        {
            static const bool on = [] {
                const char *v = std::getenv("PS2X_HW_LAZY_UPLOADS");
                return !(v && v[0] == '0');
            }();
            return on;
        }

        bool overlapsRenderTarget(uint32_t first, uint32_t last) const
        {
            for (const auto &[fbp, rt] : m_rts)
                if (first < fbp + rt.pageRows * rt.fbw && last > fbp)
                    return true;
            return false;
        }

        // Blocks of a rectangle; formats RectBlocks does not know count as their whole pages.
        void rectBlocks(uint32_t psm, uint32_t bp, uint32_t bw, uint32_t x, uint32_t y, uint32_t w, uint32_t h, std::vector<uint16_t> &touched,
                        std::vector<uint16_t> *full)
        {
            if (GSMem::RectBlocks(psm, bp, bw, x, y, w, h, touched, full))
                return;
            uint32_t first, last;
            pageRange(bp, bw, psm, x, y, w, h, first, last);
            for (uint32_t pg = first; pg < last; ++pg)
                for (uint32_t b = 0; b < 32u; ++b)
                    touched.push_back(static_cast<uint16_t>(((pg * 32u) + b) % kBlocks));
        }

        PendingUpload *pendingById(uint64_t id)
        {
            if (id < m_pendingFrontId || id - m_pendingFrontId >= m_pendingUploads.size())
                return nullptr;
            PendingUpload &u = m_pendingUploads[static_cast<size_t>(id - m_pendingFrontId)];
            return u.done ? nullptr : &u;
        }

        // [gta-recomp] The queued upload that is the latest writer of every one of these blocks, if one is (none: a block
        // was written before the queue, or its latest writers differ)
        const PendingUpload *soleQueuedWriter(const std::vector<uint16_t> &blocks)
        {
            const PendingUpload *source = nullptr;
            for (uint16_t b : blocks)
            {
                // [gta-recomp] the ids are in queue order (pushed as made, pruned in place): the latest pending writer is the
                // first pending one from the back (was a scan of the whole list: LCS keeps ~64 small CLUT uploads per block)
                const PendingUpload *latest = nullptr;
                const std::vector<uint64_t> &ids = m_blockUploads[b];
                for (auto it = ids.rbegin(); it != ids.rend() && !latest; ++it)
                    latest = pendingById(*it);
                if (!latest || (source && latest != source))
                    return nullptr;
                source = latest;
            }
            return source;
        }

        void retire(PendingUpload &u)
        {
            u.done = true;
            for (uint16_t b : u.blocks)
                --m_blockPending[b];
            m_pendingBytes -= u.size();
            releaseUploadData(u);
            recycleBlockList(u.blocks);
            while (!m_pendingUploads.empty() && m_pendingUploads.front().done)
            {
                m_pendingUploads.pop_front();
                ++m_pendingFrontId;
            }
        }

        void deferUpload(const uint8_t *data, uint32_t sizeBytes, GSImageBytes *image = nullptr)
        {
            const GSTransferCommand &t = m_transfer;
            m_scratchTouched.clear();
            m_scratchFull.clear();
            rectBlocks(t.bitbltbuf.dpsm, t.bitbltbuf.dbp, t.bitbltbuf.dbw, t.trxpos.dsax, t.trxpos.dsay, t.trxreg.rrw, t.trxreg.rrh,
                       m_scratchTouched, &m_scratchFull);
            // blocks this upload overwrites completely: earlier queued writers of them lose those blocks
            for (uint16_t b : m_scratchFull)
            {
                for (uint64_t id : m_blockWriters[b])
                    if (PendingUpload *old = pendingById(id))
                        if (old->live && --old->live == 0u)
                        {
                            retire(*old);
                            ++m_lazyDropped;
                        }
                m_blockWriters[b].clear();
            }
            // [gta-recomp][lcs] an earlier queued upload of exactly this rectangle (base, width, format, position, size)
            // has no byte left: dropped now. A part-block upload (LCS's 8x2 CLUTs, one per draw) never overwrites a block
            // completely, so the queue kept thousands of them, each block's writer lists long (soleQueuedWriter, the
            // prune below). With gsHwSetBlockContentKeys.
            uint64_t rectKey = 0;
            if (blockContentKeys())
            {
                rectKey = mix64(mix64(0x5EC7ull, t.bitbltbuf.dbp | (uint64_t(t.bitbltbuf.dbw) << 16) | (uint64_t(t.bitbltbuf.dpsm) << 24) |
                                                     (uint64_t(t.trxpos.dsax) << 32) | (uint64_t(t.trxpos.dsay) << 48)),
                                t.trxreg.rrw | (uint64_t(t.trxreg.rrh) << 16));
                if (const uint64_t *same = m_pendingByRect.find(rectKey))
                    if (PendingUpload *old = pendingById(*same))
                    {
                        retire(*old);
                        ++m_lazyDropped;
                    }
            }
            PendingUpload pu;
            pu.cmd = t;
            pu.raster = m_uploadRaster;
            if (image) // [gta-recomp] interned: a reference, not a copy
            {
                image->retain();
                pu.shared = image;
            }
            else
            {
                if (!m_uploadBufferPool.empty())
                {
                    pu.data = std::move(m_uploadBufferPool.back());
                    m_uploadBufferPool.pop_back();
                }
                pu.data.assign(data, data + sizeBytes);
            }
            if (!m_blockListPool.empty()) // [gta-recomp] block lists kept with their capacity too (an allocation and a free
            {                             // per upload: ~5% of the GS stage with LCS's ~7,000 uploads a frame)
                pu.blocks = std::move(m_blockListPool.back());
                m_blockListPool.pop_back();
            }
            pu.blocks.assign(m_scratchTouched.begin(), m_scratchTouched.end());
            std::sort(pu.blocks.begin(), pu.blocks.end());
            pu.blocks.erase(std::unique(pu.blocks.begin(), pu.blocks.end()), pu.blocks.end());
            if (blockContentKeys()) // [gta-recomp][lcs] touchTransferDest takes these (no second rectBlocks)
            {
                m_lastUploadBlocks = pu.blocks;
                m_lastUploadBlocksReady = true;
            }
            pu.live = static_cast<uint32_t>(pu.blocks.size());
            const uint64_t id = m_pendingFrontId + m_pendingUploads.size();
            for (uint16_t b : pu.blocks)
            {
                ++m_blockPending[b];
                m_blockWriters[b].push_back(id);
                std::vector<uint64_t> &uploads = m_blockUploads[b];
                if (uploads.size() >= 64u) // ids of written / dropped uploads leave when met; blocks nobody reads, here
                    uploads.erase(std::remove_if(uploads.begin(), uploads.end(), [this](uint64_t old) { return !pendingById(old); }),
                                  uploads.end());
                uploads.push_back(id);
            }
            if (rectKey) // [gta-recomp][lcs] (above)
            {
                if (m_pendingByRect.size() > 4096u)
                    m_pendingByRect.clear();
                m_pendingByRect.set(rectKey, id);
            }
            m_pendingBytes += sizeBytes;
            m_pendingUploads.push_back(std::move(pu));
            ++m_lazyDeferred;
            if (m_pendingUploads.size() > 16384u || m_pendingBytes > (64u << 20))
                materializeAll(); // bounded memory; deferring carries on afterwards
            reportLazyStats();
        }

        // Writes the queued uploads touching `blocks` - and, to keep the order, every earlier queued upload overlapping
        // those - into CPU VRAM. True if anything was written.
        bool materializeBlocks(const std::vector<uint16_t> &blocks, bool all = false)
        {
            if (m_pendingBytes == 0u && m_pendingUploads.empty())
                return false;
            bool any = all;
            for (size_t i = 0; i < blocks.size() && !any; ++i)
                any = m_blockPending[blocks[i]] != 0u;
            if (!any)
                return false;
            // wanted blocks: m_wantStamp[b] == stamp (no 16 KB clear per call)
            if (++m_wantGeneration == 0u)
            {
                std::fill(m_wantStamp.begin(), m_wantStamp.end(), 0u);
                for (PendingUpload &u : m_pendingUploads)
                    u.takeStamp = 0u;
                m_wantGeneration = 1u;
            }
            const uint32_t stamp = m_wantGeneration;
            // The queued uploads to write: those touching a wanted block, where the blocks of every upload taken are
            // wanted too (closure), written in queue order. PS2X_HW_LAZY_INDEX=0: found by rescanning the whole queue
            // until nothing changes (the original; quadratic in the queue, 8% of the game thread when driving)
            static const bool indexed = [] {
                const char *v = std::getenv("PS2X_HW_LAZY_INDEX");
                return !(v && *v == '0');
            }();
            std::vector<size_t> &takeList = m_scratchTakeList;
            takeList.clear();
            if (all)
            {
                for (size_t i = 0; i < m_pendingUploads.size(); ++i)
                    if (!m_pendingUploads[i].done)
                        takeList.push_back(i);
            }
            else if (indexed)
            {
                std::vector<uint16_t> &work = m_scratchWork;
                work.clear();
                auto want = [&](uint16_t b) {
                    if (m_wantStamp[b] == stamp)
                        return;
                    m_wantStamp[b] = stamp;
                    if (m_blockPending[b])
                        work.push_back(b);
                };
                for (uint16_t b : blocks)
                    want(b);
                while (!work.empty())
                {
                    const uint16_t b = work.back();
                    work.pop_back();
                    std::vector<uint64_t> &ids = m_blockUploads[b];
                    size_t kept = 0;
                    for (size_t k = 0; k < ids.size(); ++k)
                    {
                        PendingUpload *u = pendingById(ids[k]);
                        if (!u)
                            continue; // written or dropped: pruned
                        ids[kept++] = ids[k];
                        if (u->takeStamp == stamp)
                            continue;
                        u->takeStamp = stamp;
                        takeList.push_back(static_cast<size_t>(ids[k] - m_pendingFrontId));
                        for (uint16_t ub : u->blocks)
                            want(ub);
                    }
                    ids.resize(kept);
                }
                std::sort(takeList.begin(), takeList.end());
            }
            else
            {
                auto wanted = [&](uint16_t b) { return m_wantStamp[b] == stamp; };
                for (uint16_t b : blocks)
                    m_wantStamp[b] = stamp;
                std::vector<uint8_t> &take = m_scratchTake;
                take.assign(m_pendingUploads.size(), 0u);
                for (bool changed = true; changed;)
                {
                    changed = false;
                    for (size_t i = 0; i < m_pendingUploads.size(); ++i)
                    {
                        const PendingUpload &u = m_pendingUploads[i];
                        if (take[i] || u.done)
                            continue;
                        bool hit = false;
                        for (size_t k = 0; k < u.blocks.size() && !hit; ++k)
                            hit = wanted(u.blocks[k]);
                        if (!hit)
                            continue;
                        take[i] = 1u;
                        changed = true;
                        for (uint16_t b : u.blocks)
                            m_wantStamp[b] = stamp;
                    }
                }
                for (size_t i = 0; i < take.size(); ++i)
                    if (take[i])
                        takeList.push_back(i);
            }
            bool wrote = false;
            for (size_t i : takeList)
            {
                PendingUpload &u = m_pendingUploads[i];
                m_cpu.BeginTransfer(u.cmd);
                m_cpu.UploadImage(u.bytes(), static_cast<uint32_t>(u.size()));
                u.done = true;
                for (uint16_t b : u.blocks)
                    --m_blockPending[b];
                m_pendingBytes -= u.size();
                releaseUploadData(u);
                recycleBlockList(u.blocks);
                ++m_lazyWritten;
                wrote = true;
            }
            while (!m_pendingUploads.empty() && m_pendingUploads.front().done)
            {
                m_pendingUploads.pop_front();
                ++m_pendingFrontId;
            }
            return wrote;
        }

        // Before an upload that is written straight away: queued uploads it overwrites completely are dropped; queued
        // uploads it only partly overwrites, or that keep other live blocks, are written first (in order), so a later
        // write of theirs cannot land on top of this one. True if anything was written.
        bool prepareDirectUpload()
        {
            if (m_pendingUploads.empty())
                return false;
            const GSTransferCommand &t = m_transfer;
            m_scratchTouched.clear();
            m_scratchFull.clear();
            rectBlocks(t.bitbltbuf.dpsm, t.bitbltbuf.dbp, t.bitbltbuf.dbw, t.trxpos.dsax, t.trxpos.dsay, t.trxreg.rrw, t.trxreg.rrh,
                       m_scratchTouched, &m_scratchFull);
            for (uint16_t b : m_scratchFull)
            {
                if (!m_blockPending[b])
                    continue;
                for (uint64_t id : m_blockWriters[b])
                    if (PendingUpload *old = pendingById(id))
                        if (old->live && --old->live == 0u)
                        {
                            retire(*old);
                            ++m_lazyDropped;
                        }
                m_blockWriters[b].clear();
            }
            // whatever is still queued on these blocks (partly covered, or alive elsewhere) goes out first
            return materializeBlocks(m_scratchTouched);
        }

        bool materializeRect(uint32_t psm, uint32_t bp, uint32_t bw, uint32_t x, uint32_t y, uint32_t w, uint32_t h)
        {
            if (m_pendingUploads.empty())
                return false;
            m_scratchRead.clear();
            rectBlocks(psm, bp, bw, x, y, w, h, m_scratchRead, nullptr);
            return materializeBlocks(m_scratchRead);
        }

        bool materializeAll()
        {
            if (m_pendingUploads.empty())
                return false;
            static const std::vector<uint16_t> none;
            return materializeBlocks(none, true);
        }

        // Outside an upload: afterwards the CPU backend's transfer state is put back to the current transfer (an
        // upload that has not received its data yet - the usual case between GIF packets).
        bool materializeRectKeepTransfer(uint32_t psm, uint32_t bp, uint32_t bw, uint32_t x, uint32_t y, uint32_t w, uint32_t h)
        {
            if (!materializeRect(psm, bp, bw, x, y, w, h))
                return false;
            if (m_transfer.direction == 0u)
                m_cpu.BeginTransfer(m_transfer);
            return true;
        }
        void materializeAllKeepTransfer()
        {
            if (materializeAll())
            {
                ++m_lazyWhy[3];
                if (m_transfer.direction == 0u)
                    m_cpu.BeginTransfer(m_transfer);
            }
        }

        void reportLazyStats()
        {
            static const bool stats = std::getenv("PS2X_HW_UPSTATS") != nullptr;
            static auto lastReport = ps2x::hostNow();
            if (!stats || ps2x::hostNow() - lastReport < std::chrono::seconds(5))
                return;
            lastReport = ps2x::hostNow();
            std::fprintf(stderr, "[upload] lazy: deferred %llu, written later %llu, made obsolete %llu, queued now %zu (%zu KB); forced by clut %llu, decode %llu, direct upload %llu, other %llu\n",
                         (unsigned long long)m_lazyDeferred, (unsigned long long)m_lazyWritten, (unsigned long long)m_lazyDropped,
                         m_pendingUploads.size(), m_pendingBytes >> 10, (unsigned long long)m_lazyWhy[0], (unsigned long long)m_lazyWhy[1],
                         (unsigned long long)m_lazyWhy[2], (unsigned long long)m_lazyWhy[3]);
            std::fprintf(stderr, "[upload] clut loads from the queued upload: %llu; textures decoded from it: %llu (%llu in another format, %llu straight from its pixels); from VRAM: %llu\n",
                         (unsigned long long)m_clutFromUpload, (unsigned long long)m_decodeFromUpload, (unsigned long long)m_decodeCrossFormat,
                         (unsigned long long)m_decodeFast, (unsigned long long)m_decodeFromVram);
            std::fprintf(stderr, "[upload] textures made: %llu named by their raster, %llu not (%zu rasters known)\n",
                         (unsigned long long)m_texNamed, (unsigned long long)m_texUnnamed, g_rasterTextures.size());
            // [gta-recomp] cache sizes (memory-growth checks, tools/lcs_memsoak.py): textures / meshes are capped by count
            std::fprintf(stderr, "[upload] caches: %zu textures (cap %zu, %llu evictions rounds, %llu textures evicted), %zu meshes (cap %zu), %zu uploads, %zu upload bases, %zu layouts, %zu rect keys\n",
                         m_texLru.size(), texCap(), (unsigned long long)m_texEvictions, (unsigned long long)m_texEvictedTotal, m_meshLru.size(), (size_t)kMaxMeshes, m_uploads.size(),
                         m_uploadAt.size(), m_texBlocksByLayout.size(), m_pendingByRect.size());
            std::fprintf(stderr, "[upload] byte caps (SA_TEX_CAP_MB / SA_MESH_CAP_MB, 0 = off): textures %llu MB of %llu, meshes %llu MB of %llu\n",
                         (unsigned long long)(m_texBytesTotal >> 20), (unsigned long long)(texCapBytes() >> 20),
                         (unsigned long long)(m_meshBytesTotal >> 20), (unsigned long long)(meshCapBytes() >> 20));
            std::fprintf(stderr, "[upload] texture binds: %llu, %llu as the last one, %llu looked up (%llu found cached)\n",
                         (unsigned long long)m_bindCalls, (unsigned long long)m_bindRepeats, (unsigned long long)m_bindLookups,
                         (unsigned long long)m_bindLookupHits);
            std::fprintf(stderr, "[upload] texture binds from the memo: %llu; keyed by their blocks' upload: %llu\n",
                         (unsigned long long)m_bindMemoHits, (unsigned long long)m_blockKeyed); // [gta-recomp][lcs] m_blockKeyed
            m_bindMemoHits = 0;
            m_blockKeyed = 0;
            m_texNamed = m_texUnnamed = 0;
            m_bindCalls = m_bindRepeats = m_bindLookups = m_bindLookupHits = 0;
            m_clutFromUpload = m_decodeFromUpload = m_decodeCrossFormat = m_decodeFromVram = m_decodeFast = 0;
            m_lazyDeferred = m_lazyWritten = m_lazyDropped = 0;
            for (uint64_t &w : m_lazyWhy)
                w = 0;
        }

        // ---- frame hand-over (game thread) -------------------------------------------------------------------
        void setFrameStamp(int64_t stampNs, int64_t startNs) override // [sa] GS stage thread, before endFrame
        {
            m_pendingStampNs = stampNs;
            m_pendingStartNs = startNs;
        }

        void endFrame(const uint64_t (&privRegs)[15]) override
        {
            Frame &f = *m_frame;
            std::memcpy(f.privRegs, privRegs, sizeof(f.privRegs));
            f.stampNs = m_pendingStampNs; // [sa] setFrameStamp
            f.startNs = m_pendingStartNs;
            m_pendingStampNs = m_pendingStartNs = 0;
            if (m_probeBinds[0] | m_probeBinds[1]) // [sa] gsHwTextureProbeTake
            {
                std::lock_guard<std::mutex> lock(g_texReplMutex);
                g_texProbeBinds[0] += m_probeBinds[0];
                g_texProbeBinds[1] += m_probeBinds[1];
                m_probeBinds[0] = m_probeBinds[1] = 0;
            }
            if (!m_replHits.empty()) // [sa] gsHwTextureReplaceHits
            {
                std::lock_guard<std::mutex> lock(g_texReplMutex);
                for (const auto &[id, n] : m_replHits)
                {
                    g_texReplHits[id] += n;
                    g_texReplHitTotal += n;
                }
                m_replHits.clear();
            }
            static const bool debug = std::getenv("PS2X_HW_DEBUG") != nullptr;
            if (debug && m_frameIndex >= 100u && m_frameIndex < 130u)
                std::fprintf(stderr, "[gs-hw] vblank %llu: draws=%zu dispfb1=%llx dispfb2=%llx last draw fbp=%u\n",
                             static_cast<unsigned long long>(m_frameIndex), f.draws.size(), static_cast<unsigned long long>(privRegs[7]),
                             static_cast<unsigned long long>(privRegs[9]), f.draws.empty() ? 9999u : f.draws.back().s.fbp);
            if (debug && m_frameIndex >= 100u && m_frameIndex < 104u)
                for (const DrawCmd &dc : f.draws)
                    std::fprintf(stderr, "[gs-hw]   draw fbp=%u fbw=%u psm=%u zbp=%u zte=%u n=%u mode=%u tme=%u rt=%u(%u @%u,%u) tex=%llx %ux%u tfx=%u abe=%u fbmsk=%x sc=%u,%u-%u,%u\n",
                                 dc.s.fbp, dc.s.fbw, dc.s.fpsm, dc.s.zbp, dc.s.zte, dc.count, dc.s.mode, dc.s.tme, dc.s.texIsRt,
                                 dc.s.rtFbp, dc.s.rtOx, dc.s.rtOy, static_cast<unsigned long long>(dc.s.texKey), dc.s.tw, dc.s.th,
                                 dc.s.tfx, dc.s.abe, dc.s.fbmsk, dc.s.scx0, dc.s.scy0, dc.s.scx1, dc.s.scy1);
            // Which buffer is displayed: circuit 1 if enabled, else 2.
            const uint64_t pmode = privRegs[0];
            const bool use1 = (pmode & 1u) != 0u || (pmode & 2u) == 0u;
            const uint64_t dispfb = use1 ? privRegs[7] : privRegs[9];
            const uint64_t display = use1 ? privRegs[8] : privRegs[10];
            const uint32_t fbp = static_cast<uint32_t>(dispfb & 0x1FFu);
            const uint32_t fbw = static_cast<uint32_t>((dispfb >> 9) & 0x3Fu);
            const uint32_t psm = static_cast<uint32_t>((dispfb >> 15) & 0x1Fu);
            const uint32_t dbx = static_cast<uint32_t>((dispfb >> 32) & 0x7FFu);
            const uint32_t dby = static_cast<uint32_t>((dispfb >> 43) & 0x7FFu);
            const uint32_t magh = static_cast<uint32_t>((display >> 23) & 0xFu) + 1u;
            const uint32_t magv = static_cast<uint32_t>((display >> 27) & 0x3u) + 1u;
            uint32_t w = (static_cast<uint32_t>((display >> 32) & 0xFFFu) + 1u) / magh;
            uint32_t h = (static_cast<uint32_t>((display >> 44) & 0x7FFu) + 1u) / magv;
            w = std::clamp<uint32_t>(w, 1u, 1024u);
            h = std::clamp<uint32_t>(h, 1u, 1024u);
            f.displayFbp = fbp;
            f.displayX = dbx;
            f.displayY = dby;
            f.displayW = w;
            f.displayH = h;
            f.displayFromRt = m_rts.count(fbp) != 0;
            if (!f.displayFromRt && display != 0u && fbw != 0u)
            {
                // Not drawn by the GPU this session: show what CPU VRAM holds (uploaded images).
                f.cpuDisplayW = w;
                f.cpuDisplayH = h;
                f.cpuDisplay.resize(static_cast<size_t>(w) * h);
                for (uint32_t y = 0; y < h; ++y)
                    for (uint32_t x = 0; x < w; ++x)
                    {
                        uint32_t v = m_cpu.ReadVram(psm, fbp * 32u, fbw, dbx + x, dby + y);
                        if (psm == GS_PSM_CT16 || psm == GS_PSM_CT16S)
                            v = ((v & 0x1Fu) << 3) | (((v >> 5) & 0x1Fu) << 11) | (((v >> 10) & 0x1Fu) << 19);
                        f.cpuDisplay[static_cast<size_t>(y) * w + x] = v | 0xFF000000u;
                    }
            }
            ps2perf::add(ps2perf::Counter::Draws, f.draws.size() + f.nativeDraws.size()); // [gta-recomp] once per frame
            ps2perf::add(ps2perf::Counter::Vertices, f.vertices.size() + f.nativeVertices);
            ps2perf::add(ps2perf::Counter::TexUploads, f.textures.size());
            ++m_frameIndex;
            shrinkTargets(); // [gta-recomp]
            if (((g_interp.load(std::memory_order_relaxed) && g_showEveryFrame.load(std::memory_order_relaxed)) ||
                 (g_motionFlags.load(std::memory_order_relaxed) & GsHwMotionVectors)) && // [sa] motion vectors pair the same way
                interpProduceOn())
            { // [sa] frame interpolation: the draw descriptions and their sorted keys here, off the main thread (SA_INTERP_FAST=0: there)
                const int64_t t0 = steadyNs();
                describeNative(*m_frame, m_frame->interpEntries);
                interppair::sortedStrictKeys(m_frame->interpEntries, m_frame->interpKeys);
                m_frame->interpDescribed = true;
                const double us = double(steadyNs() - t0) / 1000.0;
                std::lock_guard<std::mutex> lock(g_interpStatsMutex);
                g_interpStats.produceUs += us;
                ++g_interpStats.produced;
            }
            {
                m_frame->builtNs = steadyNs(); // [gta-recomp] the motion blur's frame history (blurHistoryPick)
                m_frame->dwTag = g_dwFrameTag.load(std::memory_order_relaxed); // [farsea]
                // [sa] the frame's own input snapshot before the estimate: noteFrameBuild read the inputNs a recycled Frame
                // still carried from several frames back (SA at 60 fps: 70-80 ms instead of ~15), so the estimate was above
                // the host period and the frame lead never ran (one host frame of extra input delay at every host-paced
                // cap). PS2X_LEAD_ESTIMATE=old: as before.
                static const bool oldEstimate = [] {
                    const char *e = std::getenv("PS2X_LEAD_ESTIMATE");
                    return e && std::strcmp(e, "old") == 0;
                }();
                if (!oldEstimate)
                    m_frame->inputNs = PSPadBackend::lastInputNs();
                noteFrameBuild(m_frame->inputNs, m_frame->builtNs); // [gta-recomp] input -> ready (gsHwFrameBuildNs), before any queue wait
                std::unique_lock<std::mutex> lock(m_queueMutex);
                // Don't let the game run more than a few frames ahead of the main thread.
                const size_t depth = frameQueueDepth(); // [gta-recomp] gsHwSetShowEveryFrame
                ps2x::waitFor(m_queueCv, lock, std::chrono::milliseconds(100), [&] { return m_queue.size() < depth; });
                if (oldEstimate)
                    m_frame->inputNs = PSPadBackend::lastInputNs();
                m_frame->queuedNs = steadyNs();
                m_queue.push_back(std::move(m_frame));
            }
            m_frame = takeFreeFrame();
            releaseHost(); // [sa] gsHwReleaseHost: before any draw of the new frame
            // [gta-recomp] anisotropic filtering changed while playing (gsHwSetAnisotropy): every cached texture deleted at the
            // start of the next frame, so each is decoded again with its mip chain (or without one) on its next use
            if (const uint32_t gen = g_liveGen.load(std::memory_order_acquire); gen != m_liveGenGs)
            {
                m_liveGenGs = gen;
                const int aniso = g_liveAniso.load(std::memory_order_relaxed);
                if (aniso >= 0 && static_cast<uint32_t>(aniso) != m_anisotropy)
                {
                    const bool chainBefore = m_anisotropy > 1u;
                    m_anisotropy = static_cast<uint32_t>(aniso);
                    if (chainBefore != (m_anisotropy > 1u))
                        dropAllTextures();
                }
            }
        }

        // [gta-recomp] every cached texture deleted (anisotropic filtering switched on / off while playing): TexDeletes at
        // the start of the frame being recorded, before any draw of it; the glyph atlas is handed over again too
        void dropAllTextures()
        {
            Frame &f = *m_frame;
            for (const auto &[key, frame] : m_texLru)
            {
                f.cmds.push_back({CmdType::TexDelete, static_cast<uint32_t>(f.texDeletes.size())});
                f.texDeletes.push_back(key);
            }
            std::fprintf(stderr, "[gs-hw] anisotropic filtering %s: %zu cached textures made again on their next use\n",
                         m_anisotropy > 1u ? "on" : "off", m_texLru.size());
            m_texLru.clear();
            m_texBytesOf.clear();
            m_texBytesTotal = 0;
            ++m_texStateVersion;
            m_bindCacheValid = false;
            m_glyphGeneration = 0;
            m_hostTexHave.clear(); // [sa] host textures are handed over again too
            m_replReady.clear();   // [sa] replacements too
        }

        // [gta-recomp] Frames are recycled with their vectors' capacity: building each from empty vectors cost
        // reallocation copies on the game thread and page frees on the main thread (~10% of a busy frame).
        std::unique_ptr<Frame> takeFreeFrame()
        {
            std::unique_ptr<Frame> frame;
            {
                std::lock_guard<std::mutex> lock(m_queueMutex);
                if (!m_freeFrames.empty())
                {
                    frame = std::move(m_freeFrames.back());
                    m_freeFrames.pop_back();
                }
            }
            if (!frame)
                return std::make_unique<Frame>();
            Frame &f = *frame;
            f.cmds.clear();
            f.vertices.clear();
            f.draws.clear();
            f.textures.clear(); // owns pixel vectors; their memory goes with them
            f.texDeletes.clear();
            f.rtUploads.clear();
            f.rtDrops.clear();
            f.clears.clear();
            f.depthFills.clear();
            f.meshes.clear();
            f.meshDeletes.clear();
            f.nativeDraws.clear();
            f.nativeBytes.clear();
            f.nativeVertices = 0;
            f.interpDescribed = false; // [sa]
            f.had3d = false;
            f.wide3d = -1;
            f.shown = -1;
            f.menu = false;
            std::memset(f.privRegs, 0, sizeof(f.privRegs));
            f.cpuDisplay.clear();
            f.cpuDisplayW = f.cpuDisplayH = 0;
            f.displayFromRt = false;
            f.displayFbp = f.displayX = f.displayY = f.displayW = f.displayH = 0;
            return frame;
        }

        // [gta-recomp] packet-level HLE: a draw the GPU transforms (see GSNativeDraw)
        bool AcceptsNative(const GSNativeDraw &draw) const override
        {
            return (draw.kind == GSNativeDraw::VcsWorld || draw.kind == GSNativeDraw::VcsLit) && draw.drawCount && draw.vertexCount &&
                   draw.constantCount <= 124u;
        }

        bool SubmitNative(const GSDrawState &state, const GSNativeDraw &draw) override
        {
            if (!AcceptsNative(draw)) // (the only refusal: the GS stage relies on it)
                return false;
            if (draw.rawWorld && draw.worldResidency)
            {
                // [sa] SA_WORLD_MESH_HINT: the submitter owns the mesh. It is made (residency 1) or found (2) BEFORE anything that can
                // end the draw early (ZTST NEVER below), so "sent once" always means "resident" for the submitter's later hints.
                Frame &wf = *m_frame;
                uint64_t *wl = m_meshLru.find(draw.meshKey);
                if (!wl)
                {
                    if (!draw.vertices) // cannot happen while the submitter's bookkeeping holds; the draw is lost, counted, and the
                    {                   // submitter is told to forget what it thinks resident (gsHwWorldHintMisses)
                        g_worldHintMisses.fetch_add(1, std::memory_order_relaxed);
                        return true;
                    }
                    MeshCreate mc;
                    mc.key = draw.meshKey;
                    mc.stride = sizeof(WorldMeshVertex);
                    mc.count = buildWorldMesh(static_cast<const int32_t *>(draw.vertices), draw.vertexCount, &mc.bytes) * 3u;
                    wf.cmds.push_back({CmdType::MeshCreate, static_cast<uint32_t>(wf.meshes.size())});
                    wf.meshes.push_back(std::move(mc));
                    m_meshLru[draw.meshKey] = m_frameIndex | kWorldMeshFlag;
                    ++m_worldMeshCount;
                    if (m_meshLru.size() - m_worldMeshCount > kMaxMeshes)
                        evictMeshes();
                }
                else if (!(*wl & kWorldMeshFlag))
                {
                    *wl |= kWorldMeshFlag;
                    ++m_worldMeshCount;
                }
            }
            GSPrimitiveBatch batch{};
            batch.state = state;
            HwState s{};
            if (!buildState(batch, s))
                return true; // ZTST NEVER: nothing drawn
            s.mode = draw.kind == GSNativeDraw::VcsLit ? 4 : draw.rawWorld ? 5 : 3; // native strip kinds (pipeline / merge key only); 5 = [sa] world mesh (triangle list)
            if (s.zte && s.ztst != 1u && s.zbp != s.fbp)
            {
                DepthInfo &di = m_depthBufs[s.zbp];
                di.zpsm = s.zpsm;
                di.fbw = s.fbw;
                di.height = std::max<uint32_t>(di.height, std::min<uint32_t>(s.scy1 + 1u, 1024u));
            }
            HwVertex extent{};
            extent.y = static_cast<float>(s.scy1); // the scissor bounds what the draw can touch
            noteTarget(s.fbp, s.fbw, s.fpsm, &extent, 1, s.scy1);
            Frame &f = *m_frame;
            uint32_t transientOffset = 0;
            if (draw.transient)
            {
                transientOffset = static_cast<uint32_t>(f.nativeBytes.size());
                const auto *bytes = static_cast<const uint8_t *>(draw.vertices);
                f.nativeBytes.insert(f.nativeBytes.end(), bytes, bytes + size_t(draw.vertexStride) * draw.vertexCount);
            }
            uint64_t *lru = draw.transient ? nullptr : m_meshLru.find(draw.meshKey);
            if (!draw.transient && !lru && !draw.vertices) // [sa] a host model mesh the renderer no longer has: sent again next time
            {
                g_hostMeshResets.fetch_add(1, std::memory_order_relaxed);
                return true;
            }
            if (draw.hostTexture && !hostTextureState(draw.hostTexture, s)) // [sa] its texture is not registered: not drawn
            {
                g_nativeSkippedTex.fetch_add(1, std::memory_order_relaxed);
                return true;
            }
            if (draw.transient)
            {
            }
            else if (!lru)
            {
                MeshCreate mc;
                mc.key = draw.meshKey;
                if (draw.rawWorld)
                {
                    mc.stride = sizeof(WorldMeshVertex);
                    mc.count = buildWorldMesh(static_cast<const int32_t *>(draw.vertices), draw.vertexCount, &mc.bytes) * 3u;
                }
                else
                {
                    mc.stride = draw.vertexStride;
                    mc.count = draw.vertexCount;
                    const auto *bytes = static_cast<const uint8_t *>(draw.vertices);
                    mc.bytes.assign(bytes, bytes + size_t(draw.vertexStride) * draw.vertexCount);
                }
                f.cmds.push_back({CmdType::MeshCreate, static_cast<uint32_t>(f.meshes.size())});
                f.meshes.push_back(std::move(mc));
                m_meshLru[draw.meshKey] = m_frameIndex;
                if (meshCapBytes())
                {
                    const uint32_t cost = meshCost(f.meshes.back().bytes.size());
                    uint32_t &have = m_meshBytesOf[draw.meshKey];
                    m_meshBytesTotal += cost - have;
                    have = cost;
                }
                if (m_meshLru.size() - m_worldMeshCount > kMaxMeshes || (meshCapBytes() && m_meshBytesTotal > meshCapBytes()))
                    evictMeshes();
            }
            else
            {
                *lru = m_frameIndex | (*lru & kWorldMeshFlag); // [sa] the submitter-owned flag stays
            }
            NativeDrawCmd nd;
            nd.s = s;
            nd.meshKey = draw.meshKey;
            nd.kind = draw.kind;
            nd.drawCount = draw.drawCount;
            nd.transient = draw.transient;
            nd.worldMesh = draw.rawWorld;
            nd.transientOffset = transientOffset;
            std::memcpy(nd.constants, draw.constants, sizeof(float) * draw.constantCount);
            const float zs = (s.zpsm == GS_PSM_Z32) ? (1.0f / 4294967296.0f)
                           : (s.zpsm == GS_PSM_Z16 || s.zpsm == GS_PSM_Z16S) ? (1.0f / 65536.0f)
                                                                             : (1.0f / 16777216.0f);
            nd.constants[124] = state.context.xyoffset.ofx / 16.0f;
            nd.constants[125] = state.context.xyoffset.ofy / 16.0f;
            nd.constants[126] = zs;
            {
                // [sa] SA_NATIVE_WORLD_CLIPFIX (default on, 0 = the old per-vertex clamped depth): gs_draw.hlsl nativePosition
                static const float clipFix = [] { const char *e = std::getenv("SA_NATIVE_WORLD_CLIPFIX"); return (e && e[0] == '0') ? 0.0f : 1.0f; }();
                // [sa] DEPTHPOP: SA_NATIVE_WORLD_ZOVER (default on, 0 = only S.w < 0.1 as before): a vertex whose depth is past
                // the Z format's maximum (the clip loops' near plane is w = 0.3, where Z = Zmax; vertices at 0.1 <= w < 0.3 had
                // their depth clamped per vertex) keeps its exact clip-space z too
                static const float zOver = sa_env::defaultOn("SA_NATIVE_WORLD_ZOVER") ? 1.0f : 0.0f;
                nd.constants[127] = clipFix + clipFix * zOver;
            }
            nd.dwTag = g_dwFrameTag.load(std::memory_order_relaxed); // [gta-recomp][dwlag]
            {
                // PS2X_DW_TAGLOG=1 (tests): the native draws recorded under each frame tag - one run per tag (not split
                // over two) shows that a frame's world is recorded before the next frame's tag is set
                static const bool tagLog = std::getenv("PS2X_DW_TAGLOG") != nullptr;
                static uint64_t lastTag = 0, run = 0, logged = 0;
                if (tagLog && nd.dwTag != lastTag)
                {
                    if (logged++ < 400)
                        std::fprintf(stderr, "[dualworld] tag %llu: %llu native draws, then tag %llu\n", (unsigned long long)lastTag,
                                     (unsigned long long)run, (unsigned long long)nd.dwTag);
                    lastTag = nd.dwTag, run = 0;
                }
                ++run;
            }
            f.cmds.push_back({CmdType::NativeDraw, static_cast<uint32_t>(f.nativeDraws.size())});
            f.nativeDraws.push_back(nd);
            f.nativeVertices += draw.drawCount;
            f.had3d = true;
            ps2hle::g_gsVerticesRecorded += draw.drawCount;
            return true;
        }

        // [sa] GSNativeDraw::hostTexture: the texture handed to the executor when it is new or was registered again (a TexCreate
        // under its own key, outside the texture LRU, like the glyph atlas), and the draw's texture state set to it
        bool hostTextureState(uint64_t key, HwState &s)
        {
            HostTexture t;
            bool askReload = false;
            {
                std::lock_guard<std::mutex> lock(g_hostTexMutex);
                auto it = g_hostTextures.find(key);
                if (it == g_hostTextures.end())
                    return false;
                const auto h = m_hostTexHave.find(key);
                const bool onGpu = h != m_hostTexHave.end() && h->second == it->second.generation;
                if (!it->second.pixels && !onGpu) // [sa] pixels dropped after upload and the GPU copy gone: ask the owner, skip the draw
                {
                    if (!it->second.reloadable || it->second.reloadAsked)
                        return false;
                    it->second.reloadAsked = askReload = true;
                }
                t = it->second;
            }
            if (askReload)
            {
                g_hostReloadsAsked.fetch_add(1, std::memory_order_relaxed);
                if (GSHwHostReloadFn fn = g_hostReload.load())
                    fn(key);
                return false;
            }
            uint64_t &have = m_hostTexHave[key];
            if (have != t.generation)
            {
                have = t.generation;
                TexCreate tc;
                tc.key = key;
                tc.w = t.w;
                tc.h = t.h;
                if (!makeHostTextureEarly(tc, t.pixels)) // [sa] on the texture helpers (SA_HOST_TEX_EARLY=0: here and on the main thread)
                {
                    tc.pixels = *t.pixels;
                    if (m_anisotropy > 1u)
                        buildMipChain(tc.pixels, tc.w, tc.h, tc.mips);
                }
                Frame &f = *m_frame;
                f.cmds.push_back({CmdType::TexCreate, static_cast<uint32_t>(f.textures.size())});
                f.textures.push_back(std::move(tc));
                if (t.reloadable) // [sa] the pixels now live in the frame's copy, then on the GPU: the CPU copy is dropped (SA_HOST_TEX_DROP=0 keeps it)
                {
                    std::lock_guard<std::mutex> lock(g_hostTexMutex);
                    auto it = g_hostTextures.find(key);
                    if (it != g_hostTextures.end() && it->second.generation == t.generation && it->second.pixels)
                    {
                        g_hostDropped.fetch_add(1, std::memory_order_relaxed);
                        g_hostDroppedBytes.fetch_add(it->second.pixels->size() * 4u, std::memory_order_relaxed);
                        it->second.pixels.reset();
                        it->second.mips.reset();
                    }
                }
            }
            s.tme = 1;
            s.texKey = key;
            s.tw = static_cast<uint16_t>(t.w);
            s.th = static_cast<uint16_t>(t.h);
            s.fst = 0;
            s.tfx = 0; // modulate
            s.tcc = 1;
            s.linear = 1;
            s.wms = s.wmt = 0; // repeat
            s.minu = s.minv = 0;
            s.maxu = static_cast<uint16_t>(t.w - 1u);
            s.maxv = static_cast<uint16_t>(t.h - 1u);
            return true;
        }

        // [sa] gsHwReleaseHost: the renderer's copies of released host textures / meshes deleted at the start of this frame
        void releaseHost()
        {
            std::vector<uint64_t> tex, meshes;
            {
                std::lock_guard<std::mutex> lock(g_hostTexMutex);
                if (g_hostTexRelease.empty() && g_hostMeshRelease.empty())
                    return;
                tex.swap(g_hostTexRelease);
                meshes.swap(g_hostMeshRelease);
            }
            Frame &f = *m_frame;
            for (uint64_t k : tex)
                if (m_hostTexHave.erase(k))
                {
                    f.cmds.push_back({CmdType::TexDelete, static_cast<uint32_t>(f.texDeletes.size())});
                    f.texDeletes.push_back(k);
                }
            for (uint64_t k : meshes)
                if (m_meshLru.find(k))
                {
                    f.cmds.push_back({CmdType::MeshDelete, static_cast<uint32_t>(f.meshDeletes.size())});
                    f.meshDeletes.push_back(k);
                    m_meshLru.erase(k);
                    if (const auto bo = m_meshBytesOf.find(k); bo != m_meshBytesOf.end())
                    {
                        m_meshBytesTotal -= bo->second;
                        m_meshBytesOf.erase(bo);
                    }
                }
        }

        // [sa] SA_WORLD_MESH_HINT: the submitter lets go of world meshes (GS stage thread, in order with the draws). Deleted unless the frame
        // being recorded draws them (as the LRU eviction); those stay, the renderer's own LRU manages them from now on.
        void ReleaseWorldMeshes(const uint64_t *keys, size_t count) override
        {
            Frame &f = *m_frame;
            for (size_t i = 0; i < count; ++i)
            {
                uint64_t *l = m_meshLru.find(keys[i]);
                if (!l || !(*l & kWorldMeshFlag))
                    continue;
                *l &= ~kWorldMeshFlag;
                --m_worldMeshCount;
                if (*l == m_frameIndex)
                    continue;
                f.cmds.push_back({CmdType::MeshDelete, static_cast<uint32_t>(f.meshDeletes.size())});
                f.meshDeletes.push_back(keys[i]);
                m_meshLru.erase(keys[i]);
                if (const auto bo = m_meshBytesOf.find(keys[i]); bo != m_meshBytesOf.end()) // [sa] SA_MESH_CAP_MB bookkeeping
                {
                    m_meshBytesTotal -= bo->second;
                    m_meshBytesOf.erase(bo);
                }
            }
        }

        void evictMeshes()
        {
            std::vector<std::pair<uint64_t, uint64_t>> byAge = m_meshLru.entries();
            std::sort(byAge.begin(), byAge.end(), [](auto &a, auto &b) { return a.second < b.second; });
            Frame &f = *m_frame;
            const uint64_t byteGoal = meshCapBytes() / 4u * 3u; // [sa] SA_MESH_CAP_MB: until the total is under 3/4 of it
            for (size_t i = 0; i < byAge.size(); ++i)
            {
                if (byAge[i].second & kWorldMeshFlag) // [sa] owned by the submitter (sorted last)
                    break;
                if (i >= byAge.size() / 4 && !(meshCapBytes() && m_meshBytesTotal > byteGoal))
                    break;
                if (byAge[i].second == m_frameIndex)
                    break;
                if ((byAge[i].first & (0xFFull << 56)) == kHostMeshTag) // [sa] host model meshes stay (their vertices are sent once)
                    continue;
                f.cmds.push_back({CmdType::MeshDelete, static_cast<uint32_t>(f.meshDeletes.size())});
                f.meshDeletes.push_back(byAge[i].first);
                m_meshLru.erase(byAge[i].first);
                if (const auto bo = m_meshBytesOf.find(byAge[i].first); bo != m_meshBytesOf.end())
                {
                    m_meshBytesTotal -= bo->second;
                    m_meshBytesOf.erase(bo);
                }
            }
        }

        GSHwPresenter &presenter() override { return *this; }

        // ---- GSHwPresenter (main thread) ---------------------------------------------------------------------
        bool executeAndGetDisplay(rhi::Device &device, rhi::Texture *&texture, uint32_t &width, uint32_t &height) override
        {
            // [gta-recomp] the options changed while playing (gsHwSetInternalScale / Msaa / Anisotropy): here, between
            // frames, before the next ones execute
            if (const uint32_t gen = g_liveGen.load(std::memory_order_acquire); gen != m_liveGenMain)
            {
                m_liveGenMain = gen;
                const int scale = g_liveScale.load(std::memory_order_relaxed), msaa = g_liveMsaa.load(std::memory_order_relaxed),
                          aniso = g_liveAniso.load(std::memory_order_relaxed);
                const uint32_t oldScale = m_scale, oldMsaa = m_msaa, oldAniso = m_anisoMain;
                const bool oldNative = m_nativeFrame;
                if (scale >= 0)
                {
                    m_nativeFrame = scale == 0;
                    m_scale = m_nativeFrame ? 1u : static_cast<uint32_t>(scale);
                }
                if (msaa >= 1)
                    m_msaa = static_cast<uint32_t>(msaa);
                if (aniso >= 0)
                    m_anisoMain = static_cast<uint32_t>(aniso);
                if (m_scale != oldScale || m_nativeFrame != oldNative || m_msaa != oldMsaa || m_anisoMain != oldAniso)
                {
                    if (m_rhi)
                        m_rhi->setOptions(m_scale, m_msaa, m_anisoMain);
                    std::fprintf(stderr, "[gs-hw] options now: scale %s, MSAA %ux, anisotropic %ux%s\n",
                                 m_nativeFrame ? "native frame" : (std::to_string(m_scale) + "x").c_str(), m_msaa, m_anisoMain,
                                 m_rhi ? "" : " (before the renderer starts)");
                }
            }
            if (!m_rhi)
            {
                m_rhi = std::make_unique<RhiExecutor>(device, m_scale, m_msaa, m_anisoMain);
                std::fprintf(stderr, m_rhi->ready() ? "[gs-hw] renderer ready (%s), scale %ux\n" : "[gs-hw] renderer failed (%s)\n",
                             device.adapterName().c_str(), m_scale);
            }
            if (!m_rhi->ready())
                return false;
            // [gta-recomp] PS2X_HW_EARLY_TEXTURES: 0 off, 1 on; unset: on with D3D11, off with Vulkan - its main thread
            // only records a copy per new texture (~8 ms a 350-texture burst, D3D11's creation was 52), and on a
            // 2-core CPU the helpers slowed the GS stage's decode more than they saved there (PERFORMANCE.md 25). Metal
            // (macOS): on, as D3D11 - a new texture's contents are written in place on the helper thread
            static const int early = [] {
                const char *e = std::getenv("PS2X_HW_EARLY_TEXTURES");
                return e && *e ? (*e == '0' ? 0 : 1) : -1;
            }();
            const bool earlyOn = early == 1 || (early < 0 && (device.backend() == rhi::Backend::D3D11 ||
                                                              device.backend() == rhi::Backend::Metal));
            if (earlyOn && !m_earlyDevice.load(std::memory_order_relaxed) && device.freeThreadedCreation())
                m_earlyDevice.store(&device, std::memory_order_release);
            // [sa] host textures (makeHostTextureEarly): on the helpers with any free-threaded device. SA_HOST_TEX_EARLY=0: off
            static const bool hostEarly = [] {
                const char *e = std::getenv("SA_HOST_TEX_EARLY");
                return !(e && *e == '0');
            }();
            if (hostEarly && !m_hostEarlyDevice.load(std::memory_order_relaxed) && device.freeThreadedCreation())
                m_hostEarlyDevice.store(&device, std::memory_order_release);
            if (m_nativeFrame) // [gta-recomp] the picture's targets follow the window (gsHwSetFrameSize)
            {
                // PS2X_HW_FRAME=WxH (testing): a full-screen window's frame size whatever the window
                static const std::pair<uint32_t, uint32_t> forced = [] {
                    unsigned fw = 0, fh = 0;
                    if (const char *e = std::getenv("PS2X_HW_FRAME"))
                        if (std::sscanf(e, "%ux%u", &fw, &fh) != 2)
                            fw = fh = 0;
                    return std::pair<uint32_t, uint32_t>(fw, fh);
                }();
                if (forced.first)
                    m_rhi->setFrameSize(forced.first, forced.second);
                else
                    m_rhi->setFrameSize(g_frameW.load(std::memory_order_relaxed), g_frameH.load(std::memory_order_relaxed));
            }
            else
            {
                // [gta-recomp] an integer scale in widescreen: the picture's targets as many times wider as the view is
                // (gsHwSetAspectWidening), so the wider picture has the 4:3 picture's pixels per degree across instead
                // of 640 x scale stretched (2.67 times softer across than down at 32:9); at most 8192 wide.
                // PS2X_HW_WIDE_SCALE=0: every target at the plain integer scale (before 2026-10-27)
                static const bool wide = [] {
                    const char *e = std::getenv("PS2X_HW_WIDE_SCALE");
                    return !(e && e[0] == '0');
                }();
                const float r = g_aspectWidening.load(std::memory_order_relaxed);
                if (wide && r > 1.0001f)
                    m_rhi->setFrameSize(std::min<uint32_t>(8192u, static_cast<uint32_t>(std::lround(640.0 * m_scale * r))), 448u * m_scale);
                else if (wide && r < 0.9999f && r > 0.0f) // [gta-recomp] Vert+: as many times taller as the view is
                    m_rhi->setFrameSize(640u * m_scale, std::min<uint32_t>(8192u, static_cast<uint32_t>(std::lround(448.0 * m_scale / r))));
                else
                    m_rhi->setFrameSize(0u, 0u);
            }
            // [sa] frame interpolation: only where every frame is shown on its own (host pacing)
            const bool interpOn = g_interp.load(std::memory_order_relaxed) && g_showEveryFrame.load(std::memory_order_relaxed);
            const int64_t callNs = steadyNs();
            if (m_lastCallNs && callNs - m_lastCallNs < 100000000ll)
                m_hostPeriodNs = m_hostPeriodNs ? m_hostPeriodNs + (callNs - m_lastCallNs - m_hostPeriodNs) / 8 : callNs - m_lastCallNs;
            m_lastCallNs = callNs;
            if (!interpOn && m_interpWasOn)
                releaseHeld();
            m_interpWasOn = interpOn;
            m_rhi->setDeferDeletes(interpOn);
            std::deque<std::unique_ptr<Frame>> frames;
            {
                // [gta-recomp] frames per host frame (gsHwSetShowEveryFrame): all queued ones (the last shown), or one
                const size_t batchMax = frameBatchMax();
                std::lock_guard<std::mutex> lock(m_queueMutex);
                if (batchMax && m_queue.size() > batchMax)
                    for (size_t i = 0; i < batchMax; ++i)
                    {
                        frames.push_back(std::move(m_queue.front()));
                        m_queue.pop_front();
                    }
                else
                    frames.swap(m_queue);
            }
            m_queueCv.notify_all();
            ps2NoteFramesTaken(static_cast<uint32_t>(frames.size())); // [gta-recomp] frames on their way (ps2_present.h)
            const int64_t takenNs = steadyNs();
            const size_t nTaken = frames.size();
            { // [sa] burst.txt: fresh / replay / same picture, with the interpolation alpha
                std::lock_guard<std::mutex> lock(m_infoMutex);
                m_kindInfo = frames.empty() ? " kind=same" : " kind=fresh";
            }
            if (!frames.empty())
            {
                // [gta-recomp] F12 (or PS2X_HW_DUMP=<frame>): list the next frame's draws and dump its targets. The key
                // only with PS2X_HW_DUMP_KEY=1: F12 is the screenshot / record key of Steam, Bandicam and others, and
                // a player pressing it got hundreds of [draw] lines and the targets as files (GitHub issue 89)
                static const long dumpAt = std::getenv("PS2X_HW_DUMP") ? std::atol(std::getenv("PS2X_HW_DUMP")) : -1;
                static const bool dumpKey = [] {
                    const char *e = std::getenv("PS2X_HW_DUMP_KEY");
                    return e && *e && *e != '0';
                }();
                const bool f12 = dumpKey && ps2control::keyDown(301 /* KEY_F12 */);
                if (f12 && !m_f12Down)
                    m_dumpPending = true;
                m_f12Down = f12;
                if (dumpAt >= 0 && !m_dumped && m_executedFrames + frames.size() >= static_cast<uint64_t>(dumpAt))
                    m_dumpPending = true;
                // the next batch that draws anything (the game draws in every other VBlank at 30 fps)
                const bool dumpNow = m_dumpPending &&
                                     std::any_of(frames.begin(), frames.end(), [](const auto &fr) { return !fr->cmds.empty(); });
                // PS2X_HW_DUMP_BATCHES=<n>: list the draws of n consecutive batches (a game frame's 3D and its
                // post-effect / HUD frame can arrive in different batches); the targets are written after the last
                static const int dumpBatches = std::max(1, std::getenv("PS2X_HW_DUMP_BATCHES") ? std::atoi(std::getenv("PS2X_HW_DUMP_BATCHES")) : 1);
                if (dumpNow)
                {
                    m_dumpPending = false;
                    m_dumpBatchesLeft = dumpBatches;
                }
                const bool logThis = m_dumpBatchesLeft > 0;
                const bool dumpTargets = logThis && m_dumpBatchesLeft == 1;
                if (interpOn)
                    m_rhi->flushDeferred(); // [sa] the held frame is not drawn again
                for (auto &frame : frames)
                {
                    if (logThis)
                        std::fprintf(stderr, "[draw] --- frame (%zu draws, %zu native, 3d %d) ---\n", frame->draws.size(),
                                     frame->nativeDraws.size(), frame->had3d ? 1 : 0);
                    decideShape(*frame);
                    { // [sa] SA_NATIVE_SIG=<file> (diagnostics): one line per native draw of each executed frame, to diff what a frame lacks
                        static FILE *sig = [] {
                            const char *e = std::getenv("SA_NATIVE_SIG");
                            return e && *e ? std::fopen(e, "w") : nullptr;
                        }();
                        static const uint64_t sigMax = std::getenv("SA_NATIVE_SIG_MAX") ? std::strtoull(std::getenv("SA_NATIVE_SIG_MAX"), nullptr, 0) : 600ull; // frames logged (a file grows ~1 MB a frame)
                        static uint64_t sigFrame = 0;
                        // logging runs only while the file <SA_NATIVE_SIG>.go exists (looked at every 8th frame), up to sigMax frames
                        static bool sigOn = false;
                        static uint32_t sigPoll = 0;
                        if (sig && (++sigPoll & 7u) == 0u)
                        {
                            const std::string go = std::string(std::getenv("SA_NATIVE_SIG")) + ".go";
                            if (FILE *g = std::fopen(go.c_str(), "rb"))
                                std::fclose(g), sigOn = true;
                            else
                                sigOn = false;
                        }
                        if (sig && sigOn && sigFrame < sigMax)
                        {
                            std::fprintf(sig, "F %llu stamp %lld natives %zu draws %zu\n", (unsigned long long)sigFrame++,
                                         (long long)frame->stampNs, frame->nativeDraws.size(), frame->draws.size());
                            for (const NativeDrawCmd &n : frame->nativeDraws)
                            {
                                float v0[3] = {0, 0, 0}; // first vertex (transient draws) and the matrix's translation row
                                if (n.transient && size_t(n.transientOffset) + 12u <= frame->nativeBytes.size())
                                    std::memcpy(v0, frame->nativeBytes.data() + n.transientOffset, 12);
                                std::fprintf(sig, "N k%u t%016llx m%016llx n%u tr%d tme%u abe%u ate%u zte%u zm%u v %.3f %.3f %.3f c %.4f %.4f %.4f %.4f\n",
                                             n.kind, (unsigned long long)n.s.texKey, (unsigned long long)n.meshKey, n.drawCount,
                                             n.transient ? 1 : 0, n.s.tme, n.s.abe, n.s.ate, n.s.zte, n.s.zmsk, v0[0], v0[1], v0[2],
                                             n.constants[12], n.constants[13], n.constants[14], n.constants[15]);
                            }
                            std::fflush(sig);
                        }
                    }
                    if (interpOn)
                    {
                        // [sa] frame interpolation: matched against the frame before, drawn at the first alpha
                        prepareInterp(*frame, callNs);
                        const bool last = frame == frames.back();
                        ExecInterp ip;
                        ip.alpha = last ? interpAlpha(callNs) : 1.0f;
                        ip.prev = &m_heldPrev;
                        motionInterp(ip, 1.0f);
                        m_rhi->execute(*frame, logThis, &ip);
                        if (last)
                        {
                            m_lastAlpha = ip.alpha;
                            noteShown(ip.alpha);
                            if (frame->startNs > 0)
                                g_startToShowNs.store(callNs - frame->startNs, std::memory_order_relaxed);
                            if (m_interpActive)
                            {
                                std::lock_guard<std::mutex> lock(g_interpStatsMutex);
                                ++g_interpStats.interpFrames;
                                g_interpStats.alphaSum += ip.alpha;
                            }
                        }
                    }
                    else
                    {
                        // [sa] motion vectors (gsHwSetMotion) without the frame interpolation: the same pairing, every draw at its own matrix
                        ExecInterp mip;
                        const bool mv = (g_motionFlags.load(std::memory_order_relaxed) & GsHwMotionVectors) != 0;
                        if (mv && frameDrewNothing(*frame))
                        {   // [sa] a frame that drew nothing (VBlank pacing at cap 30: every other VBlank) is no new picture: the pairing's
                            // state (held draws, cut, game time) stays the last drawn frame's. Pairing it made every real frame a camera cut:
                            // no frame generation, a temporal upscaler reset every frame. SA_MOTION_BLANK=0: as before.
                            static const bool pairBlank = [] { const char *e = std::getenv("SA_MOTION_BLANK"); return e && e[0] == '0'; }();
                            if (pairBlank)
                                prepareInterp(*frame, callNs);
                            else
                                m_heldPrev.clear();
                            mip.prev = &m_heldPrev;
                            motionInterp(mip, 1.0f);
                        }
                        else if (mv)
                        {
                            prepareInterp(*frame, callNs);
                            mip.prev = &m_heldPrev;
                            motionInterp(mip, 1.0f);
                        }
                        m_rhi->execute(*frame, logThis, mv ? &mip : nullptr);
                        if (frame == frames.back())
                        {
                            g_shownStampNs.store(frame->stampNs, std::memory_order_relaxed);
                            if (frame->startNs > 0)
                                g_startToShowNs.store(callNs - frame->startNs, std::memory_order_relaxed);
                        }
                    }
                }
                if (m_dumpBatchesLeft > 0)
                    --m_dumpBatchesLeft;
                // [sa] CAMSTRAFE: a batch of VBlank frames that drew nothing and shows the same buffer with the same display
                // registers as the batch before (VBlank pacing at cap 30: the game draws in every other VBlank) is the same
                // picture again (gsHwLastBatchBlank; the main loop then need not present it). Not a new game frame for the
                // present timeline's serial either.
                {
                    const Frame &l = *frames.back();
                    bool blank = m_haveLastShown && l.displayFromRt == m_lastShownFromRt && l.displayFbp == m_lastShownDisp[0] &&
                                 l.displayX == m_lastShownDisp[1] && l.displayY == m_lastShownDisp[2] && l.displayW == m_lastShownDisp[3] &&
                                 l.displayH == m_lastShownDisp[4] && std::memcmp(l.privRegs, m_lastShownRegs, sizeof(m_lastShownRegs)) == 0;
                    for (const auto &fr : frames)
                        blank = blank && frameDrewNothing(*fr);
                    g_lastBatchBlank.store(blank, std::memory_order_relaxed);
                    m_haveLastShown = true;
                    m_lastShownFromRt = l.displayFromRt;
                    m_lastShownDisp[0] = l.displayFbp, m_lastShownDisp[1] = l.displayX, m_lastShownDisp[2] = l.displayY;
                    m_lastShownDisp[3] = l.displayW, m_lastShownDisp[4] = l.displayH;
                    std::memcpy(m_lastShownRegs, l.privRegs, sizeof(m_lastShownRegs));
                }
                m_rhi->composeDisplay(*frames.back());
                g_shownInputNs.store(frames.back()->inputNs, std::memory_order_relaxed); // [gta-recomp] gsHwShownInputNs
                if (!g_lastBatchBlank.load(std::memory_order_relaxed))
                    g_shownSerial.fetch_add(1, std::memory_order_relaxed); // [sa] gsHwShownSerial
                noteDelayStages(frames.back()->inputNs, frames.back()->queuedNs, takenNs);
                // [gta-recomp] the shape on screen is the displayed picture's own (shapeOf), not the newest frame's
                {
                    const Frame &shown = *frames.back();
                    const bool wide = shown.displayFromRt ? m_rhi->shapeOf(shown.displayFbp, shown.shown != 0) : shown.shown != 0;
                    // [sa] PS2X_HW_SHAPE_LOG=1: every change of the shown shape with the batch's frames (what decided it)
                    static const bool shapeLog = std::getenv("PS2X_HW_SHAPE_LOG") && std::getenv("PS2X_HW_SHAPE_LOG")[0] != '0';
                    if (shapeLog && wide != m_shownWide.load(std::memory_order_relaxed))
                    {
                        std::string s;
                        for (auto &fr : frames)
                        {
                            char b[160];
                            std::snprintf(b, sizeof(b), " [draws %zu native %zu 3d %d menu %d shown %d disp fbp %u rt %d shapeOf %d]",
                                          fr->draws.size(), fr->nativeDraws.size(), fr->had3d ? 1 : 0, fr->menu ? 1 : 0, fr->shown,
                                          fr->displayFbp, fr->displayFromRt ? 1 : 0,
                                          fr->displayFromRt ? (m_rhi->shapeOf(fr->displayFbp, true) ? 1 : 0) : -1);
                            s += b;
                        }
                        std::fprintf(stderr, "[gs-hw] shape %s at frame %llu (3d history %08x):%s\n", wide ? "wide" : "4:3",
                                     static_cast<unsigned long long>(m_executedFrames + frames.size()), m_3dHistory, s.c_str());
                        if (std::getenv("PS2X_HW_SHAPE_LOG")[0] == '2' && !wide) // =2: the draws of the frame turning 4:3
                            for (const DrawCmd &d : frames.back()->draws)
                                logDraw(*frames.back(), d);
                    }
                    m_shownWide = wide;
                }
                {
                    // [gta-recomp] lastFrameInfo: per frame of the batch: draws / native draws / clears / rt drops,
                    // 3D, displayed buffer
                    std::string info = "batch " + std::to_string(frames.size()) + ":";
                    for (auto &fr : frames)
                    {
                        char b[192];
                        std::snprintf(b, sizeof(b), " [draws %zu native %zu clears %zu drops %zu 3d %d menu %d wide %d/%d disp fbp %u rt %d]",
                                      fr->draws.size(), fr->nativeDraws.size(), fr->clears.size(), fr->rtDrops.size(),
                                      fr->had3d ? 1 : 0, fr->menu ? 1 : 0, fr->wide3d, fr->shown, fr->displayFbp, fr->displayFromRt ? 1 : 0);
                        info += b;
                    }
                    std::lock_guard<std::mutex> lock(m_infoMutex);
                    m_lastInfo = std::move(info);
                }
                m_executedFrames += frames.size();
                if (dumpTargets)
                {
                    m_dumped = true;
                    m_rhi->dump();
                }
                static const bool debug = std::getenv("PS2X_HW_DEBUG") != nullptr;
                if (debug)
                {
                    static auto since = ps2x::hostNow();
                    static uint64_t nFrames = 0, nDraws = 0, nVerts = 0, nTex = 0;
                    for (auto &fr : frames)
                    {
                        ++nFrames;
                        nDraws += fr->draws.size();
                        nVerts += fr->vertices.size();
                        nTex += fr->textures.size();
                    }
                    const auto now = ps2x::hostNow();
                    if (std::chrono::duration<double>(now - since).count() >= 1.0)
                    {
                        const Frame &l = *frames.back();
                        std::fprintf(stderr, "[gs-hw] %llu frames, %llu draws, %llu verts, %llu tex | display fbp=%u %ux%u at %u,%u fromRt=%d cpu=%zu | rts:%s",
                                     (unsigned long long)nFrames, (unsigned long long)nDraws, (unsigned long long)nVerts,
                                     (unsigned long long)nTex, l.displayFbp, l.displayW, l.displayH, l.displayX, l.displayY,
                                     l.displayFromRt ? 1 : 0, l.cpuDisplay.size(), m_rhi->describeTargets().c_str());
                        std::fprintf(stderr, " pmode=%llx dispfb1=%llx display1=%llx dispfb2=%llx display2=%llx\n",
                                     (unsigned long long)l.privRegs[0], (unsigned long long)l.privRegs[7], (unsigned long long)l.privRegs[8],
                                     (unsigned long long)l.privRegs[9], (unsigned long long)l.privRegs[10]);
                        nFrames = nDraws = nVerts = nTex = 0;
                        since = now;
                    }
                }
                std::unique_ptr<Frame> before; // [sa] frame interpolation: the newest frame is held, the one held before freed
                if (interpOn)
                {
                    before = std::move(m_held);
                    m_held = std::move(frames.back());
                    frames.pop_back();
                }
                std::lock_guard<std::mutex> lock(m_queueMutex);
                if (before && m_freeFrames.size() < 6u)
                    m_freeFrames.push_back(std::move(before));
                for (auto &frame : frames)
                    if (m_freeFrames.size() < 6u)
                        m_freeFrames.push_back(std::move(frame));
            }
            else if (interpOn && m_held && m_interpActive && m_lastAlpha < 1.0f)
            {
                // [sa] frame interpolation: no new frame - the held one again, further on
                const float alpha = interpAlpha(callNs);
                if (alpha > m_lastAlpha + 1e-4f)
                {
                    ExecInterp ip;
                    ip.replay = true;
                    ip.alpha = alpha;
                    ip.prev = &m_heldPrev;
                    motionInterp(ip, m_lastAlpha);
                    ip.cut = false;
                    m_rhi->execute(*m_held, false, &ip);
                    m_rhi->composeDisplay(*m_held);
                    {
                        std::lock_guard<std::mutex> lock(m_infoMutex);
                        char b[48];
                        std::snprintf(b, sizeof(b), " kind=replay a=%.2f", alpha);
                        m_kindInfo = b;
                    }
                    m_lastAlpha = alpha;
                    noteShown(alpha);
                    std::lock_guard<std::mutex> lock(g_interpStatsMutex);
                    ++g_interpStats.replays;
                    g_interpStats.alphaSum += alpha;
                }
            }
            { // [sa] burst.txt: the native draws the last execute() ran / dropped, and how many game frames this call took
                std::lock_guard<std::mutex> lock(m_infoMutex);
                if (m_kindInfo.find("kind=same") == std::string::npos)
                {
                    char b[64];
                    std::snprintf(b, sizeof(b), " nat=%u skip=%u taken=%zu", m_rhi->natExec(), m_rhi->natSkipped(), nTaken);
                    m_kindInfo += b;
                }
            }
            texture = m_rhi->display();
            if (!texture)
                return false;
            width = m_rhi->displayWidth();
            height = m_rhi->displayHeight();
            return true;
        }

    private:
        // ---- recording helpers (game thread) -----------------------------------------------------------------
        bool buildState(const GSPrimitiveBatch &batch, HwState &s)
        {
            const GSDrawState &d = batch.state;
            const GSContext &c = d.context;
            s.fbp = c.frame.fbp;
            s.fbw = std::max<uint32_t>(1u, c.frame.fbw);
            s.fpsm = c.frame.psm;
            s.dthe = static_cast<uint8_t>(d.dthe & 1u);
            s.dimx = (s.dthe && (s.fpsm == 2u || s.fpsm == 10u)) ? d.dimx : 0u;
            s.fbmsk = c.frame.fbmsk;
            s.zbp = c.zbuf.zbp;
            s.zpsm = c.zbuf.psm;
            s.zmsk = c.zbuf.zmask ? 1u : 0u;
            s.scx0 = c.scissor.x0;
            s.scy0 = c.scissor.y0;
            s.scx1 = c.scissor.x1;
            s.scy1 = c.scissor.y1;
            const uint64_t test = c.test;
            s.ate = test & 1u;
            s.atst = (test >> 1) & 7u;
            s.aref = (test >> 4) & 0xFFu;
            s.afail = (test >> 12) & 3u;
            s.zte = (test >> 16) & 1u;
            s.ztst = (test >> 17) & 3u;
            if (s.zte && s.ztst == 0u)
                return false; // ZTST NEVER
            s.abe = d.prim.abe ? 1u : 0u;
            const uint64_t a = c.alpha;
            s.ba = a & 3u;
            s.bb = (a >> 2) & 3u;
            s.bc = (a >> 4) & 3u;
            s.bd = (a >> 6) & 3u;
            s.fix = (a >> 32) & 0xFFu;
            s.iip = d.prim.iip ? 1u : 0u;
            s.fge = d.prim.fge ? 1u : 0u;
            s.fogR = d.fogR;
            s.fogG = d.fogG;
            s.fogB = d.fogB;
            s.tme = d.prim.tme ? 1u : 0u;
            if (s.tme)
            {
                const GSTex0Reg &t = c.tex0;
                s.tfx = t.tfx;
                s.tcc = t.tcc;
                s.tpsm = static_cast<uint8_t>(t.psm), s.tcpsm = static_cast<uint8_t>(t.cpsm);
                s.tta0 = static_cast<uint8_t>(d.texa.ta0), s.tta1 = static_cast<uint8_t>(d.texa.ta1), s.taem = d.texa.aem ? 1u : 0u;
                s.fst = d.prim.fst ? 1u : 0u;
                s.linear = d.linearFilter ? 1u : 0u;
                // [sa] TEX1's mip selection for the hardware sampler (draw(): SA_TEX1_MIPS), as a signed byte in half-LOD steps:
                // -127 no mipmapping (level 0), else K (the LOD bias; SA sets -4: level 0 but for very small views)
                s.filterSpare = static_cast<uint8_t>(d.noMips ? -127 : std::clamp(static_cast<int>(d.mipK) / 8, -120, 120));
                s.tw = d.textureWidth;
                s.th = d.textureHeight;
                const uint64_t cl = c.clamp;
                s.wms = cl & 3u;
                s.wmt = (cl >> 2) & 3u;
                s.minu = (cl >> 4) & 0x3FFu;
                s.maxu = (cl >> 14) & 0x3FFu;
                s.minv = (cl >> 24) & 0x3FFu;
                s.maxv = (cl >> 34) & 0x3FFu;
                if (!bindTexture(d, s))
                    s.tme = 0u;
            }
            else
            {
                s.fst = d.prim.fst ? 1u : 0u;
            }
            return true;
        }

        // [sa] Texture replacement (gsHwSetTextureReplacements): the texture bound as the game sent it, then - when its upload's
        // content has a replacement whose host texture is there - the replacement's key in its place. Chosen after the bind
        // caches (they keep the match, not the choice): the variant depends on the draw's wrapping and the host texture may
        // come later (decoded on the caller's worker).
        bool bindTexture(const GSDrawState &d, HwState &s)
        {
            const uint64_t gen = g_texReplGen.load(std::memory_order_acquire);
            if (gen != m_texReplGen)
                syncReplacements(gen);
            m_bindRepl = nullptr;
            m_bindKeyed = false;
            const bool result = bindTextureKey(d, s);
            if (m_probeOn && result && !s.texIsRt) // [sa] the probe: draws whose texture a replacement could match, and the others
                ++m_probeBinds[m_bindKeyed ? 0 : 1];
            if (result && m_bindRepl && !s.texIsRt)
                applyReplacement(*m_bindRepl, s);
            return result;
        }

        void syncReplacements(uint64_t gen) // [sa]
        {
            m_texReplGen = gen;
            {
                std::lock_guard<std::mutex> lock(g_texReplMutex);
                m_replTable = g_texRepl;
            }
            m_replOn = g_texReplOn.load() && m_replTable && !m_replTable->byUpload.empty();
            m_probeOn = g_texProbe.load();
            ++m_replVersion; // the bind memo's matches are made again
            m_bindCacheValid = false;
            m_replRequested.clear();
            m_replReady.clear();
        }

        void applyReplacement(const GSHwTexReplacement &r, HwState &s) // [sa]
        {
            const bool full = s.wms <= 1u && s.wmt <= 1u; // region wraps count in the original's texels: the fitted copy
            const uint64_t key = full ? r.fullKey : r.fitKey;
            if (!key)
                return;
            const uint64_t changes = g_hostTexChanges.load(std::memory_order_acquire);
            if (changes != m_replChangesSeen)
            {
                m_replChangesSeen = changes;
                m_replReady.clear();
            }
            bool ready;
            if (const auto it = m_replReady.find(key); it != m_replReady.end())
                ready = it->second;
            else
            {
                HostTexture t;
                {
                    std::lock_guard<std::mutex> lock(g_hostTexMutex);
                    const auto h = g_hostTextures.find(key);
                    if (h != g_hostTextures.end() && h->second.pixels)
                        t = h->second;
                }
                ready = t.pixels != nullptr;
                if (ready)
                {
                    uint64_t &have = m_hostTexHave[key];
                    if (have != t.generation)
                    {
                        have = t.generation;
                        TexCreate tc;
                        tc.key = key;
                        tc.w = t.w;
                        tc.h = t.h;
                        tc.pixels = *t.pixels;
                        if (t.mips)
                            tc.mips = *t.mips;
                        else if (m_anisotropy > 1u)
                            buildMipChain(tc.pixels, tc.w, tc.h, tc.mips);
                        Frame &f = *m_frame;
                        f.cmds.push_back({CmdType::TexCreate, static_cast<uint32_t>(f.textures.size())});
                        f.textures.push_back(std::move(tc));
                    }
                }
                else if (m_replRequested.insert(r.id).second)
                {
                    if (GSHwTexReplaceRequestFn fn = g_texReplRequest.load())
                        fn(r.id);
                }
                m_replReady[key] = ready;
            }
            if (!ready)
                return;
            s.texKey = key;
            ++m_replHits[r.id];
        }

        // Texture source: a render target (GPU) or decoded CPU VRAM (cached).
        bool bindTextureKey(const GSDrawState &d, HwState &s)
        {
            // [gta-recomp] Consecutive primitives mostly use the same texture: reuse the last binding while the texture
            // registers and everything the key depends on (page generations, CLUT, render targets) are unchanged.
            // Recomputing it per primitive (page-generation hash, CLUT hash, cache lookup) was ~4% of a busy frame.
            const GSTex0Reg &t = d.context.tex0;
            TexBindInput in;
            std::memset(&in, 0, sizeof(in)); // compared bytewise, padding included
            in.version = m_texStateVersion;
            in.tbp0 = t.tbp0;
            in.cbp = t.cbp;
            in.tbw = t.tbw;
            in.psm = t.psm;
            in.cpsm = t.cpsm;
            in.csm = t.csm;
            in.csa = t.csa;
            in.ta0 = d.texa.ta0;
            in.ta1 = d.texa.ta1;
            in.aem = d.texa.aem ? 1u : 0u;
            in.w = d.textureWidth;
            in.h = d.textureHeight;
            ++m_bindCalls;
            if (m_bindCacheValid && std::memcmp(&in, &m_bindIn, sizeof(in)) == 0)
            {
                ++m_bindRepeats;
                s.texIsRt = m_bindOut.texIsRt;
                s.rtFbp = m_bindOut.rtFbp;
                s.rtOx = m_bindOut.rtOx;
                s.rtOy = m_bindOut.rtOy;
                s.texKey = m_bindOut.texKey;
                m_bindRepl = m_bindOutRepl; // [sa]
                m_bindKeyed = m_bindOutKeyed;
                if (!s.texIsRt && m_bindTouchedFrame != m_frameIndex)
                {
                    m_texLru[s.texKey] = m_frameIndex;
                    m_bindTouchedFrame = m_frameIndex;
                }
                return m_bindResult;
            }
            // [gta-recomp] Second level: recent bindings by their registers (the version left out), each valid while what
            // its result depends on is unchanged - the texture's VRAM page generations, the CLUT (paletted), the render
            // targets, the texture cache's evictions. VCS reloads a CLUT or uploads a texture before most draws, so the
            // version above changes all the time; ~840 binds a frame found their texture again through the full
            // lookup (four hash maps) at a busy city spot.
            TexBindInput memoIn = in;
            memoIn.version = 0;
            const bool paletted = t.psm == GS_PSM_T4 || t.psm == GS_PSM_T8 || t.psm == GS_PSM_T8H || t.psm == GS_PSM_T4HL ||
                                  t.psm == GS_PSM_T4HH;
            uint32_t first = 0, last = 0;
            pageRange(t.tbp0, t.tbw, t.psm, 0, 0, d.textureWidth, d.textureHeight, first, last);
            uint64_t deps = mix64(mix64(m_rtVersion, m_texEvictions), m_replVersion); // [sa] m_replVersion
            if (paletted)
                deps = mix64(deps, m_cpu.ClutHash(t));
            for (uint32_t p = first; p < last && p < kPages; ++p)
                deps = mix64(deps, m_pageGen[p]);
            uint64_t memoHash = 0x2545F4914F6CDD1Dull;
            {
                uint64_t words[4] = {};
                static_assert(sizeof(TexBindInput) <= sizeof(words));
                std::memcpy(words, &memoIn, sizeof(memoIn));
                for (uint64_t w : words)
                    memoHash = mix64(memoHash, w);
            }
            BindMemo &memo = m_bindMemo[memoHash & (kBindMemoSize - 1u)];
            if (memo.valid && memo.deps == deps && std::memcmp(&memo.in, &memoIn, sizeof(memoIn)) == 0)
            {
                ++m_bindMemoHits;
                s.texIsRt = memo.texIsRt;
                s.rtFbp = memo.rtFbp;
                s.rtOx = memo.rtOx;
                s.rtOy = memo.rtOy;
                s.texKey = memo.texKey;
                m_bindRepl = m_bindOutRepl = memo.repl; // [sa]
                m_bindKeyed = m_bindOutKeyed = memo.keyed;
                if (!s.texIsRt && memo.touchedFrame != m_frameIndex)
                    m_texLru[s.texKey] = m_frameIndex;
                memo.touchedFrame = m_frameIndex;
                m_bindIn = in;
                m_bindOut = s;
                m_bindResult = memo.result;
                m_bindTouchedFrame = m_frameIndex;
                m_bindCacheValid = true;
                return memo.result;
            }
            m_uncachedRepl = nullptr; // [sa]
            m_uncachedKeyed = false;
            const bool result = bindTextureUncached(d, s);
            m_bindRepl = m_bindOutRepl = m_uncachedRepl; // [sa]
            m_bindKeyed = m_bindOutKeyed = m_uncachedKeyed;
            // the deps again: binding can create a texture (and evict others) or note a render target
            uint64_t after = mix64(mix64(m_rtVersion, m_texEvictions), m_replVersion); // [sa] m_replVersion
            if (paletted)
                after = mix64(after, m_cpu.ClutHash(t));
            for (uint32_t p = first; p < last && p < kPages; ++p)
                after = mix64(after, m_pageGen[p]);
            memo.valid = true;
            memo.in = memoIn;
            memo.deps = after;
            memo.texIsRt = s.texIsRt;
            memo.rtFbp = s.rtFbp;
            memo.rtOx = s.rtOx;
            memo.rtOy = s.rtOy;
            memo.texKey = s.texKey;
            memo.repl = m_uncachedRepl; // [sa]
            memo.keyed = m_uncachedKeyed;
            memo.result = result;
            memo.touchedFrame = m_frameIndex;
            m_bindIn = in;
            m_bindOut = s;
            m_bindResult = result;
            m_bindTouchedFrame = m_frameIndex;
            m_bindCacheValid = true;
            return result;
        }

        // [gta-recomp][lcs] true when every block texture `t` (w x h) reads is one an upload wrote (`blocks`, sorted) and still holds
        // the generation it had right after (`gens`)
        bool texBlocksFromUpload(const GSTex0Reg &t, uint32_t w, uint32_t h, const std::vector<uint16_t> &blocks,
                                 const std::vector<uint32_t> &gens)
        {
            // the texture's blocks by its layout (the same few textures every frame: no RectBlocks per draw)
            const uint64_t layout = uint64_t(t.psm) | (uint64_t(t.tbp0) << 8) | (uint64_t(t.tbw) << 24) | (uint64_t(w) << 32) |
                                    (uint64_t(h) << 48);
            auto cached = m_texBlocksByLayout.find(layout);
            if (cached == m_texBlocksByLayout.end())
            {
                if (m_texBlocksByLayout.size() > 4096u)
                    m_texBlocksByLayout.clear();
                m_scratchTexBlocks.clear();
                rectBlocks(t.psm, t.tbp0, t.tbw, 0u, 0u, w, h, m_scratchTexBlocks, nullptr);
                cached = m_texBlocksByLayout.emplace(layout, m_scratchTexBlocks).first;
            }
            const std::vector<uint16_t> &texBlocks = cached->second;
            if (texBlocks.empty())
                return false;
            for (uint16_t b : texBlocks)
            {
                const auto it = std::lower_bound(blocks.begin(), blocks.end(), b);
                if (it == blocks.end() || *it != b || m_blockGen[b % kBlocks] != gens[size_t(it - blocks.begin())])
                    return false;
            }
            return true;
        }

        // [sa] the replacement of a texture keyed by its upload's content (m_uncachedRepl), and the probe's record of it
        void findReplacement(const GSTex0Reg &t, bool paletted, uint64_t contentHash)
        {
            if (m_probeOn)
            {
                std::lock_guard<std::mutex> lock(g_texReplMutex);
                if (g_texProbeSeen.size() < 200000u)
                    g_texProbeSeen.insert(contentHash);
            }
            if (!m_replOn)
                return;
            const auto it = m_replTable->byUpload.find(contentHash);
            if (it == m_replTable->byUpload.end() || it->second.empty())
                return;
            const std::vector<GSHwTexReplacement> &v = it->second;
            const GSHwTexReplacement *pick = nullptr;
            if (v.size() > 1u) // the same index data with other palettes: the CLUT's upload tells them apart
            {
                uint64_t clut = 0;
                if (paletted)
                {
                    if (const UploadInfo *cu = m_uploadAt.find(t.cbp); cu && cu->x == 0u && cu->y == 0u)
                        clut = cu->hash;
                    else if (const UploadInfo *tu = m_uploadAt.find(t.tbp0); tu && (tu->x | tu->y) && tu->w * tu->h <= 256u)
                        clut = tu->hash; // the palette sent to another position of the texture's own base (SA's T8)
                }
                for (const GSHwTexReplacement &r : v)
                    if (r.clutHash && r.clutHash == clut)
                    {
                        pick = &r;
                        break;
                    }
                if (!pick)
                    for (const GSHwTexReplacement &r : v)
                        if (!r.clutHash)
                        {
                            pick = &r;
                            break;
                        }
            }
            m_uncachedRepl = pick ? pick : &v.front();
            if (!m_uncachedRepl->fullKey) // [sa] an entry without keys: a disc texture of the same index data that keeps its own look
                m_uncachedRepl = nullptr;
        }

        bool bindTextureUncached(const GSDrawState &d, HwState &s)
        {
            const GSTex0Reg &t = d.context.tex0;
            const uint32_t texStart = t.tbp0 * 256u;
            // [sa] Post-process passes (SA radiosity/blur) write to and sample from Z24 targets (e.g. fbp=210, psm=49).
            if (t.psm == GS_PSM_CT32 || t.psm == GS_PSM_CT24 || t.psm == GS_PSM_CT16 || t.psm == GS_PSM_CT16S ||
                t.psm == GS_PSM_Z32 || t.psm == GS_PSM_Z24 || t.psm == GS_PSM_Z16 || t.psm == GS_PSM_Z16S)
            {
                // Targets can overlap in VRAM (a 640x448 buffer's tail is the next buffer's head): use the target
                // whose base is the closest at or below the texture.
                const RtInfo *best = nullptr;
                uint32_t bestFbp = 0;
                for (const auto &[fbp, rt] : m_rts)
                {
                    const uint32_t rtStart = fbp * 8192u;
                    const uint32_t rtEnd = rtStart + rt.pageRows * rt.fbw * 8192u;
                    if (texStart >= rtStart && texStart < rtEnd && (!best || fbp > bestFbp))
                    {
                        best = &rt;
                        bestFbp = fbp;
                    }
                }
                if (best)
                {
                    const uint32_t page = (texStart - bestFbp * 8192u) / 8192u;
                    s.texIsRt = 1u;
                    s.rtFbp = bestFbp;
                    s.rtOx = static_cast<uint16_t>((page % best->fbw) * 64u);
                    s.rtOy = static_cast<uint16_t>((page / best->fbw) * 32u);
                    return true;
                }
            }
            uint32_t first, last;
            pageRange(t.tbp0, t.tbw, t.psm, 0, 0, d.textureWidth, d.textureHeight, first, last);
            uint64_t key = 0x1234567ull;
            key = mix64(key, t.tbp0 | (uint64_t(t.tbw) << 16) | (uint64_t(t.psm) << 24) | (uint64_t(d.textureWidth) << 32) |
                                 (uint64_t(d.textureHeight) << 48));
            key = mix64(key, uint64_t(d.texa.ta0) | (uint64_t(d.texa.ta1) << 8) | (uint64_t(d.texa.aem) << 16));
            const bool paletted = t.psm == GS_PSM_T4 || t.psm == GS_PSM_T8 || t.psm == GS_PSM_T8H || t.psm == GS_PSM_T4HL ||
                                  t.psm == GS_PSM_T4HH;
            const uint64_t clutHash = paletted ? m_cpu.ClutHash(t) : 0u;
            if (paletted)
                key = mix64(key, clutHash);
            // [sa] The base a content-keyed texture's key starts from: without its VRAM address (SA_TEXKEY_ANYADDR=0: with it,
            // as before). SA's texture cache streams the same raster into whichever VRAM slot is free, so the same picture
            // came back under a new key at each address: a static street view made 1000-4000 textures a second, the cache sat
            // at its cap (kMaxTextures) and evicted what the next frame needed again, and every one was decoded and uploaded
            // again - with its mip chain built each time when anisotropic filtering was on (PERFORMANCE.md)
            uint64_t contentBase = key;
            if (texKeyAnyAddress())
            {
                contentBase = mix64(0x1234567ull ^ 0xADD5ull, uint64_t(t.tbw) | (uint64_t(t.psm) << 24) |
                                                                  (uint64_t(d.textureWidth) << 32) | (uint64_t(d.textureHeight) << 48));
                contentBase = mix64(contentBase, uint64_t(d.texa.ta0) | (uint64_t(d.texa.ta1) << 8) | (uint64_t(d.texa.aem) << 16));
                if (paletted)
                    contentBase = mix64(contentBase, clutHash);
            }
            // [gta-recomp] Texture = an intact whole upload (same base/format/width, covers it, pages untouched since):
            // key it by the upload's content instead of the page generations, so a texture that is streamed into a
            // shared VRAM area every frame finds its decoded GPU copy again.
            bool contentKeyed = false;
            uint32_t raster = 0;
            uint64_t contentHash = 0; // [sa] the content hash of the upload it is keyed by (replacements)
            if (const UploadInfo *up = m_uploadAt.find(t.tbp0))
            {
                const UploadInfo &u = *up;
                if (u.dpsm == t.psm && u.dbw == t.tbw && u.x == 0u && u.y == 0u && u.w >= d.textureWidth && u.h >= d.textureHeight &&
                    first >= u.first && last <= u.first + u.gens.size())
                {
                    contentKeyed = true;
                    for (uint32_t p = first; p < last && contentKeyed; ++p)
                        contentKeyed = m_pageGen[p] == u.gens[p - u.first];
                    if (contentKeyed)
                    {
                        key = mix64(mix64(contentBase ^ 0xC0FFEEull, u.hash), u.w | (uint64_t(u.h) << 16));
                        raster = u.raster;
                        contentHash = u.hash; // [sa]
                    }
                }
                // [gta-recomp] step 3d: named by the raster of the upload at its base when that upload's pages hold the
                // texture and are untouched since - in any format (VCS sends T4 as CT16 and T8 as CT32, keyed by page
                // generations above)
                else if (u.x == 0u && u.y == 0u && first >= u.first && last <= u.first + u.gens.size())
                {
                    bool untouched = true;
                    for (uint32_t p = first; p < last && untouched; ++p)
                        untouched = m_pageGen[p] == u.gens[p - u.first];
                    if (untouched)
                        raster = u.raster;
                }
                // [gta-recomp][lcs] block level (gsHwSetBlockContentKeys): every block the texture reads written by this upload and by
                // nothing since - keyed by the upload's content and format, whatever else went into the same pages
                if (!contentKeyed && u.x == 0u && u.y == 0u && !u.blocks.empty() && blockContentKeys() &&
                    texBlocksFromUpload(t, d.textureWidth, d.textureHeight, u.blocks, u.blockGens))
                {
                    contentKeyed = true;
                    key = mix64(mix64(contentBase ^ 0xB10CC0DEull, u.hash),
                                u.dpsm | (uint64_t(u.dbw) << 8) | (uint64_t(u.w) << 16) | (uint64_t(u.h) << 32));
                    raster = u.raster;
                    contentHash = u.hash; // [sa]
                    ++m_blockKeyed;
                }
            }
            // [sa] or the upload at its base's origin that a later one at another position of the same base replaced in
            // m_uploadAt (originUploads): every block the texture reads written by it and by nothing since
            if (!contentKeyed && blockContentKeys() && originUploads())
                if (const UploadInfo *o = m_uploadAtOrigin.find(t.tbp0);
                    o && !o->blocks.empty() && texBlocksFromUpload(t, d.textureWidth, d.textureHeight, o->blocks, o->blockGens))
                {
                    contentKeyed = true;
                    key = mix64(mix64(contentBase ^ 0xB10CC0DEull, o->hash),
                                o->dpsm | (uint64_t(o->dbw) << 8) | (uint64_t(o->w) << 16) | (uint64_t(o->h) << 32));
                    raster = o->raster;
                    contentHash = o->hash;
                    ++m_blockKeyed;
                }
            if (!raster && !m_pendingUploads.empty()) // [gta-recomp] step 3d: or the queued upload that wrote all its blocks
            {
                m_scratchRead.clear();
                rectBlocks(t.psm, t.tbp0, t.tbw, 0u, 0u, d.textureWidth, d.textureHeight, m_scratchRead, nullptr);
                if (const PendingUpload *w = soleQueuedWriter(m_scratchRead))
                    raster = w->raster;
            }
            if (!contentKeyed)
                for (uint32_t p = first; p < last && p < kPages; ++p)
                    key = mix64(key, m_pageGen[p]);
            s.texKey = key;
            m_uncachedKeyed = contentHash != 0; // [sa]
            if (contentHash && (m_replOn || m_probeOn)) // [sa] gsHwSetTextureReplacements
                findReplacement(t, paletted, contentHash);
            else if (m_probeOn) // [sa] a texture no replacement can match (not made from one intact upload)
            {
                std::lock_guard<std::mutex> lock(g_texReplMutex);
                if (g_texProbeOther.size() < 200000u)
                    g_texProbeOther.insert(key);
            }
            if (raster) // [gta-recomp] step 3d: the texture by the raster it came from
                g_rasterTextures[raster] = key;
            ++m_bindLookups;
            auto it = m_texLru.find(key);
            if (it != m_texLru.end())
            {
                ++m_bindLookupHits;
                it->second = m_frameIndex;
                return true;
            }
            ++(raster ? m_texNamed : m_texUnnamed);
            {
                static const bool stats = std::getenv("PS2X_HW_UPSTATS") != nullptr;
                static int logged = 0;
                if (stats && !raster && logged++ < 40)
                {
                    const UploadInfo *up = m_uploadAt.find(t.tbp0);
                    std::fprintf(stderr, "[upload] texture without a raster: tbp %u tbw %u psm %u %ux%u, %s\n", t.tbp0, t.tbw, t.psm, d.textureWidth,
                                 d.textureHeight, !contentKeyed ? (up == nullptr ? "no whole upload at its base" : "its upload's pages written since or not covering it")
                                                                : "its upload's source unknown");
                }
            }
            static const bool debug = std::getenv("PS2X_HW_DEBUG") != nullptr;
            if (debug && m_loggedTextures < 60u)
            {
                ++m_loggedTextures;
                std::fprintf(stderr, "[gs-hw] texture tbp=%u tbw=%u psm=%u %ux%u cbp=%u cpsm=%u csm=%u csa=%u tfx=%u\n", t.tbp0, t.tbw, t.psm,
                             d.textureWidth, d.textureHeight, t.cbp, t.cpsm, t.csm, t.csa, t.tfx);
            }
            Frame &f = *m_frame;
            TexCreate tc;
            tc.key = key;
            tc.w = d.textureWidth;
            tc.h = d.textureHeight;
            const auto decodeStart = ps2x::hostNow(); // [gta-recomp] tex_decode_us
            if (!decodeFromQueuedUpload(d, tc.pixels)) // [gta-recomp] step 3c
            {
                if (materializeRectKeepTransfer(t.psm, t.tbp0, t.tbw, 0u, 0u, d.textureWidth, d.textureHeight))
                    ++m_lazyWhy[1];
                m_cpu.DecodeTexture(d, tc.pixels);
                ++m_decodeFromVram;
                static const bool stats = std::getenv("PS2X_HW_UPSTATS") != nullptr;
                static int logged = 0;
                if (stats && logged++ < 12)
                    std::fprintf(stderr, "[upload] texture from VRAM: tbp %u tbw %u psm %u %ux%u (%s)\n", t.tbp0, t.tbw, t.psm, d.textureWidth,
                                 d.textureHeight, m_pendingUploads.empty() ? "nothing queued" : "not one queued upload's");

            }
            // [gta-recomp] anisotropic filtering samples a mip chain: built here, on the GS stage, not on the main thread's
            // GPU queue (PS2X_HW_CPU_MIPS=0: a render-target texture and GenerateMips each, as before)
            const bool mipChain = m_anisotropy > 1u && cpuMipsOn() && tc.w <= 4096u && tc.h <= 4096u &&
                                  tc.pixels.size() == size_t(tc.w) * tc.h;
            if (!makeTextureEarly(tc, mipChain) && mipChain)
                buildMipChain(tc.pixels, tc.w, tc.h, tc.mips);
            ps2perf::add(ps2perf::Counter::TexDecodeUs, static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                                                            ps2x::hostNow() - decodeStart).count()));
            f.cmds.push_back({CmdType::TexCreate, static_cast<uint32_t>(f.textures.size())});
            f.textures.push_back(std::move(tc));
            m_texLru[key] = m_frameIndex;
            if (texCapBytes()) // [sa] SA_TEX_CAP_MB: the decoded size (with the mip chain for anisotropic filtering)
            {
                uint64_t full = uint64_t(d.textureWidth) * d.textureHeight * 4u;
                if (m_anisotropy > 1u)
                    full += full / 3u;
                const uint32_t bytes = static_cast<uint32_t>(std::min<uint64_t>(full, 0xFFFFFFFFull));
                uint32_t &have = m_texBytesOf[key];
                m_texBytesTotal += bytes - have;
                have = bytes;
            }
            if (m_texLru.size() > texCap() || (texCapBytes() && m_texBytesTotal > texCapBytes()))
                evictTextures();
            return true;
        }

        // [gta-recomp] With a free-threaded device (D3D11, Vulkan) a new texture is made by helper threads, right after its decode:
        // the driver's creation and first upload ran on the main thread between its draws, and a burst of new textures
        // (driving into a new area: 100-600 in a frame) held the picture back there (PERFORMANCE.md 21, issue #29); made
        // on the GS stage itself, the burst held back the frame being built. The helpers (two) make it - with its mip
        // chain for anisotropic filtering - while the GS stage goes on; the main thread takes it when it executes the
        // TexCreate (waiting only if it is not done yet). True when handed off (tc.pixels moved there).
        // PS2X_HW_EARLY_TEXTURES=0: made on the main thread, as before (the default with Vulkan; =1 turns it on there).
        bool makeTextureEarly(TexCreate &tc, bool mipChain)
        {
            rhi::Device *dev = m_earlyDevice.load(std::memory_order_acquire);
            if (!dev || tc.pixels.size() != size_t(tc.w) * tc.h)
                return false;
            if (m_anisotropy > 1u && !mipChain)
                return false; // a chain by GenerateMips (PS2X_HW_CPU_MIPS=0): the immediate context, main thread only
            static const bool dumping = std::getenv("PS2X_HW_DUMP_TEX") != nullptr; // the executor writes t.pixels
            if (dumping)
                return false;
            auto job = std::make_shared<EarlyTexture>();
            job->w = tc.w;
            job->h = tc.h;
            job->mipChain = mipChain;
            job->pixels = std::move(tc.pixels);
            tc.pixels.clear();
            tc.early = job;
            queueEarly(*dev, std::move(job));
            return true;
        }

        void queueEarly(rhi::Device &dev, std::shared_ptr<EarlyTexture> job)
        {
            {
                std::lock_guard<std::mutex> lock(m_makeMutex);
                if (m_makers.empty())
                    for (int i = 0; i < 2; ++i)
                        m_makers.emplace_back([this, d = &dev] { textureMaker(*d); });
                m_makeQueue.push_back(std::move(job));
            }
            m_makeCv.notify_one();
        }

        // [sa] A host texture (a mod model's PC texture, 0.25-4 MB each; a car's whole set comes at its first draw: 5-23 MB)
        // made by the same helpers whatever PS2X_HW_EARLY_TEXTURES says. Before, the GS stage copied the pixels and, with
        // anisotropic filtering (the Balanced / High profiles), built their mip chains on the CPU, and the main thread created
        // and uploaded the lot, all in the frame the car first showed up: a hitch on a phone each time an HD car came into
        // view. The helpers read the registered pixels in place (no copy). SA_HOST_TEX_EARLY=0: as before.
        bool makeHostTextureEarly(TexCreate &tc, const std::shared_ptr<const std::vector<uint32_t>> &pixels)
        {
            rhi::Device *dev = m_hostEarlyDevice.load(std::memory_order_acquire);
            if (!dev || !pixels || pixels->size() != size_t(tc.w) * tc.h)
                return false;
            const bool mipChain = m_anisotropy > 1u;
            if (mipChain && (!cpuMipsOn() || tc.w > 4096u || tc.h > 4096u))
                return false;
            static const bool dumping = std::getenv("PS2X_HW_DUMP_TEX") != nullptr; // the executor writes t.pixels
            if (dumping)
                return false;
            auto job = std::make_shared<EarlyTexture>();
            job->w = tc.w;
            job->h = tc.h;
            job->mipChain = mipChain;
            job->source = pixels;
            tc.early = job;
            queueEarly(*dev, std::move(job));
            return true;
        }

        void textureMaker(rhi::Device &dev)
        {
            for (;;)
            {
                std::shared_ptr<EarlyTexture> job;
                {
                    std::unique_lock<std::mutex> lock(m_makeMutex);
                    m_makeCv.wait(lock, [&] { return m_makeStop || !m_makeQueue.empty(); });
                    if (m_makeQueue.empty())
                        return;
                    job = std::move(m_makeQueue.front());
                    m_makeQueue.pop_front();
                }
                rhi::TextureDesc d;
                d.width = job->w;
                d.height = job->h;
                d.usage = rhi::UsageSampled;
                d.name = "gs texture";
                const std::vector<uint32_t> &px = job->source ? *job->source : job->pixels; // [sa] makeHostTextureEarly
                if (job->mipChain)
                {
                    buildMipChain(px, job->w, job->h, job->mips);
                    const void *levels[16];
                    job->made = dev.createTextureLevels(d, levels, mipLevels(px, job->mips, job->w, job->h, levels));
                }
                else
                    job->made = dev.createTexture(d, px.data(), job->w * 4u);
                job->bytes = (px.size() + job->mips.size()) * 4u;
                std::vector<uint32_t>().swap(job->pixels); // the memory back now, not when the frame is recycled
                std::vector<uint32_t>().swap(job->mips);
                job->source.reset();
                job->done.store(true, std::memory_order_release);
                job->done.notify_all();
            }
        }

        void stopTextureMakers()
        {
            {
                std::lock_guard<std::mutex> lock(m_makeMutex);
                m_makeStop = true;
            }
            m_makeCv.notify_all();
            for (std::thread &t : m_makers)
                t.join();
            m_makers.clear();
        }

        void evictTextures()
        {
            ++m_texEvictions;
            std::vector<std::pair<uint64_t, uint64_t>> byAge(m_texLru.begin(), m_texLru.end());
            std::sort(byAge.begin(), byAge.end(), [](auto &a, auto &b) { return a.second < b.second; });
            Frame &f = *m_frame;
            // [sa] SA_TEX_CAP_MB: past the byte cap the oldest go until the total is back under 3/4 of it (always at least the oldest quarter)
            const uint64_t byteGoal = texCapBytes() / 4u * 3u;
            for (size_t i = 0; i < byAge.size(); ++i)
            {
                if (i >= byAge.size() / 4 && !(texCapBytes() && m_texBytesTotal > byteGoal))
                    break;
                if (byAge[i].second == m_frameIndex)
                    break;
                f.cmds.push_back({CmdType::TexDelete, static_cast<uint32_t>(f.texDeletes.size())});
                f.texDeletes.push_back(byAge[i].first);
                ++m_texEvictedTotal;
                ++m_texStateVersion;
                m_texLru.erase(byAge[i].first);
                if (const auto bo = m_texBytesOf.find(byAge[i].first); bo != m_texBytesOf.end())
                {
                    m_texBytesTotal -= bo->second;
                    m_texBytesOf.erase(bo);
                }
            }
        }

        // [gta-recomp] scissorMaxY: the GS writes nothing below the scissor, so a draw whose vertices reach further
        // (VCS's sky gradient goes to y 738 on a 448-line screen) must not grow the target past it. An oversized target
        // claims VRAM pages it never uses, and an upload there (the game puts a texture into the Z-buffer area at
        // night) dropped the whole picture: the evening black frames.
        void noteTarget(uint32_t fbp, uint32_t fbw, uint32_t psm, const HwVertex *v, uint32_t n, uint32_t scissorMaxY)
        {
            auto found = m_rts.find(fbp);
            if (found == m_rts.end())
            {
                ++m_texStateVersion; // a new render target: textures there now come from it
                ++m_rtVersion;
            }
            RtInfo &rt = found != m_rts.end() ? found->second : m_rts[fbp];
            if (fbw > rt.fbw)
                ++m_rtVersion;
            rt.fbw = std::max(rt.fbw, fbw);
            rt.psm = psm;
            float maxY = 0.0f;
            for (uint32_t i = 0; i < n; ++i)
                maxY = std::max(maxY, v[i].y);
            maxY = std::min(maxY, static_cast<float>(scissorMaxY) + 1.0f); // vertex y is an edge: pixels up to maxY - 1
            uint32_t pw, ph;
            pageSize(psm, pw, ph);
            const uint32_t lastLine = static_cast<uint32_t>(std::max(maxY - 1.0f, 0.0f));
            const uint32_t rows = std::min<uint32_t>(32u, lastLine / ph + 1u);
            rt.recentRows = std::max(rt.recentRows, rows);
            if (rows > rt.pageRows)
            {
                ++m_texStateVersion;
                ++m_rtVersion;
                static int logged = 0;
                if (rows > 15u && logged < 40 && logDrops())
                {
                    ++logged;
                    std::fprintf(stderr, "[gs-hw] rt fbp=%u fbw=%u grows to %u page rows: draw of %u vertices, max y %.0f, scissor %u\n", fbp,
                                 fbw, rows, n, maxY, scissorMaxY);
                }
            }
            rt.pageRows = std::max(rt.pageRows, std::max<uint32_t>(rows, 1u));
        }

        void touchTransferDest()
        {
            ++m_texStateVersion;
            const GSTransferCommand &t = m_transfer;
            uint32_t first, last;
            pageRange(t.bitbltbuf.dbp, t.bitbltbuf.dbw, t.bitbltbuf.dpsm, t.trxpos.dsax, t.trxpos.dsay, t.trxreg.rrw,
                      t.trxreg.rrh, first, last);
            for (uint32_t p = first; p < last && p < kPages; ++p)
                ++m_pageGen[p];
            std::vector<uint16_t> written; // [gta-recomp] blocks this upload wrote (for patchTarget), filled on demand
            bool writtenKnown = false;
            auto uploadBlocks = [&]() -> const std::vector<uint16_t> & {
                if (!writtenKnown)
                {
                    rectBlocks(t.bitbltbuf.dpsm, t.bitbltbuf.dbp, t.bitbltbuf.dbw, t.trxpos.dsax, t.trxpos.dsay, t.trxreg.rrw,
                               t.trxreg.rrh, written, nullptr);
                    writtenKnown = true;
                }
                return written;
            };
            if (blockContentKeys()) // [gta-recomp][lcs] the blocks written get new generations (gsHwSetBlockContentKeys)
            {
                if (!m_lastUploadBlocksReady) // (deferUpload already made the sorted list for a queued upload)
                {
                    m_lastUploadBlocks = uploadBlocks();
                    std::sort(m_lastUploadBlocks.begin(), m_lastUploadBlocks.end());
                    m_lastUploadBlocks.erase(std::unique(m_lastUploadBlocks.begin(), m_lastUploadBlocks.end()), m_lastUploadBlocks.end());
                }
                m_lastUploadBlocksReady = false;
                for (uint16_t b : m_lastUploadBlocks)
                    ++m_blockGen[b % kBlocks];
            }
            // An upload over a render target: copy the uploaded rect into it (same base), copy the blocks it wrote
            // (other base), or drop the target (formats without a block layout).
            for (auto it = m_rts.begin(); it != m_rts.end();)
            {
                const uint32_t rtFirst = it->first * 32u / 32u * 1u; // fbp is in 8 KiB pages already
                const uint32_t rtLast = it->first + it->second.pageRows * it->second.fbw;
                if (first < rtLast && last > rtFirst)
                {
                    Frame &f = *m_frame;
                    if (t.bitbltbuf.dbp == it->first * 32u && t.bitbltbuf.dbw == it->second.fbw && t.trxreg.rrw && t.trxreg.rrh)
                    {
                        RtUpload up;
                        up.fbp = it->first;
                        up.fbw = it->second.fbw;
                        up.x = t.trxpos.dsax;
                        up.y = t.trxpos.dsay;
                        up.w = std::min<uint32_t>(t.trxreg.rrw, 2048u);
                        up.h = std::min<uint32_t>(t.trxreg.rrh, 2048u);
                        up.pixels.resize(static_cast<size_t>(up.w) * up.h);
                        const uint32_t psm = it->second.psm;
                        for (uint32_t y = 0; y < up.h; ++y)
                            for (uint32_t x = 0; x < up.w; ++x)
                            {
                                uint32_t v = m_cpu.ReadVram(psm, it->first * 32u, up.fbw, up.x + x, up.y + y);
                                if (psm == GS_PSM_CT16 || psm == GS_PSM_CT16S)
                                    v = ((v & 0x1Fu) << 3) | (((v >> 5) & 0x1Fu) << 11) | (((v >> 10) & 0x1Fu) << 19) |
                                        ((v & 0x8000u) ? 0x80000000u : 0u);
                                up.pixels[static_cast<size_t>(y) * up.w + x] = v;
                            }
                        f.cmds.push_back({CmdType::RtUpload, static_cast<uint32_t>(f.rtUploads.size())});
                        f.rtUploads.push_back(std::move(up));
                        ++it;
                    }
                    else if (const uint32_t inside = exactUploadOverlap() ? blocksInTarget(it->first, it->second, uploadBlocks()) : ~0u;
                             inside == 0u || (inside <= kSmallPatchBlocks && patchTarget(it->first, it->second, uploadBlocks())))
                    {
                        ++it; // [sa] no block the upload wrote is in the target, or the few that are were copied into it
                    }
                    else if (patchTargets() && patchTarget(it->first, it->second, uploadBlocks()))
                    {
                        ++it; // [gta-recomp] the written blocks were copied into the target
                    }
                    else
                    {
                        static int logged = 0; // [gta-recomp] which uploads drop render targets (evening black frames)
                        if (logged < 200 && logDrops())
                        {
                            ++logged;
                            std::fprintf(stderr,
                                         "[gs-hw] upload dbp=%u dbw=%u psm=%u %ux%u at %u,%u (pages %u-%u) drops rt fbp=%u fbw=%u rows=%u "
                                         "(pages %u-%u)\n",
                                         t.bitbltbuf.dbp, t.bitbltbuf.dbw, t.bitbltbuf.dpsm, t.trxreg.rrw, t.trxreg.rrh, t.trxpos.dsax,
                                         t.trxpos.dsay, first, last, it->first, it->second.fbw, it->second.pageRows, rtFirst, rtLast);
                        }
                        f.cmds.push_back({CmdType::RtDrop, static_cast<uint32_t>(f.rtDrops.size())});
                        f.rtDrops.push_back(it->first);
                        it = m_rts.erase(it);
                        ++m_rtVersion;
                    }
                }
                else
                {
                    ++it;
                }
            }
        }

        // ---- state --------------------------------------------------------------------------------------------
        struct RtInfo
        {
            uint32_t fbw = 1, psm = 0, pageRows = 1;
            uint32_t recentRows = 0; // [gta-recomp] rows drawn since the last trim (shrinkTargets)
        };

        // [gta-recomp] A target grows to the tallest draw ever made into it (VCS clears all of VRAM through FBP 0 at
        // boot: 1472 lines); every 300 frames trim each target to what was drawn in that time, so it stops claiming
        // pages other data lives in (an upload there would drop or rewrite it for nothing).
        void shrinkTargets()
        {
            if (m_frameIndex % 300u != 0u)
                return;
            for (auto &[fbp, rt] : m_rts)
            {
                if (rt.recentRows && rt.recentRows < rt.pageRows)
                {
                    if (logDrops())
                        std::fprintf(stderr, "[gs-hw] rt fbp=%u trimmed %u -> %u page rows\n", fbp, rt.pageRows, rt.recentRows);
                    rt.pageRows = rt.recentRows;
                    ++m_texStateVersion;
                    ++m_rtVersion;
                }
                rt.recentRows = 0;
            }
        }

        // [gta-recomp] Block (8x8 / 16x8 pixels) position inside a page for each of its 32 blocks, per format; false for
        // formats GSMem::RectBlocks does not know.
        bool blockLayout(uint32_t psm, std::array<std::pair<uint8_t, uint8_t>, 32> &where, uint32_t &bw, uint32_t &bh)
        {
            uint32_t pw, ph;
            pageSize(psm, pw, ph);
            bw = pw / 8u;
            bh = ph / 4u;
            if (psm == GS_PSM_CT16 || psm == GS_PSM_CT16S)
            {
                bw = 16u;
                bh = 8u;
            }
            if (pw / bw * (ph / bh) != 32u)
                return false;
            std::vector<uint16_t> touched;
            for (uint32_t by = 0; by < ph / bh; ++by)
                for (uint32_t bx = 0; bx < pw / bw; ++bx)
                {
                    touched.clear();
                    if (!GSMem::RectBlocks(psm, 0u, pw / 64u, bx * bw, by * bh, bw, bh, touched, nullptr) || touched.size() != 1u ||
                        touched[0] >= 32u)
                        return false;
                    where[touched[0]] = {static_cast<uint8_t>(bx), static_cast<uint8_t>(by)};
                }
            return true;
        }

        // [gta-recomp] PS2X_HW_PATCH_TARGETS=1 turns patchTarget on. Off by default: VCS streams textures into the VRAM
        // around its bloom buffer (FBP 420) every frame - ~6000 small uploads a second - and patching each one costs
        // more than the game frame (3 fps). Doing it right needs lazy patching (dirty blocks resolved only when the
        // target is read); until then overlapped targets are dropped as before.
        static bool patchTargets()
        {
            static const bool on = [] {
                const char *e = std::getenv("PS2X_HW_PATCH_TARGETS");
                return e && *e && *e != '0';
            }();
            return on;
        }

        // [sa] The page range of an upload (pageRange) is conservative: a buffer that does not start on a page boundary
        // is taken to reach one page further. SA uploads an 8x3 CT32 rectangle at block 14332 (page 447, block 28) every
        // ~10 frames; its range 447-448 touched the reflection map at FBP 448 (the shiny floors of interiors, drawn
        // into 512x256 at FBP 448 and laid under the frame), and the whole target was dropped: that frame showed the
        // floor without its reflection (a flicker that came back every ~10 frames, at any frame rate, scale or MSAA).
        // The blocks the upload really wrote decide now: none inside the target, the target stays; a few (up to
        // kSmallPatchBlocks) are copied into it as the GS would have written them. SA_RT_DROP_EXACT=0: the page range
        // alone, as before.
        static bool exactUploadOverlap()
        {
            static const bool on = [] {
                const char *e = std::getenv("SA_RT_DROP_EXACT");
                return !(e && e[0] == '0');
            }();
            return on;
        }

        static uint32_t blocksInTarget(uint32_t fbp, const RtInfo &rt, const std::vector<uint16_t> &written)
        {
            const uint32_t firstBlock = fbp * 32u, lastBlock = (fbp + rt.pageRows * rt.fbw) * 32u;
            uint32_t n = 0;
            for (uint16_t b : written)
                if (b >= firstBlock && b < lastBlock)
                    ++n;
            return n;
        }
        // [sa] up to this many written blocks inside a target are copied into it (patchTarget) instead of dropping it:
        // the same 8x3 upload sometimes starts on the page boundary (block 14336, the reflection map's first block)
        static constexpr uint32_t kSmallPatchBlocks = 8u;

        // [gta-recomp] An upload that overlaps a render target at another base: copy just the blocks it wrote into the
        // target (as the GS would - the rest of the target keeps what was drawn), read back from CPU VRAM in the
        // target's own layout. VCS puts a CLUT inside its bloom buffer and a texture in the Z-buffer area each frame;
        // dropping the whole target there lost the picture. False when the format is not supported (then drop).
        bool patchTarget(uint32_t fbp, const RtInfo &rt, const std::vector<uint16_t> &written)
        {
            std::array<std::pair<uint8_t, uint8_t>, 32> where{};
            uint32_t bw = 0, bh = 0, pw = 0, ph = 0;
            if (!blockLayout(rt.psm, where, bw, bh))
                return false;
            pageSize(rt.psm, pw, ph);
            const uint32_t firstBlock = fbp * 32u, lastBlock = (fbp + rt.pageRows * rt.fbw) * 32u;
            std::vector<uint32_t> perPage(rt.pageRows * rt.fbw, 0u); // bitmask of written blocks per target page
            uint32_t count = 0;
            for (uint16_t b : written)
                if (b >= firstBlock && b < lastBlock)
                {
                    perPage[(b - firstBlock) / 32u] |= 1u << ((b - firstBlock) % 32u);
                    ++count;
                }
            if (!count)
                return true;
            // Large overwrites (VCS: a 512x512 texture into the Z-buffer area every frame, seen through the Z-clear view
            // FBP 280) are dropped as before: reading them back per pixel cost ~200 ms a frame, and a target mostly
            // overwritten has little worth keeping. Small ones (a CLUT inside the bloom buffer) are patched.
            if (count > 256u)
                return false;
            static uint64_t patches = 0, blocks = 0;
            ++patches;
            blocks += count;
            if (logDrops() && (patches & (patches - 1)) == 0) // powers of two
                std::fprintf(stderr, "[gs-hw] patched %llu uploads into targets (%llu blocks; last: fbp %u, %u blocks)\n",
                             static_cast<unsigned long long>(patches), static_cast<unsigned long long>(blocks), fbp, count);
            Frame &f = *m_frame;
            auto emit = [&](uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
                RtUpload up;
                up.fbp = fbp;
                up.fbw = rt.fbw;
                up.x = x;
                up.y = y;
                up.w = w;
                up.h = h;
                up.pixels.resize(static_cast<size_t>(w) * h);
                for (uint32_t yy = 0; yy < h; ++yy)
                    for (uint32_t xx = 0; xx < w; ++xx)
                    {
                        uint32_t v = m_cpu.ReadVram(rt.psm, fbp * 32u, rt.fbw, x + xx, y + yy);
                        if (rt.psm == GS_PSM_CT16 || rt.psm == GS_PSM_CT16S)
                            v = ((v & 0x1Fu) << 3) | (((v >> 5) & 0x1Fu) << 11) | (((v >> 10) & 0x1Fu) << 19) |
                                ((v & 0x8000u) ? 0x80000000u : 0u);
                        up.pixels[static_cast<size_t>(yy) * w + xx] = v;
                    }
                f.cmds.push_back({CmdType::RtUpload, static_cast<uint32_t>(f.rtUploads.size())});
                f.rtUploads.push_back(std::move(up));
            };
            for (uint32_t pg = 0; pg < perPage.size(); ++pg)
            {
                const uint32_t mask = perPage[pg];
                if (!mask)
                    continue;
                const uint32_t px = (pg % rt.fbw) * pw, py = (pg / rt.fbw) * ph;
                if (mask == 0xFFFFFFFFu)
                {
                    emit(px, py, pw, ph);
                    continue;
                }
                for (uint32_t k = 0; k < 32u; ++k)
                    if (mask & (1u << k))
                        emit(px + where[k].first * bw, py + where[k].second * bh, bw, bh);
            }
            return true;
        }
        static constexpr uint32_t kPages = 512u; // 4 MiB / 8 KiB
        // [sa] SA_TEX_CAP=<n>: cap of the host texture cache (default 3000, the old constant)
        static size_t texCap()
        {
            static const size_t cap = [] {
                const char *e = std::getenv("SA_TEX_CAP");
                const long v = e && *e ? std::atol(e) : 0;
                return v >= 64 ? static_cast<size_t>(v) : size_t(3000);
            }();
            return cap;
        }
        static constexpr size_t kMaxMeshes = 12000u; // [gta-recomp] native draws' vertex data (~3-10 KB each)
        // [sa] SA_TEX_CAP_MB / SA_MESH_CAP_MB: caps in bytes next to the counts above (0 = none, the default: the counts only).
        // A texture is counted at its decoded RGBA size (+1/4 with the mip chain); a mesh at its vertex bytes rounded up to
        // 16 KB (what a Metal buffer takes: the GPU memory of 12000 small meshes is ~190 MB, not the 40 MB of their bytes).
        // For memory-limited devices (phones: ~1 GB of footprint in a long drive, docs/DEBUGGING.md "Memory").
        static uint64_t capBytesFromEnv(const char *name, uint64_t fallback = 0)
        {
            const char *e = std::getenv(name);
            if (!e || !*e)
                return fallback; // [sa] not set: the platform's default (none on a desktop)
            const long v = std::atol(e);
            return v >= 16 ? uint64_t(v) << 20 : 0u; // set: 0 / small = off
        }
        static uint64_t texCapBytes()
        {
            static const uint64_t cap = capBytesFromEnv("SA_TEX_CAP_MB", g_defTexCap.load()); // [sa] phones: the platform's default
            return cap;
        }
        static uint64_t meshCapBytes()
        {
            static const uint64_t cap = capBytesFromEnv("SA_MESH_CAP_MB", g_defMeshCap.load());
            return cap;
        }
        static uint32_t meshCost(size_t bytes) { return static_cast<uint32_t>((bytes + 16383u) & ~size_t(16383u)); }
        std::unordered_map<uint64_t, uint32_t> m_texBytesOf, m_meshBytesOf; // only with the byte caps on
        uint64_t m_texBytesTotal = 0, m_meshBytesTotal = 0;

        uint32_t m_scale;
        bool m_nativeFrame = false; // [gta-recomp] GSHwOptions::nativeFrame
        uint32_t m_msaa = 1, m_anisotropy = 0; // [gta-recomp] GSHwOptions (m_anisotropy: the GS stage's)
        // [gta-recomp] the options changed while playing (gsHwSetInternalScale ...): the generation each side took last;
        // m_scale, m_nativeFrame, m_msaa and m_anisoMain are the main thread's, m_anisotropy the GS stage's
        uint32_t m_liveGenMain = 0, m_liveGenGs = 0;
        uint32_t m_anisoMain = 0;
        uint64_t m_glyphGeneration = 0;        // [gta-recomp] the glyph atlas the executor has (gsHwSetGlyphAtlas)
        std::unordered_map<uint64_t, uint64_t> m_hostTexHave; // [sa] host texture key -> generation the executor has
        std::atomic<rhi::Device *> m_earlyDevice{nullptr}; // [gta-recomp] makeTextureEarly: set by the main thread
        std::atomic<rhi::Device *> m_hostEarlyDevice{nullptr}; // [sa] makeHostTextureEarly: set by the main thread
        std::mutex m_makeMutex;                             // [gta-recomp] makeTextureEarly's helper threads
        std::condition_variable m_makeCv;
        std::deque<std::shared_ptr<EarlyTexture>> m_makeQueue;
        std::vector<std::thread> m_makers;
        bool m_makeStop = false;
        GSCpuBackend m_cpu;
        GSTransferCommand m_transfer{};
        std::unique_ptr<Frame> m_frame;
        uint64_t m_frameIndex = 0;
        uint32_t m_pageGen[kPages]{};
        struct UploadRecord // [gta-recomp] last whole-transfer upload per destination (see UploadImage)
        {
            uint64_t hash = 0;
            uint32_t first = 0;
            std::vector<uint32_t> gens;
        };
        std::unordered_map<uint64_t, UploadRecord> m_uploads;
        struct UploadInfo // [gta-recomp] last whole upload per base pointer (content-keyed textures)
        {
            uint64_t hash = 0;
            uint32_t dbw = 0, dpsm = 0, x = 0, y = 0, w = 0, h = 0, first = 0;
            uint32_t raster = 0; // [gta-recomp] the game's raster it sent (RAM address), 0 unknown
            std::vector<uint32_t> gens;
            std::vector<uint16_t> blocks;    // [gta-recomp][lcs] blocks written (sorted), with gsHwSetBlockContentKeys
            std::vector<uint32_t> blockGens; // [gta-recomp][lcs] their generations right after the upload
        };
        uint32_t m_blockGen[16384]{};             // [gta-recomp][lcs] per-block generations (gsHwSetBlockContentKeys)
        std::vector<uint16_t> m_lastUploadBlocks; // [gta-recomp][lcs] the last upload's blocks (touchTransferDest -> UploadImage)
        // [gta-recomp][lcs] m_pendingByRect's map: open addressing (linear probing, a power-of-two table at most half full)
        // with unordered_map's find / insert / size / clear - LCS asks it ~6,000 times a frame (once per upload), where
        // the node map's division and pointer chase were ~3% of the GS stage. Key 0 is the empty slot (never stored:
        // deferUpload only stores a non-zero rectKey). PS2X_HW_FLAT_MAPS=0: the unordered_map, as before.
        struct RectMap
        {
            static constexpr size_t kSlots = 16384u; // > 2 x the 4096 + 1 entries deferUpload keeps
            std::vector<std::pair<uint64_t, uint64_t>> slots = std::vector<std::pair<uint64_t, uint64_t>>(kSlots);
            size_t count = 0;
            std::unordered_map<uint64_t, uint64_t> node;
            const bool flat = flatMapsEnabled();

            static size_t slotOf(uint64_t key) { return static_cast<size_t>((key * 0x9E3779B97F4A7C15ull) >> 50) & (kSlots - 1u); }
            const uint64_t *find(uint64_t key) const
            {
                if (!flat)
                {
                    const auto it = node.find(key);
                    return it == node.end() ? nullptr : &it->second;
                }
                if (key == 0u)
                    return nullptr;
                for (size_t i = slotOf(key);; i = (i + 1u) & (kSlots - 1u))
                {
                    if (slots[i].first == key)
                        return &slots[i].second;
                    if (slots[i].first == 0u)
                        return nullptr;
                }
            }
            void set(uint64_t key, uint64_t value) // key != 0
            {
                if (!flat)
                {
                    node[key] = value;
                    return;
                }
                for (size_t i = slotOf(key);; i = (i + 1u) & (kSlots - 1u))
                {
                    if (slots[i].first == key)
                    {
                        slots[i].second = value;
                        return;
                    }
                    if (slots[i].first == 0u)
                    {
                        slots[i] = {key, value};
                        ++count;
                        return;
                    }
                }
            }
            size_t size() const { return flat ? count : node.size(); }
            void clear()
            {
                if (!flat)
                {
                    node.clear();
                    return;
                }
                std::fill(slots.begin(), slots.end(), std::pair<uint64_t, uint64_t>{});
                count = 0;
            }
        };
        RectMap m_pendingByRect; // [gta-recomp][lcs] deferUpload: rectangle -> latest queued id
        bool m_lastUploadBlocksReady = false;     // [gta-recomp][lcs] deferUpload filled m_lastUploadBlocks for this upload
        std::vector<uint16_t> m_scratchTexBlocks; // [gta-recomp][lcs] a texture's blocks (bindTextureUncached)
        std::unordered_map<uint64_t, std::vector<uint16_t>> m_texBlocksByLayout; // [gta-recomp][lcs] texBlocksFromUpload
        uint64_t m_blockKeyed = 0;                // [gta-recomp][lcs] textures keyed by their blocks' upload (PS2X_HW_UPSTATS)
        uint64_t m_texNamed = 0, m_texUnnamed = 0; // [gta-recomp] textures made, by whether their raster is known
        uint64_t m_bindCalls = 0, m_bindRepeats = 0, m_bindLookups = 0, m_bindLookupHits = 0; // [gta-recomp] PS2X_HW_UPSTATS
        // [gta-recomp][lcs] the last whole upload per base pointer: indexed by the base (BITBLTBUF.DBP / TEX0.TBP0 are 14-bit
        // block numbers) instead of an unordered_map - looked up / written once per upload (~6,000 a frame in LCS, ~2% of
        // the GS stage). Same find / [] semantics; a base past 14 bits (never) goes to the map. PS2X_HW_FLAT_MAPS=0: the
        // map alone, as before.
        struct UploadAtTable
        {
            static constexpr uint32_t kBases = 16384u;
            std::vector<UploadInfo> byBase;
            std::vector<uint8_t> present;
            std::unordered_map<uint32_t, UploadInfo> other;
            const bool flat = flatMapsEnabled();

            UploadInfo &operator[](uint32_t base)
            {
                if (!flat || base >= kBases)
                    return other[base];
                if (byBase.empty())
                {
                    byBase.resize(kBases);
                    present.assign(kBases, 0u);
                }
                present[base] = 1u;
                return byBase[base];
            }
            const UploadInfo *find(uint32_t base) const
            {
                if (!flat || base >= kBases)
                {
                    const auto it = other.find(base);
                    return it == other.end() ? nullptr : &it->second;
                }
                return !present.empty() && present[base] ? &byBase[base] : nullptr;
            }
            std::size_t size() const // [gta-recomp] entries (PS2X_HW_UPSTATS cache line)
            {
                std::size_t n = other.size();
                for (uint8_t b : present)
                    n += b;
                return n;
            }
        };
        UploadAtTable m_uploadAt;
        UploadAtTable m_uploadAtOrigin; // [sa] the upload at a base's origin when a later one at another position replaced it
        static bool texKeyAnyAddress() // [sa] SA_TEXKEY_ANYADDR=0: content-keyed textures keyed with their VRAM address (before)
        {
            static const bool on = [] {
                const char *e = std::getenv("SA_TEXKEY_ANYADDR");
                return !(e && e[0] == '0');
            }();
            return on;
        }
        static bool originUploads()     // [sa] SA_TEXKEY_ORIGIN=0: textures keyed only by the latest upload at their base (before)
        {
            static const bool on = [] {
                const char *e = std::getenv("SA_TEXKEY_ORIGIN");
                return !(e && e[0] == '0');
            }();
            return on;
        }
        uint64_t m_skippedUploads = 0;
        std::unordered_map<uint64_t, uint64_t> m_texLru;  // key -> last frame used
        // [gta-recomp] native draws' meshes: key -> last frame used ([lcs] FlatMap64; PS2X_HW_FLAT_MAPS=0: unordered_map)
        struct MeshLru
        {
            const bool flat = flatMapsEnabled();
            FlatMap64 fm;
            std::unordered_map<uint64_t, uint64_t> node;
            uint64_t *find(uint64_t key)
            {
                if (flat)
                    return fm.find(key);
                const auto it = node.find(key);
                return it == node.end() ? nullptr : &it->second;
            }
            uint64_t &operator[](uint64_t key) { return flat ? fm[key] : node[key]; }
            void erase(uint64_t key) { flat ? fm.erase(key) : static_cast<void>(node.erase(key)); }
            size_t size() const { return flat ? fm.size() : node.size(); }
            std::vector<std::pair<uint64_t, uint64_t>> entries() const
            {
                std::vector<std::pair<uint64_t, uint64_t>> out;
                out.reserve(size());
                if (flat)
                    fm.forEach([&](uint64_t k, uint64_t v) { out.emplace_back(k, v); });
                else
                    out.assign(node.begin(), node.end());
                return out;
            }
        };
        MeshLru m_meshLru;
        static constexpr uint64_t kWorldMeshFlag = 1ull << 63; // [sa] m_meshLru value: the submitter owns this world mesh (SA_WORLD_MESH_HINT)
        size_t m_worldMeshCount = 0;                           // [sa] meshes in m_meshLru with that flag
        std::unordered_map<uint32_t, RtInfo> m_rts;       // fbp -> extent (game thread's view)
        struct TexBindInput // [gta-recomp] bindTexture cache (see there)
        {
            uint64_t version;
            uint32_t tbp0, cbp;
            uint16_t w, h;
            uint8_t tbw, psm, cpsm, csm, csa, ta0, ta1, aem;
        };
        uint64_t m_texStateVersion = 1;
        TexBindInput m_bindIn{};
        HwState m_bindOut{};
        bool m_bindResult = false, m_bindCacheValid = false;
        uint64_t m_bindTouchedFrame = 0;
        // [sa] texture replacement (bindTexture): the table taken at its last change, the match of the bind in progress
        std::shared_ptr<const GSHwTexReplaceTable> m_replTable;
        uint64_t m_texReplGen = 0, m_replVersion = 0, m_replChangesSeen = ~0ull;
        bool m_replOn = false, m_probeOn = false;
        const GSHwTexReplacement *m_bindRepl = nullptr, *m_bindOutRepl = nullptr, *m_uncachedRepl = nullptr;
        bool m_bindKeyed = false, m_bindOutKeyed = false, m_uncachedKeyed = false;
        uint64_t m_probeBinds[2] = {0, 0}; // content-keyed, other (flushed at endFrame)
        std::unordered_set<uint32_t> m_replRequested;     // ids asked for since the table changed
        std::unordered_map<uint64_t, bool> m_replReady;   // host key -> registered (and handed over); cleared on any change
        std::unordered_map<uint32_t, uint64_t> m_replHits; // binds per id this frame (flushed at endFrame)
        struct BindMemo // [gta-recomp] bindTexture's second level
        {
            TexBindInput in{};
            const GSHwTexReplacement *repl = nullptr; // [sa]
            bool keyed = false;                       // [sa] content-keyed (the probe's counts)
            uint64_t deps = 0, texKey = 0, touchedFrame = 0;
            uint32_t rtFbp = 0;
            uint16_t rtOx = 0, rtOy = 0;
            uint8_t texIsRt = 0;
            bool result = false, valid = false;
        };
        static constexpr size_t kBindMemoSize = 4096;
        std::vector<BindMemo> m_bindMemo = std::vector<BindMemo>(kBindMemoSize);
        uint64_t m_rtVersion = 1;    // [gta-recomp] the render targets (m_rts) changed: bindTexture's memo
        uint64_t m_texEvictedTotal = 0;
        uint64_t m_texEvictions = 0; // [gta-recomp] evictTextures ran: bindTexture's memo
        uint64_t m_bindMemoHits = 0;
        std::deque<PendingUpload> m_pendingUploads;       // [gta-recomp] lazy uploads, in submission order
        uint64_t m_pendingFrontId = 0;                    // id of m_pendingUploads.front()
        std::vector<uint16_t> m_blockPending = std::vector<uint16_t>(kBlocks, 0u); // queued uploads touching each block
        std::vector<std::vector<uint64_t>> m_blockWriters = std::vector<std::vector<uint64_t>>(kBlocks); // their ids
        // ids of every queued upload touching each block, also after a later one overwrote it completely (m_blockWriters
        // forgets those) - materializeBlocks' index; ids of uploads no longer queued are pruned when met
        std::vector<std::vector<uint64_t>> m_blockUploads = std::vector<std::vector<uint64_t>>(kBlocks);
        std::vector<uint16_t> m_scratchWork;
        std::vector<size_t> m_scratchTakeList;
        std::vector<uint16_t> m_scratchTouched, m_scratchFull, m_scratchRead;
        std::vector<uint32_t> m_wantStamp = std::vector<uint32_t>(kBlocks, 0u);
        uint32_t m_wantGeneration = 0;
        std::vector<uint8_t> m_scratchTake;
        size_t m_pendingBytes = 0;
        uint64_t m_lazyDeferred = 0, m_lazyWritten = 0, m_lazyDropped = 0;
        uint64_t m_clutFromUpload = 0, m_clutVerifySame = 0, m_clutVerifyDiffer = 0; // [gta-recomp] loadClutFromQueuedUpload
        uint64_t m_decodeFromUpload = 0, m_decodeVerifySame = 0, m_decodeVerifyDiffer = 0; // [gta-recomp] decodeFromQueuedUpload
        uint64_t m_decodeCrossFormat = 0, m_decodeFromVram = 0, m_decodeFast = 0;
        std::vector<int32_t> m_scratchPixelAt; // decodeFromQueuedUpload: upload pixel index by VRAM address
        uint64_t m_lazyWhy[4]{}; // what forced queued uploads out: clut load, texture decode, direct upload, other
        std::unordered_map<uint32_t, DepthInfo> m_depthBufs; // zbp -> format / width

        std::mutex m_queueMutex;
        std::condition_variable m_queueCv;
        std::deque<std::unique_ptr<Frame>> m_queue;
        std::vector<std::unique_ptr<Frame>> m_freeFrames; // executed frames for reuse (m_queueMutex)

        int64_t m_pendingStampNs = 0, m_pendingStartNs = 0; // [sa] setFrameStamp (GS stage thread)

        // [sa] Frame interpolation (gsHwSetFrameInterpolation), main thread. Per native draw of a frame: what matches it in
        // the next frame (vertex positions' hash + texture + size + blend = strict; without the positions = loose, for
        // skinned peds whose vertices change every frame), its screen position (the vertices' centre through its matrix)
        // and its interpolated constants.
        using InterpEntry = interppair::Entry; // interp_pair.h
        std::vector<InterpEntry> m_heldEntries, m_curEntries; // the held frame's / the arriving frame's
        std::vector<NativePrev> m_heldPrev;                   // the held frame's native draws: from where (ExecInterp)
        interppair::Scratch m_pairScratch;
        interppair::Result m_pairResult;
        interppair::Scratch m_verifyScratch; // SA_INTERP_VERIFY=1: the pairing as it was, on the same frames, to compare
        interppair::Result m_verifyResult;
        std::vector<float> m_shifts;
        std::unique_ptr<Frame> m_held;      // the newest executed frame, drawn again at higher alphas
        // [sa] CAMSTRAFE gsHwLastBatchBlank: the display of the last executed batch
        bool m_haveLastShown = false, m_lastShownFromRt = false;
        uint32_t m_lastShownDisp[5] = {};
        uint64_t m_lastShownRegs[15] = {};
        bool m_haveEntries = false, m_interpActive = false, m_interpWasOn = false;
        bool m_mvCut = true, m_mvHaveCam = false; // [sa] motion vectors: the last prepareInterp's cut / camera motion (motionInterp)
        float m_mvCamInv[16] = {};
        float m_lastAlpha = 1.0f;
        int64_t m_prevStampNs = 0, m_curStampNs = 0, m_arrivalNs = 0, m_interpD = 0;
        int64_t m_lastCallNs = 0, m_hostPeriodNs = 0;

        static uint64_t mixKey(uint64_t h, uint64_t v)
        {
            h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
            return h * 0xff51afd7ed558ccdull;
        }

        void describeNative(const Frame &f, std::vector<InterpEntry> &out)
        {
            out.resize(f.nativeDraws.size());
            for (size_t i = 0; i < f.nativeDraws.size(); ++i)
            {
                const NativeDrawCmd &n = f.nativeDraws[i];
                InterpEntry &e = out[i];
                e = InterpEntry{};
                if (n.kind != GSNativeDraw::VcsWorld)
                    continue;
                std::memcpy(e.c, n.constants, 16 * sizeof(float));
                std::memcpy(e.c + 16, n.constants + 44, 16 * sizeof(float));
                const uint32_t stride = 32u;
                uint64_t h = 1469598103934665603ull;
                float cx = 0.0f, cy = 0.0f, cz = 0.0f;
                int samples = 0;
                if (n.worldMesh) // [sa] the hook put a sample centre of the batch in constants 96..98
                {
                    cx = n.constants[96], cy = n.constants[97], cz = n.constants[98];
                    samples = 1;
                }
                else if (n.transient)
                {
                    const size_t end = size_t(n.transientOffset) + size_t(n.drawCount) * stride;
                    if (!n.drawCount || end > f.nativeBytes.size())
                        continue;
                    // up to 64 vertices spread over the draw (with its size and texture in the key that is enough)
                    const uint32_t every = std::max(1u, n.drawCount / 64u);
                    const uint8_t *base = f.nativeBytes.data() + n.transientOffset;
                    for (uint32_t k = 0; k < n.drawCount; k += every)
                    {
                        const uint8_t *v = base + size_t(k) * stride;
                        uint32_t w[3];
                        std::memcpy(w, v, 12);
                        h = (h ^ w[0]) * 1099511628211ull;
                        h = (h ^ w[1]) * 1099511628211ull;
                        h = (h ^ w[2]) * 1099511628211ull;
                    }
                    const uint32_t step = std::max(1u, n.drawCount / 16u);
                    for (uint32_t k = 0; k < n.drawCount; k += step)
                    {
                        float p[3];
                        std::memcpy(p, f.nativeBytes.data() + n.transientOffset + size_t(k) * stride, 12);
                        cx += p[0], cy += p[1], cz += p[2];
                        ++samples;
                    }
                }
                else
                    h = n.meshKey; // no positions at hand: the mesh's centre unknown, its origin used
                if (samples)
                    cx /= samples, cy /= samples, cz /= samples;
                const float *k = n.constants;
                const float X = k[0] * cx + k[4] * cy + k[8] * cz + k[12];
                const float Y = k[1] * cx + k[5] * cy + k[9] * cz + k[13];
                const float W = k[3] * cx + k[7] * cy + k[11] * cz + k[15];
                if (!(W > 0.05f) || !std::isfinite(X) || !std::isfinite(Y))
                    continue; // behind the camera (a clipped draw): not interpolated
                e.sx = X / W, e.sy = Y / W, e.w = W;
                // not the target: the game draws into its two frame buffers in turn. With the batch's identity from the
                // submitter (meshKey of a transient draw: its input before culling / skinning) the drawn vertices may
                // differ (back faces culled as the camera turns, skinned peds); no loose match then (it could pair two
                // objects with the same texture). Not the texture key: the same texture gets another key when it is
                // sent again (it changed from frame to frame while the camera moved); a batch's passes (an env map
                // over the body) share the object's matrix, so pairing one with the other is harmless
                const uint64_t flags = n.s.tme | (uint64_t(n.s.abe) << 8) | (uint64_t(n.s.zte) << 16);
                if ((n.transient || n.worldMesh) && n.meshKey)
                    e.loose = e.strict = mixKey(flags, n.meshKey);
                else
                {
                    const uint64_t base = mixKey(mixKey(n.s.texKey, n.drawCount), flags);
                    e.loose = base;
                    e.strict = mixKey(base, h);
                }
                e.valid = true;
                e.cls = n.transient || n.worldMesh ? 1 : 0;
            }
        }

        // [sa] Pairing by the camera's own motion (interp_pair.h): a static object's matrix is M = VP * W, so between two frames
        // M_cur = D * M_prev with the SAME D for every static object; D from the draws that are unique in both frames tells the
        // copies of one mesh (road pieces, fences, palms) apart exactly. SA_INTERP_MATCH=0 = the nearest on screen only.

        // The arriving frame f against the held one: from where each native draw is drawn, whether this is a cut, the
        // interval the interpolation spans
        // [sa] a frame with no commands, draws, clears or uploads (the game drew nothing in this VBlank)
        static bool frameDrewNothing(const Frame &fr)
        {
            return fr.cmds.empty() && fr.draws.empty() && fr.nativeDraws.empty() && fr.clears.empty() && fr.depthFills.empty() &&
                   fr.rtUploads.empty() && fr.rtDrops.empty() && fr.textures.empty() && fr.cpuDisplay.empty();
        }
        void prepareInterp(Frame &f, int64_t nowNs)
        {
            static const float maxPx = [] { const char *e = std::getenv("SA_INTERP_MAX_PX"); return e && *e ? float(std::atof(e)) : 128.0f; }();
            static const float maxDw = [] { const char *e = std::getenv("SA_INTERP_MAX_DW"); return e && *e ? float(std::atof(e)) : 15.0f; }();
            static const float cutPx = [] { const char *e = std::getenv("SA_INTERP_CUT_PX"); return e && *e ? float(std::atof(e)) : 80.0f; }();
            const int64_t t0 = steadyNs();
            const bool fast = interpFastOn();
            const interppair::KeyVec *keys = nullptr;
            if (fast && f.interpDescribed)
            { // made on the GS stage thread when the frame was finished
                m_curEntries.swap(f.interpEntries);
                keys = &f.interpKeys;
                f.interpDescribed = false;
            }
            else
                describeNative(f, m_curEntries);
            const int64_t tDescribed = steadyNs();
            {   // SA_INTERP_DUMP=<file>: the first SA_INTERP_DUMP_MAX (120) frames' draw descriptions, raw (u32 count, count x interppair::Entry):
                // tools/interp_pair_check.py replays them through the pairing (a real scene as the test and the benchmark)
                static FILE *dump = [] { const char *e = std::getenv("SA_INTERP_DUMP"); return e && *e ? std::fopen(e, "wb") : nullptr; }();
                static const unsigned dumpMax = [] { const char *e = std::getenv("SA_INTERP_DUMP_MAX"); return e && *e ? unsigned(std::atoi(e)) : 120u; }();
                static unsigned dumped = 0;
                if (dump && dumped < dumpMax && !m_curEntries.empty())
                {
                    const uint32_t n = static_cast<uint32_t>(m_curEntries.size());
                    std::fwrite(&n, 4, 1, dump);
                    std::fwrite(m_curEntries.data(), sizeof(InterpEntry), n, dump);
                    std::fflush(dump);
                    ++dumped;
                }
            }
            m_heldPrev.assign(f.nativeDraws.size(), NativePrev{});
            static const bool useDelta = [] { const char *e = std::getenv("SA_INTERP_MATCH"); return !(e && e[0] == '0'); }();
            interppair::Params prm;
            static const bool detail = [] { const char *e = std::getenv("SA_INTERP_LOG"); return e && e[0] == '2'; }();
            static const double fitEnv = [] { const char *e = std::getenv("SA_INTERP_FIT"); return e && *e ? std::atof(e) : 2e-4; }();
            static const double fbEnv = [] { const char *e = std::getenv("SA_INTERP_FALLBACK_ERR"); return e && *e ? std::atof(e) : 5e-2; }();
            prm.maxPx = maxPx, prm.maxDw = maxDw, prm.useDelta = useDelta, prm.detailStats = detail, prm.fit = fitEnv, prm.fallbackErr = fbEnv;
            prm.fast = fast;
            interppair::Stats ps;
            const int64_t tPair0 = steadyNs();
            interppair::pairDraws(m_heldEntries, m_curEntries, m_haveEntries, prm, m_pairScratch, m_pairResult, ps, keys);
            const int64_t tPair1 = steadyNs();
            static const bool verifyOld = [] { const char *e = std::getenv("SA_INTERP_VERIFY"); return e && e[0] == '1'; }();
            if (verifyOld && fast)
            { // the pairing as it was (no cached keys, searches) on the same two frames: must come out the same
                interppair::Params old = prm;
                old.fast = false;
                interppair::Stats os;
                interppair::pairDraws(m_heldEntries, m_curEntries, m_haveEntries, old, m_verifyScratch, m_verifyResult, os);
                const bool same = m_verifyResult.matchIdx == m_pairResult.matchIdx && m_verifyResult.shifts == m_pairResult.shifts &&
                                  m_verifyResult.any == m_pairResult.any && os.haveD == ps.haveD && os.strict == ps.strict && os.loose == ps.loose &&
                                  os.rejected == ps.rejected && os.verified == ps.verified && os.guarded == ps.guarded &&
                                  std::memcmp(m_verifyResult.camD, m_pairResult.camD, sizeof(m_pairResult.camD)) == 0;
                std::lock_guard<std::mutex> lock(g_interpStatsMutex);
                ++g_interpStats.verified;
                g_interpStats.verifyDiff += same ? 0u : 1u;
            }
            const std::vector<int> &matchIdx = m_pairResult.matchIdx; // SA_INTERP_LOG=2: which held draw each one was paired with
            const double *camD = m_pairResult.camD;
            const bool haveD = ps.haveD, any = m_pairResult.any;
            const uint64_t total = ps.total, strict = ps.strict, loose = ps.loose, rejected = ps.rejected, ambiguous = ps.ambiguous;
            const uint64_t dIn = ps.dIn, dUniq = ps.dUniq, verified = ps.verified, changed = ps.changed;
            const double errSum = ps.errSum, errMax = ps.errMax;
            m_shifts.swap(m_pairResult.shifts);
            for (size_t i = 0; i < matchIdx.size(); ++i)
                if (matchIdx[i] >= 0)
                {
                    m_heldPrev[i].has = true;
                    std::memcpy(m_heldPrev[i].c, m_heldEntries[size_t(matchIdx[i])].c, sizeof(m_heldPrev[i].c));
                }
            // [sa] GROUNDGAP: a static world batch (raw d806 mesh) with no previous draw - its sample centre behind the camera (the
            // ground under the car), new in view, a LOD swap - is drawn where the camera's motion puts it a frame ago, like its paired
            // neighbours; drawn as recorded it ran ahead of them and the sky showed through the seams between ground pieces at alpha < 1.
            // SA_INTERP_CAMFILL=0: as recorded (the old rule; cam_filled in `timing interp` still counts them)
            static const bool camFill = [] { const char *e = std::getenv("SA_INTERP_CAMFILL"); return !(e && e[0] == '0'); }();
            uint64_t filled = 0, filledBehind = 0;
            double camDinv[16];
            if (ps.haveD && interppair::inv4(m_pairResult.camD, camDinv))
                for (size_t i = 0; i < f.nativeDraws.size(); ++i)
                {
                    const NativeDrawCmd &n = f.nativeDraws[i];
                    if (m_heldPrev[i].has || n.kind != GSNativeDraw::VcsWorld || !n.worldMesh ||
                        !interppair::prevByCamera(camDinv, n.constants, n.constants + 44, m_heldPrev[i].c))
                        continue;
                    m_heldPrev[i].has = camFill;
                    ++filled;
                    filledBehind += i < m_curEntries.size() && !m_curEntries[i].valid;
                }
            // the time between the two frames: their game times, else their arrivals
            int64_t D = (f.stampNs > 0 && m_curStampNs > 0) ? f.stampNs - m_curStampNs : (m_arrivalNs ? nowNs - m_arrivalNs : 0);
            bool cut = !any || D <= 0 || D > 250000000ll;
            if (!cut && total >= 20 && strict * 4 < total)
                cut = true; // most of the world is new: a camera cut / another place
            if (!cut && !m_shifts.empty())
            {
                std::nth_element(m_shifts.begin(), m_shifts.begin() + m_shifts.size() / 2, m_shifts.end());
                if (m_shifts[m_shifts.size() / 2] > cutPx)
                    cut = true; // the whole picture jumped: a camera cut
            }
            // SA_INTERP_LOG=1: every 120th frame, what did not match and why the frame was a cut
            static const bool ilog = [] { const char *e = std::getenv("SA_INTERP_LOG"); return e && e[0] == '1'; }();
            static uint64_t logN = 0;
            if (ilog && (++logN % 120u) == 0u)
            {
                const float median = m_shifts.empty() ? 0.0f : m_shifts[m_shifts.size() / 2];
                std::fprintf(stderr, "[interp] native %zu valid %llu strict %llu loose %llu rejected %llu held %zu D %.2f ms cut %d (median shift %.1f px)\n",
                             f.nativeDraws.size(), (unsigned long long)total, (unsigned long long)strict, (unsigned long long)loose,
                             (unsigned long long)rejected, m_heldEntries.size(), D / 1e6, cut ? 1 : 0, median);
                int shown = 0;
                for (size_t i = 0; i < m_curEntries.size() && shown < 8; ++i)
                {
                    const InterpEntry &e = m_curEntries[i];
                    if (!e.valid || m_heldPrev[i].has)
                        continue;
                    int nearest = -1;
                    float nd = 1e9f;
                    for (size_t j = 0; j < m_heldEntries.size(); ++j)
                        if (m_heldEntries[j].valid)
                        {
                            const float d = std::hypot(e.sx - m_heldEntries[j].sx, e.sy - m_heldEntries[j].sy) + std::fabs(e.w - m_heldEntries[j].w);
                            if (d < nd)
                                nd = d, nearest = static_cast<int>(j);
                        }
                    const NativeDrawCmd &n = f.nativeDraws[i];
                    std::fprintf(stderr, "[interp]   unmatched #%zu tex %016llx n %u abe %u at %.0f,%.0f w %.1f; nearest held: %s n %s d %.1f\n", i,
                                 (unsigned long long)n.s.texKey, n.drawCount, n.s.abe, e.sx, e.sy, e.w,
                                 nearest >= 0 && m_heldEntries[nearest].loose == e.loose ? "same loose key" : "other key",
                                 nearest >= 0 && m_heldEntries[nearest].strict == e.strict ? "same strict" : "-", nd);
                    ++shown;
                }
            }
            static const bool ilog2 = [] { const char *e = std::getenv("SA_INTERP_LOG"); return e && e[0] == '2'; }();
            if (ilog2 && !cut)
            { // per frame: how many pairings disagree with the shift of their screen neighbours (px), and how many are ambiguous
                struct S { float x, y, dx, dy; };
                std::vector<S> pts;
                for (size_t i = 0; i < m_curEntries.size(); ++i)
                    if (matchIdx[i] >= 0)
                        pts.push_back({m_curEntries[i].sx, m_curEntries[i].sy, m_curEntries[i].sx - m_heldEntries[matchIdx[i]].sx,
                                       m_curEntries[i].sy - m_heldEntries[matchIdx[i]].sy});
                uint64_t bad1 = 0, bad4 = 0, bad16 = 0;
                float worst = 0.0f;
                std::vector<float> nx, ny;
                for (size_t a = 0; a < pts.size(); ++a)
                {
                    nx.clear(), ny.clear();
                    for (size_t b = 0; b < pts.size(); ++b)
                        if (b != a && std::fabs(pts[b].x - pts[a].x) < 60.0f && std::fabs(pts[b].y - pts[a].y) < 60.0f)
                            nx.push_back(pts[b].dx), ny.push_back(pts[b].dy);
                    if (nx.size() < 4)
                        continue;
                    std::nth_element(nx.begin(), nx.begin() + nx.size() / 2, nx.end());
                    std::nth_element(ny.begin(), ny.begin() + ny.size() / 2, ny.end());
                    const float dev = std::hypot(pts[a].dx - nx[nx.size() / 2], pts[a].dy - ny[ny.size() / 2]);
                    bad1 += dev > 1.0f, bad4 += dev > 4.0f, bad16 += dev > 16.0f;
                    worst = std::max(worst, dev);
                }
                std::vector<float> ms(m_shifts);
                const float med = ms.empty() ? 0.0f : (std::nth_element(ms.begin(), ms.begin() + ms.size() / 2, ms.end()), ms[ms.size() / 2]);
                std::fprintf(stderr, "[interp2] matched %zu strict %llu loose %llu ambiguous %llu | camD %d (inl %llu of uniq %llu) verified %llu changed %llu | wrongprev mean %.1f max %.1f | dev>1 %llu >4 %llu >16 %llu worst %.1f medshift %.2f D %.2f ms\n",
                             pts.size(), (unsigned long long)strict, (unsigned long long)loose, (unsigned long long)ambiguous,
                             haveD ? 1 : 0, (unsigned long long)dIn, (unsigned long long)dUniq, (unsigned long long)verified, (unsigned long long)changed,
                             changed ? errSum / double(changed) : 0.0, errMax,
                             (unsigned long long)bad1, (unsigned long long)bad4, (unsigned long long)bad16, worst, med, D / 1e6);
            }
            if (cut)
                for (NativePrev &p : m_heldPrev)
                    p.has = false;
            { // [sa] motion vectors (gsHwSetMotion): the camera's motion inverted, for the draws without a pair and the rest of the picture
                m_mvCut = cut;
                m_mvHaveCam = !cut && ps.haveD && interppair::inv4(m_pairResult.camD, camDinv);
                for (int i = 0; i < 16 && m_mvHaveCam; ++i)
                    m_mvCamInv[i] = static_cast<float>(camDinv[i]);
            }
            m_interpActive = !cut;
            m_prevStampNs = m_curStampNs;
            m_curStampNs = f.stampNs;
            m_arrivalNs = nowNs;
            m_interpD = D;
            m_heldEntries.swap(m_curEntries);
            m_haveEntries = true;
            std::lock_guard<std::mutex> lock(g_interpStatsMutex);
            g_interpStats.frames += 1;
            g_interpStats.cuts += (cut && any) ? 1u : 0u;
            g_interpStats.draws += total;
            g_interpStats.strict += strict;
            g_interpStats.loose += loose;
            g_interpStats.rejected += rejected;
            const double us = double(steadyNs() - t0) / 1000.0;
            g_interpStats.prepareUs += us;
            g_interpStats.describeUs += double(tDescribed - t0) / 1000.0;
            g_interpStats.pairUs += double(tPair1 - tPair0) / 1000.0;
            g_interpStats.prepareMaxUs = std::max(g_interpStats.prepareMaxUs, us);
            (haveD ? g_interpStats.dFrames : g_interpStats.noDFrames) += 1;
            g_interpStats.guarded += ps.guarded;
            g_interpStats.camFilled += cut ? 0u : filled, g_interpStats.camFilledBehind += cut ? 0u : filledBehind;
            g_interpStats.natRing[g_interpStats.natN % 64u] = static_cast<uint32_t>(f.nativeDraws.size());
            ++g_interpStats.natN;
            g_interpStats.natPeak = std::max<uint32_t>(g_interpStats.natPeak, static_cast<uint32_t>(f.nativeDraws.size()));
            for (int k = 0; k < 2; ++k)
            {
                g_interpStats.clsValid[k] += ps.clsValid[k], g_interpStats.clsVerified[k] += ps.clsVerified[k];
                g_interpStats.clsNearest[k] += ps.clsNearest[k], g_interpStats.clsNone[k] += ps.clsNone[k];
                for (int j = 0; j < 3; ++j)
                    g_interpStats.nearestErr[k][j] += ps.nearestErr[k][j];
            }
        }

        // [sa] motion vectors (gsHwSetMotion): what the executor needs of the pairing; `before` the alpha shown last (a replay)
        void motionInterp(ExecInterp &ip, float before) const
        {
            ip.before = before;
            ip.cut = m_mvCut;
            ip.haveCam = m_mvHaveCam;
            std::memcpy(ip.camInv, m_mvCamInv, sizeof(ip.camInv));
        }

        // the alpha for a host frame now: the newest frame is reached one host frame before the next one is due
        float interpAlpha(int64_t nowNs) const
        {
            if (!m_interpActive || m_interpD <= 0)
                return 1.0f;
            const double a = double(nowNs - m_arrivalNs + m_hostPeriodNs) / double(m_interpD);
            return static_cast<float>(std::clamp(a, 0.0, 1.0));
        }
        void noteShown(float alpha)
        {
            const int64_t shown = (m_interpActive && m_prevStampNs > 0 && m_curStampNs > 0 && alpha < 1.0f)
                                      ? m_prevStampNs + static_cast<int64_t>(double(m_curStampNs - m_prevStampNs) * alpha)
                                      : m_curStampNs;
            g_shownStampNs.store(shown, std::memory_order_relaxed);
        }
        void releaseHeld()
        {
            if (m_rhi)
            {
                m_rhi->setDeferDeletes(false);
                m_rhi->flushDeferred();
            }
            if (m_held)
            {
                std::lock_guard<std::mutex> lock(m_queueMutex);
                if (m_freeFrames.size() < 6u)
                    m_freeFrames.push_back(std::move(m_held));
                m_held.reset();
            }
            m_haveEntries = m_interpActive = false;
            m_curStampNs = m_prevStampNs = m_arrivalNs = 0;
            m_lastAlpha = 1.0f;
        }

        // main thread
        std::unique_ptr<RhiExecutor> m_rhi; // [gta-recomp] the renderer (D3D11)
        uint64_t m_executedFrames = 0;
        uint32_t m_loggedTransfers = 0, m_loggedTextures = 0;
        bool m_dumped = false;
        bool m_f12Down = false; // [gta-recomp]
        bool m_dumpPending = false; // [gta-recomp] F12 / PS2X_HW_DUMP waiting for a frame with draws
        int m_dumpBatchesLeft = 0;  // [gta-recomp] PS2X_HW_DUMP_BATCHES
        uint32_t m_3dHistory = ~0u; // [gta-recomp] showing3d: had3d of the last 32 frames, newest in bit 0
        std::atomic<bool> m_showing3d{true}; // main thread writes, the game thread's Submit reads
        std::atomic<bool> m_shownWide{true}; // [gta-recomp] the displayed picture's shape: the presented one (showing3d)
        bool m_menuShown = false;            // [gta-recomp] 4:3 because of the game's menu (decideShape)
        uint32_t m_menuRun = 0;              // [sa] menu frames over no 3D in a row (decideShape)

        // 3D or not over the last 32 frames (the game draws 3D in every other VBlank at 30 fps): 3D in 4 or more of them
        // shows 3D, none shows 2D, in between keeps the current shape (fades, loading flashes).
        // [gta-recomp] Decided per frame when it is executed, from all of it: the game's menu over no 3D (the pause menu)
        // is 4:3 at once, and the first 3D frame after it wide at once (half a second of the menu's backdrop stretched
        // on the way in and four frames of the game squashed into 4:3 on the way out before; PS2X_HW_MENU_SWITCH=0: the
        // history alone, as before).
        void decideShape(Frame &frame)
        {
            static const bool menuSwitch = [] {
                const char *e = std::getenv("PS2X_HW_MENU_SWITCH");
                return !(e && e[0] == '0');
            }();
            // [sa] the menu's switch needs three such frames in a row: one or two frames of menu primitives over no 3D
            // between 3D frames (the black box with a line of text the game draws while a teleport or an interior's
            // entry loads the scene) switched the picture to 4:3 for that frame and straight back - the shape snapping
            // to 4:3 and back. The pause menu still switches, two frames later.
            // PS2X_HW_MENU_FRAMES=1: at the first such frame, as before
            static const uint32_t menuFrames = [] {
                const char *e = std::getenv("PS2X_HW_MENU_FRAMES");
                const int v = e && *e ? std::atoi(e) : 3;
                return static_cast<uint32_t>(std::clamp(v, 1, 30));
            }();
            m_menuRun = frame.menu && !frame.had3d ? m_menuRun + 1u : 0u;
            m_3dHistory = (m_3dHistory << 1) | (frame.had3d ? 1u : 0u);
            if (menuSwitch && frame.menu && !frame.had3d && m_menuRun >= menuFrames)
            {
                m_3dHistory = 0u;
                m_menuShown = true;
            }
            else if (menuSwitch && frame.had3d && m_menuShown)
                m_3dHistory = ~0u;
            const int n = std::popcount(m_3dHistory);
            if (n >= 4)
            {
                m_showing3d = true;
                m_menuShown = false;
            }
            else if (n == 0)
                m_showing3d = false;
            frame.shown = m_showing3d.load(std::memory_order_relaxed) ? 1 : 0;
        }

    public:
        bool showing3d() const override { return m_shownWide.load(std::memory_order_relaxed); }

        // [gta-recomp] The recording side's guess whether the frame is shown wide, for the draws squeezed into the
        // buffer itself (the HUD layer's squeeze waits for decideShape): m_showing3d when the frame first asks, kept for
        // the whole frame.
        bool frameWide()
        {
            Frame &f = *m_frame;
            if (f.wide3d < 0)
                f.wide3d = m_showing3d.load(std::memory_order_relaxed) ? 1 : 0;
            return f.wide3d != 0;
        }
        std::string lastFrameInfo() const override
        {
            std::lock_guard<std::mutex> lock(m_infoMutex);
            return m_lastInfo + m_kindInfo;
        }
        mutable std::mutex m_infoMutex; // [gta-recomp] lastFrameInfo
        std::string m_lastInfo;
        std::string m_kindInfo; // [sa] what this host frame showed: a new game frame, a replay of the held one, or nothing new
    };
}

std::unique_ptr<GSHwBackendHandle> makeHwRasterBackend(const GSHwOptions &options)
{
    return std::make_unique<HwBackend>(options);
}

std::string gsHwDrawSourceReport(bool reset) // [gta-recomp]
{
    std::lock_guard<std::mutex> lock(g_drawSourcesMutex);
    return g_drawSources.report(reset);
}

void gsHwBuildMipChain(const std::vector<uint32_t> &base, uint32_t width, uint32_t height, std::vector<uint32_t> &out) // [sa]
{
    buildMipChain(base, width, height, out);
}

void gsHwUploadHashes(const uint8_t *data, uint32_t size, uint64_t &plain, uint64_t &interned) // [sa]
{
    plain = HwBackend::hashBytes(data, size);
    interned = ps2chain::chainImageHashOf(data, size);
}
