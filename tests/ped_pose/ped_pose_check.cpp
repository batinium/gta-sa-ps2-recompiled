// A desktop check of PC ped posing (src/game/sa_pedpose.cpp, docs/MODS.md "Peds"): no game, no mod files.
//
//   python3 tools/ped_pose_check.py                          the synthetic check
//   python3 tools/ped_pose_check.py --dff pc.dff console.dff  a report on two real skeletons (yours; nothing is kept)
//
// The synthetic check makes a small console skeleton (its skin in another space than its frames, the way the disc's peds
// are stored) and a PC skeleton with other bone offsets (longer arms, a longer spine, wider shoulders), another rest pose
// (arms out instead of down), a root frame of another orientation, an extra bone the console does not have (a ponytail)
// and vertices on the root bone the console does not animate. It animates the console skeleton (local rotations per bone,
// the pelvis placed by the game), makes the bone palette the console would upload (live pose * inverse rest), and
// compares the PC mesh skinned from that palette with the PC game's way (the animation's rotations at the PC model's own
// offsets). The posing must match within 0.1 mm; the old way (the console bones' matrices used whole) must be off by
// centimetres, so the check is sensitive.
#include "game/sa_pedpose.h"
#include "game/sa_rwpc.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

using namespace sa::rwpc;

namespace
{
    int g_checks = 0, g_failures = 0;
    void check(bool ok, const char *what, double value)
    {
        ++g_checks;
        if (!ok)
            ++g_failures;
        std::printf("  %-4s %-72s %.5f\n", ok ? "ok" : "FAIL", what, value);
    }

    Mat rot(float ax, float ay, float az, float x = 0, float y = 0, float z = 0) // Rz * Ry * Rx, then a translation
    {
        auto rx = [](float a) { Mat m; m.up[1] = std::cos(a); m.up[2] = std::sin(a); m.at[1] = -std::sin(a); m.at[2] = std::cos(a); return m; };
        auto ry = [](float a) { Mat m; m.right[0] = std::cos(a); m.right[2] = -std::sin(a); m.at[0] = std::sin(a); m.at[2] = std::cos(a); return m; };
        auto rz = [](float a) { Mat m; m.right[0] = std::cos(a); m.right[1] = std::sin(a); m.up[0] = -std::sin(a); m.up[1] = std::cos(a); return m; };
        Mat m = mul(rz(az), mul(ry(ay), rx(ax)));
        m.pos[0] = x; m.pos[1] = y; m.pos[2] = z;
        return m;
    }

    struct Bone
    {
        int id, parentId; // -2: below the clump root frame (no id)
        Mat local;
    };

    // a clump of frames: the clump root (no id), then the bones in order; ltm relative to the root
    Clump makeClump(const std::vector<Bone> &bones)
    {
        Clump c;
        c.frames.push_back(Frame{});
        std::map<int, int> frameOf;
        for (const Bone &b : bones)
        {
            Frame f;
            f.local = b.local;
            f.parent = b.parentId == -2 ? 0 : frameOf.at(b.parentId);
            f.ltm = mul(c.frames[size_t(f.parent)].ltm, f.local);
            f.hanimId = b.id;
            frameOf[b.id] = static_cast<int>(c.frames.size());
            c.frames.push_back(f);
            c.hanimNodes.push_back(b.id);
        }
        return c;
    }

    int frameOfId(const Clump &c, int id)
    {
        for (size_t i = 0; i < c.frames.size(); ++i)
            if (c.frames[i].hanimId == id)
                return static_cast<int>(i);
        return -1;
    }

