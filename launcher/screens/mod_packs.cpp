// Mods > Mod packs (screens/mod_packs.h). Every pack is a row; a press opens its card. A card is laid out twice, first dry (its
// height), then drawn on a card of that height.
#include "mod_packs.h"
#include "mod_widgets.h"

#include "core/i18n.h"
#include "core/text.h"
#include "model/catalogue_view.h"
#include "model/game_part.h"
#include "model/mod_packs.h"
#include "model/mods_native.h"
#include "model/os.h"
#include "model/system.h"
#include "platform/platform.h"
#include "ui/text_field.h"
#include "util/env.h"
#include "util/str.h"
#include "util/u8path.h"

#include "../../src/core/mods/mod_install.h"
#include "../../src/core/mods/mod_limits.h"
#include "../../src/platform/memory.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#if defined(__APPLE__)
#include <TargetConditionals.h> // platformKey
#endif

namespace screens::modpacks
{
    using namespace render;
    using core::withAlpha;
    using launcher::Json;
    using ui::ButtonStyle;
    namespace fs = std::filesystem;
    namespace mp = launcher::modpacks;
    namespace mi = core::modinstall;
    namespace cv = launcher::catview;

    namespace
    {
        struct Card
        {
            fs::path file;
            std::vector<std::string> names;
            std::map<std::string, std::vector<std::string>> partFolders;
            int64_t size = 0;
            bool readable = true;
            std::string problem;                 // why it is not
            mp::Match match = mp::Match::No;
            std::string why;
            std::vector<mi::GamePart> parts;     // of a PC game folder: what each part takes
            uint64_t bytes = 0;                  // what installing all of it writes
            std::map<std::string, bool> include; // a recipe's part the player decides about (Part::choice) -> install it
            bool open = false;        // the pack's row is open
            bool details = false;     // "Details" is open
            bool looked = false;      // Look in Downloads was pressed
            std::vector<fs::path> found;
            bool confirmRemove = false;
        };
        struct Page
        {
            std::map<std::string, Card> cards; // by recipe id; "" is the card for any other pack
            std::string runId;                 // the card whose install is running or whose result is shown ("-": none)
            bool ran = false;                  // an install was started from this page (its result shows until the next one)
            std::vector<std::string> lastArgs;
            std::string lastTitle;
            std::string touched;
            // An install never moves the page: its progress and result are also at the top of the Mods page (mods.cpp installCard), and the
            // card's own panel takes the place of the Install button that was pressed. (It used to scroll to the panel, then to the result:
            // on a short window, or a card near the end, that pinned the page to its bottom, again each time the list was read.)
            std::string search; // the catalogue's search box
            unsigned filters = 0;         // cv::Filter
            cv::Sort sort = cv::Sort::Name;
            bool filtersOpen = false;     // the panel under the search
            std::set<cv::Category> foldedFound; // sections closed by hand while something is searched for (which opens every section)
            std::string foldedFor;        // the search foldedFound is for
            ui::Id focusSeen = 0;         // the widget the keyboard was on: a new one is brought into view
            std::string showId; // the card a drop opened ("" is "Another pack"): the page scrolls to it once, while show is set
            bool show = false;
            // demo
            std::string demoState;
            bool demoActive = false;
        };
        Page g;

        bool demoOn() { return g.demoActive; }

        std::string statusWord(const std::string &s)
        {
            return s == "works" ? tr("Works") : s == "partly" ? tr("Works in part") : s == "not_yet" ? tr("Does not work") : tr("Not tried yet");
        }
        Color partStatusColor(const std::string &s)
        {
            return s == "works" ? theme::kTeal : s == "not_yet" ? theme::kRed : theme::kDim;
        }
        Color packBadgeColor(const std::string &b) { return partStatusColor(b == "works_in_part" ? "partly" : b); }
        // the badge as a mark: a tick, a cross, a question mark (not tried), a quiet "i" for "in part" (the open card lists what is missing).
        // Never the triangle: most mods work in part, and nothing has to be done about it
        char32_t badgeMark(const std::string &b)
        {
            return b == "works" ? theme::icon::kCheck : b == "not_yet" ? theme::icon::kCancel : b == "untested" ? theme::icon::kHelp : theme::icon::kInfo;
        }
        std::string badgeWord(const std::string &b) { return statusWord(b == "works_in_part" ? "partly" : b); }
        // the mark and its word; its width
        float badgeLabel(float x, float cy, const std::string &b)
        {
            const float size = px(theme::smallText()), w = measure(kFontSemibold, size, badgeWord(b));
            drawIcon(kFontIcons, px(14), x + px(7), cy, packBadgeColor(b), badgeMark(b));
            ui::label(kFontSemibold, size, {x + px(20), cy - px(12), w + px(1), px(24)}, packBadgeColor(b), badgeWord(b));
            return px(20) + w;
        }
        float badgeColumn() // as wide as the longest word, so the marks of all rows stand in one line
        {
            float w = 0;
            for (const char *b : {"works", "works_in_part", "not_yet", "untested"})
                w = std::max(w, measure(kFontSemibold, px(theme::smallText()), badgeWord(b)));
            return px(20) + w + px(12);
        }

        const char *platformKey()
        {
#if defined(_WIN32)
            return "windows";
#elif defined(__APPLE__) && TARGET_OS_IPHONE
            return "ios";
#elif defined(__APPLE__)
            return "macos";
#elif defined(__ANDROID__)
            return "android";
#else
            return "linux";
#endif
        }

        bool phone() { return launcher::caps().touchFirst || !launcher::caps().runsTools; }

        // the pack's parts that are installed (mod.ini pack_id= or, for any other pack, pack=)
        std::vector<const Json *> installedParts(App &app, const std::string &key, bool byId)
        {
            std::vector<const Json *> out;
            const Json &list = app.mods["mods"];
            for (size_t i = 0; i < list.size(); ++i)
                if (!key.empty() && (byId ? list[i]["pack_id"].str() == key : list[i]["pack"].str() == key))
                    out.push_back(&list[i]);
            return out;
        }

        // what the mods command takes: the folder's name, or the id of a game whose mods have one ([stories]: two can have one name)
        std::string commandName(const Json &m) { return m["id"].str().empty() ? m["name"].str() : m["id"].str(); }

