// Frame interpolation pairing (interp_pair.h): the new pairing against the reference (the pairing as it was in gs_hw.cpp before the
// early-out / float-distance speed-up, copied here), on a synthetic street of up to 6000 draws, and its speed.
//   clang++ -O2 -std=c++20 -I third_party/PS2Recomp/ps2xRuntime/src/lib/gs tests/interp_pair/check.cpp -o /tmp/interp_pair_check
//   /tmp/interp_pair_check [draws=6000] [frames=40]            (tools/interp_pair_check.py builds and runs it)
//   /tmp/interp_pair_check --dump FILE                          replay an SA_INTERP_DUMP file: same checks and timings
#include "interp_pair.h"
#include "interp_pair_ref.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>

using namespace interppair;

namespace ref
{
    static double deltaErr(const double D[16], const float *prev, const float *cur)
    {
        double P[16], Q[16], sc = 1e-3, e = 0.0;
        for (int i = 0; i < 16; ++i)
            P[i] = prev[i];
        mul4(D, P, Q);
        for (int i = 0; i < 16; ++i)
            sc = std::max(sc, std::fabs(double(cur[i])));
        for (int i = 0; i < 16; ++i)
            e = std::max(e, std::fabs(Q[i] - double(cur[i])));
        return e / sc;
    }
    static bool estimate(const std::vector<Entry> &held, const std::vector<Entry> &cur, double D[16], uint64_t &inliers, uint64_t &uniq)
    {
        std::vector<std::pair<uint64_t, uint32_t>> hk, ck;
        for (uint32_t j = 0; j < held.size(); ++j)
            if (held[j].valid)
                hk.emplace_back(held[j].strict, j);
        for (uint32_t i = 0; i < cur.size(); ++i)
            if (cur[i].valid)
                ck.emplace_back(cur[i].strict, i);
        std::sort(hk.begin(), hk.end());
        std::sort(ck.begin(), ck.end());
        std::vector<std::pair<uint32_t, uint32_t>> pairs;
        for (size_t a = 0; a < ck.size(); ++a)
        {
            if ((a > 0 && ck[a - 1].first == ck[a].first) || (a + 1 < ck.size() && ck[a + 1].first == ck[a].first))
                continue;
            auto it = std::lower_bound(hk.begin(), hk.end(), std::make_pair(ck[a].first, uint32_t(0)));
            if (it == hk.end() || it->first != ck[a].first || (it + 1 != hk.end() && (it + 1)->first == ck[a].first))
                continue;
            pairs.emplace_back(ck[a].second, it->second);
        }
        uniq = pairs.size();
        inliers = 0;
        if (pairs.size() < 4)
            return false;
        const size_t tries = std::min<size_t>(16, pairs.size());
        for (size_t t = 0; t < tries; ++t)
        {
            const auto &pr = pairs[(t * pairs.size()) / tries];
            double P[16], C[16], Pi[16], Dk[16];
            for (int i = 0; i < 16; ++i)
                P[i] = held[pr.second].c[i], C[i] = cur[pr.first].c[i];
            if (!inv4(P, Pi))
                continue;
            mul4(C, Pi, Dk);
            uint64_t n = 0;
            for (const auto &q : pairs)
                n += deltaErr(Dk, held[q.second].c, cur[q.first].c) < 2e-3;
            if (n > inliers)
                inliers = n, std::memcpy(D, Dk, sizeof(Dk));
        }
        return inliers >= 4 && inliers * 3 >= pairs.size();
    }
    // the pairing exactly as gs_hw.cpp had it (hypot distances, full matrix error for every candidate)
    static void pair(const std::vector<Entry> &held, const std::vector<Entry> &cur, std::vector<int> &matchIdx, uint64_t &verified, uint64_t &strict,
                     uint64_t &loose, uint64_t &rejected, uint64_t &ambiguous, bool &haveDOut)
    {
        matchIdx.assign(cur.size(), -1);
        std::vector<uint8_t> used(held.size(), 0), rej(cur.size(), 0);
        verified = strict = loose = rejected = ambiguous = 0;
        double camD[16] = {};
        uint64_t dIn = 0, dUniq = 0;
        const bool haveD = !held.empty() && estimate(held, cur, camD, dIn, dUniq);
        haveDOut = haveD;
        if (held.empty())
            return;
        std::vector<std::pair<uint64_t, uint32_t>> idx;
        for (int pass = 0; pass < 2; ++pass)
        {
            idx.clear();
            for (uint32_t j = 0; j < held.size(); ++j)
                if (held[j].valid && !used[j])
                    idx.emplace_back(pass == 0 ? held[j].strict : held[j].loose, j);
            std::sort(idx.begin(), idx.end());
            for (size_t i = 0; i < cur.size(); ++i)
            {
                const Entry &e = cur[i];
                if (!e.valid || matchIdx[i] >= 0 || (pass == 1 && rej[i]))
                    continue;
                const uint64_t key = pass == 0 ? e.strict : e.loose;
                auto it = std::lower_bound(idx.begin(), idx.end(), std::make_pair(key, uint32_t(0)));
                int best = -1, bestV = -1;
                float bestD = 0.0f, secondD = 1e30f;
                double bestVE = 2e-3;
                for (; it != idx.end() && it->first == key; ++it)
                {
                    if (used[it->second])
                        continue;
                    const Entry &p = held[it->second];
                    const float d = std::hypot(e.sx - p.sx, e.sy - p.sy);
                    if (best < 0 || d < bestD)
                        secondD = bestD < secondD && best >= 0 ? bestD : secondD, best = static_cast<int>(it->second), bestD = d;
                    else if (d < secondD)
                        secondD = d;
                    if (haveD)
                    {
                        const double ve = deltaErr(camD, p.c, e.c);
                        if (ve < bestVE)
                            bestVE = ve, bestV = static_cast<int>(it->second);
                    }
                }
                if (best < 0)
                    continue;
                if (bestV >= 0)
                {
                    ++verified;
                    best = bestV;
                    bestD = std::hypot(e.sx - held[best].sx, e.sy - held[best].sy);
                    secondD = 1e30f;
                }
                if (secondD < 1e29f && secondD < 3.0f * bestD + 6.0f)
                    ++ambiguous;
                const Entry &p = held[best];
                if ((bestV < 0 && bestD > 128.0f) || std::fabs(e.w - p.w) > 15.0f)
                {
                    ++rejected;
                    if (pass == 0)
                        rej[i] = 1;
                    continue;
                }
                used[best] = 1;
                matchIdx[i] = best;
                (pass == 0 ? strict : loose) += 1;
            }
        }
    }
}

