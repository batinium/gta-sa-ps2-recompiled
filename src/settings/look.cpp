// See look.h.
#include "settings/look.h"
#include "settings/profiles.h" // parseIni, setKeys, classifyDefaults, keepsLegacyDefault
#include "settings/settings.h" // Spec
#include "util/env.h"
#include "util/str.h" // sa_util::lower

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <memory>

namespace settings::look
{
    namespace
    {
        std::unique_ptr<GameLooks> &gameLooksSlot()
        {
            static std::unique_ptr<GameLooks> g;
            return g;
        }
    }

    void useGameLooks(GameLooks looks) { gameLooksSlot() = std::make_unique<GameLooks>(std::move(looks)); }
    const GameLooks *gameLooks() { return gameLooksSlot().get(); }

    const std::vector<Setting> &lookTable()
    {
        if (const GameLooks *g = gameLooks())
            return g->table; // [bully]
        static const std::vector<Setting> t = {
            // key, env, default, phone default, legacy default, changed in defaults.version
            {"graphics.motion_blur", "SA_MOTION_BLUR", 0, 0},
            {"graphics.heat_haze", "SA_HEAT_HAZE", 1, 1},
            {"graphics.glow", "SA_GLOW", 1, 1},
            {"graphics.film_grain", "SA_FILM_GRAIN", 1, 1},
            {"graphics.dither", "SA_DISPLAY_DITHER", 2, 2}, // 0 off, 1 PS2 pattern, 2 smooth (the dither's mean)
            {"display.aniso", "PS2X_HW_ANISO", 8, 0, 0, 3}, // 2 until 0.1.3: smeared the roads of HD texture packs
            {"display.msaa", "PS2X_HW_MSAA", 1, 1},
            {"graphics.lod_distance", "SA_LOD_DIST", 125, 100, 100, 3},
            {"graphics.view_distance", "SA_VIEW_DIST", 125, 100, 100, 3},
            {"graphics.foliage_distance", "SA_FOLIAGE_DIST", 100, 100},
            {"graphics.light_distance", "SA_LIGHT_DIST", 300, 300},
            {"graphics.distant_lights", "SA_DISTANT_LIGHTS", 0, 0},
        };
        return t;
    }

    // dup-ok: the Look row's rule list; sa_net's rules() is the multiplayer host's rule bits
    std::vector<Rule> rules(Look look, const Machine &m)
    {
        if (const GameLooks *g = gameLooks()) // [bully]
            return look == kOwn || !g->rules ? std::vector<Rule>{} : g->rules(look, m);
        if (look == kPs2)
            return {
                {"graphics.motion_blur", 1, false},     {"graphics.heat_haze", 1, false},
                {"graphics.glow", 1, false},            {"graphics.film_grain", 1, false},
                {"graphics.dither", 1, false},
                {"display.aniso", 0, false},            {"display.msaa", 1, false}, // bilinear, off
                {"graphics.lod_distance", 100, false},  {"graphics.view_distance", 100, false},
                {"graphics.foliage_distance", 100, false}, {"graphics.light_distance", 100, false},
                {"graphics.distant_lights", 0, false},
            };
        if (look != kPcLike)
            return {};
        std::vector<Rule> r = {
            {"graphics.motion_blur", 0, false},    {"graphics.heat_haze", 0, false},
            {"graphics.glow", 0, false},           {"graphics.film_grain", 0, false},
            {"display.aniso", m.phone ? 2 : 8, true}, {"graphics.lod_distance", 125, true},
            {"graphics.view_distance", 125, true}, {"graphics.light_distance", 300, true},
        };
        if (m.card && !m.phone)
            r.push_back({"display.msaa", 4, true});
        return r;
    }

    namespace
    {
        const Setting *lookSettingOf(const std::string &key)
        {
            for (const Setting &s : lookTable())
                if (key == s.key)
                    return &s;
            return nullptr;
        }

        int defaultOf(const Setting &s, bool phone) { return phone ? s.phoneDef : s.def; }

        int valueOr(const Values &v, const Setting &s, const Machine &m)
        {
            const auto it = v.find(s.key);
            return it != v.end() ? it->second : defaultOf(s, m.phone);
        }

        // the values `look` makes of the player's own (every key of the table)
        Values applied(Look look, const Values &own, const Machine &m)
        {
            Values out;
            for (const Setting &s : lookTable())
                out[s.key] = valueOr(own, s, m);
            for (const Rule &r : rules(look, m))
                out[r.key] = r.atLeast ? std::max(out[r.key], r.value) : r.value;
            return out;
        }

        bool isLocked(const Locked &locked, const std::string &key) { return locked && locked(key); }
    }

    bool partOfLook(const std::string &key) { return lookSettingOf(key) != nullptr; }

    void setDefaults(Spec &s)
    {
        const Setting *t = lookSettingOf(s.key);
        if (!t)
            return;
        s.defaultValue = defaultOf(*t, kPhone);
        s.legacyDefault = kPhone ? -1 : t->legacy;
        s.changedIn = t->changedIn;
        s.env = t->env;
    }