        std::string lowered(std::string t)
        {
            std::transform(t.begin(), t.end(), t.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
            return t;
        }
        // where something called `text` is installed already, from outside the pack `packId`: the pack's name, or the mod's; "": nowhere
        std::string installedElsewhere(App &app, const std::string &packId, const std::string &text)
        {
            const Json &list = app.mods["mods"];
            for (size_t i = 0; i < list.size(); ++i)
                if (list[i]["pack_id"].str() != packId && lowered(list[i]["name"].str()).find(lowered(text)) != std::string::npos)
                    return !list[i]["pack"].str().empty() ? list[i]["pack"].str() : list[i]["name"].str();
            return {};
        }
        std::string installedElsewhere(App &app, const mp::Recipe &r)
        {
            for (const std::string &text : r.replaces)
                if (const std::string where = installedElsewhere(app, r.id, text); !where.empty())
                    return where;
            return {};
        }

        // what the dry and the drawn pass share: a column at x, w wide, y moving down
        struct Col
        {
            bool dry;
            float x, w, y;
            float text(Font f, float size, Color c, const std::string &s, float line = 1.4f)
            {
                const float h = ui::paragraphHeight(f, size, w, s, line);
                if (!dry)
                    ui::paragraph(f, size, {x, y, w, 0}, c, s, line);
                y += h;
                return h;
            }
            void gap(float d) { y += d; }
        };

        void readChosen(Card &c, const fs::path &p)
        {
            c.file = p;
            c.names.clear();
            c.partFolders.clear();
            c.size = 0;
            c.include.clear();
            std::vector<uint64_t> sizes;
            std::error_code ec;
            c.problem.clear();
            c.readable = mp::packFileNames(p, c.names, c.size, &sizes, &c.problem);
            c.parts = mp::packParts(c.names, sizes, c.bytes);
            c.match = mp::Match::No;
            c.why.clear();
        }

        std::string partFolderNames(const std::map<std::string, std::vector<std::string>> &folders, const mp::Part &part)
        {
            std::string names;
            const auto it = folders.find(part.match);
            if (it == folders.end())
                return names;
            size_t count = 0;
            for (const std::string &folder : it->second)
            {
                if (count++ == 4)
                    break;
                names += (names.empty() ? "" : ", ") + folder;
            }
            if (it->second.size() > 4)
                names += trf(" and {0} more", {std::to_string(it->second.size() - 4)});
            return names;
        }

        void classifyChosen(Card &c, const mp::Recipe *r)
        {
            c.partFolders.clear();
            // Collect folder names once when a file is chosen, not while drawing
            // every frame. Some packs have thousands of archive entries.
            if (r && c.readable)
                for (const mp::Part &part : r->parts)
                {
                    if ((!mp::addonPart(part) && !part.choice) || part.match.empty())
                        continue;
                    std::set<std::string> folders;
                    const std::string match = lowered(part.match);
                    for (const std::string &name : c.names)
                    {
                        const auto path = sa_util::splitParts(name, '/');
                        for (size_t k = 0; k + 2 < path.size(); ++k)
                            if (lowered(path[k]).find(match) != std::string::npos)
                            {
                                folders.insert(path[k + 1]);
                                break;
                            }
                    }
                    c.partFolders[part.match] = {folders.begin(), folders.end()};
                }
            if (r && c.readable)
                c.match = mp::match(*r, c.names, c.size, launcher::pathText(c.file), &c.why);
            else
                c.match = mp::Match::No;
        }

        void chooseRecipe(Card &c, const mp::Recipe *r, const fs::path &p)
        {
            readChosen(c, p);
            classifyChosen(c, r);
        }

        // the computer's memory; 0: not known. SA_LAUNCHER_RAM_MB: a test's small computer
        uint64_t computerMemory()
        {
            static const uint64_t total = platform::memoryInfo().totalBytes;
            const long long fake = sa_env::int64Or("SA_LAUNCHER_RAM_MB", 0);
            return fake > 0 ? uint64_t(fake) << 20 : total;
        }
        std::string memoryHere()
        {
            const std::string has = core::sizeText(double(computerMemory()));
            return phone() ? trf("This device has {0}.", {has}) : trf("This computer has {0}.", {has});
        }
        uint64_t mbBytes(long mb) { return mb > 0 ? uint64_t(mb) << 20 : 0; }
        // a computer sold with 16 GB may report a little less
        bool memoryEnough(const mp::Part &p) { return !computerMemory() || p.memoryMb <= 0 || computerMemory() >= mbBytes(p.memoryMb) / 10 * 9; }

        // the memory to have for this much of mods: about what RoSA (11 GB) and the packs without it (3 GB) were tried with
        long memoryForMb(uint64_t bytes) { return bytes >= (6ull << 30) ? 16384 : bytes >= (2ull << 30) ? 8192 : 0; }

        // the recipe's parts the player decides about that are in the chosen file and can be installed on this device
        std::vector<const mp::Part *> choices(const Card &c, const mp::Recipe *r)
        {
            std::vector<const mp::Part *> out;
            if (r && c.match != mp::Match::No)
                for (const mp::Part &p : r->parts)
                    if (p.choice && mp::partBytes(c.parts, p.match))
                        out.push_back(&p);
            return out;
        }
        // what an install writes with the choices as they are
        uint64_t chosenBytes(const Card &c, const mp::Recipe *r)
        {
            uint64_t n = c.bytes;
            for (const mp::Part *p : choices(c, r))
                if (const auto it = c.include.find(p->match); it != c.include.end() && !it->second)
                    n -= std::min(n, mp::partBytes(c.parts, p->match));
            return n;
        }
        // a choice starts on where the disk has room for it and the computer has the memory, and it is not installed from elsewhere
        void defaultChoices(App &app, Card &c, const mp::Recipe *r, uint64_t freeNow)
        {
            for (const mp::Part *p : choices(c, r))
                if (!c.include.count(p->match))
                {
                    c.include[p->match] = true;
                    const uint64_t need = chosenBytes(c, r);
                    c.include[p->match] = memoryEnough(*p) && installedElsewhere(app, r->id, p->match).empty() && (!freeNow || freeNow >= need + mi::diskReserve(need));
                }
        }

        std::vector<std::string> chosenInstallArgs(const Card &c, const mp::Recipe *r)
        {
            std::vector<std::string> a = {"install", launcher::pathText(c.file)};
            if (r && c.match != mp::Match::No)
            {
                const std::vector<std::string> extra = mp::recipeInstallArgs(*r);
                a.insert(a.end(), extra.begin(), extra.end());
                for (const mp::Part *p : choices(c, r))
                    if (const auto it = c.include.find(p->match); it != c.include.end() && !it->second)
                    {
                        a.push_back("--skip");
                        a.push_back(p->match);
                    }
            }
            return a;
        }

        void startInstall(App &app, const std::string &id, const std::vector<std::string> &args, const std::string &title)
        {
            g.runId = id;
            g.ran = true;
            g.lastArgs = args;
            g.lastTitle = title;
            app.startModsCommand(args, title);
        }

        void pickPackFile(const std::string &id, const mp::Recipe *r, bool folder)
        {
            const std::string key = id;
            if (shell.options.screenshot)
            { // a screenshot run never opens a panel: SA_LAUNCHER_PICK_FILE is the pick
                if (const fs::path picked = launcher::pathFrom(sa_env::strOr("SA_LAUNCHER_PICK_FILE")); !picked.empty())
                    chooseRecipe(g.cards[key], r, picked);
                return;
            }
            shell.pending = [key, r, folder] {
                fs::path picked;
                const bool ok = folder ? platform::openFolderDialog(picked, tr("Choose the unpacked pack's folder").c_str(), launcher::knownFolder(launcher::Folder::Downloads))
                                       : platform::openFileDialog(picked, tr("Choose the downloaded .zip").c_str(),
                                                                   {{tr("Mod pack (*.zip, *.7z, *.rar)").c_str(), "*.zip;*.7z;*.rar"}, {tr("All files").c_str(), "*"}});
                if (ok)
                    chooseRecipe(g.cards[key], r, picked);
            };
        }

        float ghostPad() { return px(18); } // a button's side padding (ui::buttonWidth): a ghost button's text sits this far inside it
        std::string freeText(uint64_t bytes) { return core::sizeText(double(bytes)); }
        // free space where the mods go: the mods folder may not exist yet, so the nearest folder that does
        uint64_t freeHere(App &app)
        {
            if (const uint64_t fake = uint64_t(std::max(0ll, sa_env::int64Or("SA_MODS_FREE_BYTES", 0))))
                return fake; // a test's full disk, as the installers read it
            std::error_code ec;
            fs::path where = fs::absolute(app.modsFolder(), ec);
            while (!fs::exists(where, ec) && where.has_parent_path() && where.parent_path() != where)
                where = where.parent_path();
            return launcher::freeBytes(where); // 0: not known (the lines that say it are left out)
        }

        std::string plainWhy(const std::string &code, const std::string &message)
        {
            if (code == "no_space")
                return message;
            if (code == "mod_unsafe")
                return tr("The file holds a path that could write outside the mods folder, so nothing was installed. Get the file again from the author.");
            if (code == "mod_bad_archive")
                return tr("The file is damaged or cut off (maybe the download did not finish). Download it again and choose it again.");
            if (code == "mod_too_big")
                return message.empty() ? tr("It is bigger than one install may be.") : message;
            if (code == "mod_empty")
                return tr("Nothing in it is a mod this game can use.");
            return message.empty() ? tr("The install stopped.") : message;
        }

        // ---- the progress panel ----------------------------------------------------------------------------------------
        struct StageRow
        {
            const char *id;
            const char *label;
        };

        // Always as high, whatever it says: Cancel is under it and must not move away from a press
        void progressPanel(App &app, Col &c)
        {
            static const StageRow rows[] = {{"check", TR_NOOP("Check the file")},
                                            {"space", TR_NOOP("Check the free space")},
                                            {"unpack", TR_NOOP("Unpack and sort")},
                                            {"sort", TR_NOOP("Put the mods in place")},
                                            {"finish", TR_NOOP("Finish")}};
            const launcher::Task *t = app.task.get();
            std::string current;
            std::set<std::string> done;
            if (t)
            {
                for (const auto &s : t->stages)
                {
                    if (s.end > 0)
                        done.insert(s.id);
                    else
                        current = s.id;
                }
            }
            const float rowH = px(26);
            for (const StageRow &r : rows)
            {
                const bool isDone = done.count(r.id) > 0, isNow = current == r.id;
                if (!c.dry)
                {
                    const float cx = c.x + px(11), cy = c.y + rowH * 0.5f;
                    if (isDone)
                        ui::checkMark(cx, cy, px(14), theme::kTeal, px(2));
                    else if (isNow)
                        ui::spinner(cx, cy, px(7), theme::kPink, px(2));
                    else
                        rect({cx - px(3), cy - px(3), px(6), px(6)}, theme::ink(0.18f), px(3));
                    ui::label(isNow ? kFontSemibold : kFontBody, px(theme::bodyText()), {c.x + px(30), c.y, c.w - px(30), rowH},
                              isNow ? theme::kText : isDone ? theme::kDim : theme::kFaint, tr(r.label));
                }
                c.y += rowH;
            }
            c.gap(px(6));
            // the numbers: MB of MB, n of m mods and the part's name (what tools/mods.py sends)
            const Json &p = t ? t->progress : Json();
            const double total = p["bytes_total"].num(), done_ = p["bytes_done"].num();
            const bool unpacking = current == "unpack";
            const bool sorting = current == "sort";
            float value = -1;
            if (unpacking && total > 0)
                value = float(done_ / total);
            else if (sorting && p["mods_total"].num() > 0)
                value = float(p["mods_done"].num() / p["mods_total"].num());
            if (!c.dry)
                ui::progressBar(ui::id("#packbar"), {c.x, c.y, c.w, px(8)}, value, theme::kPink, theme::kPinkHi);
            c.gap(px(16));
            std::string line;
            if (unpacking && total > 0)
                line = trf("{0} of {1}", {core::sizeText(done_), core::sizeText(total)});
            if ((unpacking || sorting) && p["mods_total"].num() > 1)
                line += (line.empty() ? "" : "   \xC2\xB7   ") + trf("Mod {0} of {1}", {std::to_string(int(std::min(p["mods_done"].num() + (p["mods_done"].num() < p["mods_total"].num() ? 1 : 0), p["mods_total"].num()))), std::to_string(int(p["mods_total"].num()))});
            if (!p["mod"].str().empty() && (unpacking || sorting))
                line += (line.empty() ? "" : "   \xC2\xB7   ") + p["mod"].str();
            const float lineH = px(theme::smallText()) * 1.6f;
            if (!c.dry)
                ui::label(kFontBody, px(theme::smallText()), {c.x, c.y, c.w, lineH}, theme::kDim, line);
            c.y += lineH;
        }

        // ---- the result ------------------------------------------------------------------------------------------------
        // The whole-game archives (gta3.img ...) of the installed mods that the game leaves alone because they hold too many files
        // (sa_mods.cpp: over 2000 and no img_full=1). Read once per result.
        const std::vector<std::string> &skippedArchives(const std::string &root, const Json &names)
        {
            static std::string read;
            static std::vector<std::string> out;
            std::string key = root;
            for (size_t i = 0; i < names.size(); ++i)
                key += "\n" + names[i].str();
            if (key == read)
                return out;
            read = key;
            out.clear();
            for (size_t i = 0; i < names.size(); ++i)
            {
                std::error_code ec;
                for (fs::recursive_directory_iterator it(sa_util::pathOf(root) / sa_util::pathOf(names[i].str()), ec), end; !ec && it != end; it.increment(ec))
                {
                    const std::string leaf = sa_util::u8(it->path().filename());
                    static const std::set<std::string> whole = {"gta3.img", "gta_int.img", "player.img", "cutscene.img", "cuts.img"};
                    if (!whole.count(core::lowerAscii(leaf)))
                        continue;
                    uint8_t h[8] = {};
                    std::ifstream in(it->path(), std::ios::binary);
                    if (in.read(reinterpret_cast<char *>(h), 8) && !std::memcmp(h, "VER2", 4) &&
                        (h[4] | h[5] << 8 | h[6] << 16 | uint32_t(h[7]) << 24) > 2000u)
                        out.push_back(leaf);
                }
            }
            return out;
        }

        void resultPanel(App &app, Col &c, const mp::Recipe *r)
        {
            const Json &res = app.modsResult;
            if (!app.modsError.empty() || (!app.modsErrorCode.empty() && !app.modsCancelled))
            {
                c.text(kFontSemibold, px(theme::bodyText()), theme::kRed, tr("It was not installed."));
                c.text(kFontBody, px(theme::bodyText()), theme::kText, plainWhy(app.modsErrorCode, app.modsError));
                return;
            }
            if (app.modsCancelled)
            {
                c.text(kFontSemibold, px(theme::bodyText()), theme::kAmber, tr("Stopped. Nothing was installed."));
                return;
            }
            if (!res.isObject())
                return;
            const size_t n = res["mods"].size();
            c.text(kFontSemibold, px(theme::bodyText() + 1), theme::kTeal, trn("{0} mod installed", "{0} mods installed", long(n)));
            std::string made;
            for (size_t i = 0; i < n && i < 6; ++i)
                made += (i ? ", " : "") + res["mods"][i].str();
            if (n > 6)
                made += " ...";
            c.text(kFontBody, px(theme::smallText()), theme::kDim, made, 1.3f);
            // what was left out, one line per reason that is the game's or ours; the PC game's own files (dozens in a full copy) are one line
            // that names the biggest
            struct Line
            {
                std::string what, why;
                double bytes = 0;
            };
            std::vector<Line> left;
            std::vector<std::pair<double, std::string>> game;
            const Json &all = res["left"];
            for (size_t i = 0; i < all.size(); ++i)
            {
                std::string what = all[i]["what"].str();
                if (!what.empty() && what.back() == '/')
                    what.pop_back();
                if (all[i]["why"].str().rfind("the PC game", 0) == 0)
                    game.emplace_back(all[i]["bytes"].num(), what);
                else
                    left.push_back({what, all[i]["why"].str(), all[i]["bytes"].num()});
            }
            std::sort(left.begin(), left.end(), [](const Line &a, const Line &b) { return a.bytes > b.bytes; });
            if (!game.empty())
            {
                std::sort(game.rbegin(), game.rend());
                Line g_{"", tr("the PC game's own files"), 0};
                for (size_t i = 0; i < game.size(); ++i)
                {
                    if (i < 4)
                        g_.what += (i ? ", " : "") + game[i].second;
                    g_.bytes += game[i].first;
                }
                if (game.size() > 4)
                    g_.what += " ...";
                left.push_back(g_);
            }
            for (size_t i = 0; i < res["notes"].size(); ++i) // the launcher's own installer: files of a kind the game never reads
                left.push_back({res["notes"][i].str(), "", 0});
            for (const std::string &archive : skippedArchives(app.mods["root"].str(), res["mods"]))
                left.push_back({archive, tr("holds too many files for the game"), 0});
            long unused = 0; // tools/mods.py keeps them with the mod and counts them
            for (size_t i = 0; i < n; ++i)
                for (size_t k = 0; k < app.mods["mods"].size(); ++k)
                    if (app.mods["mods"][k]["name"].str() == res["mods"][i].str())
                        unused += long(app.mods["mods"][k]["unsupported"].num());
            if (unused > 0)
                left.push_back({trn("{0} file the game cannot use", "{0} files the game cannot use", unused), "", 0});
            if (!left.empty())
            {
                c.gap(px(6));
                c.text(kFontSemibold, px(theme::bodyText()), theme::kText, trn("{0} thing left out", "{0} things left out", long(left.size())));
                for (size_t i = 0; i < left.size() && i < 8; ++i)
                {
                    std::string why = left[i].why;
                    if (why.rfind("native PC code", 0) == 0)
                        why = tr("PC programs cannot run here");
                    else if (why.find("Mod Loader") != std::string::npos)
                        why = tr("the PC mod loader's own files");
                    else if (why == "not chosen")
                        why = tr("your choice");
                    c.text(kFontBody, px(theme::smallText()), theme::kDim,
                           "\xE2\x80\xA2 " + left[i].what + (left[i].bytes > 0 ? " (" + core::sizeText(left[i].bytes) + ")" : "") + (why.empty() ? "" : ": " + why), 1.3f);
                }
            }
            const Json &off = res["left_off"];
            if (off.size() > 0)
            {
                c.gap(px(6));
                std::string names;
                for (size_t i = 0; i < off.size(); ++i)
                    names += (i ? ", " : "") + off[i].str();
                c.text(kFontSemibold, px(theme::bodyText()), theme::kAmber, trf("Switched off: {0}", {names}));
                std::string note;
                if (r)
                    for (const mp::Part &p : r->parts)
                        if (const std::string text = p.leaveOff ? tr(p.note) : std::string(); !text.empty() && note.find(text) == std::string::npos) // once for all parts
                            note += (note.empty() ? "" : " ") + text;
                if (!note.empty())
                    c.text(kFontBody, px(theme::smallText()), theme::kDim, note, 1.3f);
            }
            const Json &replaced = res["replaced"];
            if (replaced.size() > 0)
                c.text(kFontBody, px(theme::smallText()), theme::kDim, trf("Replaced: {0} older parts, now in the mods-removed folder.", {std::to_string(replaced.size())}), 1.3f);
        }

        // ---- one card --------------------------------------------------------------------------------------------------
        // The row: what is always there. A press opens or closes the card.
        // on again: without the parts that were off before, or that the recipe left off (`left_off`, src/core/mods/mod_pack.h)
        void switchParts(App &app, const std::vector<const Json *> &parts, bool anyOn, const std::string &name)
        {
            std::vector<std::string> all, back;
            for (const Json *p : parts)
            {
                all.push_back(commandName(*p));
                if (!(*p)["left_off"].boolean())
                    back.push_back(all.back());
            }
            const std::vector<std::string> &names = anyOn || back.empty() ? all : back;
            std::vector<std::string> args = {anyOn ? "disable" : "enable"};
            args.insert(args.end(), names.begin(), names.end());
            app.startModsCommand(args, anyOn ? trf("Turning off {0}", {name}) : trf("Turning on {0}", {name}));
        }

        void recipeRow(App &app, Col &c, const mp::Recipe *r, Card &cd, const std::string &id, Rect box, const std::vector<const Json *> &parts, bool open, bool running)
        {
            const bool narrow = box.w < px(560);
            const float lead = px(28), top = c.y; // the arrow's room
            const std::string name = r ? r->name : tr("Another pack");
            const std::string badge = r ? mp::recipeBadge(*r) : std::string();
            const float badgeW = r ? badgeColumn() : 0;
            const std::string kind = !r ? std::string() : !r->tag.empty() ? r->tag : !r->mod ? tr("Pack") : std::string();
            const float kindW = kind.empty() ? 0 : ui::pillWidth(kind) + px(14); // with the gap after it
            const std::string get = tr("Get");
            const float ctlW = !r ? 0 : std::max(px(56), ui::buttonWidth(get)) + px(12);
            const float nameW = c.w - lead - ctlW - (narrow || !r ? 0 : badgeW + kindW + px(12));
            std::string by;
            for (size_t i = 0; r && i < r->authors.size(); ++i)
                by += (i ? ", " : "") + r->authors[i];
            std::string under = r ? trf("by {0}", {by}) : tr("A .zip, .7z, .rar or folder with mods, or a PC game folder");
            if (r && g.sort == cv::Sort::Size) // what the rows are sorted by
                under += "  \xC2\xB7  " + (r->downloadMb > 0 ? mp::recipeMbText(r->downloadMb) : tr("size not known"));
            int on = 0;
            for (const Json *p : parts)
                on += (*p)["enabled"].boolean();
            const std::string state = running                   ? tr("Installing")
                                      : parts.empty()           ? std::string() // "Get" says it
                                      : on == int(parts.size()) ? tr("Installed")
                                      : on == 0                 ? tr("Installed, switched off")
                                                                : trf("Installed, {0} of {1} on", {std::to_string(on), std::to_string(parts.size())});
            const Color stateC = parts.empty() ? theme::kFaint : on ? theme::kTeal : theme::kDim;
            const float small = px(theme::smallText());
            const float nameH = ui::paragraphHeight(kFontSemibold, px(theme::kHeading), nameW, name, 1.25f);
            const float underH = ui::paragraphHeight(kFontBody, small, c.w - lead - ctlW, under, 1.3f);
            const float stateH = r && (narrow || !state.empty()) ? px(24) : 0;
            const float h = std::max(px(theme::tap(44)), nameH + underH + stateH);
            if (!c.dry)
            {
                if (ui::foldRow("#row" + id, {box.x, box.y, box.w - ctlW - (r ? px(12) : 0), h + (top - box.y) * 2}, c.x + px(8), open))
                    cd.open = !cd.open;
                float y = top;
                const float mid = top + h * 0.5f; // the mark, the chip and Get / the switch: centred on the header
                ui::paragraph(kFontSemibold, px(theme::kHeading), {c.x + lead, y, nameW, 0}, theme::kText, name, 1.25f);
                if (r && !narrow)
                {
                    badgeLabel(c.x + c.w - ctlW - badgeW, mid, badge);
                    if (!kind.empty())
                        ui::pill({c.x + c.w - ctlW - badgeW - kindW, mid - px(12), kindW - px(14), px(24)}, kind, theme::kDim);
                }
                if (r && !running)
                {
                    const float right = c.x + c.w;
                    if (parts.empty())
                    {
                        const float w = ui::buttonWidth(get);
                        if (ui::button(get, {right - w, mid - px(theme::tap(36)) * 0.5f, w, px(theme::tap(36))}, ButtonStyle::Secondary))
                            cd.open = true; // the steps: the author's page, then the file
                    }
                    else
                    {
                        bool value = on > 0;
                        if (ui::toggle("#cat-on", {right - px(44), mid - px(24), px(44), px(48)}, value, app.takes()))
                            switchParts(app, parts, on > 0, name);
                    }
                }
                y += nameH;
                ui::paragraph(kFontBody, small, {c.x + lead, y, c.w - lead - ctlW, 0}, theme::kDim, under, 1.3f);
                y += underH;
                float x = c.x + lead;
                if (stateH > 0 && narrow)
                {
                    x += badgeLabel(x, y + px(13), badge) + px(12);
                    if (!kind.empty())
                    {
                        ui::pill({x, y + px(2), kindW - px(14), px(22)}, kind, theme::kDim);
                        x += kindW;
                    }
                }
                if (stateH > 0)
                    ui::label(kFontSemibold, small, {x, y, c.x + c.w - x, px(24)}, stateC, state);
            }
            c.y += h;
        }

        // `r` null: the card for any other pack. Returns its height. dry: nothing drawn or pressed.
        float packCard(App &app, const mp::Recipe *r, Card &cd, const std::string &id, Rect box, bool dry)
        {
            const float pad = px(16);
            Col c{dry, box.x + pad, box.w - pad * 2, box.y + px(12)};
            const bool idle = app.takes() || demoOn();
            const bool running = (!demoOn() || g.demoState == "progress") && app.modsBusy() && !(app.reading() && app.takes()) && g.ran && g.runId == id;
            const bool showResult = g.ran && g.runId == id && !running && app.takes();
            // the installed parts: of the recipe's pack, or (any other pack) of the pack the last install here made
            const std::string otherPack = (!r && g.ran && g.runId == id && app.modsResult.isObject()) ? app.modsResult["pack"].str() : std::string();
            const std::string packKey = r ? r->id : otherPack;
            std::vector<const Json *> parts = installedParts(app, packKey, r != nullptr);
            if (running)
                parts.clear(); // they appear one by one: nothing above Cancel may move
            const std::string name = r ? r->name : tr("Another pack");
            const bool open = cd.open || running;
            recipeRow(app, c, r, cd, id, box, parts, open, running);
            if (!open)
                return c.y - box.y + px(12);
            c.gap(px(12));
            if (r)
            {
                c.text(kFontBody, px(theme::bodyText()), theme::kText, tr(r->summary));
                if (r->wholeArchive)
                    c.text(kFontBody, px(theme::smallText()), theme::kDim, tr("Uses the mod's full game archive when available."), 1.3f);
                for (const std::string &part : r->archiveOf)
                    c.text(kFontBody, px(theme::smallText()), theme::kDim, trf("Uses the full game archive for {0} when available.", {part}), 1.3f);
                if (!r->knownIssues.empty())
                {
                    c.text(kFontSemibold, px(theme::smallText()), theme::kText, tr("Known problems"), 1.3f);
                    for (const std::string &issue : r->knownIssues)
                        c.text(kFontBody, px(theme::smallText()), theme::kDim, "\xE2\x80\xA2 " + tr(issue), 1.3f);
                }
                c.y = addonRows(app, *r, {c.x, c.y, c.w, 0}, c.y, dry, &cd.partFolders);
                for (const auto &nv : r->never)
                    c.text(kFontBody, px(theme::smallText()), theme::kDim, trf("Not installed: {0}. {1}", {tr(nv.first), tr(nv.second)}), 1.3f);
                std::string facts;
                auto fact = [&](const std::string &t) { facts += (facts.empty() ? "" : "  \xC2\xB7  ") + t; };
                if (r->downloadMb > 0)
                    fact(trf("Download: {0}", {mp::recipeMbText(r->downloadMb)}));
                if (r->unpackedMb > 0)
                    fact(trf("On the disk: {0}", {mp::recipeMbText(r->unpackedMb)}));
                for (const mp::Part &p : r->parts)
                    if (p.choice && r->unpackedMb > 0)
                        fact(trf("with {0}: {1}", {p.match, mp::recipeMbText(r->unpackedMb + p.unpackedMb)}));
                if (!facts.empty())
                    c.text(kFontBody, px(theme::smallText()), theme::kDim, facts, 1.3f);
                // a phone copies the chosen file into the app before it is unpacked
                const long needMb = r->unpackedMb + (phone() ? std::max(0l, long(r->downloadMb)) : 0);
                if (phone() && r->downloadMb > 0 && r->unpackedMb > 0)
                    c.text(kFontBody, px(theme::smallText()), theme::kDim, trf("To install it, have about {0} free: the app copies the file first.", {mp::recipeMbText(needMb)}), 1.3f);
                const uint64_t freeNow = freeHere(app);
                if (freeNow > 0 && r->unpackedMb > 0 && freeNow < mbBytes(needMb))
                    c.text(kFontBody, px(theme::smallText()), theme::kRed, trf("Only {0} is free.", {freeText(freeNow)}), 1.3f);
                // the parts, one line each, and who made them
                c.gap(px(4));
                const std::string label = cd.details ? tr("Hide details") : tr("Details");
                if (!dry)
                    ui::pushId("#details" + id);
                if (!dry && ui::button(label, {c.x - ghostPad(), c.y, ui::buttonWidth(label), px(theme::tap(32))}, ButtonStyle::Ghost, 0, true))
                    cd.details = !cd.details;
                if (!dry)
                    ui::popId();
                c.y += px(theme::tap(32)) + px(4);
                auto line = [&](Color dot, Color ink, const std::string &t) {
                    const float h = ui::paragraphHeight(kFontBody, px(theme::smallText()), c.w - px(14), t, 1.3f);
                    if (!dry)
                    {
                        rect({c.x, c.y + px(5), px(6), px(6)}, dot, px(3));
                        ui::paragraph(kFontBody, px(theme::smallText()), {c.x + px(14), c.y, c.w - px(14), 0}, ink, t, 1.3f);
                    }
                    c.y += h + px(3);
                };
                if (cd.details)
                {
                    if (!r->version.empty())
                        c.text(kFontBody, px(theme::smallText()), theme::kDim, tr("Version") + " " + r->version, 1.3f);
                    // a part with something to say has a line of its own; the others share one line for each status
                    auto names = [&](const char *status) {
                        std::string all;
                        for (const mp::Part &p : r->parts)
                            if (p.status == status && p.note.empty() && !p.match.empty() && !mp::addonPart(p))
                                all += (all.empty() ? "" : ", ") + p.match;
                        if (!all.empty())
                            line(partStatusColor(status), theme::kText, statusWord(status) + ": " + all);
                    };
                    names("works");
                    names("partly");
                    for (const mp::Part &p : r->parts)
                        if (!p.note.empty() && !mp::addonPart(p)) // the add-ons are listed above
                            line(partStatusColor(p.status), theme::kText, (p.match.empty() ? tr("Everything else") : p.match) + ": " + tr(p.note));
                    names("not_yet");
                    names("untested");
                    if (!r->performanceNote.empty())
                        c.text(kFontBody, px(theme::smallText()), theme::kDim, tr(r->performanceNote), 1.3f);
                    for (const auto &pl : r->platforms)
                        if (!phone() && pl.first == platformKey() && pl.second == "untested" && mp::recipeBadge(*r) != "untested")
                            c.text(kFontBody, px(theme::smallText()), theme::kDim, tr("Not tried on this kind of computer yet."), 1.3f);
                    if (!r->credits.empty())
                        c.text(kFontBody, px(theme::smallText()), theme::kDim, tr(r->credits), 1.3f);
                }
            }
            c.gap(px(8));

            // ---- installed now
            if (!parts.empty())
            {
                int on = 0;
                for (const Json *p : parts)
                    on += (*p)["enabled"].boolean();
                if (!dry)
                    ui::pushId("#inst" + id);
                float x = c.x;
                auto small = [&](const std::string &label, ButtonStyle st, bool enabled) {
                    const float w = ui::buttonWidth(label);
                    if (x > c.x && x + w > c.x + c.w)
                    {
                        x = c.x;
                        c.y += px(theme::tap(36)) + px(6);
                    }
                    // a ghost button has no box of its own: its text starts where the page's text does
                    const float lead = st == ButtonStyle::Ghost && x == c.x ? ghostPad() : 0;
                    const bool hit = !dry && ui::button(label, {x - lead, c.y, w, px(theme::tap(36))}, st, 0, enabled);
                    x += w - lead + px(8);
                    return hit;
                };
                const bool one = r && r->mod; // the words of one mod, not of a pack
                if (!r && small(on > 0 ? tr("Switch the pack off") : tr("Switch the pack on"), ButtonStyle::Secondary, idle))
                    switchParts(app, parts, on > 0, name);
                const std::string rem = cd.confirmRemove ? tr("Really remove it?") : one ? tr("Remove the mod") : tr("Remove the pack");
                if (small(rem, cd.confirmRemove ? ButtonStyle::Danger : ButtonStyle::Ghost, idle))
                {
                    if (cd.confirmRemove)
                    {
                        cd.confirmRemove = false;
                        app.startModsCommand({"remove-pack", packKey}, trf("Removing {0}", {name}));
                    }
                    else
                        cd.confirmRemove = true;
                }
                c.y += px(theme::tap(36)) + px(4);
                if (!dry)
                    ui::popId();
                if (cd.confirmRemove)
                    c.text(kFontBody, px(theme::smallText()), theme::kDim, tr("Its mods move to the mods-removed folder. Delete that folder to free the space."), 1.3f);
                c.gap(px(8));
            }

            // ---- the steps
            auto stepHead = [&](int n, const std::string &title) {
                if (!dry)
                {
                    rect({c.x, c.y + px(1), px(22), px(22)}, withAlpha(theme::kPink, 0.18f), px(11));
                    ui::label(kFontSemibold, px(12.5f), {c.x, c.y + px(1), px(22), px(22)}, theme::kPink, std::to_string(n), ui::Align::Centre);
                    ui::label(kFontSemibold, px(theme::bodyText()), {c.x + px(32), c.y, c.w - px(32), px(24)}, theme::kText, title);
                }
                c.y += px(28);
            };
            Col indent = c;
            auto sub = [&] { indent = c; indent.x = c.x + px(32); indent.w = c.w - px(32); };

            // 1. the page it comes from; the link is readable before it is opened
            if (r)
            {
                stepHead(1, tr("Download it"));
                sub();
                indent.y = c.y;
                if (!dry)
                    ui::pushId("#page" + id);
                const std::string b = r->page.empty() ? tr("Copy the name to search for") : r->authorPage ? tr("Open the author's page") : tr("Open the mod's page");
                const char32_t icon = r->page.empty() ? 0 : theme::icon::kOpen;
                if (!dry && ui::button(b, {indent.x, indent.y, ui::buttonWidth(b, icon), px(theme::tap(36))}, ButtonStyle::Secondary, icon, true))
                {
                    if (!r->page.empty())
                        launcher::openUrl(r->page);
                    else
                    {
                        launcher::copyText(r->name);
                        toast(tr("Copied."));
                    }
                }
                if (!dry)
                    ui::popId();
                indent.y += px(theme::tap(36)) + px(4);
                if (!r->page.empty())
                    indent.text(kFontBody, px(theme::smallText() - 0.5f), theme::kFaint, r->page.substr(r->page.find("//") + 2), 1.3f);
                if (!r->pageNote.empty()) // where the download is on that page
                    indent.text(kFontBody, px(theme::smallText()), theme::kDim, tr(r->pageNote), 1.3f);
                c.y = indent.y + px(8);
            }

            // 2. choose the file. A phone's copy of it is gone once it is installed (launcher/model/mods_native.cpp)
            if (std::error_code ec; phone() && showResult && !demoOn() && !cd.file.empty() && !fs::exists(cd.file, ec))
                cd.file.clear();
            stepHead(r ? 2 : 1, tr("Choose the file"));
            sub();
            indent.y = c.y;
            {
                if (!dry)
                    ui::pushId("#choose" + id);
                float x = indent.x;
                auto btn = [&](const std::string &label, char32_t icon, ButtonStyle st, bool enabled) {
                    const float w = ui::buttonWidth(label, icon);
                    if (x > indent.x && x + w > indent.x + indent.w)
                    {
                        x = indent.x;
                        indent.y += px(theme::tap(36)) + px(6);
                    }
                    const bool hit = !dry && ui::button(label, {x, indent.y, w, px(theme::tap(36))}, st, icon, enabled);
                    x += w + px(8);
                    return hit;
                };
                if (btn(tr("Choose a file..."), theme::icon::kOpenFile, ButtonStyle::Secondary, idle))
                {
                    g.touched = id;
                    pickPackFile(id, r, false);
                }
                if (btn(tr("Choose a folder..."), theme::icon::kFolder, ButtonStyle::Secondary, idle))
                {
                    g.touched = id;
                    pickPackFile(id, r, true);
                }
                if (r && launcher::caps().hasFileManager && btn(tr("Look in Downloads"), theme::icon::kSearch, ButtonStyle::Ghost, idle))
                {
                    g.touched = id;
                    cd.looked = true;
                    cd.found = mp::findInDownloads(mp::downloadsFolder(), *r);
                }
                indent.y += px(theme::tap(36)) + px(6);
                if (!dry)
                    ui::popId();
                if (cd.file.empty() && !phone())
                    indent.text(kFontBody, px(theme::smallText()), theme::kDim, tr("Or drop it on this window."), 1.3f);
            }
            if (r && cd.looked)
            {
                if (cd.found.empty())
                    indent.text(kFontBody, px(theme::smallText()), theme::kDim, tr("No file with its name in Downloads."), 1.3f);
                else
                {
                    for (size_t i = 0; i < cd.found.size() && i < 3; ++i)
                    {
                        const std::string label = launcher::pathText(cd.found[i].filename());
                        if (!dry)
                            ui::pushId(7700 + int(i));
                        if (!dry && ui::button(label, {indent.x, indent.y, std::min(indent.w, ui::buttonWidth(label)), px(theme::tap(34))}, ButtonStyle::Secondary, 0, true))
                        {
                            chooseRecipe(cd, r, cd.found[i]);
                            cd.looked = false;
                        }
                        if (!dry)
                            ui::popId();
                        indent.y += px(theme::tap(34)) + px(4);
                    }
                }
            }
            if (!cd.file.empty())
            {
                const std::string fileLine = launcher::pathText(cd.file.filename()) + (cd.readable ? "  \xC2\xB7  " + core::sizeText(double(cd.size)) : "");
                indent.text(kFontSemibold, px(theme::smallText()), theme::kText, fileLine, 1.3f);
                if (!cd.readable)
                    indent.text(kFontBody, px(theme::smallText()), theme::kAmber,
                                cd.problem.empty() ? tr("It can't be read. Download it again, or choose the unpacked folder.") : trf("Can't open it: {0}", {cd.problem}),
                                1.3f);
                else if (r && cd.match != mp::Match::No)
                    indent.text(kFontBody, px(theme::smallText()), theme::kTeal, trf("Recognised: {0}", {r->name}), 1.3f);
                else if (r)
                    indent.text(kFontBody, px(theme::smallText()), theme::kAmber, r->mod ? tr("It does not look like this mod. It will be installed like any other mod.")
                                       : tr("It does not look like this pack. It will be installed like any other mod."), 1.3f);
            }
            c.y = indent.y + px(8);

            // 3. install, once there is something to install
            if (cd.file.empty() && !running && !showResult)
            {
                return c.y - box.y + px(4);
            }
            stepHead(r ? 3 : 2, tr("Install"));
            sub();
            indent.y = c.y;
            if (running)
            {
                progressPanel(app, indent);
                indent.gap(px(8));
                if (!dry)
                    ui::pushId("#cancel" + id);
                const std::string b = tr("Cancel");
                if (!dry && ui::button(b, {indent.x, indent.y, ui::buttonWidth(b, theme::icon::kCancel), px(theme::tap(36))}, ButtonStyle::Danger, theme::icon::kCancel, true))
                    app.cancelTask();
                if (!dry)
                    ui::popId();
                indent.y += px(theme::tap(36)) + px(4);
            }
            else
            {
                const bool update = !parts.empty() && r && !r->version.empty() && (*parts[0])["pack_version"].str() != r->version;
                std::string label = !parts.empty() ? (update ? (r->mod ? tr("Update the mod") : tr("Update the pack")) : tr("Install again")) : tr("Install");
                const uint64_t freeNow = cd.file.empty() ? 0 : freeHere(app);
                defaultChoices(app, cd, r, freeNow);
                const uint64_t need = cd.readable ? chosenBytes(cd, r) : 0;
                const bool room = !freeNow || freeNow >= need + mi::diskReserve(need);
                const bool can = idle && !cd.file.empty() && cd.readable && room;
                // what it takes, and a switch for a very large part, before anything is pressed
                if (!cd.file.empty() && cd.readable)
                {
                    for (const mp::Part *p : choices(cd, r))
                    {
                        const std::string title = trf("Include {0}", {p->match});
                        const std::string elsewhere = installedElsewhere(app, r->id, p->match);
                        std::string detail = trf("{0} more on the disk.", {core::sizeText(double(mp::partBytes(cd.parts, p->match)))});
                        if (!p->note.empty())
                            detail = tr(p->note) + " " + detail;
                        if (const std::string names = partFolderNames(cd.partFolders, *p); !names.empty())
                            detail += " " + trf("Folders in the selected file: {0}", {names});
                        if (p->memoryMb > 0)
                            detail += " " + trf("Needs {0} of memory.", {mp::recipeMbText(p->memoryMb)});
                        if (!memoryEnough(*p))
                            detail += " " + memoryHere();
                        if (!elsewhere.empty())
                            detail += " " + trf("Already installed: {0}. Switch this on to replace it.", {elsewhere});
                        const float switchW = px(44), gapW = px(12), textW = indent.w - switchW - gapW;
                        const float rowH = px(theme::tap(28));
                        if (!dry)
                        {
                            ui::label(kFontSemibold, px(theme::bodyText()), {indent.x + switchW + gapW, indent.y, textW, rowH}, theme::kText, title);
                            ui::toggle("#include " + p->match + id, {indent.x, indent.y, switchW, rowH}, cd.include[p->match], idle);
                            ui::paragraph(kFontBody, px(theme::smallText()), {indent.x + switchW + gapW, indent.y + rowH, textW, 0},
                                          memoryEnough(*p) && elsewhere.empty() ? theme::kDim : theme::kAmber, detail, 1.3f);
                        }
                        indent.y += rowH + ui::paragraphHeight(kFontBody, px(theme::smallText()), textW, detail, 1.3f);
                        if (!memoryEnough(*p) && cd.include[p->match])
                        {
                            Col warn{dry, indent.x + switchW + gapW, textW, indent.y};
                            warn.text(kFontBody, px(theme::smallText()), theme::kAmber, tr("The game can become slow or close by itself."), 1.3f);
                            indent.y = warn.y;
                        }
                        indent.gap(px(8));
                    }
                    if (need > 0)
                        indent.text(kFontBody, px(theme::smallText()), room ? theme::kText : theme::kRed,
                                    !freeNow ? trf("On the disk: {0}", {core::sizeText(double(need))})
                                    : room   ? trf("Takes {0}. Free: {1}.", {core::sizeText(double(need)), freeText(freeNow)})
                                             : trf("Takes {0} and {1} to spare. Only {2} is free.",
                                                   {core::sizeText(double(need)), core::sizeText(double(mi::diskReserve(need))), freeText(freeNow)}), 1.3f);
                    const bool asked = !choices(cd, r).empty(); // the switch above says it for the part that needs it
                    if (const long memory = memoryForMb(need); !asked && memory && computerMemory() && computerMemory() < mbBytes(memory) / 10 * 9)
                        indent.text(kFontBody, px(theme::smallText()), theme::kAmber,
                                    trf("Needs {0} of memory.", {mp::recipeMbText(memory)}) + " " + memoryHere() + " " +
                                        tr("The game can become slow or close by itself."), 1.3f);
                    if (const std::string where = r && !asked && cd.match != mp::Match::No ? installedElsewhere(app, *r) : std::string(); !where.empty())
                        indent.text(kFontBody, px(theme::smallText()), theme::kAmber, trf("Already installed: {0}. This replaces it.", {where}), 1.3f);
                    indent.gap(px(4));
                }
                if (!dry)
                    ui::pushId("#go" + id);
                if (!dry && ui::button(label, {indent.x, indent.y, ui::buttonWidth(label, theme::icon::kDownload), px(theme::tap(38))}, ButtonStyle::Primary, theme::icon::kDownload, can))
                {
                    g.touched = id;
                    startInstall(app, id, chosenInstallArgs(cd, r), trf("Installing {0}", {name}));
                    cd.confirmRemove = false;
                }
                const bool offerAgain = showResult && !app.modsError.empty() && !g.lastArgs.empty();
                const std::string again = tr("Try again");
                // on a narrow page "Try again" goes under Install instead of off the edge
                const bool underneath = offerAgain && ui::buttonWidth(label, theme::icon::kDownload) + px(8) + ui::buttonWidth(again) > indent.w;
                if (!dry && offerAgain)
                {
                    const Rect where = underneath ? Rect{indent.x, indent.y + px(theme::tap(38)) + px(6), ui::buttonWidth(again), px(theme::tap(38))}
                                                  : Rect{indent.x + ui::buttonWidth(label, theme::icon::kDownload) + px(8), indent.y, ui::buttonWidth(again), px(theme::tap(38))};
                    if (ui::button(again, where, ButtonStyle::Secondary, 0, idle))
                        startInstall(app, id, g.lastArgs, g.lastTitle);
                }
                if (underneath)
                    indent.y += px(theme::tap(38)) + px(6);
                if (!dry)
                    ui::popId();
                indent.y += px(theme::tap(38)) + px(6);
            }
            c.y = indent.y;

            // ---- the result
            if (showResult && !running && (g.ran))
            {
                c.gap(px(10));
                if (!dry)
                    rect({c.x, c.y, c.w, 1}, theme::ink(0.08f));
                c.gap(px(10));
                resultPanel(app, c, r);
                if (app.modsError.empty() && !app.modsCancelled && app.modsResult.isObject())
                {
                    c.gap(px(8));
                    if (!dry)
                        ui::pushId("#res" + id);
                    const std::string play_ = tr("Start the game");
                    if (!dry && ui::button(play_, {c.x, c.y, ui::buttonWidth(play_, theme::icon::kPlay), px(theme::tap(38))}, ButtonStyle::Primary, theme::icon::kPlay,
                                           canPlay(app) && !app.gameRunning && idle))
                        play(app);
                    if (!dry)
                        ui::popId();
                    c.y += px(theme::tap(38));
                }
            }
            return c.y - box.y + pad;
        }
    }

