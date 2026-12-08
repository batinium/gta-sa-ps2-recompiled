// [sa] Jitter recorder (sa_jitterrec.h).
//
// Game side: CCamera::Process (0x21C780, once a game frame; the same hook point as sa_camtrace) appends one record to a ring of
// 1024 frames: the camera matrix the frame is drawn with (position, forward, up), its FOV and the active CCam's angles / mode,
// CTimer's step and clock, the frame's wall time and the EE phases (game / render / iop ms) of the frame just closed, the
// player's (or vehicle's) position, and the game time stamp the frame sent to the renderer. About 30 guest-memory reads and a
// copy of 200 bytes under an uncontended mutex per frame: no allocation, no file, no GPU work.
//
// Report side (F9 / `jitter dump`): the last N presents of the present timeline are joined with the game frames: by the game
// time stamp each present shows when nearly all of them carry one (the renderer's stamp is the game frame's stamp, linearly
// blended when the frame interpolation is on: then the camera shown is blended with the same alpha); else by time: a present
// shows the newest game frame that had ended (flipped, ps2LastGameFrameEndNs) when the host frame began. Rows are PRESENTS, what the display was given: a repeat of a
// game frame while the camera moves is a 0 deg row followed by a double one. No per-frame image hash: a hash of the presented
// picture would need a GPU readback every frame (a stall); F9's own frames carry the picture.
#include "game/sa_jitterrec.h"
#include "game/sa_addr.h"
#include "game/sa_guest.h"
#include "util/clock.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "game/sa_bugshot.h"
#include "game/sa_controls.h"
#include "game/sa_timing.h"

#include "platform/platform.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "rhi/present_log.h"
#include "runtime/ps2_control.h"
#include "runtime/ps2_perf.h"
#include "runtime/ps2_present.h"
#include "util/strfmt.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

namespace gtasa::jitterrec
{
    namespace
    {
        // game addresses: sa_addr.h. TheCamera: +0x59 active CCam index, CCams at +0x174 + 0x238 * i; its matrix: right,
        // forward, up, position (0x10 apart)
        using addr::kFnCameraProcess, addr::kTheCamera, addr::kPlayersPed;
        constexpr uint32_t kCamMatrix = addr::kCameraMatrix;
        constexpr uint32_t kTimeStep = addr::kTimerTimeStep, kTimeMs = addr::kTimerMs;
        constexpr uint32_t kPedFlags = 0x4A4u, kPedVehicle = 0x5CCu; // flag 0x100: in a vehicle
        constexpr uint32_t kRing = 1024;

        struct Rec
        {
            uint64_t frame = 0;
            int64_t hostNs = 0, stampNs = 0, prevEndNs = 0, endNs = INT64_MAX; // prevEndNs: when the game frame before ended (flip); endNs: this one's, filled by build()
            uint32_t clockMs = 0;
            int16_t mode = 0;
            uint8_t mouse = 0, inVeh = 0;
            float step = 0, frameMs = 0, gameMs = 0, renderMs = 0, iopMs = 0, fov = 0, alpha = 0, beta = 0;
            float pos[3] = {}, fwd[3] = {}, up[3] = {}, ply[3] = {};
        };

        uint8_t *g_ram = nullptr;
        PS2Runtime::RecompiledFunction g_orig = nullptr;
        bool g_on = false;
        std::mutex g_mutex;
        std::vector<Rec> g_ring; // kRing
        uint64_t g_frames = 0;
        uint64_t g_recNs = 0, g_recMaxNs = 0; // the cost of record() itself (game thread; read racy by `jitter`)

        using sa_clock::nowNs; // util/clock.h

        using sa_guest::inRam; // guest RAM bound and readers: sa_guest.h
        uint32_t rd32(uint32_t a) { return sa_guest::rd32Masked(g_ram, a); }
        float rdf(uint32_t a) { return sa_guest::asFloat(rd32(a)); }

