// The Mods page: a page of its own (the title bar's Mods tab), like a mod manager. A sidebar of sections (all mods, CLEO
// scripts, conflicts, the inbox, the boot logs), a search and a type filter, the list with one switch per mod, the
// details of the selected one (what it replaces, who it conflicts with and who wins, load order) and the boot log of
// each start of the game. Everything it does is tools/mods.py (model/tasks.cpp startModsCommand) or model/modlog.h.
#include "shell.h"
#include "mod_profiles.h"

#include "core/i18n.h"
#include "core/text.h"
#include "model/mod_about.h"
#include "model/mod_category.h"
#include "model/modlog.h"
#include "model/os.h"
#include "model/system.h"
#include "platform/platform.h"
#include "ui/text_field.h"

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

    namespace
    {
        enum class Section
        {
            All,
            Cleo,
            Conflicts,
            Inbox,
            Log,
            Profiles, // the phone's page of the profile bar (the desktop has it above the list)
        };

        struct Page
        {
            Section section = Section::All;
            std::string search;
            bool searchFocus = false;
            int type = 0;                 // 0 all, 1 model, 2 script, 3 data, 4 animation
            int category = -1;            // -1 all, else a gtasa::modmgr::meta::Category (the chips under the search)
            std::string selected;         // a mod's folder name
            std::string confirmRemove;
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
            bool moreOpen = false;        // the ... panel (install, inbox, profiles, boot log, all on / off, refresh)
            std::set<std::string> openPacks; // the packs whose parts are shown (their keys)
            std::string flash;            // the mod come back from: its row lights up for a moment and is kept in view
            double flashUntil = 0;
            bool revealPending = false;
        };
        Page g_page;

        bool demo() { return shell.options.demo == "mods"; }

        const char *kTypes[] = {TR_NOOP("All"), TR_NOOP("Models"), TR_NOOP("Scripts"), TR_NOOP("Data"), TR_NOOP("Anims")};
        const char *kTypeKind[] = {"", "model", "script", "data", "animation"};

        // load order: lower priority first, then the name (case ignored)
        bool loadsFirst(const Json *a, const Json *b)
        {
            const double pa = (*a)["priority"].num(50), pb = (*b)["priority"].num(50);
            return pa != pb ? pa < pb : core::lowerAscii((*a)["name"].str()) < core::lowerAscii((*b)["name"].str());
        }

        // where the mod `name` is among the enabled mods in load order (1-based, 0: not enabled); `count` gets how many
        int loadPosition(const Json &list, const std::string &name, int &count)
        {
            std::vector<const Json *> order;
            for (size_t i = 0; i < list.size(); ++i)
                if (list[i]["enabled"].boolean())
                    order.push_back(&list[i]);
            std::stable_sort(order.begin(), order.end(), loadsFirst);
            count = int(order.size());
            int position = 0;
            for (size_t i = 0; i < order.size(); ++i)
                if ((*order[i])["name"].str() == name)
                    position = int(i) + 1;
            return position;
        }

        bool hasKind(const Json &m, const char *kind)
        {
            for (size_t k = 0; k < m["kinds"].size(); ++k)
                if (m["kinds"][k].str() == kind)
                    return true;
            return false;
        }

        using Cat = launcher::modcat::Category;
        constexpr int kCats = gtasa::modmgr::meta::kCategoryCount;

        // the translated label of a category (the English ones are the shared header's categoryLabel)
        std::string catLabel(Cat c)
        {
            switch (c)
            {
            case Cat::Vehicles: return tr("Vehicles");
            case Cat::Weapons: return tr("Weapons");
            case Cat::Peds: return tr("Peds / Skins");
            case Cat::Maps: return tr("Maps / World");
            case Cat::Audio: return tr("Audio");
            case Cat::Scripts: return tr("Scripts / CLEO");
            case Cat::UI: return tr("UI / Textures");
            default: return tr("Other");
            }
        }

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
                    if (gtasa::modmgr::meta::parseCategory(m["cats"][i].str(), c))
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

        // every category of the mod, the primary first: the details' line
        std::string catLong(const Json &m)
        {
            std::string t;
            for (Cat c : catsOf(m))
                t += (t.empty() ? "" : ", ") + catLabel(c);
            return t;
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

        void sidebarItem(Rect r, const std::string &name, char32_t icon, int count, bool selected, bool warn, std::function<void()> click)
        {
            const ui::Interaction in = ui::interact(ui::id(name), r);
            if (selected)
                rect(r, withAlpha(theme::kPink, 0.14f), px(10));
            else if (in.hovered)
                rect(r, theme::ink(0.05f), px(10));
            drawIcon(kFontIcons, px(17), r.x + px(22), r.cy(), selected ? theme::kPink : theme::kDim, icon);
            ui::label(selected ? kFontSemibold : kFontBody, px(theme::bodyText()), {r.x + px(44), r.y, r.w - px(90), r.h},
                      selected ? theme::kText : theme::kDim, name);
            if (count > 0)
            {
                const std::string t = std::to_string(count);
                const float w = std::max(px(24), ui::pillWidth(t));
                ui::pill({r.right() - w - px(10), r.cy() - px(10), w, px(20)}, t, warn ? theme::kAmber : theme::kFaint);
            }
            if (in.clicked)
                click();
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

        // load order: lower priority is applied first, the higher one wins (a tie: the later name)
        bool wins(const Json &a, const Json &b)
        {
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

        std::string demoMods()
        {
            return R"({"result":"ok","command":"list","root":"~/Library/Application Support/GTASARecomp/SA/mods","exists":true,
"mods":[
{"name":"Franklin","title":"Franklin skin","cats":["peds","other"],"enabled":true,"kinds":["model"],"files":6,"size":8421000,"unsupported":0,"author":"Rockstar fan","version":"2.1","description":"Replaces CJ with Franklin: the model, the textures and his hands for the first person view.","priority":50,"wants_script":false,"conflicts":["FirstPerson"],"conflict_files":2,"allowed":""},
{"name":"FirstPerson","cats":["scripts","peds"],"title":"First person view","enabled":true,"kinds":["model","script"],"files":14,"size":1390000,"unsupported":0,"author":"Junior_Djjr","version":"1.6","description":"A first person camera with the car and on-foot views.","priority":50,"wants_script":true,"conflicts":["Franklin"],"conflict_files":2,"allowed":""},
{"name":"HD Roads","cats":["maps"],"title":"HD road textures","enabled":true,"kinds":["model"],"files":3,"size":52000000,"unsupported":0,"author":"Paulo","version":"3.0","description":"Sharper roads in every city.","priority":40,"wants_script":false,"conflicts":[],"conflict_files":0,"allowed":""},
{"name":"Handling Pack","cats":["vehicles"],"title":"Realistic handling","pack":"Vehicle Pack","enabled":true,"kinds":["data"],"files":2,"size":24000,"unsupported":0,"author":"","version":"","description":"","priority":60,"wants_script":false,"conflicts":[],"conflict_files":0,"allowed":""},
{"name":"CJ Dance","cats":["peds"],"title":"CJ dance","enabled":false,"kinds":["animation"],"files":1,"size":310000,"unsupported":0,"author":"Kai","version":"1.0","description":"New idle animations.","priority":50,"wants_script":false,"conflicts":[],"conflict_files":0,"allowed":""},
{"name":"Speedometer","cats":["scripts","ui"],"title":"Speedometer","enabled":true,"kinds":["script"],"files":2,"size":18000,"unsupported":1,"author":"Seemann","version":"0.9","description":"A speed readout.","priority":50,"wants_script":true,"conflicts":[],"conflict_files":0,"allowed":"allowed"},
{"name":"AH 64D","cats":["vehicles"],"title":"AH-64D Apache","pack":"Vehicle Pack","enabled":false,"kinds":["model"],"files":9,"size":11000000,"unsupported":2,"author":"Miko","version":"1.0","description":"A helicopter.","priority":50,"wants_script":false,"conflicts":[],"conflict_files":0,"allowed":""},
{"name":"Gun Pack","cats":["weapons"],"title":"Realistic guns","enabled":true,"kinds":["model","data"],"files":12,"size":6400000,"unsupported":0,"author":"Mara","version":"1.2","description":"New models for the pistols and rifles.","priority":50,"wants_script":false,"conflicts":[],"conflict_files":0,"allowed":""},
{"name":"Radio Mix","cats":["audio"],"title":"Radio mix","enabled":true,"kinds":[],"files":8,"size":42000000,"unsupported":0,"author":"Dj Nova","version":"1.0","description":"Extra tracks for the radio.","priority":50,"wants_script":false,"conflicts":[],"conflict_files":0,"allowed":""}],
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

        struct Badge
        {
            std::string text; // translated
            Color c;
            float w;          // its width: the text's (cut only when wider than the whole row)
        };

        std::vector<Badge> badgeList(const Json &m)
        {
            std::vector<Badge> bs;
            auto add = [&bs](const char *t, Color c) { // t: TR_NOOP, translated here
                bs.push_back({tr(t), c, ui::pillWidth(tr(t)) + px(4)});
            };
            if (m["conflicts"].size())
                add(TR_NOOP("CONFLICT"), theme::kAmber);
            if (m["wants_script"].boolean() && m["allowed"].str().empty())
                add(TR_NOOP("NEEDS SCRIPT ACCESS"), theme::kAmber);
            if (m["unsupported"].num() > 0)
                add(TR_NOOP("NOT SUPPORTED"), theme::kRed);
            if (!m["enabled"].boolean())
                add(TR_NOOP("OFF"), theme::kFaint);
            if (const std::string c = modprof::categoryChip(m["name"].str()); !c.empty())
                bs.push_back({c, theme::kTeal, ui::pillWidth(c) + px(4)}); // the player's category (or the index's)
            return bs;
        }

        float listRows(App &app, Rect view, const std::vector<const Json *> &rows, const std::set<std::string> &wasOn)
        {
            float y = view.y;
            int index = 0;
            for (const Json *mp : rows)
            {
                const Json &m = *mp;
                const std::string name = m["name"].str();
                const bool on = m["enabled"].boolean();
                const std::string title = titleOf(m);
                const std::string desc = rowDescription(m);
                const float textLeft = px(106), textW = view.w - textLeft - px(12);
                const float titleH = ui::paragraphHeight(kFontSemibold, px(theme::bodyText()), textW, title, 1.25f);
                std::vector<Badge> bs = badgeList(m);
                std::vector<float> widths;
                for (const Badge &b : bs)
                    widths.push_back(std::min(b.w, textW));
                const float badgeH = bs.empty() ? 0.0f : flowRects(widths, 0, 0, textW, px(18), nullptr);
                const float descH = desc.empty() ? 0.0f : ui::paragraphHeight(kFontBody, px(theme::smallText()), textW, desc, 1.3f);
                const float h = px(7) + titleH + px(17) + (bs.empty() ? 0.0f : px(4) + badgeH) + (desc.empty() ? 0.0f : px(2) + descH) + px(7);
                const Rect item{view.x, y, view.w, std::max(px(48), h)};
                ui::pushId(5000 + index);
                const bool selected = g_page.selected == name;
                const ui::Interaction in = ui::interact(ui::id("#row"), item);
                rect(item, selected ? withAlpha(theme::kPink, 0.12f) : theme::ink(in.hovered ? 0.05f : 0.025f), px(10));
                if (selected)
                    rect({item.x, item.y + px(8), px(3), item.h - px(16)}, theme::kPink, px(2));
                if (in.clicked)
                {
                    g_page.selected = name;
                    g_page.confirmRemove.clear();
                }
                bool value = on;
                if (ui::toggle("#on", {item.x + px(10), item.y + px(10), px(44), px(28)}, value, !app.busy()))
                    app.startModsCommand({value ? "enable" : "disable", name}, value ? trf("Turning on {0}", {title}) : trf("Turning off {0}", {title}));
                tile({item.x + px(62), item.y + px(7), px(34), px(34)}, m, on);
                const float tx = item.x + textLeft;
                float ty = item.y + px(7);
                ty += ui::paragraph(kFontSemibold, px(theme::bodyText()), {tx, ty, textW, 0}, on ? theme::kText : theme::kDim, title, 1.25f);
                std::string sub;
                if (!m["author"].str().empty())
                    sub += m["author"].str() + "  \xC2\xB7  ";
                if (!m["version"].str().empty())
                    sub += "v" + m["version"].str() + "  \xC2\xB7  ";
                sub += (m["files"].num() > 0 ? catShort(m) : kindsText(m)) + "  \xC2\xB7  " + core::sizeText(m["size"].num());
                ui::label(kFontBody, px(theme::smallText()), {tx, ty, textW, px(17)}, theme::kFaint, sub);
                ty += px(17);
                if (!bs.empty())
                {
                    std::vector<Rect> at;
                    flowRects(widths, tx, ty + px(4), textW, px(18), &at);
                    for (size_t i = 0; i < bs.size(); ++i)
                        ui::pill(at[i], bs[i].text, bs[i].c);
                    ty += px(4) + badgeH;
                }
                if (!desc.empty())
                    ui::paragraph(kFontBody, px(theme::smallText()), {tx, ty + px(2), textW, 0}, theme::kDim, desc, 1.3f);
                ui::popId();
                y += item.h + px(4);
                ++index;
            }
            (void)wasOn;
            return y;
        }

        void pair(Rect r, float &y, const std::string &name, const std::string &value, Color c = 0)
        {
            ui::label(kFontBody, px(theme::smallText()), {r.x, y, px(100), px(20)}, theme::kFaint, name);
            const float h = ui::paragraph(kFontBody, px(theme::smallText()), {r.x + px(104), y + px(1), r.w - px(104), 0}, c ? c : theme::kText, value, 1.35f);
            y += std::max(px(20), h + px(2));
        }

        // `card`: on the desktop the details sit in a card of the list's height; on a phone they are the page, and the
        // end of the content is what the page scrolls to
        float details(App &app, Rect r, const Json &list, const Json &m, int position, int total, bool card = true)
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
                // where the text came from: the installer wrote it from the readme or from what the mod changes, or the player did
                std::string from;
                if (about.descEdited)
                    from = tr("Edited by you");
                else if (about.source.rfind("readme ", 0) == 0)
                    from = trf("From the readme: {0}", {about.source.substr(7)});
                else if (about.source == "summary")
                    from = tr("Written from what the mod changes");
                if (!from.empty())
                    y += ui::paragraph(kFontBody, px(12), {in.x, y, in.w, 0}, theme::kFaint, from);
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
            Rect cursor{in.x, y, in.w, 0};
            pair(cursor, y, tr("Category"), catLong(m));
            pair(cursor, y, tr("Contents"), kindsText(m));
            pair(cursor, y, tr("Files"), trn("{0} file", "{0} files", long(m["files"].num())) + ", " + core::sizeText(m["size"].num()));
            pair(cursor, y, tr("Folder"), m["name"].str());
            y = modprof::detailRows(app, cursor, y, m["name"].str(), true); // the edit sheet on a phone too (touchPage draws it)
            if (m["unsupported"].num() > 0)
                pair(cursor, y, tr("Not supported"), trn("{0} file: PC plug-ins can't run", "{0} files: PC plug-ins can't run", long(m["unsupported"].num())), theme::kRed);
            if (m["wants_script"].boolean())
            {
                const bool allowed = !m["allowed"].str().empty();
                pair(cursor, y, tr("Script access"), allowed ? tr("Allowed") : tr("Requested: the game asks you when it starts"), allowed ? theme::kTeal : theme::kAmber);
                // [launcher] the same [allow] line the game's mod manager writes (A on the mod), without starting the game
                const std::string al = allowed ? tr("Revoke script access") : tr("Allow script access");
                if (ui::button(al, {in.x, y + px(2), in.w, px(theme::tap(34))}, allowed ? ButtonStyle::Ghost : ButtonStyle::Secondary, 0, !app.busy()))
                    app.startModsCommand({allowed ? "revoke" : "allow", m["name"].str()},
                                         allowed ? trf("Revoking script access for {0}", {titleOf(m)}) : trf("Allowing script access for {0}", {titleOf(m)}));
                ui::tooltip(ui::id(al), {in.x, y + px(2), in.w, px(34)}, tr("The same as pressing A on the mod in the game's mod manager. Applies at the next start."));
                y += px(theme::tap(34) + 8);
            }
            y += px(6);
            // conflicts
            ui::label(kFontSemibold, px(theme::smallText()), {in.x, y, in.w, px(20)}, theme::kText, tr("Conflicts"));
            y += px(24);
            if (!m["conflicts"].size())
            {
                y += std::max(px(20), ui::paragraph(kFontBody, px(theme::smallText()), {in.x, y, in.w, 0}, theme::kFaint,
                                                    tr("Replaces nothing another mod replaces"), 1.3f)) + px(4);
            }
            for (size_t i = 0; i < m["conflicts"].size(); ++i)
            {
                const Json *o = find(list, m["conflicts"][i].str());
                if (!o)
                    continue;
                const bool win = wins(m, *o);
                const float h = ui::paragraph(kFontBody, px(theme::smallText()), {in.x, y + px(1), in.w - px(70), 0}, theme::kText, titleOf(*o), 1.35f);
                ui::pill({in.right() - px(64), y, px(64), px(18)}, win ? tr("WINS") : tr("LOSES"), win ? theme::kTeal : theme::kAmber);
                y += std::max(px(22), h + px(4));
            }
            if (m["conflicts"].size())
            {
                y += ui::paragraph(kFontBody, px(12), {in.x, y, in.w, 0}, theme::kFaint,
                                   trn("Both have {0} of the same file names. Higher priority wins.",
                                       "Both have {0} of the same file names. Higher priority wins.",
                                       long(m["conflict_files"].num())));
                y += px(6);
            }
            y += px(6);
            // load order
            ui::label(kFontSemibold, px(theme::smallText()), {in.x, y, in.w, px(20)}, theme::kText, tr("Load order"));
            y += px(24);
            ui::label(kFontBody, px(theme::smallText()), {in.x, y, in.w, px(22)}, theme::kDim,
                      position > 0 ? trf("Priority {0}  \xC2\xB7  position {1} of {2}", {std::to_string(int(m["priority"].num(50))), std::to_string(position), std::to_string(total)})
                                   : trf("Priority {0}", {std::to_string(int(m["priority"].num(50)))}));
            y += px(30);
            const std::string name = m["name"].str();
            const float bw = (in.w - px(8)) / 2;
            const std::string earlier = tr("Earlier"), later = tr("Later"); // the tooltips find their button by the same text
            if (ui::button(earlier, {in.x, y, bw, px(theme::tap(34))}, ButtonStyle::Secondary, 0, !app.busy()))
                app.startModsCommand({"earlier", name}, trf("Moving {0}", {titleOf(m)}));
            ui::tooltip(ui::id(earlier), {in.x, y, bw, px(34)}, tr("Loads sooner: the mods after it win over it"));
            if (ui::button(later, {in.x + bw + px(8), y, bw, px(theme::tap(34))}, ButtonStyle::Secondary, 0, !app.busy()))
                app.startModsCommand({"later", name}, trf("Moving {0}", {titleOf(m)}));
            ui::tooltip(ui::id(later), {in.x + bw + px(8), y, bw, px(34)}, tr("Loads later: it wins over the mods before it"));
            y += px(theme::tap(34) + 14);
            // remove
            const bool confirm = g_page.confirmRemove == name;
            const std::string rl = confirm ? tr("Really remove it?") : tr("Remove");
            if (ui::button(rl, {in.x, y, in.w, px(theme::tap(34))}, confirm ? ButtonStyle::Danger : ButtonStyle::Ghost, theme::icon::kCancel, !app.busy()))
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
            const std::string help = trf("Archives put here are installed when the game starts, or press \"{0}\".",
                                         {tr("Install all")});
            const float inboxText = ui::paragraphHeight(kFontBody, px(theme::bodyText()), view.w - px(44), help);
            const float cardH = theme::touchFirst ? std::max(px(150), px(48) + inboxText + px(20)) : px(150);
            ui::card({view.x, y, view.w, cardH});
            ui::label(kFontSemibold, px(theme::kHeading - 2), {view.x + px(22), y + px(16), view.w - px(44), px(26)}, theme::kText, tr("The inbox"));
            y += px(48);
            y += ui::paragraph(kFontBody, px(theme::bodyText()), {view.x + px(22), y, view.w - px(44), 0}, theme::kDim, help);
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
                const auto dot = itemName.rfind('.');
                const std::string itemExt = dot == std::string::npos ? "" : core::lowerAscii(itemName.substr(dot));
                const bool gameOnly = theme::touchFirst && (itemExt == ".7z" || itemExt == ".rar"); // a phone: only the game unpacks these; a computer does it with an installed unpacker
                // a phone: why the game could not install it, or that it may not; both can be removed here
                const std::string error = inbox[i]["error"].str();
                std::string note;
                if (!error.empty())
                    note = (inbox[i]["cannot_unpack"].boolean() ? tr("Not installed: this device can't unpack it.") : trf("Not installed: {0}", {error})) +
                           " " + tr("A .zip always works: unpack it on a computer, repack it as a .zip and add that.");
                else if (theme::touchFirst && gameOnly)
                    note = tr("It may not unpack here. A .zip always works.");
                const bool removable = theme::touchFirst && !note.empty();
                const float noteH = note.empty() ? 0.0f : ui::paragraphHeight(kFontBody, px(theme::smallText()), nameW, note, 1.3f) + px(6);
                const float removeH = removable ? px(theme::minTap() + 8) : 0.0f;
                const Rect item{view.x, y, view.w, nameH + px(28) + noteH + removeH};
                rect(item, theme::ink(0.03f), px(10));
                drawIcon(kFontIcons, px(17), item.x + px(28), item.cy(), theme::kDim, theme::icon::kDownload);
                ui::paragraph(kFontSemibold, px(theme::bodyText()), {item.x + px(54), item.y + px(5), nameW, 0}, theme::kText, itemName, 1.25f);
                ui::label(kFontBody, px(theme::smallText()), {item.x + px(54), item.y + px(5) + nameH, nameW, px(18)}, theme::kFaint,
                          core::sizeText(inbox[i]["size"].num()) + "  \xC2\xB7  " +
                              (!error.empty() ? tr("waiting") : gameOnly ? tr("installs when the game starts") : tr("ready to install")));
                if (!note.empty())
                    ui::paragraph(kFontBody, px(theme::smallText()), {item.x + px(54), item.y + px(28) + nameH, nameW, 0},
                                  error.empty() ? theme::kDim : theme::kAmber, note, 1.3f);
                if (removable)
                {
                    const bool confirm = g_page.confirmInbox == itemName;
                    const std::string label = confirm ? tr("Really remove it?") : tr("Remove");
                    ui::pushId(8500 + int(i));
                    if (ui::button(label, {item.x + px(54), item.y + px(28) + nameH + noteH, ui::buttonWidth(label, theme::icon::kCancel), px(theme::minTap())},
                                   confirm ? ButtonStyle::Danger : ButtonStyle::Ghost, theme::icon::kCancel, !app.busy() || demo()))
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
                                 "  3. [50] FirstPerson conflicts with 1 script (not allowed yet)\n  4. [50] Speedometer script (allowed)\n  5. [60] Handling Pack\n"
                                 "OFF (2): CJ Dance, AH 64D\nINBOX (1 archive(s) the game unpacks at this start)\n  Better Sky.zip (8.7 MB)\n\n"
                                 "--- the game starts ---\n\n--- the game's lines about mods, scripts, faults and crashes (launcher_game.log) ---\n"
                                 "[mods] 5 mods, 41 files override the disc\n[mods] FirstPerson: script access not allowed yet\n"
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
            g_page.logPath = g_page.logs[i].path.string();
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

    void showModsSection(const std::string &which)
    {
        g_page.section = which == "cleo" ? Section::Cleo : which == "conflicts" ? Section::Conflicts
                         : which == "inbox" ? Section::Inbox : which == "log" ? Section::Log : Section::All;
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
        // a pill that filters: 40 dp tall, 48 dp to hit
        bool chip(float x, float y, std::string_view text, bool selected, float &width, float height = 40)
        {
            const float h = px(height);
            width = ui::buttonWidth(text) - px(18);
            const Rect r{x, y, width, h};
            const ui::Interaction in = ui::interact(ui::id(text), {x, y - px(4), width, h + px(8)}, true);
            const Color c = selected ? theme::kPink : theme::kDim;
            const Color top = selected ? withAlpha(theme::kPink, 0.16f + 0.06f * in.w->press) : theme::ink(0.04f + 0.05f * in.w->press);
            rectEx(r, top, selected ? withAlpha(theme::kPink, 0.12f) : top, r.h * 0.5f,
                   selected ? withAlpha(theme::kPink, 0.45f) : theme::ink(0.10f), ui::hairline());
            ui::label(selected ? kFontSemibold : kFontBody, px(theme::smallText()), r.inset(px(8), 0), selected ? theme::kText : c, text,
                      ui::Align::Centre);
            return in.clicked;
        }

        // the chips of a row of options, wrapped; the y under them
        float chipFlow(float x0, float w, float y, const std::vector<std::string> &labels, int selected, int &picked, float height = 40)
        {
            float x = x0;
            for (size_t i = 0; i < labels.size(); ++i)
            {
                float cw = 0;
                const float need = ui::buttonWidth(labels[i]) - px(18);
                if (x + need > x0 + w && x > x0)
                {
                    x = x0;
                    y += px(height + 8);
                }
                if (chip(x, y, labels[i], int(i) == selected, cw, height))
                    picked = int(i);
                x += cw + px(8);
            }
            return y + px(height + 8);
        }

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
        };

        std::string modPackKey(const Json &m) { return gtasa::modmgr::meta::packKey(m["pack"].str()); }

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
                    all.push_back({key, sa_util::trim(list[i]["pack"].str()), {}, 0});
                    it = all.end() - 1;
                }
                it->parts.push_back(&list[i]);
                it->on += list[i]["enabled"].boolean();
            }
            all.erase(std::remove_if(all.begin(), all.end(), [](const Pack &p) { return p.parts.size() < 2; }), all.end());
            return all;
        }

        // One line of the phone's list: a mod (alone or a part of an open pack), or a pack's group row.
        struct Line
        {
            const Json *mod = nullptr; // null: the group row of packs[pack]
            int pack = -1;             // the pack it is (a group row) or is a part of
            int matching = 0;          // group row: its parts the filters show
        };

        // The filtered rows (load order) with the packs folded: a pack's group row stands where its first shown part stands, its
        // shown parts follow it when it is open (or while a search is typed: what was found is never hidden).
        std::vector<Line> foldPacks(const std::vector<const Json *> &rows, const std::vector<Pack> &packs, const std::set<std::string> &open, bool expandAll)
        {
            std::vector<Line> out;
            std::vector<bool> placed(packs.size(), false);
            auto packIndex = [&](const Json *m) {
                const std::string key = modPackKey(*m);
                for (size_t p = 0; p < packs.size(); ++p)
                    if (!key.empty() && packs[p].key == key)
                        return int(p);
                return -1;
            };
            for (const Json *m : rows)
            {
                const int p = packIndex(m);
                if (p < 0)
                {
                    out.push_back({m, -1, 0});
                    continue;
                }
                if (placed[size_t(p)])
                    continue;
                placed[size_t(p)] = true;
                Line head{nullptr, p, 0};
                std::vector<Line> parts;
                for (const Json *q : rows)
                    if (packIndex(q) == p)
                    {
                        ++head.matching;
                        parts.push_back({q, p, 0});
                    }
                out.push_back(head);
                if (expandAll || open.count(packs[size_t(p)].key))
                    out.insert(out.end(), parts.begin(), parts.end());
            }
            return out;
        }

        // What a row says about a mod, when something matters: one icon and a few words in one colour. Empty text: nothing to say
        // (the row then shows its category and author). The order is what matters most: it can't run, it is held back by the
        // script permission, it loses or wins a conflict, a change that waits for the next start.
        struct Status
        {
            std::string text;
            Color c = 0;
            char32_t icon = 0;
        };

        bool scriptRefused(const Json &m)
        {
            const std::string a = core::lowerAscii(m["allowed"].str());
            return a == "0" || a == "no" || a == "off" || a == "false" || a == "denied" || a == "deny" || a == "refused";
        }

        Status statusOf(const Json &list, const Json &m)
        {
            const bool on = m["enabled"].boolean();
            if (m["unsupported"].num() > 0)
                return {tr("Can't run here"), theme::kRed, theme::icon::kWarning};
            if (m["wants_script"].boolean() && scriptRefused(m))
                return {tr("Script access refused"), theme::kRed, theme::icon::kWarning};
            if (on && m["conflicts"].size())
            {
                const Json *loser = nullptr, *beaten = nullptr;
                int losses = 0;
                for (size_t i = 0; i < m["conflicts"].size(); ++i)
                {
                    const Json *o = find(list, m["conflicts"][i].str());
                    if (!o || !(*o)["enabled"].boolean())
                        continue;
                    if (wins(*o, m))
                    {
                        loser = loser ? loser : o;
                        ++losses;
                    }
                    else if (!beaten)
                        beaten = o;
                }
                if (loser)
                    return {losses > 1 ? trf("Loses to {0} mods", {std::to_string(losses)}) : trf("Loses to {0}", {titleOf(*loser)}), theme::kAmber,
                            theme::icon::kWarning};
                if (beaten)
                    return {trf("Wins over {0}", {titleOf(*beaten)}), theme::kTeal, theme::icon::kCheck};
            }
            if (m["wants_script"].boolean() && m["allowed"].str().empty())
                return {tr("Asks for script access"), theme::kAmber, theme::icon::kInfo};
            const auto it = g_page.baseline.find(m["name"].str());
            if (g_page.baselineSet && (it == g_page.baseline.end() ? on : it->second != on))
                return {tr("Applies at the next start"), theme::kAmber, theme::icon::kClock};
            return {};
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
                ui::paragraph(kFontSemibold, size, {x + px(19), r.y + px(2), r.w - px(19), 0}, st.c, st.text, 1.25f);
                return;
            }
            if (!st.text.empty())
            {
                drawIcon(kFontIcons, px(14), x + px(7), r.cy(), st.c, st.icon);
                x += px(19);
                const float tw = std::min(measure(kFontSemibold, size, st.text), r.right() - x);
                ui::label(kFontSemibold, size, {x, r.y, tw + px(1), r.h}, st.c, st.text);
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
        float modRow(App &app, Rect item, const Json &list, const Json &m, bool part, bool selected, Reveal &reveal)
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
            const float titleH = ui::paragraphHeight(kFontSemibold, px(theme::bodyText()), tw, titleOf(m), 1.25f);
            const float top = item.y + std::max(px(6), (item.h - titleH - secondLineHeight(tw, st)) / 2);
            ui::paragraph(kFontSemibold, px(theme::bodyText()), {tx, top, tw, 0}, on ? theme::kText : theme::kDim, titleOf(m), 1.25f);
            std::string rest = catShort(m);
            if (const std::string own = modprof::categoryChip(name); !own.empty())
                rest = own; // the player's category says it in their words
            if (!m["author"].str().empty())
                rest += "  \xC2\xB7  " + m["author"].str();
            secondLine({tx, top + titleH, tw, px(20)}, st, rest);
            drawIcon(kFontIcons, px(14), body.right() - px(10), item.cy(), theme::kFaint, theme::icon::kChevronRight);
            switchDivider(item);
            bool value = on;
            if (ui::toggle("#on", switchCell(item), value, !app.busy()))
                app.startModsCommand({value ? "enable" : "disable", name}, value ? trf("Turning on {0}", {titleOf(m)}) : trf("Turning off {0}", {titleOf(m)}));
            return item.h;
        }

        // A pack's group row: [v] name / "3 of 5 on . Vehicles" (a warning when a part has one) | switch for all of them. A tap on
        // the body opens or closes the pack.
        float groupRow(App &app, Rect item, const Json &list, const Pack &p, int matching, bool open)
        {
            const ui::Interaction in = ui::interact(ui::id("#pack"), rowBody(item));
            rect(item, theme::ink(0.045f + 0.05f * in.w->press), px(12));
            if (in.clicked)
            {
                if (open)
                    g_page.openPacks.erase(p.key);
                else
                    g_page.openPacks.insert(p.key);
            }
            const Rect box{item.x + px(10), item.cy() - px(17), px(34), px(34)};
            rect(box, theme::ink(0.06f), px(10));
            drawIcon(kFontIcons, px(16), box.cx(), box.cy(), theme::kText, open ? theme::icon::kChevronDown : theme::icon::kChevronRight);
            const float tx = item.x + px(54), tw = rowBody(item).right() - tx - px(8);
            const int n = int(p.parts.size());
            const float titleH = ui::paragraphHeight(kFontSemibold, px(theme::bodyText()), tw, p.name, 1.25f);
            const float top = item.y + std::max(px(6), (item.h - titleH - px(20)) / 2);
            ui::paragraph(kFontSemibold, px(theme::bodyText()), {tx, top, tw, 0}, p.on ? theme::kText : theme::kDim, p.name, 1.25f);
            std::string count = trf("{0} of {1} on", {std::to_string(p.on), std::to_string(n)});
            if (matching < n)
                count += "  \xC2\xB7  " + trf("{0} shown", {std::to_string(matching)});
            // the parts' worst status, said once for the pack
            Status worst;
            Status pending; // a switch that waits for the next start: said only when nothing worse is
            int bad = 0;
            for (const Json *q : p.parts)
            {
                const Status s = statusOf(list, *q);
                if (s.text.empty() || s.c == theme::kTeal)
                    continue;
                if (s.icon == theme::icon::kClock)
                {
                    pending = s;
                    continue;
                }
                ++bad;
                if (worst.text.empty() || (s.c == theme::kRed && worst.c != theme::kRed))
                    worst = s;
            }
            if (bad > 1)
                worst.text = trn("{0} part needs a look", "{0} parts need a look", bad);
            if (worst.text.empty())
                worst = pending;
            // "3 of 5 on" first (what the group switch is about), then the warning, or the category
            const float size = px(theme::smallText());
            const float cw = std::min(measure(kFontSemibold, size, count), tw);
            ui::label(kFontSemibold, size, {tx, top + titleH, cw + px(1), px(20)}, p.on ? theme::kDim : theme::kFaint, count);
            if (tw - cw > px(60))
            {
                const Rect rest{tx + cw + px(14), top + titleH, tw - cw - px(14), px(20)};
                rect({tx + cw + px(5), rest.cy() - px(1.5f), px(3), px(3)}, theme::kFaint, px(1.5f));
                secondLine(rest, worst, worst.text.empty() ? catShort(*p.parts[0]) : std::string());
            }
            switchDivider(item);
            bool value = p.on == n; // on when every part is on
            if (ui::toggle("#pack-on", switchCell(item), value, !app.busy()))
            {
                std::vector<std::string> args = {value ? "enable" : "disable"};
                for (const Json *q : p.parts)
                    if ((*q)["enabled"].boolean() != value)
                        args.push_back((*q)["name"].str());
                if (args.size() > 1)
                    app.startModsCommand(args, value ? trf("Turning on {0}", {p.name}) : trf("Turning off {0}", {p.name}));
            }
            return item.h;
        }

        // the list: group rows and mods; the y under it
        float touchRows(App &app, float x0, float w, float y, const Json &list, const std::vector<const Json *> &rows, bool twoPane, Reveal &reveal)
        {
            Page &pg = g_page;
            const std::vector<Pack> packs = packsOf(list);
            const std::vector<Line> lines = foldPacks(rows, packs, pg.openPacks, !pg.search.empty());
            int index = 0;
            for (const Line &l : lines)
            {
                ui::pushId(5000 + index++);
                if (!l.mod)
                {
                    const Pack &p = packs[size_t(l.pack)];
                    const float h = modRowHeight(w, false, 54, 8, p.name, Status{});
                    y += groupRow(app, {x0, y, w, h}, list, p, l.matching, !pg.search.empty() || pg.openPacks.count(p.key)) + px(6);
                }
                else
                {
                    const bool part = l.pack >= 0;
                    const float indent = part ? px(18) : 0.0f;
                    const float h = modRowHeight(w - indent, part, part ? 52 : 54, 22, titleOf(*l.mod), statusOf(list, *l.mod));
                    y += modRow(app, {x0 + indent, y, w - indent, h}, list, *l.mod, part, twoPane && pg.selected == (*l.mod)["name"].str(), reveal) +
                         px(part ? 5 : 6);
                }
                ui::popId();
            }
            return y;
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

        // a small grey heading inside a panel; the y under it
        float panelHeading(float x0, float w, float y, const std::string &text)
        {
            ui::label(kFontSemibold, px(theme::smallText()), {x0, y, w, px(22)}, theme::kFaint, text);
            return y + px(28);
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
                const std::vector<std::string> names = {tr("All mods"), count(tr("CLEO scripts"), cleo), count(tr("Conflicts"), conflicts)};
                const Section sections[] = {Section::All, Section::Cleo, Section::Conflicts};
                int selected = 0, picked = -1;
                for (int i = 0; i < 3; ++i)
                    if (sections[i] == pg.section)
                        selected = i;
                y = chipFlow(ix, iw, y, names, selected, picked);
                if (picked >= 0)
                    pg.section = sections[picked];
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

        // The More panel (the ... button at the top): everything that is not the list. Two columns when there is room. The y
        // under it.
        float morePanel(App &app, float x0, float w, float y, int waiting, int on, int total)
        {
            Page &pg = g_page;
            const bool idle = !app.busy() || demo();
            const float bh = px(theme::minTap());
            const int cols = w >= px(520) ? 2 : 1;
            const float cw = (w - px(10) * float(cols - 1)) / float(cols);
            int slot = 0;
            auto cell = [&]() {
                const Rect c{x0 + float(slot % cols) * (cw + px(10)), y + float(slot / cols) * (bh + px(8)), cw, bh};
                ++slot;
                return c;
            };
            auto open = [&](Section s) {
                pg.section = s;
                pg.moreOpen = false;
                if (s == Section::Log)
                    pg.logsRead = false;
            };
            ui::pushId("#mods-more-panel");
            if (ui::button(tr("Install files..."), cell(), ButtonStyle::Primary, theme::icon::kOpenFile, idle))
                chooseModFile();
            if (ui::button(tr("Install a folder..."), cell(), ButtonStyle::Secondary, theme::icon::kFolder, idle))
                chooseModFolder();
            if (waiting > 0 && ui::button(tr("Install all"), cell(), ButtonStyle::Secondary, theme::icon::kDownload, idle))
                app.startModsCommand({"install-inbox"}, tr("Installing the inbox"));
            if (ui::button(waiting > 0 ? tr("Inbox") + " " + std::to_string(waiting) : tr("Inbox"), cell(), ButtonStyle::Secondary, theme::icon::kDownload))
                open(Section::Inbox);
            if (ui::button(tr("Profile"), cell(), ButtonStyle::Secondary, theme::icon::kSync))
                open(Section::Profiles);
            if (ui::button(tr("Boot log"), cell(), ButtonStyle::Secondary, theme::icon::kDocument))
                open(Section::Log);
            if (ui::button(tr("Refresh"), cell(), ButtonStyle::Secondary, theme::icon::kRefresh, idle))
            {
                shell.modsAsked = false; // the list again, from the folders
                launcher::modcat::forget();
                pg.logsRead = false;
                pg.moreOpen = false;
            }
            if (ui::button(tr("Enable all"), cell(), ButtonStyle::Ghost, 0, idle && on < total))
                app.startModsCommand({"enable-all"}, tr("Turning every mod on"));
            if (ui::button(tr("Disable all"), cell(), ButtonStyle::Ghost, 0, idle && on > 0))
                app.startModsCommand({"disable-all"}, tr("Turning every mod off"));
            if (ui::button(tr("Mods guide"), cell(), ButtonStyle::Ghost, theme::icon::kHelp))
                openHelp("MODS_GUIDE.md");
            ui::popId();
            return y + float((slot + cols - 1) / cols) * (bh + px(8)) + px(8);
        }

        // the top of a page under the list (the inbox, the boot logs, the profiles): back to the list, the page's title
        float subHeader(float x0, float w, float y, const std::string &title)
        {
            if (ui::iconButton("#mods-sub-back", theme::icon::kBack, {x0 - px(10), y - px(2), px(theme::minTap()), px(theme::minTap())}, tr("Mods"), true, px(18)))
                g_page.section = Section::All;
            ui::label(kFontSemibold, px(theme::kHeading), {x0 + px(46), y, w - px(46), px(theme::minTap() - 4)}, theme::kText, title);
            return y + px(theme::minTap() + 10);
        }

        // a mod over the size limit: the installer's question and its two answers (yes = the same command with --big); its height
        float askBigBar(App &app, float x, float y, float w)
        {
            if (app.modsAsk.empty() || app.modsBusy())
                return 0;
            const float bh = px(theme::tap(38));
            const float textH = ui::paragraphHeight(kFontBody, px(theme::smallText()), w - px(24), app.modsAsk);
            const float h = px(12) + textH + px(10) + bh + px(12);
            rect({x, y, w, h}, withAlpha(theme::kAmber, 0.10f), px(12));
            ui::paragraph(kFontBody, px(theme::smallText()), {x + px(12), y + px(12), w - px(24), 0}, theme::kText, app.modsAsk);
            const float by = y + px(12) + textH + px(10);
            const std::string yes = tr("Install anyway"), no = tr("Not now");
            const float yw = ui::buttonWidth(yes), nw = ui::buttonWidth(no);
            if (ui::button(yes, {x + px(12), by, yw, bh}, ButtonStyle::Primary, 0, !app.busy()))
            {
                const std::vector<std::string> args = app.modsAskArgs; // the start below clears the question
                const std::string title = app.modsAskTitle;
                app.startModsCommand(args, title);
            }
            else if (ui::button(no, {x + px(20) + yw, by, nw, bh}, ButtonStyle::Ghost))
                app.modsAsk.clear();
            return h + px(10);
        }

        // the one line under the title: the task running, its answer, or the counts (and the changes that wait for a start, amber)
        void statusLine(App &app, Rect r, int on, int total, int waiting, int changed)
        {
            const float size = px(theme::smallText());
            if (app.modsBusy())
            {
                ui::spinner(r.x + px(8), r.cy(), px(6), theme::kPink, px(2));
                ui::label(kFontBody, size, {r.x + px(22), r.y, r.w - px(22), r.h}, theme::kDim, app.task->title + "...");
                ui::wakeAt(ui::state.wall + 0.25);
                return;
            }
            if (!app.modsNote.empty())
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

        // the filter button beside the search: the icon, and how many filters are on as a pink dot with the number
        void filterButton(Rect b)
        {
            Page &pg = g_page;
            const int n = activeFilters();
            rectEx(b, pg.filtersOpen || n > 0 ? withAlpha(theme::kPink, pg.filtersOpen ? 0.20f : 0.10f) : theme::kWell,
                   pg.filtersOpen || n > 0 ? withAlpha(theme::kPink, pg.filtersOpen ? 0.20f : 0.10f) : theme::kWellBottom, px(10),
                   pg.filtersOpen ? theme::kPink : theme::ink(0.10f), px(1.2f));
            if (ui::iconButton("#mods-filter", theme::icon::kFilter, b, tr("Filters"), true, px(18)))
            {
                pg.filtersOpen = !pg.filtersOpen;
                pg.moreOpen = false;
            }
            if (n > 0)
            {
                const float d = px(18);
                rect({b.right() - d + px(2), b.y - px(2), d, d}, theme::kPink, d * 0.5f);
                ui::label(kFontSemibold, px(11), {b.right() - d + px(2), b.y - px(2), d, d}, theme::kNight, std::to_string(n), ui::Align::Centre);
            }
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
                if (ui::toggle("#detail-on", {x0 + w - px(kSwitchW), y - px(2), px(kSwitchW), px(48)}, value, !app.busy()))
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
                int enabledCount = 0;
                const int position = loadPosition(list, (*picked)["name"].str(), enabledCount);
                const float end = details(app, {x0, y, w, 0}, list, *picked, position, enabledCount, false);
                ui::endScroll(scroll, end + px(24));
                modprof::drawEditSheet(app, r);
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
                const std::string title = pg.section == Section::Inbox ? tr("Inbox") : pg.section == Section::Log ? tr("Boot log") : tr("Profile");
                y = subHeader(x0, w, y, title);
                if (pg.section == Section::Inbox)
                {
                    const bool idle = !app.busy() || demo();
                    if (ui::button(tr("Install all"), {x0, y, w, px(theme::minTap())}, ButtonStyle::Primary, theme::icon::kDownload, idle && waiting > 0))
                        app.startModsCommand({"install-inbox"}, tr("Installing the inbox"));
                    y += px(theme::minTap() + 8);
                    y += askBigBar(app, x0, y, w);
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

            // ---- the top: the title and the ... button, one status line ---------------------------------------------------------
            drawText(kFontSemibold, px(24), x0, y + px(7) + metrics(kFontSemibold, px(24)).ascent, theme::kText, tr("Mods"));
            {
                const Rect mb{x0 + w - px(theme::minTap()) + px(6), y - px(4), px(theme::minTap()), px(theme::minTap())};
                if (pg.moreOpen)
                    rect(mb, withAlpha(theme::kPink, 0.20f), px(10));
                if (ui::iconButton("#mods-more", theme::icon::kMore, mb, tr("Install, inbox, profiles, boot log"), true, px(20)))
                {
                    pg.moreOpen = !pg.moreOpen;
                    pg.filtersOpen = false;
                }
            }
            const bool shortPage = r.h < px(520); // a phone on its side: the counts share the title's line, the list comes sooner
            int notInstalled = 0; // files the game could not install: said on the list's page, whatever its height
            for (size_t i = 0; i < app.mods["inbox"].size(); ++i)
                notInstalled += !app.mods["inbox"][i]["error"].str().empty();
            const bool inboxBar = (waiting > 0 && !shortPage) || notInstalled > 0;
            if (shortPage)
            {
                const float sx = x0 + px(96);
                statusLine(app, {sx, y + px(6), x0 + w - px(theme::minTap() + 8) - sx, px(30)}, on, total, waiting, changes(list));
                y += px(50);
            }
            else
            {
                y += px(42);
                statusLine(app, {x0, y, w, px(22)}, on, total, inboxBar ? 0 : waiting, changes(list));
                y += px(30);
            }
            if (!app.modsError.empty() && !app.modsBusy())
                y += ui::paragraph(kFontBody, px(theme::smallText()), {x0, y, w, 0}, theme::kRed, app.modsError) + px(8);
            y += askBigBar(app, x0, y, w);
            if (pg.moreOpen)
                y = morePanel(app, x0, w, y, waiting, on, total);

            // zips waiting: one line and its button (the inbox page has the list)
            if (inboxBar && !pg.moreOpen)
            {
                const Rect bar{x0, y, w, px(56)};
                const Color tone = notInstalled ? theme::kAmber : theme::kTeal;
                rect(bar, withAlpha(tone, 0.08f), px(12));
                drawIcon(kFontIcons, px(17), bar.x + px(22), bar.cy(), tone, notInstalled ? theme::icon::kWarning : theme::icon::kDownload);
                const std::string label = notInstalled ? tr("Show") : tr("Install all");
                const float bw = ui::buttonWidth(label) + px(8);
                ui::label(kFontBody, px(theme::smallText()), {bar.x + px(42), bar.y, bar.w - px(42) - bw - px(12), bar.h}, theme::kText,
                          notInstalled ? trf("{0} not installed", {std::to_string(notInstalled)}) : trf("{0} waiting in the inbox", {std::to_string(waiting)}));
                if (ui::button(label, {bar.right() - bw - px(4), bar.y + px(4), bw, px(48)}, ButtonStyle::Secondary, 0, !app.busy() || demo()))
                {
                    if (notInstalled)
                        pg.section = Section::Inbox;
                    else
                        app.startModsCommand({"install-inbox"}, tr("Installing the inbox"));
                }
                y += bar.h + px(10);
            }

            // ---- one row: the search and the filter button ----------------------------------------------------------------------------
            {
                const Rect field{x0, y, w - px(theme::minTap() + 8), px(theme::minTap())};
                const bool wasFocus = pg.searchFocus;
                searchBox(field, pg.search, pg.searchFocus);
                if (pg.searchFocus && (!wasFocus || layout.keyboard > px(1)))
                    pg.revealFrames = 40; // the keyboard comes up over a few frames: keep the field in view until it has
                if (pg.revealFrames > 0 && pg.searchFocus)
                {
                    --pg.revealFrames;
                    ui::scrollIntoView(scroll, field.y, field.bottom());
                }
                filterButton({x0 + w - px(theme::minTap()), y, px(theme::minTap()), px(theme::minTap())});
                y += px(theme::minTap() + 10);
            }
            if (pg.filtersOpen)
                y = filterPanel(list, x0, w, y, cleo, conflicts);
            else if (activeFilters() > 0)
            { // the filters in use, in words, and one tap to clear them
                const std::string clear = tr("Clear");
                const float cw = ui::buttonWidth(clear, theme::icon::kCancel);
                ui::label(kFontSemibold, px(theme::smallText()), {x0 + px(4), y, w - cw - px(12), px(theme::minTap())}, theme::kPink, filterSummary());
                if (ui::button(clear, {x0 + w - cw, y, cw, px(theme::minTap())}, ButtonStyle::Ghost, theme::icon::kCancel))
                    clearFilters();
                y += px(theme::minTap() + 6);
            }

            // ---- the list ------------------------------------------------------------------------------------------------------------------
            const std::vector<const Json *> rows = visible(list);
            Reveal reveal;
            if (!app.mods.isObject())
            {
                ui::label(kFontBody, px(theme::bodyText()), {x0 + px(6), y, w, px(24)}, theme::kFaint, tr("Reading..."));
                y += px(30);
            }
            else if (rows.empty())
            {
                const std::string &why = total == 0 ? tr("No mods yet. Drop a .zip here or press Install files.")
                                         : pg.section == Section::Conflicts ? tr("No conflicts. None of your mods replace the same file.")
                                         : pg.section == Section::Cleo ? tr("No script mods.")
                                                                       : tr("No mod matches your search.");
                y += ui::paragraph(kFontBody, px(theme::bodyText()), {x0 + px(6), y + px(6), w - px(12), 0}, theme::kFaint, why) + px(12);
                if (total == 0 && ui::button(tr("Install files..."), {x0, y, w, px(theme::minTap())}, ButtonStyle::Primary, theme::icon::kOpenFile, !app.busy()))
                    chooseModFile();
                y += total == 0 ? px(theme::minTap() + 10) : 0.0f;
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
                {
                    int enabledCount = 0;
                    const int position = loadPosition(list, (*sel)["name"].str(), enabledCount);
                    details(app, detailR, list, *sel, position, enabledCount);
                }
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
                    const std::string name = it->path().filename().string();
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
        Page &pg = g_page;
        modprof::syncPage(app);
        if (demo() && !app.mods.isObject())
            app.mods = Json::parse(demoMods());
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
        const float subW = std::min(px(500), page.right() - ui::buttonWidth(tr("Play"), theme::icon::kPlay) - px(40) - px(12) - (page.x + px(100)));
        ui::label(kFontBody, px(theme::smallText()), {page.x + px(100), page.y + px(14), std::max(0.0f, subW), px(22)}, theme::kDim, sub);
        {
            const float pw = ui::buttonWidth(tr("Play"), theme::icon::kPlay) + px(40);
            const Rect pr{page.right() - pw, page.y, pw, px(42)};
            if (ui::button(tr("Play"), pr, ButtonStyle::Primary, theme::icon::kPlay, canPlay(app) && !app.gameRunning, px(theme::kBody + 1)))
                play(app);
            const int n = changes(list);
            std::string line = app.gameRunning ? tr("The game is running. Changes apply the next time it starts.") : "";
            if (!app.gameRunning && n > 0)
                line = trn("{0} change applies at the next start", "{0} changes apply at the next start", n);
            if (!line.empty())
                ui::label(kFontBody, px(theme::smallText()), {pr.x - px(480), pr.y, px(468), pr.h}, theme::kAmber, line, ui::Align::Right);
        }
        // what to expect from PC mods (they run through a compatibility layer, not as they were made), and the guide
        const std::string expectNote = tr("Experimental. PC plugins (.asi, .dll) don't run.");
        const std::string guide = tr("Mods guide");
        const float guideW = ui::buttonWidth(guide, theme::icon::kHelp);
        const float noteW = std::min(measure(kFontBody, px(12.5f), expectNote) + px(2), page.w - guideW - px(8));
        const float noteH = std::max(px(24), ui::paragraph(kFontBody, px(12.5f), {page.x, page.y + px(44), noteW, 0}, theme::kFaint, expectNote, 1.3f));
        if (ui::button(guide, {page.x + noteW + px(8), page.y + px(40), guideW, px(26)}, ButtonStyle::Ghost, theme::icon::kHelp))
            openHelp("MODS_GUIDE.md");
        float top = page.y + px(44) + noteH + px(8);

        // ---- the sidebar --------------------------------------------------------------------------------------------------
        float sideW = px(184); // wider when a language or the interface size needs it, so no name is cut
        for (const std::string &name : {tr("All mods"), tr("CLEO scripts"), tr("Conflicts"), tr("Inbox"), tr("Boot log")})
            sideW = std::max(sideW, measure(kFontSemibold, px(theme::bodyText()), name) + px(108));
        for (const std::string &name : {tr("Mods folder"), tr("Inbox folder")})
            sideW = std::max(sideW, ui::buttonWidth(name, theme::icon::kFolder) + px(32));
        sideW = std::min(sideW, std::max(px(184), page.w * 0.3f));
        const Rect side{page.x, top, sideW, page.bottom() - top};
        ui::card(side);
        {
            float y = side.y + px(12);
            auto item = [&](const std::string &name, char32_t icon, int count, Section s, bool warn = false) {
                sidebarItem({side.x + px(8), y, side.w - px(16), px(36)}, name, icon, count, pg.section == s, warn, [&] {
                    pg.section = s;
                    if (s == Section::Log)
                        pg.logsRead = false;
                });
                y += px(39);
            };
            item(tr("All mods"), theme::icon::kList, total, Section::All);
            item(tr("CLEO scripts"), theme::icon::kCode, cleo, Section::Cleo);
            item(tr("Conflicts"), theme::icon::kWarning, conflicts, Section::Conflicts, true);
            item(tr("Inbox"), theme::icon::kDownload, waiting, Section::Inbox);
            item(tr("Boot log"), theme::icon::kDocument, 0, Section::Log);
            // the folders
            const float by = side.bottom() - px(124);
            rect({side.x + px(16), by - px(10), side.w - px(32), 1}, theme::ink(0.08f));
            const float bw = side.w - px(32);
            const bool fileManager = launcher::caps().hasFileManager; // a phone has none: no folder buttons, the note moves up
            const std::string openMods = tr("Mods folder"), openInbox = tr("Inbox folder"); // the tooltips find their button by the same text
            if (fileManager)
            {
                if (ui::button(openMods, {side.x + px(16), by, bw, px(36)}, ButtonStyle::Ghost, theme::icon::kFolder))
                    openFolderCreated(app.modsFolder());
                ui::tooltip(ui::id(openMods), {side.x + px(16), by, bw, px(36)}, launcher::pathText(app.modsFolder()));
                if (ui::button(openInbox, {side.x + px(16), by + px(40), bw, px(36)}, ButtonStyle::Ghost, theme::icon::kDownload))
                    openFolderCreated(app.modsFolder() / "_install");
                ui::tooltip(ui::id(openInbox), {side.x + px(16), by + px(40), bw, px(36)},
                            tr("Zips here install when the game starts."));
            }
            ui::paragraph(kFontBody, px(11.5f), {side.x + px(18), fileManager ? by + px(82) : by, side.w - px(34), 0}, theme::kFaint,
                          tr("Zips here install when the game starts."), 1.3f);
        }

        // ---- the toolbar ------------------------------------------------------------------------------------------------------
        const Rect main{side.right() + px(16), top, page.right() - side.right() - px(16), page.bottom() - top};
        float y = main.y;
        const bool listy = pg.section == Section::All || pg.section == Section::Cleo || pg.section == Section::Conflicts;
        if (listy)
        {
            y = modprof::profileBar(app, {main.x, y, main.w, 0});
            const float sw = std::min(px(300), main.w * 0.4f);
            searchBox({main.x, y, sw, px(40)}, pg.search, pg.searchFocus);
            const float segW = std::min(px(430), main.right() - main.x - sw - px(14));
            std::vector<std::string> opts;
            for (const char *t : kTypes)
                opts.push_back(tr(t));
            ui::segmented("#type", {main.right() - segW, y, segW, px(40)}, opts, pg.type);
            y += px(50);
            y = modprof::categoryBar(main.x, main.w, y); // the player's categories (the phone keeps categoryChips)
        }
        {
            float x = main.x;
            const bool idle = !app.busy() || demo();
            auto add = [&](const std::string &label, char32_t icon, ButtonStyle style, bool enabled) {
                const float w = ui::buttonWidth(label, icon);
                if (x > main.x && x + w > main.right())
                {
                    x = main.x; // a long language: the button goes to a row of its own rather than past the edge
                    y += px(46);
                }
                const bool hit = ui::button(label, {x, y, w, px(38)}, style, icon, enabled);
                x += w + px(8);
                return hit;
            };
            if (add(tr("Install files..."), theme::icon::kOpenFile, ButtonStyle::Primary, idle))
                chooseModFile();
            if (add(tr("Install a folder..."), theme::icon::kFolder, ButtonStyle::Secondary, idle))
                chooseModFolder();
            if (pg.section == Section::Inbox || waiting > 0)
                if (add(tr("Install all"), theme::icon::kDownload, ButtonStyle::Secondary, idle && waiting > 0))
                    app.startModsCommand({"install-inbox"}, tr("Installing the inbox"));
            if (add(tr("Refresh"), theme::icon::kRefresh, ButtonStyle::Ghost, idle))
            {
                shell.modsAsked = false; // the list again, from the folders
                    launcher::modcat::forget();
                pg.logsRead = false;
            }
            float rx = main.right();
            if (listy && x + ui::buttonWidth(tr("Disable all")) + ui::buttonWidth(tr("Enable all")) + px(24) > main.right())
                y += px(46); // a long language: the bulk buttons get a row of their own
            auto right = [&](const std::string &label, ButtonStyle style, bool enabled, const char *cmd, const std::string &title) {
                const float w = ui::buttonWidth(label);
                rx -= w;
                if (ui::button(label, {rx, y, w, px(38)}, style, 0, enabled))
                    app.startModsCommand({cmd}, title);
                rx -= px(8);
            };
            if (listy)
            {
                right(tr("Disable all"), ButtonStyle::Ghost, idle && on > 0, "disable-all", tr("Turning every mod off"));
                right(tr("Enable all"), ButtonStyle::Ghost, idle && on < total, "enable-all", tr("Turning every mod on"));
            }
            y += px(48);
        }
        // the task and its message
        if (app.modsBusy())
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

        y += askBigBar(app, main.x, y, main.w);

        // ---- the body ------------------------------------------------------------------------------------------------------------
        const Rect body{main.x, y, main.w, main.bottom() - y};
        if (pg.section == Section::Log)
            logSection(app, body);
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
            if (!sel && !rows.empty() && wide)
            {
                pg.selected = (*rows[0])["name"].str();
                sel = rows[0];
            }
            const ui::Id scroll = ui::id("#mods-list", int(pg.section));
            ui::beginScroll(scroll, listR);
            float end = listR.y;
            if (!app.mods.isObject())
            {
                ui::label(kFontBody, px(theme::bodyText()), {listR.x + px(6), listR.y, listR.w, px(24)}, theme::kFaint, tr("Reading..."));
                end += px(30);
            }
            else if (rows.empty())
            {
                const std::string &why = total == 0 ? (launcher::caps().touchFirst ? tr("No mods yet. Press Install files and choose a .zip.")
                                                           : tr("No mods yet. Drop a .zip here or press Install files."))
                                     : pg.section == Section::Conflicts ? tr("No conflicts. None of your mods replace the same file.")
                                     : pg.section == Section::Cleo ? tr("No script mods.")
                                                                   : tr("No mod matches your search.");
                ui::paragraph(kFontBody, px(theme::bodyText()), {listR.x + px(6), listR.y + px(6), listR.w - px(12), 0}, theme::kFaint, why);
                end += px(80);
            }
            else
                end = listRows(app, listR, rows, {});
            ui::endScroll(scroll, end + px(10));
            if (wide && sel)
            {
                int enabledCount = 0;
                const int position = loadPosition(list, sel->operator[]("name").str(), enabledCount);
                const Rect d{listR.right() + px(14), body.y, detailW, body.h};
                details(app, d, list, *sel, position, enabledCount);
            }
        }

        dropOverlay({page.x - px(10), r.y, page.w + px(20), r.h});
        modprof::drawEditSheet(app, r);
    }
}
