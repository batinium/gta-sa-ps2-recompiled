// FROZEN COPY of interp_pair.h before the host-side speed-up of the pairing (commit b96d2d88): the reference the shipped pairing is
// compared against, result for result (tests/interp_pair/check.cpp). Do not edit.
// [sa] Frame interpolation: pairing of this frame's native draws with the previous frame's (pure functions, no GS state, so a
// test can run them on synthetic scenes: tests/interp_pair, tools/interp_pair_check.py).
//
// Rule (unchanged by this file's move out of gs_hw.cpp): a draw is paired with a draw of the previous frame that has the same key.
// 1. D, the camera's own motion, follows from the draws that are the only one of their key in both frames (M_cur = D * M_prev for
//    a static object, M = VP * W); the pairing whose matrix fits D (relative error < 2e-3, the smallest) wins, whatever its screen
//    shift is.
// 2. else the nearest on screen (same key, within maxPx and maxDw), pass 1 by the strict key, pass 2 by the loose key.
// Speed: the matrix test stops at the first element past the bound (the error is the maximum over the elements, so the verdict is
// the same) and starts with the translation column, where candidates differ most; distances compare as floats.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

namespace interppairref
{
    using Entry = ::interppair::Entry; // unchanged by the speed-up (interp_pair.h must be included first)

    struct Params
    {
        float maxPx = 128.0f, maxDw = 15.0f;
        bool useDelta = true;
        bool detailStats = false; // the counters that need the nearest-on-screen pairing as well (SA_INTERP_LOG=2)
        // relative matrix error that counts as "the camera's motion explains it". Measured on a real scene (tests/interp_pair/margin.cpp): the
        // true pairing is below 1e-4 in 99.97 % of the draws (below 1e-5 in 97 %), but the SECOND best copy of the mesh is below 2e-3 in
        // 17-27 % of the draws with several copies and never below 2e-4: 2e-3 let a neighbouring copy pass for a draw whose own was missing
        double fit = 2e-4;
        // a position-only pairing among several copies of a mesh is kept only when its matrix is this near D * previous (a mover:
        // a ped, a car); a neighbouring copy of a static mesh is far from it and the draw is drawn as recorded instead of sliding
        // in from the neighbour. 0 = accept every nearest pairing (the earlier rule)
        double fallbackErr = 5e-2;
        bool verifyFirst = true;
    };

    struct Stats
    {
        uint64_t total = 0, strict = 0, loose = 0, rejected = 0, ambiguous = 0, verified = 0, changed = 0, dIn = 0, dUniq = 0, guarded = 0;
        double errSum = 0.0, errMax = 0.0;
        bool haveD = false;
        // per class (Entry::cls): valid draws, paired by the camera's motion, paired only by position, not paired
        uint64_t clsValid[2] = {}, clsVerified[2] = {}, clsNearest[2] = {}, clsNone[2] = {};
        // position-only pairings, how far their matrix is from D * previous (relative error): < 2e-2, < 1e-1, more
        uint64_t nearestErr[2][3] = {};
    };

    struct Scratch
    {
        std::vector<std::pair<uint64_t, uint32_t>> hk, ck, keyIndex;
        std::vector<std::pair<uint32_t, uint32_t>> pairs;
        std::vector<uint8_t> keyUsed, rejectedStrict;
        std::vector<std::pair<double, uint32_t>> byS;
        std::vector<double> pairScale;
    };

    struct Result
    {
        std::vector<int> matchIdx;  // per current draw: the previous frame's draw it is paired with, -1 none
        std::vector<float> shifts;  // screen shift of the strict pairings
        double camD[16] = {};
        bool any = false;
    };