        void record()
        {
            Rec r;
            r.hostNs = nowNs();
            r.stampNs = timing::lastFrameStampNs();
            r.prevEndNs = ps2LastGameFrameEndNs();
            const uint8_t active = g_ram[kTheCamera + 0x59u];
            const uint32_t cam = kTheCamera + 0x174u + 0x238u * (active <= 2 ? active : 0u);
            int16_t mode = 0;
            std::memcpy(&mode, g_ram + cam + 0x0Cu, 2);
            r.mode = mode;
            r.mouse = static_cast<uint8_t>(controls::mouseLookState());
            for (int i = 0; i < 3; ++i)
            {
                r.fwd[i] = rdf(kCamMatrix + 0x10u + 4u * i);
                r.up[i] = rdf(kCamMatrix + 0x20u + 4u * i);
                r.pos[i] = rdf(kCamMatrix + 0x30u + 4u * i);
            }
            r.fov = rdf(cam + 0xB4u);
            r.alpha = rdf(cam + 0xBCu);
            r.beta = rdf(cam + 0xACu);
            r.step = rdf(kTimeStep);
            r.clockMs = rd32(kTimeMs);
            float fm = 0, bm = 0;
            ps2perf::lastFrame(fm, bm);
            ps2perf::lastPhases(r.gameMs, r.renderMs, r.iopMs);
            r.frameMs = fm;
            const uint32_t ped = rd32(kPlayersPed) & 0x1FFFFFFFu;
            uint32_t ent = ped;
            if (ped && inRam(ped, 0x600) && (rd32(ped + kPedFlags) & 0x100u))
            {
                const uint32_t veh = rd32(ped + kPedVehicle) & 0x1FFFFFFFu;
                if (veh && inRam(veh, 0x100))
                {
                    ent = veh;
                    r.inVeh = 1;
                }
            }
            if (ent && inRam(ent, 0x60))
            {
                const uint32_t mat = rd32(ent + 0x14u) & 0x1FFFFFFFu;
                for (int i = 0; i < 3; ++i)
                    r.ply[i] = mat && inRam(mat, 0x40) ? rdf(mat + 0x30u + 4u * i) : rdf(ent + 4u + 4u * i);
            }
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                r.frame = g_frames;
                g_ring[g_frames % kRing] = r;
                ++g_frames;
            }
            const uint64_t cost = static_cast<uint64_t>(nowNs() - r.hostNs);
            g_recNs += cost;
            g_recMaxNs = std::max(g_recMaxNs, cost);
        }

        // [sa] WJUMP detector: CCamera::Process calls an EE checkpoint cut short (unwound to the scheduler, resumed later
        // without this hook): that frame is not in the ring, and the camera hooks inside it (sa_controls camHook) may not have
        // run. Host times of the last 64 (game thread writes, readers take a racy copy: diagnostics only).
        std::atomic<uint64_t> g_cut{0};
        int64_t g_cutNs[64] = {};