    // the animation: per node id a local rotation; the pelvis (id 1) placed by the game
    std::map<int, Mat> animation(int which)
    {
        std::map<int, Mat> a;
        const float k = which == 0 ? 1.0f : -0.7f;
        a[1] = rot(0.3f * k, -0.2f, 1.1f * k, 0.4f, -0.3f, 0.95f); // pelvis: lying-down-ish, as in a death pose for which 1
        a[2] = rot(0.1f, 0.2f * k, -0.15f);
        a[3] = rot(-0.05f, 0.1f, 0.2f * k);
        a[5] = rot(0.3f * k, 0.0f, 0.1f);
        a[31] = rot(0.0f, 0.1f, 0.3f);
        a[32] = rot(0.8f * k, -0.4f, 0.6f);
        a[33] = rot(0.0f, 0.0f, 1.2f * k);
        a[21] = rot(0.0f, -0.1f, -0.3f);
        a[22] = rot(-0.6f, 0.5f * k, -0.9f);
        a[23] = rot(0.0f, 0.0f, -0.4f);
        a[41] = rot(0.2f, 0.1f * k, 1.4f);
        a[42] = rot(0.0f, 0.0f, -0.9f * k);
        return a;
    }

    // world poses of a clump's frames with the animation's local rotations at the clump's own offsets (the PC game's way);
    // frames without a key keep their rest local pose; the frames above the pelvis move rigidly with it. In `space`
    // (the frames' space -> the skin's space).
    std::vector<Mat> animate(const Clump &c, const std::map<int, Mat> &anim, const Mat &space)
    {
        std::vector<Mat> w(c.frames.size());
        const int pf = frameOfId(c, 1);
        for (size_t f = 0; f < c.frames.size(); ++f)
        {
            const Frame &fr = c.frames[f];
            auto it = anim.find(fr.hanimId);
            if (fr.hanimId == 1)
                w[f] = it->second; // the game places the pelvis (in skin space)
            else if (it != anim.end() && fr.parent >= 0)
            {
                Mat l = it->second;
                std::memcpy(l.pos, fr.local.pos, sizeof l.pos);
                w[f] = mul(w[size_t(fr.parent)], l);
            }
            else if (fr.parent >= 0 && size_t(fr.parent) >= size_t(pf) && pf >= 0)
                w[f] = mul(w[size_t(fr.parent)], fr.local);
        }
        // above the pelvis: rigid with it
        const Mat Q = mul(w[size_t(pf)], inverse(mul(space, c.frames[size_t(pf)].ltm)));
        for (size_t f = 0; f < size_t(pf); ++f)
            w[f] = mul(Q, mul(space, c.frames[f].ltm));
        return w;
    }

    struct Vert
    {
        float p[3];
        int bone[2];
        float w[2];
    };

    double maxErr(const std::vector<Vert> &vs, const std::vector<Mat> &skinA, const std::vector<Mat> &skinB, int *worst = nullptr)
    {
        double m = 0;
        for (size_t i = 0; i < vs.size(); ++i)
        {
            float a[3] = {0, 0, 0}, b[3] = {0, 0, 0};
            for (int k = 0; k < 2; ++k)
            {
                float t[3];
                apply(skinA[size_t(vs[i].bone[k])], vs[i].p, t);
                for (int j = 0; j < 3; ++j) a[j] += vs[i].w[k] * t[j];
                apply(skinB[size_t(vs[i].bone[k])], vs[i].p, t);
                for (int j = 0; j < 3; ++j) b[j] += vs[i].w[k] * t[j];
            }
            const double d = std::sqrt(double(a[0] - b[0]) * (a[0] - b[0]) + double(a[1] - b[1]) * (a[1] - b[1]) + double(a[2] - b[2]) * (a[2] - b[2]));
            if (d > m)
            {
                m = d;
                if (worst) *worst = static_cast<int>(i);
            }
        }
        return m;
    }

