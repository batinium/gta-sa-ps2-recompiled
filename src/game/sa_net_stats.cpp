// [sa] See sa_net_stats.h.
#include "game/sa_net_stats.h"

#include "core/guest/hook.h"
#include "core/guest/whole_call.h"
#include "game/sa_net_crowd.h"
#include "game/sa_net_fight.h"
#include "game/sa_net_freeroam.h"
#include "game/sa_net_stats_core.h"
#include "game/sa_net_world.h"
#include "game/sa_trainer.h"
#include "settings/settings.h"
#include "ui/gametext.h"
#include "util/env.h"
#include "util/strfmt.h"

#include <atomic>
#include <cmath>

namespace gtasa::net::stats
{
    namespace
    {
        using namespace world;
        namespace s = ::gtasa::addr::stats;
        using sa_str::fmt;

        std::atomic<bool> g_equal{false};  // the game gets the common answers now
        std::atomic<bool> g_same{false};   // the host's choice, in this session
        std::atomic<bool> g_news{false};   // the host changed it
        bool g_health = false;             // health and armour are out of the common full ones
        Lent g_perks[4];                   // kInfoTireless, kInfoFastReload, kInfoFireproof, kInfoMaxArmour
        constexpr uint32_t kPerkAt[4] = {s::kInfoTireless, s::kInfoFastReload, s::kInfoFireproof, s::kInfoMaxArmour};
        constexpr uint8_t kPerkCommon[4] = {0, 0, 0, static_cast<uint8_t>(kFullArmour)};

        std::atomic<float> g_body[16];     // the last answer to each question about the body, and about a gun: for tests
        std::atomic<int> g_gun{-1};

        uint32_t statAt(const Common &c) { return (c.whole ? s::kWholeStats : s::kFloatStats) + 4u * c.id; }