    std::string whyNotInstalled(const std::string &code, const std::string &message) { return plainWhy(code, message); }

    float addonRows(App &app, const mp::Recipe &recipe, Rect r, float y, bool dry,
                    const std::map<std::string, std::vector<std::string>> *folders)
    {
        const Json &list = app.mods["mods"];
        const float small = px(theme::smallText());
        std::vector<const mp::Part *> addons;
        for (const bool untested : {false, true})
            for (const mp::Part &p : recipe.parts)
                if (mp::addonPart(p) && mp::untestedAddon(p) == untested)
                    addons.push_back(&p);
        for (size_t i = 0; i < addons.size(); ++i)
        {
            const mp::Part &p = *addons[i];
            const bool untested = mp::untestedAddon(p);
            if (i == 0 || untested != mp::untestedAddon(*addons[i - 1]))
            {
                y += px(4);
                const std::string heading = untested ? tr("Untested add-ons") : tr("Add-ons for another mod");
                const float h = ui::paragraphHeight(kFontSemibold, small, r.w, heading, 1.3f);
                if (!dry)
                    ui::paragraph(kFontSemibold, small, {r.x, y, r.w, 0}, theme::kText, heading, 1.3f);
                y += h + px(4);
            }
            const Json *mod = nullptr;
            for (size_t k = 0; k < list.size(); ++k)
                if (list[k]["pack_id"].str() == recipe.id && mp::partOfFolder(recipe, list[k]["name"].str()) == &p)
                    mod = &list[k];
            const float control = mod ? px(theme::tap(44)) + px(8) : 0.0f;
            const float textW = std::max(px(32), r.w - control - px(14));
            const float top = y + px(4);
            const std::string title = p.match + (untested ? "  ·  " + tr("Not tried yet") : "");
            const std::string with = p.onlyWith.empty() ? "" : untested ? trf("Only with {0}", {p.onlyWith}) : trf("Works, only with {0}", {p.onlyWith});
            const std::string names = folders ? partFolderNames(*folders, p) : std::string();
            float ty = top;
            auto text = [&](Font font, Color color, const std::string &s) {
                if (s.empty())
                    return;
                const float h = ui::paragraphHeight(font, small, textW, s, 1.3f);
                if (!dry)
                    ui::paragraph(font, small, {r.x + px(14), ty, textW, 0}, color, s, 1.3f);
                ty += h;
            };
            text(kFontSemibold, theme::kText, title);
            if (p.leaveOff)
                text(kFontBody, theme::kDim, tr("Off at first"));
            text(kFontBody, theme::kDim, with);
            text(kFontBody, theme::kDim, tr(p.note));
            if (!names.empty())
                text(kFontBody, theme::kDim, trf("Folders in the selected file: {0}", {names}));
            if (!dry)
            {
                drawIcon(kFontIcons, px(13), r.x + px(5), top + px(10), untested ? theme::kAmber : theme::kTeal,
                         untested ? theme::icon::kInfo : theme::icon::kCheck);
                if (mod)
                {
                    ui::pushId("#addon" + recipe.id);
                    bool on = (*mod)["enabled"].boolean();
                    if (ui::toggle("#on" + p.match, {r.right() - px(theme::tap(44)), top, px(theme::tap(44)), px(theme::tap(44))}, on, app.takes()))
                        app.startModsCommand({on ? "enable" : "disable", commandName(*mod)}, on ? trf("Turning on {0}", {p.match}) : trf("Turning off {0}", {p.match}));
                    ui::popId();
                }
            }
            y = std::max(ty, top + (mod ? px(theme::tap(44)) : 0.0f)) + px(6);
        }
        return addons.empty() ? y : y + px(8);
    }

