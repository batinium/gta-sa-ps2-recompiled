// [sa] CLEO+ commands about people, cars, objects, models and the script's own memory (sa_cleo_plus.h runExt). What a command means is taken
// from the public command lists named in docs/CLEO.md; what it reads are the console game's own fields (sa_addr.h cleoext).
// Commands whose effect this build leaves out are marked "left out" in sa_cleo_plus_opcodes.inc and answer something harmless.
#include "game/sa_cleo_plus.h"
#include "game/sa_cleo_render.h"

#include "game/sa_addr.h"
#include "game/sa_keygen.h"
#include "game/sa_wideids.h"
#include "util/env.h"
#include "util/str.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <set>
#include <mutex>
#include <unordered_map>

namespace gtasa::cleo::plus
{
    namespace
    {
        namespace ax = ::gtasa::addr::byfile::cleoext;
        using memshim::Guest;


        // [sa] tasks a script made with the PC's task functions (0AA7 CTask::operator new, 0AA6 a task's constructor): the blocks
        // handed out and not yet given to a person, and those already built. A constructor runs only on a block of the first kind,
        // SetTask only with one of the second; a block the script never hands over stays in the task pool (as on the PC)
        std::mutex g_taskMutex;
        std::set<uint32_t> g_taskBlocks, g_taskBuilt;

        constexpr uint32_t kAnyCarValue = 20000; // what a car costs: the handling's number is not read, a middle one

        // ---- the numbers a script keeps for a person or a car (0E14-0E19) ----
        using Vars = std::map<std::string, std::vector<uint32_t>>;
        std::map<std::pair<char, uint32_t>, Vars> g_vars;

        // ---- what a person is doing: the tasks, found by their number. A task's two functions are read, not run: "return this
        // number" and "return the task at this offset" are one instruction each in every task class of the game
        int32_t constantOf(const Guest &g, uint32_t fn, uint16_t op) // addiu v0, zero, N (0x2402) / lw v0, N(a0) (0x8C82)
        {
            for (uint32_t i = 0; i < 3; ++i)
            {
                const uint32_t w = g.get<uint32_t>(fn + 4 * i);
                if (w >> 16 == op)
                    return static_cast<int16_t>(w & 0xFFFF);
            }
            return -1;
        }
        int32_t taskType(const Guest &g, uint32_t task) { return constantOf(g, g.get<uint32_t>(g.get<uint32_t>(task) + ax::kTaskGetType), 0x2402); }
        uint32_t subTask(const Guest &g, uint32_t task)
        {
            const int32_t at = constantOf(g, g.get<uint32_t>(g.get<uint32_t>(task) + ax::kTaskGetSub), 0x8C82);
            return at > 0 ? g.get<uint32_t>(task + static_cast<uint32_t>(at)) : 0;
        }
        uint32_t taskSlot(const Guest &g, uint32_t ped, uint32_t slot)
        {
            const uint32_t brain = g.get<uint32_t>(ped + ax::kPedIntelligence);
            return brain ? g.get<uint32_t>(brain + ax::kTaskSlots + 4 * slot) : 0;
        }
        template <class F> uint32_t findTask(const Guest &g, uint32_t ped, uint32_t from, uint32_t to, F &&wanted)
        {
            for (uint32_t s = from; s < to; ++s)
            {
                uint32_t t = taskSlot(g, ped, s);
                for (int depth = 0; t && depth < 16; ++depth, t = subTask(g, t))
                    if (wanted(taskType(g, t)))
                        return t;
            }
            return 0;
        }
        constexpr uint32_t kAllTasks = ax::kTaskPrimary + ax::kTaskSecondary;
        bool scriptAnim(int32_t t) { return t >= 400 && t <= 420; }                       // TASK_SIMPLE_ANIM ... the named, the sliding ones
        bool enteringCar(int32_t t) { return (t >= 700 && t <= 704) || (t >= 800 && t <= 806); } // the two ENTER_CAR families
        bool fightTask(int32_t t) { return (t >= 1000 && t <= 1003) || (t >= 1016 && t <= 1022); } // kill on foot, fight, use a gun

        // ---- models ----

        // the kind of a vehicle by its model number (the 212 vehicles of the game; a car for everything else)
        uint32_t vehicleKind(uint32_t model)
        {
            static const std::unordered_map<uint32_t, uint32_t> kinds = [] {
                std::unordered_map<uint32_t, uint32_t> m;
                const auto put = [&m](uint32_t kind, std::initializer_list<uint32_t> ids) { for (uint32_t i : ids) m[i] = kind; };
                put(1, {406, 444, 556, 557, 573});                                                   // big wheels
                put(2, {471});                                                                       // four-wheeled bike
                put(3, {417, 425, 447, 469, 487, 488, 497, 548, 563});                               // helicopters
                put(4, {460, 476, 511, 512, 513, 519, 520, 553, 577, 592, 593});                     // planes
                put(5, {430, 446, 452, 453, 454, 472, 473, 484, 493, 595});                          // boats
                put(6, {449, 537, 538, 569, 570, 590});                                              // trains, the tram
                put(9, {448, 461, 462, 463, 468, 521, 522, 523, 581, 586});                          // motorbikes
                put(10, {481, 509, 510});                                                            // bicycles
                put(11, {435, 450, 584, 591, 606, 607, 608, 610, 611});                              // trailers
                return m;
            }();
            const auto it = kinds.find(model);
            return it == kinds.end() ? 0u : it->second;
        }

        // Robert Penner's easing curves, in the order of the command's list: 0 quadratic ... 9 bounce
        float easeIn(float k, uint32_t mode);
        float bounceOut(float k)
        {
            if (k < 1 / 2.75f)
                return 7.5625f * k * k;
            if (k < 2 / 2.75f)
                return k -= 1.5f / 2.75f, 7.5625f * k * k + 0.75f;
            if (k < 2.5f / 2.75f)
                return k -= 2.25f / 2.75f, 7.5625f * k * k + 0.9375f;
            return k -= 2.625f / 2.75f, 7.5625f * k * k + 0.984375f;
        }
        float easeIn(float k, uint32_t mode)
        {
            constexpr float kPi = 3.14159265f;
            switch (mode)
            {
            case 0: return k * k;
            case 1: return k * k * k;
            case 2: return k * k * k * k;
            case 3: return k * k * k * k * k;
            case 4: return 1 - std::cos(k * kPi / 2);
            case 5: return k <= 0 ? 0 : std::pow(1024.0f, k - 1);
            case 6: return 1 - std::sqrt(std::max(0.0f, 1 - k * k));
            case 7: return k <= 0 ? 0 : k >= 1 ? 1 : -std::pow(2.0f, 10 * (k - 1)) * std::sin((k - 1.1f) * 5 * kPi);
            case 8: return k * k * (2.70158f * k - 1.70158f);
            case 9: return 1 - bounceOut(1 - k);
            default: return k;
            }
        }
        float easing(float k, uint32_t mode, uint32_t way)
        {
            k = std::clamp(k, 0.0f, 1.0f);
            return way == 0 ? easeIn(k, mode) : way == 1 ? 1 - easeIn(1 - k, mode) : k < 0.5f ? easeIn(2 * k, mode) / 2 : 1 - easeIn(2 - 2 * k, mode) / 2;
        }

