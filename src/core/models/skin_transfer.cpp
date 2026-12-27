// See skin_transfer.h.
#include "skin_transfer.h"

#include "util/strfmt.h"

#include <algorithm>
#include <cmath>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <exception>
#include <map>
#include <mutex>
#include <thread>

namespace core::skintransfer
{
    namespace
    {
        constexpr uint32_t kLow = 0xFFFu; // the bits of a word the mark takes

        uint32_t check(uint32_t x, uint32_t y) { return (0xA5Cu ^ (x * 0x9E1u + y * 0x3B7u + 0x5A3u)) & kLow; }

        enum State : int { Idle, Loading, Ready, Failed };

        struct StandIn
        {
            uint32_t id = 0, count = 0;
            std::string name;
            Loader load;
            std::atomic<int> state{Idle};
            std::shared_ptr<const HostModel> model;
            std::string why;
            // drawing thread only
            std::vector<float> bind;            // 3 per vertex, as seen
            std::vector<uint8_t> bindSeen;      // 1 once its bind position is known
            uint32_t bindKnown = 0;
            std::vector<std::vector<uint32_t>> nearest; // per host mesh, per host vertex: the stand-in vertex it goes with
            std::vector<std::vector<float>> placed;     // per host mesh: its bind pose in the stand-in's space
            Placement placement;
            bool fixedPlacement = false;
            uint64_t person = 0;                // the draw being collected
            std::vector<uint32_t> stamp;        // per vertex: the draw it was last seen in
            uint32_t draw = 1, seenNow = 0;
            std::vector<float> matrices;        // 12 per vertex
            std::vector<uint8_t> colours;       // 4 per vertex
            std::vector<std::vector<core::modelswap::Vertex>> out; // per host mesh
            uint64_t drawn = 0, partial = 0;
        };
        std::map<uint32_t, std::unique_ptr<StandIn>> g_standIns; // made before the game draws
        std::atomic<bool> g_on{true};

        void loadStandIn(StandIn *s)
        {
            std::string why;
            std::shared_ptr<const HostModel> m = core::modelswap::loadCatching(s->load, why); // not read: the stand-in is drawn
            if (m && !m->meshes.empty())
            {
                s->model = std::move(m);
                s->state.store(Ready, std::memory_order_release);
                std::fprintf(stderr, "[skins] %s: %zu meshes, %zu KB of pictures\n", s->name.c_str(), s->model->meshes.size(), s->model->textureBytes >> 10);
                return;
            }
            s->why = why.empty() ? "nothing to draw" : why;
            s->state.store(Failed, std::memory_order_release);
            std::fprintf(stderr, "[skins] %s: not used (%s)\n", s->name.c_str(), s->why.c_str());
        }

        void queueLoad(StandIn &s)
        {
            int idle = Idle;
            if (s.state.compare_exchange_strong(idle, Loading))
                core::modelswap::runOnLoadingThread([&s] { loadStandIn(&s); });
        }

        uint32_t nearestOf(const float *p, const std::vector<float> &to, size_t step, float &distance)
        {
            uint32_t best = 0;
            float d2 = 1e30f;
            for (size_t i = 0; i + 2 < to.size(); i += 3 * step)
            {
                const float dx = p[0] - to[i], dy = p[1] - to[i + 1], dz = p[2] - to[i + 2], d = dx * dx + dy * dy + dz * dz;
                if (d < d2)
                    d2 = d, best = static_cast<uint32_t>(i / 3);
            }
            distance = std::sqrt(d2);
            return best;
        }