    bool installShown() { return g.ran; }

    void cannedState(const std::string &full)
    {
        // "chosen", or "chosen:rosa-project-evolved" for another card than the big pack's; "closed": the rows
        const size_t colon = full.find(':');
        const std::string state = full.substr(0, colon);
        g.demoActive = !state.empty(); // "": the page itself, pressed by a test
        g.demoState = state;
        App &app = *shell.app;
        const std::string id = colon == std::string::npos ? "tde-20th-anniversary" : full.substr(colon + 1);
        const mp::Recipe *r = mp::recipeById(id);
        const bool big = id == "tde-20th-anniversary";
        if (!state.empty() && state != "closed")
            g.cards[state == "unknown" ? "" : id].open = true;
        auto file = [&](const std::string &key, bool recognise) {
            Card &c = g.cards[key];
            c.file = fs::path(big ? "/Users/me/Downloads/True Definitive Edition 2.0.2.zip" : "/Users/me/Downloads/RoSA Project Evolved.7z");
            c.readable = true;
            c.size = big ? 12ll << 30 : 5ll << 30;
            c.names = !big ? std::vector<std::string>{"RoSA Project Evolved/Exterior/Files/models/rosa_evolved_a.img", "RoSA Project Evolved/Interior/Files/models/gta_int.img"}
                           : std::vector<std::string>{"modloader/Proper Fixes/a.dff", "modloader/Proper Vehicles Retex/b.dff", "modloader/RoSA Project Evolved/c.img", "models/a.txd",
                       "audio/a.dat", "gta_sa.exe", "CLEO/a.cs"};
            if (!big)
                c.parts = mp::packParts(c.names, {uint64_t(8700) << 20, uint64_t(2250) << 20}, c.bytes);
            else
                c.parts = mp::packParts(c.names, {700u << 20, 2300u << 20, uint64_t(11180) << 20, 1 << 20, 1 << 20, 1 << 20, 1 << 20}, c.bytes);
            if (recognise && r)
                classifyChosen(c, r);
            g.touched = key;
        };
        if (state == "chosen" || state == "progress" || state == "installed" || state == "result" || state == "error" || state == "open")
            file(id, true);
        if (state == "unknown")
            file("", false);
        if (state == "open")
            g.cards[id].details = true;
        if (state == "installed" || state == "result")
        {
            bool ok = false;
            app.mods = Json::parse(
                "{\"inbox\": [], \"mods\": ["
                "{\"name\": \"Proper Fixes\", \"title\": \"Proper Fixes\", \"enabled\": false, \"kinds\": [\"model\"], \"files\": 120, \"size\": 90000000, \"pack\": \"True Definitive Edition for GTA San Andreas (20th Anniversary)\", \"pack_id\": \"tde-20th-anniversary\", \"pack_version\": \"2.0.2\", \"conflicts\": [], \"priority\": 50},"
                "{\"name\": \"Proper Vehicles Retex\", \"title\": \"Proper Vehicles Retex\", \"enabled\": true, \"kinds\": [\"model\"], \"files\": 900, \"size\": 900000000, \"pack\": \"True Definitive Edition for GTA San Andreas (20th Anniversary)\", \"pack_id\": \"tde-20th-anniversary\", \"pack_version\": \"2.0.2\", \"conflicts\": [], \"priority\": 70},"
                "{\"name\": \"Proper Player Retex\", \"title\": \"Proper Player Retex\", \"enabled\": true, \"kinds\": [\"model\"], \"files\": 300, \"size\": 300000000, \"pack\": \"True Definitive Edition for GTA San Andreas (20th Anniversary)\", \"pack_id\": \"tde-20th-anniversary\", \"pack_version\": \"2.0.2\", \"conflicts\": [], \"priority\": 50}"
                "]}", &ok);
        }
        if (state == "result" && big)
        {
            bool ok = false;
            app.modsResult = Json::parse(
                "{\"result\": \"ok\", \"command\": \"install\", \"mods\": [\"Proper Fixes\", \"Proper Vehicles Retex\", \"Proper Player Retex\"], \"left_off\": [\"Proper Fixes\"], \"replaced\": [],"
                "\"left\": [{\"what\": \"models/\", \"files\": 4000, \"bytes\": 3221225472, \"why\": \"the PC game's own files (the game uses its disc's)\"},"
                "{\"what\": \"PC plug-ins (.asi .dll .exe .cleo)\", \"files\": 214, \"bytes\": 52428800, \"why\": \"native PC code never runs here\"},"
                "{\"what\": \"modloader/RoSA Project Evolved\", \"files\": 136, \"bytes\": 11723079680, \"why\": \"not chosen\"}],"
                "\"pack\": \"True Definitive Edition for GTA San Andreas (20th Anniversary)\", \"pack_id\": \"tde-20th-anniversary\"}", &ok);
            g.ran = true;
            g.runId = id;
        }
        if (state == "progress")
        { // a task as the installer sends it: two stages done, the third running, 12 of 31 mods, the current part's name
            auto t = std::make_unique<launcher::Task>();
            t->kind = "mods";
            t->title = "Installing";
            t->stages = {{"check", "Checking the archive", 1, 2}, {"space", "Checking the free space", 2, 3}, {"unpack", "Unpacking", 3, 0}};
            bool ok = false;
            t->progress = Json::parse(
                "{\"progress\": 2310, \"total\": 6144, \"note\": \"Proper Vehicles Retex\", \"bytes_done\": 2422996992, \"bytes_total\": 6442450944,"
                " \"mods_done\": 12, \"mods_total\": 31, \"mod\": \"Proper Vehicles Retex\"}", &ok);
            t->done = 2310;
            t->total = 6144;
            app.task = std::move(t);
            g.ran = true;
            g.runId = id;
            g.lastArgs = {"install", "x"};
        }
        if (state == "error")
        {
            app.modsError = "not enough disk space: it needs 6.0 GB (and 1.0 GB to spare), 2.3 GB is free. Free some space and press Try again.";
            app.modsErrorCode = "no_space";
            g.ran = true;
            g.runId = id;
            g.lastArgs = {"install", "x"};
        }
    }

