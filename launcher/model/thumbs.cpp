#include "model/thumbs.h"

#include "core/math.h"
#include "core/png.h"
#include "model/system.h"
#include "util/sa_home.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <map>
#include <mutex>
#include <string>
#include <thread>

namespace fs = std::filesystem;

namespace launcher::thumbs
{
    namespace
    {
        constexpr int kCols = 160, kRows = 90;  // the small picture (16:9); the big one is twice that each way
        constexpr size_t kMaxSegs = 3000;       // old strips per thumbnail: what the UI draws each frame (96 bytes each on the GPU)
        constexpr size_t kMaxCache = 200;       // thumbnails kept (216 KB each: about 43 MB at most); the least recently shown go first
        constexpr size_t kMaxQueue = 96;        // reads waiting: the least wanted are dropped and asked again if they come on screen

        struct Entry
        {
            State state = State::Pending;
            std::shared_ptr<const Mosaic> mosaic;
            fs::path file;
            uint64_t used = 0;  // the last time it was asked for or shown (LRU)
            uint64_t frame = 0; // the frame of the latest ask (reads go to the newest frames first)
            uint64_t seq = 0;   // the order of asks, within a frame
            bool visible = false;
        };

        // never destroyed: the detached worker may still hold the lock while the process exits
        struct Shared
        {
            std::mutex mutex;
            std::condition_variable wake;
            std::map<std::string, Entry> cache;
            std::vector<std::string> queue; // keys waiting to be read
            uint64_t tick = 0, frame = 0, seq = 0;
            bool running = false; // a job is being read
            bool started = false;
            bool sync = false;
            Stats counts;
        };
        Shared &S()
        {
            static Shared *s = new Shared;
            return *s;
        }

        // ---- the picture, reduced -------------------------------------------------------------------------------------

        // how one destination cell takes its colour along one axis: source pixels first.. first+w.size()-1, each weighed
        struct Tap
        {
            int first = 0;
            std::vector<float> w;
        };

        // n cells over the source span [off, off + span) of srcN pixels: a footprint of a pixel or more is averaged exactly
        // (box filter, partial pixels at the ends by their share); a smaller one (a small picture enlarged) is interpolated
        // between the two nearest pixel centres
        std::vector<Tap> taps(int n, int srcN, double off, double span)
        {
            std::vector<Tap> out;
            out.resize(size_t(n));
            for (int i = 0; i < n; ++i)
            {
                const double lo = off + double(i) * span / n, hi = off + double(i + 1) * span / n;
                Tap &t = out[size_t(i)];
                if (hi - lo >= 1.0)
                {
                    const int a = std::max(0, int(std::floor(lo))), b = std::min(srcN, int(std::ceil(hi)));
                    t.first = a;
                    double sum = 0;
                    for (int p = a; p < b; ++p)
                    {
                        const double w = std::min(hi, double(p + 1)) - std::max(lo, double(p));
                        t.w.push_back(float(std::max(w, 0.0)));
                        sum += std::max(w, 0.0);
                    }
                    for (float &w : t.w)
                        w = float(w / sum);
                }
                else
                {
                    const double c = (lo + hi) * 0.5 - 0.5;
                    const int p = int(std::floor(c));
                    const float f = float(c - p);
                    const int a = std::clamp(p, 0, srcN - 1), b = std::clamp(p + 1, 0, srcN - 1);
                    if (a == b)
                    {
                        t.first = a;
                        t.w = {1.0f};
                    }
                    else
                    {
                        t.first = a;
                        t.w = {1.0f - f, f};
                    }
                }
            }
            return out;
        }

