// [sa] An added vehicle's own handling and sound rows, and the save guard: see sa_owncars.h and docs/MODS_IDS.md.
#include "game/sa_owncars.h"

#include "core/guest/game_function.h"
#include "core/guest/hook.h"
#include "game/sa_addr.h"
#include "game/sa_guest.h"
#include "game/sa_newids.h"
#include "game/sa_script.h"
#include "game/sa_wideids.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "util/bytes.h"
#include "util/env.h"
#include "util/str.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <set>

namespace gtasa::owncars
{
    using namespace ::gtasa::addr::worldrender::newids;
    using namespace ::gtasa::addr::worldrender::owncars;
    namespace
    {
        using sa_util::le16;
        using sa_util::le32;
        constexpr uint32_t kModelInfoPtrs = ::gtasa::wideids::kModelInfoPtrs;
        constexpr uint32_t kModelSlots = ::gtasa::wideids::kModelSlots;
        constexpr uint32_t kEntityModel = 0x22u;

        // ---- handling ----
        enum Kind { Car, Bike, Fly, Boat, Kinds };
        struct Table
        {
            uint32_t base;   // row of `first`
            uint32_t stride;
            int first, count; // handling ids that have a row
        };
        constexpr Table kTables[Kinds] = {{kHandlingRows, 0xE0u, 0, 210}, {kHandlingBikes, 0x40u, 162, 13}, {kHandlingFly, 0x58u, 186, 24}, {kHandlingBoats, 0x3Cu, 175, 12}};
        constexpr int kRows = 1 + newids::kMaxNewVehicles; // row 0: lines with a name nobody knows

        struct Row
        {
            std::string name, donorName;
            int donor = -1; // the disc's handling id (-1: not looked up yet)
            bool has[Kinds] = {};
        };
        std::mutex g_mutex;
        std::vector<Row> g_rows(1);                 // [0] unused; only grows, so a row stays a name's while the game runs
        std::map<std::string, int> g_rowOf;         // name -> row
        std::map<int, int> g_carRow;                // model id -> row
        std::map<int, AudioRow> g_audio;            // model id -> its line
        std::map<int, std::string> g_audioState;    // model id -> "own" / why not, once asked for
        std::atomic<bool> g_any{false};
        std::atomic<uint32_t> g_block[Kinds] = {};
        std::atomic<int> g_pendingBoat{-1};

        std::string upperAt(const uint8_t *rdram, uint32_t a, uint32_t max) { return sa_util::upper(sa_guest::readCString(rdram, a, max)); }
        int discHandlingId(const uint8_t *rdram, const std::string &name)
        {
            for (int i = 0; i < kTables[Car].count; ++i)
                if (upperAt(rdram, kHandlingNames + 14u * static_cast<uint32_t>(i), 14) == name)
                    return i;
            return -1;
        }
        uint32_t ownRow(Kind k, int row) { return g_block[k].load() + kTables[k].stride * static_cast<uint32_t>(row); }
        uint32_t donorRow(Kind k, int donor)
        {
            const Table &t = kTables[k];
            return donor >= t.first && donor < t.first + t.count ? t.base + t.stride * static_cast<uint32_t>(donor - t.first) : 0u;
        }

        // a block whose rows continue the game's own table (a whole number of rows after it)
        bool makeBlock(Kind k, uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (g_block[k].load())
                return true;
            const Table &t = kTables[k];
            const uint32_t bytes = t.stride * static_cast<uint32_t>(kRows);
            const R5900Context saved = *ctx;
            const core::hook::CheckpointDefer defer(&runtime->eeScheduler()); // [sa] a call cut short has no answer yet
            SET_GPR_U32(ctx, 4, bytes + t.stride);
            ps2GameFunction<kFnOperatorNew>(rdram, ctx, runtime);
            uint32_t at = GPR_U32(ctx, 2) & PS2_RAM_MASK;
            *ctx = saved;
            if (at <= t.base || at + bytes + t.stride > PS2_RAM_SIZE)
            {
                std::fprintf(stderr, "[sa-owncars] no memory for the handling of added vehicles: they use their stand-ins'\n");
                return false;
            }
            at += (t.stride - (at - t.base) % t.stride) % t.stride;
            std::memset(rdram + at, 0, bytes);
            g_block[k].store(at);
            return true;
        }