// ---- a synthetic street --------------------------------------------------------------------------------------------------------
struct Mat
{
    double m[16]; // column-major
};
static Mat ident() { Mat a{}; a.m[0] = a.m[5] = a.m[10] = a.m[15] = 1; return a; }
static Mat mul(const Mat &a, const Mat &b) { Mat o; mul4(a.m, b.m, o.m); return o; }
static Mat translate(double x, double y, double z) { Mat a = ident(); a.m[12] = x; a.m[13] = y; a.m[14] = z; return a; }
static Mat rotZ(double t) { Mat a = ident(); a.m[0] = std::cos(t); a.m[1] = std::sin(t); a.m[4] = -std::sin(t); a.m[5] = std::cos(t); return a; }
static Mat persp(double f, double n, double fa)
{
    Mat a{};
    a.m[0] = f; a.m[5] = f * 1.78; a.m[10] = (fa + n) / (fa - n); a.m[11] = 1; a.m[14] = -2 * fa * n / (fa - n);
    return a;
}

struct Obj
{
    int mesh;
    Mat W;
    double vx = 0, vy = 0; // m / frame (peds, cars)
    bool transient;
    int cls;
};

static void describe(const std::vector<Obj> &objs, const Mat &VP, std::vector<Entry> &out, uint64_t tag)
{
    out.assign(objs.size(), Entry{});
    for (size_t i = 0; i < objs.size(); ++i)
    {
        const Obj &o = objs[i];
        Mat W = o.W;
        Mat M = mul(VP, W);
        Entry &e = out[i];
        for (int k = 0; k < 16; ++k)
            e.c[k] = float(M.m[k]);
        const double X = M.m[12], Y = M.m[13], Wc = M.m[15];
        if (!(Wc > 0.05))
            continue;
        e.sx = float(X / Wc * 640), e.sy = float(Y / Wc * 360), e.w = float(Wc);
        e.strict = e.loose = (uint64_t(o.mesh) + 1) * 0x9e3779b97f4a7c15ull ^ tag;
        if (o.cls == 2) // a skinned ped: loose key only matches by mesh, strict by mesh too (vertices change)
            e.strict = e.loose;
        e.cls = uint8_t(o.cls & 1);
        e.valid = true;
    }
}