    bool separateCard(const std::string &gpuName)
    {
        const std::string n = sa_util::lower(gpuName);
        const auto in = [&](const char *word) { return n.find(word) != std::string::npos; };
        if (in("geforce") || in("nvidia") || in("quadro"))
            return !in("tegra");
        if (in("radeon rx") || in("radeon(tm) rx") || in("radeon pro") || in("radeon vii") || in("firepro"))
            return true;
        // Intel Arc: A770 / B580 are cards; "Arc(TM) Graphics" and "Arc 140V" sit in the processor
        for (size_t at = n.find("arc"); at != std::string::npos; at = n.find("arc", at + 1))
        {
            const size_t ab = n.find_first_of("ab0123456789", at + 3);
            if (in("intel") && ab != std::string::npos && ab + 1 < n.size() && (n[ab] == 'a' || n[ab] == 'b') &&
                std::isdigit(static_cast<unsigned char>(n[ab + 1])))
                return true;
        }
        return false;
    }

    Look lookOf(const Values &now, const Machine &m, const Locked &locked)
    {
        for (const Look look : {kPs2, kPcLike})
        {
            bool all = true, any = false;
            for (const Rule &r : rules(look, m))
            {
                if (isLocked(locked, r.key))
                    continue;
                const int v = valueOr(now, *lookSettingOf(r.key), m);
                all = all && (r.atLeast ? v >= r.value : v == r.value);
                any = true;
            }
            if (all && any)
                return look;
        }
        return kOwn;
    }

    Change changesFor(Look to, const Values &now, const Values &saved, const Machine &m, const Locked &locked)
    {
        const Look from = lookOf(now, m, locked);
        Change c;
        c.own = saved;
        if (from == kOwn && to == kOwn)
            return c;
        // The player's own values: all of now when no look is on (or none was saved yet); with a look on, only what the player
        // changed since without leaving the look (a distance raised further, the lights a look does not touch)
        const bool all = from == kOwn || saved.empty();
        const Values made = applied(from, saved, m);
        for (const Setting &s : lookTable())
            if (!isLocked(locked, s.key))
                if (const int v = valueOr(now, s, m); all || v != made.at(s.key))
                    c.own[s.key] = v;
        Values want = applied(to, c.own, m);
        if (to == kOwn && lookOf(want, m, locked) == from) // nothing else to go back to: the game's defaults
            want = applied(kOwn, {}, m);
        for (const Setting &s : lookTable())
            if (!isLocked(locked, s.key) && want.at(s.key) != valueOr(now, s, m))
                c.set[s.key] = want.at(s.key);
        return c;
    }

    std::string ownText(const Values &own)
    {
        std::string out;
        for (const auto &[key, value] : own)
            out += (out.empty() ? "" : ",") + key + ":" + std::to_string(value);
        return out;
    }

    Values parseOwn(const std::string &text)
    {
        Values out;
        for (size_t at = 0; at < text.size();)
        {
            const size_t end = std::min(text.find(',', at), text.size());
            const std::string part = text.substr(at, end - at);
            const size_t colon = part.find(':');
            if (colon != std::string::npos && colon + 1 < part.size() && partOfLook(part.substr(0, colon)) &&
                part.find_first_not_of("0123456789", colon + 1) == std::string::npos)
                out[part.substr(0, colon)] = std::atoi(part.c_str() + colon + 1);
            at = end + 1;
        }
        return out;
    }

    Locked envLocked()
    {
        return [](const std::string &key) {
            const Setting *s = lookSettingOf(key);
            return s && sa_env::isNonEmpty(s->env);
        };
    }

    IniState fromIni(const std::string &text, bool card, const Locked &locked)
    {
        const auto keys = profiles::parseIni(text);
        const auto defaults = profiles::classifyDefaults(keys);
        std::map<std::string, std::string> lines;
        for (const auto &[k, v] : keys)
            lines[k] = v;
        IniState st;
        st.machine.card = card;
        if (const auto it = lines.find(kCardLine); it != lines.end())
            st.machine.card = it->second == "1";
        if (const auto it = lines.find(kOwnLine); it != lines.end())
            st.own = parseOwn(it->second);
        const bool fresh = defaults.firstInstall();
        const int version = defaults.legacyVersion();
        for (const Setting &s : lookTable())
        {
            const auto it = lines.find(s.key);
            if (it != lines.end() && !it->second.empty())
                st.now[s.key] = std::atoi(it->second.c_str());
            else if (version >= 0 && !kPhone && profiles::keepsLegacyDefault(s.legacy, s.changedIn, version))
                st.now[s.key] = s.legacy;
            else
                st.now[s.key] = defaultOf(s, kPhone);
        }
        if (fresh && kDefaultLook != kOwn) // what the game's first start will choose (look_registry.h firstStart)
            for (const auto &[k, v] : changesFor(kDefaultLook, st.now, st.own, st.machine, locked).set)
                st.now[k] = v;
        st.look = lookOf(st.now, st.machine, locked);
        return st;
    }

    std::string writeIni(const std::string &text, Look to, bool card, const Locked &locked)
    {
        IniState st = fromIni(text, card, locked);
        st.machine.card = card;
        const Change c = changesFor(to, st.now, st.own, st.machine, locked);
        std::vector<std::pair<std::string, std::string>> keys;
        for (const auto &[k, v] : c.set)
            keys.push_back({k, std::to_string(v)});
        if (!c.own.empty())
            keys.push_back({kOwnLine, ownText(c.own)});
        keys.push_back({kCardLine, card ? "1" : "0"});
        if (profiles::needsDefaultsMark(text)) // a new sa.ini: the game's first-install mark (profiles.h)
            keys.push_back({profiles::kDefaultsVersionKey, std::to_string(profiles::kDefaultsVersion)});
        return profiles::setKeys(text, keys);
    }
}
