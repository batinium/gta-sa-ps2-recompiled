// [sa] CLEO+ render objects: see sa_cleo_render.h.
#include "game/sa_cleo_render.h"

#include "game/sa_addr.h"
#include "game/sa_cleo_memshim.h"
#include "game/sa_guest.h"
#include "game/sa_trainer.h"
#include "util/env.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>

namespace gtasa::cleo::render
{
    namespace
    {
        namespace a = ::gtasa::addr;
        
        constexpr uint32_t kPtrMask = 0x1FFFFFFFu; // guest pointers may carry the uncached / mirror bits
        constexpr uint32_t kFlags = 0x1Cu, kMatrix = 0x14u;         // CEntity: the flags byte (disassembly of CWorld::Add 0x27DEA0), its matrix pointer
        constexpr uint8_t kCollides = 0x01u, kStatic = 0x04u, kVisible = 0x80u; // bits of the flags byte (same as the PC's)
        constexpr uint16_t kDeleteObject = 0x0108;
        constexpr size_t kMost = 256;

        struct Entry
        {
            Spec spec;
            uint32_t object = 0;
            bool visible = true;
            float scale[3] = {1, 1, 1};
            float last[4][3] = {};
            bool placed = false, hidden = false;
        };
        std::map<uint32_t, Entry> g_entries; // by the object's handle
        Spec g_staged;
        bool g_hasStaged = false;
        std::deque<Call> g_calls;
        size_t g_moved = 0, g_skipped = 0, g_lost = 0;

        using sa_guest::rd32, sa_guest::rd16, sa_guest::rdf, sa_guest::rd8, sa_guest::wr8, sa_guest::wrf, sa_guest::inRam;
        memshim::Guest renderGuest() { return {trainer::guestRam(), PS2_RAM_SIZE}; }

        void rotMat(int axis, float deg, float m[3][3])
        {
            const float r = deg * 3.14159265f / 180.0f, c = std::cos(r), s = std::sin(r);
            const float id[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
            std::memcpy(m, id, sizeof id);
            // RenderWare's rows: a turn about x takes up (0,1,0) to (0,c,s); about y takes at to (-s,0,c)... the row-vector forms
            if (axis == 0)
                m[1][1] = c, m[1][2] = s, m[2][1] = -s, m[2][2] = c;
            else if (axis == 1)
                m[0][0] = c, m[0][2] = -s, m[2][0] = s, m[2][2] = c;
            else
                m[0][0] = c, m[0][1] = s, m[1][0] = -s, m[1][1] = c;
        }
        void mulRows(const float x[3][3], const float y[3][3], float o[3][3]) // x applied first, then y (row vectors)
        {
            float t[3][3];
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                    t[i][j] = x[i][0] * y[0][j] + x[i][1] * y[1][j] + x[i][2] * y[2][j];
            std::memcpy(o, t, sizeof t);
        }
        void writeObject(uint32_t obj, const float m[4][3])
        {
            const uint32_t at = rd32(obj + kMatrix) & kPtrMask;
            if (!inRam(at, 0x40))
                return;
            for (uint32_t row = 0; row < 4; ++row)
                for (uint32_t k = 0; k < 3; ++k)
                    wrf(at + 0x10u * row + 4u * k, m[row][k]);
        }
    } // namespace

    bool renderOn() // dup-ok: the commands' test has no game memory and carries a stand-in of the same name
    {
        static const bool on = sa_env::defaultOn("SA_CLEO_RENDER");
        return on;
    }
    void stageRender(const Spec &s) { g_staged = s, g_hasStaged = true; } // dup-ok: the commands' test has no game memory and carries a stand-in of the same name
    bool renderStaged() { return g_hasStaged; }
    void bindRender(uint32_t handle)
    {
        if (!g_hasStaged)
            return;
        g_hasStaged = false;
        const uint32_t obj = handle == ~0u ? 0 : memshim::pointerOf(renderGuest(), 'j', handle);
        if (!obj || g_entries.size() >= kMost)
            return;
        Entry e;
        e.spec = g_staged;
        e.object = obj;
        // a thing held in a hand does not fall, does not hit anything and is not hit: no collision, not moved by physics
        wr8(obj + kFlags, static_cast<uint8_t>((rd8(obj + kFlags) & ~kCollides) | kStatic));
        g_entries[handle] = e;
    }
    bool isRenderObject(uint32_t handle) { return g_entries.count(handle) != 0; } // dup-ok: the commands' test has no game memory and carries a stand-in of the same name
    void setObjectVisible(uint32_t handle, bool on) // dup-ok: the commands' test has no game memory and carries a stand-in of the same name
    {
        if (const auto it = g_entries.find(handle); it != g_entries.end())
            it->second.visible = on;
    }
    void setObjectScale(uint32_t handle, float x, float y, float z) // dup-ok: the commands' test has no game memory and carries a stand-in of the same name
    {
        if (const auto it = g_entries.find(handle); it != g_entries.end())
            it->second.scale[0] = x, it->second.scale[1] = y, it->second.scale[2] = z, it->second.placed = false;
    }
    void dropRender(uint32_t handle) { g_entries.erase(handle); } // dup-ok: the commands' test has no game memory and carries a stand-in of the same name