    bool dropped(const std::vector<fs::path> &files)
    {
        if (files.empty())
            return false;
        Card file;
        readChosen(file, files[0]);
        std::string id = g.touched; // the pack it is, else the card that was used last, else "Another pack"
        mp::Match best = mp::Match::No;
        for (const mp::Recipe &r : mp::recipes())
        {
            if (!mp::forTitle(r.titles, shell.app->gameId))
                continue;
            classifyChosen(file, &r);
            if (file.match > best)
            {
                best = file.match;
                id = r.id;
            }
        }
        const mp::Recipe *known = mp::recipeById(id); // the last used card may be of the launcher's other game
        if (launcher::gamePart().ownModsTool() && (!known || !mp::forTitle(known->titles, shell.app->gameId)))
            return false;
        chooseRecipe(g.cards[id], known, files[0]);
        g.cards[id].open = true;
        g.touched = g.showId = id;
        g.show = true;
        // nothing may hide the card it opened: no search, no filter, no folded section
        g.search.clear();
        g.filters = 0;
        if (known)
        {
            auto &folded = shell.app->settings.foldedCategories;
            folded.erase(std::remove(folded.begin(), folded.end(), core::modmeta::categoryKey(cv::categoryOf(known->category))), folded.end());
        }
        return true;
    }