        // A corner of the host's mesh that hangs far from the body may be nearest to another limb (a coat's hem to a finger) and would be
        // pulled along by it: one whose stand-in vertex lies far from those of most of its neighbours goes with its nearest neighbour.
        void mendTorn(const std::vector<uint32_t> &strip, const std::vector<float> &placed, const std::vector<float> &standIn, std::vector<uint32_t> &near)
        {
            constexpr float kTorn = 0.15f; // farther apart on the stand-in than on the host by this: about a hand's width from the body
            const auto apart = [](const std::vector<float> &in, uint32_t a, uint32_t b) {
                return std::hypot(in[a * 3u] - in[b * 3u], in[a * 3u + 1u] - in[b * 3u + 1u], in[a * 3u + 2u] - in[b * 3u + 2u]);
            };
            const auto torn = [&](uint32_t a, uint32_t b) { return apart(standIn, near[a], near[b]) > apart(placed, a, b) + kTorn; };
            const auto eachEdge = [&](const auto &with) {
                for (size_t k = 0; k + 2 < strip.size(); ++k)
                    if (const uint32_t a = strip[k], b = strip[k + 1], c = strip[k + 2]; a != b && b != c && a != c)
                        with(a, b), with(b, a), with(b, c), with(c, b), with(a, c), with(c, a);
            };
            std::vector<uint32_t> edges(near.size(), 0u), bad(near.size(), 0u);
            eachEdge([&](uint32_t a, uint32_t b) { ++edges[a], bad[a] += torn(a, b); });
            const auto astray = [&](uint32_t v) { return bad[v] * 2u > edges[v]; };
            std::vector<uint32_t> mended = near;
            std::vector<float> closest(near.size(), 1e30f);
            eachEdge([&](uint32_t a, uint32_t b) {
                if (const float d = apart(placed, a, b); astray(a) && !astray(b) && d < closest[a])
                    closest[a] = d, mended[a] = near[b];
            });
            near = std::move(mended);
        }

        // each host vertex: the stand-in vertex nearest to it in the bind pose (the host's placed first: align())
        void bindHost(StandIn &s)
        {
            std::vector<float> all;
            for (const HostMesh &m : s.model->meshes)
                all.insert(all.end(), m.bind.begin(), m.bind.end());
            if (!s.fixedPlacement)
                s.placement = align(all, s.bind);
            std::fprintf(stderr, "[skins] %s: turned %d, moved %.3f %.3f %.3f, %.1f cm from the stand-in on average\n", s.name.c_str(), s.placement.turn,
                         s.placement.move[0], s.placement.move[1], s.placement.move[2], s.placement.cost * 100.0f);
            s.nearest.clear();
            s.placed.clear();
            for (const HostMesh &m : s.model->meshes)
            {
                std::vector<uint32_t> near(m.bind.size() / 3u, 0u);
                std::vector<float> placed(m.bind.size());
                for (size_t v = 0; v < near.size(); ++v)
                {
                    float *p = &placed[v * 3u];
                    s.placement.apply(&m.bind[v * 3u], p);
                    float best = 1e30f;
                    for (uint32_t i = 0; i < s.count; ++i)
                    {
                        const float *q = &s.bind[size_t{i} * 3u];
                        const float dx = p[0] - q[0], dy = p[1] - q[1], dz = p[2] - q[2], d = dx * dx + dy * dy + dz * dz;
                        if (d < best)
                            best = d, near[v] = i;
                    }
                }
                mendTorn(m.strip, placed, s.bind, near);
                s.nearest.push_back(std::move(near));
                s.placed.push_back(std::move(placed));
            }
            s.out.assign(s.model->meshes.size(), {});
        }

        void makeDraws(StandIn &s, Take &take)
        {
            const HostModel &model = *s.model;
            for (size_t mi = 0; mi < model.meshes.size(); ++mi)
            {
                const HostMesh &m = model.meshes[mi];
                std::vector<core::modelswap::Vertex> &out = s.out[mi];
                out.resize(m.strip.size());
                for (size_t k = 0; k < m.strip.size(); ++k)
                {
                    const uint32_t v = m.strip[k], b = s.nearest[mi][v];
                    const float *p = &s.placed[mi][size_t{v} * 3u], *x = &s.matrices[size_t{b} * 12u];
                    core::modelswap::Vertex &o = out[k];
                    for (int lane = 0; lane < 3; ++lane)
                        o.pos[lane] = x[lane] * p[0] + x[3 + lane] * p[1] + x[6 + lane] * p[2] + x[9 + lane];
                    o.uv[0] = m.uvs[size_t{v} * 2u], o.uv[1] = m.uvs[size_t{v} * 2u + 1u], o.uv[2] = 1.0f;
                    std::memcpy(o.colour, &s.colours[size_t{b} * 4u], 4);
                    o.night = 0;
                }
                if (out.size() >= 3u && m.texture)
                    take.draws.push_back({out.data(), static_cast<uint32_t>(out.size()), m.texture,
                                          0xF4ull << 56 | uint64_t{s.id} << 16 | mi, m.blend});
            }
        }
    }

