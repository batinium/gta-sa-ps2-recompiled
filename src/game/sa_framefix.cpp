// [sa] CARS9 frame fix: see sa_framefix.h.
#include "game/sa_framefix.h"

#include "game/sa_addr.h"
#include "game/sa_guest.h" // the guest RAM view: rd32 / rdf / wrf / inRam
#include "game/sa_trainer.h" // postGuest: game-thread jobs
#include "game/sa_wideids.h" // the model-info table's address
#include "runtime/ps2_control.h"
#include "util/vec3.h" // sa_util::dist3
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace sa::framefix
{
    std::atomic<bool> g_on{sa_env::defaultOn("SA_MODDRAW_FRAMEFIX")};
    std::atomic<bool> g_pair{sa_env::defaultOn("SA_FRAMEFIX_PAIR")};
    std::atomic<bool> g_evict{sa_env::defaultOn("SA_FRAMEFIX_EVICT")};
    std::atomic<bool> g_wheels{sa_env::defaultOn("SA_FRAMEFIX_WHEELS")};
    std::atomic<bool> g_rot{sa_env::defaultOn("SA_FRAMEFIX_ROT")};

    namespace
    {
        using namespace ::gtasa::addr;
        using sa_guest::inRam;
        using sa_guest::rd32;
        using sa_guest::rdf;
        using Frames = std::vector<sa::rwpc::Frame>;

        std::atomic<uint64_t> g_jobs{0}, g_moved{0}, g_clumps{0}, g_ambiguous{0}, g_paired{0}, g_evicted{0};
        // [sa] FIX2: models fixed after their mod went off, while the game still has the stand-in: id -> the model's RpClump then.
        // Evicted (CStreaming::RemoveModel) once no car of it is left, so the next one comes from the disc with the disc's
        // collision, wheel / seat / lamp dummies too (the frame fix only moves part pivots).
        std::mutex g_pendMutex;
        std::unordered_map<int, uint32_t> g_pending;
        constexpr int kMaxKids = 64, kMaxDepth = 32;

        bool frameOk(uint32_t f) { return f && inRam(f, kFrameNext + 4u); }
        using sa_util::dist3;
        void localPos(uint32_t f, float *p)
        {
            for (int k = 0; k < 3; ++k)
                p[k] = rdf(f + kFrameModelling + 0x30u + 4u * uint32_t(k));
        }
        // [sa] MODREVERT: a frame's modelling matrix as 4 rows (right, up, at, pos) of 3 floats
        void frameRows(uint32_t at, float (*m)[3])
        {
            for (uint32_t r = 0; r < 4; ++r)
                for (uint32_t k = 0; k < 3; ++k)
                    m[r][k] = rdf(at + 0x10u * r + 4u * k);
        }
        // [sa] MODREVERT: the LTM of `f` and of its whole subtree rebuilt from the modelling matrices below the parent's LTM
        // (row vectors: ltm = modelling * parentLtm), so a changed ORIENTATION reaches the children, not just a moved position
        void refreshLtm(uint32_t parent, uint32_t f, int depth)
        {
            if (!frameOk(f) || !frameOk(parent) || depth > kMaxDepth)
                return;
            float m[4][3], p[4][3];
            frameRows(f + kFrameModelling, m);
            frameRows(parent + kFrameLtm, p);
            for (uint32_t r = 0; r < 4; ++r)
                for (uint32_t k = 0; k < 3; ++k)
                {
                    const float v = m[r][0] * p[0][k] + m[r][1] * p[1][k] + m[r][2] * p[2][k] + (r == 3 ? p[3][k] : 0.0f);
                    sa_guest::wrf(f + kFrameLtm + 0x10u * r + 4u * k, v);
                }
            int n = 0;
            for (uint32_t c = rd32(f + kFrameChild); frameOk(c) && n < kMaxKids; c = rd32(c + kFrameNext), ++n)
                refreshLtm(f, c, depth + 1);
        }

        struct Walk
        {
            const Frames &from, &to;
            std::vector<std::vector<int>> kids;
            std::vector<bool> used;
            int moved = 0, ambiguous = 0, paired = 0, named = 0, turnedCount = 0;
            // [sa] FIX2: the order of a frame's children in guest memory against the frame list (RenderWare links a child in
            // front of or behind its siblings): +1 the same, -1 reversed, 0 not known. Voted in a first walk that only reads
            // (`dry`): every two siblings matched without a doubt add a vote.
            int dir = 0, up = 0, down = 0;
            bool dry = false, pair = true;
            bool car = false; // [sa] WHEELSTALE: a live car's clump (its wheel dummies' z is the game's: suspension), not the model's
            std::string unsure; // the frame names left ambiguous (for the log)

            Walk(const Frames &f, const Frames &t) : from(f), to(t), kids(f.size()), used(f.size(), false)
            {
                for (size_t j = 0; j < f.size(); ++j)
                    if (f[j].parent >= 0 && size_t(f[j].parent) < f.size())
                        kids[size_t(f[j].parent)].push_back(int(j));
            }
            static bool samePos(const float *a, const float *b) { return dist3(a, b) < 1e-4f; }
            // [sa] MODREVERT: the whole local matrix (orientation too) when the switch is on, else the position only
            static bool sameLocal(const sa::rwpc::Mat &a, const sa::rwpc::Mat &b)
            {
                if (!samePos(a.pos, b.pos))
                    return false;
                if (!g_rot.load(std::memory_order_relaxed))
                    return true;
                for (int k = 0; k < 3; ++k)
                    if (std::fabs(a.right[k] - b.right[k]) > 1e-3f || std::fabs(a.up[k] - b.up[k]) > 1e-3f || std::fabs(a.at[k] - b.at[k]) > 1e-3f)
                        return false;
                return true;
            }
            static bool near(const float *a, const float *b) { return dist3(a, b) < 0.002f; }
            // [sa] WHEELSTALE: a live car's wheel dummy has the game's suspension z: matched by x / y only
            bool nearFrame(const float *p, int j) const
            {
                if (car && g_wheels.load(std::memory_order_relaxed) && from[size_t(j)].name.rfind("wheel", 0) == 0)
                    return std::fabs(p[0] - from[size_t(j)].local.pos[0]) < 0.002f && std::fabs(p[1] - from[size_t(j)].local.pos[1]) < 0.002f;
                return near(p, from[size_t(j)].local.pos);
            }
            // the guest frame's name (node-name plugin), lower case; "" when there is none or it is not text
            static std::string guestName(uint32_t c)
            {
                std::string n;
                if (!inRam(c + kFrameName, kFrameNameLen))
                    return n;
                for (uint32_t k = 0; k < kFrameNameLen; ++k)
                {
                    const uint32_t ch = sa_guest::rd8(c + kFrameName + k);
                    if (!ch)
                        return n;
                    if (ch < 0x20u || ch > 0x7Eu)
                        return {};
                    n += char(std::tolower(int(ch)));
                }
                return {}; // no NUL: not a name
            }
            static bool sameName(const std::string &lowerGuest, const std::string &layout)
            {
                if (lowerGuest.empty() || lowerGuest.size() != layout.size())
                    return false;
                for (size_t k = 0; k < layout.size(); ++k)
                    if (lowerGuest[k] != char(std::tolower(static_cast<unsigned char>(layout[k]))))
                        return false;
                return true;
            }
            // guest frame c (local position p, a child of guest frame g) is the layouts' frame `pick`: moved, then its children
            void place(uint32_t g, uint32_t c, const float *p, int pick, int depth)
            {
                used[size_t(pick)] = true;
                // [sa] WHEELSTALE: the wheel dummies of the model's clump are what the game's next car reads its wheel / suspension
                // positions from (and a live car's wheel x / y stay what it was cloned with), so they move like any other frame.
                // SA_FRAMEFIX_WHEELS=0: left as before (the game places a car's wheels itself every frame, the model's stay the stand-in's).
                if (!g_wheels.load(std::memory_order_relaxed) && from[size_t(pick)].name.rfind("wheel", 0) == 0)
                    return;
                // [sa] MODREVERT: the stand-in has the PC file's ORIENTATION too (bonnet / boot / petrol cap / chassis of some cars are
                // turned half a circle against the disc's): the whole matrix goes back, not only the position. A live car's wheel
                // dummies keep the game's own rotation (steering, spin) and their suspension z.
                const bool wheel = from[size_t(pick)].name.rfind("wheel", 0) == 0;
                const bool rot = g_rot.load(std::memory_order_relaxed) && !(car && wheel);
                const sa::rwpc::Mat &tw = to[size_t(pick)].local;
                float want[3] = {tw.pos[0], tw.pos[1], tw.pos[2]};
                if (car && wheel)
                    want[2] = p[2] + tw.pos[2] - from[size_t(pick)].local.pos[2]; // keep the game's suspension offset
                const float *rows[3] = {tw.right, tw.up, tw.at};
                bool turned = false;
                if (rot)
                    for (uint32_t r = 0; r < 3 && !turned; ++r)
                        for (uint32_t k = 0; k < 3; ++k)
                            if (std::fabs(rdf(c + kFrameModelling + 0x10u * r + 4u * k) - rows[r][k]) > 1e-3f)
                                turned = true;
                if (!dry && (turned || !samePos(want, p)))
                {
                    for (int k = 0; k < 3; ++k)
                        sa_guest::wrf(c + kFrameModelling + 0x30u + 4u * uint32_t(k), want[k]);
                    if (rot)
                        for (uint32_t r = 0; r < 3; ++r)
                            for (uint32_t k = 0; k < 3; ++k)
                                sa_guest::wrf(c + kFrameModelling + 0x10u * r + 4u * k, rows[r][k]);
                    sa_guest::wr32(c + kFrameModelling + 0xCu, rd32(c + kFrameModelling + 0xCu) & ~kRwMatrixIdentityFlag);
                    refreshLtm(g, c, depth + 1);
                    ++moved;
                    if (turned)
                        ++turnedCount;
                }
                walk(c, pick, depth + 1);
            }
            // the children of guest frame g (the layouts' frame i)
            void walk(uint32_t g, int i, int depth)
            {
                if (depth > kMaxDepth)
                    return;
                struct Kid
                {
                    uint32_t c;
                    float p[3];
                };
                std::vector<Kid> ks;
                int n = 0;
                for (uint32_t c = rd32(g + kFrameChild); frameOk(c) && n < kMaxKids; c = rd32(c + kFrameNext), ++n)
                {
                    Kid k{c, {}};
                    localPos(c, k.p);
                    ks.push_back(k);
                }
                std::vector<size_t> clashed;
                int last = -1;
                for (size_t s = 0; s < ks.size(); ++s)
                {
                    int pick = -1;
                    bool clash = false;
                    for (int j : kids[size_t(i)])
                        if (!used[size_t(j)] && nearFrame(ks[s].p, j))
                        {
                            if (pick < 0)
                                pick = j;
                            else if (!sameLocal(from[size_t(j)].local, from[size_t(pick)].local) || !sameLocal(to[size_t(j)].local, to[size_t(pick)].local))
                                clash = true; // two frames here that move differently: decided below (or left)
                        }
                    if (pick < 0)
                        continue;
                    if (clash)
                    {
                        clashed.push_back(s);
                        continue;
                    }
                    if (last >= 0)
                        ++(pick > last ? up : down);
                    last = pick;
                    place(g, ks[s].c, ks[s].p, pick, depth);
                }
                // [sa] FIX2: guest frames at one position that stand for frames moving to different places (a PC file with several
                // parts on one pivot): paired with those frames in frame-list order, then descended like the others. Before, the
                // walk left them and everything below them (the Buffalo: 0 moved, the whole body at the PC pivots).
                std::vector<bool> taken(ks.size(), false);
                for (const size_t a : clashed)
                {
                    if (taken[a])
                        continue;
                    std::vector<size_t> grp;
                    for (const size_t b : clashed)
                        if (!taken[b] && near(ks[a].p, ks[b].p))
                            grp.push_back(b), taken[b] = true;
                    std::vector<int> cand; // the frames of that position not matched yet, in frame-list order
                    for (int j : kids[size_t(i)])
                        if (!used[size_t(j)] && near(ks[a].p, from[size_t(j)].local.pos))
                            cand.push_back(j);
                    if (!dry && pair) // first by the frame name the guest keeps (exact), then the rest by order
                        for (size_t m = 0; m < grp.size();)
                        {
                            const std::string gn = guestName(ks[grp[m]].c);
                            const auto hit = std::find_if(cand.begin(), cand.end(), [&](int j) { return sameName(gn, from[size_t(j)].name); });
                            if (hit == cand.end())
                            {
                                ++m;
                                continue;
                            }
                            const int j = *hit;
                            cand.erase(hit);
                            const size_t s = grp[m];
                            grp.erase(grp.begin() + long(m));
                            place(g, ks[s].c, ks[s].p, j, depth);
                            ++named;
                        }
                    if (grp.empty())
                        continue;
                    if (dry || !pair || dir == 0 || cand.size() != grp.size())
                    {
                        if (!dry)
                        {
                            ambiguous += int(grp.size());
                            for (int j : cand)
                                if (unsure.size() < 200)
                                    unsure += (unsure.empty() ? "" : ",") + from[size_t(j)].name;
                        }
                        continue;
                    }
                    for (size_t m = 0; m < grp.size(); ++m)
                    {
                        const int j = dir > 0 ? cand[m] : cand[cand.size() - 1 - m];
                        place(g, ks[grp[m]].c, ks[grp[m]].p, j, depth);
                        ++paired;
                    }
                }
            }
            // a read-only walk for the order votes, then the walk that moves
            void run(uint32_t root, int i)
            {
                dry = true;
                walk(root, i, 0);
                dir = up > 0 && down == 0 ? 1 : down > 0 && up == 0 ? -1 : 0;
                dry = false;
                std::fill(used.begin(), used.end(), false);
                walk(root, i, 0);
            }
        };

        int rootOf(const Frames &f)
        {
            for (size_t j = 0; j < f.size(); ++j)
                if (f[j].parent < 0)
                    return int(j);
            return -1;
        }

        // the model's clump and the clumps of its live cars
        std::vector<uint32_t> clumpsOf(int id)
        {
            std::vector<uint32_t> out;
            const uint32_t mi = rd32(::gtasa::wideids::kModelInfoPtrs + 4u * uint32_t(id));
            if (inRam(mi, 0x20u) && inRam(rd32(mi + 0x1Cu), 8u)) // +0x1C the model's RpClump (as sa_moddraw guestStateOf)
                out.push_back(rd32(mi + 0x1Cu));
            const uint32_t pool = rd32(kVehPoolPtr);
            if (!inRam(pool, 12u))
                return out;
            const uint32_t objs = rd32(pool), flags = rd32(pool + 4u), size = rd32(pool + 8u);
            for (uint32_t s = 0; s < size && s < 4096u && inRam(flags + s, 1u); ++s)
            {
                if (sa_guest::rd8(flags + s) & 0x80) // free slot
                    continue;
                const uint32_t v = objs + s * kVehPoolStride;
                if (!inRam(v, kVehPoolStride) || int(sa_guest::rd16(v + kEntModelIndex)) != id)
                    continue;
                const uint32_t c = rd32(v + kEntRwObject);
                if (inRam(c, 8u) && sa_guest::rd8(c) == 2) // RwObject type 2: an RpClump
                    out.push_back(c);
            }
            return out;
        }

        void dumpTree(uint32_t f, int depth, std::string &out)
        {
            if (!frameOk(f) || depth > kMaxDepth)
                return;
            float p[3];
            localPos(f, p);
            char b[200];
            // [sa] MODREVERT: the orientation too (right / up / at x, y, z rounded to 0.01 ... the two big components say a half turn)
            std::snprintf(b, sizeof(b), " ;; %*s%08x %.3f %.3f %.3f r[%.2f %.2f %.2f|%.2f %.2f %.2f|%.2f %.2f %.2f] %s", depth * 2, "", f, p[0], p[1], p[2],
                          rdf(f + kFrameModelling), rdf(f + kFrameModelling + 4u), rdf(f + kFrameModelling + 8u), rdf(f + kFrameModelling + 0x10u),
                          rdf(f + kFrameModelling + 0x14u), rdf(f + kFrameModelling + 0x18u), rdf(f + kFrameModelling + 0x20u),
                          rdf(f + kFrameModelling + 0x24u), rdf(f + kFrameModelling + 0x28u), Walk::guestName(f).c_str());
            out += b;
            int n = 0;
            for (uint32_t c = rd32(f + kFrameChild); frameOk(c) && n < kMaxKids; c = rd32(c + kFrameNext), ++n)
                dumpTree(c, depth + 1, out);
        }
    }

    bool postMove(int id, const std::string &name, std::vector<sa::rwpc::Frame> from, std::vector<sa::rwpc::Frame> to, bool modOff)
    {
        if (!g_on.load(std::memory_order_relaxed) || id < 0 || from.size() != to.size() || from.empty() || !::gtasa::trainer::guestAvailable())
            return false;
        auto job = std::make_shared<std::pair<Frames, Frames>>(std::move(from), std::move(to));
        return ::gtasa::trainer::postGuest([id, name, job, modOff](uint32_t, uint32_t, int) {
            const int root = rootOf(job->first);
            int moved = 0, ambiguous = 0, clumps = 0, paired = 0, named = 0, turned = 0, dirs[3] = {0, 0, 0};
            std::string unsure;
            const std::vector<uint32_t> cs = root >= 0 ? clumpsOf(id) : std::vector<uint32_t>{};
            const uint32_t miNow = rd32(::gtasa::wideids::kModelInfoPtrs + 4u * uint32_t(id));
            const uint32_t modelClump = inRam(miNow, 0x20u) ? rd32(miNow + kMiVehClump) : 0u;
            for (const uint32_t c : cs)
            {
                const uint32_t f = rd32(c + kClumpFrame);
                if (!frameOk(f))
                    continue;
                Walk w(job->first, job->second);
                w.car = c != modelClump;
                w.pair = g_pair.load(std::memory_order_relaxed);
                w.run(f, root);
                moved += w.moved;
                ambiguous += w.ambiguous;
                paired += w.paired;
                named += w.named;
                turned += w.turnedCount;
                clumps += w.moved > 0;
                ++dirs[w.dir + 1];
                if (unsure.empty())
                    unsure = w.unsure;
            }
            ++g_jobs;
            g_moved += uint64_t(moved);
            g_clumps += uint64_t(clumps);
            g_ambiguous += uint64_t(ambiguous);
            g_paired += uint64_t(paired + named);
            std::fprintf(stderr,
                         "[framefix] %s (id %d): %d frames moved (%d of them turned) in %d clumps (the model and its cars); frames on one pivot: %d paired by name, %d by "
                         "frame order (child order: %d same, %d reversed, %d unknown), %d left (ambiguous)%s%s\n",
                         name.c_str(), id, moved, turned, clumps, named, paired, dirs[2], dirs[0], dirs[1], ambiguous, unsure.empty() ? "" : ": ", unsure.c_str());
            {
                std::lock_guard<std::mutex> lock(g_pendMutex);
                const uint32_t mi = rd32(::gtasa::wideids::kModelInfoPtrs + 4u * uint32_t(id));
                if (modOff && g_evict.load(std::memory_order_relaxed) && inRam(mi, 0x20u) && inRam(rd32(mi + kMiVehClump), 8u))
                    g_pending[id] = rd32(mi + kMiVehClump);
                else
                    g_pending.erase(id); // turned on again: the game's copy is the stand-in's to keep
            }
            return ::gtasa::trainer::GuestStep{};
        });
    }

    std::string moddrawFields()
    {
        return std::string(" framefix=") + (g_on ? "on" : "off") + " framefix_jobs=" + std::to_string(g_jobs.load()) + " framefix_moved=" + std::to_string(g_moved.load()) +
               " framefix_clumps=" + std::to_string(g_clumps.load()) + " framefix_ambiguous=" + std::to_string(g_ambiguous.load()) +
               " framefix_pair=" + (g_pair ? "on" : "off") + " framefix_paired=" + std::to_string(g_paired.load()) + " framefix_evict=" + (g_evict ? "on" : "off") +
               " framefix_evicted=" + std::to_string(g_evicted.load()) + " framefix_wheels=" + (g_wheels ? "on" : "off") + " framefix_rot=" + (g_rot ? "on" : "off");
    }

    void install()
    {
        if (!::gtasa::trainer::guestAvailable())
            return;
        // [sa] FIX2: every 30 frames, a fixed model of a mod turned off whose cars are all gone is evicted, as the game's own
        // streaming does with an unused model: loaded, no reference, no game / mission / keep flag. Dropped from the list when the
        // game loaded or removed it meanwhile (its clump changed).
        ::gtasa::trainer::addFrameCallback([n = 0u]() mutable {
            if (++n % 30u)
                return;
            std::lock_guard<std::mutex> lock(g_pendMutex);
            for (auto it = g_pending.begin(); it != g_pending.end();)
            {
                const uint32_t id = uint32_t(it->first);
                const uint32_t mi = rd32(::gtasa::wideids::kModelInfoPtrs + 4u * id);
                const uint32_t si = ::gtasa::wideids::kStreamingInfo + kStreamInfoStride * id + kStreamInfoState;
                if (!g_evict.load(std::memory_order_relaxed) || !inRam(mi, 0x20u) || rd32(mi + kMiVehClump) != it->second || !inRam(si, 1u))
                {
                    it = g_pending.erase(it);
                    continue;
                }
                if (sa_guest::rd16(mi + kMiRefs) != 0u || sa_guest::rd8(si) != 1u) // a car of it left, or not plainly loaded
                {
                    ++it;
                    continue;
                }
                const uint32_t clump = it->second;
                it = g_pending.erase(it);
                ::gtasa::trainer::postGuest([id, mi, si, clump](uint32_t, uint32_t, int stage) {
                    ::gtasa::trainer::GuestStep s;
                    if (stage > 0)
                    {
                        ++g_evicted;
                        std::fprintf(stderr, "[framefix] model %u evicted (no car of it left): the game loads it from the disc when it needs it again\n", id);
                        return s;
                    }
                    if (rd32(mi + kMiVehClump) != clump || sa_guest::rd16(mi + kMiRefs) != 0u || sa_guest::rd8(si) != 1u)
                        return s; // changed since the check
                    s.done = false;
                    s.addr = kFnRemoveModel;
                    s.a[0] = id;
                    return s;
                });
            }
        });
        ps2control::addCommand("framefix", [](const std::string &args, ps2control::Reply reply) {
            if (args.rfind("dump ", 0) != 0 || args.size() < 6 || args[5] < '0' || args[5] > '9')
                return reply("error usage: framefix dump ID (a vehicle model id: `carlogic dump NAME` names it)");
            const int id = std::atoi(args.c_str() + 5);
            std::string out = "ok id " + std::to_string(id);
            const std::vector<uint32_t> cs = clumpsOf(id);
            for (size_t k = 0; k < cs.size() && k < 2; ++k)
            {
                out += k == 0 ? " ;; clump " : " ;; car clump ";
                char b[16];
                std::snprintf(b, sizeof(b), "%08x", cs[k]);
                out += b;
                dumpTree(rd32(cs[k] + kClumpFrame), 0, out);
            }
            out += " ;; clumps " + std::to_string(cs.size());
            reply(out);
        });
    }
}