// Rows of copies of one mesh far from the camera (view distance 300 %: fence sections, lamps, houses 8-30 m apart at 200-1300 m), objects
// coming into view and leaving between frames (their own previous draw missing): a draw whose own copy is missing must not take a
// neighbour's (the lerp would slide it in from there). Counts pairings that are not the same object.
static void churnTest(const Params &prm, const char *label, int nObjs, std::vector<std::vector<Entry>> *keep = nullptr)
{
    std::mt19937 rng(11);
    std::uniform_real_distribution<double> U(0, 1);
    std::vector<Obj> objs;
    std::vector<int> id;
    for (int row = 0; row < 8; ++row)
        for (int k = 0; k < nObjs / 8; ++k)
        {
            Obj o{row, translate(-60 + row * 17 + (row & 1 ? 3 : 0), 0, 30 + k * 0.8 + U(rng) * 0.4), 0, 0, true, 1};
            objs.push_back(o);
        }
    for (int u = 0; u < 60; ++u) // ground pieces, each its own mesh: they give the camera delta
        objs.push_back(Obj{100 + u, translate(-80 + U(rng) * 160, 0, 20 + U(rng) * 400), 0, 0, true, 1});
    Scratch scratch;
    Result res;
    Stats st;
    std::vector<Entry> prevE, curE;
    std::vector<int> prevId, curId;
    uint64_t pairs = 0, wrong = 0, missingOwn = 0, took = 0, dFrames = 0, verifiedN = 0;
    for (int f = 0; f < 30; ++f)
    {
        Mat V = mul(rotZ(0.003 * f), translate(0.05 * f, 0, -1.0 * f));
        Mat VP = mul(persp(1.3, 1.0, 600), V);
        std::vector<Obj> vis;
        curId.clear();
        for (size_t i = 0; i < objs.size(); ++i)
            if (objs[i].mesh >= 100 || U(rng) < 0.93)
                vis.push_back(objs[i]), curId.push_back(int(i));
        describe(vis, VP, curE, 0);
        if (f > 0)
        {
            pairDraws(prevE, curE, true, prm, scratch, res, st);
            dFrames += st.haveD, verifiedN += st.verified;
            if (st.haveD && f == 5)
                for (size_t i = 0; i < curE.size() && i < 4000; i += 97)
                    for (size_t j = 0; j < prevE.size(); ++j)
                        if (prevId[j] == curId[i])
                            std::printf("  own err %.2e (w %.1f)\n", deltaErr(res.camD, prevE[j].c, curE[i].c), curE[i].w);
            for (size_t i = 0; i < curE.size(); ++i)
            {
                const int j = res.matchIdx[i];
                bool ownThere = false;
                for (int q : prevId)
                    ownThere |= q == curId[i];
                missingOwn += !ownThere;
                if (j >= 0)
                {
                    ++pairs;
                    if (prevId[size_t(j)] != curId[i])
                        ++wrong, took += !ownThere;
                }
            }
        }
        prevE = curE;
        prevId = curId;
        if (keep)
            keep->push_back(curE);
    }
    std::printf("churn %-28s draws %d: pairings %llu, WRONG object %llu, of them for a draw whose own was missing %llu (draws without own %llu), frames with D %llu, verified %llu\n", label, nObjs,
                (unsigned long long)pairs, (unsigned long long)wrong, (unsigned long long)took, (unsigned long long)missingOwn, (unsigned long long)dFrames, (unsigned long long)verifiedN);
}


