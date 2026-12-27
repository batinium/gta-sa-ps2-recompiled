// [sa] New weapons of mods as variants of the disc's: see sa_newweapons.h. Everything but publishTypes() and types() runs on the game thread.
#include "game/sa_newweapons.h"

#include "core/guest/game_function.h"
#include "core/guest/hook.h"
#include "game/sa_addr.h"
#include "game/sa_guest.h"
#include "game/sa_newids.h"
#include "game/sa_wideids.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "runtime/ps2_overlay_table.h"
#include "util/env.h"
#include "util/str.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <set>
#include <utility>

namespace gtasa::newweapons
{
    namespace
    {
        using namespace ::gtasa::addr::worldrender::newweapons;
        namespace n = ::gtasa::addr::net;
        namespace ax = ::gtasa::addr::byfile::cleoext;
        using sa_guest::rd32;
        using sa_guest::wr32;
        using Fn = PS2Runtime::RecompiledFunction;
        constexpr int kTypes = 47;        // weapons a ped can hold (the last two of the 49 names are causes of death)
        constexpr int kVariantSkill = 4;  // GetWeaponSkill of the player's variant answers skill + 4 (the game's are 0 to 3), GetWeaponInfo takes it back
        constexpr int kSkills = 4;

        std::mutex g_mutex;
        std::vector<Type> g_published; // under g_mutex
        std::vector<std::pair<int, int>> g_swaps; // under g_mutex
        std::atomic<int> g_version{0};

        struct Loaded
        {
            Type def;
            int type = -1, model = -1;
            bool own = false;                 // the model is a mod's new one: its pickups give the variant
            std::array<bool, kSkills> have{}; // skill levels weapon.dat has a line for
        };
        std::vector<Loaded> g_types; // the game thread's copy
        int g_typesVersion = 0;
        std::set<int> g_newModels;   // model ids of the mods' new weapons
        uint32_t g_block = 0;        // kMaxTypes x kSkills records in the game's heap
        std::array<int, kTypes> g_active, g_loadWant, g_frenzy; // per weapon type: the variant the player has / a save being read names / before a rampage
        int g_scope = 0, g_pickup = -1, g_give = -1;
        PS2Runtime *g_rt = nullptr;
        bool g_hooked = false;

        // the weapon.dat line the game's loader is filling into the spare record
        struct Pending
        {
            int index = -1, skill = 1, model = -1;
            uint32_t typeBefore = 0;
            uint8_t spare[ax::kWeaponInfoBytes] = {};
        } g_pending;

        Fn g_findType = nullptr, g_getInfo = nullptr, g_getSkill = nullptr, g_giveWeapon = nullptr, g_init = nullptr, g_shutdown = nullptr,
           g_addModel = nullptr, g_removeModel = nullptr, g_drawIcon = nullptr, g_control = nullptr, g_pickupUpdate = nullptr, g_pack = nullptr, g_unpack = nullptr, g_request = nullptr;
        std::vector<std::pair<int, int>> g_bootSwaps; // g_swaps as the game started with them

        // While one lives, `value` is `now` and the scheduler does not cut the guest code short (it would go on past the hook, without the scope).
        // Given back on every way out: a dispatcher transfer is an exception. Not on: nothing happens.
        struct Scope
        {
            int &v;
            const int was;
            core::hook::CheckpointDefer whole;
            Scope(PS2Runtime *runtime, int &value, int now, bool on = true) : v(value), was(value), whole(on ? &runtime->eeScheduler() : nullptr)
            {
                if (on)
                    v = now;
            }
            ~Scope() { v = was; }
            Scope(const Scope &) = delete;
            Scope &operator=(const Scope &) = delete;
        };