        // cHandlingDataMgr::FindExactWord as HANDLING.CFG's loader calls it: which row a line fills
        PS2_GUEST_CC void findWordHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t ra = GPR_U32(ctx, 31);
            const int kind = ra == kRaHandlingCar ? Car : ra == kRaHandlingBike ? Bike : ra == kRaHandlingFly ? Fly : ra == kRaHandlingBoat ? Boat : -1;
            if (ctx->pc != kFnFindExactWord || kind < 0 || !g_any.load())
            {
                ps2GameFunction<kFnFindExactWord>(rdram, ctx, runtime);
                return;
            }
            core::hook::CheckpointDefer defer(&runtime->eeScheduler());
            const std::string name = upperAt(rdram, GPR_U32(ctx, 5), 32);
            int row = -1;
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                if (const auto it = g_rowOf.find(name); it != g_rowOf.end())
                    row = it->second;
            }
            if (row < 0)
            {
                const R5900Context saved = *ctx;
                ps2GameFunction<kFnFindExactWord>(rdram, ctx, runtime);
                const int id = static_cast<int>(GPR_U32(ctx, 2));
                if (id >= kTables[kind].first && id < kTables[kind].first + kTables[kind].count)
                    return;
                *ctx = saved;
                std::fprintf(stderr, "[sa-owncars] handling line '%s': no vehicle of the game or the mods has that name, line not used\n", name.c_str());
                row = 0; // past the table's end the loader would write over the rows behind it
            }
            if (!makeBlock(static_cast<Kind>(kind), rdram, ctx, runtime))
            {
                setReturnU32(ctx, static_cast<uint32_t>(kTables[kind].first + kTables[kind].count - 1)); // a row of the table, not the memory behind it
                ctx->pc = ra;
                return;
            }
            int donor = 0;
            if (row > 0)
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                g_rows[static_cast<size_t>(row)].has[kind] = true;
                Row &own = g_rows[static_cast<size_t>(row)];
                if (own.donor < 0)
                    own.donor = std::max(0, discHandlingId(rdram, own.donorName));
                donor = own.donor;
            }
            uint32_t index;
            if (kind == Boat)
            {
                index = static_cast<uint32_t>(donor); // GetBoatPointer takes a byte: it is told the row (boatPointerHook)
                g_pendingBoat.store(row);
            }
            else
                index = (ownRow(static_cast<Kind>(kind), row) - kTables[kind].base) / kTables[kind].stride + static_cast<uint32_t>(kTables[kind].first);
            setReturnU32(ctx, index);
            ctx->pc = ra;
        }
        PS2_GUEST_CC void boatPointerHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const int row = GPR_U32(ctx, 31) == kRaBoatPointer ? g_pendingBoat.exchange(-1) : -1;
            if (row < 0)
            {
                ps2GameFunction<kFnBoatPointer>(rdram, ctx, runtime);
                return;
            }
            setReturnU32(ctx, ownRow(Boat, row));
            ctx->pc = GPR_U32(ctx, 31);
        }
        // ConvertDataToGameUnits(row) looks at the row's id: the donor's instead of the number that led the loader to it
        PS2_GUEST_CC void convertHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t at = GPR_U32(ctx, 5) & PS2_RAM_MASK, block = g_block[Car].load();
            if (block && ctx->pc == kFnConvertHandling && at >= block && at < block + kTables[Car].stride * static_cast<uint32_t>(kRows))
            {
                const size_t row = (at - block) / kTables[Car].stride;
                std::lock_guard<std::mutex> lock(g_mutex);
                sa_guest::store(rdram, at, true, row < g_rows.size() && row > 0 ? static_cast<uint32_t>(std::max(0, g_rows[row].donor)) : 0u);
            }
            ps2GameFunction<kFnConvertHandling>(rdram, ctx, runtime);
        }

        // The donor's rows hold the added vehicle's values while a function of the game runs.
        class Swap
        {
        public:
            Swap(uint8_t *rdram, int model) : m_ram(rdram)
            {
                if (!g_any.load())
                    return;
                std::lock_guard<std::mutex> lock(g_mutex);
                const auto it = g_carRow.find(model);
                if (it == g_carRow.end())
                    return;
                Row &r = g_rows[static_cast<size_t>(it->second)];
                if (!r.has[Car])
                    return;
                for (int k = 0; k < Kinds; ++k)
                {
                    const uint32_t to = donorRow(static_cast<Kind>(k), r.donor);
                    if (!r.has[k] || !to || !g_block[k].load())
                        continue;
                    m_to[k] = to;
                    m_from[k] = ownRow(static_cast<Kind>(k), it->second);
                    sa_guest::store(rdram, m_from[k], true, static_cast<uint32_t>(r.donor));
                    std::memcpy(m_saved[k].data(), rdram + to, kTables[k].stride);
                    std::memcpy(rdram + to, rdram + m_from[k], kTables[k].stride);
                    m_on = true;
                }
            }
            ~Swap()
            {
                for (int k = 0; k < Kinds; ++k)
                    if (m_to[k])
                        std::memcpy(m_ram + m_to[k], m_saved[k].data(), kTables[k].stride);
            }
            Swap(const Swap &) = delete;
            Swap &operator=(const Swap &) = delete;
            explicit operator bool() const { return m_on; }
            void own(Kind k, uint32_t pointerAt) const // a pointer to the donor's row becomes one to the vehicle's own
            {
                if (m_to[k] && pointerAt + 4u <= PS2_RAM_SIZE && (le32(m_ram + pointerAt) & PS2_RAM_MASK) == m_to[k])
                    sa_guest::store(m_ram, pointerAt, true, m_from[k]);
            }

        private:
            uint8_t *m_ram;
            bool m_on = false;
            uint32_t m_to[Kinds] = {}, m_from[Kinds] = {};
            std::array<uint8_t, 0xE0> m_saved[Kinds] = {};
        };

        // constructors (this, model id, created by)
        template <uint32_t Fn>
        PS2_GUEST_CC void ownRowCtorHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t veh = GPR_U32(ctx, 4) & PS2_RAM_MASK, ra = GPR_U32(ctx, 31);
            if (ctx->pc != Fn || !g_any.load())
            {
                ps2GameFunction<Fn>(rdram, ctx, runtime);
                return;
            }
            core::hook::CheckpointDefer defer(&runtime->eeScheduler()); // nothing else of the game runs while the donor's row is not its own
            const Swap swap(rdram, static_cast<int>(GPR_U32(ctx, 5)));
            if (!swap)
            {
                ps2GameFunction<Fn>(rdram, ctx, runtime);
                return;
            }
            ps2GameFunction<Fn>(rdram, ctx, runtime);
            if (ctx->pc != ra)
                core::hook::finishGuestCall(ra, rdram, ctx, runtime);
            swap.own(Car, veh + 0x38Cu);
            swap.own(Fly, veh + 0x390u);
            if constexpr (Fn == kFnBikeCtor)
                swap.own(Bike, veh + 0x678u);
            if constexpr (Fn == kFnQuadCtor)
                swap.own(Bike, veh + 0x9F0u);
            if constexpr (Fn == kFnBoatCtor)
                swap.own(Boat, veh + 0x638u);
        }

        // functions that look a model's handling up by its model info: `How` says where the model id is
        enum class How { Id, Info, Vehicle };
        template <uint32_t Fn, int Reg, How H>
        PS2_GUEST_CC void byModelHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc != Fn || !g_any.load())
            {
                ps2GameFunction<Fn>(rdram, ctx, runtime);
                return;
            }
            const uint32_t arg = GPR_U32(ctx, Reg);
            int model = -1;
            if constexpr (H == How::Id)
                model = static_cast<int>(arg);
            else if constexpr (H == How::Vehicle)
            {
                const uint32_t v = arg & PS2_RAM_MASK;
                model = v >= ::gtasa::addr::kGuestRamLow && v + 0x24u <= PS2_RAM_SIZE ? static_cast<int>(le16(rdram + v + kEntityModel)) : -1;
            }
            else
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                for (const auto &[id, row] : g_carRow)
                    if (le32(rdram + kModelInfoPtrs + 4u * static_cast<uint32_t>(id)) == arg)
                        model = id;
            }
            const uint32_t ra = GPR_U32(ctx, 31);
            core::hook::CheckpointDefer defer(&runtime->eeScheduler());
            const Swap swap(rdram, model);
            if (!swap)
            {
                ps2GameFunction<Fn>(rdram, ctx, runtime);
                return;
            }
            ps2GameFunction<Fn>(rdram, ctx, runtime);
            if (ctx->pc != ra)
                core::hook::finishGuestCall(ra, rdram, ctx, runtime);
        }

        // the script asks whether a car is a low rider or a street racer (the hydraulics contest, the street races): by the car's own
        // line. The answer goes to UpdateCompareFlag, the car's handle is still the first script parameter.
        PS2_GUEST_CC void scriptAnswerHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            namespace scr = ::gtasa::addr::byfile::cleo_arity;
            const uint32_t ra = GPR_U32(ctx, 31), flag = ra == kRaIsLowRider ? kLowRiderFlag : ra == kRaIsStreetRacer ? kStreetRacerFlag : 0u;
            if (flag && ctx->pc == scr::kCond && g_any.load() && script::liveHandle(::gtasa::addr::kVehPoolPtr, le32(rdram + scr::kParams)))
            {
                const uint32_t pool = le32(rdram + ::gtasa::addr::kVehPoolPtr) & PS2_RAM_MASK;
                const uint32_t veh = (le32(rdram + pool) & PS2_RAM_MASK) + (le32(rdram + scr::kParams) >> 8) * ::gtasa::addr::kVehPoolStride;
                const uint32_t row = veh + 0x390u <= PS2_RAM_SIZE ? le32(rdram + veh + 0x38Cu) & PS2_RAM_MASK : 0u, block = g_block[Car].load();
                if (block && row > block && row < block + kTables[Car].stride * static_cast<uint32_t>(kRows))
                    SET_GPR_U32(ctx, 5, (le32(rdram + row + 0xD0u) & flag) ? 1u : 0u);
            }
            ps2GameFunction<scr::kCond>(rdram, ctx, runtime);
        }

        // ---- sound ----
        struct DiscAudio
        {
            int type, on, off;
        };
        DiscAudio discAudio(const uint8_t *rdram, int id)
        {
            const uint8_t *p = rdram + kVehAudioRows + 32u * static_cast<uint32_t>(id);
            return {static_cast<int8_t>(p[0]), static_cast<int16_t>(le16(p + 2)), static_cast<int16_t>(le16(p + 4))};
        }
        // "" = the row can be used: the type of the car it stands in for, and engine sounds the disc has for that type
        std::string audioFault(const uint8_t *rdram, const AudioRow &r, int donor)
        {
            const DiscAudio d = discAudio(rdram, donor);
            if (r.type != d.type)
                return "type " + std::to_string(r.type) + ", the vehicle's is " + std::to_string(d.type);
            bool on = false, off = false;
            for (int i = 400; i <= 611; ++i)
                if (const DiscAudio o = discAudio(rdram, i); o.type == r.type)
                    on = on || o.on == r.engineOn, off = off || o.off == r.engineOff;
            return on && off ? std::string() : "engine sounds " + std::to_string(r.engineOn) + " / " + std::to_string(r.engineOff) + " are not on the disc for its type";
        }
        PS2_GUEST_CC void audioRowHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const int model = static_cast<int16_t>(GPR_U32(ctx, 6) & 0xFFFFu);
            const int donor = model >= 400 && model <= 611 ? model : newids::vehicleDonor(model);
            const uint32_t out = GPR_U32(ctx, 4) & PS2_RAM_MASK;
            if (donor > 0 && out + 32u <= PS2_RAM_SIZE)
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                if (const auto it = g_audio.find(model); it != g_audio.end())
                {
                    const AudioRow &r = it->second;
                    auto st = g_audioState.find(model);
                    if (st == g_audioState.end())
                    {
                        const std::string why = audioFault(rdram, r, donor);
                        std::fprintf(stderr, "[sa-owncars] sound of %s (%d): %s\n", r.model.c_str(), model, why.empty() ? "its own" : (why + ": the disc's is used").c_str());
                        st = g_audioState.emplace(model, why.empty() ? "own" : "refused (" + why + ")").first;
                    }
                    if (st->second == "own")
                    {
                        uint8_t *p = rdram + out;
                        std::memset(p, 0, 32);
                        auto i8 = [&](uint32_t at, int v) { p[at] = static_cast<uint8_t>(v); };
                        auto i16 = [&](uint32_t at, int v) { p[at] = static_cast<uint8_t>(v), p[at + 1] = static_cast<uint8_t>(v >> 8); };
                        auto f32 = [&](uint32_t at, float v) { sa_guest::store(p, at, true, v); };
                        i8(0x0, r.type), i16(0x2, r.engineOn), i16(0x4, r.engineOff), i8(0x6, r.bass), f32(0x8, r.pitch), i8(0xC, r.horn), f32(0x10, r.hornPitch);
                        i8(0x14, r.door), i8(0x15, r.upgrade), i8(0x16, r.station), i8(0x17, r.radio), i8(0x18, r.nameType), f32(0x1C, r.volume);
                        ctx->pc = GPR_U32(ctx, 31);
                        return;
                    }
                }
            }
            if (donor > 0 && donor != model)
                SET_GPR_U32(ctx, 6, static_cast<uint32_t>(donor));
            ps2GameFunction<kFnVehAudioSettings>(rdram, ctx, runtime);
        }

        // ---- saves ----
        constexpr uint32_t kStoredCarBytes = 0x40u, kStoredCarModel = 0x12u;
        bool knownVehicle(const uint8_t *rdram, int id)
        {
            if (id <= 0 || static_cast<uint32_t>(id) >= kModelSlots)
                return false;
            return ((id >= 400 && id <= 611) || newids::vehicleDonor(id) >= 0) && le32(rdram + kModelInfoPtrs + 4u * static_cast<uint32_t>(id)) != 0u;
        }
        void sayMissing(const char *what, int id)
        {
            static std::set<std::pair<std::string, int>> said;
            if (said.emplace(what, id).second)
                std::fprintf(stderr, "[sa-owncars] %s: vehicle %d is not in the game (its mod is off or gone): left out\n", what, id);
        }
        // CStoredCar::RestoreCar: 0 = nothing to put into the garage yet
        PS2_GUEST_CC void restoreCarHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t car = GPR_U32(ctx, 4) & PS2_RAM_MASK;
            if (ctx->pc == kFnRestoreCar && car + kStoredCarBytes <= PS2_RAM_SIZE)
            {
                if (!knownVehicle(rdram, le16(rdram + car + kStoredCarModel)))
                {
                    setReturnU32(ctx, 0u);
                    ctx->pc = GPR_U32(ctx, 31);
                    return;
                }
                for (uint32_t i = 0; i < 15u; ++i) // its tuning parts: one whose model is gone is taken off
                {
                    uint8_t *p = rdram + car + 0x14u + 2u * i;
                    const int part = static_cast<int16_t>(le16(p));
                    if (part != -1 && (part < 0 || static_cast<uint32_t>(part) >= kModelSlots || le32(rdram + kModelInfoPtrs + 4u * static_cast<uint32_t>(part)) == 0u))
                        p[0] = p[1] = 0xFFu;
                }
            }
            ps2GameFunction<kFnRestoreCar>(rdram, ctx, runtime);
        }
        // The garage's door opens when all its cars are back: a car the game does not have would keep it shut. Its place looks empty for the
        // call and names the car again afterwards, so it is back with its mod (until the game fills the places anew).
        template <uint32_t Fn, uint32_t Cars>
        PS2_GUEST_CC void restoreGarageHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t cars = GPR_U32(ctx, 5) & PS2_RAM_MASK, ra = GPR_U32(ctx, 31);
            uint16_t gone[Cars] = {};
            bool any = false;
            if (ctx->pc == Fn && cars + Cars * kStoredCarBytes <= PS2_RAM_SIZE)
                for (uint32_t i = 0; i < Cars; ++i)
                {
                    uint8_t *m = rdram + cars + i * kStoredCarBytes + kStoredCarModel;
                    if (const uint16_t id = le16(m); id != 0u && !knownVehicle(rdram, id))
                    {
                        sayMissing("a car in a garage", id);
                        gone[i] = id;
                        any = true;
                        m[0] = m[1] = 0u;
                    }
                }
            if (!any)
            {
                ps2GameFunction<Fn>(rdram, ctx, runtime);
                return;
            }
            core::hook::CheckpointDefer defer(&runtime->eeScheduler());
            ps2GameFunction<Fn>(rdram, ctx, runtime);
            if (ctx->pc != ra)
                core::hook::finishGuestCall(ra, rdram, ctx, runtime);
            for (uint32_t i = 0; i < Cars; ++i)
                if (uint8_t *m = rdram + cars + i * kStoredCarBytes + kStoredCarModel; gone[i] && le16(m) == 0u)
                    m[0] = static_cast<uint8_t>(gone[i]), m[1] = static_cast<uint8_t>(gone[i] >> 8);
        }
        // CCarGenerator::Process: +0 the model (-1 any; -n the one chosen last)
        PS2_GUEST_CC void parkedCarHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t gen = GPR_U32(ctx, 4) & PS2_RAM_MASK;
            if (ctx->pc == kFnCarGenProcess && gen + 0x20u <= PS2_RAM_SIZE)
            {
                const int id = static_cast<int16_t>(le16(rdram + gen));
                if (id > 611 && !knownVehicle(rdram, id))
                {
                    sayMissing("a parked car", id);
                    ctx->pc = GPR_U32(ctx, 31);
                    return;
                }
                if (id < -611 && !knownVehicle(rdram, -id))
                    rdram[gen] = rdram[gen + 1u] = 0xFFu;
            }
            ps2GameFunction<kFnCarGenProcess>(rdram, ctx, runtime);
        }
    }

    bool handlingOn()
    {
        static const bool on = sa_env::defaultOn("SA_NEWIDS_HANDLING");
        return on;
    }
    bool audioOn()
    {
        static const bool on = sa_env::defaultOn("SA_NEWIDS_AUDIO");
        return on;
    }

    void setHandling(std::vector<Handling> cars)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_carRow.clear();
        for (const Handling &h : cars)
        {
            auto it = g_rowOf.find(h.name);
            if (it == g_rowOf.end())
            {
                if (g_rows.size() >= static_cast<size_t>(kRows))
                    continue; // as many rows as there can be new vehicles
                it = g_rowOf.emplace(h.name, static_cast<int>(g_rows.size())).first;
                g_rows.emplace_back();
                g_rows.back().name = h.name;
            }
            Row &r = g_rows[static_cast<size_t>(it->second)];
            if (r.donorName.empty())
                r.donorName = h.donorName;
            if (r.donorName == h.donorName) // two vehicles may share a line when they stand in for the same handling
                g_carRow[h.id] = it->second;
        }
        g_any.store(!g_rowOf.empty());
    }

    std::vector<AudioRow> parseAudio(const std::vector<uint8_t> &file, std::vector<std::string> &notes)
    {
        std::vector<AudioRow> out;
        std::string text(file.begin(), file.end());
        size_t at = 0, bad = 0;
        while (at < text.size())
        {
            size_t end = text.find('\n', at);
            end = end == std::string::npos ? text.size() : end;
            std::string line = text.substr(at, end - at);
            at = end + 1;
            line.resize(std::min(line.size(), line.find_first_of(";#")));
            std::vector<std::string> f;
            std::string cur;
            for (char c : line + " ")
                if (std::isspace(static_cast<unsigned char>(c)) || c == ',')
                {
                    if (!cur.empty())
                        f.push_back(std::move(cur));
                    cur.clear();
                }
                else
                    cur.push_back(c);
            if (f.empty())
                continue;
            float v[14] = {};
            bool ok = f.size() == 15;
            for (size_t i = 0; ok && i < 14; ++i)
            {
                char *e = nullptr;
                v[i] = std::strtof(f[i + 1].c_str(), &e);
                const bool real = i == 4 || i == 5 || i == 7 || i == 13;
                ok = e && *e == 0 && std::isfinite(v[i]) && std::fabs(v[i]) < 1000.0f && (real || v[i] == std::floor(v[i]));
            }
            auto in = [&](int i, float lo, float hi) { return v[i] >= lo && v[i] <= hi; };
            ok = ok && in(0, 0, 10) && in(1, -1, 142) && in(2, -1, 142) && in(3, 0, 2) && in(5, 0.25f, 4.0f) && in(6, -1, 9) && in(7, 0.25f, 4.0f) && in(8, -1, 4) &&
                 in(9, 0, 2) && in(10, 1, 12) && in(11, -1, 3) && in(12, -1, 45) && in(13, -24.0f, 24.0f);
            if (!ok)
            {
                if (++bad <= 3)
                    notes.push_back("vehicle sounds: the line of '" + f[0].substr(0, 24) + "' is not used (15 columns, each in the range the game's own vehicles have)");
                continue;
            }
            AudioRow r;
            r.model = sa_util::lower(f[0]);
            auto n = [&](int i) { return static_cast<int>(v[i]); };
            r.type = n(0), r.engineOn = n(1), r.engineOff = n(2), r.bass = n(3), r.pitch = v[5], r.horn = n(6), r.hornPitch = v[7];
            r.door = n(8), r.upgrade = n(9), r.station = n(10), r.radio = n(11), r.nameType = n(12), r.volume = v[13];
            out.push_back(r);
        }
        if (bad > 3)
            notes.push_back("vehicle sounds: " + std::to_string(bad) + " lines not used in all");
        return out;
    }

    void setAudio(std::vector<AudioRow> rows)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_audio.clear();
        g_audioState.clear();
        for (AudioRow &r : rows)
            if (r.id >= 0)
                g_audio[r.id] = r;
    }

    std::string ownRowsText(int id)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        std::string s = " handling ";
        const auto c = g_carRow.find(id);
        const Row *r = c == g_carRow.end() ? nullptr : &g_rows[static_cast<size_t>(c->second)];
        s += r && r->has[Car] ? "own (" + r->name + ")" : "donor";
        const auto a = g_audio.find(id);
        const auto st = g_audioState.find(id);
        return s + " sound " + (a == g_audio.end() ? "donor" : st == g_audioState.end() ? "own (not asked for yet)" : st->second);
    }

    void install(PS2Runtime &runtime, bool newCars)
    {
        if (sa_env::defaultOn("SA_SAVE_CARGUARD"))
        {
            runtime.replaceFunction(kFnRestoreCar, &restoreCarHook);
            runtime.replaceFunction(kFnRestoreHideout, &restoreGarageHook<kFnRestoreHideout, 4>);
            runtime.replaceFunction(kFnRestoreImpound, &restoreGarageHook<kFnRestoreImpound, 3>);
            runtime.replaceFunction(kFnCarGenProcess, &parkedCarHook);
        }
        if (!newCars)
            return;
        runtime.replaceFunction(kFnVehAudioSettings, &audioRowHook); // the car it stands in for, when it has no row
        if (!handlingOn())
            return;
        runtime.replaceFunction(kFnFindExactWord, &findWordHook);
        runtime.replaceFunction(kFnBoatPointer, &boatPointerHook);
        runtime.replaceFunction(::gtasa::addr::byfile::cleo_arity::kCond, &scriptAnswerHook);
        runtime.replaceFunction(kFnConvertHandling, &convertHook);
        runtime.replaceFunction(kFnCarCtor, &ownRowCtorHook<kFnCarCtor>);
        runtime.replaceFunction(kFnBikeCtor, &ownRowCtorHook<kFnBikeCtor>);
        runtime.replaceFunction(kFnBoatCtor, &ownRowCtorHook<kFnBoatCtor>);
        runtime.replaceFunction(kFnQuadCtor, &ownRowCtorHook<kFnQuadCtor>);
        runtime.replaceFunction(kFnMaxPassengers, &byModelHook<kFnMaxPassengers, 4, How::Id>);
        runtime.replaceFunction(kFnComponentFlags, &byModelHook<kFnComponentFlags, 4, How::Info>);
        runtime.replaceFunction(kFnPreprocess, &byModelHook<kFnPreprocess, 4, How::Info>);
        runtime.replaceFunction(kFnRightModType, &byModelHook<kFnRightModType, 5, How::Vehicle>);
    }
}