// ---- the shipped pairing against the frozen copy (interp_pair_ref.h), result for result -------------------------------------------
static bool sameStats(const Stats &a, const interppairref::Stats &b)
{
    if (a.total != b.total || a.strict != b.strict || a.loose != b.loose || a.rejected != b.rejected || a.ambiguous != b.ambiguous ||
        a.verified != b.verified || a.changed != b.changed || a.dIn != b.dIn || a.dUniq != b.dUniq || a.guarded != b.guarded ||
        a.haveD != b.haveD || a.errSum != b.errSum || a.errMax != b.errMax)
        return false;
    for (int k = 0; k < 2; ++k)
    {
        if (a.clsValid[k] != b.clsValid[k] || a.clsVerified[k] != b.clsVerified[k] || a.clsNearest[k] != b.clsNearest[k] || a.clsNone[k] != b.clsNone[k])
            return false;
        for (int j = 0; j < 3; ++j)
            if (a.nearestErr[k][j] != b.nearestErr[k][j])
                return false;
    }
    return true;
}

// mode 0: fast, chained, keys made inside; 1: fast, chained, the current frame's keys made by the caller (the producer thread);
// 2: fast, not chained; 3: Params::fast = false. Returns the number of frames whose result differs from the frozen pairing's
static uint64_t compareFrozen(const std::vector<std::vector<Entry>> &frames, const char *label, double fit, double fb, bool verifyFirst, bool detail,
                              bool useDelta, int mode, double *tNew = nullptr, double *tRef = nullptr)
{
    Params p;
    p.fit = fit, p.fallbackErr = fb, p.verifyFirst = verifyFirst, p.detailStats = detail, p.useDelta = useDelta;
    p.fast = mode != 3, p.chain = mode <= 1;
    interppairref::Params rp;
    rp.fit = fit, rp.fallbackErr = fb, rp.verifyFirst = verifyFirst, rp.detailStats = detail, rp.useDelta = useDelta;
    Scratch s;
    interppairref::Scratch rs;
    Result res;
    interppairref::Result rr;
    Stats st;
    interppairref::Stats rst;
    KeyVec keys;
    uint64_t bad = 0;
    for (size_t f = 0; f < frames.size(); ++f)
    {
        const bool haveHeld = f > 0;
        static const std::vector<Entry> none;
        const std::vector<Entry> &held = haveHeld ? frames[f - 1] : none;
        auto t0 = std::chrono::steady_clock::now();
        if (mode == 1)
        {
            sortedStrictKeys(frames[f], keys);
            t0 = std::chrono::steady_clock::now(); // the producer's part is not the pairing's
        }
        pairDraws(held, frames[f], haveHeld, p, s, res, st, mode == 1 ? &keys : nullptr);
        auto t1 = std::chrono::steady_clock::now();
        interppairref::pairDraws(held, frames[f], haveHeld, rp, rs, rr, rst);
        auto t2 = std::chrono::steady_clock::now();
        if (tNew)
            *tNew += std::chrono::duration<double, std::micro>(t1 - t0).count(), *tRef += std::chrono::duration<double, std::micro>(t2 - t1).count();
        const bool same = res.matchIdx == rr.matchIdx && res.shifts == rr.shifts && res.any == rr.any && std::memcmp(res.camD, rr.camD, sizeof(res.camD)) == 0 &&
                          sameStats(st, rst);
        if (!same)
        {
            if (!bad)
                std::printf("  %s: frame %zu differs\n", label, f);
            ++bad;
        }
    }
    return bad;
}