        uint32_t player() { return rd32(::gtasa::addr::kPlayersPed); }
        uint32_t variantRecordAt(int index, int skill) { return g_block + ax::kWeaponInfoBytes * static_cast<uint32_t>(index * kSkills + skill); }
        bool modelIdOk(uint32_t id) { return id > 0 && id < wideids::kModelSlots; }
        uint32_t weaponModelInfo(int model) { return modelIdOk(static_cast<uint32_t>(model)) ? rd32(wideids::kModelInfoPtrs + 4u * static_cast<uint32_t>(model)) : 0u; }
        bool weaponModelLoaded(int model) { return weaponModelInfo(model) && (sa_guest::rd8(wideids::kStreamingInfo + 12u * static_cast<uint32_t>(model) + ::gtasa::addr::kStreamInfoState) & 7u) == 1u; }
        bool isLoadedType(int index) { return index >= 0 && index < static_cast<int>(g_types.size()) && g_types[static_cast<size_t>(index)].type >= 0; }
        int activeOf(int type) // the variant the player's weapon of that type is, -1: the disc's
        {
            const int v = g_active[static_cast<size_t>(type)];
            return isLoadedType(v) && g_types[static_cast<size_t>(v)].type == type ? v : -1;
        }
        uint32_t slotWeapon(uint32_t ped, uint32_t slot) { return ped + n::kPedWeapons + slot * n::kWeaponStride; }
        bool in(uint32_t ra, uint32_t from, uint32_t to) { return ra > from && ra < to; }
        // the variant's name in a save: in place of a pointer, so never one (those are below 0x20000000)
        uint32_t saveMark(const std::string &name)
        {
            uint32_t h = 2166136261u;
            for (char c : sa_util::lower(name))
                h = (h ^ static_cast<uint8_t>(c)) * 16777619u;
            return h | (1u << 31);
        }

        // a line is complete when the loader asks for the next one's weapon, or when anybody asks for a weapon's data
        void finishLine(uint8_t *rdram)
        {
            if (g_pending.index < 0)
                return;
            const uint32_t spare = ax::kWeaponInfo + ax::kWeaponInfoBytes * kSpareRecord;
            Loaded &t = g_types[static_cast<size_t>(g_pending.index)];
            const uint32_t rec = variantRecordAt(g_pending.index, g_pending.skill);
            std::memcpy(rdram + rec, rdram + spare, ax::kWeaponInfoBytes);
            wr32(rec + kInfoSkill, static_cast<uint32_t>(g_pending.skill));
            std::memcpy(rdram + spare, g_pending.spare, ax::kWeaponInfoBytes);
            t.have[static_cast<size_t>(g_pending.skill)] = true;
            if (g_pending.skill == 1 || t.model < 0)
                t.model = g_pending.model;
            t.own = g_newModels.count(t.model) != 0;
            if (const uint32_t mi = weaponModelInfo(g_pending.model)) // the loader noted the spare record's number as the model's weapon
                wr32(mi + kModelWeapon, t.own ? static_cast<uint32_t>(t.type) : g_pending.typeBefore);
            g_pending.index = -1;
        }

        // the record of variant `index` at a skill level: a level without a line of its own has the standard one's
        uint32_t variantRecord(int index, int skill)
        {
            const Loaded &t = g_types[static_cast<size_t>(index)];
            for (int s : {std::clamp(skill, 0, kSkills - 1), 1, 0, 2, 3})
                if (t.have[static_cast<size_t>(s)])
                    return variantRecordAt(index, s);
            return 0;
        }

        void adopt(R5900Context *ctx, uint8_t *rdram, PS2Runtime *runtime) // a new list: at the first line of weapon.dat
        {
            std::array<std::string, kTypes> held;
            for (size_t i = 0; i < held.size(); ++i)
                if (isLoadedType(g_active[i]))
                    held[i] = g_types[static_cast<size_t>(g_active[i])].def.name;
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                g_typesVersion = g_version.load();
                g_types.clear();
                for (const Type &t : g_published)
                    if (g_types.size() < kMaxTypes)
                        g_types.push_back({t, -1, -1, false, {}});
            }
            g_active.fill(-1);
            for (size_t i = 0; i < held.size(); ++i)
                for (size_t k = 0; k < g_types.size(); ++k)
                    if (!held[i].empty() && g_types[k].def.name == held[i])
                        g_active[i] = static_cast<int>(k);
            g_newModels.clear();
            for (const newids::NewModel &m : newids::models())
                if (m.kind == "weapon")
                    g_newModels.insert(m.ideId);
            if (!g_block && g_hooked && !g_types.empty())
            {
                core::hook::CheckpointDefer defer(&runtime->eeScheduler());
                R5900Context copy = *ctx, *c = &copy;
                SET_GPR_U32(c, 4, ax::kWeaponInfoBytes * kSkills * static_cast<uint32_t>(kMaxTypes));
                ps2GameFunction<::gtasa::addr::worldrender::newids::kFnOperatorNew>(rdram, c, runtime);
                g_block = GPR_U32(c, 2) & PS2_RAM_MASK;
            }
            if (!g_block || !g_hooked) // a mod switched on while playing: its models come with the next start too
                g_types.clear();
        }

