// [sa] See sa_overlaysync.h.
#include "game/sa_overlaysync.h"
#include "game/sa_addr.h"
#include "game/sa_guest.h"
#include "game/sa_overlaymath.h"
#include "game/sa_timing.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "util/strfmt.h"

#include "imgui.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "runtime/gs/gs_hw.h"
#include "runtime/ps2_control.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>

namespace gtasa::overlaysync
{
    namespace
    {
        using overlaymath::Rows;
        using sa_guest::inRam, sa_guest::rd32, sa_guest::rdf;
        using sa_str::fmt;

        constexpr int kRing = 8;          // game frames kept (the picture is at most two or three behind the game thread)
        constexpr int kMaxEnts = 256;     // entities kept a frame (the overlays draw 48 at most)
        constexpr uint32_t kEntMatrix = 0x14u; // CPlaceable::m_matrix (guestfield.py entity 0x14; no matrix: position at +4)

        struct Rec
        {
            int64_t stamp = 0;
            Rows cam, camMatrix; // the cam in use (camview::readView) and TheCamera's matrix
            float tanH = 0.7f, tanV = 0.5f;
            int mode = 0;
            bool camOk = false;
            int n = 0;
            uint32_t ent[kMaxEnts] = {};
            Rows rows[kMaxEnts];
        };

        PS2Runtime::RecompiledFunction g_orig = nullptr;
        bool g_on = false;
        std::atomic<bool> g_camMatrix{false}; // SA_OVERLAY_CAM_MATRIX=1: TheCamera's matrix instead of the cam in use (A/B)
        std::atomic<bool> g_use{true};        // `overlaysync use 0`: record and count, but draw from the live read (A/B in one run)

        std::mutex g_mu;                // g_ring, g_next, g_watch
        std::vector<Rec> g_ring;        // kRing
        uint64_t g_next = 0;            // records written
        std::vector<uint32_t> g_watch;  // sorted: what the recorder keeps

        // main thread
        int g_frameId = -1;
        bool g_ok = false; // the picture's frames found
        Rec g_a, g_b;
        float g_alpha = 1.0f;
        int64_t g_drawnFor = 0; // the picture time g_a and g_b were found for
        camview::View g_live{}, g_shown{};
        std::vector<uint32_t> g_req;

        // counters (`overlaysync`), main thread writes, the control thread reads under g_statMu
        std::mutex g_statMu;
        struct Stats
        {
            uint64_t frames = 0, synced = 0, noStamp = 0, outside = 0, empty = 0;
            double leadMs = 0, leadMax = 0, alphaSum = 0;
            uint64_t ents = 0;
            double camDiffSum = 0, camDiffMax = 0, camAngSum = 0, camAngMax = 0;
            uint64_t camN = 0;
            std::vector<float> diffs; // on-screen difference to the live read (px of a 1920 x 1080 picture), both on the picture
        } g_st;

        Rows readRows(uint32_t ent)
        {
            Rows r;
            const uint32_t m = rd32(ent + kEntMatrix);
            if (inRam(m, 0x40))
            {
                for (uint32_t i = 0; i < 4; ++i)
                    for (uint32_t k = 0; k < 3; ++k)
                        r.m[i][k] = rdf(m + 0x10u * i + 4u * k);
            }
            else
                for (uint32_t k = 0; k < 3; ++k)
                    r.m[3][k] = rdf(ent + 4u + 4u * k);
            return r;
        }

        // ---- heads: watched as the person's address + 1 ----
        constexpr uint32_t kHead = 1u;
        struct Head
        {
            uint32_t ped = 0;
            int64_t stamp = 0;
            float off[3] = {}; // from the person's middle to the head, calmed
        };
        Head g_heads[16]; // game thread

        // From the first bone (the person's own place) to the head's joint. The bones may be one or more frames old; both are equally old.
        bool headFromRoot(uint32_t ped, float off[3])
        {
            uint32_t matrices = 0, ids = 0, n = 0;
            if (!sa_guest::pedBones(ped, matrices, ids, n))
                return false;
            for (uint32_t i = 1; i < n; ++i)
                if (rd32(ids + 0x10u * i) == addr::kBoneHead)
                {
                    for (uint32_t k = 0; k < 3; ++k)
                        off[k] = rdf(matrices + 0x40u * i + 0x30u + 4u * k) - rdf(matrices + 0x30u + 4u * k);
                    return std::hypot(off[0], off[1]) < 1.2f && std::fabs(off[2]) < 1.2f;
                }
            return false;
        }