        PS2_GUEST_CC void cameraProcessHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            g_orig(rdram, ctx, runtime);
            if (!g_checkpointUnwind)
                record();
            else
                g_cutNs[g_cut.fetch_add(1, std::memory_order_relaxed) % 64u] = nowNs();
        }

        double refreshPeriodMs()
        {
            double hz = platform::displayRefreshHz();
            if (const double e = sa_env::doubleOr("PS2X_PRESENT_LOG_HZ", 0.0); e > 1.0)
                hz = e;
            return 1000.0 / (hz > 1.0 ? hz : 60.0);
        }

        using sa_str::fmt; // printf into a std::string (util/strfmt.h)

        struct V3
        {
            double x = 0, y = 0, z = 0;
        };
        V3 lerp(const float *a, const float *b, double t)
        {
            return {a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, a[2] + (b[2] - a[2]) * t};
        }
        V3 norm(V3 v)
        {
            const double l = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
            return l > 1e-9 ? V3{v.x / l, v.y / l, v.z / l} : v;
        }
        double angleDeg(const V3 &a, const V3 &b) // between two unit vectors
        {
            const double d = std::clamp(a.x * b.x + a.y * b.y + a.z * b.z, -1.0, 1.0);
            const double cr = std::sqrt(std::pow(a.y * b.z - a.z * b.y, 2) + std::pow(a.z * b.x - a.x * b.z, 2) + std::pow(a.x * b.y - a.y * b.x, 2));
            return std::atan2(cr, d) * 57.29577951308232; // atan2(|cross|, dot): exact for tiny angles
        }

        struct Row
        {
            presentlog::Info p;
            bool hasPresent = false;
            const Rec *g = nullptr;
            double alpha = 0.0; // blend towards the next game frame
            V3 pos, fwd, up;
            double yaw = 0, pitch = 0;
            double dFwd = 0, dUp = 0, dPos = 0, jerk = 0;
            bool mapped = false, dup = false; // dup: the same game frame (and blend) as the row before
        };
    }

    struct Snapshot
    {
        std::vector<Rec> game;
        std::vector<presentlog::Info> pres;
        size_t maxRows = 600;
        double period = 8.333;
    };
    void SnapshotDeleter::operator()(Snapshot *s) const { delete s; }

    bool enabled() { return g_on; }

    SnapshotPtr snapshot(size_t maxRows)
    {
        if (!g_on)
            return nullptr;
        SnapshotPtr s(new Snapshot);
        s->maxRows = maxRows;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            const uint64_t n = std::min<uint64_t>(g_frames, kRing);
            s->game.reserve(static_cast<size_t>(n));
            for (uint64_t f = g_frames - n; f < g_frames; ++f)
                s->game.push_back(g_ring[f % kRing]);
        }
        if (s->game.empty())
            return nullptr;
        s->period = refreshPeriodMs();
        s->pres = presentlog::recent(s->period, maxRows);
        return s;
    }

    bool build(Snapshot &snap, std::string &csv, std::string &summary, long long pressNs)
    {
        csv.clear();
        summary.clear();
        std::vector<Rec> &game = snap.game;
        const size_t maxRows = snap.maxRows;
        const double period = snap.period;
        const std::vector<presentlog::Info> &pres = snap.pres;

        // each game frame ends when the next one starts its Process with the flip the frame before it made (prevEndNs)
        std::vector<Rec> &gm = game;
        for (size_t i = 0; i + 1 < gm.size(); ++i)
            // [sa] CAMSTRAFE: at VBlank pacing (cap 30) no flip time is posted (ps2LastGameFrameEndNs stays 0, or stale from
            // an earlier host-paced stretch): the next frame's camera update stands in for this one's end (+-1 game frame).
            // Before, every F9 at cap 30 had an empty jitter_history.csv (no present matched a game frame).
            gm[i].endNs = gm[i + 1].prevEndNs > gm[i].hostNs ? gm[i + 1].prevEndNs : gm[i + 1].hostNs;
        // rows: the presents joined with the game frames; no presents (PS2X_PRESENT_LOG=0): the game frames themselves
        std::vector<Row> rows;
        const bool byPresent = !pres.empty();
        size_t withStamp = 0;
        for (const presentlog::Info &p : pres)
            withStamp += p.stampNs > 0 ? 1 : 0;
        const bool useStamp = byPresent && withStamp * 10 >= pres.size() * 9 && gm.back().stampNs > 0; // nearly every present carries its game time
        if (byPresent)
        {
            rows.resize(pres.size());
            for (size_t i = 0; i < pres.size(); ++i)
            {
                Row &r = rows[i];
                r.p = pres[i];
                r.hasPresent = true;
                size_t gi = SIZE_MAX;
                if (useStamp)
                {
                    const auto it = std::upper_bound(gm.begin(), gm.end(), r.p.stampNs, [](int64_t s, const Rec &g) { return s < g.stampNs; });
                    if (it != gm.begin() && (it - 1)->stampNs > 0)
                        gi = static_cast<size_t>(it - gm.begin()) - 1;
                }
                else // the newest game frame that had ended (flipped) when the host frame began
                {
                    const auto it = std::upper_bound(gm.begin(), gm.end(), r.p.hostStartNs, [](int64_t s, const Rec &g) { return s < g.endNs; });
                    if (it != gm.begin())
                        gi = static_cast<size_t>(it - gm.begin()) - 1;
                }
                if (gi == SIZE_MAX)
                    continue;
                r.g = &gm[gi];
                r.mapped = true;
                if (useStamp && gi + 1 < gm.size() && r.p.stampNs > r.g->stampNs && gm[gi + 1].stampNs > r.g->stampNs)
                    r.alpha = std::clamp(double(r.p.stampNs - r.g->stampNs) / double(gm[gi + 1].stampNs - r.g->stampNs), 0.0, 1.0);
            }
        }
        else
        {
            const size_t from = gm.size() > maxRows ? gm.size() - maxRows : 0;
            for (size_t i = from; i < gm.size(); ++i)
            {
                Row r;
                r.g = &gm[i];
                r.mapped = true;
                rows.push_back(r);
            }
        }
        // camera shown + deltas from the row before (rows without a game frame are skipped in the chain)
        const Row *prev = nullptr;
        double prevD = 0.0;
        std::vector<size_t> chain;
        for (size_t i = 0; i < rows.size(); ++i)
        {
            Row &r = rows[i];
            if (!r.g)
                continue;
            const Rec *n = (r.alpha > 0.0 && r.g + 1 < game.data() + game.size()) ? r.g + 1 : nullptr;
            const double t = n ? r.alpha : 0.0;
            const Rec &b = n ? *n : *r.g;
            r.fwd = norm(lerp(r.g->fwd, b.fwd, t));
            r.up = norm(lerp(r.g->up, b.up, t));
            r.pos = lerp(r.g->pos, b.pos, t);
            r.yaw = std::atan2(r.fwd.x, r.fwd.y) * 57.29577951308232;
            r.pitch = std::asin(std::clamp(r.fwd.z, -1.0, 1.0)) * 57.29577951308232;
            if (prev)
            {
                r.dup = r.g == prev->g && r.alpha == prev->alpha;
                r.dFwd = angleDeg(prev->fwd, r.fwd);
                r.dUp = angleDeg(prev->up, r.up);
                r.dPos = std::sqrt(std::pow(r.pos.x - prev->pos.x, 2) + std::pow(r.pos.y - prev->pos.y, 2) + std::pow(r.pos.z - prev->pos.z, 2));
                r.jerk = r.dFwd - prevD; // second difference of the view direction
                chain.push_back(i);
            }
            prev = &r;
            prevD = r.dFwd;
        }
        // summary: skip the first two chained rows (no delta / no jerk yet)
        double sum = 0.0, mx = 0.0;
        size_t cnt = 0, notOne = 0, withInterval = 0, repeats = 0, skipped = 0, dups = 0;
        std::vector<std::pair<double, size_t>> jerks;
        for (size_t k = 0; k < chain.size(); ++k)
        {
            const Row &r = rows[chain[k]];
            sum += r.dFwd;
            mx = std::max(mx, r.dFwd);
            ++cnt;
            if (k >= 1)
                jerks.emplace_back(std::fabs(r.jerk), chain[k]);
        }
        for (size_t i = 0; i < rows.size(); ++i)
        {
            if (!rows[i].hasPresent)
                continue;
            if (rows[i].p.units >= 0)
            {
                ++withInterval;
                notOne += rows[i].p.units != 1 ? 1 : 0;
            }
            repeats += rows[i].p.repeat ? 1 : 0;
            dups += rows[i].dup ? 1 : 0;
            if (i > 0 && rows[i - 1].hasPresent && rows[i].p.serial > rows[i - 1].p.serial + 1)
                ++skipped;
        }
        std::partial_sort(jerks.begin(), jerks.begin() + std::min<size_t>(5, jerks.size()), jerks.end(),
                          [](const auto &a, const auto &b) { return a.first > b.first; });
        const double spanMs = rows.size() > 1 && byPresent ? (rows.back().p.hostStartNs - rows.front().p.hostStartNs) / 1e6
                                                           : (rows.size() > 1 ? (rows.back().g->hostNs - rows.front().g->hostNs) / 1e6 : 0.0);
        std::string s;
        s += fmt("jitter history: %zu rows (%s) over %.2f s, %zu game frames in the ring, refresh %.3f ms (%.1f Hz); game frames matched by %s\n",
                 rows.size(), byPresent ? "one per present" : "one per game frame: no present timeline", spanMs / 1000.0, game.size(), period,
                 1000.0 / period, !byPresent ? "n/a" : useStamp ? "game time stamp (blend alpha)" : "game frame end (flip) time vs the host frame start: approximate to the GS stage latency, about +-1 game frame");
        s += fmt("camera view direction change per row: avg %.4f deg, max %.4f deg (%zu rows); the camera shown is the game frame's, blended with the next by the frame interpolation's alpha\n",
                 cnt ? sum / cnt : 0.0, mx, cnt);
        s += fmt("present interval != 1 refresh: %zu of %zu rows with an interval (needs presentedTime: %s); presents repeating the game frame of the row before (present log R / same game frame and blend): %zu / %zu; game frames skipped: %zu\n",
                 notOne, withInterval, withInterval ? "yes" : "none in this run, e.g. a hidden window", repeats, dups, skipped);
        {
            // [sa] WJUMP: frames whose camera update an EE checkpoint cut short (not in the ring; before the SA_CAM_ATOMIC fix the
            // mouse view turn was skipped there: a one-frame world jump). Times relative to the press, inside this window.
            uint64_t upd = 0, cut = 0, cutMouse = 0;
            controls::cameraCutStats(upd, cut, cutMouse);
            const uint64_t n = g_cut.load(std::memory_order_relaxed);
            const int64_t lo = rows.empty() ? 0 : (rows.front().hasPresent ? rows.front().p.hostStartNs : rows.front().g->hostNs);
            std::string when;
            for (uint64_t k = n > 64u ? n - 64u : 0u; k < n; ++k)
                if (const int64_t t = g_cutNs[k % 64u]; t >= lo)
                    when += fmt(" %.1f", pressNs ? (t - pressNs) / 1e6 : (t - lo) / 1e6);
            s += fmt("camera frames cut short by an EE checkpoint (not recorded): %llu since start; camera updates cut short: %llu of %llu "
                     "(%llu with the mouse look holding the camera)%s%s\n",
                     static_cast<unsigned long long>(n), static_cast<unsigned long long>(cut), static_cast<unsigned long long>(upd),
                     static_cast<unsigned long long>(cutMouse), when.empty() ? "; none in this window" : "; in this window at ms",
                     when.c_str());
        }
        s += "worst 5 rows by view direction jerk (|change of the per-row angle change|, deg):\n";
        for (size_t k = 0; k < std::min<size_t>(5, jerks.size()); ++k)
        {
            const Row &r = rows[jerks[k].second];
            s += fmt("  jerk %.4f at row %zu: seq %llu game frame %llu delta %.4f deg%s\n", r.jerk, jerks[k].second,
                     r.hasPresent ? static_cast<unsigned long long>(r.p.seq) : 0ull, static_cast<unsigned long long>(r.g->frame), r.dFwd,
                     r.hasPresent && r.p.repeat ? " (repeat of the previous game frame)" : "");
        }
        csv = "# jitter_history.csv: " + s;
        for (size_t p = 0; (p = csv.find('\n', p)) != std::string::npos && p + 1 < csv.size(); ++p)
            if (csv[p + 1] != '#')
                csv.insert(p + 1, "# ");
        csv += "# columns: row, rel_press_ms (host start of the present vs the F9 press), seq, serial (GS display serial), repeat, "
               "units (refreshes since the previous presentedTime, -1 unknown), present_dt_ms, gpu_ms, commit_to_gpu_end_ms, "
               "game_frame, interp_alpha, step (CTimer, 1.0 = 20 ms), clock_ms, frame_ms (game thread, frame before), game_ms, "
               "render_ms, iop_ms, cam_x/y/z, fwd_x/y/z, up_x/y/z (as shown), yaw_deg, pitch_deg, fov, cam_alpha, cam_beta, cam_mode, "
               "mouse, dup (same game frame and blend as the row before), d_fwd_deg (view direction change from the row before), d_up_deg (roll), d_pos (camera move), jerk_deg, "
               "ply_x/y/z, in_vehicle, host_ns, present_host_ns\n";
        csv += "row,rel_press_ms,seq,serial,repeat,units,present_dt_ms,gpu_ms,commit_to_gpu_end_ms,game_frame,interp_alpha,step,clock_ms,"
               "frame_ms,game_ms,render_ms,iop_ms,cam_x,cam_y,cam_z,fwd_x,fwd_y,fwd_z,up_x,up_y,up_z,yaw_deg,pitch_deg,fov,cam_alpha,"
               "cam_beta,cam_mode,mouse,dup,d_fwd_deg,d_up_deg,d_pos,jerk_deg,ply_x,ply_y,ply_z,in_vehicle,host_ns,present_host_ns\n";
        for (size_t i = 0; i < rows.size(); ++i)
        {
            const Row &r = rows[i];
            if (!r.g)
                continue;
            const int64_t hostNs = r.hasPresent ? r.p.hostStartNs : r.g->hostNs;
            const double gpuMs = r.hasPresent && r.p.gpuStartNs > 0 && r.p.gpuEndNs > r.p.gpuStartNs ? (r.p.gpuEndNs - r.p.gpuStartNs) / 1e6 : -1.0;
            const double c2g = r.hasPresent && r.p.commitNs > 0 && r.p.gpuEndNs > r.p.commitNs ? (r.p.gpuEndNs - r.p.commitNs) / 1e6 : -1.0;
            csv += fmt("%zu,%.3f,%llu,%llu,%d,%d,%.3f,%.3f,%.3f,%llu,%.3f,%.4f,%u,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,"
                       "%.4f,%.4f,%.2f,%.5f,%.5f,%d,%d,%d,%.5f,%.5f,%.5f,%.5f,%.3f,%.3f,%.3f,%d,%lld,%lld\n",
                       i, pressNs ? (hostNs - pressNs) / 1e6 : 0.0, r.hasPresent ? static_cast<unsigned long long>(r.p.seq) : 0ull,
                       r.hasPresent ? static_cast<unsigned long long>(r.p.serial) : 0ull, r.hasPresent && r.p.repeat ? 1 : 0,
                       r.hasPresent ? r.p.units : -1, r.hasPresent ? r.p.dtMs : -1.0, gpuMs, c2g,
                       static_cast<unsigned long long>(r.g->frame), r.alpha, r.g->step, r.g->clockMs, r.g->frameMs, r.g->gameMs,
                       r.g->renderMs, r.g->iopMs, r.pos.x, r.pos.y, r.pos.z, r.fwd.x, r.fwd.y, r.fwd.z, r.up.x, r.up.y, r.up.z, r.yaw,
                       r.pitch, r.g->fov, r.g->alpha, r.g->beta, static_cast<int>(r.g->mode), static_cast<int>(r.g->mouse), r.dup ? 1 : 0, r.dFwd, r.dUp,
                       r.dPos, r.jerk, r.g->ply[0], r.g->ply[1], r.g->ply[2], static_cast<int>(r.g->inVeh), static_cast<long long>(r.g->hostNs),
                       static_cast<long long>(r.hasPresent ? r.p.hostStartNs : 0));
        }
        summary = s;
        return true;
    }

    void install(PS2Runtime &runtime)
    {
        const bool want = sa_env::defaultOn("PS2X_JITTER_REC");
        ps2control::addCommand("jitter", [](const std::string &args, ps2control::Reply reply) {
            if (!g_on)
                return reply("jitter recorder off (PS2X_JITTER_REC=0)");
            std::string csv, summary;
            const int64_t t0 = nowNs();
            const SnapshotPtr snap = snapshot();
            const int64_t t1 = nowNs();
            if (!snap || !build(*snap, csv, summary, 0))
                return reply("jitter recorder: nothing recorded yet");
            const int64_t t2 = nowNs();
            summary += fmt("cost: record() per game frame mean %.2f us, max %.1f us over %llu frames; snapshot %.3f ms (main thread at F9), format %.3f ms (writer thread), csv %zu bytes\n",
                                g_frames ? g_recNs / 1e3 / g_frames : 0.0, g_recMaxNs / 1e3, static_cast<unsigned long long>(g_frames), (t1 - t0) / 1e6,
                                (t2 - t1) / 1e6, csv.size());
            if (args.rfind("dump ", 0) == 0)
            {
                const std::string path = args.substr(5);
                std::ofstream f(path, std::ios::binary);
                if (!f)
                    return reply("error: cannot write " + path);
                f << csv;
                return reply("ok " + path + fmt(" snapshot_ms=%.3f format_ms=%.3f", (t1 - t0) / 1e6, (t2 - t1) / 1e6));
            }
            std::string one;
            for (char c : summary)
                one += c == '\n' ? std::string(" ;; ") : std::string(1, c);
            reply(one);
        });
        if (!want)
        {
            std::fprintf(stderr, "[jitter] recorder off (PS2X_JITTER_REC=0)\n");
            return;
        }
        g_ram = runtime.memory().getRDRAM();
        g_orig = runtime.lookupFunction(kFnCameraProcess);
        if (!g_orig)
        {
            std::fprintf(stderr, "[jitter] CCamera::Process not found: recorder off\n");
            return;
        }
        g_ring.assign(kRing, Rec{});
        if (!runtime.replaceFunction(kFnCameraProcess, &cameraProcessHook))
        {
            std::fprintf(stderr, "[jitter] cannot hook CCamera::Process: recorder off\n");
            return;
        }
        g_on = true;
    }
}