// prevByCamera (GROUNDGAP): an unpaired static draw placed by the camera's motion lands on the matrix and clip rows it had a frame ago
static uint64_t camFillTest()
{
    uint64_t bad = 0;
    const Mat P = persp(1.2, 0.1, 400.0);
    const Mat Vprev = mul(rotZ(0.03), translate(-3, 2, 5)), Vcur = mul(rotZ(0.05), translate(-3.4, 2.1, 4.7));
    const Mat W = mul(translate(40, -12, 3), rotZ(0.7));
    const Mat Mp = mul(mul(P, Vprev), W), Mc = mul(mul(P, Vcur), W);
    Mat VPp = mul(P, Vprev), VPc = mul(P, Vcur), VPpi, D, Di;
    inv4(VPp.m, VPpi.m);
    D = mul(VPc, VPpi);
    inv4(D.m, Di.m);
    const float a = 1.0025f, b = -0.2f; // clip rows of a clip loop: z = a * w (+ b on the last column), w = the matrix' w row
    for (int clipLoop = 0; clipLoop < 2; ++clipLoop)
    {
        float cur[16], clipCur[16] = {}, clipPrev[16] = {}, out[32];
        for (int i = 0; i < 16; ++i)
            cur[i] = float(Mc.m[i]);
        for (int c = 0; c < 4; ++c)
        {
            if (clipLoop)
            {
                clipCur[c * 4 + 3] = cur[c * 4 + 3], clipCur[c * 4 + 2] = a * cur[c * 4 + 3] + (c == 3 ? b : 0.0f);
                clipPrev[c * 4 + 3] = float(Mp.m[c * 4 + 3]), clipPrev[c * 4 + 2] = a * float(Mp.m[c * 4 + 3]) + (c == 3 ? b : 0.0f);
            }
        }
        if (!clipLoop)
            clipCur[15] = clipPrev[15] = 1.0f;
        if (!prevByCamera(Di.m, cur, clipCur, out))
            ++bad;
        double err = 0.0;
        for (int i = 0; i < 16; ++i)
            err = std::max({err, std::fabs(out[i] - Mp.m[i]) / matScale(cur), std::fabs(out[16 + i] - clipPrev[i]) / matScale(cur)});
        bad += err > 1e-5;
        std::printf("camera fill (%s loop): largest relative error against the previous frame's matrix / clip rows %.2g\n", clipLoop ? "clip" : "plain", err);
    }
    return bad;
}