    inline bool inv4(const double m[16], double o[16])
    { // column-major 4x4 inverse (cofactors); false when singular
        double inv[16];
        inv[0] = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] - m[9] * m[6] * m[15] + m[9] * m[7] * m[14] + m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
        inv[4] = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] + m[8] * m[6] * m[15] - m[8] * m[7] * m[14] - m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
        inv[8] = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] - m[8] * m[5] * m[15] + m[8] * m[7] * m[13] + m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
        inv[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] + m[8] * m[5] * m[14] - m[8] * m[6] * m[13] - m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
        inv[1] = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] + m[9] * m[2] * m[15] - m[9] * m[3] * m[14] - m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
        inv[5] = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] - m[8] * m[2] * m[15] + m[8] * m[3] * m[14] + m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
        inv[9] = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] + m[8] * m[1] * m[15] - m[8] * m[3] * m[13] - m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
        inv[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] - m[8] * m[1] * m[14] + m[8] * m[2] * m[13] + m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
        inv[2] = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] - m[5] * m[2] * m[15] + m[5] * m[3] * m[14] + m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
        inv[6] = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] + m[4] * m[2] * m[15] - m[4] * m[3] * m[14] - m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
        inv[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] - m[4] * m[1] * m[15] + m[4] * m[3] * m[13] + m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
        inv[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] + m[4] * m[1] * m[14] - m[4] * m[2] * m[13] - m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
        inv[3] = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] + m[5] * m[2] * m[11] - m[5] * m[3] * m[10] - m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
        inv[7] = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] - m[4] * m[2] * m[11] + m[4] * m[3] * m[10] + m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
        inv[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] + m[4] * m[1] * m[11] - m[4] * m[3] * m[9] - m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
        inv[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] - m[4] * m[1] * m[10] + m[4] * m[2] * m[9] + m[8] * m[1] * m[6] - m[8] * m[2] * m[5];
        const double det = m[0] * inv[0] + m[1] * inv[4] + m[2] * inv[8] + m[3] * inv[12];
        if (!(std::fabs(det) > 1e-30))
            return false;
        for (int i = 0; i < 16; ++i)
            o[i] = inv[i] / det;
        return true;
    }

    inline void mul4(const double a[16], const double b[16], double o[16])
    { // column-major o = a * b
        for (int c = 0; c < 4; ++c)
            for (int r = 0; r < 4; ++r)
            {
                double v = 0.0;
                for (int k = 0; k < 4; ++k)
                    v += a[k * 4 + r] * b[c * 4 + k];
                o[c * 4 + r] = v;
            }
    }

    // the scale a matrix' error is measured against
    inline double matScale(const float *cur)
    {
        double sc = 1e-3;
        for (int i = 0; i < 16; ++i)
            sc = std::max(sc, std::fabs(double(cur[i])));
        return sc;
    }

    // relative distance of D * prev from cur: the exact value when it is below `bound`, else some value >= bound (the maximum
    // over the elements only grows, so it stops at the first element that reaches it)
    inline double deltaErrBelow(const double D[16], const float *prev, const float *cur, double sc, double bound)
    {
        static const int order[16] = {12, 13, 14, 15, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
        const double limit = bound * sc * (1.0 + 1e-12); // stops only when the error is surely past the bound
        double e = 0.0;
        for (int n = 0; n < 16; ++n)
        {
            const int idx = order[n], c = idx >> 2, r = idx & 3;
            const double v = ((D[r] * double(prev[c * 4]) + D[4 + r] * double(prev[c * 4 + 1])) + D[8 + r] * double(prev[c * 4 + 2])) + D[12 + r] * double(prev[c * 4 + 3]);
            e = std::max(e, std::fabs(v - double(cur[idx])));
            if (e > limit)
                return e / sc;
        }
        return e / sc;
    }

    inline double deltaErr(const double D[16], const float *prev, const float *cur)
    {
        return deltaErrBelow(D, prev, cur, matScale(cur), 1e300);
    }

    // D from the unique pairings (same strict key once in each frame); false when too few agree
    inline bool estimateCameraDelta(const std::vector<Entry> &held, const std::vector<Entry> &cur, Scratch &s, double fit, double D[16],
                                    uint64_t &inliers, uint64_t &uniq)
    {
        s.hk.clear();
        s.ck.clear();
        s.pairs.clear();
        s.pairScale.clear();
        for (uint32_t j = 0; j < held.size(); ++j)
            if (held[j].valid)
                s.hk.emplace_back(held[j].strict, j);
        for (uint32_t i = 0; i < cur.size(); ++i)
            if (cur[i].valid)
                s.ck.emplace_back(cur[i].strict, i);
        std::sort(s.hk.begin(), s.hk.end());
        std::sort(s.ck.begin(), s.ck.end());
        for (size_t a = 0; a < s.ck.size(); ++a)
        {
            if ((a > 0 && s.ck[a - 1].first == s.ck[a].first) || (a + 1 < s.ck.size() && s.ck[a + 1].first == s.ck[a].first))
                continue;
            auto it = std::lower_bound(s.hk.begin(), s.hk.end(), std::make_pair(s.ck[a].first, uint32_t(0)));
            if (it == s.hk.end() || it->first != s.ck[a].first || (it + 1 != s.hk.end() && (it + 1)->first == s.ck[a].first))
                continue;
            s.pairs.emplace_back(s.ck[a].second, it->second);
            s.pairScale.push_back(matScale(cur[s.ck[a].second].c));
        }
        uniq = s.pairs.size();
        inliers = 0;
        if (s.pairs.size() < 4)
            return false;
        const size_t tries = std::min<size_t>(16, s.pairs.size());
        for (size_t t = 0; t < tries; ++t)
        {
            const auto &pr = s.pairs[(t * s.pairs.size()) / tries];
            double P[16], C[16], Pi[16], Dk[16];
            for (int i = 0; i < 16; ++i)
                P[i] = held[pr.second].c[i], C[i] = cur[pr.first].c[i];
            if (!inv4(P, Pi))
                continue;
            mul4(C, Pi, Dk);
            uint64_t n = 0;
            for (size_t qi = 0; qi < s.pairs.size(); ++qi)
            {
                const auto &q = s.pairs[qi];
                n += deltaErrBelow(Dk, held[q.second].c, cur[q.first].c, s.pairScale[qi], fit) < fit;
            }
            if (n > inliers)
                inliers = n, std::memcpy(D, Dk, sizeof(Dk));
            if (inliers == s.pairs.size())
                break; // every unique pairing agrees: no later hypothesis can beat that (it needs more inliers)
        }
        return inliers >= 4 && inliers * 3 >= s.pairs.size();
    }

    inline float dist(const Entry &a, const Entry &b)
    {
        const float dx = a.sx - b.sx, dy = a.sy - b.sy;
        return std::sqrt(dx * dx + dy * dy);
    }

    // pairs `cur` with `held` (the previous frame's draws). `haveHeld`: there is a previous frame.
    inline void pairDraws(const std::vector<Entry> &held, const std::vector<Entry> &cur, bool haveHeld, const Params &prm, Scratch &s,
                          Result &out, Stats &st)
    {
        out.matchIdx.assign(cur.size(), -1);
        out.shifts.clear();
        out.any = false;
        st = Stats{};
        for (const Entry &e : cur)
            if (e.valid)
                ++st.clsValid[e.cls & 1];
        const bool haveD = prm.useDelta && haveHeld && !held.empty() && estimateCameraDelta(held, cur, s, prm.fit, out.camD, st.dIn, st.dUniq);
        st.haveD = haveD;
        if (!haveHeld || held.empty())
            return;
        const size_t np = held.size();
        s.keyUsed.assign(np, 0);
        s.rejectedStrict.assign(cur.size(), 0);
        const double *Dm = out.camD;
        // with a camera delta: first the draws it places (settled by their own previous draw), then the rest by position, so that a
        // position-only pairing cannot take the previous draw of one that is still to come (the lerp slid those in from a neighbour)
        const int nPhases = haveD && prm.verifyFirst ? 2 : 1;
        for (int pass = 0; pass < 2; ++pass)
        {
            if (pass == 1)
            { // the loose pass only for what is left
                bool left = false;
                for (size_t i = 0; i < cur.size() && !left; ++i)
                    left = cur[i].valid && out.matchIdx[i] < 0 && !s.rejectedStrict[i];
                if (!left)
                    break;
            }
            s.keyIndex.clear();
            for (uint32_t j = 0; j < np; ++j)
                if (held[j].valid && !s.keyUsed[j])
                    s.keyIndex.emplace_back(pass == 0 ? held[j].strict : held[j].loose, j);
            std::sort(s.keyIndex.begin(), s.keyIndex.end());
            // by the camera's motion, element 15 of D * M_prev is d . (translation column of M_prev): a copy of the mesh can only fit
            // when that is close to the current draw's own, so within a key the candidates are sorted by it and only a window is tested
            s.byS.clear();
            if (haveD)
            {
                s.byS.resize(s.keyIndex.size());
                for (size_t a = 0; a < s.keyIndex.size();)
                {
                    size_t b = a;
                    while (b < s.keyIndex.size() && s.keyIndex[b].first == s.keyIndex[a].first)
                        ++b;
                    for (size_t k = a; k < b; ++k)
                    {
                        const float *pc = held[s.keyIndex[k].second].c;
                        double v = 0.0;
                        for (int q = 0; q < 4; ++q)
                            v += Dm[q * 4 + 3] * double(pc[12 + q]);
                        s.byS[k] = {v, s.keyIndex[k].second};
                    }
                    std::sort(s.byS.begin() + a, s.byS.begin() + b);
                    a = b;
                }
            }
            for (int phase = 0; phase < nPhases; ++phase)
            {
                for (size_t i = 0; i < cur.size(); ++i)
                {
                    const Entry &e = cur[i];
                    if (!e.valid || out.matchIdx[i] >= 0 || ((pass == 1 || (nPhases == 2 && phase == 1)) && s.rejectedStrict[i]))
                        continue;
                    if (pass == 0 && (nPhases == 1 || phase == 0))
                        ++st.total;
                    const uint64_t key = pass == 0 ? e.strict : e.loose;
                    auto lo = std::lower_bound(s.keyIndex.begin(), s.keyIndex.end(), std::make_pair(key, uint32_t(0)));
                    auto hi = lo;
                    while (hi != s.keyIndex.end() && hi->first == key)
                        ++hi;
                    if (lo == hi)
                        continue;
                    int best = -1, bestV = -1;
                    float bestD = 0.0f, secondD = 1e30f;
                    double bestVE = prm.fit;
                    if (haveD && !(nPhases == 2 && phase == 1))
                    {
                        const double sc = matScale(e.c), t = double(e.c[15]);
                        const double tol = prm.fit * sc * 1.000001 + 1e-9;
                        const size_t a = size_t(lo - s.keyIndex.begin()), b = size_t(hi - s.keyIndex.begin());
                        auto w = std::lower_bound(s.byS.begin() + a, s.byS.begin() + b, std::make_pair(t - tol, uint32_t(0)));
                        for (; w != s.byS.begin() + b && w->first <= t + tol; ++w)
                        {
                            const uint32_t j = w->second;
                            if (s.keyUsed[j])
                                continue;
                            const double ve = deltaErrBelow(Dm, held[j].c, e.c, sc, bestVE);
                            if (ve < bestVE)
                                bestVE = ve, bestV = static_cast<int>(j);
                            else if (ve == bestVE && bestV >= 0 && int(j) < bestV && deltaErr(Dm, held[j].c, e.c) == bestVE)
                                bestV = static_cast<int>(j); // the same error: the one first in the frame, as the scan in order gave
                        }
                    }
                    if (nPhases == 2 && phase == 0 && bestV < 0)
                        continue; // the draws the camera's motion places are all settled first; the rest take what is left
                    if (bestV < 0 || prm.detailStats)
                        for (auto it = lo; it != hi; ++it)
                        {
                            if (s.keyUsed[it->second])
                                continue;
                            const float d = interppairref::dist(e, held[it->second]);
                            if (best < 0 || d < bestD)
                                secondD = bestD < secondD && best >= 0 ? bestD : secondD, best = static_cast<int>(it->second), bestD = d;
                            else if (d < secondD)
                                secondD = d;
                        }
                    if (best < 0 && bestV < 0)
                        continue;
                    if (bestV >= 0)
                    { // the pairing the camera's motion proves: its own screen shift may be large (a fast turn)
                        ++st.verified;
                        if (prm.detailStats && bestV != best)
                        {
                            ++st.changed;
                            const double er = std::hypot(held[best].sx - held[bestV].sx, held[best].sy - held[bestV].sy);
                            st.errSum += er, st.errMax = std::max(st.errMax, er);
                        }
                        best = bestV;
                        bestD = interppairref::dist(e, held[best]);
                        secondD = 1e30f;
                    }
                    if (secondD < 1e29f && secondD < 3.0f * bestD + 6.0f)
                        ++st.ambiguous; // another instance of the same mesh is nearly as close: the pairing may be wrong
                    const Entry &p = held[best];
                    if (bestV < 0 && haveD && prm.fallbackErr > 0.0 && hi - lo > 1 && deltaErr(Dm, p.c, e.c) > prm.fallbackErr)
                    { // one of several copies, not where the camera's motion puts any of them: not a mover, a neighbour
                        ++st.guarded;
                        ++st.rejected;
                        if (pass == 0)
                            s.rejectedStrict[i] = 1;
                        continue;
                    }
                    if ((bestV < 0 && bestD > prm.maxPx) || std::fabs(e.w - p.w) > prm.maxDw) // a teleport (or another instance): as recorded
                    {
                        ++st.rejected;
                        if (pass == 0)
                            s.rejectedStrict[i] = 1; // its strict twin jumped: no loose match either
                        continue;
                    }
                    s.keyUsed[best] = 1;
                    out.matchIdx[i] = best;
                    const int cl = e.cls & 1;
                    if (bestV >= 0)
                        ++st.clsVerified[cl];
                    else
                    {
                        ++st.clsNearest[cl];
                        if (haveD)
                        {
                            const double er = deltaErr(Dm, p.c, e.c);
                            ++st.nearestErr[cl][er < 2e-2 ? 0 : er < 1e-1 ? 1 : 2];
                        }
                    }
                    if (pass == 0)
                    {
                        ++st.strict;
                        out.shifts.push_back(bestD);
                    }
                    else
                        ++st.loose;
                    out.any = true;
                }
            }
        }
        for (size_t i = 0; i < cur.size(); ++i)
            if (cur[i].valid && out.matchIdx[i] < 0)
                ++st.clsNone[cur[i].cls & 1];
    }
}