    int synthetic()
    {
        // console skeleton: root (id 0, turned), pelvis, spine, spine1, head, clavicles, arms down (A-pose), left leg
        const std::vector<Bone> console = {
            {0, -2, rot(0, 0, 0)}, {1, 0, rot(-1.5708f, 0, -1.5708f)}, {2, 1, rot(0, 0, 0, 0.05f, 0, 0)}, {3, 2, rot(0, 0, 0, 0.25f, 0, 0)},
            {5, 3, rot(0, 0, 0.1f, 0.27f, 0, 0)}, {31, 3, rot(0, 0, 0, 0.25f, 0, 0.03f)}, {32, 31, rot(0.2f, 0, -1.2f, 0.17f, 0, 0)},
            {33, 32, rot(0, 0, 0.1f, 0.29f, 0, 0)}, {21, 3, rot(0, 0, 0, 0.25f, 0, -0.03f)}, {22, 21, rot(-0.2f, 0, -1.2f, 0.17f, 0, 0)},
            {23, 22, rot(0, 0, 0.1f, 0.29f, 0, 0)}, {41, 1, rot(0, 0, 3.0f, 0, 0, 0.12f)}, {42, 41, rot(0, 0, 0, 0.46f, 0, 0)}};
        // PC skeleton: another root orientation, a longer spine, wider shoulders, longer arms held out (T-pose), a ponytail
        // (id 600, no console bone) below the head, a longer thigh
        const std::vector<Bone> pc = {
            {0, -2, rot(0.4f, 0, 0, 0, 0, 0.1f)}, {1, 0, rot(-1.2f, 0.3f, -1.5708f, 0, 0, -0.1f)}, {2, 1, rot(0, 0, 0, 0.06f, 0, 0)},
            {3, 2, rot(0, 0, 0, 0.32f, 0, 0)}, {5, 3, rot(0, 0, -0.1f, 0.33f, 0, 0)}, {600, 5, rot(0, 0, 2.5f, 0.05f, -0.08f, 0)},
            {31, 3, rot(0, 0, 0, 0.30f, 0, 0.05f)}, {32, 31, rot(0, 0, 0, 0.24f, 0, 0)}, {33, 32, rot(0, 0, 0, 0.33f, 0, 0)},
            {21, 3, rot(0, 0, 0, 0.30f, 0, -0.05f)}, {22, 21, rot(0, 0, 0, 0.24f, 0, 0)}, {23, 22, rot(0, 0, 0, 0.33f, 0, 0)},
            {41, 1, rot(0, 0, 3.0f, 0, 0, 0.14f)}, {42, 41, rot(0, 0, 0, 0.52f, 0, 0)}};
        Clump cc = makeClump(console), pcc = makeClump(pc);
        // the console skin's space: not its frames' (as the disc's peds); the PC skin: its clump root's
        const Mat cSpace = rot(0.0f, 1.5708f, 0.0f), pSpace;
        std::vector<Mat> cInvBind, pInvBind;
        for (int id : cc.hanimNodes)
            cInvBind.push_back(inverse(mul(cSpace, cc.frames[size_t(frameOfId(cc, id))].ltm)));
        for (int id : pcc.hanimNodes)
            pInvBind.push_back(inverse(mul(pSpace, pcc.frames[size_t(frameOfId(pcc, id))].ltm)));
        // the console uploads its skin's used bones: all but the root (id 0)
        auto slotOf = [&](int id) {
            for (size_t k = 0; k < cc.hanimNodes.size(); ++k)
                if (cc.hanimNodes[k] == id)
                    return id == 0 ? -1 : static_cast<int>(k);
            return -1;
        };
        sa::pedpose::Rig rig;
        sa::pedpose::buildRig(pcc, cc, cInvBind, slotOf, rig);
        // PC vertices: around each PC bone in its rest pose (some blended with the parent), a few on the root and the ponytail
        std::vector<Vert> verts;
        for (size_t b = 0; b < pcc.hanimNodes.size(); ++b)
        {
            const Frame &f = pcc.frames[size_t(frameOfId(pcc, pcc.hanimNodes[b]))];
            const int parentBone = [&] {
                const int pid = f.parent >= 0 ? pcc.frames[size_t(f.parent)].hanimId : -1;
                for (size_t k = 0; k < pcc.hanimNodes.size(); ++k)
                    if (pcc.hanimNodes[k] == pid) return static_cast<int>(k);
                return static_cast<int>(b);
            }();
            for (int i = 0; i < 4; ++i)
            {
                const float local[3] = {0.05f + 0.04f * i, 0.03f * (i - 1), 0.02f * (2 - i)};
                Vert v;
                apply(mul(pSpace, f.ltm), local, v.p);
                v.bone[0] = static_cast<int>(b);
                v.bone[1] = parentBone;
                v.w[0] = i < 2 ? 1.0f : 0.6f;
                v.w[1] = 1.0f - v.w[0];
                verts.push_back(v);
            }
        }
        for (int which = 0; which < 2; ++which)
        {
            const auto anim = animation(which);
            std::printf("pose %d (%s)\n", which, which ? "pelvis turned over, limbs bent: a death pose" : "standing, arms moved");
            // the console's live bones and palette
            const std::vector<Mat> cw = animate(cc, anim, cSpace);
            std::vector<Mat> palette(cc.hanimNodes.size());
            std::vector<uint8_t> valid(cc.hanimNodes.size(), 0);
            for (size_t k = 0; k < cc.hanimNodes.size(); ++k)
            {
                palette[k] = mul(cw[size_t(frameOfId(cc, cc.hanimNodes[k]))], cInvBind[k]);
                valid[k] = slotOf(cc.hanimNodes[k]) >= 0;
            }
            // the PC game's skin matrices (the reference)
            const std::vector<Mat> pw = animate(pcc, anim, pSpace);
            std::vector<Mat> ref(pcc.hanimNodes.size()), fixed(pcc.hanimNodes.size()), old(pcc.hanimNodes.size());
            for (size_t b = 0; b < pcc.hanimNodes.size(); ++b)
                ref[b] = mul(pw[size_t(frameOfId(pcc, pcc.hanimNodes[b]))], pInvBind[b]);
            // the drawer's posing
            std::vector<Mat> world;
            check(sa::pedpose::pose(rig, palette, valid, world), "pose() anchors the skeleton", 1);
            for (size_t b = 0; b < pcc.hanimNodes.size(); ++b)
                fixed[b] = mul(world[size_t(frameOfId(pcc, pcc.hanimNodes[b]))], pInvBind[b]);
            // the old way: the console bone's matrix whole (a PC bone the console lacks: its nearest posed ancestor's)
            for (size_t b = 0; b < pcc.hanimNodes.size(); ++b)
            {
                int f = frameOfId(pcc, pcc.hanimNodes[b]), slot = -1, pcNode = static_cast<int>(b);
                for (; f >= 0 && slot < 0; f = pcc.frames[size_t(f)].parent)
                    if (pcc.frames[size_t(f)].hanimId >= 0 && (slot = slotOf(pcc.frames[size_t(f)].hanimId)) >= 0)
                        for (size_t k = 0; k < pcc.hanimNodes.size(); ++k)
                            if (pcc.hanimNodes[k] == pcc.frames[size_t(f)].hanimId) pcNode = static_cast<int>(k);
                old[b] = slot < 0 ? Mat{} : mul(palette[size_t(slot)], mul(inverse(cInvBind[size_t(slot)]), pInvBind[size_t(pcNode)]));
            }
            // relative to the pelvis: the reference's space is the PC skin's, the drawer's the console skin's; both put the
            // pelvis where the game does, so compare in the pelvis' frame
            const int pb = 1;
            const Mat toRef = mul(ref[pb], inverse(fixed[pb]));
            for (Mat &m : fixed) m = mul(toRef, m);
            for (Mat &m : old) m = mul(toRef, m);
            int worst = -1;
            const double eNew = maxErr(verts, fixed, ref, &worst);
            check(eNew < 1e-4, "PC mesh posed with its own offsets: largest vertex error (m)", eNew);
            // (the old way on bones both skeletons have: the root and the ponytail aside)
            std::vector<Vert> shared;
            for (const Vert &v : verts)
                if (pcc.hanimNodes[size_t(v.bone[0])] != 0 && pcc.hanimNodes[size_t(v.bone[0])] != 600 && pcc.hanimNodes[size_t(v.bone[1])] != 0)
                    shared.push_back(v);
            const double eOld = maxErr(shared, old, ref, &worst);
            check(eOld > 0.02, "the old way (console bone matrices whole) is off by centimetres (m)", eOld);
            if (worst >= 0)
                std::printf("       old way's worst vertex: on PC bone %d (weight %.1f)\n", pcc.hanimNodes[size_t(shared[size_t(worst)].bone[0])], shared[size_t(worst)].w[0]);

            // slots that do not hold this ped's bone (as the game's palette reads for both clavicles and the right thigh,
            // and the face bones of the dead): the left clavicle 40 cm away and turned, the left thigh squashed to nothing
            std::vector<Mat> bad = palette;
            const int sClav = slotOf(31), sThigh = slotOf(41);
            bad[size_t(sClav)] = mul(rot(0.9f, -0.4f, 1.3f, 0.25f, -0.3f, 0.2f), palette[size_t(sClav)]);
            for (float *c : {bad[size_t(sThigh)].right, bad[size_t(sThigh)].up, bad[size_t(sThigh)].at})
                c[0] = c[1] = c[2] = 0.0f;
            std::vector<Mat> w2, fixed2(pcc.hanimNodes.size()), old2(pcc.hanimNodes.size());
            std::vector<uint8_t> rejected;
            check(sa::pedpose::pose(rig, bad, valid, w2, &rejected), "pose() with two bad slots", 1);
            check(rejected[size_t(frameOfId(pcc, 31))] && rejected[size_t(frameOfId(pcc, 41))] && !rejected[size_t(frameOfId(pcc, 32))] &&
                      !rejected[size_t(frameOfId(pcc, 42))],
                  "the two bad slots are rejected (bone length / squashed), their children are not", 1);
            for (size_t b = 0; b < pcc.hanimNodes.size(); ++b)
            {
                fixed2[b] = mul(toRef, mul(w2[size_t(frameOfId(pcc, pcc.hanimNodes[b]))], pInvBind[b]));
                const int s = slotOf(pcc.hanimNodes[b]);
                old2[b] = s < 0 ? old[b] : mul(toRef, mul(bad[size_t(s)], mul(inverse(cInvBind[size_t(s)]), pInvBind[b])));
            }
            std::vector<Vert> onBad, rest;
            for (const Vert &v : verts)
            {
                const int b0 = pcc.hanimNodes[size_t(v.bone[0])], b1 = pcc.hanimNodes[size_t(v.bone[1])];
                (b0 == 31 || b0 == 41 || b1 == 31 || b1 == 41 ? onBad : rest).push_back(v);
            }
            const double eRest = maxErr(rest, fixed2, ref), eBad = maxErr(onBad, fixed2, ref), eBadOld = maxErr(onBad, old2, ref);
            check(eRest < 0.06, "bad slots: the other bones (children of the bad ones too) stay within 6 cm (m)", eRest);
            check(eBad < 0.15, "bad slots: vertices on the bad bones stay within 15 cm, no spikes (m)", eBad);
            check(eBadOld > 0.3, "bad slots, the old way: vertices on the bad bones fly off (m)", eBadOld);

            // the default mode (pedfix on): the console bones' matrices whole, bad slots repaired; against the old way on the
            // good palette (the console's proportions), on the bones both skeletons have
            std::vector<Mat> w3, keep(pcc.hanimNodes.size()), keepBad(pcc.hanimNodes.size());
            sa::pedpose::pose(rig, palette, valid, w3, nullptr, true, false);
            for (size_t b = 0; b < pcc.hanimNodes.size(); ++b)
                keep[b] = mul(toRef, mul(w3[size_t(frameOfId(pcc, pcc.hanimNodes[b]))], pInvBind[b]));
            sa::pedpose::pose(rig, bad, valid, w3, nullptr, true, false);
            for (size_t b = 0; b < pcc.hanimNodes.size(); ++b)
                keepBad[b] = mul(toRef, mul(w3[size_t(frameOfId(pcc, pcc.hanimNodes[b]))], pInvBind[b]));
            std::vector<Vert> sharedRest, sharedBad;
            for (const Vert &v : shared)
            {
                const int b0 = pcc.hanimNodes[size_t(v.bone[0])], b1 = pcc.hanimNodes[size_t(v.bone[1])];
                (b0 == 31 || b0 == 41 || b1 == 31 || b1 == 41 ? sharedBad : sharedRest).push_back(v);
            }
            check(maxErr(shared, keep, old) < 1e-4, "pedfix on, good palette: the same as the old way (m)", maxErr(shared, keep, old));
            check(maxErr(sharedRest, keepBad, old) < 1e-4, "pedfix on, bad slots: the other bones as the old way on the good palette (m)",
                  maxErr(sharedRest, keepBad, old));
            check(maxErr(sharedBad, keepBad, old) < 0.15, "pedfix on, bad slots: vertices on the bad bones within 15 cm, no spikes (m)",
                  maxErr(sharedBad, keepBad, old));
        }
        // same skeletons: the rig and the old way agree
        {
            sa::pedpose::Rig same;
            std::vector<Mat> inv2;
            for (int id : cc.hanimNodes)
                inv2.push_back(inverse(mul(pSpace, cc.frames[size_t(frameOfId(cc, id))].ltm)));
            sa::pedpose::buildRig(cc, cc, inv2, slotOf, same);
            const auto anim = animation(0);
            const std::vector<Mat> cw = animate(cc, anim, pSpace);
            std::vector<Mat> palette(cc.hanimNodes.size()), world, a(cc.hanimNodes.size()), b(cc.hanimNodes.size());
            std::vector<uint8_t> valid(cc.hanimNodes.size(), 1);
            for (size_t k = 0; k < cc.hanimNodes.size(); ++k)
                palette[k] = mul(cw[size_t(frameOfId(cc, cc.hanimNodes[k]))], inv2[k]);
            valid[0] = 0;
            sa::pedpose::pose(same, palette, valid, world);
            for (size_t k = 1; k < cc.hanimNodes.size(); ++k)
            {
                a[k] = mul(world[size_t(frameOfId(cc, cc.hanimNodes[k]))], inv2[k]);
                b[k] = palette[k];
            }
            a[0] = b[0] = Mat{};
            std::vector<Vert> vs;
            for (size_t k = 1; k < cc.hanimNodes.size(); ++k)
            {
                Vert v;
                apply(cc.frames[size_t(frameOfId(cc, cc.hanimNodes[k]))].ltm, std::vector<float>{0.03f, 0.02f, 0.01f}.data(), v.p);
                v.bone[0] = v.bone[1] = static_cast<int>(k);
                v.w[0] = 1; v.w[1] = 0;
                vs.push_back(v);
            }
            std::printf("same skeleton on both sides\n");
            check(maxErr(vs, a, b) < 1e-4, "PC skeleton = console skeleton: the rig gives the console's own matrices (m)", maxErr(vs, a, b));
        }
        // [sa] PEDTPOSE: the disc skin does not use the pelvis (omori, hfori, hmori, ofost, pulaski, sbfori, swmori: the
        // console uploads no pelvis slot), so the spine and both thighs have no posed bone above them; the PC file (Originals
        // skins) has the console's skeleton with its frames listed breadth-first (right thigh, left thigh, then the spine).
        // Every bone must be posed as the console poses it; the old way (only the first top bone in PC frame order) left
        // the spine and the left thigh, with all below them, in the bind pose: the T-pose with one leg walking.
        {
            const std::vector<Bone> dfs = {
                {0, -2, rot(0, 0, 0)}, {1, 0, rot(-1.5708f, 0, -1.5708f)}, {2, 1, rot(0, 0, 0, 0.05f, 0, 0)}, {3, 2, rot(0, 0, 0, 0.25f, 0, 0)},
                {5, 3, rot(0, 0, 0.1f, 0.27f, 0, 0)}, {31, 3, rot(0, 0, 0, 0.25f, 0, 0.03f)}, {32, 31, rot(0.2f, 0, -1.2f, 0.17f, 0, 0)},
                {33, 32, rot(0, 0, 0.1f, 0.29f, 0, 0)}, {21, 3, rot(0, 0, 0, 0.25f, 0, -0.03f)}, {22, 21, rot(-0.2f, 0, -1.2f, 0.17f, 0, 0)},
                {23, 22, rot(0, 0, 0.1f, 0.29f, 0, 0)}, {41, 1, rot(0, 0, 3.0f, 0, 0, 0.12f)}, {42, 41, rot(0, 0, 0, 0.46f, 0, 0)},
                {51, 1, rot(0, 0, 3.0f, 0, 0, -0.12f)}, {52, 51, rot(0, 0, 0, 0.46f, 0, 0)}};
            // the same bones breadth-first, the right thigh first (as omori.dff of the pack)
            std::vector<Bone> bfs;
            for (int id : {0, 1, 51, 41, 2, 52, 42, 3, 5, 31, 21, 32, 22, 33, 23})
                for (const Bone &b : dfs)
                    if (b.id == id)
                        bfs.push_back(b);
            Clump cs = makeClump(dfs), pcb = makeClump(bfs);
            pcb.hanimNodes = cs.hanimNodes; // the HAnim node list stays depth-first, as in the file
            std::vector<Mat> inv;
            for (int id : cs.hanimNodes)
                inv.push_back(inverse(cs.frames[size_t(frameOfId(cs, id))].ltm));
            auto noPelvis = [&](int id) {
                for (size_t k = 0; k < cs.hanimNodes.size(); ++k)
                    if (cs.hanimNodes[k] == id)
                        return id == 0 || id == 1 ? -1 : static_cast<int>(k);
                return -1;
            };
            std::printf("disc skin without the pelvis, PC frames breadth-first (omori / hfori)\n");
            for (int which = 0; which < 2; ++which)
            {
                const std::vector<Mat> cw = animate(cs, animation(which), Mat{});
                std::vector<Mat> palette(cs.hanimNodes.size());
                std::vector<uint8_t> valid(cs.hanimNodes.size(), 0);
                for (size_t k = 0; k < cs.hanimNodes.size(); ++k)
                {
                    palette[k] = mul(cw[size_t(frameOfId(cs, cs.hanimNodes[k]))], inv[k]);
                    valid[k] = noPelvis(cs.hanimNodes[k]) >= 0;
                }
                std::vector<Vert> vs;
                for (size_t k = 0; k < cs.hanimNodes.size(); ++k)
                    if (valid[k])
                    {
                        Vert v;
                        const float local[3] = {0.03f, 0.02f, 0.01f};
                        apply(cs.frames[size_t(frameOfId(cs, cs.hanimNodes[k]))].ltm, local, v.p);
                        v.bone[0] = v.bone[1] = static_cast<int>(k);
                        v.w[0] = 1; v.w[1] = 0;
                        vs.push_back(v);
                    }
                // a: PC frames breadth-first, b: depth-first (the pelvis must follow the same bone either way)
                Mat pelvisA, pelvisB;
                for (int ownOffsets = 0; ownOffsets < 2; ++ownOffsets)
                    for (int everyTop = 1; everyTop >= 0; --everyTop)
                    {
                        sa::pedpose::Rig rig;
                        sa::pedpose::buildRig(pcb, cs, inv, noPelvis, rig);
                        std::vector<Mat> world, skin(cs.hanimNodes.size());
                        const bool ok = sa::pedpose::pose(rig, palette, valid, world, nullptr, true, ownOffsets != 0, everyTop != 0);
                        for (size_t k = 0; k < cs.hanimNodes.size(); ++k)
                            skin[k] = valid[k] ? mul(world[size_t(frameOfId(pcb, cs.hanimNodes[k]))], inv[k]) : Mat{};
                        const double e = ok ? maxErr(vs, skin, palette) : 1.0;
                        char what[120];
                        std::snprintf(what, sizeof what, "pose %d, %s offsets, %s: every bone as the console's (m)", which, ownOffsets ? "PC" : "console",
                                      everyTop ? "every top bone" : "OLD first top only, must be off");
                        check(everyTop ? e < 1e-4 : e > 0.05, what, e);
                        if (everyTop && !ownOffsets)
                        {
                            pelvisA = world[size_t(frameOfId(pcb, 1))];
                            sa::pedpose::Rig r2;
                            sa::pedpose::buildRig(cs, cs, inv, noPelvis, r2);
                            std::vector<Mat> w2;
                            sa::pedpose::pose(r2, palette, valid, w2, nullptr, true, false, true);
                            pelvisB = w2[size_t(frameOfId(cs, 1))];
                        }
                    }
                double dp = 0;
                for (int i = 0; i < 3; ++i)
                    dp = std::max({dp, double(std::fabs(pelvisA.pos[i] - pelvisB.pos[i])), double(std::fabs(pelvisA.right[i] - pelvisB.right[i])),
                                   double(std::fabs(pelvisA.at[i] - pelvisB.at[i]))});
                check(dp < 1e-4, "the unposed pelvis follows the spine whatever the PC frame order", dp);
            }
        }
        std::printf("ped_pose_check: %d checks, %d failed\n", g_checks, g_failures);
        return g_failures ? 1 : 0;
    }

