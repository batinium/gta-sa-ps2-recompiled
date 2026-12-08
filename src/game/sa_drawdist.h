// [sa] Draw distance and LOD distance control (sa_drawdist.cpp).
#pragma once

#include <cstdint>
#include <string>

class PS2Runtime;
struct R5900Context;

namespace gtasa::drawdist
{
    // Main thread, after the ELF is loaded: hooks the render list / far clip code and adds the `drawdist` control
    // command. SA_DRAWDIST=0: nothing is hooked (the game's own distances, unbounded render lists as on the PS2).
    void install(PS2Runtime &runtime);
    // F2 Image > Distance: graphics.lod_distance (SA_LOD_DIST), graphics.view_distance (SA_VIEW_DIST)
    void registerSettings();

    // Settings (percent, 100 = the game's own distances). Any thread; live from the next frame.
    //  lod: how far models are drawn and when they switch to their low-detail version (CRenderer's LOD distance scale)
    //  far: the far clip / view distance from the time cycle (and so how far the world is scanned for models)
    void setLodPercent(int percent);
    void setFarPercent(int percent);
    // Streaming guard: when the game has to drop the models behind the camera (no model left to free), the LOD scale is
    // pulled back towards 100% for a few seconds.
    void setGuard(bool on);
    // Render frames counted by the hooked ConstructRenderList (0 with SA_DRAWDIST=0)
    uint64_t frameCount();

    // Model memory: MB added to the game's streaming budget (0 = the game's own). With the game's 13.2 MB the city's
    // models do not all fit, so turning the camera drops models out of view and streams them in again (fading in).
    void setExtraModelMemory(int mb);
    void setAutoModelMemory(bool on); // graphics.model_memory_auto: raise it while streaming is memory-bound
    // One line on what the setting really gives: asked / used MB, the RAM mode's cap, the heap headroom, the auto raise (menu help, log).
    std::string modelMemoryNote();
    // [sa] The most the streaming budget (13.2 MB of the game + Model memory) may be, in MB, for the heap this run has: (heap - 13 MB the
    // game's own objects take - 24 MB kept free) / 1.04 (a streamed byte takes 1.04 bytes of heap). 0 = no cap (SA_STREAM_CAP=0, or the heap
    // is not known yet). The `limits` and `drawdist` lines and the Model memory help show it.
    double streamCapMb();
    constexpr int kMaxExtraMb = 160; // [sa] the setting's top: +160 needs the 256 MB heap (sa_limits.h)
    constexpr int kMaxExtraMb128 = 80; // [sa] +28 fits the 64 MB heap, +80 needs the 128 MB one; with 32 MB it is held at kMaxExtraMbPs2Ram
    constexpr int kMaxExtraMb64 = 28;
    constexpr int kMaxExtraMbPs2Ram = 6;

    constexpr int kMinPercent = 50;
    constexpr int kMaxPercent = 300;
    // The scene's RwCamera (guest address, 0 until the render loop set its far clip once).
    uint32_t rwCamera();
    // [sa] FREEZE: the allocators' heap lock (gp+0xA4) as the tracker sees it (SA_HEAPLOCK_TRACK): takes minus gives (0 free, > 0 taken,
    // -1 tracker off), and one line for the freeze report (last taker: ra, the allocator's caller, sp, frame, EE thread)
    int heapLockDepth();
    std::string heapLockText();
    // [sa] Entries the sorted transparent entity list holds this run (SA_ALPHA_LIST; 200 = the game's)
    int alphaListCapacity();
    // [sa] Proactively evict streamed models before an overlay load so the main heap keeps its headroom (SA_STREAM_HARD_CAP=0 off).
    // Call it first in the LoadOverlay hook: false = an eviction call was cut short by an EE checkpoint, return from the hook at
    // once (the call resumes; its return enters the hook again, and this restores LoadOverlay's registers). SA_EVICT_RESUME.
    bool ensureOverlayHeadroom(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);

    struct RenderListStats
    {
        int vis = 0, visMax = 0, visCap = 1000;
        int lod = 0, lodMax = 0, lodCap = 1000;
        int invis = 0, invisMax = 0, invisCap = 149;
        int scratch = 0, scratchMax = 0, scratchCap = 1019;
        uint32_t droppedEntities = 0, droppedLods = 0;
        bool wide = false;
    };
    RenderListStats renderListStats();
}