        // the 16:9 centre of the picture averaged into cols x rows (RGB bytes)
        void reduce(const std::vector<uint8_t> &px, int w, int h, int cols, int rows, std::vector<uint8_t> &out)
        {
            double cw = w, ch = h, ox = 0, oy = 0;
            const double aspect = double(cols) / double(rows);
            if (cw / ch > aspect)
            {
                cw = ch * aspect;
                ox = (w - cw) / 2;
            }
            else
            {
                ch = cw / aspect;
                oy = (h - ch) / 2;
            }
            const std::vector<Tap> tx = taps(cols, w, ox, cw), ty = taps(rows, h, oy, ch);
            int y0 = h, y1 = 0;
            for (const Tap &t : ty)
            {
                y0 = std::min(y0, t.first);
                y1 = std::max(y1, t.first + int(t.w.size()));
            }
            // across first (only the rows the reduction reads), then down
            std::vector<float> mid(size_t(y1 - y0) * cols * 3);
            for (int y = y0; y < y1; ++y)
            {
                const uint8_t *row = &px[size_t(y) * size_t(w) * 4];
                float *dst = &mid[size_t(y - y0) * cols * 3];
                for (int cx = 0; cx < cols; ++cx)
                {
                    float r = 0, g = 0, b = 0;
                    const Tap &t = tx[size_t(cx)];
                    for (size_t k = 0; k < t.w.size(); ++k)
                    {
                        const uint8_t *p = row + size_t(t.first + int(k)) * 4;
                        r += t.w[k] * p[0];
                        g += t.w[k] * p[1];
                        b += t.w[k] * p[2];
                    }
                    dst[cx * 3] = r;
                    dst[cx * 3 + 1] = g;
                    dst[cx * 3 + 2] = b;
                }
            }
            out.assign(size_t(cols) * rows * 3, 0);
            for (int cy = 0; cy < rows; ++cy)
            {
                const Tap &t = ty[size_t(cy)];
                for (int cx = 0; cx < cols; ++cx)
                {
                    float r = 0, g = 0, b = 0;
                    for (size_t k = 0; k < t.w.size(); ++k)
                    {
                        const float *p = &mid[size_t(t.first + int(k) - y0) * cols * 3 + size_t(cx) * 3];
                        r += t.w[k] * p[0];
                        g += t.w[k] * p[1];
                        b += t.w[k] * p[2];
                    }
                    uint8_t *o = &out[(size_t(cy) * cols + size_t(cx)) * 3];
                    o[0] = uint8_t(std::clamp(int(r + 0.5f), 0, 255));
                    o[1] = uint8_t(std::clamp(int(g + 0.5f), 0, 255));
                    o[2] = uint8_t(std::clamp(int(b + 0.5f), 0, 255));
                }
            }
        }

        // Each row's samples (at cell centres, with the first and last colour carried out to the edges) cut into straight
        // colour runs: a run goes on while every sample inside stays within `tol` of the line between its ends.
        std::vector<Seg> strips(const std::vector<uint8_t> &rgb, int tol)
        {
            std::vector<Seg> out;
            const int n = kCols + 2; // knots: the left edge, the cell centres, the right edge
            auto pos = [](int k) { return k == 0 ? 0.0f : k == kCols + 1 ? float(kCols) : float(k) - 0.5f; };
            for (int y = 0; y < kRows; ++y)
            {
                const uint8_t *row = &rgb[size_t(y) * kCols * 3];
                auto col = [&](int k) { return row + size_t(std::clamp(k - 1, 0, kCols - 1)) * 3; };
                auto fits = [&](int i, int j) {
                    const uint8_t *a = col(i), *b = col(j);
                    const float span = pos(j) - pos(i);
                    for (int m = i + 1; m < j; ++m)
                    {
                        const float t = (pos(m) - pos(i)) / span;
                        const uint8_t *c = col(m);
                        for (int ch = 0; ch < 3; ++ch)
                            if (std::fabs(float(a[ch]) + (float(b[ch]) - float(a[ch])) * t - float(c[ch])) > float(tol))
                                return false;
                    }
                    return true;
                };
                int i = 0;
                while (i < n - 1)
                {
                    int j = i + 1;
                    while (j + 1 < n && fits(i, j + 1))
                        ++j;
                    const uint8_t *a = col(i), *b = col(j);
                    out.push_back({pos(i), pos(j), core::rgb((unsigned(a[0]) << 16) | (unsigned(a[1]) << 8) | a[2]),
                                   core::rgb((unsigned(b[0]) << 16) | (unsigned(b[1]) << 8) | b[2]), uint16_t(y)});
                    i = j;
                }
            }
            return out;
        }

