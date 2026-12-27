// The Mods page: a page of its own (the title bar's Mods tab), like a mod manager. A sidebar of sections (all mods, CLEO
// scripts, conflicts, the inbox, the boot logs), a search and a type filter, the list with one switch per mod, the
// details of the selected one (what it replaces, who it conflicts with and who wins, load order) and the boot log of
// each start of the game. Everything it does is tools/mods.py (model/tasks.cpp startModsCommand) or model/modlog.h.
#include "shell.h"
#include "mod_profiles.h"
#include "mod_packs.h"
#include "mod_widgets.h"
#include "model/mod_packs.h"
#include "model/mod_order.h"
#include "mod_keys.h"

#include "core/i18n.h"
#include "core/text.h"
#include "model/game_part.h"
#include "model/mod_about.h"
#include "model/mod_category.h"
#include "model/modlog.h"
#include "model/os.h"
#include "model/system.h"
#include "platform/platform.h"
#include "ui/text_field.h"
#include "util/env.h"
#include "core/mods/mod_pack.h"   // a pack's name and its parts' names: the game's mods menu has the same
#include "core/mods/mod_status.h" // the chips and their reasons: the game's mods menu has the same
#include "util/u8path.h" // u8 / pathOf: a path as UTF-8 text and back

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <cctype>
#include <chrono>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <sstream>

namespace screens
{
    using namespace render;
    using core::withAlpha;
    using ui::ButtonStyle;
    using launcher::Json;
    using namespace modui; // the category's name, the chips, the filter button (mod_widgets.h)

    namespace
    {
        enum class Section
        {
            All,
            Cleo,
            Conflicts,
            Inbox,
            Catalogue, // mods and mod packs to get: recipes, the three steps, the progress (mod_packs.cpp)
            Log,
            Profiles, // the phone's page of the profile bar (the desktop has it above the list)
        };

        struct Page
        {
            Section section = Section::All;
            std::string search;
            bool searchFocus = false;
            int type = 0;                 // 0 all, 1 model, 2 script, 3 data, 4 animation
            int category = -1;            // -1 all, else a core::modmeta::Category (the chips under the search)
            std::string selected;         // a mod's folder name
            std::string confirmRemove;
            std::string settingsOpen;     // the mod (folder name) whose Settings are open in its details
            std::string confirmInbox;     // an inbox file's Remove pressed once
            std::string readmeOpen;       // the mod (folder name) whose readme text is expanded in its details
            std::map<std::string, bool> baseline; // each mod's switch when the game last started (changes apply at the next start)
            bool baselineSet = false;
            bool wasRunning = false;
            double pollAt = 0.0;       // when the mods folders were last looked at (seconds, steady clock)
            size_t folderStamp = 0;    // what they held then: a change asks for the list again
            // the boot logs
            std::vector<launcher::modlog::Entry> logs;
            bool logsRead = false;
            int logIndex = 0;
            std::string logPath;          // the one in logLines
            std::deque<std::string> logLines;
            std::string logText;
            // the phone's page
            bool touchDetail = false;     // a mod's details are open (a page of their own)
            int revealFrames = 0;         // frames left to keep the search field in view while the keyboard comes up
            bool filtersOpen = false;     // the filter panel under the search
            bool addOpen = false;         // "Add mod": the two ways, under the button
            bool moreOpen = false;        // the three dots: what is needed now and then
            std::string selectedPack;     // the desktop's card shows this pack (its key), not `selected`
            std::set<std::string> foldedFound; // packs closed by hand while a filter is in use (which opens every pack)
            std::string foldedFor;        // the filter foldedFound is for
            std::string flash;            // the mod come back from: its row lights up for a moment and is kept in view
            double flashUntil = 0;
            bool revealPending = false;
        };
        Page g_page;

        bool demo() { return shell.options.demo == "mods" || shell.options.demo == "mods-password"; }

        const char *kTypes[] = {TR_NOOP("All"), TR_NOOP("Models"), TR_NOOP("Scripts"), TR_NOOP("Data"), TR_NOOP("Anims")};
        const char *kTypeKind[] = {"", "model", "script", "data", "animation"};

        // load order: lower priority first, then the name (case ignored)
        bool loadsFirst(const Json *a, const Json *b)
        {
            const double pa = (*a)["priority"].num(50), pb = (*b)["priority"].num(50);
            return pa != pb ? pa < pb : core::lowerAscii((*a)["name"].str()) < core::lowerAscii((*b)["name"].str());
        }

        // every mod's name in load order
        std::vector<std::string> namesInLoadOrder(const Json &list)
        {
            std::vector<const Json *> order;
            for (size_t i = 0; i < list.size(); ++i)
                order.push_back(&list[i]);
            std::stable_sort(order.begin(), order.end(), loadsFirst);
            std::vector<std::string> names;
            for (const Json *m : order)
                names.push_back((*m)["name"].str());
            return names;
        }

        bool hasKind(const Json &m, const char *kind)
        {
            for (size_t k = 0; k < m["kinds"].size(); ++k)
                if (m["kinds"][k].str() == kind)
                    return true;
            return false;
        }

        using Cat = launcher::modcat::Category;
        constexpr int kCats = core::modmeta::kCategoryCount;

        // a mod's categories, the primary one first (never empty: a mod with nothing the rules know is Other). The demo list carries
        // its own ("cats": keys), since its mods have no folders.
        std::vector<Cat> catsOf(const Json &m)
        {
            std::vector<Cat> v;
            if (m["cats"].size())
            {
                for (size_t i = 0; i < m["cats"].size(); ++i)
                {
                    Cat c;
                    if (core::modmeta::parseCategory(m["cats"][i].str(), c))
                        v.push_back(c);
                }
            }
            else
            {
                const std::string path = m["path"].str();
                v = launcher::modcat::read(std::filesystem::path(std::u8string(path.begin(), path.end()))).all();
            }
            if (v.empty())
                v.push_back(Cat::Other);
            return v;
        }

        bool inCategory(const Json &m, int cat)
        {
            if (cat < 0)
                return true;
            for (Cat c : catsOf(m))
                if (int(c) == cat)
                    return true;
            return false;
        }

        // "Vehicles" or "Vehicles +2" (the primary one and how many more it belongs to): a row's one short word
        std::string catShort(const Json &m)
        {
            const std::vector<Cat> v = catsOf(m);
            return catLabel(v[0]) + (v.size() > 1 ? " +" + std::to_string(v.size() - 1) : std::string());
        }

        bool isCleo(const Json &m) { return m["wants_script"].boolean() || hasKind(m, "script"); }

        std::string kindsText(const Json &m)
        {
            std::string t;
            for (size_t k = 0; k < m["kinds"].size(); ++k)
                t += (k ? ", " : "") + m["kinds"][k].str();
            return t.empty() ? tr("Nothing the game loads") : t;
        }

        // the one-or-two sentence description a row shows under the details line (empty: the mod has none); the whole text is in
        // the details
        std::string rowDescription(const Json &m) { return launcher::modabout::shortened(modprof::withNote(m["name"].str(), m["description"].str()), 150); }

        std::string titleOf(const Json &m)
        {
            if (const std::string own = modprof::title(m["name"].str()); !own.empty())
                return own; // the player's name, else the mod index's (model/mod_meta.h)
            return m["title"].str().empty() ? m["name"].str() : m["title"].str();
        }

        // the mod named in another mod's line: a pack's part with its set once ("RoSA Project Evolved - Exterior")
        std::string mentionOf(const Json &m)
        {
            const std::string set = m["pack"].str().empty() ? std::string() : core::modpack::setOfFolder(m["name"].str());
            return set.empty() ? titleOf(m) : core::modpack::setCaption(set) + " - " + core::modpack::shortPartName(titleOf(m), set);
        }

        // the tile: a coloured square with the first kind's icon (no pictures: the renderer has no images)
        void tile(Rect r, const Json &m, bool on)
        {
            Color c = theme::kPink;
            char32_t icon = theme::icon::kList;
            if (hasKind(m, "model")) { c = theme::kPink; icon = theme::icon::kGame; }
            else if (hasKind(m, "script")) { c = theme::kTeal; icon = theme::icon::kCode; }
            else if (hasKind(m, "animation")) { c = theme::kAmber; icon = theme::icon::kPlay; }
            else if (hasKind(m, "data")) { c = theme::kDim; icon = theme::icon::kDocument; }
            rect(r, withAlpha(c, on ? 0.22f : 0.10f), px(10));
            drawIcon(kFontIcons, px(20), r.cx(), r.cy(), on ? c : theme::kFaint, icon);
        }

        // a text box for the search: a click focuses it, typing fills it, Backspace removes (platform::input)
        bool searchBox(Rect r, std::string &text, bool &focus)
        {
            const platform::Input &in = platform::input;
            const bool over = ui::mouseOver(r);
            if (in.pressed[platform::kMouseLeft])
                focus = over;
            bool changed = false;
            if (focus && ui::inputAllowed())
            {
                for (char32_t c : in.text)
                    if (c >= 32 && c != 127)
                    {
                        core::appendUtf8(text, c);
                        changed = true;
                    }
                if (in.key(platform::kKeyBackspace) && !text.empty())
                {
                    size_t n = text.size() - 1;
                    while (n > 0 && (text[n] & 0xC0) == 0x80)
                        --n;
                    text.erase(n);
                    changed = true;
                }
                if (in.key(platform::kKeyEscape) && !text.empty())
                {
                    text.clear();
                    changed = true;
                }
            }
            rectEx(r, theme::kWell, theme::kWellBottom, px(10), focus ? theme::kPink : theme::ink(0.10f), px(1.2f));
            drawIcon(kFontIcons, px(15), r.x + px(18), r.cy(), theme::kFaint, theme::icon::kSearch);
            if (over)
                ui::setCursor(platform::Cursor::Text);
            if (focus)
                platform::wantTextInput(true); // a phone raises its keyboard; the page makes room for it (layout.keyboard)
            const Rect t{r.x + px(36), r.y, r.w - px(70), r.h};
            if (text.empty())
                ui::label(kFontBody, px(theme::bodyText()), t, theme::kFaint, tr("Search mods"));
            else
                ui::label(kFontBody, px(theme::bodyText()), t, theme::kText, ui::fieldTail(px(theme::bodyText()), text, t.w));
            if (focus && std::fmod(ui::state.wall, 1.0) < 0.55)
            {
                const float w = text.empty() ? 0 : std::min(measure(kFontBody, px(theme::bodyText()), text), t.w);
                rect({t.x + w + px(1), r.y + px(10), px(1.5f), r.h - px(20)}, theme::kText);
            }
            if (focus)
                ui::wakeAt(ui::state.wall + 0.3);
            if (!text.empty() &&
                ui::iconButton("#clear-search", theme::icon::kCancel, {r.right() - px(32), r.y + px(5), px(28), r.h - px(10)}, tr("Clear"), true, px(12)))
            {
                text.clear();
                changed = true;
            }
            return changed;
        }

        bool namesHold(const Json &names, const std::string &name)
        {
            for (size_t i = 0; i < names.size(); ++i)
                if (names[i].str() == name)
                    return true;
            return false;
        }
        // The two share files that the load order does not decide: one has them on their own, the other in a whole game archive
        // (src/core/mods/mod_rank.h)
        bool byKind(const Json &a, const Json &b) { return namesHold(a["wins_over"], b["name"].str()) != namesHold(b["wins_over"], a["name"].str()); }

        // load order: lower priority is applied first, the higher one wins (a tie: the later name)
        bool wins(const Json &a, const Json &b)
        {
            if (byKind(a, b))
                return namesHold(a["wins_over"], b["name"].str());
            const double pa = a["priority"].num(50), pb = b["priority"].num(50);
            if (pa != pb)
                return pa > pb;
            return core::lowerAscii(a["name"].str()) > core::lowerAscii(b["name"].str());
        }

        const Json *find(const Json &list, const std::string &name)
        {
            for (size_t i = 0; i < list.size(); ++i)
                if (list[i]["name"].str() == name)
                    return &list[i];
            return nullptr;
        }

        // `choice`: {winner, loser}, also kept as the player's choice for these two
        void sendOrder(App &app, std::vector<std::string> names, const std::string &title, const std::vector<std::string> &choice = {})
        {
            names.insert(names.begin(), "order");
            if (!choice.empty())
                names.push_back("--wins");
            names.insert(names.end(), choice.begin(), choice.end());
            app.startModsCommand(names, trf("Moving {0}", {title}));
        }