    // a report on two real files: per node id, the bone offset (length) and rest rotation of each, side by side
    int report(const char *pcPath, const char *consolePath)
    {
        auto load = [](const char *p, Clump &c) {
            std::ifstream f(p, std::ios::binary);
            std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), {});
            std::string err;
            if (!parseDff(d.data(), d.size(), c, err)) { std::printf("%s: %s\n", p, err.c_str()); return false; }
            return true;
        };
        Clump pc, cs;
        if (!load(pcPath, pc) || !load(consolePath, cs))
            return 1;
        auto angle = [](const Mat &a, const Mat &b) { // angle between two rotations (deg)
            const Mat r = mul(inverse(a), b);
            const double tr = std::max(-1.0, std::min(1.0, (r.right[0] + r.up[1] + r.at[2] - 1.0) / 2.0));
            return std::acos(tr) * 57.29578;
        };
        auto len = [](const Mat &m) { return std::sqrt(m.pos[0] * m.pos[0] + m.pos[1] * m.pos[1] + m.pos[2] * m.pos[2]); };
        std::printf("node id | PC: parent id, offset (m), rest rot vs console (deg) | console: parent id, offset (m) | offset diff (m)\n");
        for (size_t i = 0; i < pc.frames.size(); ++i)
        {
            const Frame &f = pc.frames[i];
            if (f.hanimId < 0) continue;
            const int pp = f.parent >= 0 ? pc.frames[size_t(f.parent)].hanimId : -1;
            const int ci = frameOfId(cs, f.hanimId);
            if (ci < 0) { std::printf("%5d | parent %4d, %.3f | console: none\n", f.hanimId, pp, len(f.local)); continue; }
            const Frame &c = cs.frames[size_t(ci)];
            const int cp = c.parent >= 0 ? cs.frames[size_t(c.parent)].hanimId : -1;
            float d[3];
            for (int k = 0; k < 3; ++k) d[k] = f.local.pos[k] - c.local.pos[k];
            std::printf("%5d | parent %4d, %.3f, %6.1f | parent %4d, %.3f | %.3f%s\n", f.hanimId, pp, len(f.local), angle(f.local, c.local), cp, len(c.local),
                        std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]), pp != cp ? "  PARENT DIFFERS" : "");
        }
        return 0;
    }
}

int main(int argc, char **argv)
{
    if (argc == 4 && std::strcmp(argv[1], "--dff") == 0)
        return report(argv[2], argv[3]);
    return synthetic();
}
