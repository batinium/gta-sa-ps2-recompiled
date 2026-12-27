// See saves_page.h. Shared by both games: what a game saves is behind its Host.
#include "ui/saves_page.h"

#include "settings/settings.h"
#include "ui/gametext.h"
#include "ui/row_page.h"
#include "ui/theme.h"
#include "util/clock.h"
#include "util/strfmt.h"

#include "imgui.h"

#include <string>
#include <vector>

namespace ui::savespage
{
    namespace
    {
        namespace qs = sa_util::quicksave;
        Host g_host;
        bool g_ready = false;
        using gametext::tagged;
        using rowpage::Row;
        using sa_str::fmt;

        rowpage::Page g_page("saves", "savespage", TR_NOOP("SAVES"));
        std::filesystem::path g_asked; // the save whose row was pressed once
        double g_askedUntil = 0.0;

        // a row for a switch or a setting with a short list of values: the same one F2's pages have
        Row valueRow(const char *key)
        {
            const settings::Spec &s = *settings::byKey(key);
            const int now = settings::value(key), n = static_cast<int>(s.choices.size());
            if (s.type == settings::Type::Toggle)
            {
                const auto turn = [&s, now](int) { settings::set(s.key, now ? 0 : 1); };
                return {Row::Choice, s.label, now ? TR_NOOP("On") : TR_NOOP("Off"), s.help, [turn] { turn(1); }, turn};
            }
            int at = 0;
            for (int i = 0; i < n; ++i)
                at = s.choices[static_cast<size_t>(i)].value == now ? i : at;
            const auto turn = [&s, at, n](int d) { settings::set(s.key, s.choices[static_cast<size_t>((at + d + n) % n)].value); };
            return {Row::Choice, s.label, s.choices[static_cast<size_t>(at)].label, s.help, [turn] { turn(1); }, turn};
        }

        std::string whenOf(const qs::Info &i) { return sa_clock::localStamp("%Y-%m-%d %H:%M", i.time); }
        std::string saveSlotName(int slot) { return tagged("Slot {0}", {std::to_string(slot)}); }
        int g_askedSlot = 0; // the slot to save in whose row was pressed once
        std::string slotRowText(const qs::Info &i) { return (i.place.empty() ? i.title : i.place) + ", " + whenOf(i); }
        Row slotRow(int slot, const qs::Info &there)
        {
            const std::string help = there.path.empty() ? TR_NOOP("Saves where you stand.") : TR_NOOP("Saves where you stand. The save in this slot is replaced.");
            const bool used = !there.path.empty(), asked = g_askedSlot == slot && ImGui::GetTime() < g_askedUntil;
            return {Row::Action, saveSlotName(slot), asked ? std::string(TR_NOOP("Press again to replace it")) : used ? slotRowText(there) : std::string(TR_NOOP("Free")),
                    g_host.slotNote ? ui::gametext::trs(help) + " " + ui::gametext::trs(g_host.slotNote) : help,
                    [slot, ask = used && !asked] {
                        if (const std::string no = g_host.whyNotNow(); !no.empty())
                            return g_page.say(no);
                        if (ask)
                            return g_askedSlot = slot, g_asked.clear(), g_askedUntil = ImGui::GetTime() + 4.0, void();
                        g_askedSlot = 0;
                        g_host.saveTo(slot);
                    },
                    {}};
        }