    void Placement::apply(const float *in, float *out) const
    {
        float x = in[0], y = in[1];
        for (int i = 0; i < (turn & 3); ++i)
        {
            const float t = x;
            x = -y, y = t;
        }
        out[0] = x + move[0], out[1] = y + move[1], out[2] = in[2] + move[2];
    }

    Placement align(const std::vector<float> &host, const std::vector<float> &standIn)
    {
        Placement best;
        best.cost = 1e30f;
        const size_t hostCount = host.size() / 3u, standCount = standIn.size() / 3u;
        if (!hostCount || !standCount)
            return best;
        const size_t hostStep = std::max<size_t>(1, hostCount / 150u), standStep = std::max<size_t>(1, standCount / 400u);
        const auto cost = [&](const Placement &p, size_t hs, size_t ss) {
            double sum = 0.0;
            size_t n = 0;
            for (size_t i = 0; i < hostCount; i += hs, ++n)
            {
                float q[3], d;
                p.apply(&host[i * 3u], q);
                nearestOf(q, standIn, ss, d);
                sum += d;
            }
            return static_cast<float>(sum / double(std::max<size_t>(n, 1)));
        };
        for (int turn = 0; turn < 4; ++turn)
            for (int cm = -200; cm <= 200; cm += 2)
            {
                Placement p;
                p.turn = turn;
                p.move[2] = float(cm) / 100.0f;
                p.cost = cost(p, hostStep, standStep);
                if (p.cost < best.cost)
                    best = p;
            }
        // move by the mean of what is left to the nearest vertices, of the closer half: parts the stand-in has nothing like (a hat's
        // tip) would pull the rest along
        best.cost = cost(best, hostStep, 1);
        for (int round = 0; round < 6; ++round)
        {
            double shift[3] = {};
            size_t used = 0;
            for (size_t i = 0; i < hostCount; i += hostStep)
            {
                float q[3], d;
                best.apply(&host[i * 3u], q);
                const uint32_t k = nearestOf(q, standIn, 1, d);
                if (d > best.cost)
                    continue;
                ++used;
                for (int a = 0; a < 3; ++a)
                    shift[a] += standIn[size_t{k} * 3u + a] - q[a];
            }
            if (!used)
                break;
            const double n = double(used);
            Placement next = best;
            for (int a = 0; a < 3; ++a)
                next.move[a] += static_cast<float>(shift[a] / n);
            next.cost = cost(next, hostStep, 1);
            if (next.cost >= best.cost)
                break;
            best = next;
        }
        return best;
    }

    void markPosition(uint32_t standIn, uint32_t index, uint32_t xyz[3])
    {
        const uint32_t x = index & kLow, y = ((index >> 12) & 0xFu) | (standIn & 0xFFu) << 4;
        xyz[0] = (xyz[0] & ~kLow) | x;
        xyz[1] = (xyz[1] & ~kLow) | y;
        xyz[2] = (xyz[2] & ~kLow) | check(x, y);
    }

    bool readMark(const uint32_t xyz[3], uint32_t &standIn, uint32_t &index)
    {
        const uint32_t x = xyz[0] & kLow, y = xyz[1] & kLow;
        if ((xyz[2] & kLow) != check(x, y) || (y >> 4) == 0u)
            return false;
        standIn = y >> 4;
        index = x | (y & 0xFu) << 12;
        return true;
    }