        uint32_t g_drawn = 0; // numbers for the things that are not drawn
        uint32_t g_slotTaken = 0; // [sa] 0E9E: special character slots handed to a script (bit = slot), until 0E9B

        // a matrix a script may change or read: one of a live object (CEntity +0x14) or, for reading, of a live person or car too
        bool entityMatrix(const Guest &g, uint32_t m, bool objectsOnly)
        {
            m &= 0x1FFFFFFFu;
            for (const char kind : {'j', 'c', 'v'})
            {
                if (objectsOnly && kind != 'j')
                    break;
                uint32_t slot = 0, h = 0, ptr = 0;
                while (memshim::nextEntity(g, kind, slot, h, ptr))
                    if ((g.get<uint32_t>(ptr + 0x14) & 0x1FFFFFFFu) == m)
                        return true;
            }
            return false;
        }
        // a turn (x y z w) that takes the forward axis (0 1 0) to the direction d, the shortest way; the rows of its matrix (right, forward, up)
        void quatToward(const float d[3], float q[4])
        {
            const float n = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            if (!(n > 1e-6f))
            {
                q[0] = q[1] = q[2] = 0, q[3] = 1;
                return;
            }
            const float x = d[0] / n, y = d[1] / n, z = d[2] / n;
            if (y < -0.9999f) // straight back: half a turn about z
            {
                q[0] = q[1] = 0, q[2] = 1, q[3] = 0;
                return;
            }
            q[0] = z, q[1] = 0, q[2] = -x, q[3] = 1 + y; // the axis is forward x d, the angle's cosine is y
            const float l = std::sqrt(q[0] * q[0] + q[2] * q[2] + q[3] * q[3]);
            for (int k = 0; k < 4; ++k)
                q[k] /= l;
        }
        void quatRows(const float q[4], float r[3][3])
        {
            const float x = q[0], y = q[1], z = q[2], w = q[3];
            const float c[3][3] = {{1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)},
                                   {2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)},
                                   {2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)}};
            for (int i = 0; i < 3; ++i) // RenderWare keeps the axes as rows: the matrix's columns
                for (int k = 0; k < 3; ++k)
                    r[i][k] = c[k][i];
        }
        std::vector<std::string> g_specialNames;
        std::vector<uint32_t> g_special; // LOAD_SPECIAL_MODEL: the game's model for each number given (~0: none), the number is the place + 1
    } // namespace

    void forgetAll() { g_vars.clear(); render::forgetRender(); }

    void gangStrengths(const memshim::Guest &g, const float at[3], uint8_t *out)
    {
        namespace zn = ::gtasa::addr::worldrender::quicksave;
        uint32_t best = zn::kZones; // the whole map
        int size = 0x7FFFFFFF;
        for (uint32_t i = 1; i < g.get<uint16_t>(zn::kZoneCount); ++i)
        {
            const uint32_t z = zn::kZones + i * zn::kZoneSize;
            int16_t box[6];
            for (uint32_t k = 0; k < 6; ++k)
                box[k] = g.get<int16_t>(z + zn::kZoneBox + 2 * k);
            const int s = box[3] - box[0] + box[4] - box[1];
            if (s < size && at[0] >= box[0] && at[0] <= box[3] && at[1] >= box[1] && at[1] <= box[4] && at[2] >= box[2] && at[2] <= box[5])
                best = z, size = s;
        }
        const uint32_t info = ax::kZoneInfo + ax::kZoneInfoBytes * g.get<uint16_t>(best + ax::kZoneInfoIndex);
        for (uint32_t i = 0; i < ax::kZoneInfoBytes; ++i)
            out[i] = g.get<uint8_t>(info + i);
    }

    uint32_t modelByName(const Guest &g, const std::string &name)
    {
        const uint32_t key = keygen::uppercaseKey(name);
        for (uint32_t id = 0; id < wideids::kModelSlots; ++id)
            if (const uint32_t info = modelRecord(g, id); info && g.get<uint32_t>(info + 4) == key)
                return id;
        return ~0u;
    }

    // PC functions (0AA5 / 0AA7) and methods (0AA6, arguments counted after `this`) the console game also has: (PC address, console
    // function, arguments). The PC addresses are those of the 1.0 US executable that PC scripts are written for. A method's `this` and
    // arguments are checked in runExt (a task block of ours, a live person's task manager), never passed on blindly
    struct PcKnown
    {
        uint32_t pc, fn, args;
        bool method;
    };
    constexpr PcKnown kPcKnown[] = {
        {ax::kPcChooseGangOccupation, ax::kFnChooseGangOccupation, 1, false}, // CPopulation::ChooseGangOccupation(gang)
        {ax::kPcTaskNew, ax::kFnTaskNew, 1, false},                           // CTask::operator new(size): a slot of the task pool
        {ax::kPcSunbatheCtor, ax::kFnSunbatheCtor, 2, true}, // CTaskComplexSunbathe::CTaskComplexSunbathe(towel, start standing)
        {ax::kPcSetTask, ax::kFnSetTask, 3, true},           // CTaskManager::SetTask(task, slot, force)
    };
    uint32_t findPcKnown(uint32_t pcAddr, bool method, uint32_t &args)
    {
        for (const auto &k : kPcKnown)
            if (k.pc == pcAddr && k.method == method)
                return args = k.args, k.fn;
        return args = 0, 0;
    }
    uint32_t pcFunction(uint32_t pcAddr, uint32_t &args) { return findPcKnown(pcAddr, false, args); }
    uint32_t pcMethod(uint32_t pcAddr, uint32_t &args) { return findPcKnown(pcAddr, true, args); }

    Res runExt(Env &e, State &st, uint16_t id)
    {
        const Guest g = e.guest();
        uint32_t h = 0, x = 0, y = 0, z = 0, w = 0;
        const auto fail = [&](const char *m) { e.err = m; return Res::Fail; };
        const auto put = [&](size_t i, uint32_t v) { return e.store(i, v) ? Res::Ok : Res::Fail; };
        const auto putF = [&](size_t i, float v) { return put(i, fBits(v)); };
        const auto yes = [&](bool r) { e.cond(r); return Res::Ok; };
        // the person / car / object of operand 0: its place in the game's memory, 0 when it is gone
        const auto entity = [&](char kind) { return e.num(0, h) ? memshim::pointerOf(g, kind, h) : 0u; };
        const auto forward = [&](uint16_t cmd, std::vector<uint32_t> args, Env::Forward::Then then = Env::Forward::Nothing) {
            e.forward = {};
            e.forward.id = cmd, e.forward.args = std::move(args), e.forward.then = then;
            return Res::Call;
        };
        switch (id)
        {
        // ---- the script's own memory ----
        case 0x0D37: case 0x0D38:
            if (!e.num(0, x) || !e.num(1, y) || (id == 0x0D37 && !e.num(2, z)) || !e.memory(x, y * 4, 4, z, id == 0x0D37))
                return Res::Fail;
            return id == 0x0D37 ? Res::Ok : put(2, z);
        case 0x0D4E: case 0x0E28:
            if (!e.num(0, x) || !e.num(1, y) || !e.num(2, z) || (id == 0x0E28 && !e.num(3, w)) || !e.memory(x, y, z, w, id == 0x0E28))
                return Res::Fail;
            return id == 0x0E28 ? Res::Ok : put(3, w);
        case 0x0EE2: case 0x0EE3:
        {
            uint32_t count = 0;
            if (!e.num(0, x) || !e.num(1, y) || !e.num(2, count) || !e.num(3, z))
                return Res::Fail;
            if (count > 40 || e.count() < 4 + count)
                return fail("more values than variables");
            for (uint32_t i = 0; i < count; ++i)
                if (id == 0x0EE3 ? !(e.num(4 + i, w) && e.memory(x, y + i * z, z, w, true)) : !(e.memory(x, y + i * z, z, w, false) && e.store(4 + i, w)))
                    return Res::Fail;
            return Res::Ok;
        }

        // ---- numbers kept for a person or a car ----
        case 0x0E14: case 0x0E15: case 0x0E16: case 0x0E17: case 0x0E18: case 0x0E19:
        {
            const char kind = id <= 0x0E16 ? 'c' : 'v';
            const int what = (id - 0x0E14) % 3; // 0 make, 1 set, 2 get
            std::string name;
            if (!e.num(0, h) || !e.text(1, name) || !e.num(2, x) || (what == 1 && !e.num(3, y)))
                return Res::Fail;
            name = sa_util::lower(name);
            if (name == "auto")
                name += "#" + std::to_string(e.serial());
            if (what == 0)
            {
                if (!memshim::pointerOf(g, kind, h) || x > 256)
                    return yes(false);
                if (g_vars.size() >= 512) // people who are gone
                    for (auto it = g_vars.begin(); it != g_vars.end();)
                        it = memshim::pointerOf(g, it->first.first, it->first.second) ? std::next(it) : g_vars.erase(it);
                g_vars[{kind, h}][name].resize(x + 1);
                return yes(true);
            }
            const auto who = g_vars.find({kind, h});
            std::vector<uint32_t> *v = nullptr;
            if (who != g_vars.end())
                if (const auto it = who->second.find(name); it != who->second.end() && x < it->second.size())
                    v = &it->second;
            if (v && what == 1)
                (*v)[x] = y;
            if (what == 2 && !e.store(3, v ? (*v)[x] : 0))
                return Res::Fail;
            return yes(v != nullptr);
        }

        // ---- who owns it ----
        case 0x0E0A:
            return yes(g.get<uint8_t>(entity('c') + ax::kPedCreatedBy) == 2);
        case 0x0E08:
            return yes(g.get<uint8_t>(entity('v') + ax::kVehCreatedBy) == 2);
        case 0x0E09: case 0x0E0B:
        {
            const char kind = id == 0x0E0B ? 'c' : 'v';
            const uint32_t p = entity(kind);
            if (!p)
                return Res::Ok;
            forward(0, {p, 2}, Env::Forward::Needed);
            e.forward.fn = kind == 'c' ? ax::kFnPedCreatedBy : ax::kFnVehCreatedBy;
            e.forward.kind = kind, e.forward.handle = h;
            return Res::Call;
        }

        // ---- one by one through a pool ----
        case 0x0EA7: case 0x0EA8: case 0x0EA9:
        {
            uint32_t at = 0, ptr = 0;
            if (!e.num(0, at))
                return Res::Fail;
            const bool have = memshim::nextEntity(g, id == 0x0EA7 ? 'c' : id == 0x0EA8 ? 'v' : 'j', at, h, ptr);
            if (!e.store(1, have ? at : 0) || !e.store(2, have ? h : ~0u))
                return Res::Fail;
            return yes(have);
        }
        case 0x0E13:
        {
            uint32_t other = 0;
            if (!e.num(0, x))
                return Res::Fail;
            for (const char kind : {'c', 'v', 'j'})
                if (memshim::handleOf(g, kind, x, other))
                    return put(1, g.get<uint8_t>(x + ax::kEntityType) & 7u);
            return put(1, 0);
        }

        // ---- people ----
        case 0x0D39:
            return putF(1, g.get<float>(entity('c') + ax::kPedMaxHealth));
        case 0x0EA4:
        {
            const uint32_t p = entity('c');
            return yes(p && g.get<uint32_t>(p + ax::kPedFire));
        }
        case 0x0EAB: case 0x0ECB:
        {
            const uint32_t p = entity('c'), v = p ? g.get<uint32_t>(p + (id == 0x0EAB ? ax::kPedState : ax::kPedMove)) : 0;
            return put(1, v < 256 ? v : 0);
        }
        case 0x0EAC:
            for (size_t i = 1; i < 6; ++i)
                if (!e.store(i, 0))
                    return Res::Fail;
            return Res::Ok;
        case 0x0EB1: case 0x0EFA:
        {
            const uint32_t p = entity('c'), stats = p ? g.get<uint32_t>(p + ::gtasa::addr::net::kPedStats) : 0, all = g.get<uint32_t>(ax::kStatsPtr);
            const uint32_t n = stats >= all ? (stats - all) / ax::kStatsBytes : ~0u;
            return put(1, n >= ax::kStatsCount ? (id == 0x0EB1 ? ~0u : 0) : id == 0x0EB1 ? n : g.get<uint8_t>(stats + ax::kStatsFear));
        }
        case 0x0EB5: // the damage of this frame: scripts look once a frame
        {
            const uint32_t p = entity('c'), at = p ? g.get<uint32_t>(p + ax::kPedDamageTime) : 0, now = g.get<uint32_t>(::gtasa::addr::kTimerMs);
            const bool hit = at && now - at < 60;
            if (!e.store(1, hit ? g.get<uint32_t>(p + ax::kPedDamageBy) : 0) || !e.store(2, hit ? g.get<uint8_t>(p + ax::kPedDamageWeapon) : 0) ||
                !e.store(3, 3) || !e.store(4, fBits(hit ? 1.0f : 0.0f)))
                return Res::Fail;
            return yes(hit);
        }
        case 0x0E44:
            return e.store(1, ~0u) ? yes(false) : Res::Fail;
        case 0x0E42: case 0x0E43:
        {
            const uint32_t p = entity('c');
            if (!e.num(1, x))
                return Res::Fail;
            const uint32_t t = p ? findTask(g, p, 0, kAllTasks, [x](int32_t k) { return k == static_cast<int32_t>(x); }) : 0;
            if (id == 0x0E43 && !e.store(2, t))
                return Res::Fail;
            return yes(t != 0);
        }
        case 0x0E47: case 0x0E49: case 0x0E4B:
        {
            const uint32_t p = entity('c');
            return yes(p && findTask(g, p, 0, kAllTasks, id == 0x0E47 ? fightTask : id == 0x0E49 ? enteringCar : scriptAnim));
        }
        case 0x0E4C: // an answer to something that happened (slots 0-2), or what a script told the person to do (slot 3)
        {
            const uint32_t p = entity('c');
            if (!e.num(1, x))
                return Res::Fail;
            if (!p)
                return yes(false);
            const uint32_t own = taskSlot(g, p, 3);
            return yes(taskSlot(g, p, 0) || taskSlot(g, p, 1) || taskSlot(g, p, 2) || (own && (x || !findTask(g, p, 3, 4, scriptAnim))));
        }
        case 0x0E46:
        {
            const uint32_t p = entity('c'), slot = p ? g.get<uint8_t>(p + ::gtasa::addr::byfile::cleoext::kPedWeaponSlot) : 0;
            const uint32_t type = p && slot < 13 ? g.get<uint32_t>(p + ::gtasa::addr::byfile::cleoext::kPedWeapons + 0x1Cu * slot) : 0;
            return yes(type >= 22 && type <= 38);
        }
        case 0x0E32: case 0x0EB4:
            if (!e.num(0, h) || !e.num(1, x) || !e.num(2, y) || !e.num(3, z))
                return Res::Fail;
            if (!memshim::pointerOf(g, id == 0x0E32 ? 'c' : 'v', h))
                return Res::Ok;
            return forward(id == 0x0E32 ? 0x0972 : 0x00AB, {h, x, y, z}); // SET_CHAR_COORDINATES_NO_OFFSET / SET_CAR_COORDINATES
        case 0x0E24: case 0x0E97: case 0x0ED0: case 0x0ED5:
            return Res::Ok;
        case 0x0EC8: case 0x0EC9: // the same number for the same person as long as they live
            return e.num(0, h) ? put(1, (h * 40503u >> 4) & 0x7FFFu) : Res::Fail;

        // ---- cars and objects ----
        case 0x0ABE:
        {
            const uint32_t v = entity('v');
            return yes(v && (g.get<uint8_t>(v + ax::kVehEngineByte) & ax::kVehEngineBit));
        }
        case 0x0ABD: // [sa] CLEO 4
        {
            const uint32_t v = entity('v');
            return yes(v && (g.get<uint8_t>(v + ax::kVehSirenByte) & ax::kVehSirenBit));
        }
        case 0x0ABF: // [sa] CLEO 4: the game's own command, for a car that is there
            if (!e.num(0, h) || !e.num(1, x))
                return Res::Fail;
            return memshim::pointerOf(g, 'v', h) ? forward(0x0918, {h, x ? 1u : 0u}) : Res::Ok;
        case 0x0E12:
        {
            const uint32_t v = entity('v');
            return put(1, v ? vehicleKind(g.get<uint16_t>(v + 0x22)) : ~0u);
        }
        case 0x0E93:
            return yes(false);
        case 0x0EFC:
            return entity('v') ? put(1, kAnyCarValue) : put(1, 0);
        case 0x0E01: // CREATE_OBJECT (the position is the ground under it) or CREATE_OBJECT_NO_OFFSET
        {
            uint32_t offset = 0;
            if (!e.num(0, w) || !e.num(1, x) || !e.num(2, y) || !e.num(3, z) || !e.num(4, offset))
                return Res::Fail;
            if (!modelRecord(g, w)) // a PC model the disc does not have: no object, as when there is no room for one
                return e.store(6, ~0u) ? Res::Ok : Res::Fail;
            forward(offset ? 0x0107 : 0x029B, {w, x, y, z}, Env::Forward::Keep);
            e.forward.kind = 'j', e.forward.out = 6;
            return Res::Call;
        }
        case 0x0D3A:
        {
            if (static const bool line = sa_env::defaultOn("SA_CLEO_LINE"); line)
            {
                // the game's own line test: where the line is cut, by what, and the hit itself (CColPoint) into the script's memory
                uint32_t v[16] = {};
                for (size_t i = 0; i < 16; ++i)
                    if (!e.num(i, v[i]))
                        return Res::Fail;
                uint32_t probe = 0;
                if (v[15] && !e.memory(v[15], 0, 4, probe, false))
                    return Res::Fail;
                e.forward = {};
                Env::Forward &f = e.forward;
                f.fn = ax::kFnProcessLineOfSight;
                f.args.assign(4, 0);
                f.setup = [v](uint8_t *ram, uint32_t scratch, Env::Forward &c) {
                    // the stack's arguments at +0x40, the two points at +0x60 / +0x70, the hit at +0x80, the entity at +0xB0
                    std::memcpy(ram + scratch + 0x60, v, 12);
                    std::memcpy(ram + scratch + 0x70, v + 3, 12);
                    std::memset(ram + scratch + 0x80, 0, 0x34);
                    c.args = {scratch + 0x60, scratch + 0x70, scratch + 0x80, scratch + 0xB0};
                    for (int i = 0; i < 4; ++i)
                        c.t[i] = v[6 + i] != 0, c.stack[i] = v[10 + i] != 0;
                    c.sp = scratch + 0x40;
                };
                f.after = [v](const uint8_t *ram, uint32_t scratch, uint32_t v0, Env::Forward::Done &d) {
                    const bool hit = (v0 & 0xFF) != 0;
                    uint32_t w[ax::kColPointBytes / 4];
                    std::memcpy(w, ram + scratch + 0x80, sizeof w);
                    for (int k = 0; k < 3; ++k)
                        d.vars.push_back({16 + k, hit ? w[k] : v[3 + k]});
                    uint32_t who = 0;
                    std::memcpy(&who, ram + scratch + 0xB0, 4);
                    d.vars.push_back({19, hit ? who : 0u});
                    if (hit && v[15])
                        for (uint32_t k = 0; k < ax::kColPointBytes / 4; ++k)
                            d.words.push_back({v[15] + 4 * k, w[k]});
                    d.cond = hit;
                };
                return Res::Call;
            }
            // SA_CLEO_LINE=0: IS_LINE_OF_SIGHT_CLEAR answers "nothing in the way"; where the line was cut is not known here: the end of it
            std::vector<uint32_t> args(11);
            for (size_t i = 0; i < 10; ++i) // the points, then buildings / vehicles / people / objects
                if (!e.num(i, args[i]))
                    return Res::Fail;
            for (size_t i = 0; i < 3; ++i)
                if (!e.store(16 + i, args[3 + i]))
                    return Res::Fail;
            return forward(0x06BD, std::move(args), Env::Forward::Blocked);
        }

        // ---- the hit of a line, matrices, turns (sa_addr.h cleoext) ----
        case 0x0D3B: case 0x0D3C:
        {
            if (!e.num(0, x))
                return Res::Fail;
            if (id == 0x0D3C)
                return e.memory(x, ax::kColPointSurface, 1, y, false) ? put(1, y & 0xFF) : Res::Fail;
            for (uint32_t k = 0; k < 3; ++k)
                if (!e.memory(x, ax::kColPointNormal + 4 * k, 4, y, false) || !e.store(1 + k, y))
                    return Res::Fail;
            return Res::Ok;
        }
        case 0x0EB3:
        {
            float d[3], q[4];
            if (!e.num(0, x) || !e.num(1, y) || !e.num(2, z) || !e.num(3, w))
                return Res::Fail;
            d[0] = bitsF(y), d[1] = bitsF(z), d[2] = bitsF(w);
            quatToward(d, q);
            for (uint32_t k = 0; k < 4; ++k)
                if (uint32_t b = fBits(q[k]); !e.memory(x, 4 * k, 4, b, true))
                    return Res::Fail;
            return Res::Ok;
        }
        case 0x0D16:
        {
            float q[4], r[3][3];
            if (!e.num(0, x) || !e.num(1, y))
                return Res::Fail;
            for (uint32_t k = 0; k < 4; ++k)
            {
                uint32_t b = 0;
                if (!e.memory(y, 4 * k, 4, b, false))
                    return Res::Fail;
                q[k] = bitsF(b);
            }
            const float l = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
            if (!(l > 1e-6f))
                return fail("not a turn (all zero)");
            for (float &c : q)
                c /= l;
            quatRows(q, r);
            if (entityMatrix(g, x, true) && g.ram) // the matrix of a live object: its three axes
            {
                const uint32_t m = x & 0x1FFFFFFFu;
                for (uint32_t i = 0; i < 3; ++i)
                    for (uint32_t k = 0; k < 3; ++k)
                        std::memcpy(g.ram + m + 0x10 * i + 4 * k, &r[i][k], 4);
                return Res::Ok;
            }
            for (uint32_t i = 0; i < 3; ++i) // else the script's own memory
                for (uint32_t k = 0; k < 3; ++k)
                    if (uint32_t b = fBits(r[i][k]); !e.memory(x, 0x10 * i + 4 * k, 4, b, true))
                        return Res::Fail;
            return Res::Ok;
        }
        case 0x0D04:
        {
            float up[2];
            if (!e.num(0, x))
                return Res::Fail;
            for (uint32_t k = 0; k < 2; ++k)
            {
                uint32_t b = 0;
                if (entityMatrix(g, x, false))
                    b = g.get<uint32_t>((x & 0x1FFFFFFFu) + 0x10 + 4 * k);
                else if (!e.memory(x, 0x10 + 4 * k, 4, b, false))
                    return Res::Fail;
                up[k] = bitsF(b);
            }
            float a = std::atan2(up[1], up[0]) * 57.29578f - 90.0f; // heading 0 = north (forward 0 1 0), as the game's
            while (a < 0)
                a += 360.0f;
            return putF(1, a);
        }

        // ---- models and weapons ----
        case 0x0E7F:
        {
            if (!e.num(0, x))
                return Res::Fail;
            const uint32_t info = modelRecord(g, x), table = info ? g.get<uint32_t>(info) : 0, fn = table ? g.get<uint32_t>(table + ax::kModelGetType) : 0;
            const int32_t kind = fn ? constantOf(g, fn, 0x2402) : -1;
            return put(1, kind > 0 ? static_cast<uint32_t>(kind) : 0u);
        }
        case 0x0E84: // the game's own function picks the record of the skill
        {
            if (!e.num(0, x) || !e.num(1, y))
                return Res::Fail;
            if (x >= 47)
                return put(2, 0);
            e.forward = {};
            e.forward.fn = ax::kFnGetWeaponInfo;
            e.forward.args = {x, static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(y)))};
            e.forward.after = [](const uint8_t *, uint32_t, uint32_t v0, Env::Forward::Done &d) { d.vars.push_back({2, v0}); };
            return Res::Call;
        }
        case 0x0E88:
        {
            if (!e.num(0, x))
                return Res::Fail;
            const uint32_t at = x & 0x1FFFFFFFu;
            if (at < ax::kWeaponInfo || at >= ax::kWeaponInfo + ax::kWeaponInfoBytes * ax::kWeaponInfoCount || (at - ax::kWeaponInfo) % ax::kWeaponInfoBytes)
                return fail("not a weapon record (0E84 gives one)");
            return put(1, static_cast<uint32_t>(static_cast<int32_t>(g.get<int16_t>(at + ax::kWeaponClip))));
        }
        case 0x0AA5: case 0x0AA7: // a PC function the console game has too (pcFunction): the console's, with the same numbers
        {
            uint32_t n = 0, want = 0;
            if (!e.num(0, x) || !e.num(1, n))
                return Res::Fail;
            const uint32_t fn = pcFunction(x, want);
            if (!fn || n != want || e.count() < 3 + n + (id == 0x0AA7))
                return fail("refused: a PC function this version does not have");
            std::vector<uint32_t> args(n);
            for (uint32_t i = 0; i < n; ++i) // CLEO pushes the values as written: the last one is the first argument
                if (!e.num(3 + i, args[n - 1 - i]))
                    return Res::Fail;
            e.forward = {};
            e.forward.fn = fn;
            e.forward.args = std::move(args);
            if (id == 0x0AA7)
                e.forward.after = [out = static_cast<int>(3 + n), task = fn == ax::kFnTaskNew](const uint8_t *, uint32_t, uint32_t v0, Env::Forward::Done &d) {
                    if (task && v0)
                    {
                        std::lock_guard<std::mutex> lock(g_taskMutex);
                        if (g_taskBlocks.size() < 256)
                            g_taskBlocks.insert(v0 & 0x1FFFFFFFu);
                    }
                    d.vars.push_back({out, v0});
                };
            return Res::Call;
        }
        case 0x0E33: // [sa] GET_PICKUP_THIS_COORD x y z onlyValid -> pickup: the nearest pickup within 1 m of the point (positions are kept in
        {            // eighths of a metre), true when there is one. onlyValid: only one that is in place (flag bit 3), not collected / waiting
            uint32_t bx = 0, by = 0, bz = 0, only = 0;
            if (!e.num(0, bx) || !e.num(1, by) || !e.num(2, bz) || !e.num(3, only))
                return Res::Fail;
            const float px = bitsF(bx), py = bitsF(by), pz = bitsF(bz);
            float best = 1.0f;
            uint32_t found = ~0u;
            for (uint32_t i = 0; i < ax::kPickupCount; ++i)
            {
                const uint32_t p = ::gtasa::addr::byfile::coop::kPickups + i * ax::kPickupBytes;
                if (!g.get<uint8_t>(p + ax::kPickupType) || (only && !(g.get<uint8_t>(p + ax::kPickupFlags) & 0x08)))
                    continue;
                const float dx = g.get<int16_t>(p + ax::kPickupPos) / 8.0f - px, dy = g.get<int16_t>(p + ax::kPickupPos + 2) / 8.0f - py,
                            dz = g.get<int16_t>(p + ax::kPickupPos + 4) / 8.0f - pz;
                const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
                if (d <= best)
                    best = d, found = i;
            }
            if (found == ~0u)
                return e.store(4, ~0u) ? yes(false) : Res::Fail;
            const uint32_t ref = g.get<uint16_t>(::gtasa::addr::byfile::coop::kPickups + found * ax::kPickupBytes + ax::kPickupRef);
            return e.store(4, ref << 16 | found) ? yes(true) : Res::Fail;
        }
        case 0x0AA6: // [sa] a PC method the console game has too (pcMethod), on an object the script may hand over: the console's
        {
            uint32_t self = 0, n = 0, want = 0;
            if (!e.num(0, x) || !e.num(1, self) || !e.num(2, n))
                return Res::Fail;
            const uint32_t fn = pcMethod(x, want);
            if (!fn || n != want || e.count() < 4 + n)
                return fail("refused: a PC function this version does not have");
            std::vector<uint32_t> args(n + 1);
            args[0] = self & 0x1FFFFFFFu;
            for (uint32_t i = 0; i < n; ++i) // the last value written is the first argument
                if (!e.num(4 + i, args[n - i]))
                    return Res::Fail;
            bool built = false;
            {
                std::lock_guard<std::mutex> lock(g_taskMutex);
                if (fn == ax::kFnSunbatheCtor)
                {
                    if (!g_taskBlocks.count(args[0]))
                        return fail("refused: not a task block from CTask::operator new");
                    uint32_t towel = 0;
                    if (args[1] && !memshim::handleOf(g, 'j', args[1], towel))
                        return fail("refused: the towel is not a live object");
                    args[2] = args[2] ? 1u : 0u;
                    g_taskBlocks.erase(args[0]);
                    built = true;
                }
                else // SetTask: this = a live person's task manager, a task built here, a primary slot
                {
                    const uint32_t brain = args[0] - ax::kTaskSlots, ped = g.get<uint32_t>(brain) & 0x1FFFFFFFu;
                    uint32_t handle = 0;
                    if (!memshim::handleOf(g, 'c', ped, handle) || (g.get<uint32_t>(ped + ax::kPedIntelligence) & 0x1FFFFFFFu) != brain)
                        return fail("refused: not the task manager of a live person");
                    if (!g_taskBuilt.count(args[1] & 0x1FFFFFFFu) || args[2] >= ax::kTaskPrimary)
                        return fail("refused: not a task built here, or not a primary slot (0-4)");
                    g_taskBuilt.erase(args[1] & 0x1FFFFFFFu);
                    args[3] = args[3] ? 1u : 0u;
                }
            }
            e.forward = {};
            e.forward.fn = fn;
            e.forward.args = std::move(args);
            if (built)
                e.forward.after = [task = self & 0x1FFFFFFFu](const uint8_t *, uint32_t, uint32_t, Env::Forward::Done &) {
                    std::lock_guard<std::mutex> lock(g_taskMutex);
                    g_taskBuilt.insert(task);
                };
            return Res::Call;
        }

        // ---- special characters by model number (CLEO+): the console game's ten slots, models 290-299 ----
        case 0x0E9E:
        {
            for (uint32_t k = ax::kSpecialChars; k-- > 0;) // from the last slot: the story's missions take the first ones
            {
                const uint32_t model = ax::kSpecialCharFirst + k;
                if (g_slotTaken >> k & 1u || (g.get<uint8_t>(wideids::kStreamingInfo + 12 * model + 6) & 7) != 0)
                    continue;
                g_slotTaken |= 1u << k;
                return e.store(2, model) ? yes(true) : Res::Fail;
            }
            return yes(false);
        }
        case 0x0E9A: case 0x0E9B:
        {
            std::string name;
            if (!e.num(0, x) || (id == 0x0E9A && !e.text(1, name)))
                return Res::Fail;
            if (x < ax::kSpecialCharFirst || x >= ax::kSpecialCharFirst + ax::kSpecialChars)
                return e.err = "model " + std::to_string(static_cast<int32_t>(x)) + " is not a special character slot (0E9E gives one)", Res::Fail;
            const uint32_t slot = x - ax::kSpecialCharFirst;
            e.forward = {};
            if (id == 0x0E9B)
            {
                g_slotTaken &= ~(1u << slot);
                e.forward.fn = ax::kFnSpecialCharNotNeeded;
                e.forward.args = {slot};
                return Res::Call;
            }
            name = sa_util::lower(name);
            if (name.empty() || name.size() > 23 || !e.discModel(name))
                return e.err = "special character '" + name + "' is not a model of this game", Res::Fail;
            e.forward.fn = ax::kFnRequestSpecialChar;
            e.forward.args = {slot, 0, 0x30u}; // kept in memory, needed by a mission: what 023C asks for (0x30CD5C; the PC's 0x0C lies in the state bits here)
            e.forward.setup = [name](uint8_t *ram, uint32_t scratch, Env::Forward &c) {
                std::memset(ram + scratch + 0x60, 0, 24);
                std::memcpy(ram + scratch + 0x60, name.data(), name.size());
                c.args[1] = scratch + 0x60;
            };
            e.forward.after = [](const uint8_t *, uint32_t, uint32_t, Env::Forward::Done &d) { d.cond = 1; };
            return Res::Call;
        }

        // ---- missions ----
        case 0x0EC7:
            return putF(0, static_cast<float>(g.get<uint8_t>(::gtasa::addr::kFadeValue)));
        case 0x0F16:
        {
            if (!e.num(0, x))
                return Res::Fail;
            if (!e.mayWriteGlobals())
                return fail("writes a game script variable (ONMISSION): the player revoked this mod's script access");
            const uint32_t ofs = g.get<uint32_t>(::gtasa::addr::kOnMissionOfsVar);
            if (ofs >= 0x10000u || !g.ram)
                return fail("ONMISSION is not known");
            const uint32_t v = x != 0;
            std::memcpy(g.ram + ::gtasa::addr::kScriptSpace + ofs, &v, 4);
            return Res::Ok;
        }

        case 0x0EBA:
        {
            const uint32_t info = e.num(0, x) ? modelRecord(g, x) : 0;
            if (!e.store(1, info ? g.get<uint32_t>(info + ax::kModelPedType) : 4) || !e.store(2, info ? g.get<uint32_t>(info + ax::kModelStat) : 16))
                return Res::Fail;
            return yes(info != 0);
        }
        case 0x0E26:
            if (!e.num(0, x) || !e.num(1, y))
                return Res::Fail;
            return yes(x < 47 && g.get<uint32_t>(ax::kWeaponInfo + ax::kWeaponInfoBytes * x) == y);
        case 0x0E9C:
        {
            std::string name;
            if (!e.text(0, name))
                return Res::Fail;
            x = modelByName(g, name);
            return e.store(1, x) ? yes(x != ~0u) : Res::Fail;
        }
        case 0x0EF8: // the game's record of a model: a script reads its colours at the PC's offsets (sa_cleo_memshim.cpp)
        {
            if (!e.num(0, x))
                return Res::Fail;
            const uint32_t info = modelRecord(g, x);
            if (info)
                memshim::noteModelInfo(info);
            return put(1, info);
        }
        case 0x0E5B: // a place on a car (the gas cap, the engine, a seat ...): the car's model keeps them as 15 vectors of 12 bytes
        {
            uint32_t dummy = 0, world = 0, mirror = 0;
            if (!e.num(0, h) || !e.num(1, dummy) || !e.num(2, world) || !e.num(3, mirror))
                return Res::Fail;
            const uint32_t v = memshim::pointerOf(g, 'v', h), info = v ? modelRecord(g, g.get<uint16_t>(v + ax::kVehModelIndex)) : 0;
            const uint32_t structure = info ? g.get<uint32_t>(info + ax::kModelVehStruct) : 0;
            float p[3] = {};
            if (structure && dummy < ax::kVehDummies)
                for (uint32_t k = 0; k < 3; ++k)
                    p[k] = bitsF(g.get<uint32_t>(structure + 12 * dummy + 4 * k));
            if (mirror)
                p[0] = -p[0];
            const uint32_t m = v ? g.get<uint32_t>(v + 0x14) & 0x1FFFFFFFu : 0;
            if (world && m)
            {
                float w[3];
                for (uint32_t k = 0; k < 3; ++k)
                    w[k] = p[0] * bitsF(g.get<uint32_t>(m + 4 * k)) + p[1] * bitsF(g.get<uint32_t>(m + 0x10 + 4 * k)) + p[2] * bitsF(g.get<uint32_t>(m + 0x20 + 4 * k)) +
                           bitsF(g.get<uint32_t>(m + 0x30 + 4 * k));
                std::memcpy(p, w, sizeof p);
            }
            return e.store(4, fBits(p[0])) && e.store(5, fBits(p[1])) && e.store(6, fBits(p[2])) ? Res::Ok : Res::Fail;
        }
        case 0x0EF9: // the handling's animation group of the car: how a person gets in and out
        {
            const uint32_t v = entity('v'), handling = v ? g.get<uint32_t>(v + ax::kVehHandling) & 0x1FFFFFFFu : 0;
            return put(1, handling ? g.get<uint8_t>(handling + ax::kHandlingAnimGroup) : 0u);
        }
        case 0x0F17: // the key of the name is all the console game keeps: 0, and a script that wants the text gets an empty one
            return put(1, 0);

        // ---- things on a bone of a person (sa_cleo_render.h) ----
        case 0x0F00: // LOAD_SPECIAL_MODEL: the number stands for the game model of that file's name, when the game has one
        {
            // A mod's own loose models (Urbanize's CLEO/Urbanize/_Props) are new objects of the mods layer (sa_mods.cpp "CLEO folder
            // models"): the model is named after the file, and a model with another of the folder's dictionaries (urb_umbrella_1 with
            // urb_umbrella_1c.txd) is a copy named after that dictionary
            std::string dff, txd;
            if (!e.text(0, dff) || !e.text(1, txd))
                return Res::Fail;
            const auto leaf = [](const std::string &p) {
                const size_t cut = p.find_last_of("\\/");
                std::string n = sa_util::lower(cut == std::string::npos ? p : p.substr(cut + 1));
                for (const char *ext : {".dff", ".txd"})
                    if (n.size() > 4 && n.compare(n.size() - 4, 4, ext) == 0)
                        n.resize(n.size() - 4);
                return n;
            };
            const std::string name = leaf(dff), dict = leaf(txd);
            const std::string key = name + "|" + dict;
            size_t at = 0;
            while (at < g_specialNames.size() && g_specialNames[at] != key)
                ++at;
            if (at == g_specialNames.size() && at < 4096)
                g_specialNames.push_back(key), g_special.push_back(~0u);
            if (at >= g_special.size())
                return e.store(2, 0) ? yes(false) : Res::Fail;
            uint32_t model = ~0u;
            if (dict != name && dict.size() > name.size() && dict.compare(0, name.size(), name) == 0)
                model = modelByName(g, dict);
            if (model == ~0u)
                model = modelByName(g, name);
            g_special[at] = model;
            return e.store(2, static_cast<uint32_t>(at + 1)) ? yes(true) : Res::Fail;
        }
        case 0x0E2E: case 0x0F02: case 0x0F04:
        {
            render::Spec sp;
            uint32_t v[6] = {};
            const size_t first = id == 0x0F04 ? 2 : 3; // 0F04 has no bone
            if (!e.num(0, sp.ped) || !e.num(1, sp.model) || (id != 0x0F04 && !e.num(2, sp.bone)))
                return Res::Fail;
            for (size_t i = 0; i < 6; ++i)
                if (!e.num(first + i, v[i]))
                    return Res::Fail;
            for (size_t i = 0; i < 3; ++i)
                sp.offset[i] = bitsF(v[i]), sp.rotation[i] = bitsF(v[3 + i]);
            if (id == 0x0F04)
                sp.kind = 'j';
            if (id != 0x0E2E) // the number LOAD_SPECIAL_MODEL gave
                sp.model = sp.model >= 1 && sp.model <= g_special.size() ? g_special[sp.model - 1] : ~0u;
            float at[3];
            if (!render::renderOn() || sp.model == ~0u || !modelRecord(g, sp.model) || !e.entityPos(sp.kind, sp.ped, at))
                return put(e.count() - 1, ++g_drawn); // nothing to draw it with: a number, as before
            if (id != 0x0E2E && !modelInMemory(g, sp.model))
            {
                // the PC plug-in loads a special model itself: here the game is asked for it (REQUEST_MODEL), then to load what was
                // asked for at once (LOAD_ALL_MODELS_NOW), and the command runs again. After that the thing is left out
                if (st.modelTries >= 2)
                {
                    st.modelTries = 0;
                    return put(e.count() - 1, ++g_drawn);
                }
                forward(st.modelTries++ == 0 ? 0x0247 : 0x038B, st.modelTries == 1 ? std::vector<uint32_t>{sp.model} : std::vector<uint32_t>{});
                e.forward.again = true;
                return Res::Call;
            }
            st.modelTries = 0;
            render::stageRender(sp);
            forward(0x029B, {sp.model, fBits(at[0]), fBits(at[1]), fBits(at[2])}, Env::Forward::Keep); // CREATE_OBJECT_NO_OFFSET
            e.forward.kind = 'j', e.forward.out = static_cast<int>(e.count()) - 1;
            return Res::Call;
        }
        case 0x0E2F:
            if (!e.num(0, h))
                return Res::Fail;
            if (!render::isRenderObject(h))
                return Res::Ok;
            render::dropRender(h);
            return memshim::pointerOf(g, 'j', h) ? forward(0x0108, {h}) : Res::Ok; // DELETE_OBJECT
        case 0x0E31:
            if (!e.num(0, h) || !e.num(1, x))
                return Res::Fail;
            render::setObjectVisible(h, x != 0);
            return Res::Ok;
        case 0x0E37:
            if (!e.num(0, h) || !e.num(1, x) || !e.num(2, y) || !e.num(3, z))
                return Res::Fail;
            render::setObjectScale(h, bitsF(x), bitsF(y), bitsF(z));
            return Res::Ok;
        case 0x0E30: case 0x0F01: // auto hide: the thing follows its person, which is drawn or not; removing a special model: nothing is loaded for it
            return Res::Ok;

        // ---- the world, numbers ----
        case 0x0D59: case 0x0E04:
            return put(0, g.get<uint16_t>(id == 0x0D59 ? ::gtasa::addr::kOldWeather : ::gtasa::addr::kNewWeather));
        case 0x0E06: case 0x0E6C:
            return put(0, g.get<uint32_t>(id == 0x0E06 ? ax::kRain : ax::kDayNight));
        case 0x0E21:
            return putF(0, 1.0f);
        case 0x0E2C:
            return put(0, 1);
        case 0x0E41:
            return put(0, g.get<uint8_t>(::gtasa::addr::kClockMinutes));
        case 0x0E45:
            return e.num(0, x) ? yes(x && (e.frame() + st.owner) % x == 0) : Res::Fail;
        case 0x0F0F:
            return e.store(0, fBits(1.0f)) ? putF(1, 1.0f) : Res::Fail;
        case 0x0E1F:
            return e.num(0, x) && e.num(1, y) && e.num(2, z) ? putF(3, easing(bitsF(x), y, z)) : Res::Fail;
        case 0x0EF3:
            return e.num(0, x) && e.num(1, y) && e.num(2, z) ? putF(3, bitsF(x) + (bitsF(y) - bitsF(x)) * bitsF(z)) : Res::Fail;
        case 0x0EF7:
        {
            if (!e.num(0, x) || !e.num(1, y) || !e.num(2, z))
                return Res::Fail;
            return put(3, static_cast<uint32_t>(std::max(static_cast<int32_t>(y), std::min(static_cast<int32_t>(z), static_cast<int32_t>(x)))));
        }
        case 0x0E27: // the heading from the first place to the second, degrees
        {
            if (!e.num(0, x) || !e.num(1, y) || !e.num(2, z) || !e.num(3, w))
                return Res::Fail;
            const float a = std::atan2(bitsF(x) - bitsF(z), bitsF(w) - bitsF(y)) * 57.29578f;
            return putF(4, a < 0 ? a + 360.0f : a);
        }
        default:
            return Res::NotMine;
        }
    }
}
