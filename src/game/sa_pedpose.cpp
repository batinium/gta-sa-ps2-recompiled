// [sa] Posing a PC ped skeleton with the console ped's bones (see sa_pedpose.h).
#include "game/sa_pedpose.h"
#include "util/vec3.h" // sa_util::dist3 / dist3Sq

#include <algorithm>
#include <cmath>

namespace sa::pedpose
{
    using namespace rwpc;

    namespace
    {
        constexpr auto dist = sa_util::dist3; // util/vec3.h; det3: sa_rwpc.h
    }

    bool buildRig(const Clump &pc, const Clump &console, const std::vector<Mat> &consoleInvBind, const std::function<int(int)> &slotOf, Rig &out)
    {
        out = Rig{};
        out.consoleRest.reserve(consoleInvBind.size());
        for (const Mat &m : consoleInvBind)
            out.consoleRest.push_back(inverse(m));
        auto consoleFrameOf = [&](int id) {
            for (size_t i = 0; i < console.frames.size(); ++i)
                if (console.frames[i].hanimId == id)
                    return static_cast<int>(i);
            return -1;
        };
        auto slotOk = [&](int s) { return s >= 0 && size_t(s) < consoleInvBind.size(); };
        out.frames.resize(pc.frames.size());
        for (size_t f = 0; f < pc.frames.size(); ++f)
        {
            const Frame &fr = pc.frames[f];
            Rig::Node &n = out.frames[f];
            n.parent = fr.parent;
            n.restLocal = fr.local;
            n.restLtm = fr.ltm;
            if (fr.hanimId < 0)
                continue;
            n.slot = slotOf(fr.hanimId);
            if (!slotOk(n.slot))
            {
                n.slot = -1;
                continue;
            }
            // the console's posed ancestor bones (nearest first) that the PC hierarchy has above this frame
            const int cf = consoleFrameOf(fr.hanimId);
            float chain = 0;
            int below = n.slot; // the posed bone below the ancestor being looked at (for the chain length)
            for (int a = cf >= 0 ? console.frames[size_t(cf)].parent : -1; a >= 0; a = console.frames[size_t(a)].parent)
            {
                const int id = console.frames[size_t(a)].hanimId;
                const int s = id >= 0 ? slotOf(id) : -1;
                if (!slotOk(s))
                    continue;
                chain += dist(out.consoleRest[size_t(s)].pos, out.consoleRest[size_t(below)].pos);
                below = s;
                for (int p = fr.parent; p >= 0; p = pc.frames[size_t(p)].parent)
                    if (pc.frames[size_t(p)].hanimId == id)
                    {
                        Rig::Anc an;
                        an.slot = s;
                        an.frame = p;
                        const Mat rel = mul(inverse(pc.frames[size_t(p)].ltm), fr.ltm);
                        for (int i = 0; i < 3; ++i)
                            an.off[i] = rel.pos[i];
                        an.restDist = dist(out.consoleRest[size_t(s)].pos, out.consoleRest[size_t(n.slot)].pos);
                        an.chainLen = chain;
                        n.anc.push_back(an);
                        break;
                    }
            }
            if (!n.anc.empty())
            {
                n.anchorSlot = n.anc[0].slot;
                n.anchorFrame = n.anc[0].frame;
            }
        }
        return true;
    }