int main(int argc, char **argv)
{
    uint64_t frozenBad = camFillTest();
    int nDraws = 6000, nFrames = 40;
    std::string dumpFile;
    for (int i = 1; i < argc; ++i)
    {
        if (std::string(argv[i]) == "--dump" && i + 1 < argc)
            dumpFile = argv[++i];
        else if (i == 1)
            nDraws = std::atoi(argv[i]);
        else if (i == 2)
            nFrames = std::atoi(argv[i]);
    }
    std::vector<std::vector<Entry>> frames;
    if (!dumpFile.empty())
    {
        FILE *f = std::fopen(dumpFile.c_str(), "rb");
        if (!f)
            return std::printf("cannot open %s\n", dumpFile.c_str()), 2;
        uint32_t n;
        while (std::fread(&n, 4, 1, f) == 1)
        {
            std::vector<Entry> v(n);
            if (std::fread(v.data(), sizeof(Entry), n, f) != n)
                break;
            frames.push_back(std::move(v));
        }
        std::fclose(f);
    }
    else
    {
        std::mt19937 rng(7);
        std::uniform_real_distribution<double> U(0, 1);
        std::vector<Obj> objs;
        const int groups[][3] = {{6, 120, 0}, {200, 1, 0}, {5, 150, 0}, {4, 300, 0}, {3, 400, 0}, {1, 60, 1}}; // meshes, copies per mesh
        // road / ground pieces, lamp rows, fences, palms, houses, then many unique meshes
        int mesh = 0;
        for (int g = 0; g < 5 && int(objs.size()) < nDraws; ++g)
            for (int m = 0; m < groups[g][0]; ++m, ++mesh)
                for (int c = 0; c < groups[g][1] && int(objs.size()) < nDraws; ++c)
                {
                    const double x = (U(rng) - 0.5) * 400, y = 8 + U(rng) * 250;
                    objs.push_back({mesh, translate(x, y, -1 + U(rng) * 8) , 0, 0, true, 1});
                }
        // moving things: peds / cars with a loose key
        for (int c = 0; c < 80; ++c)
            objs.push_back({mesh, translate((U(rng) - 0.5) * 100, 8 + U(rng) * 80, 0), (U(rng) - 0.5) * 0.15, (U(rng) - 0.5) * 0.15, true, 3});
        while (int(objs.size()) < nDraws)
            objs.push_back({mesh++, translate((U(rng) - 0.5) * 400, 8 + U(rng) * 250, 0), 0, 0, U(rng) < 0.5, int(U(rng) < 0.5)});
        for (int f = 0; f < nFrames; ++f)
        {
            // the camera drives forward 0.9 m a frame and yaws a little
            Mat V = mul(rotZ(0.004 * f), translate(0.1 * f, -0.9 * f, 0));
            Mat VP = mul(persp(1.3, 0.3, 1350), V);
            for (Obj &o : objs)
                if (o.cls == 3)
                {
                    o.W.m[12] += o.vx, o.W.m[13] += o.vy;
                }
            std::vector<Entry> e;
            describe(objs, VP, e, 0);
            frames.push_back(std::move(e));
        }
    }
    {
        Params old;
        old.fit = 2e-3, old.fallbackErr = 0.0, old.verifyFirst = false;
        Params fit;
        fit.fallbackErr = 0.0, fit.verifyFirst = false;
        Params first;
        first.fallbackErr = 0.0;
        Params both;
        for (int n : {800, 4000})
        {
            churnTest(old, "fit 2e-3, no guard (before)", n);
            churnTest(fit, "fit 2e-4", n);
            churnTest(first, "fit 2e-4 + verified first", n);
            std::vector<std::vector<Entry>> kept;
            churnTest(both, "... + fallback guard (new)", n, &kept);
            for (int mode = 0; mode < 4; ++mode)
                frozenBad += compareFrozen(kept, "churn", 2e-4, 5e-2, true, mode == 2, true, mode);
        }
    }
    std::printf("frames %zu, draws per frame %zu\n", frames.size(), frames.empty() ? 0 : frames[1 % frames.size()].size());
    {   // the shipped pairing (all modes, the parameter variants) against the frozen copy of the pairing before the host-side speed-up
        const char *modes[] = {"fast, chained", "fast, chained, keys from the caller", "fast, not chained", "fast = false"};
        for (int mode = 0; mode < 4; ++mode)
        {
            uint64_t bad = 0, runs = 0;
            for (bool detail : {false, true})
                for (bool useDelta : {true, false})
                    for (double fb : {5e-2, 0.0})
                    {
                        bad += compareFrozen(frames, modes[mode], 2e-4, fb, true, detail, useDelta, mode);
                        runs += frames.size();
                    }
            bad += compareFrozen(frames, modes[mode], 2e-3, 0.0, false, false, true, mode);
            runs += frames.size();
            double tN = 0, tR = 0;
            compareFrozen(frames, modes[mode], 2e-4, 5e-2, true, false, true, mode, &tN, &tR);
            std::printf("frozen pairing vs %-36s: %llu of %llu frame results differ; per frame %.0f us against %.0f us (%.2fx)\n", modes[mode],
                        (unsigned long long)bad, (unsigned long long)runs, tN / frames.size(), tR / frames.size(), tR / std::max(tN, 1.0));
            frozenBad += bad;
        }
    }
    Scratch scratch;
    Result res;
    Stats st;
    Params prm;
    prm.fit = 2e-3, prm.fallbackErr = 0.0, prm.verifyFirst = false; // the reference pairing has none of the changes
    double tNew = 0, tRef = 0, tNewMax = 0;
    uint64_t mism = 0, frameN = 0, totalVerified = 0, totalPairs = 0, statMism = 0;
    std::vector<int> refIdx;
    Params dflt; // the pairing as shipped: fit 2e-4, verified first, fallback guard
    Result res2;
    Stats st2;
    uint64_t diffPairs = 0, diffMoved = 0, dropped = 0, gained = 0, drawsTotal = 0;
    double slideSum = 0, slideMax = 0;
    for (size_t f = 1; f < frames.size(); ++f)
    {
        auto t0 = std::chrono::steady_clock::now();
        pairDraws(frames[f - 1], frames[f], true, prm, scratch, res, st);
        auto t1 = std::chrono::steady_clock::now();
        uint64_t v, s, l, r, a;
        bool hd;
        ref::pair(frames[f - 1], frames[f], refIdx, v, s, l, r, a, hd);
        auto t2 = std::chrono::steady_clock::now();
        const double dn = std::chrono::duration<double, std::micro>(t1 - t0).count(), dr = std::chrono::duration<double, std::micro>(t2 - t1).count();
        tNew += dn, tRef += dr, tNewMax = std::max(tNewMax, dn);
        for (size_t i = 0; i < refIdx.size(); ++i)
            mism += refIdx[i] != res.matchIdx[i];
        statMism += (v != st.verified) + (s != st.strict) + (l != st.loose) + (r != st.rejected) + (hd != st.haveD);
        pairDraws(frames[f - 1], frames[f], true, dflt, scratch, res2, st2);
        for (size_t i = 0; i < refIdx.size(); ++i)
        {
            if (!frames[f][i].valid)
                continue;
            ++drawsTotal;
            const int a = res.matchIdx[i], b = res2.matchIdx[i];
            if (a == b)
                continue;
            ++diffPairs;
            if (a >= 0 && b >= 0)
            {
                const double d = std::hypot(frames[f - 1][size_t(a)].sx - frames[f - 1][size_t(b)].sx, frames[f - 1][size_t(a)].sy - frames[f - 1][size_t(b)].sy);
                slideSum += d, slideMax = std::max(slideMax, d), ++diffMoved;
            }
            else if (b < 0)
                ++dropped;
            else
                ++gained;
        }
        totalVerified += st.verified;
        totalPairs += st.strict + st.loose;
        ++frameN;
    }
    std::printf("pairs %llu (verified by the camera's motion %llu)\n", (unsigned long long)totalPairs, (unsigned long long)totalVerified);
    std::printf("different pairings against the reference: %llu, different counters: %llu\n", (unsigned long long)mism, (unsigned long long)statMism);
    std::printf("shipped pairing (fit 2e-4, verified first, guard) against the earlier one (fit 2e-3, in order, no guard) on the same frames: %llu of %llu draws paired differently;\n"
                "   both paired but to different previous draws %llu (their previous positions %.1f px apart on average, %.0f at most), now unpaired (drawn as recorded) %llu, newly paired %llu\n",
                (unsigned long long)diffPairs, (unsigned long long)drawsTotal, (unsigned long long)diffMoved, diffMoved ? slideSum / double(diffMoved) : 0.0, slideMax,
                (unsigned long long)dropped, (unsigned long long)gained);
    std::printf("time per frame: new %.0f us (max %.0f), reference %.0f us, %.1fx\n", tNew / frameN, tNewMax, tRef / frameN, tRef / std::max(tNew, 1.0));
    return mism || statMism || frozenBad ? 1 : 0;
}
