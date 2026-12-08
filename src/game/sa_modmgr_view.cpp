// [sa] See sa_modmgr_view.h.
#include "game/sa_modmgr_view.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include <cstdlib>
#include <set>

namespace gtasa::modmgr::view
{
    namespace
    {
        std::set<std::string> g_restart;
    }

    bool newUi()
    {
        static const bool on = sa_env::defaultOn("SA_MODMGR_NEWUI");
        return on;
    }

    Tone badgeTone(Badge b)
    {
        switch (b)
        {
        case Badge::Loaded: return Tone::Green;
        case Badge::LoadedWithSkips: return Tone::Amber;
        case Badge::NeedsDrawer: return Tone::Blue;
        case Badge::Planned: return Tone::Purple;
        case Badge::Unsupported: return Tone::Red;
        case Badge::Overridden: return Tone::Amber;
        case Badge::Nothing: return Tone::Red;
        case Badge::Off: return Tone::Dim;
        case Badge::Permission: return Tone::Amber;
        case Badge::Check: return Tone::Blue;
        }
        return Tone::Dim;
    }

    RowStats rowStats(const std::vector<mods::ModDisc::Conflict> &conflicts)
    {
        RowStats out;
        for (const mods::ModDisc::Conflict &cf : conflicts)
        {
            if (cf.merged)
                continue;
            ++out[cf.winner].wins;
            for (const std::string &l : cf.losers)
            {
                RowStat &rs = out[l];
                ++rs.loses;
                if (rs.rival.empty())
                    rs.rival = cf.winner;
            }
        }
        return out;
    }

    void noteRestart(const std::string &folder) { g_restart.insert(folder); }
    bool restartNoted(const std::string &folder) { return g_restart.count(folder) != 0; }
    void clearRestartNotes() { g_restart.clear(); }

    std::vector<Mark> marks(const Card &c, const RowStats &stats, const mods::ModDisc::ModReport *report)
    {
        std::vector<Mark> v;
        if (!newUi())
            return v;
        const auto it = stats.find(c.folder);
        if (it != stats.end() && c.enabled)
        {
            if (it->second.loses > 0)
                v.push_back({"CONFLICT " + std::to_string(it->second.loses), Tone::Amber});
            else if (it->second.wins > 0)
                v.push_back({"WINS " + std::to_string(it->second.wins), Tone::Teal});
        }
        if (report && !report->missing.empty() && c.enabled)
            v.push_back({"NEEDS " + report->missing.front(), Tone::Red});
        if (restartNoted(c.folder))
            v.push_back({"RESTART", Tone::Blue});
        int shown = 0, more = 0;
        for (meta::Category k : c.cats.all()) // the other kinds it touches: small chips (the whole list is in the mod's page)
            if (k != c.cats.primary)
            {
                if (shown < 2)
                    v.push_back({std::string("+") + meta::categoryLabel(k), Tone::Dim}), ++shown;
                else
                    ++more;
            }
        if (more)
            v.push_back({"+" + std::to_string(more), Tone::Dim});
        return v;
    }

    Tone stateTone(const Card &c, const RowStats &stats)
    {
        if (!c.enabled)
            return Tone::Dim;
        const auto it = stats.find(c.folder);
        if (c.badge == Badge::Loaded && it != stats.end() && it->second.loses > 0)
            return Tone::Amber;
        return badgeTone(c.badge);
    }

    std::string categoryLine(const Card &c)
    {
        return meta::categoryLabel(c.cats.primary);
    }

    std::string alsoLine(const Card &c)
    {
        std::string l;
        for (meta::Category k : c.cats.all())
            if (k != c.cats.primary)
                l += (l.empty() ? "" : ", ") + std::string(meta::categoryLabel(k));
        return l.empty() ? l : "also touches: " + l;
    }

    std::string oneLine(const std::string &t)
    {
        std::string o;
        bool sp = true;
        for (char ch : t)
        {
            if (ch == '\n' || ch == '\r' || ch == '\t' || ch == ' ')
            {
                if (!sp)
                    o += ' ';
                sp = true;
            }
            else
                o += ch, sp = false;
            if (o.size() >= 240)
                break;
        }
        while (!o.empty() && o.back() == ' ')
            o.pop_back();
        while (!o.empty() && (static_cast<unsigned char>(o.back()) & 0xC0) == 0x80) // do not end inside a UTF-8 sequence
            o.pop_back();
        if (!o.empty() && static_cast<unsigned char>(o.back()) >= 0xC0)
            o.pop_back();
        return o;
    }

    std::string subLine(const Card &c)
    {
        std::string s = categoryLine(c);
        if (!c.author.empty())
            s += "  -  " + c.author;
        const std::string d = oneLine(c.description);
        if (!d.empty())
            s += "   " + d;
        return s;
    }

    namespace
    {
        bool g_touches = false;
    }
    bool touches() { return g_touches; }
    void setTouches(bool on) { g_touches = on; }
    bool inCategory(const Card &c, int cat)
    {
        if (cat < 0)
            return true;
        const meta::Category k = static_cast<meta::Category>(cat);
        return g_touches ? c.cats.has(k) : c.cats.primary == k;
    }

    std::vector<Chip> chips(const std::vector<Card> &cards)
    {
        std::vector<Chip> v;
        v.push_back({-1, "All " + std::to_string(cards.size()), static_cast<int>(cards.size())});
        for (int k = 0; k < meta::kCategoryCount; ++k)
        {
            int n = 0;
            for (const Card &c : cards)
                n += inCategory(c, k) ? 1 : 0;
            if (n > 0)
                v.push_back({k, std::string(meta::categoryLabel(static_cast<meta::Category>(k))) + " " + std::to_string(n), n});
        }
        return v;
    }

    int stepCategory(const std::vector<Card> &cards, int cur, int dir)
    {
        const std::vector<Chip> cs = chips(cards);
        int at = 0;
        for (size_t i = 0; i < cs.size(); ++i)
            if (cs[i].cat == cur)
                at = static_cast<int>(i);
        const int n = static_cast<int>(cs.size());
        return cs[static_cast<size_t>(((at + dir) % n + n) % n)].cat;
    }
}