    void addStandIn(uint32_t standIn, const std::string &name, uint32_t vertices, Loader load, const Placement *fixed)
    {
        if (!standIn || standIn > kMostStandIns || !vertices || vertices > kMostVertices || g_standIns.count(standIn))
            return;
        auto s = std::make_unique<StandIn>();
        s->id = standIn, s->count = vertices, s->name = name, s->load = std::move(load);
        if (fixed)
            s->placement = *fixed, s->fixedPlacement = true;
        s->bind.assign(size_t{vertices} * 3u, 0.0f);
        s->bindSeen.assign(vertices, 0u);
        s->stamp.assign(vertices, 0u);
        s->matrices.assign(size_t{vertices} * 12u, 0.0f);
        s->colours.assign(size_t{vertices} * 4u, 0u);
        g_standIns[standIn] = std::move(s);
    }

    size_t standInCount() { return g_standIns.size(); }

    Take noteVertices(uint32_t standIn, uint64_t person, const Seen *vertices, uint32_t count)
    {
        Take take;
        const auto it = g_standIns.find(standIn);
        if (it == g_standIns.end())
            return take;
        StandIn &s = *it->second;
        take.known = true;
        const int state = s.state.load(std::memory_order_acquire);
        if (state == Idle)
            queueLoad(s);
        if (person != s.person) // another person, or the next picture: a new draw
        {
            if (s.seenNow)
                ++s.partial;
            s.person = person;
            s.draw = s.draw + 1u ? s.draw + 1u : 1u;
            s.seenNow = 0;
        }
        for (uint32_t i = 0; i < count; ++i)
        {
            const Seen &v = vertices[i];
            if (v.index >= s.count)
                continue;
            if (!s.bindSeen[v.index])
            {
                std::copy_n(v.bind, 3, &s.bind[size_t{v.index} * 3u]);
                s.bindSeen[v.index] = 1u;
                ++s.bindKnown;
            }
            std::copy_n(v.matrix, 12, &s.matrices[size_t{v.index} * 12u]);
            std::memcpy(&s.colours[size_t{v.index} * 4u], v.colour, 4);
            if (s.stamp[v.index] != s.draw)
                s.stamp[v.index] = s.draw, ++s.seenNow;
        }
        const bool ready = state == Ready && g_on.load(std::memory_order_relaxed) && s.bindKnown == s.count;
        take.leaveOut = ready;
        if (ready && s.seenNow == s.count) // the last batch of this draw of it
        {
            if (s.nearest.empty())
                bindHost(s);
            makeDraws(s, take);
            ++s.drawn;
            s.seenNow = 0;
            s.draw = s.draw + 1u ? s.draw + 1u : 1u;
        }
        return take;
    }

    void setStandInsDrawn(bool on) { g_on = on; }

    std::string report()
    {
        std::string out = sa_str::fmt("ok %s, %zu stand-ins;", g_on ? "on" : "off", g_standIns.size());
        for (const auto &[id, s] : g_standIns)
        {
            const int state = s->state.load();
            out += sa_str::fmt(" %u %s %s", id, s->name.c_str(), state == Ready ? "ready" : state == Loading ? "loading" : state == Failed ? "failed" : "unseen");
            if (state == Failed)
                out += " (" + s->why + ")";
            out += sa_str::fmt(" seen %u/%u drawn %llu partial %llu", s->bindKnown, s->count, static_cast<unsigned long long>(s->drawn),
                               static_cast<unsigned long long>(s->partial));
            if (s->bindKnown) // where its first vertex was last drawn
            {
                const float *m = &s->matrices[0], *b = &s->bind[0];
                float at[3];
                for (int lane = 0; lane < 3; ++lane)
                    at[lane] = m[lane] * b[0] + m[3 + lane] * b[1] + m[6 + lane] * b[2] + m[9 + lane];
                out += sa_str::fmt(" at %.2f %.2f %.2f", at[0], at[1], at[2]);
            }
            out += ";";
        }
        return out;
    }
}