        // FindWeaponType(name): the loader's question for a variant's line gets the number of a record no weapon uses. The loader writes the
        // line there with the game's own reading of every field, and finishLine moves it to the variant's place.
        PS2_GUEST_CC void findTypeHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t ra = GPR_U32(ctx, 31), text = GPR_U32(ctx, 4) & PS2_RAM_MASK;
            const bool melee = ra == kRaLineMelee;
            if (ctx->pc != kFnFindWeaponType || (!melee && ra != kRaLineGun) || !sa_guest::inRam(text, kLineModel + 4u))
                return g_findType(rdram, ctx, runtime);
            finishLine(rdram);
            if (g_typesVersion != g_version.load())
                adopt(ctx, rdram, runtime);
            char name[kMaxName + 2] = {};
            std::memcpy(name, rdram + text, sizeof name - 1);
            size_t at = 0;
            const std::string want = sa_util::lower(name);
            while (at < g_types.size() && sa_util::lower(g_types[at].def.name) != want)
                ++at;
            if (at == g_types.size())
                return g_findType(rdram, ctx, runtime);
            Loaded &t = g_types[at];
            if (t.type < 0) // which type its base is, by the game's own list
            {
                char keep[kMaxName + 2];
                std::memcpy(keep, rdram + text, sizeof keep);
                std::memset(rdram + text, 0, sizeof keep);
                std::memcpy(rdram + text, t.def.base.data(), std::min(t.def.base.size(), kMaxName));
                {
                    core::hook::CheckpointDefer defer(&runtime->eeScheduler());
                    R5900Context copy = *ctx, *c = &copy;
                    g_findType(rdram, c, runtime);
                    const int type = static_cast<int>(GPR_U32(c, 2));
                    t.type = type > 0 && type < kTypes ? type : -1;
                }
                std::memcpy(rdram + text, keep, sizeof keep);
            }
            if (t.type < 0)
                return g_findType(rdram, ctx, runtime);
            g_pending.index = static_cast<int>(at);
            g_pending.skill = melee || t.type < kFirstSkillType || t.type > kLastSkillType ? 1 : static_cast<int>(std::min(rd32(text + kLineSkill), 3u));
            g_pending.model = static_cast<int>(rd32(text + kLineModel));
            const uint32_t mi = weaponModelInfo(g_pending.model);
            g_pending.typeBefore = mi ? rd32(mi + kModelWeapon) : 0u;
            std::memcpy(g_pending.spare, rdram + ax::kWeaponInfo + ax::kWeaponInfoBytes * kSpareRecord, ax::kWeaponInfoBytes);
            setReturnU32(ctx, kSpareRecord);
            ctx->pc = ra;
        }

        // the variant somebody asks for with (type, skill), -1: the disc weapon
        int variantAsked(int type, int skill, uint32_t ra)
        {
            if (skill >= kVariantSkill)
                return activeOf(type);
            if (const int w = g_loadWant[static_cast<size_t>(type)]; isLoadedType(w) && in(ra, kFnPedUnpack, kPedUnpackEnd)) // it loads the model it is told
                return w;
            if (isLoadedType(g_pickup) && g_types[static_cast<size_t>(g_pickup)].type == type)
                return g_pickup;
            if (in(ra, kFnFrenzyEnd, kFrenzyEndEnd))
                return g_frenzy[static_cast<size_t>(type)];
            if (g_scope > 0 || in(ra, kFnRestoreWeapons, kRestoreWeaponsEnd) || in(ra, kFnAfterCutscene, kAfterCutsceneEnd))
                return activeOf(type);
            return -1;
        }
        PS2_GUEST_CC void getInfoHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            finishLine(rdram);
            const int type = static_cast<int>(GPR_U32(ctx, 4)), skill = static_cast<int8_t>(GPR_U32(ctx, 5));
            if (ctx->pc == ax::kFnGetWeaponInfo && type > 0 && type < kTypes)
            {
                const int level = skill >= kVariantSkill ? skill - kVariantSkill : skill;
                if (const int v = variantAsked(type, skill, GPR_U32(ctx, 31)); isLoadedType(v))
                    if (const uint32_t rec = variantRecord(v, level))
                    {
                        setReturnU32(ctx, rec);
                        ctx->pc = GPR_U32(ctx, 31);
                        return;
                    }
                SET_GPR_U32(ctx, 5, static_cast<uint32_t>(level));
            }
            g_getInfo(rdram, ctx, runtime);
        }

        bool holdsVariant(uint32_t ped, int type) // the player has it, as a variant
        {
            if (type <= 0 || type >= kTypes || activeOf(type) < 0 || ped != player() || !sa_guest::inRam(ped, n::kPedWeaponSlot + 1u))
                return false;
            for (uint32_t s = 0; s < n::kWeaponSlots; ++s)
                if (rd32(slotWeapon(ped, s)) == static_cast<uint32_t>(type))
                    return true;
            return false;
        }
        // GetWeaponSkill(ped, type). Its callers hand the answer to GetWeaponInfo; only the statistics page compares it.
        PS2_GUEST_CC void getSkillHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t ra = GPR_U32(ctx, 31);
            const int type = static_cast<int>(GPR_U32(ctx, 5));
            if (ctx->pc != kFnGetWeaponSkill || in(ra, kFnStatLine, kStatLineEnd) || !holdsVariant(GPR_U32(ctx, 4), type))
                return g_getSkill(rdram, ctx, runtime);
            {
                Scope scope(runtime, g_scope, g_scope + 1); // the levels it compares the player's skill with are the variant's
                g_getSkill(rdram, ctx, runtime);
            }
            if (ctx->pc == ra)
                setReturnU32(ctx, static_cast<uint32_t>(static_cast<int8_t>(GPR_U32(ctx, 2)) & 3) + static_cast<uint32_t>(kVariantSkill));
        }

        void callHere(Fn fn, uint32_t entry, uint32_t a0, uint32_t a1, uint8_t *rdram, const R5900Context *ctx, PS2Runtime *runtime)
        {
            core::hook::CheckpointDefer defer(&runtime->eeScheduler());
            R5900Context copy = *ctx, *c = &copy;
            SET_GPR_U32(c, 4, a0);
            SET_GPR_U32(c, 5, a1);
            c->pc = entry;
            fn(rdram, c, runtime);
        }
        int modelNow(int type) // of the player's weapon of that type
        {
            const int v = activeOf(type);
            return isLoadedType(v) ? g_types[static_cast<size_t>(v)].model : static_cast<int>(rd32(ax::kWeaponInfo + ax::kWeaponInfoBytes * static_cast<uint32_t>(type) + kInfoModel));
        }
        // The player has the type already and gets another variant of it: a weapon in a slot holds a reference to its model, and the one in the
        // hand is drawn with it. (An empty slot, or one with another type, is filled by the game itself.)
        void swapHeld(uint32_t ped, int type, int to, uint8_t *rdram, const R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t slot = sa_guest::rd8(ped + n::kPedWeaponSlot);
            uint32_t has = n::kWeaponSlots;
            for (uint32_t s = 0; s < n::kWeaponSlots; ++s)
                if (rd32(slotWeapon(ped, s)) == static_cast<uint32_t>(type))
                    has = s;
            const uint32_t before = weaponModelInfo(modelNow(type));
            const bool inHand = has == slot && rd32(ped + kPedWeaponClump) != 0;
            if (has < n::kWeaponSlots && inHand)
                callHere(g_removeModel, kFnRemoveWeaponModel, ped, ~0u, rdram, ctx, runtime);
            g_active[static_cast<size_t>(type)] = to;
            const int model = modelNow(type);
            const uint32_t after = weaponModelInfo(model);
            if (has >= n::kWeaponSlots)
                return;
            if (after)
                callHere(runtime->lookupFunction(kFnModelAddRef), kFnModelAddRef, after, 0, rdram, ctx, runtime);
            if (before)
                callHere(runtime->lookupFunction(kFnModelRemoveRef), kFnModelRemoveRef, before, 0, rdram, ctx, runtime);
            if (inHand && weaponModelLoaded(model))
                callHere(g_addModel, kFnAddWeaponModel, ped, static_cast<uint32_t>(model), rdram, ctx, runtime);
        }

        PS2_GUEST_CC void giveWeaponHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t ped = GPR_U32(ctx, 4), ra = GPR_U32(ctx, 31);
            const int type = static_cast<int>(GPR_U32(ctx, 5));
            if (ctx->pc == ::gtasa::addr::kFnGiveWeapon && ped && ped == player() && type > 0 && type < kTypes)
            {
                finishLine(rdram);
                const size_t t = static_cast<size_t>(type);
                if (in(ra, kFnFrenzyStart, kFrenzyStartEnd)) // a rampage lends its weapon, and gives back what was there
                    g_frenzy = g_active;
                int want = -1;
                if (in(ra, kFnPedUnpack, kPedUnpackEnd))
                    want = std::exchange(g_loadWant[t], -1);
                else if (isLoadedType(g_give) && g_types[static_cast<size_t>(g_give)].type == type)
                    want = std::exchange(g_give, -1);
                else if (isLoadedType(g_pickup) && g_types[static_cast<size_t>(g_pickup)].type == type)
                    want = g_pickup;
                else if (in(ra, kFnFrenzyEnd, kFrenzyEndEnd))
                    want = g_frenzy[t];
                else if (in(ra, kFnRestoreWeapons, kRestoreWeaponsEnd) || in(ra, kFnAfterCutscene, kAfterCutsceneEnd))
                    want = activeOf(type);
                if (isLoadedType(want) && !weaponModelLoaded(g_types[static_cast<size_t>(want)].model))
                {
                    std::fprintf(stderr, "[newweapons] %s: its model %d is not loaded, the player gets the %s\n", g_types[static_cast<size_t>(want)].def.name.c_str(),
                                 g_types[static_cast<size_t>(want)].model, g_types[static_cast<size_t>(want)].def.base.c_str());
                    want = -1;
                }
                if (!isLoadedType(want))
                    want = -1;
                if (want != activeOf(type))
                    swapHeld(ped, type, want, rdram, ctx, runtime);
            }
            g_giveWeapon(rdram, ctx, runtime);
        }

        // CWeapon::Initialise(weapon, type, ammo, ped) and Shutdown(weapon) take and give back the reference to the weapon's model
        bool playersWeapon(uint32_t weapon)
        {
            const uint32_t ped = player();
            return ped && weapon >= ped + n::kPedWeapons && weapon < slotWeapon(ped, n::kWeaponSlots);
        }
        // what runs for the player (or a weapon of his) alone and asks for the weapon's data with a fixed skill level
        template <Fn &Orig, bool (*His)(uint32_t)>
        PS2_GUEST_CC void playerScopeHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            Scope scope(runtime, g_scope, g_scope + 1, His(GPR_U32(ctx, 4)));
            Orig(rdram, ctx, runtime);
        }

        // CPed::AddWeaponModel / RemoveWeaponModel(ped, model): their callers look the model up by the type alone
        void ownModel(R5900Context *ctx)
        {
            const uint32_t ped = GPR_U32(ctx, 4), slot = ped == player() && sa_guest::inRam(ped, n::kPedWeaponSlot + 1u) ? sa_guest::rd8(ped + n::kPedWeaponSlot) : n::kWeaponSlots;
            if (slot >= n::kWeaponSlots)
                return;
            const uint32_t type = rd32(slotWeapon(ped, slot));
            if (type < static_cast<uint32_t>(kTypes) && activeOf(static_cast<int>(type)) >= 0 && GPR_U32(ctx, 5) == rd32(ax::kWeaponInfo + ax::kWeaponInfoBytes * type + kInfoModel))
                SET_GPR_U32(ctx, 5, static_cast<uint32_t>(modelNow(static_cast<int>(type))));
        }
        PS2_GUEST_CC void addModelHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc == kFnAddWeaponModel)
                ownModel(ctx);
            g_addModel(rdram, ctx, runtime);
        }
        PS2_GUEST_CC void removeWeaponModelHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc == kFnRemoveWeaponModel)
                ownModel(ctx);
            g_removeModel(rdram, ctx, runtime);
        }

        bool weaponOwnerIsPlayer(uint32_t ped) { return ped == player(); }
        PS2_GUEST_CC void pickupHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            int v = -1;
            if (ctx->pc == kFnPickupUpdate)
            {
                const int model = static_cast<int>(sa_guest::rd16(GPR_U32(ctx, 4) + ax::kPickupModel));
                for (size_t i = 0; i < g_types.size() && v < 0; ++i)
                    if (g_types[i].own && g_types[i].model == model)
                        v = static_cast<int>(i);
            }
            Scope scope(runtime, g_pickup, v, v >= 0);
            g_pickupUpdate(rdram, ctx, runtime);
        }

        void hookVariants()
        {
            if (g_hooked || !g_rt)
                return;
            g_hooked = true;
            PS2Runtime &rt = *g_rt;
            core::hook::replace(rt, kFnFindWeaponType, &findTypeHook, g_findType, "newweapons");
            core::hook::replace(rt, ax::kFnGetWeaponInfo, &getInfoHook, g_getInfo, "newweapons");
            core::hook::replace(rt, kFnGetWeaponSkill, &getSkillHook, g_getSkill, "newweapons");
            core::hook::replace(rt, kFnWeaponInit, &playerScopeHook<g_init, playersWeapon>, g_init, "newweapons");
            core::hook::replace(rt, kFnWeaponShutdown, &playerScopeHook<g_shutdown, playersWeapon>, g_shutdown, "newweapons");
            core::hook::replace(rt, kFnAddWeaponModel, &addModelHook, g_addModel, "newweapons");
            core::hook::replace(rt, kFnRemoveWeaponModel, &removeWeaponModelHook, g_removeModel, "newweapons");
            // his weapon's picture; his frame (sniper, flamethrower, aiming)
            core::hook::replace(rt, kFnDrawWeaponIcon, &playerScopeHook<g_drawIcon, weaponOwnerIsPlayer>, g_drawIcon, "newweapons");
            core::hook::replace(rt, kFnPlayerControl, &playerScopeHook<g_control, weaponOwnerIsPlayer>, g_control, "newweapons");
            core::hook::replace(rt, kFnPickupUpdate, &pickupHook, g_pickupUpdate, "newweapons");
            core::hook::replace(rt, ::gtasa::addr::kFnGiveWeapon, &giveWeaponHook, g_giveWeapon, "newweapons");
        }

        // A disc weapon whose weapon.dat line names a mod's model: scripts and cheats ask for the model id they know before they give the
        // weapon, so the hand was empty. That request loads the weapon's own model too, first.
        PS2_GUEST_CC void requestSwapHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const int id = static_cast<int>(GPR_U32(ctx, 4));
            if (ctx->pc == ::gtasa::addr::kFnRequestModel && id > 0)
                for (const auto &[from, to] : g_bootSwaps)
                    if (from == id && weaponModelInfo(to) && !weaponModelLoaded(to))
                    {
                        core::hook::CheckpointDefer whole(&runtime->eeScheduler());
                        R5900Context copy = *ctx;
                        SET_GPR_U32((&copy), 4, static_cast<uint32_t>(to));
                        const uint32_t ra = GPR_U32(ctx, 31);
                        (void)(core::hook::callGuest(g_request, ::gtasa::addr::kFnRequestModel, ra, rdram, &copy, runtime) || core::hook::finishGuestCall(ra, rdram, &copy, runtime));
                    }
            g_request(rdram, ctx, runtime);
        }

        // ---- the memory card code: a ped's block of a save holds its 13 weapon records whole, the loader reads type and ammunition ----
        PS2_GUEST_CC void packHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t ra = GPR_U32(ctx, 31), to = GPR_U32(ctx, 4) & PS2_RAM_MASK, ped = GPR_U32(ctx, 5);
            const bool start = ctx->pc == kFnPedPack && ped && ped == player();
            {
                core::hook::CheckpointDefer whole(start ? &runtime->eeScheduler() : nullptr);
                g_pack(rdram, ctx, runtime);
            }
            if (!start || ctx->pc != ra)
                return;
            for (uint32_t s = 0; s < n::kWeaponSlots; ++s)
            {
                const uint32_t w = to + kPackWeapons + s * n::kWeaponStride, type = rd32(w);
                if (type > 0 && type < static_cast<uint32_t>(kTypes) && activeOf(static_cast<int>(type)) >= 0)
                    wr32(w + kWeaponUnread, saveMark(g_types[static_cast<size_t>(activeOf(static_cast<int>(type)))].def.name));
            }
        }
        PS2_GUEST_CC void unpackHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc == kFnPedUnpack && GPR_U32(ctx, 5) == player())
            {
                g_active.fill(-1), g_loadWant.fill(-1), g_frenzy.fill(-1);
                const uint32_t from = GPR_U32(ctx, 4) & PS2_RAM_MASK;
                for (uint32_t s = 0; s < n::kWeaponSlots; ++s)
                {
                    const uint32_t w = from + kPackWeapons + s * n::kWeaponStride, type = rd32(w), tag = rd32(w + kWeaponUnread);
                    if (!(tag >> 31) || type >= static_cast<uint32_t>(kTypes))
                        continue;
                    for (size_t i = 0; i < g_types.size(); ++i)
                        if (g_types[i].type == static_cast<int>(type) && saveMark(g_types[i].def.name) == tag)
                            g_loadWant[type] = static_cast<int>(i);
                    std::fprintf(stderr, "[newweapons] the save has a mod's weapon in slot %u: %s\n", s, isLoadedType(g_loadWant[type]) ? g_types[static_cast<size_t>(g_loadWant[type])].def.name.c_str() : "not in these mods, the disc's stays");
                }
            }
            g_unpack(rdram, ctx, runtime);
        }
    }

    bool typesOn()
    {
        static const bool on = newids::enabled() && newids::weaponExtra() > 0 && sa_env::defaultOn("SA_NEWIDS_WEAPON_TYPES");
        return on;
    }
    int heldModelOf(int type)
    {
        const uint32_t m = type > 0 && type < kTypes ? rd32(ax::kWeaponInfo + ax::kWeaponInfoBytes * static_cast<uint32_t>(type) + kInfoModel) : 0u;
        return modelIdOk(m) ? static_cast<int>(m) : 0;
    }
    void publishTypes(std::vector<Type> types, std::vector<std::pair<int, int>> swaps)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_swaps = std::move(swaps);
        g_published = std::move(types);
        ++g_version;
    }
    std::vector<Type> types()
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        return g_published;
    }
    bool typeAt(int index, int &type, int &model)
    {
        if (!isLoadedType(index))
            return false;
        type = g_types[static_cast<size_t>(index)].type, model = g_types[static_cast<size_t>(index)].model;
        return true;
    }
    void giveNext(int index) { g_give = index; }
    std::string typesText()
    {
        std::string out;
        for (size_t i = 0; i < g_types.size(); ++i)
        {
            const Loaded &t = g_types[i];
            char b[200];
            std::snprintf(b, sizeof b, " ;; type %s (%s) base %s %d model %d clip %d levels %d%d%d%d%s", t.def.name.c_str(), t.def.mod.c_str(), t.def.base.c_str(), t.type, t.model,
                          isLoadedType(static_cast<int>(i)) && variantRecord(static_cast<int>(i), 1) ? static_cast<int16_t>(sa_guest::rd16(variantRecord(static_cast<int>(i), 1) + ax::kWeaponClip)) : -1, t.have[0], t.have[1], t.have[2], t.have[3],
                          t.type > 0 && g_active[static_cast<size_t>(t.type)] == static_cast<int>(i) ? " ACTIVE" : "");
            out += b;
        }
        return out;
    }

    void install(PS2Runtime &runtime)
    {
        g_active.fill(-1), g_loadWant.fill(-1), g_frenzy.fill(-1);
        if (!typesOn())
            return;
        g_rt = &runtime;
        g_bootSwaps = [] {
            std::lock_guard<std::mutex> lock(g_mutex);
            std::vector<std::pair<int, int>> s = g_swaps;
            std::sort(s.begin(), s.end());
            s.erase(std::unique(s.begin(), s.end()), s.end());
            return s;
        }();
        if (!g_bootSwaps.empty())
            core::hook::replace(runtime, ::gtasa::addr::kFnRequestModel, &requestSwapHook, g_request, "newweapons");
        if (!types().empty()) // the mods were read before; none of them brings one: the game runs as without this file
            hookVariants();
    }
    void cardCodeLoaded(PS2Runtime &runtime, const char *name)
    {
        if (g_pack || !g_hooked || std::strcmp(name, "mc.nm") != 0)
            return;
        g_pack = runtime.lookupFunction(kFnPedPack), g_unpack = runtime.lookupFunction(kFnPedUnpack);
        if (!g_pack || !g_unpack || !ps2_overlay::wrap(g_pack, &packHook) || !ps2_overlay::wrap(g_unpack, &unpackHook))
            std::fprintf(stderr, "[newweapons] no place in the memory card code: a save has the disc's weapons\n");
    }
}
