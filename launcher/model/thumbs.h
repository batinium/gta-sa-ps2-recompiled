// Picture thumbnails for the Media page and Home's gallery tile. The picture's 16:9 centre is area-averaged (an exact box
// filter) to 320 x 180 and to 160 x 90, and drawn as a real image: render::image() puts the RGB pixels into the glyph
// atlas (three R8 planes) and the one shader samples them bilinearly, so every backend (Metal, Direct3D 11, Vulkan) draws
// it with no texture code of its own. The UI draws the size closest above what is on screen (160 x 90 for a 1x list row,
// 320 x 180 at 2x and for the gallery tile), so it is never shrunk more than a little (no shimmer) nor blown up much.
//
// SA_LAUNCHER_THUMB_IMAGE=0 brings back the old drawing (2026-11-28 mediathumbs): every row of the 160 x 90 picture cut
// into horizontal gradient strips. It was blurry along rows and streaky across them on real game captures (the reason
// for the image path); kept as the fallback switch only.
//
// Read on one worker thread, never on the UI's: a big screenshot (3600 x 2260) takes a moment to inflate, and the window
// must not stutter while it does. Finished thumbnails stay in a bounded LRU cache keyed by file, size and time, so scrolling
// away and back, or leaving the page and returning, shows them at once. docs/LAUNCHER.md "Media".
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <vector>

namespace launcher::thumbs
{
    // the old drawing (SA_LAUNCHER_THUMB_IMAGE=0): one strip of one row: x0..x1 in cells (0 .. cols), colours a (at x0) to
    // b (at x1), core::Color order
    struct Seg
    {
        float x0, x1;
        uint32_t a, b;
        uint16_t y;
    };

    struct Mosaic
    {
        uint64_t id = 0;         // names these pixels for render::image() (a new read gets a new id)
        int cols = 0, rows = 0;  // the small picture's size (160 x 90: the 16:9 crop of the original)
        int srcW = 0, srcH = 0;  // the picture's own size
        std::vector<uint8_t> big;   // 2 cols x 2 rows RGB bytes, top row first
        std::vector<uint8_t> small; // cols x rows RGB bytes
        std::vector<Seg> segs;   // the old strips, top row first; only with SA_LAUNCHER_THUMB_IMAGE=0
    };

    // false with SA_LAUNCHER_THUMB_IMAGE=0: thumbnails are drawn as the old gradient strips
    bool imageThumbs();

    enum class State
    {
        Pending, // asked for, not read yet: ask again next frame
        Ready,
        Failed, // not a PNG the reader takes, or gone
    };

    // The thumbnail of `file`. `stamp` tells versions of one file apart (its size, its time): a new stamp reads it again.
    // The first call queues the file. Each call says it is wanted now: `visible` ones (on screen) are read before the
    // rest (rows just off screen, asked ahead), and among those asked in the latest frame, in the order they were asked.
    State get(const std::filesystem::path &file, uint64_t stamp, std::shared_ptr<const Mosaic> &out, bool visible = true);

    // the thumbnail if it is in the cache already; never queues a read
    bool cached(const std::filesystem::path &file, uint64_t stamp, std::shared_ptr<const Mosaic> &out);

    // once per frame, before the asks: what is asked from now on outranks what was asked in earlier frames
    void newFrame();

    // true while a read is queued or running: the caller keeps the frame clock going to pick it up
    bool busy();

    // offscreen screenshots and tests: read on the caller's thread (the picture is in the very frame that asked)
    void setSynchronous(bool on);

    struct Stats
    {
        size_t entries = 0; // in the cache (ready, failed and waiting)
        size_t reads = 0;   // pictures decoded since the start
        size_t evicted = 0; // forgotten to stay within the bound
        size_t segs = 0;    // strips of the largest thumbnail so far (old drawing only)
        size_t bytes = 0;   // pixels held by the cache
    };
    Stats cacheStats();
}