    bool entityMatrixOf(uint32_t entity, float m[4][3])
    {
        const uint32_t at = rd32(entity + kMatrix) & kPtrMask;
        if (!inRam(at, 0x40))
            return false;
        for (uint32_t row = 0; row < 4; ++row)
            for (uint32_t k = 0; k < 3; ++k)
            {
                m[row][k] = rdf(at + 0x10u * row + 4u * k);
                if (!std::isfinite(m[row][k]) || std::fabs(m[row][k]) > 20000.0f)
                    return false;
            }
        return true;
    }

    bool boneMatrixOf(uint32_t ped, uint32_t bone, float m[4][3])
    {
        uint32_t matrices = 0, ids = 0, n = 0;
        if (!sa_guest::pedBones(ped, matrices, ids, n))
            return false;
        for (uint32_t i = 0; i < n; ++i)
            if (rd32(ids + 0x10u * i) == bone)
            {
                for (uint32_t row = 0; row < 4; ++row)
                    for (uint32_t k = 0; k < 3; ++k)
                    {
                        m[row][k] = rdf(matrices + 0x40u * i + 0x10u * row + 4u * k);
                        if (!std::isfinite(m[row][k]) || std::fabs(m[row][k]) > 20000.0f)
                            return false;
                    }
                return true;
            }
        return false;
    }

    // A person who has not been drawn yet has all-zero bones, and one far off is not drawn any more: the bones are of the last frame it was drawn,
    // so a bone that is not near the person is not trusted (a thing in a hand is never more than a metre or two from the person's middle)
    bool boneNearPed(uint32_t ped, const float bone[4][3])
    {
        const uint32_t m = rd32(ped + kMatrix) & kPtrMask;
        if (!inRam(m, 0x40))
            return false;
        float d = 0, any = 0;
        for (int k = 0; k < 3; ++k)
            d += (bone[3][k] - rdf(m + 0x30 + 4 * k)) * (bone[3][k] - rdf(m + 0x30 + 4 * k)), any += std::fabs(bone[3][k]);
        return any > 0.0f && d < 9.0f;
    }

    void composeOnBone(const float bone[4][3], const float offset[3], const float rotation[3], const float scale[3], float out[4][3])
    {
        // a point goes: scaled, turned about z, y, then x (the plug-in calls RwMatrixRotate for x, y, z with "before"), moved by the offset, then onto the bone
        float rz[3][3], ry[3][3], rx[3][3], r[3][3] = {{scale[0], 0, 0}, {0, scale[1], 0}, {0, 0, scale[2]}};
        rotMat(2, rotation[2], rz), rotMat(1, rotation[1], ry), rotMat(0, rotation[0], rx);
        mulRows(r, rz, r), mulRows(r, ry, r), mulRows(r, rx, r);
        float b[3][3];
        for (int i = 0; i < 3; ++i)
            for (int k = 0; k < 3; ++k)
                b[i][k] = bone[i][k];
        mulRows(r, b, r);
        for (int i = 0; i < 3; ++i)
            for (int k = 0; k < 3; ++k)
                out[i][k] = r[i][k];
        for (int k = 0; k < 3; ++k)
            out[3][k] = bone[3][k] + offset[0] * bone[0][k] + offset[1] * bone[1][k] + offset[2] * bone[2][k];
    }