    namespace
    {
        // the open game's entries as the search and the filters see them; which[i]: the recipe of entry i
        std::vector<cv::Entry> entriesOf(App &app, std::vector<const mp::Recipe *> &which)
        {
            // the texts change with the list and the language only
            static std::vector<cv::Entry> texts;
            static std::string textsFor;
            const std::vector<mp::Recipe> &all = mp::recipes();
            if (const std::string now = std::to_string(mp::serial()) + i18n::current(); textsFor != now || texts.size() != all.size())
            {
                textsFor = now;
                texts.clear();
                for (const mp::Recipe &r : all)
                {
                    cv::Entry e;
                    e.category = cv::categoryOf(r.category);
                    std::string text = r.name + " " + r.tag + " " + r.summary + " " + tr(r.summary) + " " + core::modmeta::categoryLabel(e.category) + " " + modui::catLabel(e.category);
                    for (const auto *names : {&r.authors, &r.replaces})
                        for (const std::string &n : *names)
                            text += " " + n;
                    e.name = cv::plainLetters(r.name);
                    e.text = cv::plainLetters(text);
                    e.sizeMb = r.downloadMb;
                    const std::string badge = mp::recipeBadge(r);
                    for (const auto &pl : r.platforms)
                        if (pl.first == platformKey())
                            e.worksHere = (pl.second == "works" || pl.second == "works_in_part") && (badge == "works" || badge == "works_in_part");
                    texts.push_back(std::move(e));
                }
            }
            std::map<std::string, std::string> installed; // pack id -> the version of its first part
            const Json &mods = app.mods["mods"];
            for (size_t i = 0; i < mods.size(); ++i)
                if (const std::string id = mods[i]["pack_id"].str(); !id.empty())
                    installed.emplace(id, mods[i]["pack_version"].str());
            std::vector<cv::Entry> out;
            which.clear();
            for (size_t i = 0; i < all.size(); ++i)
            {
                if (!mp::forTitle(all[i].titles, app.gameId))
                    continue;
                cv::Entry e = texts[i];
                const auto have = installed.find(all[i].id);
                e.installed = have != installed.end();
                e.update = e.installed && !all[i].version.empty() && have->second != all[i].version;
                const auto card = g.cards.find(all[i].id);
                e.pinned = card != g.cards.end() && card->second.open;
                out.push_back(std::move(e));
                which.push_back(&all[i]);
            }
            return out;
        }