        std::string demoMods()
        {
            return R"({"result":"ok","command":"list","root":"~/Library/Application Support/GTASARecomp/SA/mods","exists":true,
"mods":[
{"name":"Franklin","chip":"works","why":"some_replaced","why_n":2,"why_name":"FirstPerson","title":"Franklin skin","cats":["peds","other"],"enabled":true,"kinds":["model"],"files":6,"size":8421000,"author":"Rockstar fan","version":"2.1","description":"Replaces CJ with Franklin: the model, the textures and his hands for the first person view.","priority":50,"wants_script":false,"conflicts":["FirstPerson"],"conflict_files":2,"allowed":""},
{"name":"FirstPerson","chip":"works","why":"all_used","why_n":0,"why_name":"","cats":["scripts","peds"],"title":"First person view","enabled":true,"kinds":["model","script"],"files":14,"size":1390000,"author":"Junior_Djjr","version":"1.6","description":"A first person camera with the car and on-foot views.","priority":50,"wants_script":true,"conflicts":["Franklin"],"conflict_files":2,"allowed":"allowed"},
{"name":"HD Roads","chip":"works","why":"all_used","why_n":0,"why_name":"","cats":["maps"],"title":"HD road textures","enabled":true,"kinds":["model"],"files":3,"size":52000000,"author":"Paulo","version":"3.0","description":"Sharper roads in every city.","priority":40,"wants_script":false,"conflicts":[],"conflict_files":0,"allowed":""},
{"name":"Handling Pack","chip":"not_tried","why":"first_start","why_n":0,"why_name":"","cats":["vehicles"],"title":"Realistic handling","pack":"Vehicle Pack","enabled":true,"kinds":["data"],"files":2,"size":24000,"author":"","version":"","description":"","priority":60,"wants_script":false,"conflicts":[],"conflict_files":0,"allowed":""},
{"name":"CJ Dance","chip":"off","why":"off","why_n":0,"why_name":"","cats":["peds"],"title":"CJ dance","enabled":false,"kinds":["animation"],"files":1,"size":310000,"author":"Kai","version":"1.0","description":"New idle animations.","priority":50,"wants_script":false,"conflicts":[],"conflict_files":0,"allowed":""},
{"name":"Speedometer","chip":"not_supported","why":"scripts_cannot","why_n":1,"why_name":"speedo.cs","cats":["scripts","ui"],"title":"Speedometer","enabled":true,"kinds":["script"],"files":2,"size":18000,"author":"Seemann","version":"0.9","description":"A speed readout.","priority":50,"wants_script":true,"conflicts":[],"conflict_files":0,"allowed":"allowed"},
{"name":"AH 64D","chip":"off","why":"off","why_n":0,"why_name":"","cats":["vehicles"],"title":"AH-64D Apache","pack":"Vehicle Pack","enabled":false,"kinds":["model"],"files":9,"size":11000000,"author":"Miko","version":"1.0","description":"A helicopter.","priority":50,"wants_script":false,"conflicts":[],"conflict_files":0,"allowed":""},
{"name":"Gun Pack","chip":"partly","why":"files_left","why_n":4,"why_name":"ak47.dff","cats":["weapons"],"title":"Realistic guns","enabled":true,"kinds":["model","data"],"files":12,"size":6400000,"author":"Mara","version":"1.2","description":"New models for the pistols and rifles.","priority":50,"wants_script":false,"conflicts":[],"conflict_files":0,"allowed":""},
{"name":"Radio Mix","chip":"works","why":"all_used","why_n":0,"why_name":"","cats":["audio"],"title":"Radio mix","enabled":true,"kinds":[],"files":8,"size":42000000,"author":"Dj Nova","version":"1.0","description":"Extra tracks for the radio.","priority":50,"wants_script":false,"conflicts":[],"conflict_files":0,"allowed":""}],
"inbox":[{"name":"New Cars Pack.7z","size":182000000},{"name":"Better Sky.zip","size":9100000}]})";
        }

        // ---- the sections ----------------------------------------------------------------------------------------------

        int changes(const Json &list)
        {
            int n = 0;
            for (size_t i = 0; i < list.size(); ++i)
            {
                const auto it = g_page.baseline.find(list[i]["name"].str());
                if (it == g_page.baseline.end() ? list[i]["enabled"].boolean() : it->second != list[i]["enabled"].boolean())
                    ++n;
            }
            return n;
        }

        std::vector<const Json *> visible(const Json &list)
        {
            std::vector<const Json *> out;
            const std::string q = core::lowerAscii(g_page.search);
            for (size_t i = 0; i < list.size(); ++i)
            {
                const Json &m = list[i];
                if (g_page.section == Section::Cleo && !isCleo(m))
                    continue;
                if (g_page.section == Section::Conflicts && !m["conflicts"].size())
                    continue;
                if (g_page.type > 0 && !hasKind(m, kTypeKind[g_page.type]))
                    continue;
                if (!inCategory(m, g_page.category) || !modprof::shown(m["name"].str()))
                    continue;
                if (!q.empty() && core::lowerAscii(m["name"].str() + " " + m["title"].str() + " " + m["author"].str() + " " + titleOf(m)).find(q) == std::string::npos)
                    continue;
                out.push_back(&m);
            }
            std::stable_sort(out.begin(), out.end(), loadsFirst);
            return out;
        }

        // the catalogue's part this mod is, when it is an add-on (nobody has tried it, or it is only for use beside another mod); else null
        const launcher::modpacks::Part *addonOf(const Json &m)
        {
            const launcher::modpacks::Recipe *r = launcher::modpacks::recipeById(m["pack_id"].str());
            const launcher::modpacks::Part *p = r ? launcher::modpacks::partOfFolder(*r, m["name"].str()) : nullptr;
            return p && launcher::modpacks::addonPart(*p) ? p : nullptr;
        }
        // ... only when nobody has tried it
        const launcher::modpacks::Part *addonToTry(const Json &m)
        {
            const launcher::modpacks::Part *p = addonOf(m);
            return p && launcher::modpacks::untestedAddon(*p) ? p : nullptr;
        }

        // A catalogue mod the game has not reported on yet (not tried): what the catalogue says of it ("" = nothing).
        std::string catalogueBadge(const Json &m)
        {
            if (core::modstatus::chipForKey(m["chip"].str()) != core::modstatus::Chip::NotTried)
                return {};
            const launcher::modpacks::Recipe *r = launcher::modpacks::recipeById(m["pack_id"].str());
            const std::string badge = r && r->mod ? launcher::modpacks::recipeBadge(*r) : std::string();
            return badge == "untested" || addonToTry(m) ? std::string() : badge;
        }

        // the chip "does it work" (src/core/mods/mod_status.h says what each means) and its colour: grey says nothing is known, or nothing is wrong
        core::modstatus::Chip chipOf(const Json &m)
        {
            using core::modstatus::Chip;
            const std::string badge = catalogueBadge(m);
            if (!badge.empty())
                return badge == "works" ? Chip::Works : badge == "not_yet" ? Chip::NotSupported : Chip::Partly;
            return core::modstatus::chipForKey(m["chip"].str());
        }
        std::string modChipText(const Json &m)
        {
            const std::string badge = catalogueBadge(m); // in the catalogue card's own words
            if (!badge.empty())
                return badge == "works" ? tr("Works") : badge == "not_yet" ? tr("Does not work") : tr("Works in part");
            return tr(core::modstatus::chipText(chipOf(m)));
        }
        Color chipColor(const Json &m)
        {
            using core::modstatus::Chip;
            if (chipOf(m) == Chip::NotTried && addonToTry(m))
                return theme::kAmber;
            switch (chipOf(m))
            {
            case Chip::Works: return theme::kTeal;
            case Chip::NeedsAccess: return theme::kAmber;
            case Chip::NotSupported: return theme::kRed;
            default: return theme::kDim;
            }
        }
        // the mark a status shows as: a tick, a cross, a question mark (not known), a quiet "i" for "in part" (the details say what is
        // missing); nothing for a mod that is off. The triangle is only for what the player can act on.
        char32_t markOf(core::modstatus::Chip c)
        {
            using core::modstatus::Chip;
            switch (c)
            {
            case Chip::Works: return theme::icon::kCheck;
            case Chip::Partly: return theme::icon::kInfo;
            case Chip::NeedsAccess: return theme::icon::kWarning;
            case Chip::NotSupported: return theme::icon::kCancel;
            case Chip::Off: return 0;
            default: return theme::icon::kHelp;
            }
        }
        std::string chipReason(const Json &m)
        {
            if (!catalogueBadge(m).empty())
                return tr("From the mod catalogue. The game has not run with it yet.");
            if (chipOf(m) == core::modstatus::Chip::NotTried && addonToTry(m))
                return tr("Untested");
            const char *why = core::modstatus::reasonText(m["why"].str());
            return *why ? trf(why, {std::to_string(int(m["why_n"].num())), m["why_name"].str()}) : std::string();
        }

        struct Badge
        {
            std::string text; // translated
            Color c;
            float w;          // its width: the text's (cut only when wider than the whole row)
        };

        std::vector<Badge> badgeList(const Json &m)
        {
            std::vector<Badge> bs;
            if (const std::string c = modprof::categoryChip(m["name"].str()); !c.empty())
                bs.push_back({c, theme::kFaint, ui::pillWidth(c) + px(4)}); // the player's category (or the index's)
            return bs;
        }

        void pair(Rect r, float &y, const std::string &name, const std::string &value, Color c = 0)
        {
            ui::label(kFontBody, px(theme::smallText()), {r.x, y, px(100), px(20)}, theme::kFaint, name);
            const float h = ui::paragraph(kFontBody, px(theme::smallText()), {r.x + px(104), y + px(1), r.w - px(104), 0}, c ? c : theme::kText, value, 1.35f);
            y += std::max(px(20), h + px(2));
        }

        // One row for every other mod that is on and has files in common with this one: which of the two wins. A press changes just that
        // (model/mod_order.h). Nothing when no files are shared.
        float winnerRows(App &app, Rect in, float y, const Json &list, const Json &m)
        {
            const std::string name = m["name"].str();
            bool first = true;
            for (size_t i = 0; m["enabled"].boolean() && i < m["conflicts"].size(); ++i)
            {
                const Json *o = find(list, m["conflicts"][i].str());
                if (!o || !(*o)["enabled"].boolean())
                    continue;
                if (first)
                {
                    ui::label(kFontSemibold, px(theme::smallText()), {in.x, y, in.w, px(20)}, theme::kText, tr("Which one wins?"));
                    y += px(26);
                    first = false;
                }
                // the other mod by its name in the switch itself; a long name stands above it
                const std::string other = mentionOf(*o), otherName = (*o)["name"].str();
                const bool fits = measure(kFontSemibold, px(theme::smallText()), other) <= in.w * 0.5f - px(18);
                if (!fits)
                    y += ui::paragraph(kFontBody, px(theme::smallText()), {in.x, y, in.w, 0}, theme::kDim, other, 1.3f) + px(4);
                int side = wins(m, *o) ? 0 : 1;
                ui::pushId(int(i));
                if (ui::segmented("#winner", {in.x, y, in.w, px(theme::tap(34))}, {tr("This mod"), fits ? other : tr("The other mod")}, side, app.takes()))
                {
                    launcher::modorder::Shared shared;
                    for (size_t a = 0; a < list.size(); ++a)
                        for (size_t c = 0; c < list[a]["conflicts"].size(); ++c)
                        {
                            const std::string x = list[a]["name"].str(), z = list[a]["conflicts"][c].str();
                            shared.insert({x, z}), shared.insert({z, x});
                        }
                    std::vector<std::string> also;
                    const std::string &winner = side == 0 ? name : otherName, &loser = side == 0 ? otherName : name;
                    sendOrder(app, launcher::modorder::withWinner(namesInLoadOrder(list), shared, winner, loser, &also), titleOf(m),
                              byKind(m, *o) ? std::vector<std::string>{winner, loser} : std::vector<std::string>{});
                    if (!also.empty()) // a ring: one of the others had to turn too
                        if (const Json *w = find(list, winner), *x = find(list, also.front()); w && x)
                            toast(trf("{0} now also wins over {1}", {titleOf(*w), also.size() == 1 ? mentionOf(*x) : trf("{0} mods", {std::to_string(also.size())})}), 0);
                }
                ui::popId();
                y += px(theme::tap(34) + 10);
                if (byKind(m, *o))
                {
                    std::string why = tr("The load order does not decide this. A single file wins over another mod's whole game archive, unless you choose otherwise here.");
                    if (namesHold(m["by_order"], otherName))
                        why += " " + tr("Files that both have on their own go by the load order.");
                    y += ui::paragraph(kFontBody, px(theme::smallText()), {in.x, y - px(4), in.w, 0}, theme::kDim, why, 1.3f) + px(6);
                }
            }
            return first ? y : y + px(4);
        }

        // `card`: on the desktop the details sit in a card of the list's height; on a phone they are the page, and the
        // end of the content is what the page scrolls to
        float details(App &app, Rect r, const Json &list, const Json &m, bool card = true)
        {
            // the card is as tall as the list: a short window scrolls the details instead of letting the buttons hang out
            const ui::Id scroll = ui::id("#mod-details");
            if (card)
            {
                ui::card(r);
                ui::beginScroll(scroll, r);
            }
            float y = r.y + px(18);
            const Rect in{r.x + px(18), y, r.w - px(36), 0};
            tile({in.x, y, px(46), px(46)}, m, m["enabled"].boolean());
            const float titleH = ui::paragraph(kFontSemibold, px(theme::kHeading - 1), {in.x + px(58), y - px(2), in.w - px(58), 0}, theme::kText, titleOf(m), 1.25f);
            std::string by = m["author"].str().empty() ? tr("Author unknown") : trf("by {0}", {m["author"].str()});
            if (!m["version"].str().empty())
                by += "  \xC2\xB7  v" + m["version"].str();
            ui::label(kFontBody, px(theme::smallText()), {in.x + px(58), y - px(2) + titleH, in.w - px(58), px(20)}, theme::kDim, by);
            y += std::max(px(56), titleH + px(28));
            // str() returns a copy: one local string, so begin() and end() belong to the same string
            const std::string modPath = m["path"].str();
            const launcher::modabout::About &about = launcher::modabout::read(std::filesystem::path(std::u8string(modPath.begin(), modPath.end())));
            if (!m["description"].str().empty())
            {
                y += ui::paragraph(kFontBody, px(theme::smallText()), {in.x, y, in.w, 0}, theme::kDim, m["description"].str()) + px(4);
                y += px(8);
            }
            if (!about.readme.empty())
            {
                const bool open = g_page.readmeOpen == m["name"].str();
                if (ui::button(open ? tr("Hide the readme") : tr("Show the readme"), {in.x, y, in.w, px(theme::tap(34))}, ButtonStyle::Ghost, theme::icon::kDocument, true))
                    g_page.readmeOpen = open ? std::string() : m["name"].str();
                y += px(theme::tap(34) + 8);
                if (open)
                {
                    if (!about.readmeName.empty())
                        y += ui::paragraph(kFontSemibold, px(12), {in.x, y, in.w, 0}, theme::kText, about.readmeName) + px(2);
                    y += ui::paragraph(kFontBody, px(12), {in.x, y, in.w, 0}, theme::kDim, about.readme) + px(6);
                    if (about.readmeCut)
                        y += ui::paragraph(kFontBody, px(12), {in.x, y, in.w, 0}, theme::kFaint, tr("The readme is long. Only the start is shown.")) + px(6);
                    y += px(6);
                }
            }
            // what is wrong with it, in one line beside its mark (nothing when it works or is off)
            if (const char32_t mark = markOf(chipOf(m)); mark && chipOf(m) != core::modstatus::Chip::Works)
            {
                drawIcon(kFontIcons, px(14), in.x + px(7), y + px(9), chipColor(m), mark);
                const std::string why = chipReason(m);
                y += std::max(px(20), why.empty() ? 0.0f : ui::paragraph(kFontBody, px(theme::smallText()), {in.x + px(22), y, in.w - px(22), 0}, theme::kDim, why, 1.35f)) + px(10);
            }
            if (const launcher::modpacks::Recipe *r = launcher::modpacks::recipeById(m["pack_id"].str()); r && r->mod && !addonOf(m) && !r->knownIssues.empty())
            {
                for (const std::string &issue : r->knownIssues)
                    y += ui::paragraph(kFontBody, px(theme::smallText()), {in.x, y, in.w, 0}, theme::kDim, "\xE2\x80\xA2 " + tr(issue), 1.35f);
                y += px(10);
            }
            y = winnerRows(app, in, y, list, m);
            const std::string name = m["name"].str();
            const bool setting = g_page.settingsOpen == name;
            ui::pushId("#mod-settings"); // the top bar has a Settings button too
            if (ui::button(tr("Settings"), {in.x, y + px(4), in.w, px(theme::tap(36))}, ButtonStyle::Secondary, theme::icon::kSettings))
                g_page.settingsOpen = setting ? std::string() : name;
            ui::popId();
            y += px(theme::tap(36) + 14);
            if (setting)
            {
                y = modkeys::keysSection(app, {in.x, y, in.w, 0}, y, list, m, about.readme); // mod_keys.cpp
                if (m["wants_script"].boolean())
                {
                    const bool allowed = !m["allowed"].str().empty();
                    // [launcher] the same [allow] line the game's mod manager writes (A on the mod), without starting the game
                    const std::string al = allowed ? tr("Revoke script access") : tr("Allow script access");
                    if (ui::button(al, {in.x, y, in.w, px(theme::tap(34))}, allowed ? ButtonStyle::Ghost : ButtonStyle::Secondary, 0, app.takes()))
                        app.startModsCommand({allowed ? "revoke" : "allow", name},
                                             allowed ? trf("Revoking script access for {0}", {titleOf(m)}) : trf("Allowing script access for {0}", {titleOf(m)}));
                    y += px(theme::tap(34) + 8);
                }
                Rect cursor{in.x, y, in.w, 0};
                pair(cursor, y, tr("Folder"), name);
                pair(cursor, y, tr("Files"), trn("{0} file", "{0} files", long(m["files"].num())) + ", " + core::sizeText(m["size"].num()));
                y = modprof::detailRows(app, cursor, y, name, true); // the edit sheet on a phone too (touchPage draws it)
            }
            // remove
            const bool confirm = g_page.confirmRemove == name;
            const std::string rl = confirm ? tr("Really remove it?") : tr("Remove");
            if (ui::button(rl, {in.x, y, in.w, px(theme::tap(34))}, confirm ? ButtonStyle::Danger : ButtonStyle::Ghost, theme::icon::kCancel, app.takes()))
            {
                if (confirm)
                {
                    g_page.confirmRemove.clear();
                    app.startModsCommand({"remove", name}, trf("Removing {0}", {titleOf(m)}));
                }
                else
                    g_page.confirmRemove = name;
            }
            ui::tooltip(ui::id(rl), {in.x, y, in.w, px(34)}, tr("Moves the mod to mods-removed. Nothing is deleted."));
            if (card)
                ui::endScroll(scroll, y + px(theme::tap(34) + 18));
            return y + px(theme::tap(34));
        }

        void openFolderCreated(const std::filesystem::path &dir)
        {
            std::error_code ec;
            std::filesystem::create_directories(dir, ec);
            launcher::openFolder(dir);
        }

        void inboxSection(App &app, Rect view, Rect &bottom)
        {
            const Json &inbox = app.mods["inbox"];
            float y = view.y;
            const std::string help = trf("Archives and folders put here are installed when the game starts, or press \"{0}\".",
                                         {tr("Install all")});
            const float inboxText = ui::paragraphHeight(kFontBody, px(theme::bodyText()), view.w - px(44), help);
            const float cardH = inboxText + px(32);
            ui::card({view.x, y, view.w, cardH});
            ui::paragraph(kFontBody, px(theme::bodyText()), {view.x + px(22), y + px(16), view.w - px(44), 0}, theme::kDim, help);
            y = view.y + cardH + px(10);
            if (!inbox.size())
            {
                ui::label(kFontBody, px(theme::bodyText()), {view.x + px(6), y, view.w, px(24)}, theme::kFaint, tr("The inbox is empty."));
                y += px(30);
            }
            for (size_t i = 0; i < inbox.size(); ++i)
            {
                const std::string itemName = inbox[i]["name"].str();
                const float nameW = view.w - (theme::touchFirst ? px(70) : px(300));
                const float nameH = ui::paragraphHeight(kFontSemibold, px(theme::bodyText()), nameW, itemName, 1.25f);
                // a phone: why it could not be installed; it can be removed here
                const std::string error = inbox[i]["error"].str();
                const std::string note = error.empty() ? std::string() : trf("Not installed: {0}", {error});
                const bool removable = theme::touchFirst && !note.empty();
                const float noteH = note.empty() ? 0.0f : ui::paragraphHeight(kFontBody, px(theme::smallText()), nameW, note, 1.3f) + px(6);
                const float removeH = removable ? px(theme::minTap() + 8) : 0.0f;
                const Rect item{view.x, y, view.w, nameH + px(28) + noteH + removeH};
                rect(item, theme::ink(0.03f), px(10));
                drawIcon(kFontIcons, px(17), item.x + px(28), item.cy(), theme::kDim, theme::icon::kDownload);
                ui::paragraph(kFontSemibold, px(theme::bodyText()), {item.x + px(54), item.y + px(5), nameW, 0}, theme::kText, itemName, 1.25f);
                ui::label(kFontBody, px(theme::smallText()), {item.x + px(54), item.y + px(5) + nameH, nameW, px(18)}, theme::kFaint,
                          core::sizeText(inbox[i]["size"].num()) + "  \xC2\xB7  " +
                              (error.empty() ? tr("ready to install") : tr("waiting")));
                if (!note.empty())
                    ui::paragraph(kFontBody, px(theme::smallText()), {item.x + px(54), item.y + px(28) + nameH, nameW, 0},
                                  theme::kAmber, note, 1.3f);
                if (removable)
                {
                    const bool confirm = g_page.confirmInbox == itemName;
                    const std::string label = confirm ? tr("Really remove it?") : tr("Remove");
                    ui::pushId(8500 + int(i));
                    if (ui::button(label, {item.x + px(54), item.y + px(28) + nameH + noteH, ui::buttonWidth(label, theme::icon::kCancel), px(theme::minTap())},
                                   confirm ? ButtonStyle::Danger : ButtonStyle::Ghost, theme::icon::kCancel, app.takes() || demo()))
                    {
                        g_page.confirmInbox = confirm ? std::string() : itemName;
                        if (confirm)
                            app.startModsCommand({"remove-inbox", itemName}, trf("Removing {0}", {itemName}));
                    }
                    ui::popId();
                }
                y += item.h + px(6);
            }
            bottom.y = y;
        }

        // ---- the boot logs -------------------------------------------------------------------------------------------------

        void readLogs(App &app)
        {
            if (demo())
            {
                if (g_page.logsRead)
                    return;
                g_page.logsRead = true;
                launcher::modlog::Entry a, b, c;
                a.name = "boot-20261124-140355.log"; a.when = "2026-11-24 14:03:55"; a.ended = true;
                a.result = "ended normally";
                b.name = "boot-20261124-132011.log"; b.when = "2026-11-24 13:20:11"; b.ended = true;
                b.result = "stopped from the launcher. It ran over a minute and was stopped: a mod may stall the boot";
                c.name = "boot-20261123-221502.log"; c.when = "2026-11-23 22:15:02"; c.ended = true;
                c.result = "The game crashed (report crash-20261123-221544)";
                g_page.logs = {a, b, c};
                g_page.logText = "GTA San Andreas Recompiled - mods boot log\nStarted:   2026-11-24 13:20:11\nLauncher:  1.0.3\nSource:    1.0.3 (2ad90f3b)\n"
                                 "Mods dir:  ~/Library/Application Support/GTASARecomp/SA/mods\n\n"
                                 "ENABLED MODS (5), in load order: the first is applied first, the last one wins\n  1. [40] HD Roads\n  2. [50] Franklin conflicts with 1\n"
                                 "  3. [50] FirstPerson conflicts with 1 script (access revoked)\n  4. [50] Speedometer script\n  5. [60] Handling Pack\n"
                                 "OFF (2): CJ Dance, AH 64D\nINBOX (1 archive(s) the game unpacks at this start)\n  Better Sky.zip (8.7 MB)\n\n"
                                 "--- the game starts ---\n\n--- the game's lines about mods, scripts, faults and crashes (launcher_game.log) ---\n"
                                 "[mods] 5 mods, 41 files override the disc\n[mods] FirstPerson: script access is off for this mod (revoked)\n"
                                 "[mods] search TEXTURE.TXD in MODELS/GTA3.IMG\n  (the line above repeated 2210 more times)\n\n"
                                 "--- the end ---\nRan for:   74 s\nExit code: 137\nResult: stopped from the launcher. It ran over a minute and was stopped: a mod may stall the boot\n";
                g_page.logPath = "demo";
                std::istringstream in(g_page.logText);
                std::string line;
                g_page.logLines.clear();
                while (std::getline(in, line))
                    g_page.logLines.push_back(line);
                return;
            }
            g_page.logs = launcher::modlog::list(app.modLogsFolder());
            g_page.logsRead = true;
        }

        void selectLog(int i)
        {
            if (i < 0 || i >= int(g_page.logs.size()))
                return;
            g_page.logIndex = i;
            if (demo())
                return;
            g_page.logPath = sa_util::u8(g_page.logs[i].path);
            g_page.logText = launcher::modlog::scrub(launcher::modlog::read(g_page.logs[i].path));
            if (!g_page.logs[i].ended)
                g_page.logText += "\n(no end was recorded: the game was still running, or the launcher was closed before it ended)\n";
            g_page.logLines.clear();
            std::istringstream in(g_page.logText);
            std::string line;
            while (std::getline(in, line))
                g_page.logLines.push_back(line);
        }

        // a boot log in the list: when it started and how it ended; a click shows it. `finger`: the phone's taller row,
        // shaded by the press rather than the hover. Returns the row's height.
        float logRow(Rect item, int i, const launcher::modlog::Entry &e, bool finger)
        {
            const float pad = px(finger ? 16 : 14);
            ui::pushId(7000 + i);
            const ui::Interaction in = ui::interact(ui::id("#log"), item);
            const bool sel = i == g_page.logIndex;
            rect(item, sel ? withAlpha(theme::kPink, 0.12f) : theme::ink(finger ? 0.03f + 0.05f * in.w->press : in.hovered ? 0.05f : 0.025f), px(12));
            const bool bad = e.ended && e.result != "ended normally";
            ui::label(kFontSemibold, px(theme::bodyText()), {item.x + pad, item.y + px(finger ? 8 : 7), item.w - 2 * pad, px(finger ? 24 : 22)}, theme::kText, e.when);
            ui::label(kFontBody, px(theme::smallText()), {item.x + pad, item.y + px(finger ? 34 : 30), item.w - 2 * pad, px(finger ? 22 : 20)},
                      !e.ended ? theme::kFaint : bad ? theme::kAmber : theme::kTeal, e.ended ? e.result : tr("No end recorded"));
            if (in.clicked)
                selectLog(i);
            ui::popId();
            return item.h;
        }

        void logSection(App &app, Rect area)
        {
            const float listW = std::min(px(300), area.w * 0.36f);
            const Rect listR{area.x, area.y, listW, area.h};
            const Rect viewR{area.x + listW + px(14), area.y, area.w - listW - px(14), area.h};
            if (!g_page.logsRead)
            {
                readLogs(app);
                selectLog(0);
            }
            // the list
            const ui::Id scroll = ui::id("#modlog-list");
            ui::beginScroll(scroll, listR);
            float y = listR.y;
            if (g_page.logs.empty())
            {
                ui::paragraph(kFontBody, px(theme::bodyText()), {listR.x + px(4), y, listR.w - px(8), 0}, theme::kFaint,
                              tr("No boot logs yet. Each game start writes one."));
                y += px(120);
            }
            for (size_t i = 0; i < g_page.logs.size(); ++i)
            {
                const auto &e = g_page.logs[i];
                y += logRow({listR.x, y, listR.w - px(6), px(58)}, int(i), e, false) + px(6);
            }
            ui::endScroll(scroll, y);
            // the text
            ui::card(viewR);
            const Rect head{viewR.x + px(16), viewR.y + px(10), viewR.w - px(32), px(36)};
            const bool have = !g_page.logs.empty();
            float x = head.right();
            auto small = [&](const std::string &label, char32_t icon, ButtonStyle style, bool enabled) {
                const float w = ui::buttonWidth(label, icon);
                x -= w;
                const bool hit = ui::button(label, {x, head.y, w, head.h}, style, icon, enabled);
                x -= px(8);
                return hit;
            };
            if (small(tr("Export..."), theme::icon::kSave, ButtonStyle::Secondary, have))
            {
                const std::string name = have ? g_page.logs[g_page.logIndex].name : "boot.log";
                const std::string text = g_page.logText;
                shell.pending = [name, text] {
                    std::filesystem::path out;
                    if (platform::saveFileDialog(out, tr("Export the boot log").c_str(), launcher::knownFolder(launcher::Folder::Documents) / name,
                                                 {{tr("Text (*.log)").c_str(), "*.log"}}, "log"))
                    {
                        std::ofstream f(out, std::ios::binary);
                        f << text;
                        toast(trf("Exported {0}", {launcher::pathText(out.filename())}));
                    }
                };
            }
            if (small(tr("Copy"), theme::icon::kDocument, ButtonStyle::Secondary, have))
                toast(launcher::copyText(g_page.logText) ? tr("Copied. Paste it into your bug report.") : tr("Couldn't reach the clipboard."), 0);
            if (launcher::caps().hasFileManager)
            {
                const float w = px(38);
                x -= w;
                if (ui::iconButton("#logs-folder", theme::icon::kFolder, {x, head.y, w, head.h}, tr("Boot logs folder")))
                    openFolderCreated(app.modLogsFolder());
                x -= px(8);
            }
            ui::label(kFontSemibold, px(theme::bodyText()), {head.x, head.y, std::max(px(60), x - head.x), head.h}, theme::kText,
                      have ? g_page.logs[g_page.logIndex].when : tr("Boot log"));
            const Rect text{viewR.x + px(12), viewR.y + px(54), viewR.w - px(24), viewR.h - px(64)};
            ui::logView(ui::id("#modlog-text", g_page.logIndex), text, g_page.logLines);
        }

        void dropOverlay(Rect r)
        {
            if (!platform::input.dragOver)
                return;
            rect(r, withAlpha(theme::kNight, 0.78f), px(14));
            outline({r.x + px(10), r.y + px(10), r.w - px(20), r.h - px(20)}, theme::kPink, px(2), px(18));
            drawIcon(kFontIcons, px(40), r.cx(), r.cy() - px(24), theme::kPink, theme::icon::kDownload);
            ui::label(kFontSemibold, px(22), {r.x, r.cy() + px(10), r.w, px(32)}, theme::kText, tr("Drop to install"), ui::Align::Centre);
            ui::label(kFontBody, px(theme::bodyText()), {r.x, r.cy() + px(44), r.w, px(24)}, theme::kDim,
                      tr("Drop .zip, .7z, .rar files, folders or mod files here"), ui::Align::Centre);
            ui::keepAnimating();
        }
    }

    bool modsShowsPacks() { return g_page.section == Section::Catalogue; }

    void showModsSection(const std::string &which)
    {
        g_page.section = which == "cleo" ? Section::Cleo : which == "conflicts" ? Section::Conflicts
                         : which == "inbox" ? Section::Inbox : which == "packs" || which == "catalogue" ? Section::Catalogue : which == "log" ? Section::Log : Section::All;
        if (which == "packs")
            modpacks::cannedState(sa_env::strOr("SA_LAUNCHER_PACKS_DEMO")); // pictures: a canned state of the page ("" nothing)
        if (which == "selected")
        {
            g_page.selected = "Franklin";
            g_page.touchDetail = launcher::caps().touchFirst; // a phone shows them as a page
        }
    }

    // ---- the phone's page -----------------------------------------------------------------------------------------------
    // One column that scrolls as a whole (a drag anywhere moves it): the header, the sections as chips, the search and
    // the type chips, the install buttons, and the list; a tap on a mod opens its details as a page of their own, with a
    // back button; its switch is on the row. No sidebar, no hover, nothing smaller than 48 dp to hit.
    namespace
    {
        // The category filter: "All" and the categories some mod belongs to, each with its count (a mod in several counts in each),
        // wrapped. `height` 40 on a phone, less on the desktop. Picks go to g_page.category; the y under the chips.
        float categoryChips(float x0, float w, float y, const Json &list, float height)
        {
            int counts[kCats] = {};
            for (size_t i = 0; i < list.size(); ++i)
                for (Cat c : catsOf(list[i]))
                    ++counts[int(c)];
            std::vector<std::string> labels = {tr("All") + " " + std::to_string(int(list.size()))};
            std::vector<int> which = {-1};
            for (int c = 0; c < kCats; ++c)
                if (counts[c] > 0)
                {
                    labels.push_back(catLabel(Cat(c)) + " " + std::to_string(counts[c]));
                    which.push_back(c);
                }
            if (which.size() <= 2)
            {
                g_page.category = -1;
                return y; // nothing to choose between (all mods in one category, or none): no row
            }
            int selected = 0;
            for (size_t i = 0; i < which.size(); ++i)
                if (which[i] == g_page.category)
                    selected = int(i);
            if (selected == 0)
                g_page.category = -1; // the category emptied (a mod removed): back to all
            int picked = -1;
            ui::pushId(9100);
            y = chipFlow(x0, w, y, labels, selected, picked, height);
            ui::popId();
            if (picked >= 0)
                g_page.category = which[size_t(picked)];
            return y;
        }

        // ---- the phone's list: packs, one status per mod, rows ------------------------------------------------------------

        // A pack: mods that came from one install (`pack=` in their mod.ini) shown under one group row with its own switch.
        // A pack name used by one mod only is no pack. key: the name trimmed, lower case (two spellings of one name are one pack).
        struct Pack
        {
            std::string key, name;
            std::vector<const Json *> parts; // in the list's order
            int on = 0;
            core::modpack::Sets sets;       // the folders of the pack its parts came from
            std::string version;
            double bytes = 0;
        };

        std::string modPackKey(const Json &m) { return core::modmeta::packKey(m["pack"].str()); }

        std::vector<Pack> packsOf(const Json &list)
        {
            std::vector<Pack> all;
            for (size_t i = 0; i < list.size(); ++i)
            {
                const std::string key = modPackKey(list[i]);
                if (key.empty())
                    continue;
                auto it = std::find_if(all.begin(), all.end(), [&](const Pack &p) { return p.key == key; });
                if (it == all.end())
                {
                    all.push_back(Pack{key, sa_util::trim(list[i]["pack"].str())});
                    it = all.end() - 1;
                }
                it->parts.push_back(&list[i]);
                it->on += list[i]["enabled"].boolean();
                it->bytes += list[i]["size"].num();
                it->sets.add(list[i]["name"].str());
            }
            all.erase(std::remove_if(all.begin(), all.end(), [](const Pack &p) { return p.parts.size() < 2; }), all.end());
            for (Pack &p : all)
            {
                const std::string name = core::modpack::shownPackName(p.name, (*p.parts[0])["name"].str(), p.sets);
                p.version = name == p.name ? (*p.parts[0])["pack_version"].str() : std::string(); // the bigger pack's version is not this one's
                p.name = name;
            }
            return all;
        }

        // a part's title below its set's heading ("HQ VC Fire"), and with the set's name in front where there is no heading
        std::string partTitleOf(const Json &m, const Pack &p)
        {
            if (const launcher::modpacks::Part *addon = addonOf(m))
                return addon->match; // "LOD Trees", not its folder's long name
            const std::string set = p.sets.of(m["name"].str());
            return set.empty() ? core::modpack::singleSpaces(titleOf(m)) : core::modpack::shortPartName(titleOf(m), set);
        }
        std::string fullPartTitle(const Json &m, const Pack &p)
        {
            const std::string set = p.sets.of(m["name"].str());
            return (set.empty() || p.sets.single() ? "" : core::modpack::setCaption(set) + ": ") + partTitleOf(m, p);
        }

        // One line of the list: a mod (alone or a part of an open pack), a pack's row, or the heading of a pack's set.
        struct Line
        {
            const Json *mod = nullptr; // null: the row of packs[pack], or a heading
            int pack = -1;             // the pack it is or is a part of
            int matching = 0;          // pack's row: its parts the filters show
            bool open = false;         // pack's row: its parts follow
            std::string heading;
        };

        bool packOpen(const App &app, const std::string &key, bool filtered)
        {
            const std::vector<std::string> &open = app.settings.openPacks;
            return filtered ? !g_page.foldedFound.count(key) : std::find(open.begin(), open.end(), key) != open.end();
        }
        // remembered in launcher.ini; while a filter is in use (every pack is open then) only until the filter changes
        void flipPackOpen(App &app, const std::string &key, bool wasOpen)
        {
            if (!g_page.foldedFor.empty())
            {
                if (wasOpen)
                    g_page.foldedFound.insert(key);
                else
                    g_page.foldedFound.erase(key);
                return;
            }
            std::vector<std::string> &open = app.settings.openPacks;
            open.erase(std::remove(open.begin(), open.end(), key), open.end());
            if (!wasOpen)
                open.push_back(key);
            app.saveSettings();
        }

        // The filtered rows (load order) with the packs folded: a pack's row stands where its first shown part stands, its shown parts
        // follow it when it is open, those of one set together under its heading. A search or a filter opens the packs: what was found
        // is never hidden.
        std::vector<Line> foldPacks(const App &app, const std::vector<const Json *> &rows, const std::vector<Pack> &packs)
        {
            const bool filtered = !g_page.search.empty() || rows.size() < app.mods["mods"].size();
            const std::string filter = !filtered ? std::string()
                                                 : g_page.search + "/" + std::to_string(int(g_page.section)) + "/" + std::to_string(g_page.category) + "/" +
                                                       std::to_string(g_page.type) + "/" + std::to_string(rows.size());
            if (g_page.foldedFor != filter)
            {
                g_page.foldedFor = filter;
                g_page.foldedFound.clear();
            }
            std::vector<Line> out;
            std::vector<std::vector<const Json *>> parts(packs.size());
            auto packIndex = [&](const Json *m) {
                const std::string key = modPackKey(*m);
                for (size_t p = 0; p < packs.size(); ++p)
                    if (!key.empty() && packs[p].key == key)
                        return int(p);
                return -1;
            };
            for (const Json *m : rows)
                if (const int p = packIndex(m); p >= 0)
                    parts[size_t(p)].push_back(m);
            std::vector<bool> placed(packs.size(), false);
            for (const Json *m : rows)
            {
                const int p = packIndex(m);
                if (p < 0)
                    out.push_back({m});
                if (p < 0 || placed[size_t(p)])
                    continue;
                placed[size_t(p)] = true;
                const Pack &pack = packs[size_t(p)];
                const std::vector<const Json *> &mine = parts[size_t(p)];
                const bool open = packOpen(app, pack.key, filtered);
                out.push_back({nullptr, p, int(mine.size()), open});
                if (!open)
                    continue;
                std::set<std::string> done;
                auto setKey = [&pack](const Json *q) { return sa_util::lowerAscii(pack.sets.of((*q)["name"].str())); };
                for (const Json *q : mine) // the parts of no set first, on their own
                    if (pack.sets.single() || setKey(q).empty())
                        out.push_back({q, p});
                for (const Json *q : mine)
                {
                    const std::string set = setKey(q);
                    if (pack.sets.single() || set.empty() || !done.insert(set).second)
                        continue;
                    Line head;
                    head.pack = p;
                    head.heading = core::modpack::setCaption(pack.sets.of((*q)["name"].str()));
                    out.push_back(head);
                    for (const Json *o : mine)
                        if (setKey(o) == set)
                            out.push_back({o, p});
                }
            }
            return out;
        }

        // What a row says about a mod, when something matters: one icon and a few words in one colour. Empty text: nothing to say
        // (the row then shows its category and author). The order is what matters most: it can't run or only in part, a change that
        // waits for the next start, else the chip and the mod it loses to or wins over.
        struct Status
        {
            std::string text;
            Color c = 0;
            char32_t icon = 0;
            Color ink = 0; // the words' colour when it is not the mark's
        };

        Status statusOf(const Json &list, const Json &m)
        {
            const bool on = m["enabled"].boolean();
            const Color c = chipColor(m);
            const char32_t mark = markOf(chipOf(m));
            if (on && (c == theme::kRed || c == theme::kAmber))
                return {std::string(), c, mark};
            const auto it = g_page.baseline.find(m["name"].str());
            if (g_page.baselineSet && (it == g_page.baseline.end() ? on : it->second != on))
                return {tr("Applies at the next start"), theme::kAmber, theme::icon::kClock};
            if (!on) // the switch says it; an untested add-on is marked before it is switched on
                return addonToTry(m) ? Status{std::string(), theme::kAmber, theme::icon::kHelp} : Status{};
            const Json *winner = nullptr, *beaten = nullptr;
            int losses = 0;
            for (size_t i = 0; i < m["conflicts"].size(); ++i)
            {
                const Json *o = find(list, m["conflicts"][i].str());
                if (!o || !(*o)["enabled"].boolean())
                    continue;
                if (wins(*o, m))
                {
                    winner = winner ? winner : o;
                    ++losses;
                }
                else if (!beaten)
                    beaten = o;
            }
            const std::string order = losses > 1 ? trf("Loses to {0} mods", {std::to_string(losses)}) : winner ? trf("Loses to {0}", {mentionOf(*winner)})
                                      : beaten ? trf("Wins over {0}", {mentionOf(*beaten)}) : std::string();
            return {order, c, mark, theme::kFaint};
        }

        // the row's second line: the status (icon and words in its colour), then the category in grey when there is room
        // how tall secondLine() is at this width: a status too long for one line wraps
        float secondLineHeight(float width, const Status &st)
        {
            const float size = px(theme::smallText());
            if (st.text.empty() || measure(kFontSemibold, size, st.text) <= width - px(19))
                return px(20);
            return std::max(px(20), ui::paragraphHeight(kFontSemibold, size, width - px(19), st.text, 1.25f) + px(4));
        }

        void secondLine(Rect r, const Status &st, const std::string &rest)
        {
            float x = r.x;
            const float size = px(theme::smallText());
            if (!st.text.empty() && measure(kFontSemibold, size, st.text) > r.w - px(19))
            {
                drawIcon(kFontIcons, px(14), x + px(7), r.y + px(10), st.c, st.icon);
                ui::paragraph(kFontSemibold, size, {x + px(19), r.y + px(2), r.w - px(19), 0}, st.ink ? st.ink : st.c, st.text, 1.25f);
                return;
            }
            if (st.icon && st.text.empty())
            {
                drawIcon(kFontIcons, px(14), x + px(7), r.cy(), st.c, st.icon);
                ui::label(kFontBody, size, {x + px(22), r.y, r.right() - x - px(22), r.h}, theme::kFaint, rest);
                return;
            }
            if (!st.text.empty())
            {
                drawIcon(kFontIcons, px(14), x + px(7), r.cy(), st.c, st.icon);
                x += px(19);
                const float tw = std::min(measure(kFontSemibold, size, st.text), r.right() - x);
                ui::label(kFontSemibold, size, {x, r.y, tw + px(1), r.h}, st.ink ? st.ink : st.c, st.text);
                x += tw;
                if (rest.empty() || r.right() - x < px(60))
                    return;
                ui::label(kFontBody, size, {x, r.y, r.right() - x, r.h}, theme::kFaint, "  \xC2\xB7  " + rest);
                return;
            }
            ui::label(kFontBody, size, {x, r.y, r.right() - x, r.h}, theme::kFaint, rest);
        }

        // the row's highlight: the selected mod (the two-pane list), or the one just come back from (a moment)
        float rowGlow(const std::string &name, bool selected)
        {
            float glow = selected ? 0.12f : 0.0f;
            if (g_page.flash == name && ui::state.wall < g_page.flashUntil)
            {
                glow = std::max(glow, 0.22f * float(std::min(1.0, (g_page.flashUntil - ui::state.wall) / 0.6)));
                ui::keepAnimating();
            }
            return glow;
        }

        // The switch's place in a row: the right end, 60 x 48 dp, a hairline between it and the part of the row that opens it.
        constexpr float kSwitchW = 60;
        Rect switchCell(Rect item) { return {item.right() - px(kSwitchW + 8), item.cy() - px(theme::minTap() / 2), px(kSwitchW), px(theme::minTap())}; }
        Rect rowBody(Rect item) { return {item.x, item.y, item.w - px(kSwitchW + 20), item.h}; }
        void switchDivider(Rect item) { rect({item.right() - px(kSwitchW + 18), item.y + px(12), ui::hairline(), item.h - px(24)}, theme::ink(0.10f)); }

        // the y of a row the list asked to keep in view (the mod come back from), as drawn this frame; < 0 none
        struct Reveal
        {
            float top = -1, bottom = -1;
        };

        // a phone row's height: the name in full over the second line, never under a finger's size
        float modRowHeight(float width, bool part, float textLeft, float textRight, const std::string &title, const Status &st)
        {
            const float tw = width - px(kSwitchW + 20) - px(textLeft) - px(textRight);
            const float h = px(8) + ui::paragraphHeight(kFontSemibold, px(theme::bodyText()), tw, title, 1.25f) + secondLineHeight(tw, st) + px(8);
            return std::max(px(theme::tap(part ? 50 : 54)), h);
        }

        // One mod: [tile] title / status . category  >  | switch. A tap on the body opens it, the switch turns it on or off.
        float modRow(App &app, Rect item, const Json &list, const Json &m, const std::string &title, bool part, bool selected, Reveal &reveal)
        {
            const std::string name = m["name"].str();
            const bool on = m["enabled"].boolean();
            const Rect body = rowBody(item);
            const ui::Interaction in = ui::interact(ui::id("#row"), body);
            const float glow = rowGlow(name, selected);
            rect(item, glow > 0 ? withAlpha(theme::kPink, glow + 0.04f * in.w->press) : theme::ink(0.03f + 0.05f * in.w->press), px(12));
            if (part)
                rect({item.x - px(10), item.y + px(6), px(2), item.h - px(12)}, theme::ink(0.14f), px(1)); // the pack's guide line
            if (in.clicked)
            {
                g_page.selected = name;
                g_page.touchDetail = true;
                g_page.confirmRemove.clear();
            }
            if (g_page.flash == name)
                reveal = {item.y, item.bottom()};
            const float ts = part ? 32 : 34;
            tile({item.x + px(10), item.cy() - px(ts / 2), px(ts), px(ts)}, m, on);
            const float tx = item.x + px(10 + ts + 10), tw = body.right() - tx - px(22);
            const Status st = statusOf(list, m);
            const float titleH = ui::paragraphHeight(kFontSemibold, px(theme::bodyText()), tw, title, 1.25f);
            const float top = item.y + std::max(px(6), (item.h - titleH - secondLineHeight(tw, st)) / 2);
            ui::paragraph(kFontSemibold, px(theme::bodyText()), {tx, top, tw, 0}, on ? theme::kText : theme::kDim, title, 1.25f);
            std::string rest = catShort(m);
            if (const std::string own = modprof::categoryChip(name); !own.empty())
                rest = own; // the player's category says it in their words
            if (!m["author"].str().empty())
                rest += "  \xC2\xB7  " + m["author"].str();
            secondLine({tx, top + titleH, tw, px(20)}, st, rest);
            drawIcon(kFontIcons, px(14), body.right() - px(10), item.cy(), theme::kFaint, theme::icon::kChevronRight);
            switchDivider(item);
            bool value = on;
            if (ui::toggle("#on", switchCell(item), value, app.takes()))
                app.startModsCommand({value ? "enable" : "disable", name}, value ? trf("Turning on {0}", {titleOf(m)}) : trf("Turning off {0}", {titleOf(m)}));
            return item.h;
        }

        // a part the pack's chip counts: it is on and something of it does not work here, or waits for the player
        bool needsLook(const Json &m)
        {
            using core::modstatus::Chip;
            return m["enabled"].boolean() && (chipOf(m) == Chip::NotSupported || chipOf(m) == Chip::NeedsAccess);
        }
        struct PackChip
        {
            std::string text;
            Color c;
            char32_t icon = 0;
        };
        // The pack's chip, of the parts that are on: red when none of them works, the triangle when one does not work or waits for the player
        // (its own row says which), else green, or a quiet "partly". An untested add-on says so itself and does not change the pack's.
        PackChip chipOfPack(const Pack &p)
        {
            using core::modstatus::Chip;
            int on = 0, red = 0, access = 0, partly = 0, unknown = 0, works = 0;
            for (const Json *q : p.parts)
            {
                if (!(*q)["enabled"].boolean() || (chipOf(*q) == Chip::NotTried && addonToTry(*q)))
                    continue;
                ++on;
                const Chip c = chipOf(*q);
                red += c == Chip::NotSupported;
                access += c == Chip::NeedsAccess;
                partly += c == Chip::Partly;
                unknown += c == Chip::NotTried;
                works += c == Chip::Works;
            }
            const launcher::modpacks::Recipe *r = launcher::modpacks::recipeById((*p.parts[0])["pack_id"].str());
            const bool known = r && launcher::modpacks::recipeBadge(*r) == "works"; // the game has not run with it: the catalogue's word
            auto chip = [](Chip c, Color colour, char32_t mark) { return PackChip{tr(core::modstatus::chipText(c)), colour, mark}; };
            if (!on)
                return chip(Chip::Off, theme::kDim, 0);
            if (red == on)
                return chip(Chip::NotSupported, theme::kRed, theme::icon::kCancel);
            if (access || red)
                return chip(access ? Chip::NeedsAccess : Chip::Partly, theme::kAmber, theme::icon::kWarning);
            if (partly)
                return chip(Chip::Partly, theme::kDim, theme::icon::kInfo);
            if (works && (!unknown || known))
                return chip(Chip::Works, theme::kTeal, theme::icon::kCheck);
            return known ? chip(Chip::Works, theme::kTeal, theme::icon::kCheck) : chip(Chip::NotTried, theme::kDim, theme::icon::kHelp);
        }
        // What a phone's pack row says beside the count: how many parts need a look, or a switch that waits for the next start.
        Status packNote(const Json &list, const Pack &p)
        {
            const long bad = long(std::count_if(p.parts.begin(), p.parts.end(), [](const Json *q) { return needsLook(*q); }));
            if (bad)
                return {trn("{0} part needs a look", "{0} parts need a look", bad), chipOfPack(p).c, theme::icon::kWarning};
            for (const Json *q : p.parts)
                if (const Status s = statusOf(list, *q); s.icon == theme::icon::kClock)
                    return s;
            return {};
        }
        // "69 mods . 66 on, 3 off"
        std::string packOnOffText(const Pack &p)
        {
            const int n = int(p.parts.size());
            return trn("{0} mod", "{0} mods", n) + "  \xC2\xB7  " +
                   (p.on == n ? tr("all on") : p.on == 0 ? tr("all off") : trf("{0} on, {1} off", {std::to_string(p.on), std::to_string(n - p.on)}));
        }
        std::string packFound(const Pack &p, int matching) // a filter hides some of its parts
        {
            return matching < int(p.parts.size()) ? "  \xC2\xB7  " + trf("{0} shown", {std::to_string(matching)}) : std::string();
        }
        std::string packCount(const Pack &p, int matching) // the phone's, short: "66 of 69 on"
        {
            return trf("{0} of {1} on", {std::to_string(p.on), std::to_string(p.parts.size())}) + packFound(p, matching);
        }
        std::string packSummary(const Pack &p, int matching)
        {
            return (p.version.empty() ? "" : "v" + p.version + "  \xC2\xB7  ") + packOnOffText(p) + packFound(p, matching) + "  \xC2\xB7  " + core::sizeText(p.bytes);
        }
        // The pack's switch: on while any part is on. Off takes every part; on again leaves the parts off that were off before (`left_off`
        // of the list: src/core/mods/mod_pack.h).
        void wholePackSwitch(App &app, const Pack &p, Rect r)
        {
            bool value = p.on > 0;
            if (!ui::toggle("#pack-on", r, value, app.takes()))
                return;
            std::vector<std::string> args = {value ? "enable" : "disable"};
            for (const Json *q : p.parts)
                if (!value || !(*q)["left_off"].boolean())
                    args.push_back((*q)["name"].str());
            if (args.size() == 1) // only parts that were left off are here
                for (const Json *q : p.parts)
                    args.push_back((*q)["name"].str());
            app.startModsCommand(args, value ? trf("Turning on {0}", {p.name}) : trf("Turning off {0}", {p.name}));
        }
        // the heading of the parts that came from one folder of a pack; its height
        float setHeading(float x, float w, float y, const std::string &name)
        {
            ui::label(kFontSemibold, px(theme::smallText()), {x + px(2), y + px(6), w - px(4), px(20)}, theme::kDim, name);
            return px(30);
        }
        bool packStatusBeside(float tw, const std::string &count, const Status &st) // the status fits on the count's line
        {
            const float size = px(theme::smallText());
            return st.text.empty() || measure(kFontSemibold, size, count) + px(14 + 19) + measure(kFontSemibold, size, st.text) <= tw;
        }
        float packRowHeight(float width, const Json &list, const Pack &p, int matching)
        {
            const float tw = width - px(kSwitchW + 20) - px(54 + 8);
            const Status st = packNote(list, p);
            return modRowHeight(width, false, 54, 8, p.name, Status{}) + (packStatusBeside(tw, packCount(p, matching), st) ? 0.0f : secondLineHeight(tw, st));
        }
        // A phone's pack row: [v] name / how many are on, what needs a look | switch. A tap on the body opens or closes the pack.
        float groupRow(App &app, Rect item, const Json &list, const Pack &p, int matching, bool open)
        {
            const ui::Interaction in = ui::interact(ui::id("#pack"), rowBody(item));
            rect(item, theme::ink(0.045f + 0.05f * in.w->press), px(12));
            if (in.clicked)
                flipPackOpen(app, p.key, open);
            const Rect box{item.x + px(10), item.cy() - px(17), px(34), px(34)};
            rect(box, theme::ink(0.06f), px(10));
            drawIcon(kFontIcons, px(16), box.cx(), box.cy(), theme::kText, open ? theme::icon::kChevronDown : theme::icon::kChevronRight);
            const float tx = item.x + px(54), tw = rowBody(item).right() - tx - px(8);
            const float titleH = ui::paragraphHeight(kFontSemibold, px(theme::bodyText()), tw, p.name, 1.25f);
            const float top = item.y + px(8);
            ui::paragraph(kFontSemibold, px(theme::bodyText()), {tx, top, tw, 0}, p.on ? theme::kText : theme::kDim, p.name, 1.25f);
            const std::string count = packCount(p, matching);
            const Status worst = packNote(list, p);
            // "3 of 5 on" first (what the group switch is about), then the warning, or the category
            const float size = px(theme::smallText());
            const float cw = std::min(measure(kFontSemibold, size, count), tw);
            ui::label(kFontSemibold, size, {tx, top + titleH, cw + px(1), px(20)}, p.on ? theme::kDim : theme::kFaint, count);
            if (!packStatusBeside(tw, count, worst)) // a long one (a long language, a narrow phone) has its own line under it
                secondLine({tx, top + titleH + px(20), tw, px(20)}, worst, std::string());
            else if (tw - cw > px(60))
            {
                const Rect rest{tx + cw + px(14), top + titleH, tw - cw - px(14), px(20)};
                rect({tx + cw + px(5), rest.cy() - px(1.5f), px(3), px(3)}, theme::kFaint, px(1.5f));
                secondLine(rest, worst, worst.text.empty() ? catShort(*p.parts[0]) : std::string());
            }
            switchDivider(item);
            wholePackSwitch(app, p, switchCell(item));
            return item.h;
        }

        // the list: group rows and mods; the y under it
        float touchRows(App &app, float x0, float w, float y, const Json &list, const std::vector<const Json *> &rows, bool twoPane, Reveal &reveal)
        {
            Page &pg = g_page;
            const std::vector<Pack> packs = packsOf(list);
            int index = 0;
            for (const Line &l : foldPacks(app, rows, packs))
            {
                ui::pushId(5000 + index++);
                if (!l.heading.empty())
                    y += setHeading(x0 + px(18), w - px(18), y, l.heading);
                else if (!l.mod)
                {
                    const Pack &p = packs[size_t(l.pack)];
                    const float h = packRowHeight(w, list, p, l.matching);
                    y += groupRow(app, {x0, y, w, h}, list, p, l.matching, l.open) + px(6);
                }
                else
                {
                    const bool part = l.pack >= 0;
                    const float indent = part ? px(18) : 0.0f;
                    const std::string title = part ? partTitleOf(*l.mod, packs[size_t(l.pack)]) : titleOf(*l.mod);
                    const float h = modRowHeight(w - indent, part, part ? 52 : 54, 22, title, statusOf(list, *l.mod));
                    y += modRow(app, {x0 + indent, y, w - indent, h}, list, *l.mod, title, part, twoPane && pg.selected == (*l.mod)["name"].str(), reveal) +
                         px(part ? 5 : 6);
                }
                ui::popId();
            }
            return y;
        }

        // the desktop's list: one mod's card, [switch] [tile] title / author, kind, size / chips / description
        float listRow(App &app, Rect view, float y, const Json &m, const std::string &title, float gripW)
        {
            const std::string name = m["name"].str();
            const bool on = m["enabled"].boolean();
            const std::string desc = rowDescription(m);
            const float textLeft = px(106), textW = view.w - textLeft - px(12) - gripW;
            const float titleH = ui::paragraphHeight(kFontSemibold, px(theme::bodyText()), textW, title, 1.25f);
            const std::vector<Badge> bs = badgeList(m);
            std::vector<float> widths;
            for (const Badge &b : bs)
                widths.push_back(std::min(b.w, textW));
            const float badgeH = flowRects(widths, 0, 0, textW, px(18), nullptr);
            const float descH = desc.empty() ? 0.0f : ui::paragraphHeight(kFontBody, px(theme::smallText()), textW, desc, 1.3f);
            const float h = px(7) + titleH + px(17) + px(4) + badgeH + (desc.empty() ? 0.0f : px(2) + descH) + px(7);
            const Rect item{view.x, y, view.w, std::max(px(48), h)};
            const bool selected = g_page.selected == name && g_page.selectedPack.empty();
            const ui::Interaction in = ui::interact(ui::id("#row"), item);
            rect(item, selected ? withAlpha(theme::kPink, 0.12f) : theme::ink(in.hovered ? 0.05f : 0.025f), px(10));
            if (selected)
                rect({item.x, item.y + px(8), px(3), item.h - px(16)}, theme::kPink, px(2));
            if (in.clicked)
            {
                g_page.selected = name;
                g_page.selectedPack.clear();
                g_page.confirmRemove.clear();
            }
            bool value = on;
            if (ui::toggle("#on", {item.x + px(10), item.cy() - px(14), px(44), px(28)}, value, app.takes()))
                app.startModsCommand({value ? "enable" : "disable", name}, value ? trf("Turning on {0}", {title}) : trf("Turning off {0}", {title}));
            tile({item.x + px(62), item.cy() - px(17), px(34), px(34)}, m, on);
            const float tx = item.x + textLeft;
            float ty = item.y + px(7);
            ty += ui::paragraph(kFontSemibold, px(theme::bodyText()), {tx, ty, textW, 0}, on ? theme::kText : theme::kDim, title, 1.25f);
            std::string sub;
            if (!m["author"].str().empty())
                sub += m["author"].str() + "  \xC2\xB7  ";
            if (!m["version"].str().empty())
                sub += "v" + m["version"].str() + "  \xC2\xB7  ";
            sub += (m["files"].num() > 0 ? catShort(m) : kindsText(m)) + "  \xC2\xB7  " + core::sizeText(m["size"].num());
            const bool addon = !on && addonToTry(m);
            const char32_t mark = addon ? theme::icon::kHelp : markOf(chipOf(m));
            if (mark)
                drawIcon(kFontIcons, px(14), tx + px(7), ty + px(8.5f), addon ? theme::kAmber : chipColor(m), mark);
            ui::label(kFontBody, px(theme::smallText()), {tx + (mark ? px(22) : 0), ty, textW - (mark ? px(22) : 0), px(17)}, theme::kFaint, sub);
            ty += px(17);
            std::vector<Rect> at;
            flowRects(widths, tx, ty + px(4), textW, px(18), &at);
            for (size_t i = 0; i < bs.size(); ++i)
                ui::pill(at[i], bs[i].text, bs[i].c);
            ty += px(4) + badgeH;
            if (!desc.empty())
                ui::paragraph(kFontBody, px(theme::smallText()), {tx, ty + px(2), textW, 0}, theme::kDim, desc, 1.3f);
            return item.h;
        }

        // the desktop's pack row: [switch] [v] name / version, how many are on, size / the pack's chip. A press opens or closes it.
        float listPackRow(App &app, Rect view, float y, const Pack &p, int matching, bool open, float gripW)
        {
            const float textLeft = px(106), textW = view.w - textLeft - px(12) - gripW;
            const float titleH = ui::paragraphHeight(kFontSemibold, px(theme::bodyText()), textW, p.name, 1.25f);
            const std::string sub = packSummary(p, matching);
            const float subH = ui::paragraphHeight(kFontBody, px(theme::smallText()), textW - px(22), sub, 1.3f);
            const PackChip chip = chipOfPack(p);
            const Rect item{view.x, y, view.w, px(7) + titleH + subH + px(8)};
            const bool selected = g_page.selectedPack == p.key;
            const ui::Interaction in = ui::interact(ui::id("#pack"), item);
            rect(item, selected ? withAlpha(theme::kPink, 0.12f) : theme::ink(in.hovered ? 0.08f : 0.05f), px(10));
            if (selected)
                rect({item.x, item.y + px(8), px(3), item.h - px(16)}, theme::kPink, px(2));
            if (in.clicked)
            {
                flipPackOpen(app, p.key, open);
                g_page.selectedPack = p.key;
                g_page.confirmRemove.clear();
            }
            wholePackSwitch(app, p, {item.x + px(10), item.cy() - px(14), px(44), px(28)});
            const Rect box{item.x + px(62), item.cy() - px(17), px(34), px(34)};
            rect(box, theme::ink(0.06f), px(10));
            drawIcon(kFontIcons, px(16), box.cx(), box.cy(), theme::kText, open ? theme::icon::kChevronDown : theme::icon::kChevronRight);
            const float tx = item.x + textLeft;
            float ty = item.y + px(7);
            ty += ui::paragraph(kFontSemibold, px(theme::bodyText()), {tx, ty, textW, 0}, p.on ? theme::kText : theme::kDim, p.name, 1.25f);
            if (chip.icon)
                drawIcon(kFontIcons, px(14), tx + px(7), ty + px(9), chip.c, chip.icon);
            ui::paragraph(kFontBody, px(theme::smallText()), {tx + px(22), ty, textW - px(22), 0}, theme::kFaint, sub, 1.3f);
            return item.h;
        }

        // ---- moving a row: the load order by hand ---------------------------------------------------------------------------
        // A grip at the end of each row (the whole list in load order, no filter): drag it, or focus it and press Enter, the arrows, Enter.
        // A pack moves with all its mods. One command when the row is put down, none on the way.
        struct Moving
        {
            int row = -1;       // the row (a mod or a pack) that is held; -1 none
            bool keys = false;  // picked up with the keyboard
            int to = 0;         // it goes directly before this row (the number of rows: last)
        };
        Moving g_moving;
        struct MoveRow
        {
            float top = 0, bottom = 0;
            std::vector<std::string> names; // the mods that move with it
            std::string title;
        };

        bool canMoveRows(const App &app, const std::vector<const Json *> &rows)
        {
            return g_page.section == Section::All && g_page.search.empty() && rows.size() == app.mods["mods"].size() && rows.size() > 1;
        }

        // the list: the packs' rows and the mods; the y under it
        float listRows(App &app, Rect view, const std::vector<const Json *> &rows, const std::vector<Pack> &packs, ui::Id scroll)
        {
            const bool movable = canMoveRows(app, rows) && !app.busy();
            const float gripW = canMoveRows(app, rows) ? px(22) : 0.0f;
            if (!movable)
                g_moving = {};
            const bool dragging = g_moving.row >= 0;
            std::vector<MoveRow> moves; // the rows a held one can stand between
            int grabbed = -1;
            bool byKey = false;
            float y = view.y;
            int index = 0;
            for (const Line &l : foldPacks(app, rows, packs))
            {
                ui::pushId(5000 + index++);
                const bool part = l.pack >= 0 && (l.mod || !l.heading.empty());
                const float indent = part ? px(18) : 0.0f;
                const Rect at{view.x + indent, view.y, view.w - indent, view.h};
                const float top = y;
                if (!part)
                {
                    moves.push_back({y, y, {}, l.mod ? titleOf(*l.mod) : packs[size_t(l.pack)].name});
                    if (l.mod)
                        moves.back().names.push_back((*l.mod)["name"].str());
                    else
                        for (const Json *q : packs[size_t(l.pack)].parts)
                            moves.back().names.push_back((*q)["name"].str());
                }
                const int row = int(moves.size()) - 1;
                render::pushOpacity(dragging && row == g_moving.row ? 0.4f : 1.0f);
                if (!l.heading.empty())
                    y += setHeading(at.x, at.w, y, l.heading);
                else if (l.mod)
                {
                    const float h = listRow(app, at, y, *l.mod, part ? partTitleOf(*l.mod, packs[size_t(l.pack)]) : titleOf(*l.mod), part ? 0.0f : gripW);
                    if (part)
                        rect({view.x + px(8), y, px(2), h}, theme::ink(0.14f), px(1)); // the pack's guide line
                    y += h + px(4);
                }
                else
                    y += listPackRow(app, view, y, packs[size_t(l.pack)], l.matching, l.open, gripW) + px(4);
                render::popOpacity();
                moves.back().bottom = y;
                if (!part && gripW > 0)
                {
                    const Rect grip{view.right() - px(30), top, px(28), y - px(4) - top};
                    const ui::Interaction in = ui::interact(ui::id("#grip"), grip, true, movable);
                    const bool held = dragging && row == g_moving.row;
                    drawIcon(kFontIcons, px(14), grip.cx(), grip.cy(), held ? theme::kPink : core::mix(theme::kFaint, theme::kText, std::max(in.w->hover, in.w->focus)), theme::icon::kGrip);
                    if (in.w->focus > 0.01f)
                        outline(grip.inset(px(1), px(6)), withAlpha(theme::kPink, 0.85f * in.w->focus), px(2), px(7));
                    ui::tooltip(ui::id("#grip"), grip, tr("Move"));
                    if (!dragging && in.clicked && ui::state.focusVisible)
                        grabbed = row, byKey = true;
                    else if (!dragging && in.held && in.pressed)
                        grabbed = row;
                }
                ui::popId();
            }

            const int count = int(moves.size());
            if (grabbed >= 0)
            {
                g_moving = {grabbed, byKey, grabbed};
                if (byKey)
                    ui::grabKeys();
                ui::keepAnimating();
            }
            else if (dragging && g_moving.row < count)
            {
                const platform::Input &in = platform::input;
                bool drop = false, cancel = false;
                const Rect shown = ui::scrollView(scroll);
                if (g_moving.keys)
                {
                    for (int vk : ui::grabKeys())
                    {
                        if (vk == platform::kKeyDown)
                            g_moving.to = std::min(count, g_moving.to + (g_moving.to == g_moving.row ? 2 : 1));
                        else if (vk == platform::kKeyUp)
                            g_moving.to = std::max(0, g_moving.to - (g_moving.to == g_moving.row + 2 ? 2 : 1));
                        else if (vk == platform::kKeyEnter || vk == platform::kKeySpace)
                            drop = true;
                        else if (vk == platform::kKeyEscape)
                            cancel = true;
                    }
                    cancel = cancel || in.pressed[platform::kMouseLeft];
                    const float line = g_moving.to < count ? moves[size_t(g_moving.to)].top : y;
                    ui::scrollIntoView(scroll, line - px(30), line + px(30));
                }
                else
                {
                    const float mouse = in.mouseY - render::draw.dy;
                    g_moving.to = 0;
                    while (g_moving.to < count && mouse > (moves[size_t(g_moving.to)].top + moves[size_t(g_moving.to)].bottom) * 0.5f)
                        ++g_moving.to;
                    const float edge = px(36); // near the list's edge it runs on
                    const float out = in.mouseY < shown.y + edge ? in.mouseY - shown.y - edge : in.mouseY > shown.bottom() - edge ? in.mouseY - shown.bottom() + edge : 0.0f;
                    if (out != 0)
                        ui::scrollBy(scroll, std::clamp(out, -edge, edge) * 12.0f * ui::state.dt);
                    ui::keepAnimating();
                    ui::setCursor(platform::Cursor::Hand);
                    drop = in.released[platform::kMouseLeft];
                    cancel = !drop && (!in.down[platform::kMouseLeft] || in.key(platform::kKeyEscape));
                }
                const MoveRow &held = moves[size_t(g_moving.row)];
                const bool moved = g_moving.to != g_moving.row && g_moving.to != g_moving.row + 1;
                const float line = g_moving.to < count ? moves[size_t(g_moving.to)].top - px(3) : y - px(3);
                if (moved || g_moving.keys)
                {
                    rect({view.x, line, view.w, px(3)}, theme::kPink, px(1.5f));
                    circle(view.x + px(3), line + px(1.5f), px(4.5f), theme::kPink);
                }
                // what is held, beside the pointer (or at the line)
                const float tagW = std::min(measure(kFontSemibold, px(theme::smallText()), held.title) + px(24), view.w * 0.7f);
                const Rect tag = g_moving.keys ? Rect{view.x + px(106), line - px(13), tagW, px(28)}
                                               : Rect{std::min(in.mouseX - render::draw.dx - tagW - px(16), view.right() - tagW), in.mouseY - render::draw.dy - px(14), tagW, px(28)};
                shadow(tag.offset(0, px(3)), theme::shade(0.5f), px(8), px(8));
                rectEx(tag, theme::kSurfaceTop, theme::kSurfaceTop, px(8), withAlpha(theme::kPink, 0.8f), px(1));
                ui::label(kFontSemibold, px(theme::smallText()), tag.inset(px(12), 0), theme::kText, held.title);
                if (drop && moved)
                {
                    const std::vector<std::string> order = namesInLoadOrder(app.mods["mods"]);
                    std::string before; // the first of the row below (a pack's mods can be apart in the order); "": the end
                    if (g_moving.to < count)
                        for (const std::string &n : moves[size_t(g_moving.to)].names)
                            if (before.empty() || std::find(order.begin(), order.end(), n) < std::find(order.begin(), order.end(), before))
                                before = n;
                    sendOrder(app, launcher::modorder::movedBefore(order, held.names, before), held.title);
                }
                if (drop || cancel)
                    g_moving = {};
            }
            return y;
        }

        // the card beside the list while a pack is chosen: what it is, and the parts that are off or need a look, each a press away
        void packDetails(App &app, Rect r, const Pack &p)
        {
            const ui::Id scroll = ui::id("#pack-details");
            ui::card(r);
            ui::beginScroll(scroll, r);
            const Rect in{r.x + px(18), 0, r.w - px(36), 0};
            float y = r.y + px(16);
            y += ui::paragraph(kFontSemibold, px(theme::kHeading - 1), {in.x, y, in.w, 0}, theme::kText, p.name, 1.25f) + px(8);
            const PackChip chip = chipOfPack(p);
            pair(in, y, tr("Status"), chip.text, chip.c);
            if (!p.version.empty())
                pair(in, y, tr("Version"), p.version);
            pair(in, y, tr("Mods"), packOnOffText(p));
            pair(in, y, tr("Size"), core::sizeText(p.bytes));
            y += px(12);
            if (const launcher::modpacks::Recipe *recipe = launcher::modpacks::recipeById((*p.parts[0])["pack_id"].str()))
                y = modpacks::addonRows(app, *recipe, {in.x, y, in.w, 0}, y);
            int index = 0;
            auto partList = [&](const std::string &title, bool off) {
                bool first = true;
                for (const Json *q : p.parts)
                {
                    if (addonOf(*q) || (off ? (*q)["enabled"].boolean() : !needsLook(*q)))
                        continue;
                    if (first)
                    {
                        ui::label(kFontSemibold, px(theme::smallText()), {in.x, y, in.w, px(20)}, theme::kText, title);
                        y += px(24);
                        first = false;
                    }
                    ui::pushId(7000 + index++);
                    const std::string name = fullPartTitle(*q, p);
                    const float h = ui::paragraphHeight(kFontBody, px(theme::smallText()), in.w, name, 1.3f), chipH = off ? 0.0f : px(20);
                    const Rect row{in.x - px(6), y, in.w + px(12), h + chipH + px(6)};
                    const ui::Interaction it = ui::interact(ui::id("#part"), row);
                    if (it.hovered)
                        rect(row, theme::ink(0.05f), px(8));
                    if (it.clicked)
                    {
                        g_page.selected = (*q)["name"].str();
                        g_page.selectedPack.clear();
                    }
                    ui::paragraph(kFontBody, px(theme::smallText()), {in.x, y + px(2), in.w, 0}, off ? theme::kDim : theme::kText, name, 1.3f);
                    if (!off)
                        ui::label(kFontSemibold, px(12), {in.x, y + px(2) + h, in.w, px(18)}, chipColor(*q), modChipText(*q));
                    ui::popId();
                    y += row.h;
                }
                if (!first)
                    y += px(10);
            };
            partList(tr("Parts to look at"), false);
            partList(tr("Parts that are off"), true);
            ui::endScroll(scroll, y + px(10));
        }

        // the boot logs on a phone: the list of starts, then the chosen one's text in a well of its own
        float touchLogs(App &app, float x0, float w, float y)
        {
            Page &pg = g_page;
            if (!pg.logsRead)
            {
                readLogs(app);
                selectLog(0);
            }
            if (pg.logs.empty())
            {
                y += ui::paragraph(kFontBody, px(theme::bodyText()), {x0 + px(4), y, w - px(8), 0}, theme::kFaint,
                                   tr("No boot logs yet. Each game start writes one.")) + px(12);
                return y;
            }
            for (size_t i = 0; i < pg.logs.size(); ++i)
            {
                const auto &e = pg.logs[i];
                y += logRow({x0, y, w, px(64)}, int(i), e, true) + px(8);
            }
            y += px(8);
            const std::string copyL = tr("Copy");
            if (ui::button(copyL, {x0, y, w, px(theme::minTap())}, ButtonStyle::Secondary, theme::icon::kDocument))
                toast(launcher::copyText(pg.logText) ? tr("Copied. Paste it into your bug report.") : tr("Couldn't reach the clipboard."), 0);
            y += px(theme::minTap() + 10);
            const Rect well{x0, y, w, px(340)};
            ui::logView(ui::id("#modlog-text", pg.logIndex), well, pg.logLines);
            return well.bottom() + px(8);
        }
    }


    namespace
    {
        bool listSection(Section s) { return s == Section::All || s == Section::Cleo || s == Section::Conflicts; }

        int activeFilters() { return int(g_page.section != Section::All) + int(g_page.category >= 0) + int(g_page.type > 0); }

        void clearFilters()
        {
            g_page.section = Section::All;
            g_page.category = -1;
            g_page.type = 0;
        }

        // the filters in use, in words: "Conflicts  ·  Vehicles  ·  Models"
        std::string filterSummary()
        {
            std::vector<std::string> parts;
            if (g_page.section == Section::Cleo)
                parts.push_back(tr("CLEO scripts"));
            else if (g_page.section == Section::Conflicts)
                parts.push_back(tr("Conflicts"));
            if (g_page.category >= 0)
                parts.push_back(catLabel(Cat(g_page.category)));
            if (g_page.type > 0)
                parts.push_back(tr(kTypes[g_page.type]));
            std::string t;
            for (const std::string &p : parts)
                t += (t.empty() ? "" : "  \xC2\xB7  ") + p;
            return t;
        }

        // The filter panel (opened by the button beside the search, closed by it or Done): what to show, the category, the
        // contents. Chips wrap here: the panel is open only while the player chooses. The y under it.
        float filterPanel(const Json &list, float x0, float w, float y, int cleo, int conflicts)
        {
            Page &pg = g_page;
            const float top = y;
            y += px(12);
            const float ix = x0 + px(14), iw = w - px(28);
            ui::pushId("#mods-filters");
            y = panelHeading(ix, iw, y, tr("Show"));
            {
                auto count = [](std::string label, int c) { return c > 0 ? label + " " + std::to_string(c) : label; };
                std::vector<std::string> names = {tr("All mods"), count(tr("Conflicts"), conflicts)};
                std::vector<Section> sections = {Section::All, Section::Conflicts};
                if (core::kGame.cleoFilter)
                    names.insert(names.begin() + 1, count(tr("CLEO scripts"), cleo)), sections.insert(sections.begin() + 1, Section::Cleo);
                int selected = 0, picked = -1;
                for (size_t i = 0; i < sections.size(); ++i)
                    if (sections[i] == pg.section)
                        selected = int(i);
                y = chipFlow(ix, iw, y, names, selected, picked);
                if (picked >= 0)
                    pg.section = sections[size_t(picked)];
            }
            std::set<int> cats;
            for (size_t i = 0; i < list.size(); ++i)
                for (Cat c : catsOf(list[i]))
                    cats.insert(int(c));
            if (cats.size() >= 2)
            {
                y = panelHeading(ix, iw, y + px(4), tr("Category"));
                y = categoryChips(ix, iw, y, list, 40);
            }
            else
                pg.category = -1;
            y = panelHeading(ix, iw, y + px(4), tr("Contents"));
            {
                std::vector<std::string> opts;
                for (const char *t : kTypes)
                    opts.push_back(tr(t));
                int picked = -1;
                y = chipFlow(ix, iw, y, opts, pg.type, picked);
                if (picked >= 0)
                    pg.type = picked;
            }
            y += px(4);
            const float bw = (iw - px(10)) / 2;
            if (ui::button(tr("Clear filters"), {ix, y, bw, px(theme::minTap())}, ButtonStyle::Ghost, theme::icon::kCancel, activeFilters() > 0))
                clearFilters();
            if (ui::button(tr("Done"), {ix + bw + px(10), y, bw, px(theme::minTap())}, ButtonStyle::Secondary, theme::icon::kCheck))
                pg.filtersOpen = false;
            y += px(theme::minTap() + 14);
            ui::popId();
            // the panel's frame, drawn last over its own background tint (a hairline round what belongs to the filter button)
            outline({x0, top, w, y - top}, theme::ink(0.12f), ui::hairline(), px(14));
            return y + px(10);
        }

        // the top of a page under the list (the inbox, the boot logs, the profiles): back to the list, the page's title
        float subHeader(float x0, float w, float y, const std::string &title)
        {
            if (ui::iconButton("#mods-sub-back", theme::icon::kBack, {x0 - px(10), y - px(2), px(theme::minTap()), px(theme::minTap())}, tr("Mods"), true, px(18)))
                g_page.section = Section::All;
            ui::label(kFontSemibold, px(theme::kHeading), {x0 + px(46), y, w - px(46), px(theme::minTap() - 4)}, theme::kText, title);
            return y + px(theme::minTap() + 10);
        }

        // The tinted box of a message with buttons under it (the two below): draws it, says where the buttons go; its height.
        float messageBox(float x, float y, float w, const std::string &text, Color tint, float &buttonsAt)
        {
            const float textH = ui::paragraphHeight(kFontBody, px(theme::smallText()), w - px(24), text);
            const float h = px(12) + textH + px(10) + px(theme::tap(38)) + px(12);
            rect({x, y, w, h}, withAlpha(tint, 0.10f), px(12));
            ui::paragraph(kFontBody, px(theme::smallText()), {x + px(12), y + px(12), w - px(24), 0}, theme::kText, text);
            buttonsAt = y + px(12) + textH + px(10);
            return h;
        }

        // After an install from anywhere else than its card: which catalogue mod that was, and what is known to be wrong with it.
        float recognisedBar(App &app, float x, float y, float w)
        {
            namespace mp = launcher::modpacks;
            const mp::Recipe *r = app.modsBusy() || !app.modsError.empty() || g_page.section == Section::Catalogue ? nullptr : mp::recipeById(app.modsRecognised);
            if (!r)
                return 0;
            const std::string badge = mp::recipeBadge(*r);
            std::string text = trf("Recognised from the catalogue: {0}.", {r->name}) + " " +
                               (badge == "works" ? tr("Works") : badge == "works_in_part" ? tr("Works in part") : badge == "not_yet" ? tr("Does not work") : tr("Not tried yet"));
            for (const std::string &issue : r->knownIssues)
                text += "\n\xE2\x80\xA2 " + tr(issue);
            const float bh = px(theme::tap(38));
            float by = 0;
            const float h = messageBox(x, y, w, text, theme::kTeal, by);
            const std::string ok = tr("Close");
            if (ui::button(ok, {x + px(12), by, ui::buttonWidth(ok), bh}, ButtonStyle::Ghost))
                app.modsRecognised.clear();
            return h + px(8);
        }

        // a copy with a password: what it says, the box for the password (dots; Show turns them into text), Install and Not now.
        // The box starts with what the archive's comment offers, when it offers one. Enter installs. Its height.
        float passwordBar(App &app, float x, float y, float w)
        {
            static bool reveal = false;
            static bool focusIt = true;
            App::ModsPassword &mp = app.modsPass;
            std::string text = mp.wrong ? trf("The password does not fit {0}. Try again.", {mp.name}) : trf("{0} has a password. Type it to install it.", {mp.name});
            if (!mp.wrong && !mp.hint.empty())
                text += " " + tr("The archive's comment names one; it is filled in. Check it.");
            const float bh = px(theme::tap(38)), fieldH = px(theme::minTap() > 40 ? theme::minTap() : 44);
            const float textH = ui::paragraphHeight(kFontBody, px(theme::smallText()), w - px(24), text);
            const float h = px(12) + textH + px(10) + fieldH + px(10) + bh + px(12);
            rect({x, y, w, h}, withAlpha(theme::kAmber, 0.10f), px(12));
            ui::paragraph(kFontBody, px(theme::smallText()), {x + px(12), y + px(12), w - px(24), 0}, theme::kText, text);
            const float fy = y + px(12) + textH + px(10);
            const std::string showLabel = reveal ? tr("Hide") : tr("Show");
            const float showW = ui::buttonWidth(showLabel, 0) + px(4);
            ui::FieldOptions opt;
            opt.kind = reveal ? platform::TextKind::PasswordVisible : platform::TextKind::Password;
            opt.secret = true;
            opt.reveal = reveal;
            opt.rightRoom = showW + px(6);
            const Rect fr{x + px(12), fy, std::min(w - px(24), px(420)), fieldH};
            if (mp.text.capacity() < 128)
                mp.text.reserve(128);
            if (focusIt)
            {
                ui::focusField("#mods-pass");
                focusIt = false;
                reveal = !mp.hint.empty() && !mp.wrong; // what the comment offered is shown, to be checked
            }
            const ui::FieldEvent fe = ui::textFieldEx("#mods-pass", fr, mp.text, tr("Password"), 128, opt);
            if (ui::button(showLabel + "##modspassshow", {fr.right() - showW - px(4), fr.y + px(4), showW, fr.h - px(8)}, ButtonStyle::Ghost, 0, true))
                reveal = !reveal;
            const float by = fy + fieldH + px(10);
            const std::string yes = tr("Install"), no = tr("Not now");
            const float yw = ui::buttonWidth(yes), nw = ui::buttonWidth(no);
            const bool ready = !mp.text.empty() && (!app.busy() || demo());
            if ((ui::button(yes + "##modspass", {x + px(12), by, yw, bh}, ButtonStyle::Primary, 0, ready) || (fe == ui::FieldEvent::Enter && ready)) && !demo())
            {
                focusIt = true;
                reveal = false;
                app.modsPasswordGiven();
            }
            else if (ui::button(no + "##modspassno", {x + px(20) + yw, by, nw, bh}, ButtonStyle::Ghost))
            {
                focusIt = true;
                reveal = false;
                app.modsPasswordClose();
            }
            return h + px(10);
        }

        // the box for a copy with a password, else what the catalogue knows of the file; its height
        float installBar(App &app, float x, float y, float w)
        {
            return app.modsPass.active && !app.modsBusy() ? passwordBar(app, x, y, w) : recognisedBar(app, x, y, w);
        }

        // ---- an install: its progress at the top of the page, then what came of it ---------------------------------------------------
        // Every install (Add mod, a drop, the inbox's Install all, a catalogue card) shows here, outside the list's scroll: in view wherever
        // the page was, and the page itself never moves for it. The result stays until it is closed or the next mods command starts.
        struct InstallView
        {
            int run = -1;         // App::modsRun of the command last seen
            bool active = false;  // an install is shown: running, or its result
            bool running = false;
            std::string title;    // the task's ("Installing Mirror Mod")
            Color tone = 0;       // the result: teal, amber (stopped) or red
            std::string text, why;
            std::string pack;              // what was installed: the pack's name, else the mods' folders
            std::vector<std::string> made;
        };
        InstallView g_install;

        // "Installed: Bully Master Mod, Slower Game Clock and 2 more": the packs' names and the mods' titles as the list has them
        std::string installedLine(const App &app, const InstallView &v)
        {
            std::vector<std::string> names;
            auto add = [&names](const std::string &s) {
                if (!s.empty() && std::find(names.begin(), names.end(), s) == names.end())
                    names.push_back(s);
            };
            if (!v.pack.empty())
                add(v.pack);
            else
                for (const std::string &folder : v.made)
                {
                    const Json *m = find(app.mods["mods"], folder);
                    add(!m ? folder : !(*m)["pack"].str().empty() ? (*m)["pack"].str() : titleOf(*m));
                }
            std::string out;
            for (size_t i = 0; i < names.size() && i < 3; ++i)
                out += (i ? ", " : "") + names[i];
            if (names.size() > 3)
                out += " " + trf("and {0} more", {std::to_string(names.size() - 3)});
            return trf("Installed: {0}", {out});
        }

        bool modsCommandRunning(const App &app) { return app.task && !app.task->finished && app.task->kind == "mods"; }

        void installFinished(App &app)
        {
            InstallView &v = g_install;
            v.running = false;
            v.why.clear();
            const Json &res = app.modsResult;
            if (app.modsErrorCode == "mod_password" && app.modsPass.active)
                v.active = false; // the password box under the title says it
            else if (app.modsCancelled)
            {
                v.tone = theme::kAmber;
                v.text = tr("Stopped. Nothing was installed.");
            }
            else if (app.modsErrorCode.empty() && app.modsError.empty() && res.isObject())
            {
                const size_t n = res["mods"].size();
                v.pack = res["pack"].str();
                v.made.clear();
                for (size_t i = 0; i < n; ++i)
                    v.made.push_back(res["mods"][i].str());
                v.tone = n ? theme::kTeal : theme::kAmber;
                v.text = n ? std::string() : tr("Nothing new was installed."); // with names: made when drawn (the list is read again)
                if (!n)
                    v.why = res["message"].str();
            }
            else
            {
                v.tone = theme::kRed;
                v.text = tr("It was not installed.");
                v.why = modpacks::whyNotInstalled(app.modsErrorCode, app.modsError);
            }
        }

        // called once a frame before the page is laid out: a new install shows, an ended one turns into its result
        void trackInstall(App &app)
        {
            InstallView &v = g_install;
            if (app.modsRun != v.run)
            {
                if (v.running)
                    installFinished(app); // the install before ended (a Cancel's cleanup starts right after it)
                const std::vector<std::string> &args = app.modsArgs;
                if (!args.empty() && args[0].rfind("install", 0) == 0)
                {
                    v = InstallView();
                    v.active = v.running = modsCommandRunning(app);
                    v.title = v.running ? app.task->title : std::string();
                }
                else if (args.empty() || args[0] != "cleanup")
                    v.active = false; // another command: its own line says how it went
                v.run = app.modsRun;
            }
            else if (v.running && !modsCommandRunning(app))
                installFinished(app);
        }

        // where an install is, 0..1 over all its stages (and files), or -1 while it has no number yet
        float installFraction(const launcher::Task &t)
        {
            const std::string stage = t.stages.empty() ? std::string() : t.stages.back().id;
            const Json &p = t.progress;
            const double bytes = p["bytes_total"].num(), mods = p["mods_total"].num();
            double f = -1;
            if (stage == "check")
                f = 0.02;
            else if (stage == "space")
                f = 0.06;
            else if (stage == "unpack")
                f = 0.08 + 0.77 * (bytes > 0 ? std::clamp(p["bytes_done"].num() / bytes, 0.0, 1.0) : 0.0);
            else if (stage == "sort")
                f = 0.85 + 0.13 * (mods > 0 ? std::clamp(p["mods_done"].num() / mods, 0.0, 1.0) : 0.0);
            else if (stage == "finish")
                f = 0.98;
            if (t.items > 1)
                return float((std::max(0, t.item - 1) + std::max(0.0, f)) / t.items);
            // checking: no number to show yet, the bar slides
            return stage == "unpack" || stage == "sort" || stage == "finish" ? float(f) : -1.0f;
        }

        std::string stageWords(const std::string &stage)
        {
            if (stage == "check")
                return tr("Checking the file");
            if (stage == "space")
                return tr("Checking the free space");
            if (stage == "unpack")
                return tr("Unpacking");
            if (stage == "sort")
                return tr("Putting the mods in place");
            if (stage == "finish")
                return tr("Finishing");
            return tr("Starting");
        }

        // The card at (x, y), w wide; its height and the gap under it (0: nothing to show)
        float installCard(App &app, float x, float y, float w)
        {
            InstallView &v = g_install;
            if (!v.active)
                return 0;
            const float pad = px(14), small = px(theme::smallText()), body = px(theme::bodyText());
            const float bh = px(theme::tap(34));
            // the result is as high as the progress was: the page under it does not move when the install ends
            const float runH = pad + bh + px(6) + px(8) + px(10) + px(20) + pad;
            if (v.running && app.task)
            {
                const launcher::Task &t = *app.task;
                const std::string stop = tr("Cancel");
                const float bw = ui::buttonWidth(stop, theme::icon::kCancel);
                const float h = runH;
                rect({x, y, w, h}, withAlpha(theme::kPink, 0.09f), px(12));
                const float tx = x + pad + px(22), tw = w - pad * 2 - px(22) - bw - px(10);
                ui::spinner(x + pad + px(8), y + pad + bh * 0.5f, px(7), theme::kPink, px(2));
                // the title, and under it what it is doing now
                ui::label(kFontSemibold, body, {tx, y + pad - px(4), tw, px(22)}, theme::kText, v.title);
                std::string now = stageWords(t.stages.empty() ? std::string() : t.stages.back().id);
                if (t.items > 1)
                    now = trf("File {0} of {1}", {std::to_string(t.item), std::to_string(t.items)}) + "  \xC2\xB7  " + now;
                ui::label(kFontBody, small, {tx, y + pad + px(16), tw, px(20)}, theme::kDim, now);
                if (ui::button(stop + "##install-card", {x + w - pad - bw, y + pad, bw, bh}, ButtonStyle::Danger, theme::icon::kCancel, !t.cancelled))
                    app.cancelTask();
                const float by = y + pad + bh + px(6);
                const float f = installFraction(t);
                ui::progressBar(ui::id("#install-card-bar"), {x + pad, by, w - pad * 2, px(8)}, f, theme::kPink, theme::kPinkHi);
                // the numbers: how far, the megabytes, the mod being put in place
                const Json &p = t.progress;
                const std::string stage = t.stages.empty() ? std::string() : t.stages.back().id;
                std::string line;
                if (f >= 0)
                    line = std::to_string(int(f * 100.0f + 0.5f)) + "%";
                auto add = [&line](const std::string &s) { line += (line.empty() ? "" : "  \xC2\xB7  ") + s; };
                if (stage == "unpack" && p["bytes_total"].num() > 0)
                    add(trf("{0} of {1}", {core::sizeText(p["bytes_done"].num()), core::sizeText(p["bytes_total"].num())}));
                if ((stage == "unpack" || stage == "sort") && p["mods_total"].num() > 1)
                    add(trf("Mod {0} of {1}", {std::to_string(int(std::min(p["mods_done"].num() + 1, p["mods_total"].num()))),
                                                std::to_string(int(p["mods_total"].num()))}));
                if (t.items > 1 && !t.itemName.empty())
                    add(t.itemName);
                if (t.cancelled)
                    line = tr("Stopping...");
                ui::label(kFontBody, small, {x + pad, by + px(14), w - pad * 2, px(20)}, theme::kFaint, line);
                ui::wakeAt(ui::state.wall + 0.1);
                return h + px(10);
            }
            // the result: one line, the reason under it, and a cross to close it
            const float closeW = px(theme::minTap());
            const float textW = w - pad * 2 - px(26) - closeW;
            const float whyH = v.why.empty() ? 0 : ui::paragraphHeight(kFontBody, small, textW, v.why, 1.3f) + px(4);
            const float inner = std::max(pad * 2 + px(22) + whyH, closeW + px(8));
            const float h = std::max(inner, runH);
            rect({x, y, w, h}, withAlpha(v.tone, 0.10f), px(12));
            const float ty = y + (h - inner) * 0.5f; // the words in the middle of the card
            drawIcon(kFontIcons, px(16), x + pad + px(8), ty + pad + px(11), v.tone,
                     v.tone == theme::kTeal ? theme::icon::kCheck : theme::icon::kWarning);
            ui::label(kFontSemibold, body, {x + pad + px(26), ty + pad, textW, px(22)}, theme::kText, v.text.empty() ? installedLine(app, v) : v.text);
            if (!v.why.empty())
                ui::paragraph(kFontBody, small, {x + pad + px(26), ty + pad + px(26), textW, 0}, theme::kDim, v.why, 1.3f);
            if (ui::iconButton("#install-card-close", theme::icon::kClose, {x + w - closeW - px(4), ty + px(4), closeW, closeW}, tr("Close"), true, px(14)))
                v.active = false;
            return h + px(10);
        }

        // the one line under the title: the task running, its answer, or the counts (and the changes that wait for a start, amber)
        void statusLine(App &app, Rect r, int on, int total, int waiting, int changed)
        {
            const float size = px(theme::smallText());
            if (app.modsBusy() && !g_install.active)
            {
                ui::spinner(r.x + px(8), r.cy(), px(6), theme::kPink, px(2));
                ui::label(kFontBody, size, {r.x + px(22), r.y, r.w - px(22), r.h}, theme::kDim, app.task->title + "...");
                ui::wakeAt(ui::state.wall + 0.25);
                return;
            }
            if (!app.modsNote.empty() && !g_install.active)
            {
                ui::label(kFontBody, size, r, theme::kTeal, app.modsNote);
                return;
            }
            std::string sub = app.mods.isObject() ? trf("{0} of {1} on", {std::to_string(on), std::to_string(total)}) : tr("Reading the mods...");
            if (waiting)
                sub += "  \xC2\xB7  " + trf("{0} waiting in the inbox", {std::to_string(waiting)});
            const std::string amber = app.gameRunning ? tr("The game is running. Changes apply the next time it starts.")
                                      : changed > 0   ? trn("{0} change applies at the next start", "{0} changes apply at the next start", changed)
                                                      : std::string();
            const float sw = std::min(measure(kFontBody, size, sub), r.w);
            ui::label(kFontBody, size, {r.x, r.y, sw + px(1), r.h}, theme::kDim, sub);
            if (!amber.empty() && r.w - sw > px(80))
                ui::label(kFontBody, size, {r.x + sw, r.y, r.w - sw, r.h}, theme::kAmber, "  \xC2\xB7  " + amber);
        }

        // "My mods | Catalogue" (a phone: and "Profile"), "Add mod" and the three dots: one row when there is room, else two.
        // Under it whichever of the two panels is open. The y under it all.
        float topBar(App &app, float x0, float w, float y, int on, int total)
        {
            Page &pg = g_page;
            const bool idle = app.takes() || demo();
            const bool phone = theme::touchFirst || launcher::caps().touchFirst;
            const float bh = px(theme::minTap()), gap = px(8);
            std::vector<std::string> tabs = {total > 0 ? tr("My mods") + " " + std::to_string(total) : tr("My mods")};
            std::vector<Section> places = {Section::All};
            if (core::kGame.modCatalogue)
                tabs.push_back(tr("Catalogue")), places.push_back(Section::Catalogue);
            if (phone || layout.window.w < px(660))
                tabs.push_back(tr("Profile")), places.push_back(Section::Profiles);
            const std::string add = tr("Add mod");
            const float addW = ui::buttonWidth(add, theme::icon::kOpenFile) + px(8), tabsW = px(130) * float(tabs.size());
            const bool oneRow = w >= tabsW + gap * 3 + addW + bh;
            const auto open = std::find(places.begin(), places.end(), pg.section);
            int at = open == places.end() ? 0 : int(open - places.begin());
            if (ui::segmented("#mods-tabs", {x0, y, oneRow ? tabsW : w, bh}, tabs, at))
            {
                pg.section = places[size_t(at)];
                pg.filtersOpen = pg.addOpen = pg.moreOpen = false;
            }
            if (!oneRow)
                y += bh + gap;
            const Rect more{x0 + w - bh, y, bh, bh};
            const Rect addR = oneRow ? Rect{more.x - gap - addW, y, addW, bh} : Rect{x0, y, w - bh - gap, bh};
            if (ui::button(add, addR, ButtonStyle::Primary, theme::icon::kOpenFile, idle))
                pg.addOpen = !pg.addOpen, pg.moreOpen = false;
            outline(more, theme::ink(0.12f), ui::hairline(), px(10));
            if (ui::iconButton("#mods-more", theme::icon::kMore, more, tr("More"), true, px(18)))
                pg.moreOpen = !pg.moreOpen, pg.addOpen = false;
            y += bh + gap;
            if (core::kGame.modsNote)
                y += ui::paragraph(kFontBody, px(theme::smallText()), {x0, y, w, 0}, theme::kDim, tr(core::kGame.modsNote), 1.3f) + gap;
            if (!pg.addOpen && !pg.moreOpen)
                return y;

            struct Item
            {
                std::string name;
                char32_t icon;
                bool enabled;
                int what;
            };
            std::vector<Item> items;
            if (pg.addOpen)
                items = {{tr("Install files..."), theme::icon::kOpenFile, idle, 0}, {tr("Install a folder..."), theme::icon::kFolder, idle, 1}};
            else
            {
                items = {{tr("Enable all"), theme::icon::kCheck, idle && on < total, 2},
                         {tr("Disable all"), theme::icon::kCancel, idle && on > 0, 3},
                         {tr("Refresh"), theme::icon::kRefresh, idle, 4},
                         {tr("Mods guide"), theme::icon::kHelp, true, 6}};
                if (launcher::caps().hasModsPage) // boot logs are shared by games with mods
                    items.insert(items.end() - 1, {tr("Boot log"), theme::icon::kDocument, true, 5});
                if (launcher::caps().hasFileManager)
                {
                    items.push_back({tr("Mods folder"), theme::icon::kFolder, true, 7});
                    items.push_back({tr("Inbox folder"), theme::icon::kDownload, true, 8});
                }
            }
            float x = x0;
            int picked = -1;
            ui::pushId("#mods-menu");
            for (const Item &it : items)
            {
                const float bw = ui::buttonWidth(it.name, it.icon);
                if (x > x0 && x + bw > x0 + w)
                    x = x0, y += bh + gap;
                if (ui::button(it.name, {x, y, bw, bh}, ButtonStyle::Secondary, it.icon, it.enabled))
                    picked = it.what;
                x += bw + gap;
            }
            ui::popId();
            y += bh + gap;
            if (pg.moreOpen) // what to expect from PC mods
                y += ui::paragraph(kFontBody, px(theme::smallText()), {x0, y, w, 0}, theme::kFaint,
                                   tr("Experimental. PC plugins (.asi, .dll) don't run."), 1.3f) + gap;
            if (picked >= 0)
                pg.addOpen = pg.moreOpen = false;
            if (picked == 0)
                chooseModFile();
            else if (picked == 1)
                chooseModFolder();
            else if (picked == 2)
                app.startModsCommand({"enable-all"}, tr("Turning every mod on"));
            else if (picked == 3)
                app.startModsCommand({"disable-all"}, tr("Turning every mod off"));
            else if (picked == 4)
            {
                shell.modsAsked = false; // the list again, from the folders
                launcher::modcat::forget();
                pg.logsRead = false;
            }
            else if (picked == 5)
                pg.section = Section::Log, pg.logsRead = false;
            else if (picked == 6)
                openHelp(core::kGame.modsGuide);
            else if (picked == 7)
                openFolderCreated(app.modsFolder());
            else if (picked == 8)
                openFolderCreated(app.modsFolder() / "_install");
            return y;
        }

        // zips waiting: one line and its button (the inbox page has the list). The y under it.
        float waitingBar(App &app, float x0, float w, float y)
        {
            const int waiting = int(app.mods["inbox"].size());
            int notInstalled = 0;
            for (size_t i = 0; i < app.mods["inbox"].size(); ++i)
                notInstalled += !app.mods["inbox"][i]["error"].str().empty();
            if (!waiting && !notInstalled)
                return y;
            const Rect bar{x0, y, w, px(56)};
            const Color tone = notInstalled ? theme::kAmber : theme::kTeal;
            rect(bar, withAlpha(tone, 0.08f), px(12));
            if (ui::interact(ui::id("#inbox-bar"), bar, false).clicked)
                g_page.section = Section::Inbox; // the files waiting, one by one
            drawIcon(kFontIcons, px(17), bar.x + px(22), bar.cy(), tone, notInstalled ? theme::icon::kWarning : theme::icon::kDownload);
            const std::string label = notInstalled ? tr("Show") : tr("Install all");
            const float bw = ui::buttonWidth(label) + px(8);
            ui::label(kFontBody, px(theme::smallText()), {bar.x + px(42), bar.y, bar.w - px(42) - bw - px(12), bar.h}, theme::kText,
                      notInstalled ? trf("{0} not installed", {std::to_string(notInstalled)}) : trf("{0} waiting in the inbox", {std::to_string(waiting)}));
            if (ui::button(label, {bar.right() - bw - px(4), bar.y + px(4), bw, px(48)}, ButtonStyle::Secondary, 0, app.takes() || demo()))
            {
                if (notInstalled)
                    g_page.section = Section::Inbox;
                else
                    app.startModsCommand({"install-inbox"}, tr("Installing the inbox"));
            }
            return y + bar.h + px(10);
        }

        // the search and the filter button on one row, then the open panel or the filters in use. The y under it.
        float searchRow(const Json &list, float x0, float w, float y, int cleo, int conflicts, Rect &field)
        {
            Page &pg = g_page;
            field = {x0, y, w - px(theme::minTap() + 8), px(theme::minTap())};
            searchBox(field, pg.search, pg.searchFocus);
            filterButton("#mods-filter", {x0 + w - px(theme::minTap()), y, px(theme::minTap()), px(theme::minTap())}, activeFilters(), pg.filtersOpen);
            y += px(theme::minTap() + 10);
            if (pg.filtersOpen)
                return filterPanel(list, x0, w, y, cleo, conflicts);
            if (activeFilters() > 0)
            { // the filters in use, in words, and one tap to clear them
                const std::string clear = tr("Clear");
                const float cw = ui::buttonWidth(clear, theme::icon::kCancel);
                ui::label(kFontSemibold, px(theme::smallText()), {x0 + px(4), y, w - cw - px(12), px(theme::minTap())}, theme::kPink, filterSummary());
                if (ui::button(clear, {x0 + w - cw, y, cw, px(theme::minTap())}, ButtonStyle::Ghost, theme::icon::kCancel))
                    clearFilters();
                y += px(theme::minTap() + 6);
            }
            return y;
        }

        void touchPage(App &app, Rect r)
        {
            Page &pg = g_page;
            const Json &list = app.mods["mods"];
            int on = 0, conflicts = 0, cleo = 0;
            for (size_t i = 0; i < list.size(); ++i)
            {
                on += list[i]["enabled"].boolean();
                conflicts += list[i]["conflicts"].size() > 0;
                cleo += isCleo(list[i]);
            }
            const int total = int(list.size()), waiting = int(app.mods["inbox"].size());

            // a page of its own, edge to edge, as the sheets are
            // (a narrow desktop window keeps its title bar: the page starts under it)
            const float pageTop = theme::touchFirst ? layout.window.y : r.y;
            rect({layout.window.x, pageTop, layout.window.w, r.bottom() - pageTop}, theme::kBase);
            const float pad = px(20);
            // an install: its card on top, outside the scroll (seen wherever the list was); the page goes on under it
            trackInstall(app);
            if (g_install.active)
            {
                const float cw = std::min(r.w - 2 * pad, px(720));
                const float h = installCard(app, r.cx() - cw * 0.5f, r.y + px(10), cw);
                r.y += h;
                r.h -= h;
            }
            const bool listy = listSection(pg.section);
            // wide (a tablet, the inside of a fold, a phone on its side): the list and the chosen mod's details side by side
            // (a mod's page open in one column stays open for when the window is narrow again: turned back, folded)
            const bool twoPane = listy && r.w >= px(680);
            float w = std::min(r.w - 2 * pad, px(720));
            float x0 = r.cx() - w * 0.5f;
            Rect scrollR = r, detailR;
            if (twoPane)
            {
                w = std::clamp(r.w * 0.46f, px(330), px(480));
                x0 = r.x + pad;
                scrollR = {r.x, r.y, x0 + w + px(8) - r.x, r.h};
                detailR = {scrollR.right() + px(8), r.y + px(10), r.right() - pad - scrollR.right() - px(8), r.h - px(20)};
            }
            const Json *picked = pg.touchDetail && !twoPane && !pg.selected.empty() ? find(list, pg.selected) : nullptr;
            if (pg.touchDetail && !twoPane && !picked)
                pg.touchDetail = false;

            // ---- a mod's details: a page of its own, back returns to the list where it was ----------------------------------
            if (picked)
            {
                const ui::Id scroll = ui::id("#mods-touch-detail");
                ui::beginScroll(scroll, r);
                float y = r.y + px(10);
                if (ui::iconButton("#mods-back", theme::icon::kBack, {x0 - px(10), y - px(2), px(theme::minTap()), px(theme::minTap())},
                                   tr("Mods"), true, px(18)))
                {
                    pg.touchDetail = false;
                    pg.flash = pg.selected; // the row lights up for a moment, in view
                    pg.flashUntil = ui::state.wall + 1.4;
                    pg.revealPending = true;
                }
                ui::label(kFontSemibold, px(theme::kHeading), {x0 + px(46), y, w - px(46) - px(kSwitchW + 8), px(theme::minTap() - 4)}, theme::kText, tr("Mods"));
                bool value = (*picked)["enabled"].boolean();
                if (ui::toggle("#detail-on", {x0 + w - px(kSwitchW), y - px(2), px(kSwitchW), px(48)}, value, app.takes()))
                    app.startModsCommand({value ? "enable" : "disable", (*picked)["name"].str()},
                                         value ? trf("Turning on {0}", {titleOf(*picked)}) : trf("Turning off {0}", {titleOf(*picked)}));
                y += px(theme::minTap() + 4);
                if (app.modsBusy() || !app.modsNote.empty() || !app.modsError.empty())
                {
                    if (!app.modsError.empty())
                        y += ui::paragraph(kFontBody, px(theme::smallText()), {x0, y, w, 0}, theme::kRed, app.modsError) + px(6);
                    else
                    {
                        statusLine(app, {x0, y, w, px(22)}, on, total, waiting, 0);
                        y += px(28);
                    }
                }
                const float end = details(app, {x0, y, w, 0}, list, *picked, false);
                ui::endScroll(scroll, end + px(24));
                modprof::drawEditSheet(app, r);
                return;
            }

            // Mod packs: a page of its own with its own scroll (the title row here, the cards under it)
            if (pg.section == Section::Catalogue)
            {
                float y = r.y + px(10);
                y = topBar(app, x0, w, y, on, total);
                y += installBar(app, x0, y, w);
                modpacks::draw(app, {x0, y, w, r.bottom() - y}); // the same edges as the top bar
                return;
            }

            // the list's place is kept per filter: back from a mod, a filter tried and undone, a switch, a new list all land where
            // the player was (ui::keepScroll); the search is not part of the key (its results are short)
            const ui::Id scroll = ui::id("#mods-touch", int(pg.section) * 1000 + (pg.category + 1) * 10 + pg.type);
            ui::keepScroll(scroll);
            ui::beginScroll(scroll, scrollR);
            float y = r.y + px(10);

            // ---- the pages under the list: the inbox, the boot logs, the profiles -------------------------------------------------
            if (!listy)
            {
                if (pg.section == Section::Profiles)
                    y = topBar(app, x0, w, y, on, total);
                else
                    y = subHeader(x0, w, y, pg.section == Section::Inbox ? tr("Inbox") : tr("Boot log"));
                if (pg.section == Section::Inbox)
                {
                    const bool idle = app.takes() || demo();
                    if (ui::button(tr("Install all"), {x0, y, w, px(theme::minTap())}, ButtonStyle::Primary, theme::icon::kDownload, idle && waiting > 0))
                        app.startModsCommand({"install-inbox"}, tr("Installing the inbox"));
                    y += px(theme::minTap() + 8);
                    y += installBar(app, x0, y, w);
                    statusLine(app, {x0, y, w, px(22)}, on, total, waiting, changes(list));
                    y += px(32);
                    Rect bottom{x0, y, w, 0};
                    inboxSection(app, {x0, y, w, 0}, bottom);
                    y = bottom.y;
                }
                else if (pg.section == Section::Log)
                    y = touchLogs(app, x0, w, y);
                else
                    y = modprof::profileBar(app, {x0, y, w, 0}) + px(10);
                ui::endScroll(scroll, y + px(24));
                modprof::drawEditSheet(app, r);
                return;
            }

            // ---- the top, one status line, what waits, the search ---------------------------------------------------------------
            y = topBar(app, x0, w, y, on, total);
            statusLine(app, {x0, y, w, px(22)}, on, total, 0, changes(list));
            y += px(30);
            if (!app.modsError.empty() && !app.modsBusy() && !g_install.active)
                y += ui::paragraph(kFontBody, px(theme::smallText()), {x0, y, w, 0}, theme::kRed, app.modsError) + px(8);
            y += installBar(app, x0, y, w);
            y = waitingBar(app, x0, w, y);
            {
                const bool wasFocus = pg.searchFocus;
                Rect field;
                y = searchRow(list, x0, w, y, cleo, conflicts, field);
                if (pg.searchFocus && (!wasFocus || layout.keyboard > px(1)))
                    pg.revealFrames = 40; // the keyboard comes up over a few frames: keep the field in view until it has
                if (pg.revealFrames > 0 && pg.searchFocus)
                {
                    --pg.revealFrames;
                    ui::scrollIntoView(scroll, field.y, field.bottom());
                }
            }

            // ---- the list ------------------------------------------------------------------------------------------------------------------
            if (pg.section == Section::All && pg.search.empty()) // [bully] content of the game's own, managed like a mod (model/game_part.h)
                if (const float own = launcher::gamePart().drawModsList(app, {x0, y, w, 0}); own > 0)
                    y += own + px(8);
            const std::vector<const Json *> rows = visible(list);
            Reveal reveal;
            if (!app.mods.isObject())
            {
                ui::label(kFontBody, px(theme::bodyText()), {x0 + px(6), y, w, px(24)}, theme::kFaint, tr("Reading..."));
                y += px(30);
            }
            else if (rows.empty())
            {
                const std::string &why = total == 0 ? (theme::touchFirst ? tr("No mods yet. Press Add mod and choose a .zip.")
                                                                       : tr("No mods yet. Drop a .zip / .7z / .rar here or press Add mod."))
                                         : pg.section == Section::Conflicts ? tr("No conflicts. None of your mods replace the same file.")
                                         : pg.section == Section::Cleo ? tr("No script mods.")
                                                                       : tr("No mod matches your search.");
                y += ui::paragraph(kFontBody, px(theme::bodyText()), {x0 + px(6), y + px(6), w - px(12), 0}, theme::kFaint, why) + px(12);
            }
            else
            {
                if (twoPane && (pg.selected.empty() || !find(list, pg.selected)))
                    pg.selected = (*rows[0])["name"].str();
                const bool detailWas = pg.touchDetail;
                y = touchRows(app, x0, w, y, list, rows, twoPane, reveal);
                if (twoPane)
                    pg.touchDetail = detailWas; // side by side a tap only selects (the details are beside the list)
            }
            if (pg.revealPending && reveal.top >= 0)
                ui::scrollIntoView(scroll, reveal.top, reveal.bottom); // the mod come back from, in view (it normally is: the place was kept)
            pg.revealPending = false;
            ui::endScroll(scroll, y + px(24));

            if (twoPane)
            {
                const Json *sel = pg.selected.empty() ? nullptr : find(list, pg.selected);
                if (sel)
                    details(app, detailR, list, *sel);
                else
                {
                    ui::card(detailR);
                    ui::paragraph(kFontBody, px(theme::bodyText()), {detailR.x + px(20), detailR.y + px(20), detailR.w - px(40), 0}, theme::kFaint,
                                  tr("Tap a mod to see what it changes."));
                }
            }
            modprof::drawEditSheet(app, r);
        }
    }

    namespace
    {
        // A cheap fingerprint of what sits in the mods folder and its inbox (names and times of the entries, one level): a mod
        // dropped in or taken out while the launcher is open changes it, and the list is read again.
        size_t modsFolderStamp(const std::filesystem::path &mods)
        {
            size_t h = 1469598103934665603ull;
            auto mix = [&h](size_t v) { h = (h ^ v) * 1099511628211ull; };
            for (const std::filesystem::path &dir : {mods, mods / "_install"})
            {
                std::error_code ec;
                for (std::filesystem::directory_iterator it(dir, std::filesystem::directory_options::skip_permission_denied, ec), end; !ec && it != end;
                     it.increment(ec))
                {
                    const std::string name = sa_util::u8(it->path().filename());
                    if (name == ".DS_Store" || name == ".cache")
                        continue;
                    mix(std::hash<std::string>{}(name));
                    std::error_code te;
                    mix(size_t(it->last_write_time(te).time_since_epoch().count()));
                }
            }
            return h;
        }
    }

    void drawModsPage(Rect r)
    {
        App &app = *shell.app;
        if (launcher::gamePart().drawMods(app, r)) // a game whose mods work in its own way
            return;
        Page &pg = g_page;
        modprof::syncPage(app);
        if (demo() && !app.mods.isObject())
            app.mods = Json::parse(demoMods());
        if (shell.options.demo == "mods-password" && !app.modsPass.active && app.modsPass.name.empty())
        { // the picture of the password box (the hint is what an archive's comment offered)
            app.modsPass.active = true;
            app.modsPass.name = "snow-conversion.zip";
            app.modsPass.hint = "libertycity";
            app.modsPass.text = "libertycity";
        }
        if (!shell.modsAsked && !app.busy() && !demo())
        {
            shell.modsAsked = true;
            app.startModsList();
            pg.logsRead = false;
        }
        // a mod added or removed while this page is open: look again (every 2 s, when nothing else is running)
        if (!demo() && !app.busy())
        {
            const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
            if (now - pg.pollAt >= 2.0)
            {
                pg.pollAt = now;
                const size_t stamp = modsFolderStamp(app.modsFolder());
                if (pg.folderStamp != 0 && stamp != pg.folderStamp)
                    shell.modsAsked = false;
                pg.folderStamp = stamp;
            }
        }
        const Json &list = app.mods["mods"];
        // the switches as the game last started with (changes apply at its next start)
        if (app.gameRunning != pg.wasRunning || (!pg.baselineSet && app.mods.isObject()))
        {
            if (app.mods.isObject())
            {
                pg.baseline.clear();
                for (size_t i = 0; i < list.size(); ++i)
                    pg.baseline[list[i]["name"].str()] = list[i]["enabled"].boolean();
                pg.baselineSet = true;
            }
            if (app.gameRunning != pg.wasRunning)
                pg.logsRead = false; // a new boot log
            pg.wasRunning = app.gameRunning;
        }

        // a phone, or a desktop window too narrow for the sidebar, the list and its details side by side: one column
        if (theme::touchFirst || r.w < px(660))
        {
            touchPage(app, r);
            return;
        }
        if (pg.section == Section::Profiles)
            pg.section = Section::All; // the desktop has the profile bar above its list
        const float pad = px(26);
        const Rect page{r.x + pad, r.y + px(10), r.w - pad * 2, r.h - px(10) - px(20)};
        int on = 0, conflicts = 0, cleo = 0;
        for (size_t i = 0; i < list.size(); ++i)
        {
            on += list[i]["enabled"].boolean();
            conflicts += list[i]["conflicts"].size() > 0;
            cleo += isCleo(list[i]);
        }
        const int total = int(list.size()), waiting = int(app.mods["inbox"].size());

        // ---- header: title, the counts, Play ---------------------------------------------------------------------------
        ui::label(kFontSemibold, px(theme::kTitle - 4), {page.x, page.y, px(300), px(40)}, theme::kText, tr("Mods"));
        std::string sub = app.mods.isObject() ? trf("{0} of {1} on", {std::to_string(on), std::to_string(total)}) : tr("Reading the mods...");
        if (waiting)
            sub += "  \xC2\xB7  " + trf("{0} waiting in the inbox", {std::to_string(waiting)});
        // up to the Play button, never under it
        const float subW = std::min(px(500), page.right() - (page.x + px(100)));
        ui::label(kFontBody, px(theme::smallText()), {page.x + px(100), page.y + px(14), std::max(0.0f, subW), px(22)}, theme::kDim, sub);
        {
            const int n = changes(list);
            std::string line = app.gameRunning ? tr("The game is running. Changes apply the next time it starts.") : "";
            if (!app.gameRunning && n > 0)
                line = trn("{0} change applies at the next start", "{0} changes apply at the next start", n);
            if (!line.empty())
                ui::label(kFontBody, px(theme::smallText()), {page.right() - px(480), page.y, px(480), px(42)}, theme::kAmber, line, ui::Align::Right);
        }
        // ---- one column: the top bar, then the list (its details beside it) --------------------------------------------------
        const Rect main{page.x, page.y + px(50), page.w, page.bottom() - page.y - px(50)};
        float y = main.y;
        const bool listy = listSection(pg.section);
        if (pg.section == Section::Inbox || pg.section == Section::Log)
            y = subHeader(main.x, main.w, y, pg.section == Section::Inbox ? tr("Inbox") : tr("Boot log"));
        else
            y = topBar(app, main.x, main.w, y, on, total);
        if (pg.section == Section::Inbox && waiting > 0)
        {
            if (ui::button(tr("Install all"), {main.x, y, ui::buttonWidth(tr("Install all"), theme::icon::kDownload), px(38)}, ButtonStyle::Primary,
                           theme::icon::kDownload, app.takes() || demo()))
                app.startModsCommand({"install-inbox"}, tr("Installing the inbox"));
            y += px(48);
        }
        if (listy)
        {
            y = waitingBar(app, main.x, main.w, y);
            if (modprof::hasProfiles() || g_page.moreOpen) // nobody's profiles: no bar of six buttons; the three dots bring it
                y = modprof::profileBar(app, {main.x, y, main.w, 0});
            Rect field;
            y = searchRow(list, main.x, main.w, y, cleo, conflicts, field);
            y = modprof::categoryBar(main.x, main.w, y); // the player's categories (the phone keeps categoryChips)
        }
        // the task and its message (an install: its card, with the progress and then the result)
        trackInstall(app);
        if (g_install.active)
            y += installCard(app, main.x, y, main.w);
        else if (app.modsBusy() && !app.reading()) // (the launcher reads the list again by itself: the page must not move under a press for that)
        {
            busyLine(main, y, app.task->title + "...");
            y += px(30);
            ui::wakeAt(ui::state.wall + 0.25);
        }
        else if (!app.modsError.empty())
        {
            ui::label(kFontBody, px(theme::smallText()), {main.x, y, main.w, px(22)}, theme::kRed, app.modsError);
            y += px(28);
        }
        else if (!app.modsNote.empty())
        {
            ui::label(kFontBody, px(theme::smallText()), {main.x, y, main.w, px(22)}, theme::kTeal, app.modsNote);
            y += px(28);
        }

        y += installBar(app, main.x, y, main.w);

        // ---- the body ------------------------------------------------------------------------------------------------------------
        const Rect body{main.x, y, main.w, main.bottom() - y};
        if (pg.section == Section::Log)
            logSection(app, body);
        else if (pg.section == Section::Catalogue)
            modpacks::draw(app, body);
        else if (pg.section == Section::Inbox)
        {
            const ui::Id scroll = ui::id("#mods-inbox");
            ui::beginScroll(scroll, body);
            Rect bottom = body;
            inboxSection(app, body, bottom);
            ui::endScroll(scroll, bottom.y);
        }
        else
        {
            const std::vector<const Json *> rows = visible(list);
            const bool wide = body.w > px(500); // down to a small window at the largest interface size
            const float detailW = wide ? std::clamp(body.w * 0.4f, px(220), px(320)) : 0;
            const Rect listR{body.x, body.y, body.w - (wide ? detailW + px(14) : 0), body.h};
            const Json *sel = nullptr;
            if (!pg.selected.empty())
                sel = find(list, pg.selected);
            const std::vector<Pack> packs = packsOf(list);
            auto chosen = std::find_if(packs.begin(), packs.end(), [&key = pg.selectedPack](const Pack &p) { return p.key == key; });
            if (!sel && chosen == packs.end() && !rows.empty() && wide)
            { // the first row: a pack, or a mod
                const std::string key = modPackKey(*rows[0]);
                chosen = std::find_if(packs.begin(), packs.end(), [&key](const Pack &p) { return p.key == key; });
                pg.selectedPack = chosen != packs.end() ? key : std::string();
                if (chosen == packs.end())
                {
                    pg.selected = (*rows[0])["name"].str();
                    sel = rows[0];
                }
            }
            const ui::Id scroll = ui::id("#mods-list", int(pg.section));
            ui::beginScroll(scroll, listR);
            float end = listR.y;
            if (pg.section == Section::All && pg.search.empty()) // [bully] content of the game's own, managed like a mod (model/game_part.h)
                if (const float own = launcher::gamePart().drawModsList(app, {listR.x, end, listR.w, 0}); own > 0)
                    end += own + px(8);
            const Rect rowsR{listR.x, end, listR.w, listR.bottom() - end};
            if (!app.mods.isObject())
            {
                ui::label(kFontBody, px(theme::bodyText()), {rowsR.x + px(6), rowsR.y, rowsR.w, px(24)}, theme::kFaint, tr("Reading..."));
                end += px(30);
            }
            else if (rows.empty())
            {
                const std::string &why = total == 0 ? (launcher::caps().touchFirst ? tr("No mods yet. Press Add mod and choose a .zip.")
                                                           : tr("No mods yet. Drop a .zip / .7z / .rar here or press Add mod."))
                                     : pg.section == Section::Conflicts ? tr("No conflicts. None of your mods replace the same file.")
                                     : pg.section == Section::Cleo ? tr("No script mods.")
                                                                   : tr("No mod matches your search.");
                ui::paragraph(kFontBody, px(theme::bodyText()), {rowsR.x + px(6), rowsR.y + px(6), rowsR.w - px(12), 0}, theme::kFaint, why);
                end += px(80);
            }
            else
                end = listRows(app, rowsR, rows, packs, scroll);
            ui::endScroll(scroll, end + px(10));
            if (wide && chosen != packs.end())
                packDetails(app, {listR.right() + px(14), body.y, detailW, body.h}, *chosen);
            else if (wide && sel)
                details(app, {listR.right() + px(14), body.y, detailW, body.h}, list, *sel);
        }

        dropOverlay({page.x - px(10), r.y, page.w + px(20), r.h});
        modprof::drawEditSheet(app, r);
    }
}