        // half the size each way: every 2 x 2 block averaged (of an area average: the area average at half the size)
        std::vector<uint8_t> halve(const std::vector<uint8_t> &big, int w, int h)
        {
            std::vector<uint8_t> out(size_t(w / 2) * size_t(h / 2) * 3);
            for (int y = 0; y < h / 2; ++y)
                for (int x = 0; x < w / 2; ++x)
                    for (int c = 0; c < 3; ++c)
                    {
                        auto at = [&](int xx, int yy) { return unsigned(big[(size_t(yy) * size_t(w) + size_t(xx)) * 3 + size_t(c)]); };
                        out[(size_t(y) * size_t(w / 2) + size_t(x)) * 3 + size_t(c)] =
                            uint8_t((at(2 * x, 2 * y) + at(2 * x + 1, 2 * y) + at(2 * x, 2 * y + 1) + at(2 * x + 1, 2 * y + 1) + 2) / 4);
                    }
            return out;
        }

        std::atomic<uint64_t> g_nextId{1};

        std::shared_ptr<const Mosaic> read(const fs::path &file)
        {
            int w = 0, h = 0;
            std::vector<uint8_t> px8;
            if (file.empty() || !core::readPng(file, w, h, px8) || w <= 0 || h <= 0)
                return nullptr;
            auto m = std::make_shared<Mosaic>();
            reduce(px8, w, h, kCols * 2, kRows * 2, m->big);
            px8 = {};
            m->small = halve(m->big, kCols * 2, kRows * 2);
            m->id = g_nextId.fetch_add(1);
            m->cols = kCols;
            m->rows = kRows;
            m->srcW = w;
            m->srcH = h;
            if (!imageThumbs())
            {
                // as faithful as the strip budget allows: a busy picture takes a coarser tolerance
                for (int tol : {3, 5, 8, 11, 15, 20, 26, 34, 44, 58, 76, 100, 140, 255})
                {
                    m->segs = strips(m->small, tol);
                    if (m->segs.size() <= kMaxSegs)
                        break;
                }
            }
            return m;
        }

        // ---- the cache and its worker ---------------------------------------------------------------------------------

        // at most kMaxCache entries: the least recently used one that isn't waiting goes (under the lock)
        void trimCache()
        {
            Shared &s = S();
            while (s.cache.size() > kMaxCache)
            {
                auto worst = s.cache.end();
                for (auto it = s.cache.begin(); it != s.cache.end(); ++it)
                    if (it->second.state != State::Pending && (worst == s.cache.end() || it->second.used < worst->second.used))
                        worst = it;
                if (worst == s.cache.end())
                    return;
                s.cache.erase(worst);
                ++s.counts.evicted;
            }
        }

        // the queued read to do next: the newest frame, visible before ahead, then the order they were asked in
        size_t best()
        {
            Shared &s = S();
            size_t pick = 0;
            for (size_t i = 1; i < s.queue.size(); ++i)
            {
                const Entry &a = s.cache[s.queue[i]], &b = s.cache[s.queue[pick]];
                if (a.frame != b.frame ? a.frame > b.frame : a.visible != b.visible ? a.visible : a.seq < b.seq)
                    pick = i;
            }
            return pick;
        }

        // the least wanted queued read: the oldest frame, ahead before visible, the latest asked
        size_t worst()
        {
            Shared &s = S();
            size_t pick = 0;
            for (size_t i = 1; i < s.queue.size(); ++i)
            {
                const Entry &a = s.cache[s.queue[i]], &b = s.cache[s.queue[pick]];
                if (a.frame != b.frame ? a.frame < b.frame : a.visible != b.visible ? !a.visible : a.seq > b.seq)
                    pick = i;
            }
            return pick;
        }