        std::string filterName(cv::Filter f)
        {
            return f == cv::WorksHere ? tr("Works on this device") : f == cv::Installed ? tr("Installed") : f == cv::NotInstalled ? tr("Not installed") : tr("Update available");
        }
        int filterCount()
        {
            int n = 0;
            for (const cv::Filter f : cv::kFilters)
                n += (g.filters & f) != 0;
            return n;
        }
        std::string filterNames()
        {
            std::string all;
            for (const cv::Filter f : cv::kFilters)
                if (g.filters & f)
                    all += (all.empty() ? "" : "  \xC2\xB7  ") + filterName(f);
            return all;
        }

        bool sectionOpen(const App &app, cv::Category c, bool searching)
        {
            const std::vector<std::string> &folded = app.settings.foldedCategories;
            return searching ? !g.foldedFound.count(c) : std::find(folded.begin(), folded.end(), core::modmeta::categoryKey(c)) == folded.end();
        }
        // remembered in launcher.ini; while something is searched for only until the search changes
        void foldSection(App &app, cv::Category c, bool fold, bool searching)
        {
            if (searching)
            {
                if (fold)
                    g.foldedFound.insert(c);
                else
                    g.foldedFound.erase(c);
                return;
            }
            std::vector<std::string> &folded = app.settings.foldedCategories;
            const std::string key = core::modmeta::categoryKey(c);
            folded.erase(std::remove(folded.begin(), folded.end(), key), folded.end());
            if (fold)
                folded.push_back(key);
        }

        // "v Maps / World  6": the whole row folds the section. The y under it.
        float sectionHead(App &app, const cv::Section &s, float x, float w, float y, bool searching)
        {
            const float h = px(theme::tap(38));
            const bool open = sectionOpen(app, s.category, searching);
            if (ui::foldRow(std::string("#cat-section-") + core::modmeta::categoryKey(s.category), {x, y, w, h}, x + px(14), open))
            {
                foldSection(app, s.category, open, searching);
                app.saveSettings();
            }
            const int rows = int(s.rows.size());
            const std::string name = modui::catLabel(s.category);
            const std::string count = rows == s.total ? std::to_string(rows) : trf("{0} of {1}", {std::to_string(rows), std::to_string(s.total)});
            const float countW = measure(kFontBody, px(theme::bodyText()), count) + px(2), left = x + px(30);
            const float nameW = std::min(measure(kFontSemibold, px(theme::kHeading), name) + px(2), w - px(30) - px(10) - countW);
            ui::label(kFontSemibold, px(theme::kHeading), {left, y, nameW, h}, theme::kText, name);
            ui::label(kFontBody, px(theme::bodyText()), {left + nameW + px(10), y, countW, h}, theme::kFaint, count);
            return y + h + px(6);
        }

        // what the filter button opens: what to show, the order, all sections at once. A filter that would change nothing is not there.
        float catalogueFilterPanel(App &app, const std::vector<cv::Entry> &entries, const cv::View &view, float x, float w, float y, bool searching)
        {
            const float top = y, ix = x + px(14), iw = w - px(28);
            ui::pushId("#cat-filters");
            y += px(12);
            std::vector<cv::Filter> offered;
            std::vector<std::string> labels;
            std::vector<bool> on;
            for (const cv::Filter f : cv::kFilters)
                if (const int n = cv::passing(entries, f); (g.filters & f) || (n > 0 && n < int(entries.size())))
                {
                    offered.push_back(f);
                    labels.push_back(filterName(f) + " " + std::to_string(n));
                    on.push_back((g.filters & f) != 0);
                }
            int picked = -1;
            if (!offered.empty())
            {
                y = modui::panelHeading(ix, iw, y, tr("Show"));
                y = modui::chipFlow(ix, iw, y, labels, on, picked) + px(4);
                if (picked >= 0)
                    g.filters = cv::flipped(g.filters, offered[size_t(picked)]);
            }
            y = modui::panelHeading(ix, iw, y, tr("Sort by"));
            picked = -1;
            y = modui::chipFlow(ix, iw, y, {tr("Name"), tr("Download size")}, g.sort == cv::Sort::Size ? 1 : 0, picked);
            if (picked >= 0)
                g.sort = picked == 1 ? cv::Sort::Size : cv::Sort::Name;
            if (view.sections.size() > 1)
            {
                const bool anyOpen = std::any_of(view.sections.begin(), view.sections.end(), [&](const cv::Section &s) { return sectionOpen(app, s.category, searching); });
                const std::string label = anyOpen ? tr("Fold all categories") : tr("Open all categories");
                const float bh = px(theme::tap(36));
                if (ui::button(label, {ix - ghostPad(), y, ui::buttonWidth(label), bh}, ButtonStyle::Ghost))
                {
                    for (const cv::Section &s : view.sections)
                        foldSection(app, s.category, anyOpen, searching);
                    app.saveSettings();
                }
                y += bh + px(4);
            }
            y += px(4);
            ui::popId();
            outline({x, top, w, y - top}, theme::ink(0.12f), ui::hairline(), px(14));
            return y + px(10);
        }

