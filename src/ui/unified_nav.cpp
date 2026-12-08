#include "ui/unified_nav.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "settings/settings.h"

#include <algorithm>
#include <cstdlib>
#include <map>
#include <set>

namespace ui::unified
{
    namespace
    {
        std::vector<Tab> g_tabs;
        std::vector<Entry> g_entries;
    } // namespace

    void setTabs(std::vector<Tab> tabs) { g_tabs = std::move(tabs); }
    const std::vector<Tab> &tabs() { return g_tabs; }
    std::vector<int> visibleTabs()
    {
        std::vector<int> v;
        for (size_t i = 0; i < g_tabs.size(); ++i)
            if (!g_tabs[i].available || g_tabs[i].available())
                v.push_back(static_cast<int>(i));
        return v;
    }
    int tabIndex(const std::string &id)
    {
        for (size_t i = 0; i < g_tabs.size(); ++i)
            if (g_tabs[i].id == id)
                return static_cast<int>(i);
        return -1;
    }

    void addEntries(std::vector<Entry> entries)
    {
        for (Entry &e : entries)
            g_entries.push_back(std::move(e));
    }
    const std::vector<Entry> &entries() { return g_entries; }
    const Entry *findEntry(const std::string &tab, const std::string &title)
    {
        for (const Entry &e : g_entries)
            if (e.tab == tab && e.title == title)
                return &e;
        return nullptr;
    }
    const Entry *findEntryById(const std::string &id)
    {
        for (const Entry &e : g_entries)
            if (e.id == id)
                return &e;
        return nullptr;
    }
    bool entryAvailable(const Entry &e) { return !e.available || e.available(); }
    const char *genericHelp(Widget w)
    {
        switch (w)
        {
        case Widget::Page: return "Opens this page. Back goes up one level.";
        case Widget::Action: return "Enter, or a second tap, runs it once.";
        case Widget::Toggle: return "Enter or Left / Right switches it on or off.";
        case Widget::Value: return "Left / Right change the value. Enter applies it where it has an apply step.";
        case Widget::List: return "Up / Down choose, Enter picks. Left / Right or Tab change the category.";
        case Widget::Info: return "Shows the current state. Nothing to change here.";
        }
        return "";
    }
    std::string helpFor(const std::string &tab, const std::string &title, const std::string &own, Widget fallback)
    {
        if (!own.empty())
            return own;
        if (const Entry *e = findEntry(tab, title); e && !e->help.empty())
            return e->help;
        return genericHelp(fallback);
    }
    std::vector<std::string> duplicateTitles()
    {
        std::map<std::string, std::set<std::string>> seen; // title -> tabs
        for (const Entry &e : g_entries)
            seen[e.title].insert(e.tab);
        std::vector<std::string> out;
        for (const auto &kv : seen)
            if (kv.second.size() > 1)
            {
                std::string s = kv.first + ":";
                for (const std::string &t : kv.second)
                    s += " " + t;
                out.push_back(s);
            }
        return out;
    }

    // ---- Nav ----
    void Nav::setTab(const std::string &id)
    {
        if (id != tab_)
        {
            tab_ = id;
            ++gen_;
        }
        const int i = tabIndex(id);
        if (i >= 0 && id != "mods" && id != "cleo" && g_tabs[static_cast<size_t>(i)].kind == TabKind::Page)
            last_ = id;
    }
    void Nav::openAt(const std::string &tabId, bool railFocused)
    {
        const bool wasOpen = open_;
        open_ = true;
        if (tabIndex(tabId) < 0)
            setTab("player");
        else
            setTab(tabId);
        if (!wasOpen)
            ++gen_; // a fresh open starts the page again
        rail_ = railFocused;
    }
    void Nav::close() { open_ = false; }
    Nav::Result Nav::toggle()
    {
        if (open_)
        {
            close();
            return Result::Closed;
        }
        openAt(last_, true); // the plain open key lands on the tab list: nothing entered yet
        return Result::Opened;
    }
    std::string Nav::step(int dir)
    {
        const std::vector<int> v = visibleTabs();
        if (v.empty() || (dir != -1 && dir != 1))
            return "";
        int at = 0;
        for (size_t i = 0; i < v.size(); ++i)
            if (g_tabs[static_cast<size_t>(v[i])].id == tab_)
                at = static_cast<int>(i);
        const int n = static_cast<int>(v.size());
        const std::string id = g_tabs[static_cast<size_t>(v[static_cast<size_t>((at + dir + n) % n)])].id;
        setTab(id);
        return id;
    }
    void Nav::select(const std::string &tabId)
    {
        if (tabIndex(tabId) >= 0)
            setTab(tabId);
    }
    bool Nav::backToRail()
    {
        if (!rail_)
        {
            rail_ = true;
            return true;
        }
        close();
        return false;
    }

    bool compactPages()
    {
        static const bool on = sa_env::defaultOn("SA_MENU_COMPACT");
        return on;
    }

    Layout layoutFor(float availW, float fs)
    {
        // rail 11 fs, page 24 fs, description from 12 fs (17 when there is room), with gaps
        if (availW >= fs * 48.0f)
            return Layout::Full;
        if (availW >= fs * 37.0f)
            return Layout::Medium;
        return Layout::Narrow;
    }
}