        Rows readHead(uint32_t ped, int64_t stamp)
        {
            Rows r = readRows(ped);
            Head &h = *std::min_element(std::begin(g_heads), std::end(g_heads), [&](const Head &a, const Head &b) {
                return a.ped == ped ? b.ped != ped : b.ped != ped && a.stamp < b.stamp; // its own place, else the one not used for the longest time
            });
            const double ms = h.ped == ped ? double(stamp - h.stamp) / 1e6 : -1.0;
            const bool known = ms >= 0.0 && ms < 250.0;
            const float k = known ? 1.0f - std::exp(static_cast<float>(-ms) / 120.0f) : 1.0f;
            float off[3] = {};
            if (!headFromRoot(ped, off))
                off[0] = off[1] = 0.0f, off[2] = 0.68f; // standing
            for (int i = 0; i < 3; ++i)
            {
                h.off[i] = known ? h.off[i] + (off[i] - h.off[i]) * k : off[i];
                r.m[3][i] += h.off[i];
            }
            h.ped = ped, h.stamp = stamp;
            return r;
        }

        // the frame just updated: its camera and the watched entities, with its game time stamp (game thread)
        void recordFrame()
        {
            const int64_t stamp = timing::lastFrameStampNs();
            if (stamp <= 0)
                return;
            const camview::View v = camview::readView();
            std::lock_guard<std::mutex> lock(g_mu);
            Rec &r = g_ring[g_next % kRing];
            r.stamp = stamp;
            r.camOk = v.ok;
            r.tanH = v.tanH, r.tanV = v.tanV, r.mode = v.mode;
            for (int k = 0; k < 3; ++k)
            {
                r.cam.m[0][k] = v.right[k], r.cam.m[1][k] = v.fwd[k], r.cam.m[2][k] = v.up[k], r.cam.m[3][k] = v.pos[k];
                r.camMatrix.m[1][k] = rdf(addr::kCameraMatrix + 0x10u + 4u * k);
                r.camMatrix.m[2][k] = rdf(addr::kCameraMatrix + 0x20u + 4u * k);
                r.camMatrix.m[3][k] = rdf(addr::kCameraMatrix + 0x30u + 4u * k);
            }
            const float *f = r.camMatrix.m[1], *u = r.camMatrix.m[2]; // right as camview builds it: forward x up
            r.camMatrix.m[0][0] = f[1] * u[2] - f[2] * u[1];
            r.camMatrix.m[0][1] = f[2] * u[0] - f[0] * u[2];
            r.camMatrix.m[0][2] = f[0] * u[1] - f[1] * u[0];
            r.n = 0;
            for (uint32_t e : g_watch)
                if (r.n < kMaxEnts && inRam(e, 0x40))
                {
                    r.ent[r.n] = e;
                    r.rows[r.n] = e & kHead ? readHead(e - kHead, stamp) : readRows(e);
                    ++r.n;
                }
            ++g_next;
        }

        PS2_GUEST_CC void overlayRecordHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            g_orig(rdram, ctx, runtime);
            if (!g_checkpointUnwind) // a frame cut short by an EE checkpoint resumes later: its end is recorded then
                recordFrame();
        }

        const Rows *findRows(const Rec &r, uint32_t ent)
        {
            const uint32_t *it = std::lower_bound(r.ent, r.ent + r.n, ent);
            return it != r.ent + r.n && *it == ent ? &r.rows[it - r.ent] : nullptr;
        }

        camview::View toView(const Rows &c, float tanH, float tanV, int mode, bool ok)
        {
            camview::View v{};
            for (int k = 0; k < 3; ++k)
                v.right[k] = c.m[0][k], v.fwd[k] = c.m[1][k], v.up[k] = c.m[2][k], v.pos[k] = c.m[3][k];
            v.tanH = tanH, v.tanV = tanV, v.mode = mode;
            v.ok = ok && std::isfinite(v.pos[0]) && std::isfinite(v.fwd[0]) && std::isfinite(v.right[0]) && std::isfinite(v.up[0]);
            return v;
        }