    void prepareRender()
    {
        const memshim::Guest g = renderGuest();
        g_moved = g_skipped = 0;
        if (g_entries.empty())
            return;
        for (auto it = g_entries.begin(); it != g_entries.end();)
        {
            Entry &e = it->second;
            const uint32_t obj = memshim::pointerOf(g, 'j', it->first);
            if (!obj || obj != e.object) // the object is gone (a game was loaded, the game removed it)
            {
                ++g_lost;
                it = g_entries.erase(it);
                continue;
            }
            const uint32_t ped = memshim::pointerOf(g, e.spec.kind, e.spec.ped);
            if (!ped)
            {
                Call c;
                c.command = kDeleteObject, c.a0 = it->first;
                g_calls.push_back(std::move(c));
                it = g_entries.erase(it);
                continue;
            }
            float bone[4][3], m[4][3];
            const bool pedShown = rd8(ped + kFlags) & kVisible;
            const bool show = e.visible && pedShown &&
                              (e.spec.kind == 'j' ? entityMatrixOf(ped, bone) : boneMatrixOf(ped, e.spec.bone, bone) && boneNearPed(ped, bone));
            if (!show)
            {
                if (!e.hidden)
                {
                    e.hidden = true;
                    Call c;
                    c.a0 = obj;
                    c.before = [obj] { wr8(obj + kFlags, static_cast<uint8_t>(rd8(obj + kFlags) & ~kVisible)); };
                    g_calls.push_back(std::move(c));
                }
                ++g_skipped, ++it;
                continue;
            }
            composeOnBone(bone, e.spec.offset, e.spec.rotation, e.scale, m);
            bool same = e.placed && !e.hidden;
            for (int i = 0; i < 4 && same; ++i)
                for (int k = 0; k < 3; ++k)
                    if (std::fabs(m[i][k] - e.last[i][k]) > (i == 3 ? 0.0015f : 0.002f))
                        same = false;
            if (same)
            {
                ++g_skipped, ++it;
                continue;
            }
            std::memcpy(e.last, m, sizeof m);
            e.placed = true, e.hidden = false;
            ++g_moved;
            // out of the world's lists at the old place, the matrix, back in at the new one (CWorld::Add also puts the matrix into RenderWare's frame)
            Call remove;
            remove.fn = a::kFnWorldRemove, remove.a0 = obj;
            g_calls.push_back(std::move(remove));
            Call add;
            add.fn = a::kFnWorldAdd, add.a0 = obj;
            float copy[4][3];
            std::memcpy(copy, m, sizeof m);
            add.before = [obj, copy] {
                writeObject(obj, copy);
                wr8(obj + kFlags, static_cast<uint8_t>(rd8(obj + kFlags) | kVisible));
            };
            g_calls.push_back(std::move(add));
            ++it;
        }
    }
    bool nextRenderCall(Call &c)
    {
        const bool have = !g_calls.empty();
        if (have)
            c = std::move(g_calls.front()), g_calls.pop_front();
        return have;
    }
    bool renderPending() { return !g_calls.empty(); }
    void forgetRender() // dup-ok: the commands' test has no game memory and carries a stand-in of the same name
    {
        g_entries.clear();
        g_calls.clear();
        g_hasStaged = false;
    }
    std::string renderDetail()
    {
        std::string out = renderSummary();
        const memshim::Guest g = renderGuest();
        int shown = 0;
        char line[320];
        for (const auto &[handle, e] : g_entries)
        {
            if (++shown > 14)
                break;
            const uint32_t obj = memshim::pointerOf(g, 'j', handle), ped = memshim::pointerOf(g, e.spec.kind, e.spec.ped), mat = obj ? rd32(obj + kMatrix) & kPtrMask : 0;
            float bone[4][3] = {};
            const bool have = ped && (e.spec.kind == 'j' ? entityMatrixOf(ped, bone) : boneMatrixOf(ped, e.spec.bone, bone));
            std::snprintf(line, sizeof line, " ;; obj %u model %u %s %u bone %u flags 0x%02X at (%.1f %.1f %.1f) bone %s(%.1f %.1f %.1f) %s", handle,
                          obj ? rd16(obj + 0x22) : 0u, e.spec.kind == 'j' ? "on object" : "ped", e.spec.ped, e.spec.bone, obj ? rd8(obj + kFlags) : 0u,
                          inRam(mat, 0x40) ? rdf(mat + 0x30) : 0.0f, inRam(mat, 0x40) ? rdf(mat + 0x34) : 0.0f, inRam(mat, 0x40) ? rdf(mat + 0x38) : 0.0f,
                          have ? "" : "missing ", bone[3][0], bone[3][1], bone[3][2], e.hidden ? "hidden" : e.placed ? "placed" : "waiting");
            out += line;
            const uint32_t pm = ped ? rd32(ped + kMatrix) & kPtrMask : 0;
            if (inRam(pm, 0x40))
            {
                std::snprintf(line, sizeof line, " pedpos (%.1f %.1f %.1f)", rdf(pm + 0x30), rdf(pm + 0x34), rdf(pm + 0x38));
                out += line;
            }
        }
        return out;
    }
    std::string renderSummary()
    {
        return std::to_string(g_entries.size()) + " things on bones, last frame " + std::to_string(g_moved) + " moved, " + std::to_string(g_skipped) +
               " left, " + std::to_string(g_lost) + " lost in all";
    }
}