        const char *beforeName(int school)
        {
            constexpr const char *kNames[] = {TR_NOOP("Before the mission"), TR_NOOP("Before the driving school"), TR_NOOP("Before the flying school"), TR_NOOP("Before the bike school"),
                                              TR_NOOP("Before the boat school")};
            return kNames[school];
        }
        Row fileRow(const qs::Info &i, int slot = 0)
        {
            const bool asked = g_asked == i.path && ImGui::GetTime() < g_askedUntil;
            const std::string when = whenOf(i);
            const unsigned minutes = i.playMs / 60000u;
            std::string help = i.playMs || i.hour || i.minute ? tagged("Played {0}, clock {1}.", {fmt<32>("%u:%02u", minutes / 60u, minutes % 60u), fmt<16>("%02d:%02d", i.hour, i.minute)}) : std::string();
            if (!i.title.empty())
                help = tagged("Last mission: {0}.", {i.title}) + (help.empty() ? "" : " " + help);
            return {Row::Action, slot ? saveSlotName(slot) : i.kind == qs::Kind::Auto ? TR_NOOP("Autosave") : i.kind == qs::Kind::Mission ? beforeName(i.school) : std::string(TR_NOOP("Quick save")),
                    asked ? std::string(TR_NOOP("Press again to load")) : slot ? slotRowText(i) : i.place.empty() ? when : (g_host.placeName ? g_host.placeName(i.place) : i.place) + ", " + when,
                    (help.empty() ? "" : help + " ") + TR_NOOP("Loading it loses what you did since your last save.") + (slot && g_host.slotNote ? " " + ui::gametext::trs(g_host.slotNote) : ""),
                    [path = i.path, asked] {
                        if (!asked)
                            return g_asked = path, g_askedSlot = 0, g_askedUntil = ImGui::GetTime() + 4.0, void();
                        g_asked.clear();
                        g_page.leaveToGame();
                        g_host.load(path);
                    },
                    {}};
        }

        rowpage::Content content(bool opened)
        {
            if (opened)
                g_asked.clear(), g_askedSlot = 0, g_host.lookAgain();
            rowpage::Content c;
            const std::string why = g_host.whyNotNow();
            c.head = gametext::trs(why.empty() ? (g_host.slotsKept ? g_host.slotsKept : g_host.slots ? TR_NOOP("Quick saves and autosaves never replace one of your eight saves.") : TR_NOOP("Quick saves and autosaves never replace your own saves.")) : why);
            c.headColour = why.empty() ? theme::palette().dim : theme::palette().red;
            c.rows.push_back({Row::Action, TR_NOOP("Quick save now"), g_host.saveKeyText(), TR_NOOP("Saves where you stand. The three newest quick saves are kept."),
                              [] {
                                  if (const std::string no = g_host.whyNotNow(); !no.empty())
                                      return g_page.say(no);
                                  g_host.save();
                              },
                              {}});
            c.rows.push_back({Row::Heading, TR_NOOP("Load"), "", "", {}, {}});
            const std::vector<qs::Info> files = g_host.quickSaves();
            if (files.empty())
                c.rows.push_back({Row::Info, TR_NOOP("No quick save or autosave yet"), "", "", {}, {}});
            for (const qs::Info &i : files)
                c.rows.push_back(fileRow(i));
            if (g_host.slots)
            {
                const auto own = g_host.slots();
                for (size_t n = 0; n < own.size(); ++n)
                    if (!own[n].path.empty())
                        c.rows.push_back(fileRow(own[n], static_cast<int>(n) + 1));
                const bool offered = !g_host.slotsOffered || g_host.slotsOffered();
                if (offered)
                    c.rows.push_back({Row::Heading, g_host.slotsHeading ? g_host.slotsHeading : TR_NOOP("Save in one of your eight slots"), "", "", {}, {}});
                for (size_t n = 0; offered && n < own.size(); ++n)
                    c.rows.push_back(slotRow(static_cast<int>(n) + 1, own[n]));
            }
            c.rows.push_back({Row::Heading, TR_NOOP("Autosave"), "", "", {}, {}});
            c.rows.push_back(valueRow("save.auto"));
            c.rows.push_back(valueRow("save.mission"));
            if (g_host.beforeMission)
                c.rows.push_back(valueRow("save.before"));
            return c;
        }
    }

    bool savesShown() { return g_page.shown(); }
    void showSaves(bool fromSettingsMenu) { g_page.show(fromSettingsMenu); }
    void showSavesFromTab(const std::string &tab) { g_page.showFromTab(tab); }
    void install(Host host)
    {
        g_host = std::move(host);
        g_ready = true;
        g_page.install();
    }
    void draw()
    {
        if (g_ready)
            g_page.draw(&content);
    }
}