        // where a world point lands on the picture under a view (0..1); false behind the camera
        bool onPicture(const camview::View &v, const float p[3], float &x, float &y) { return camview::project(v, p, x, y); }
    }

    bool syncActive() { return g_on; }

    // the view of g_a, g_b and g_alpha
    static void showRecords()
    {
        g_ok = g_a.camOk && g_b.camOk;
        g_shown = g_live;
        if (!g_ok)
            return;
        const Rows c = overlaymath::blend(g_camMatrix ? g_a.camMatrix : g_a.cam, g_camMatrix ? g_b.camMatrix : g_b.cam, g_alpha);
        g_shown = toView(c, g_a.tanH + (g_b.tanH - g_a.tanH) * g_alpha, g_a.tanV + (g_b.tanV - g_a.tanV) * g_alpha, g_b.mode, true);
    }

    void syncFrame()
    {
        const int id = ImGui::GetCurrentContext() ? ImGui::GetFrameCount() : -1;
        if (id == g_frameId && id >= 0)
            return;
        g_frameId = id;
        g_live = camview::readView();
        if (!g_on)
        {
            g_shown = g_live;
            g_ok = false;
            return;
        }
        std::sort(g_req.begin(), g_req.end());
        g_req.erase(std::unique(g_req.begin(), g_req.end()), g_req.end());
        if (g_req.size() > static_cast<size_t>(kMaxEnts))
            g_req.resize(kMaxEnts);
        const int64_t shown = gsHwShownStampNs();
        int64_t newest = 0;
        overlaymath::Bracket br;
        {
            std::lock_guard<std::mutex> lock(g_mu);
            g_watch.swap(g_req);
            const uint64_t n = std::min<uint64_t>(g_next, kRing);
            int64_t stamps[kRing];
            int idx[kRing], cnt = 0;
            for (uint64_t i = g_next - n; i < g_next; ++i) // oldest first; a stamp that goes back (a reload) starts again
            {
                const int slot = static_cast<int>(i % kRing);
                if (cnt && g_ring[slot].stamp <= stamps[cnt - 1])
                    cnt = 0;
                stamps[cnt] = g_ring[slot].stamp, idx[cnt] = slot, ++cnt;
            }
            if (cnt)
            {
                newest = stamps[cnt - 1];
                br = overlaymath::bracket(stamps, cnt, shown);
                if (br.ok)
                {
                    g_a = g_ring[idx[br.a]];
                    if (br.b != br.a)
                        g_b = g_ring[idx[br.b]];
                    else
                        g_b = g_a;
                    g_drawnFor = shown;
                }
                // A picture whose time is not known: what the last one was drawn with, else the frame before the newest. Not the live
                // state, which is one or more pictures ahead: the names would jump there and back.
                else if (!(g_ok && g_drawnFor <= newest && newest - g_drawnFor < 500000000ll))
                {
                    g_a = g_b = g_ring[idx[std::max(cnt - 2, 0)]];
                    g_alpha = 1.0f;
                    g_drawnFor = 0;
                }
            }
        }
        g_req.clear();
        std::lock_guard<std::mutex> lock(g_statMu);
        ++g_st.frames;
        if (!newest)
        {
            ++g_st.empty;
            g_shown = g_live;
            g_ok = false;
            return;
        }
        if (shown <= 0)
            ++g_st.noStamp;
        else if (!br.ok)
            ++g_st.outside;
        if (!br.ok)
            return showRecords();
        const double lead = double(newest - shown) / 1e6;
        g_st.leadMs += lead;
        g_st.leadMax = std::max(g_st.leadMax, lead);
        g_alpha = br.alpha;
        showRecords();
        if (!g_ok)
            return;
        ++g_st.synced;
        g_st.alphaSum += g_alpha;
        // how far the cam in use and TheCamera's matrix are apart (the A/B of SA_OVERLAY_CAM_MATRIX)
        const double dpos = overlaymath::apart(g_b.cam.m[3], g_b.camMatrix.m[3]);
        const double dot = std::clamp(double(g_b.cam.m[1][0] * g_b.camMatrix.m[1][0] + g_b.cam.m[1][1] * g_b.camMatrix.m[1][1] + g_b.cam.m[1][2] * g_b.camMatrix.m[1][2]), -1.0, 1.0);
        const double ang = std::acos(dot) * 57.29577951308232;
        if (std::isfinite(dpos) && std::isfinite(ang))
        {
            ++g_st.camN;
            g_st.camDiffSum += dpos, g_st.camDiffMax = std::max(g_st.camDiffMax, dpos);
            g_st.camAngSum += ang, g_st.camAngMax = std::max(g_st.camAngMax, ang);
        }
    }

    camview::View shownView()
    {
        syncFrame();
        return g_use ? g_shown : g_live;
    }

    bool shownRows(uint32_t ent, float m[4][3])
    {
        syncFrame();
        if (!g_on || !ent)
            return false;
        g_req.push_back(ent);
        if (!g_ok)
            return false;
        const Rows *a = findRows(g_a, ent), *b = findRows(g_b, ent);
        if (!a && !b)
            return false;
        const Rows r = a && b ? overlaymath::blend(*a, *b, g_alpha) : (b ? *b : *a);
        if (g_use)
            std::memcpy(m, r.m, sizeof r.m);
        // the on-screen difference to the live read (what the overlay drew before), in pixels of a 1920-wide picture
        const Rows live = readRows(ent & ~kHead);
        float x0, y0, x1, y1;
        std::lock_guard<std::mutex> lock(g_statMu);
        ++g_st.ents;
        auto in = [](float x, float y) { return x >= 0.0f && x <= 1.0f && y >= 0.0f && y <= 1.0f; };
        if (onPicture(g_live, live.m[3], x0, y0) && onPicture(g_shown, r.m[3], x1, y1) && in(x0, y0) && in(x1, y1) && g_st.diffs.size() < 200000)
            g_st.diffs.push_back(static_cast<float>(std::sqrt(double(x1 - x0) * (x1 - x0) * 1920.0 * 1920.0 + double(y1 - y0) * (y1 - y0) * 1080.0 * 1080.0)));
        return g_use;
    }

    bool shownPosition(uint32_t ent, float p[3])
    {
        float m[4][3];
        if (!shownRows(ent, m))
            return false;
        p[0] = m[3][0], p[1] = m[3][1], p[2] = m[3][2];
        return true;
    }

    bool shownHead(uint32_t ped, float p[3])
    {
        if (!ped || !inRam(ped, 0x810u))
            return false;
        if (shownPosition(ped + kHead, p))
            return true;
        // Without a recorded picture, use the same bone anchor as readHead.
        const Rows r = readRows(ped);
        float off[3] = {};
        if (!headFromRoot(ped, off))
            off[2] = 0.68f;
        for (int i = 0; i < 3; ++i)
            p[i] = r.m[3][i] + off[i];
        return std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]);
    }

    std::string report(bool reset)
    {
        std::lock_guard<std::mutex> lock(g_statMu);
        Stats &s = g_st;
        std::sort(s.diffs.begin(), s.diffs.end());
        auto pct = [&](double q) { return s.diffs.empty() ? 0.0 : double(s.diffs[static_cast<size_t>(q * double(s.diffs.size() - 1))]); };
        const double fr = s.frames ? double(s.frames - s.noStamp - s.empty) : 0.0;
        std::string r = fmt("ok sync=%d use=%d cam_matrix=%d frames=%llu synced=%llu no_stamp=%llu empty=%llu outside=%llu lead_ms_avg=%.2f lead_ms_max=%.2f "
                            "alpha_avg=%.3f ents=%llu on_picture=%zu diff_px_p50=%.1f diff_px_p90=%.1f diff_px_max=%.1f cam_vs_matrix_m_avg=%.3f cam_vs_matrix_m_max=%.3f "
                            "cam_vs_matrix_deg_avg=%.3f cam_vs_matrix_deg_max=%.3f interp=%d",
                            g_on ? 1 : 0, g_use ? 1 : 0, g_camMatrix ? 1 : 0, static_cast<unsigned long long>(s.frames), static_cast<unsigned long long>(s.synced),
                            static_cast<unsigned long long>(s.noStamp), static_cast<unsigned long long>(s.empty), static_cast<unsigned long long>(s.outside),
                            fr > 0 ? s.leadMs / fr : 0.0, s.leadMax, s.synced ? s.alphaSum / double(s.synced) : 0.0, static_cast<unsigned long long>(s.ents),
                            s.diffs.size(), pct(0.5), pct(0.9), pct(1.0), s.camN ? s.camDiffSum / double(s.camN) : 0.0, s.camDiffMax,
                            s.camN ? s.camAngSum / double(s.camN) : 0.0, s.camAngMax, gsHwFrameInterpolationActive() ? 1 : 0);
        if (reset)
            g_st = Stats{};
        return r;
    }

    void install(PS2Runtime &runtime)
    {
        ps2control::addCommand("overlaysync", [](const std::string &args, ps2control::Reply reply) {
            if (args.rfind("cam", 0) == 0) // overlaysync cam 0|1: the cam in use / TheCamera's matrix (A/B)
            {
                g_camMatrix = args.find('1') != std::string::npos;
                return reply(fmt("ok cam_matrix=%d", g_camMatrix ? 1 : 0));
            }
            if (args.rfind("use", 0) == 0) // overlaysync use 0|1: draw from the live read / the picture's frames (A/B in one run)
            {
                g_use = args.find('1') != std::string::npos;
                return reply(fmt("ok use=%d", g_use ? 1 : 0));
            }
            reply(report(args == "reset"));
        });
        g_camMatrix = sa_env::is1("SA_OVERLAY_CAM_MATRIX");
        if (!sa_env::defaultOn("SA_OVERLAY_SYNC"))
        {
            std::fprintf(stderr, "[overlaysync] off (SA_OVERLAY_SYNC=0): overlays read the live game state\n");
            return;
        }
        g_orig = runtime.lookupFunction(addr::kFnCameraProcess);
        if (!g_orig)
            return;
        g_ring.assign(kRing, Rec{});
        if (!runtime.replaceFunction(addr::kFnCameraProcess, &overlayRecordHook))
            return;
        g_on = true;
    }
}