        void worker()
        {
            std::unique_lock<std::mutex> lock(S().mutex);
            for (;;)
            {
                S().wake.wait(lock, [] { return !S().queue.empty(); });
                const size_t at = best();
                const std::string key = S().queue[at];
                S().queue.erase(S().queue.begin() + long(at));
                const fs::path file = S().cache[key].file;
                S().running = true;
                lock.unlock();
                std::shared_ptr<const Mosaic> m = read(file);
                lock.lock();
                S().running = false;
                ++S().counts.reads;
                Entry &e = S().cache[key];
                e.mosaic = m;
                e.state = m ? State::Ready : State::Failed;
                e.used = ++S().tick;
                if (m)
                    S().counts.segs = std::max(S().counts.segs, m->segs.size());
                trimCache();
            }
        }

        std::string cacheKey(const fs::path &file, uint64_t stamp) { return pathText(file) + "|" + std::to_string(stamp); }
    }

    bool imageThumbs()
    {
        static const bool on = sa_home::env("SA_LAUNCHER_THUMB_IMAGE") != "0"; // the shared reader (src/util/sa_home.h)
        return on;
    }

    State get(const fs::path &file, uint64_t stamp, std::shared_ptr<const Mosaic> &out, bool visible)
    {
        out.reset();
        if (file.empty())
            return State::Failed;
        Shared &s = S();
        const std::string key = cacheKey(file, stamp);
        std::unique_lock<std::mutex> lock(s.mutex);
        auto it = s.cache.find(key);
        if (it != s.cache.end())
        {
            Entry &e = it->second;
            e.used = ++s.tick;
            if (e.state == State::Pending) // still waiting: asked again, so wanted now
            {
                e.frame = s.frame;
                e.visible = visible;
                e.seq = ++s.seq;
            }
            out = e.mosaic;
            return e.state;
        }
        if (s.sync)
        {
            lock.unlock();
            std::shared_ptr<const Mosaic> m = read(file);
            lock.lock();
            Entry &e = s.cache[key];
            e.file = file;
            e.mosaic = m;
            e.state = m ? State::Ready : State::Failed;
            e.used = ++s.tick;
            ++s.counts.reads;
            if (m)
                s.counts.segs = std::max(s.counts.segs, m->segs.size());
            out = m;
            const State st = e.state;
            trimCache();
            return st;
        }
        Entry &e = s.cache[key];
        e.file = file;
        e.used = ++s.tick;
        e.frame = s.frame;
        e.visible = visible;
        e.seq = ++s.seq;
        s.queue.push_back(key);
        if (s.queue.size() > kMaxQueue)
        {
            const size_t drop = worst();
            s.cache.erase(s.queue[drop]); // asked again when it is wanted again
            s.queue.erase(s.queue.begin() + long(drop));
        }
        trimCache();
        if (!s.started)
        {
            s.started = true;
            std::thread(worker).detach();
        }
        s.wake.notify_one();
        return State::Pending;
    }

    bool cached(const fs::path &file, uint64_t stamp, std::shared_ptr<const Mosaic> &out)
    {
        out.reset();
        std::lock_guard<std::mutex> lock(S().mutex);
        auto it = S().cache.find(cacheKey(file, stamp));
        if (it == S().cache.end() || it->second.state != State::Ready)
            return false;
        it->second.used = ++S().tick;
        out = it->second.mosaic;
        return true;
    }

    void newFrame()
    {
        std::lock_guard<std::mutex> lock(S().mutex);
        ++S().frame;
    }

    bool busy()
    {
        std::lock_guard<std::mutex> lock(S().mutex);
        return S().running || !S().queue.empty();
    }

    void setSynchronous(bool on)
    {
        std::lock_guard<std::mutex> lock(S().mutex);
        S().sync = on;
    }

    Stats cacheStats()
    {
        std::lock_guard<std::mutex> lock(S().mutex);
        Stats st = S().counts;
        st.entries = S().cache.size();
        for (const auto &kv : S().cache)
            if (kv.second.mosaic)
                st.bytes += kv.second.mosaic->big.size() + kv.second.mosaic->small.size() + kv.second.mosaic->segs.size() * sizeof(Seg);
        return st;
    }
}
