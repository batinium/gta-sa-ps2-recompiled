// [shared] A single page per trainer tab. The performance page and the link
// to settings are always available. A title supplies only its additional tabs.
#pragma once

#include "ui/tab_menu.h"
#include "ui/overlay_exit.h"
#include "ui/settings_menu.h"
#include "runtime/ps2_perf.h"

#include <utility>

namespace ui::port
{
    using Rows = std::vector<tabmenu::Row>;
    using Fill = void (*)(Rows &out);
    struct Page
    {
        std::string id, title, help;
        Fill fill;
    };

    class Pages final : public tabmenu::Model
    {
        tabmenu::Cursor place;
        std::vector<Page> extra;
        Fill counters = nullptr;

    public:
        void configure(std::vector<Page> additions, Fill performance)
        {
            extra = std::move(additions);
            counters = performance;
            std::vector<unified::Tab> tabs{
                {"performance", "Performance", "Game", "Inspect the running game.", "", unified::TabKind::Page, {}}};
            for (const auto &p : extra)
                tabs.push_back({p.id, p.title, "Game", p.help, "", unified::TabKind::Page, {}});
            tabs.push_back({"settings", "Settings", "More", "Display, audio and controls.", "F2", unified::TabKind::Link, {}});
            unified::setTabs(std::move(tabs));
            // A new title may have no player tab yet. Both F5 and the control
            // command without a page name use the navigator's last page.
            if (unified::tabIndex(tabmenu::nav().lastPageTab()) < 0)
                tabmenu::nav().select("performance");
        }
        bool isOpen() const override { return tabmenu::nav().open(); }
        void close() override
        {
            tabmenu::closed();
            overlay::closed();
        }
        void reset() override { place = {}; }
        size_t depth() const override { return 1; }
        tabmenu::Cursor &cursor() override { return place; }
        void pop() override {}
        std::string help(const tabmenu::Row &row) override { return row.help; }
        std::string path() override { return {}; }
        std::string pageKey() override { return tabmenu::nav().tab(); }
        void link(const std::string &) override
        {
            close();
            openSettingsMenu("");
        }
        void toggleTrainer()
        {
            if (settingsMenuOpen())
                closeSettingsMenu();
            if (isOpen())
                close();
            else
                tabmenu::nav().toggle();
        }
        void rows(Rows &out) override
        {
            out.clear();
            for (const auto &p : extra)
                if (p.id == pageKey())
                    return p.fill(out);

            tabmenu::Row row;
            row.kind = tabmenu::Row::Toggle;
            row.label = "Performance overlay";
            row.help = "See the host frame time during play.";
            row.on = ps2perf::overlayOn();
            row.enter = [] { ps2perf::setOverlay(!ps2perf::overlayOn()); };
            out.push_back(std::move(row));
            if (counters)
                counters(out);
        }
    };
}