        // the search box with its X, the filter button and Refresh beside it. The keyboard gets into the box with Tab and Enter.
        float catalogueSearchRow(App &app, float x, float w, float y, bool refresh, bool filters)
        {
            y += filters ? px(6) : 0; // room for the number on the filter button
            const float h = px(theme::tap(44)), gap = px(8);
            const Rect box{x, y, w - (float(refresh) + float(filters)) * (h + gap), h};
            const ui::Id stop = ui::id("#cat-search-box");
            const ui::Interaction in = ui::interact(stop, box, true);
            if (in.clicked && in.focused && ui::state.focusVisible)
                ui::focusField("#cat-search");
            ui::FieldOptions options;
            options.rightRoom = g.search.empty() ? 0 : h;
            if (ui::textFieldEx("#cat-search", box, g.search, tr("Search"), 80, options) == ui::FieldEvent::Tab)
            { // on to the next button, or back to the box itself
                ui::clearFieldFocus();
                ui::requestFocus(platform::input.shift || !(refresh || filters) ? stop : ui::id(filters ? "#cat-filter" : "#cat-refresh"));
                ui::state.focusVisible = true;
            }
            ui::focusRing(box, in.w->focus, px(10));
            if (!g.search.empty() && ui::iconButton("#cat-clear", theme::icon::kClose, {box.right() - h, y, h, h}, tr("Clear"), true, px(13)))
                g.search.clear();
            float bx = box.right() + gap;
            if (filters)
            {
                modui::filterButton("#cat-filter", {bx, y, h, h}, filterCount(), g.filtersOpen);
                bx += h + gap;
            }
            if (refresh && ui::iconButton("#cat-refresh", theme::icon::kRefresh, {bx, y, h, h}, tr("Refresh catalogue"), !app.catalogueRefreshing(), px(18)))
                app.refreshCatalogue();
            return y + h + px(10);
        }
    }

    void draw(App &app, Rect r)
    {
        const bool none = std::none_of(mp::recipes().begin(), mp::recipes().end(), [&](const mp::Recipe &rc) { return mp::forTitle(rc.titles, app.gameId); }) &&
                          mp::newerEntries().empty();
        if (none)
            g.search.clear();
        std::vector<const mp::Recipe *> which;
        const std::vector<cv::Entry> entries = entriesOf(app, which);
        const bool grouped = cv::grouped(entries); // a list without categories is one plain list, as it comes
        if (!grouped)
            g.filters = 0;
        const ui::Id scroll = ui::id("#mods-catalogue");
        ui::beginScroll(scroll, r);
        const size_t firstStop = ui::state.focusOrder.size();
        float y = r.y;
        const float cardW = r.w; // the same right edge as My mods and the top bar
        const float x = r.x;
        auto place = [&](const mp::Recipe *rc, const std::string &id) {
            Card &cd = g.cards[id];
            const Rect probe{x, y, cardW, 0};
            const float h = packCard(app, rc, cd, id, probe, true);
            ui::card({x, y, cardW, h});
            packCard(app, rc, cd, id, {x, y, cardW, h}, false);
            // once, for the card a drop opened. (The test was showId == id alone, and "" is the id of "Another pack", the last card:
            // once any card's install had started, every frame brought that card into view and the page stuck at its bottom.)
            if (g.show && g.showId == id)
            {
                ui::scrollIntoView(scroll, y, y + h);
                g.show = false;
            }
            y += h + px(10);
        };
        {
            // the search box and, beside it, the filters and "Refresh catalogue" (the last press's answer goes under them)
            // (a game that publishes no list has only the built-in one: no button)
            const bool refresh = core::kGame.catalogueUrl != nullptr;
            if (!none)
                y = catalogueSearchRow(app, x, cardW, y, refresh, grouped);
            else if (refresh) // nothing to search in: the button alone, with its name
            {
                const std::string label = tr("Refresh catalogue");
                const float h = px(theme::tap(36));
                if (ui::button(label + "##cat-refresh", {x, y, ui::buttonWidth(label, theme::icon::kRefresh), h}, ButtonStyle::Secondary, theme::icon::kRefresh, !app.catalogueRefreshing()))
                    app.refreshCatalogue();
                y += h + px(10);
            }
            if (!app.catalogueStatus.empty())
            {
                ui::paragraph(kFontBody, px(theme::smallText()), {x, y, cardW, 0}, theme::kDim, app.catalogueStatus, 1.3f);
                y += px(28);
            }
            if (app.catalogueRefreshing())
                ui::wakeAt(ui::state.wall + 0.1);
        }
        const std::vector<std::string> words = cv::searchWords(g.search);
        const std::string wanted = words.empty() ? std::string() : sa_util::lower(g.search);
        if (g.foldedFor != wanted)
        {
            g.foldedFor = wanted;
            g.foldedFound.clear();
        }
        if (grouped && g.filtersOpen)
            y = catalogueFilterPanel(app, entries, cv::arrangeEntries(entries, words, g.filters, g.sort), x, cardW, y, !words.empty());
        const cv::View view = cv::arrangeEntries(entries, words, g.filters, grouped ? g.sort : cv::Sort::Listed);
        // an entry for a newer launcher is known by its name only: it is not installed, and nobody can say that it works here
        const auto waits = [&](const mp::Waiting &w) { return mp::forTitle(w.titles, app.gameId) && cv::fits(cv::plainLetters(w.name), words); };
        const bool waitingShown = !(g.filters & ~unsigned(cv::NotInstalled));
        const int hidden = view.hidden + (waitingShown ? 0 : int(std::count_if(mp::newerEntries().begin(), mp::newerEntries().end(), waits)));
        if (g.filters)
        { // how many they hide, which they are, and one press that ends them
            const std::string clear = tr("Clear");
            const float h = px(theme::tap(36)), bw = ui::buttonWidth(clear, theme::icon::kCancel);
            const float size = px(theme::smallText()), room = cardW - bw - px(12);
            const std::string count = trf("{0} hidden by filters", {std::to_string(hidden)}), line = count + "  \xC2\xB7  " + filterNames();
            const bool two = measure(kFontSemibold, size, line) > room; // a phone: which they are goes under it
            ui::label(kFontSemibold, size, {x + px(4), y, room, h}, theme::kPink, two ? count : line);
            if (ui::button(clear + "##cat-filters", {x + cardW - bw, y, bw, h}, ButtonStyle::Ghost, theme::icon::kCancel))
                g.filters = 0;
            y += h + px(two ? 0 : 6);
            if (two)
                y += ui::paragraph(kFontBody, size, {x + px(4), y, cardW - px(8), 0}, theme::kDim, filterNames()) + px(8);
        }
        int shown = 0;
        if (const float own = launcher::gamePart().drawCatalogue(app, {x, y, cardW, 0}, wanted); own > 0) // [bully] the game's own content first
        {
            y += own + px(10);
            ++shown;
        }
        for (const mp::Waiting &w : mp::newerEntries()) // entries for a newer launcher: first, so the update is seen
        {
            if (!waitingShown || !waits(w))
                continue;
            ++shown;
            const float pad = px(16), h = px(64);
            const std::string chip = trf("Needs launcher {0}", {w.needs}), update = tr("Update");
            const float chipW = ui::pillWidth(chip) + px(8), upW = app.updateAvailable() ? ui::buttonWidth(update) : 0;
            const float tw = cardW - pad * 2 - (upW > 0 ? upW + px(10) : 0);
            ui::card({x, y, cardW, h});
            ui::label(kFontSemibold, px(theme::bodyText()), {x + pad, y + px(10), tw - chipW - px(8), px(22)}, theme::kText, w.name);
            ui::pill({x + pad + tw - chipW, y + px(10), chipW, px(22)}, chip, theme::kAmber);
            ui::label(kFontBody, px(theme::smallText()), {x + pad, y + px(36), tw, px(20)}, theme::kDim, tr("Update the launcher to use it."));
            if (upW > 0 && ui::button(update, {x + cardW - pad - upW, y + px(14), upW, px(36)}, ButtonStyle::Secondary))
                app.updatePanelOpen = true;
            y += h + px(10);
        }
        for (const cv::Section &section : view.sections)
        {
            shown += int(section.rows.size());
            if (grouped)
            {
                y = sectionHead(app, section, x, cardW, y, !words.empty());
                if (!sectionOpen(app, section.category, !words.empty()))
                    continue;
            }
            for (const int i : section.rows)
            {
                const mp::Recipe &rc = *which[size_t(i)];
                ui::pushId(rc.id);
                place(&rc, rc.id);
                ui::popId();
            }
            if (grouped)
                y += px(6);
        }
        if (!shown)
        {
            const std::string line = hidden > 0               ? trf("Nothing left with these filters: {0}", {filterNames()})
                                     : !wanted.empty()        ? tr("No mod matches your search.")
                                     : mp::recipes().empty() && !mp::problems().empty() ? tr("The list of packs is missing.")
                                                              : tr("No mods are listed here yet. Only mods somebody has tried in this game get in. You can add any mod under My mods.");
            y += ui::paragraph(kFontBody, px(theme::smallText()), {x, y, cardW, 0}, theme::kDim, line, 1.3f) + px(10);
        }
        if (wanted.empty() && (!g.filters || g.cards[""].open) && !launcher::gamePart().ownModsTool())
        {
            ui::pushId("#other");
            place(nullptr, "");
            ui::popId();
        }
        for (const std::string &p : mp::problems())
            ui::paragraph(kFontBody, px(theme::smallText()), {x, y, cardW, 0}, theme::kRed, tr("A pack note was left out: ") + p);
        // Tab on to a row below the edge (or above it): the list follows
        const auto &stops = ui::state.focusOrder;
        if (ui::state.focusVisible && ui::state.focus != g.focusSeen && std::find(stops.begin() + std::ptrdiff_t(firstStop), stops.end(), ui::state.focus) != stops.end())
            ui::scrollIntoView(scroll, ui::state.focusRect.y, ui::state.focusRect.bottom());
        g.focusSeen = ui::state.focus;
        ui::endScroll(scroll, y + px(10));
        if (app.modsBusy())
            ui::wakeAt(ui::state.wall + 0.1);
    }
}
