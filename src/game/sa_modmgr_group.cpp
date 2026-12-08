// [sa] See sa_modmgr_group.h.
#include "game/sa_modmgr_group.h"

#include "util/str.h"

#include <algorithm>
#include <map>
#include <set>

namespace gtasa::modmgr::group
{
    namespace
    {
        std::set<std::string> g_open;

        using meta::packKey; // sa_modmgr_meta.h, shared with the launcher's list
        std::string countOf(int n, const char *one, const char *many)
        {
            return std::to_string(n) + " " + (n == 1 ? one : many);
        }
    }

    std::vector<Pack> packs(const std::vector<Card> &cards)
    {
        std::vector<Pack> out;
        std::map<std::string, size_t> at;
        for (size_t i = 0; i < cards.size(); ++i)
        {
            const std::string k = packKey(cards[i].pack);
            if (k.empty())
                continue;
            auto it = at.find(k);
            if (it == at.end())
            {
                it = at.emplace(k, out.size()).first;
                Pack p;
                p.key = k;
                p.name = sa_util::trim(cards[i].pack);
                out.push_back(std::move(p));
            }
            Pack &p = out[it->second];
            p.parts.push_back(static_cast<int>(i));
            p.folders.push_back(cards[i].folder);
            (cards[i].enabled ? p.on : p.off)++;
        }
        out.erase(std::remove_if(out.begin(), out.end(), [](const Pack &p) { return p.parts.size() < 2; }), out.end());
        for (Pack &p : out)
        {
            std::map<int, int> n;
            for (int c : p.parts)
                ++n[static_cast<int>(cards[static_cast<size_t>(c)].cats.primary)];
            int best = -1, bestN = 0;
            for (const auto &[cat, cnt] : n) // ascending: a tie keeps the earlier category
                if (cnt > bestN)
                    best = cat, bestN = cnt;
            p.category = best < 0 ? 0 : best;
        }
        return out;
    }

    int packOf(const std::vector<Pack> &packs, int card)
    {
        for (size_t i = 0; i < packs.size(); ++i)
            if (std::find(packs[i].parts.begin(), packs[i].parts.end(), card) != packs[i].parts.end())
                return static_cast<int>(i);
        return -1;
    }

    Conflicts conflictsOf(const Pack &p, const std::vector<mods::ModDisc::Conflict> &conflicts)
    {
        Conflicts c;
        const auto mine = [&](const std::string &f) { return std::find(p.folders.begin(), p.folders.end(), f) != p.folders.end(); };
        std::set<std::string> losing;
        for (const mods::ModDisc::Conflict &cf : conflicts)
        {
            if (cf.merged)
                continue;
            int inPack = mine(cf.winner) ? 1 : 0, outPack = mine(cf.winner) ? 0 : 1;
            for (const std::string &l : cf.losers)
            {
                if (mine(l))
                    ++inPack;
                else
                    ++outPack;
            }
            if (inPack == 0)
                continue;
            if (inPack >= 2)
                ++c.inside;
            if (outPack > 0)
            {
                ++c.outside;
                for (const std::string &l : cf.losers)
                    if (mine(l) && !mine(cf.winner))
                        losing.insert(l);
            }
        }
        c.losing = static_cast<int>(losing.size());
        return c;
    }

    std::string onOffText(const Pack &p)
    {
        const int n = static_cast<int>(p.parts.size());
        if (p.off == 0)
            return "all " + std::to_string(n) + " on";
        if (p.on == 0)
            return "all " + std::to_string(n) + " off";
        return std::to_string(p.on) + " on, " + std::to_string(p.off) + " off";
    }

    std::vector<view::Mark> packMarks(const Pack &p, const Conflicts &c)
    {
        (void)p;
        std::vector<view::Mark> v;
        if (c.outside > 0)
            v.push_back({"CONFLICT " + std::to_string(c.outside), c.losing > 0 ? view::Tone::Amber : view::Tone::Teal});
        if (c.inside > 0)
            v.push_back({"INSIDE " + std::to_string(c.inside), view::Tone::Dim});
        return v;
    }

    std::string packSubLine(const Pack &p)
    {
        return countOf(static_cast<int>(p.parts.size()), "part", "parts") + "  -  " + meta::categoryLabel(static_cast<meta::Category>(p.category)) + "  -  " + onOffText(p);
    }

    std::string packHelp(const Pack &p, const Conflicts &c, int matching)
    {
        std::string h = p.name + "\n\nA pack: " + countOf(static_cast<int>(p.parts.size()), "mod", "mods") + " installed together (" + onOffText(p) + ").\n";
        if (matching >= 0 && matching < static_cast<int>(p.parts.size()))
            h += std::to_string(matching) + " of " + std::to_string(p.parts.size()) + " match the filter.\n";
        h += "\nThe switch turns every part on (or all off when they are all on). Open the group to switch one part, see what it does or change its load order.\n";
        if (c.inside || c.outside)
        {
            h += "\nConflicts: ";
            if (c.inside)
                h += countOf(c.inside, "game file", "game files") + " changed by two parts of this pack";
            if (c.inside && c.outside)
                h += "; ";
            if (c.outside)
                h += countOf(c.outside, "game file", "game files") + " shared with mods outside it" + (c.losing ? " (" + countOf(c.losing, "part loses", "parts lose") + " one)" : "");
            h += ".\n";
        }
        return h;
    }

    bool groupOn(const Pack &p) { return p.off == 0 && p.on > 0; }
    bool flipTarget(const Pack &p) { return !groupOn(p); }

    std::vector<Entry> groupLayout(const std::vector<Card> &cards, const std::vector<Pack> &packs, const std::function<bool(const Card &)> &match,
                              const std::function<bool(const std::string &)> &isOpenFn, bool expandAll)
    {
        std::vector<Entry> out;
        std::vector<int> packAt(cards.size(), -1);
        for (size_t pi = 0; pi < packs.size(); ++pi)
            for (int c : packs[pi].parts)
                packAt[static_cast<size_t>(c)] = static_cast<int>(pi);
        std::set<int> done;
        for (size_t i = 0; i < cards.size(); ++i)
        {
            const int pi = packAt[i];
            if (pi < 0)
            {
                if (!match || match(cards[i]))
                    out.push_back({static_cast<int>(i), -1, 0, false});
                continue;
            }
            if (done.count(pi))
                continue;
            const Pack &p = packs[static_cast<size_t>(pi)];
            std::vector<int> hit;
            for (int c : p.parts)
                if (!match || match(cards[static_cast<size_t>(c)]))
                    hit.push_back(c);
            if (hit.empty())
                continue; // later parts are not looked at again for an empty group either
            done.insert(pi);
            const bool open = expandAll || (isOpenFn && isOpenFn(p.key));
            out.push_back({-1, pi, static_cast<int>(hit.size()), open});
            if (open)
                for (int c : hit)
                    out.push_back({c, pi, 0, false});
        }
        return out;
    }

    bool isPackOpen(const std::string &key) { return g_open.count(packKey(key)) != 0; }
    void setPackOpen(const std::string &key, bool open)
    {
        if (open)
            g_open.insert(packKey(key));
        else
            g_open.erase(packKey(key));
    }
    void togglePackOpen(const std::string &key) { setPackOpen(key, !isPackOpen(key)); }
    void clearPackOpen() { g_open.clear(); }
}