        // ---- the game's questions ----
        PS2Runtime::RecompiledFunction g_modifier = nullptr, g_gunSkill = nullptr, g_bikeSkill = nullptr, g_gangSize = nullptr;
        // "What does his body give him for this?" reads the stats and calls nothing: it gets the common ones for the length of the call.
        core::hook::WholeSite g_modifierSite{"common body stats"}; // hookcut: callee 0x2D8C20
        PS2_GUEST_CC void modifierHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t kind = getRegU32(ctx, 4);
            // full health in a fight without the host's choice is the fight's own business
            if (ctx->pc != s::kFnBodyModifier || !g_equal.load(std::memory_order_relaxed) || (kind == s::kKindMaxHealth && !g_health))
            {
                g_modifier(rdram, ctx, runtime);
                g_body[kind & 15u] = ctx->f[0];
                return;
            }
            uint32_t had[std::size(kCommon)];
            for (size_t k = 0; k < std::size(kCommon); ++k)
            {
                had[k] = rd32(statAt(kCommon[k]));
                if (kCommon[k].whole)
                    sa_guest::wr32(statAt(kCommon[k]), static_cast<uint32_t>(kCommon[k].value));
                else
                    wrf(statAt(kCommon[k]), kCommon[k].value);
            }
            core::hook::callWhole(g_modifierSite, g_modifier, rdram, ctx, runtime);
            for (size_t k = 0; k < std::size(kCommon); ++k)
                sa_guest::wr32(statAt(kCommon[k]), had[k]);
            g_body[kind & 15u] = ctx->f[0];
        }
        PS2_GUEST_CC void gunSkillHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t weapon = getRegU32(ctx, 5);
            if (ctx->pc != s::kFnGunSkill || !g_equal.load(std::memory_order_relaxed) || getRegU32(ctx, 4) != rd32(a::kPlayersPed) || weapon < s::kFirstGun || weapon > s::kLastGun)
            {
                g_gunSkill(rdram, ctx, runtime);
                if (ctx->pc != s::kFnGunSkill && weapon >= s::kFirstGun && weapon <= s::kLastGun)
                    g_gun = static_cast<int>(getRegU32(ctx, 2));
                return;
            }
            g_gun = static_cast<int>(kGunLevel);
            SET_GPR_U32(ctx, 2, kGunLevel);
            ctx->pc = getRegU32(ctx, 31);
        }
        PS2_GUEST_CC void bikeSkillHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc != s::kFnBikeSkill || !g_equal.load(std::memory_order_relaxed) || getRegU32(ctx, 4) != rd32(a::kPlayersPed))
                return g_bikeSkill(rdram, ctx, runtime);
            ctx->f[0] = kBikeSkill;
            ctx->pc = getRegU32(ctx, 31);
        }
        PS2_GUEST_CC void gangSizeHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc != s::kFnGangSize || !g_equal.load(std::memory_order_relaxed))
                return g_gangSize(rdram, ctx, runtime);
            SET_GPR_U32(ctx, 2, kGangSize);
            ctx->pc = getRegU32(ctx, 31);
        }

        PS2Runtime::RecompiledFunction g_infoClear = nullptr;
        PS2_GUEST_CC void infoClearHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc == s::kFnInfoClear)
                forgetLent(); // the numbers go: another game begins, what was lent is not to come back in it
            g_infoClear(rdram, ctx, runtime);
        }

        // ---- what is lent in memory ----
        float ownFull() { return s::kHealthAtFullStat * rdf(s::kFloatStats + 4u * 24u) / 1000.0f; } // as kFnBodyModifier says it
        void setFull(uint32_t ped, float full)
        {
            wrf(ped + n::kPedMaxHealth, full);
            sa_guest::wr8(a::kPlayersPed + s::kInfoMaxHealth, static_cast<uint8_t>(std::fmin(255.0f, full)));
        }
        float ownArmour() { return g_perks[3].out ? g_perks[3].own : sa_guest::rd8(a::kPlayersPed + s::kInfoMaxArmour); } // the most he may have
        void lendHealth(uint32_t ped)
        {
            if (g_health || !ped)
                return;
            const float health = rdf(ped + n::kPedHealth), armour = rdf(ped + n::kPedArmour), most = ownArmour();
            g_health = true;
            wrf(ped + n::kPedHealth, samePart(health, ownFull(), kFullHealth));
            wrf(ped + n::kPedArmour, samePart(armour, most, kFullArmour));
            setFull(ped, kFullHealth);
        }
        void healthBack(uint32_t ped)
        {
            if (!g_health)
                return;
            g_health = false;
            if (!ped)
                return;
            // the most armour is the own one again already: perksBack() goes first
            const float health = rdf(ped + n::kPedHealth), armour = rdf(ped + n::kPedArmour), most = sa_guest::rd8(a::kPlayersPed + s::kInfoMaxArmour);
            wrf(ped + n::kPedHealth, samePart(health, kFullHealth, ownFull()));
            wrf(ped + n::kPedArmour, samePart(armour, kFullArmour, most));
            setFull(ped, ownFull());
        }
        void lendPerks()
        {
            for (int k = 0; k < 4; ++k)
                sa_guest::wr8(a::kPlayersPed + kPerkAt[k], g_perks[k].lend(sa_guest::rd8(a::kPlayersPed + kPerkAt[k]), kPerkCommon[k]));
        }
        void perksBack()
        {
            for (int k = 0; k < 4; ++k)
                if (g_perks[k].out)
                    sa_guest::wr8(a::kPlayersPed + kPerkAt[k], g_perks[k].back(sa_guest::rd8(a::kPlayersPed + kPerkAt[k])));
        }
    }

    bool statsChoiceOn()
    {
        static const bool is = !sa_env::off("SA_NET_STATS");
        return is;
    }
    bool statsAreSame() { return g_same.load(std::memory_order_relaxed); }
    bool hostWantsSame() { return statsChoiceOn() && freeroam::freeroamChosen() && settings::state("net.stats") == "same"; }
    void chooseStats(bool wanted)
    {
        settings::setState({{"net.stats", wanted ? "same" : "own"}});
        g_news = true;
    }
    bool takeStatsNews(sa_net::ModEvent &e)
    {
        if (!statsChoiceOn() || !g_news.exchange(false))
            return false;
        e = choiceEvent(hostWantsSame()), e.id = crowd::kEventStats;
        return true;
    }
    void greeting(sa_net::ModEvent &e, uint8_t to) { e = choiceEvent(hostWantsSame(), to), e.id = crowd::kEventStats; }

    void heard(const sa_net::ModEvent &e)
    {
        const int choice = statsChoiceOn() ? readChoice(e) : -1;
        if (choice < 0 || g_same.exchange(choice == 1) == (choice == 1))
            return;
        trainer::showToast(ui::gametext::trs(choice ? TR_NOOP("The host lets everyone play with the same stats: health, strength, weapon and driving skills. Your own come back when you leave.")
                                                    : TR_NOOP("Everyone plays with their own stats.")), 8.0f);
    }

    void frame(uint32_t ped, bool in, bool lost, int own)
    {
        if (!statsChoiceOn() || !g_modifier)
            return;
        if (own == 0 && in)
            g_same = hostWantsSame();
        else if (!in && !lost)
            g_same = false;
        const bool hosts = g_same.load(std::memory_order_relaxed), fights = fight::fighting();
        g_equal = hosts || fights;
        if (!ped)
            return; // on the way to the hospital: nothing changes hands
        if (g_equal)
            lendPerks();
        else
            perksBack();
        if (fights)
            return; // the fight gives its own health and takes it back itself: before and after it, not in it
        if (hosts)
            lendHealth(ped);
        else
            healthBack(ped);
    }

    void giveBackForSave()
    {
        g_equal = false;
        perksBack();
        healthBack(rd32(a::kPlayersPed));
    }
    void forgetLent()
    {
        g_health = false;
        for (Lent &p : g_perks)
            p.out = false;
    }

    std::string report()
    {
        const uint32_t ped = rd32(a::kPlayersPed), info = a::kPlayersPed;
        return fmt<256>(" stats=%s equal=%d sprint=%.2f drive=%.2f gun=%d full=%.0f health=%.0f armour=%.0f own=%.0f perks=%d,%d,%d,%d", statsAreSame() ? "same" : "own", g_equal.load() ? 1 : 0, g_body[7].load(), g_body[14].load(), g_gun.load(), ped ? rdf(ped + n::kPedMaxHealth) : 0.0f,
                        ped ? rdf(ped + n::kPedHealth) : 0.0f, ped ? rdf(ped + n::kPedArmour) : 0.0f, ownFull(), sa_guest::rd8(info + s::kInfoTireless), sa_guest::rd8(info + s::kInfoFastReload),
                        sa_guest::rd8(info + s::kInfoFireproof), sa_guest::rd8(info + s::kInfoMaxArmour));
    }
    std::string command(const std::string &rest)
    {
        if (rest == "own" || rest == "same")
            chooseStats(rest == "same");
        else if (!rest.empty())
            return "error usage: net stats [own | same]";
        return "ok" + report();
    }

    void install(PS2Runtime &runtime)
    {
        if (!statsChoiceOn())
            return;
        core::hook::replace(runtime, s::kFnBodyModifier, &modifierHook, g_modifier, "net");
        core::hook::replace(runtime, s::kFnGunSkill, &gunSkillHook, g_gunSkill, "net");
        core::hook::replace(runtime, s::kFnBikeSkill, &bikeSkillHook, g_bikeSkill, "net");
        core::hook::replace(runtime, s::kFnGangSize, &gangSizeHook, g_gangSize, "net");
        core::hook::replace(runtime, s::kFnInfoClear, &infoClearHook, g_infoClear, "net");
    }
}