    bool pose(const Rig &rig, const std::vector<Mat> &palette, const std::vector<uint8_t> &valid, std::vector<Mat> &world,
              std::vector<uint8_t> *rejected, bool checkRigid, bool ownOffsets, bool everyTop)
    {
        const size_t nf = rig.frames.size();
        world.assign(nf, Mat{});
        std::vector<uint8_t> have(nf, 0), trusted(nf, 0);
        if (rejected)
            rejected->assign(nf, 0);
        auto live = [&](int slot, Mat &W) {
            if (slot < 0 || size_t(slot) >= palette.size() || size_t(slot) >= valid.size() || !valid[size_t(slot)] ||
                size_t(slot) >= rig.consoleRest.size())
                return false;
            W = mul(palette[size_t(slot)], rig.consoleRest[size_t(slot)]); // the bone's live pose
            return true;
        };
        bool anchored = false;
        Mat Q; // the clump root's pose: from the first posed bone (everyTop: the top bone of the lowest slot)
        int qSlot = -1; // the slot Q came from (-1: not a top bone)
        for (size_t f = 0; f < nf; ++f)
        {
            const Rig::Node &n = rig.frames[f];
            Mat Wk;
            bool posed = false;
            if (live(n.slot, Wk))
            {
                const float d = std::fabs(det3(Wk));
                const bool sane = !checkRigid || (d > 0.25f && d < 4.0f); // a bone squashed to nothing: not this ped's bone
                // the nearest ancestor that read right, and this bone's distance from it against the rest skeleton
                const Rig::Anc *an = nullptr;
                Mat Wa;
                for (const Rig::Anc &a : n.anc)
                    if (have[size_t(a.frame)] && trusted[size_t(a.frame)] && live(a.slot, Wa))
                    {
                        an = &a;
                        break;
                    }
                bool rigid = sane;
                if (an && checkRigid && sane)
                {
                    const float dl = dist(Wk.pos, Wa.pos);
                    rigid = an == &n.anc[0] ? std::fabs(dl - an->restDist) <= std::max(0.02f, 0.1f * an->restDist)
                                            : dl <= an->chainLen + 0.03f;
                }
                // [sa] PEDTPOSE: a bone with no console-posed bone above it is placed by the game (the pelvis not in the
                // console skin's used bones: the spine and both thighs), whatever came first in the PC frame order
                const bool top = !anchored || (everyTop && n.anc.empty());
                if (rigid && !ownOffsets && (an || top))
                {
                    world[f] = Wk; // the console bone's matrix whole
                    posed = true;
                }
                else if (an && rigid)
                {
                    // the console bone's rotation under that ancestor, at the PC model's own offset; past a bone that read
                    // wrong, at the console's live offset scaled to the PC's length (the bone between was not rest-posed)
                    Mat L = mul(inverse(Wa), Wk);
                    const float pcLen = std::sqrt(an->off[0] * an->off[0] + an->off[1] * an->off[1] + an->off[2] * an->off[2]);
                    const float liveLen = std::sqrt(L.pos[0] * L.pos[0] + L.pos[1] * L.pos[1] + L.pos[2] * L.pos[2]);
                    const bool skipped = an != &n.anc[0] && liveLen > 1e-4f;
                    for (int i = 0; i < 3; ++i)
                        L.pos[i] = skipped ? L.pos[i] * (pcLen / liveLen) : an->off[i];
                    world[f] = mul(world[size_t(an->frame)], L);
                    posed = true;
                }
                else if (!an && rigid && top)
                {
                    world[f] = Wk; // the root bone (the pelvis): placed by the game
                    posed = true;
                }
                if (posed)
                {
                    have[f] = trusted[f] = 1;
                    // everyTop: the clump root follows the top bone of the lowest slot (console node order: the spine before
                    // the thighs), not whichever the PC file lists first
                    if (!anchored || (everyTop && n.anc.empty() && qSlot >= 0 && n.slot < qSlot))
                    {
                        Q = mul(world[f], inverse(n.restLtm));
                        qSlot = n.anc.empty() ? n.slot : -1;
                        anchored = true;
                    }
                }
                else if (rejected)
                    (*rejected)[f] = 1;
            }
            if (!posed && n.parent >= 0 && have[size_t(n.parent)])
            {
                world[f] = mul(world[size_t(n.parent)], n.restLocal); // its rest pose under its parent
                have[f] = 1;
            }
        }
        if (!anchored)
            return false;
        // a bone that read wrong (kept in its rest pose under its parent) and a child posed after it: swung so that it points
        // at that child, as the bone between two posed bones must
        for (size_t c = 0; c < nf; ++c)
        {
            const int k = rig.frames[c].parent;
            if (k < 0 || !trusted[c] || !have[size_t(k)] || trusted[size_t(k)] || rig.frames[size_t(k)].slot < 0)
                continue;
            float v0[3], v1[3];
            applyDir(world[size_t(k)], rig.frames[c].restLocal.pos, v0);
            for (int i = 0; i < 3; ++i)
                v1[i] = world[c].pos[i] - world[size_t(k)].pos[i];
            const float l0 = std::sqrt(v0[0] * v0[0] + v0[1] * v0[1] + v0[2] * v0[2]), l1 = std::sqrt(v1[0] * v1[0] + v1[1] * v1[1] + v1[2] * v1[2]);
            if (l0 < 1e-4f || l1 < 1e-4f)
                continue;
            for (int i = 0; i < 3; ++i)
                v0[i] /= l0, v1[i] /= l1;
            // the rotation taking v0 onto v1 (Rodrigues), applied to the bone's axes about its own position
            const float ax[3] = {v0[1] * v1[2] - v0[2] * v1[1], v0[2] * v1[0] - v0[0] * v1[2], v0[0] * v1[1] - v0[1] * v1[0]};
            const float co = v0[0] * v1[0] + v0[1] * v1[1] + v0[2] * v1[2], si = std::sqrt(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]);
            if (si < 1e-5f)
                continue;
            const float u[3] = {ax[0] / si, ax[1] / si, ax[2] / si};
            auto rot = [&](float *v) {
                const float d = u[0] * v[0] + u[1] * v[1] + u[2] * v[2];
                const float cr[3] = {u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};
                for (int i = 0; i < 3; ++i)
                    v[i] = v[i] * co + cr[i] * si + u[i] * d * (1.0f - co);
            };
            Mat &K = world[size_t(k)];
            rot(K.right);
            rot(K.up);
            rot(K.at);
        }
        // frames above the skeleton (and what hangs below them only): rigid with the first posed bone
        for (size_t f = 0; f < nf; ++f)
            if (!have[f])
            {
                const Rig::Node &n = rig.frames[f];
                world[f] = n.parent >= 0 && have[size_t(n.parent)] ? mul(world[size_t(n.parent)], n.restLocal) : mul(Q, n.restLtm);
                have[f] = 1;
            }
        return true;
    }
}
