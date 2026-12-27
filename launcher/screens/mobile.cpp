// The Mobile page, step by step. It is built like Setup, the first-run pages: a rail of numbered steps that turn green as
// they are done, one card for the step you are on (what it does in a sentence, where it stands, the one button that does
// it), Back and Next, and a "Show details" fold with the commands and the log. One walk for Android and one for iPhone /
// iPad, chosen by the switch at the top; each remembers its step. The walk starts at the first step when the page is
// opened: a step that is already green says so and waits for Next, nothing moves on by itself, and the rail goes
// straight to any step. "Overview" is the old checklist page, one scroll, for
// people who like to see everything at once (sheets.cpp draws it).
//
// What each step knows comes from model/mobile_flow.cpp (the tools' real answers); this file only draws it and starts the
// tasks. A task started here takes the window; when it ends, screens.cpp brings this page back at the step that started
// it (shell.returnPos), with the result on the card (shell.outcome) and the next step offered.
#include "shell.h"

#include "core/i18n.h"
#include "core/text.h"
#include "model/mobile_flow.h"
#include "model/os.h"
#include "model/phone_hooks.h"
#include "model/system.h"
#include "platform/platform.h"

#include <cmath>
#include <cstdio>

namespace screens
{
    using namespace render;
    using core::mix;
    using core::withAlpha;
    using ui::ButtonStyle;

    namespace
    {
        namespace mob = launcher::mobile;
        enum Platform
        {
            kAndroid,
            kIos
        };

        // what the page remembers while the program runs (the step of each platform, the open question)
        struct Page
        {
            int platform = kAndroid;
            int step[2] = {-1, -1};     // -1: not chosen yet, it opens at the first step
            bool overview = false, wantOverview = false;
            bool details = false;       // the "Show details" fold of the step shown
            bool advanced = false;      // iOS, the disc step: copying the disc over the cable
            bool iosFile = false;       // iOS on a Mac: the way without Xcode was chosen (elsewhere it is the only one)
            bool ask = false;           // a fold was just opened: bring it into view
            bool discAck = false;       // iOS: the person has read that the disc is chosen in the app
            std::string confirm;        // a question asked inside the card: "licence", "install", "provision", "disc"
            std::string wantStep;       // a fixture asked for this step (its id)
            int outcomeAt = -1;         // platform * 100 + step: the step the last task's result belongs to
            uint64_t arrivedFrame = 0, lastFrame = 0;
        } g;

        // ---- small drawing helpers --------------------------------------------------------------------------------

        void smallHeading(Rect r, float &y, std::string_view text)
        {
            y += px(6);
            ui::eyebrow(r.x, y, theme::kFaint, text);
            y += px(24);
        }

        // a box that asks for a look: green for a result that went well, amber for something to do, red for what went wrong
        void notice(Rect r, float &y, Color color, std::string_view title, std::string_view body)
        {
            const float tx = px(44), textW = r.w - tx - px(14);
            const float titleH = title.empty() ? 0 : px(24);
            const float h = px(14) + titleH + ui::paragraphHeight(kFontBody, px(theme::bodyText()), textW, body) + px(14);
            const Rect box{r.x, y, r.w, h};
            rectEx(box, withAlpha(color, 0.08f), withAlpha(color, 0.05f), px(10), withAlpha(color, 0.25f), ui::hairline());
            drawIcon(kFontIcons, px(15), box.x + px(24), box.y + px(26), color,
                     color == theme::kRed ? theme::icon::kCancel : color == theme::kTeal ? theme::icon::kCheck : theme::icon::kWarning);
            float ty = box.y + px(14);
            if (!title.empty())
            {
                ui::label(kFontSemibold, px(theme::bodyText()), {box.x + tx, ty, textW, px(22)}, theme::kText, title);
                ty += titleH;
            }
            ui::paragraph(kFontBody, px(theme::bodyText()), {box.x + tx, ty, textW, 0}, theme::kDim, body);
            y += h + px(12);
        }

        bool inlineButton(Rect r, float &y, const std::string &label, ButtonStyle style, char32_t icon = 0, bool enabled = true,
                          std::string_view idSuffix = {})
        {
            const std::string shown = idSuffix.empty() ? label : label + "##" + std::string(idSuffix);
            const bool clicked = ui::button(shown, {r.x, y, ui::buttonWidth(label, icon), px(theme::tap(36))}, style, icon, enabled);
            y += px(theme::tap(36) + 10);
            return clicked;
        }

        // why a step can't go on (an amber note) and the button that goes where it is cleared; true when pressed
        bool blockedBy(Rect r, float &y, std::string_view why, const std::string &label, char32_t icon, bool enabled, std::string_view idSuffix)
        {
            notice(r, y, theme::kAmber, {}, why);
            return inlineButton(r, y, label, ButtonStyle::Secondary, icon, enabled, idSuffix);
        }

        // ---- what a step offers: the buttons of its footer --------------------------------------------------------
        // Each step draws its card body and, in the same pass, says what its footer holds. `main` is the step's own action: the
        // primary button while the step is open; once the step is done the primary is "Next" and the action steps back to a
        // quiet button (with its `again` words, or none).
        struct Act
        {
            std::string label;
            char32_t icon = 0;
            bool enabled = true;
            std::function<void()> run;
        };
        struct Footer
        {
            bool hasMain = false;
            Act main;
            std::string againLabel;   // the main action's label once the step is done ("" = it isn't offered again)
            bool keepPrimary = false; // the last step: its own action stays the primary one
            std::vector<Act> side;
        } g_footer;
        float g_footerH = 0; // the footer's height: one row, or two when the buttons don't fit (a longer language), a frame behind

        void offer(std::string label, std::string again, char32_t icon, bool enabled, std::function<void()> run)
        {
            g_footer.hasMain = true;
            g_footer.main = {std::move(label), icon, enabled, std::move(run)};
            g_footer.againLabel = std::move(again);
        }
        void offerSide(std::string label, char32_t icon, bool enabled, std::function<void()> run)
        {
            g_footer.side.push_back({std::move(label), icon, enabled, std::move(run)});
        }

        struct Ctx
        {
            launcher::App &app;
            Rect body;
            float y = 0;
            bool free = true;
            int platform = kAndroid, step = 0;
            const mob::Wizard *wiz = nullptr;
            ui::Id scroll = 0;
            bool done() const { return wiz->steps[size_t(step)].done; }
            Rect r() const { return {body.x, y, body.w, 0}; }
            const mob::WStep &ws() const { return wiz->steps[size_t(step)]; }
        };

        // a paragraph of the step's card (a long line kept readable on a wide window)
        void cardText(Ctx &c, std::string_view text, Color color = theme::kDim) { para(c.r(), c.y, text, color, 680); }

        // the last step's way to help: the Logs page (checks, task logs, a report)
        void logsHint(Ctx &c)
        {
            cardText(c, tr("If something fails, make a report from the Logs page."));
            if (launcher::caps().hasReport && inlineButton(c.r(), c.y, tr("Open the Logs page"), ButtonStyle::Ghost, theme::icon::kDocument, true, "logs"))
                openSheet(Sheet::Logs);
        }

        void go(Ctx &c, int step)
        {
            g.step[c.platform] = std::clamp(step, 0, int(c.wiz->steps.size()) - 1);
            g.confirm.clear();
            g.details = g.advanced = g.ask = false;
            g.outcomeAt = -1;
        }

        // a fold that was just opened: the card scrolls so that it is seen (the next frame)
        void showFold(Ctx &c, float top)
        {
            if (!g.ask)
                return;
            ui::scrollIntoView(c.scroll, top, c.y);
            g.ask = false;
        }

        // what the task that sent us here said (its end, on the step that started it)
        void outcomeBanner(Ctx &c)
        {
            if (!shell.outcome.valid || g.outcomeAt != c.platform * 100 + c.step)
                return;
            const Shell::Outcome &o = shell.outcome;
            if (o.ok)
                notice(c.r(), c.y, theme::kTeal, {}, o.text);
            else if (o.cancelled)
                notice(c.r(), c.y, theme::kAmber, {}, o.text);
            else
                notice(c.r(), c.y, theme::kRed, o.title, o.text);
        }

        // the card's top: where you are, what the step is, and what it does in a sentence
        void stepHeader(Ctx &c, std::string_view sentence)
        {
            ui::eyebrow(c.body.x, c.y, theme::kPink, trf("STEP {0} OF {1}", {std::to_string(c.step + 1), std::to_string(c.wiz->steps.size())}));
            c.y += px(20);
            ui::label(kFontSemibold, px(theme::type(21)), {c.body.x, c.y, c.body.w - px(60), px(30)}, theme::kText, c.ws().title);
            c.y += px(32);
            outcomeBanner(c); // what the task that sent us here said comes before anything else
            c.y += ui::paragraph(kFontBody, px(theme::bodyText()), {c.body.x, c.y, std::min(c.body.w - px(60), px(780)), 0}, theme::kDim, sentence) + px(12);
        }

        // "x.py" as this game runs it: its own tool when it has one of that name, else the shared one (tasks_internal.h toolPath)
        std::string toolShown(const std::filesystem::path &root, const std::string &name)
        {
            std::error_code ec;
            const std::filesystem::path own = std::filesystem::path(core::kGame.toolsFolder) / name;
            return std::filesystem::is_regular_file(root / own, ec) ? launcher::pathText(own) : "tools/" + name;
        }

        // the fold under every step: the commands it runs and where the logs are
        void detailsFold(Ctx &c, const std::vector<std::string> &commands)
        {
            const std::string closed = tr("Show details"), open = tr("Hide details");
            const std::string &label = g.details ? open : closed;
            const char32_t icon = g.details ? theme::icon::kChevronDown : theme::icon::kChevronRight;
            if (ui::button(label + "##wdetails", {c.body.x, c.y, ui::buttonWidth(label, icon), px(theme::tap(34))}, ButtonStyle::Ghost, icon))
            {
                g.details = !g.details;
                g.ask = g.details;
            }
            const float top = c.y;
            c.y += px(theme::tap(34) + 8);
            if (!g.details)
                return;
            ui::label(kFontSemibold, px(theme::smallText()), {c.body.x, c.y, c.body.w, px(20)}, theme::kFaint, tr("It runs"));
            c.y += px(22);
            for (std::string cmd : commands)
            {
                if (const size_t at = cmd.find("tools/"), end = cmd.find(".py", at); at != std::string::npos && end != std::string::npos)
                {
                    std::string shown = toolShown(c.app.root, cmd.substr(at + 6, end + 3 - at - 6));
                    if (core::kTitleCount == 1 && std::string_view(core::kGame.toolsFolder) != "tools" && shown.rfind("tools/", 0) == 0)
                        shown += std::string(" --game ") + core::kGame.id; // a shared tool: the launcher says it with RECOMP_GAME
                    cmd.replace(at, end + 3 - at, shown);
                }
                const float h = ui::paragraphHeight(kFontMono, px(theme::smallText()), c.body.w - px(24), cmd) + px(14);
                rect({c.body.x, c.y, c.body.w, h}, theme::kLogFill, px(8));
                ui::paragraph(kFontMono, px(theme::smallText()), {c.body.x + px(12), c.y + px(7), c.body.w - px(24), 0}, theme::kDim, cmd);
                c.y += h + px(6);
            }
            cardText(c, tr("The newest task logs are on the Logs page."), theme::kFaint);
            if (launcher::caps().hasFileManager && inlineButton(c.r(), c.y, tr("Show the log files"), ButtonStyle::Ghost, theme::icon::kFolder, true, "tasklogs"))
                launcher::openFolder(c.app.taskLogsFolder());
            showFold(c, top);
        }

        // ---- the rail ---------------------------------------------------------------------------------------------
        // numbered circles on a line that fills in green; the step shown has a pink ring and its name on a pink plate, the
        // first one that is not done (where to go next) a fainter ring
        int drawRail(Rect r, const mob::Wizard &w, int platform, int shown)
        {
            const int n = int(w.steps.size());
            const float slot = r.w / float(n);
            const float cy = r.y + px(14), radius = px(12);
            int done = 0;
            while (done < n && w.steps[size_t(done)].done)
                ++done;
            // the line between the circles, green as far as the steps are done in a row
            for (int i = 0; i + 1 < n; ++i)
            {
                const float a = r.x + slot * (float(i) + 0.5f) + radius + px(4), b = r.x + slot * (float(i) + 1.5f) - radius - px(4);
                rect({a, cy - px(1), b - a, px(2)}, i + 1 < done ? withAlpha(theme::kTeal, 0.8f) : theme::ink(0.10f), px(1));
            }
            int clicked = -1;
            for (int i = 0; i < n; ++i)
            {
                const mob::WStep &s = w.steps[size_t(i)];
                const float cx = r.x + slot * (float(i) + 0.5f);
                const Rect hit{r.x + slot * float(i), r.y - px(4), slot, px(58)};
                const ui::Interaction in = ui::interact(ui::id("#mrail", platform * 10 + i), hit, true);
                if (in.clicked)
                    clicked = i;
                const bool current = i == shown, next = i == w.first && !current && !s.done;
                ui::statusBadge(ui::id("#mbadge", platform * 10 + i), cx, cy, radius, s.done ? ui::Status::Good : ui::Status::Missing, i + 1);
                if (current)
                    arc(cx, cy, radius + px(3), px(2), 0, 2 * core::kPi, theme::kPink);
                else if (next)
                    arc(cx, cy, radius + px(3), px(1.5f), 0, 2 * core::kPi, withAlpha(theme::kPink, 0.55f));
                const float size = px(12), plateW = std::min(slot - px(4), measure(kFontSemibold, size, s.title) + px(14));
                if (current)
                    rect({cx - plateW * 0.5f, cy + px(21), plateW, px(20)}, theme::kPink, px(10));
                ui::label(current ? kFontSemibold : kFontBody, size, {cx - slot * 0.5f + px(2), cy + px(21), slot - px(4), px(20)}, current ? theme::kOnPink
                          : in.w->hover > 0.01f ? theme::kText : (s.done || next) ? theme::kDim : theme::kFaint, s.title, ui::Align::Centre);
                ui::tooltip(ui::id("#mrailtip", platform * 10 + i), hit, s.detail);
                if (in.w->focus > 0.01f)
                    outline(hit.inset(-px(2), 0), withAlpha(theme::kText, in.w->focus), px(2), px(6));
            }
            return clicked;
        }

        // ---- the footer: Back, then the step's buttons, the one to press on the right --------------------------------
        void drawFooter(Ctx &c, Rect footer, bool last)
        {
            struct B
            {
                std::string label;
                ButtonStyle style;
                char32_t icon;
                bool enabled;
                std::function<void()> run;
            };
            std::vector<B> acts; // the first is the primary one (rightmost)
            const bool done = c.done();
            if (done && !last)
                acts.push_back({tr("Next"), ButtonStyle::Primary, theme::icon::kChevronRight, true, [&c] { go(c, c.step + 1); }});
            if (g_footer.hasMain)
            {
                if (!done || g_footer.keepPrimary)
                    acts.push_back({g_footer.main.label, ButtonStyle::Primary, g_footer.main.icon, g_footer.main.enabled, g_footer.main.run});
                else if (!g_footer.againLabel.empty())
                    acts.push_back({g_footer.againLabel, ButtonStyle::Secondary, g_footer.main.icon, g_footer.main.enabled, g_footer.main.run});
            }
            for (const Act &a : g_footer.side)
                acts.push_back({a.label, ButtonStyle::Secondary, a.icon, a.enabled, a.run});
            if (!done && !last)
                acts.push_back({tr("Next"), ButtonStyle::Ghost, theme::icon::kChevronRight, true, [&c] { go(c, c.step + 1); }});

            const float h = px(theme::tap(40)), gap = px(8);
            const std::string backLabel = tr("Back");
            const float backW = ui::buttonWidth(backLabel, theme::icon::kBack);
            float need = c.step > 0 ? backW + gap : 0;
            for (const B &b : acts)
                need += ui::buttonWidth(b.label, b.icon) + gap;
            const bool twoRows = need > footer.w;
            float y1 = footer.y + (twoRows ? px(10) : (footer.h - h) * 0.5f), y2 = y1;
            g_footerH = twoRows ? px(theme::tap(40)) * 2 + px(34) : px(theme::touchFirst ? 80 : 72);
            if (twoRows)
                y2 = y1 + h + px(10);
            if (c.step > 0 && ui::button(backLabel, {footer.x, twoRows ? y2 : y1, backW, h}, ButtonStyle::Ghost, theme::icon::kBack))
                go(c, c.step - 1);
            float rx = footer.right();
            float lx = footer.x;
            for (size_t i = 0; i < acts.size(); ++i)
            {
                const B &b = acts[i];
                const char32_t icon = ui::buttonWidth(b.label, b.icon) > footer.w ? 0 : b.icon; // a narrow page: the words matter more
                const float w = std::min(ui::buttonWidth(b.label, icon), footer.w);
                bool clicked = false;
                if (twoRows && i > 0)
                {
                    if (lx > footer.x && lx + w > footer.right())
                        continue; // (more than two rows of them: the rest is on the rail)
                    clicked = ui::button(b.label, {lx, y1, w, h}, b.style, icon, b.enabled);
                    lx += w + gap;
                }
                else
                {
                    rx -= w;
                    clicked = ui::button(b.label, {rx, twoRows ? y2 : y1, w, h}, b.style, icon, b.enabled);
                    rx -= gap;
                    // Enter does the primary thing (unless the keyboard is walking the controls)
                    if (i == 0 && b.enabled && ui::inputAllowed() && !ui::state.focusVisible && platform::input.key(platform::kKeyEnter))
                        clicked = true;
                }
                if (clicked && b.run)
                    b.run();
            }
        }

        // ---- the USB debugging walk-through (also the overview's) ----------------------------------------------------

        // phone.py's own words for what stops an install, as steps of this page
        struct Block
        {
            std::string text, label;
            int target = -1;
        };

        Block installBlock(const mob::Flow &f, bool discOk)
        {
            if (!f.appOk)
                return {tr("Build the app or use a ready-made APK."), tr("Build the app"), 2};
            if (!f.packOk)
                return {tr("There is no game pack yet."), discOk ? tr("Prepare the game pack") : tr("Choose your disc"),
                        discOk ? 3 : 1};
            if (f.mismatch)
                return {tr("Prepare the pack again: versions differ."), tr("Prepare the game pack"), 3};
            if (f.ready > 1 && !f.phoneOk)
                return {tr("Several devices are connected. Choose one."), tr("Look for the phone"), 4};
            if (!f.phoneOk)
            {
                std::string why = tr("No phone is connected yet.");
                for (const mob::PhoneRow &p : f.phones)
                    if (!p.problem.empty())
                    {
                        why = p.problem;
                        break;
                    }
                return {why, tr("Look for the phone"), 4};
            }
            return {};
        }

        // ---- the Android steps ---------------------------------------------------------------------------------------
        void androidStep(Ctx &c, const mob::Flow &f)
        {
            launcher::App &app = c.app;
            const launcher::Json &p = app.phone;
            const launcher::Json &apk = p["apk"], &pk = p["pack"];
            const bool free = c.free;
            std::vector<std::string> commands;
            switch (c.step)
            {
            case 0: // your computer
            {
                stepHeader(c, tr("This installs Google's Android tools into this app's folder. It means accepting Google's licences."));
                if (g.confirm == "licence" && !f.toolsOk)
                {
                    c.y += px(4);
                    cardText(c, tr("This installs Google's Android tools into this app's folder. It means accepting Google's licences."), theme::kText);
                    if (f.licencesPending > 0)
                        cardText(c, trf("Google's licences to accept: {0}. They cover the Android SDK and NDK.",
                                             {std::to_string(f.licencesPending)}), theme::kFaint);
                    if (!f.missingTools.empty())
                    {
                        std::string list;
                        for (const std::string &m : f.missingTools)
                            list += (list.empty() ? "" : ", ") + m;
                        cardText(c, trf("To install: {0}", {list}), theme::kFaint);
                    }
                    const int pressed = ui::buttonRow(c.r(), c.y, {{tr("I accept: install"), ButtonStyle::Primary, theme::icon::kDownload, free},
                                                               {tr("Read the licence"), ButtonStyle::Ghost, theme::icon::kOpen, true},
                                                               {tr("Not now"), ButtonStyle::Ghost, 0, true}}, 36);
                    if (pressed == 0)
                    {
                        g.confirm.clear();
                        app.startAndroidLicences();
                    }
                    else if (pressed == 1)
                        launcher::openUrl("https://developer.android.com/studio/terms");
                    else if (pressed == 2)
                        g.confirm.clear();
                }
                statusRow(c.r(), c.y, f.toolsOk || !f.toolsNeeded, tr("Computer"),
                          f.toolsOk || !f.toolsNeeded ? c.ws().detail : tr("Some of the Android tools are missing"));
                if (g.details || !f.toolsOk)
                {
                    statusRow(c.r(), c.y, p["java"]["ok"].boolean(), "JDK 17+", p["java"]["ok"].boolean() ? tr("installed") : tr("missing"));
                    statusRow(c.r(), c.y, !p["sdk"].str().empty(), "Android SDK", p["sdk"].str().empty() ? tr("missing") : p["sdk"].str());
                    statusRow(c.r(), c.y, p["ndk"].boolean(), "NDK 28.2", p["ndk"].boolean() ? tr("installed") : tr("missing"));
                    statusRow(c.r(), c.y, p["cmake"].boolean(), "CMake 3.31.5", p["cmake"].boolean() ? tr("installed") : tr("missing"));
                    for (size_t i = 0; i < app.mobileDoctor["items"].size(); ++i)
                    {
                        const launcher::Json &it = app.mobileDoctor["items"][i];
                        const std::string id = it["id"].str();
                        if (id == "licences" || id == "gradle" || id == "deps")
                            statusRow(c.r(), c.y, it["ok"].boolean(), id == "licences" ? tr("Google's licences") : id == "gradle" ? "Gradle" : tr("Source libraries"),
                                      it["ok"].boolean() ? tr("ready") : it["detail"].str());
                    }
                }
                if (!f.toolsOk)
                {
                    const std::string label = f.downloadMb > 0 ? trf("Set up the Android tools (about {0} MB)", {std::to_string(f.downloadMb)})
                                                               : tr("Set up the Android tools");
                    offer(label, {}, theme::icon::kDownload, free && g.confirm != "licence", [] { g.confirm = "licence"; });
                }
                commands = {"python3 tools/android.py doctor --json", "python3 tools/android.py setup --accept-licences --json --progress json"};
                break;
            }
            case 1: // your disc
            {
                stepHeader(c, tr("Made from your own disc. Nothing is uploaded."));
                if (app.disc.ok)
                    statusRow(c.r(), c.y, true, tr("Your disc"), launcher::pathText(app.iso.filename()));
                else if (app.discChecked && !app.disc.message.empty())
                    notice(c.r(), c.y, theme::kAmber, {}, app.disc.message);
                else
                    statusRow(c.r(), c.y, false, tr("Your disc"), tr("Not chosen yet."));
                offer(tr("Choose your disc"), tr("Choose another"), theme::icon::kOpenFile, free, [] { chooseIso(); });
                if (launcher::caps().hasDataHome) // (a game without sa_disc.py: the launcher reads the disc itself)
                    commands = {"python3 tools/sa_disc.py check <your .iso>"};
                break;
            }
            case 2: // the app
            {
                stepHeader(c, tr("A ready-made APK from a release skips the build."));
                statusRow(c.r(), c.y, f.appOk, tr("The app"), c.ws().detail);
                if (apk["present"].boolean())
                    statusRow(c.r(), c.y, true, tr("Size"), core::sizeText(apk["size"].num()));
                if (!f.appOk && !f.toolsOk)
                {
                    if (blockedBy(c.r(), c.y, tr("The Android tools are missing. Set them up first."), tr("Set up the Android tools"), theme::icon::kChevronRight, true, "togo"))
                        go(c, 0);
                }
                offer(tr("Build the app"), tr("Build again"), theme::icon::kChip, free && f.toolsOk, [&app] { app.startAndroidBuild(false); });
                offerSide(tr("Use a ready-made APK"), theme::icon::kOpenFile, free, [&app] { chooseApk(app); });
                commands = {"python3 tools/android.py build --progress json"};
                break;
            }
            case 3: // the game pack
            {
                stepHeader(c, tr("Made once from your disc. It takes a while. Never share it."));
                statusRow(c.r(), c.y, f.packOk && !f.mismatch, tr("Game pack"), c.ws().detail);
                if (pk["present"].boolean())
                    statusRow(c.r(), c.y, true, tr("Size"), core::sizeText(pk["size"].num()));
                if (p["abi_match"].type() == launcher::Json::Type::Bool && !p["abi_match"].boolean())
                    cardText(c, tr("Versions differ. Prepare the pack or rebuild the app."), theme::kAmber);
                if (!app.disc.ok)
                {
                    if (blockedBy(c.r(), c.y, tr("Choose your disc first."), tr("Choose your disc"), theme::icon::kChevronRight, true, "togo"))
                        go(c, 1);
                }
                else if (!f.toolsOk)
                {
                    if (blockedBy(c.r(), c.y, tr("The Android tools are missing. Set them up first."), tr("Set up the Android tools"), theme::icon::kChevronRight, true, "togo"))
                        go(c, 0);
                }
                offer(f.mismatch ? tr("Prepare the game pack again") : tr("Prepare the game pack"), tr("Prepare the game pack again"), theme::icon::kChip,
                      free && app.disc.ok && f.toolsOk, [&app] { app.startAndroidPack(); });
                commands = {"python3 tools/android.py pack --recompile-if-needed <your .iso> --progress json"};
                break;
            }
            case 4: // your phone
            {
                stepHeader(c, tr("Connect and unlock the phone, then follow these steps."));
                for (const mob::PhoneRow &ph : f.phones)
                    statusRow(c.r(), c.y, ph.ready, ph.ready ? tr("Phone") : ph.unsupported ? tr("Phone (can't run the game)") : tr("Phone (not allowed)"),
                              ph.ready ? ph.name : ph.name + ": " + ph.problem);
                if (f.phones.empty())
                    cardText(c, p["adb"].str().empty() ? tr("adb is missing. It comes with the Android SDK's platform-tools.")
                                                             : tr("No phone found. Connect it with a cable."), theme::kFaint);
                if (f.ready > 1)
                {
                    cardText(c, tr("Several devices are connected. Choose one."), theme::kAmber);
                    for (const mob::PhoneRow &ph : f.phones)
                    {
                        if (!ph.ready)
                            continue;
                        const bool chosen = ph.serial == f.phoneSerial;
                        if (inlineButton(c.r(), c.y, chosen ? trf("Using {0}", {ph.name}) : trf("Use {0}", {ph.name}),
                                         chosen ? ButtonStyle::Primary : ButtonStyle::Ghost, theme::icon::kCheck, free && !chosen, ph.serial))
                            app.startPhoneSelect(ph.serial);
                    }
                }
                bool unsupported = false;
                for (const mob::PhoneRow &ph : f.phones)
                    unsupported |= ph.unsupported;
                if (!f.phoneOk && f.ready <= 1 && !unsupported)
                {
                    smallHeading(c.r(), c.y, tr("CONNECT YOUR PHONE"));
                    const std::vector<std::string> steps = usbSteps();
                    for (size_t i = 0; i < steps.size(); ++i)
                        cardText(c, steps[i], i + 1 == steps.size() ? theme::kFaint : theme::kDim);
                }
                offer(f.ready > 1 ? tr("Look again") : tr("Look for the phone"), tr("Look again"), theme::icon::kRefresh, free, [&app] {
                    app.mobileDoctorAsked = false;
                    app.startPhoneStatus();
                });
                commands = {"python3 tools/phone.py status --json", "python3 tools/phone.py select --platform android --id <serial>"};
                break;
            }
            case 5: // install
            {
                stepHeader(c, tr("Your saves on the phone stay."));
                const Block block = installBlock(f, app.disc.ok);
                if (g.confirm == "install" && block.text.empty())
                {
                    cardText(c, trf("Install the app and pack on {0}? Your saves stay.", {f.phoneName}), theme::kText);
                    const int pressed = ui::buttonRow(c.r(), c.y, {{trf("Yes, install on {0}", {f.phoneName}), ButtonStyle::Primary, theme::icon::kDownload, free},
                                                               {tr("Not now"), ButtonStyle::Ghost, 0, true}}, 36);
                    if (pressed == 0)
                    {
                        g.confirm.clear();
                        app.startPhoneInstall();
                    }
                    else if (pressed == 1)
                        g.confirm.clear();
                }
                statusRow(c.r(), c.y, f.appOk, tr("The app"), f.appOk ? core::leafName(apk["path"].str()) : tr("Build the app or use a ready-made APK."));
                statusRow(c.r(), c.y, f.packOk && !f.mismatch, tr("Game pack"), f.packOk ? core::leafName(pk["path"].str()) : tr("Not made yet."));
                statusRow(c.r(), c.y, f.phoneOk, tr("Phone"), f.phoneOk ? f.phoneName : tr("No phone is connected yet."));
                if (!block.text.empty())
                {
                    if (blockedBy(c.r(), c.y, block.text, block.label, theme::icon::kChevronRight, true, "togo"))
                        go(c, block.target);
                }
                cardText(c, tr("No USB? Copy both files to the phone and import the pack in the app."), theme::kFaint);
                offer(f.phoneName.empty() ? tr("Install on the phone") : trf("Install on {0}", {f.phoneName}), tr("Install again"), theme::icon::kDownload,
                      free && block.text.empty() && g.confirm != "install", [] { g.confirm = "install"; });
                offerSide(tr("Copy to a folder"), theme::icon::kFolder, free && (apk["present"].boolean() || pk["present"].boolean()), [&app] {
                    pickFolder(tr("Copy the app and the pack to"), launcher::knownFolder(launcher::Folder::Documents), [&app](const std::filesystem::path &folder) { app.startPhoneCopy(folder); });
                });
                commands = {"python3 tools/phone.py install [--serial <serial>]", "python3 tools/phone.py copy-to <folder>"};
                break;
            }
            default: // ready
            {
                stepHeader(c, f.installed ? tr("Done here. Continue on the phone.")
                                          : tr("Nothing to open yet: install the app first."));
                if (f.installed)
                    cardText(c, tr("The app asks for your disc, so put the .iso in the phone's Downloads first."), theme::kText);
                if (f.installed && pk["import_in_app"].boolean())
                    cardText(c, tr("In the app, choose Disc > Import game library. The file is in the phone's Downloads."), theme::kText);
                logsHint(c);
                offer(tr("Open the app on the phone"), tr("Open the app on the phone"), theme::icon::kPlay, free && f.installed, [&app] { app.startPhoneOpen(); });
                g_footer.keepPrimary = true;
                offerSide(tr("Phone log"), theme::icon::kDocument, free && f.ready >= 1, [&app] { app.startPhoneLog(); });
                commands = {"python3 tools/phone.py open", "python3 tools/phone.py log"};
                break;
            }
            }
            detailsFold(c, commands);
        }

        // ---- iPhone / iPad without Xcode: the release's app + the player's own pack = an .ipa for a sideload tool --------------
        bool iosFileWay() { return core::kGame.iosShell && (!launcher::os::kMac || g.iosFile); }

        void switchIosWay(bool file)
        {
            g.iosFile = file;
            g.step[kIos] = 0;
            g.outcomeAt = -1;
        }

        void chooseIosShell(launcher::App &app)
        {
            shell.pending = [&app] {
                std::filesystem::path picked;
                if (platform::openFileDialog(picked, tr("Choose the iPhone app (.ipa)").c_str(), {{tr("iPhone app (*.ipa)").c_str(), "*.ipa"}}))
                {
                    if (app.iosShellFile != picked)
                    {
                        app.iosShellFile = picked;
                        app.iosOwnFile.clear();
                        app.saveSettings();
                    }
                }
            };
        }

        void chooseIosPack(launcher::App &app)
        {
            shell.pending = [&app] {
                std::filesystem::path picked;
                if (!platform::openFileDialog(picked, tr("Choose code pack").c_str(),
                                              {{trf("Game pack (*{0})", {".iospack"}).c_str(), "*.iospack"}}))
                    return;
                const bool added = std::find(app.iosPackFiles.begin(), app.iosPackFiles.end(), picked) == app.iosPackFiles.end();
                if (!added && app.iosUsePacks)
                    return;
                if (added)
                    app.iosPackFiles.push_back(picked);
                app.iosUsePacks = true;
                app.iosOwnFile.clear();
                app.saveSettings();
            };
        }

        void useIosDisc(launcher::App &app)
        {
            app.iosUsePacks = false;
            app.iosOwnFile.clear();
            app.saveSettings();
            if (!app.disc.ok)
                chooseIso();
        }

        void iosFileStep(Ctx &c)
        {
            launcher::App &app = c.app;
            const bool free = c.free;
            const auto showFile = [&app] { launcher::revealFile(app.iosOwnFile); };
            std::vector<std::string> commands = {"python3 tools/ios.py insert --shell <the app>.ipa <your .iso>",
                                                 "python3 tools/ios.py insert --shell <the app>.ipa --pack <your .iospack>"};
            switch (c.step)
            {
            case 0: // the game can be compiled from a disc or supplied as a prebuilt code pack
                stepHeader(c, tr("Choose your own disc or code packs made from your disc. Nothing is uploaded."));
                if (app.iosUsePacks)
                {
                    statusRow(c.r(), c.y, app.iosSourceReady(), tr("Code packs"),
                              app.iosPackFiles.empty() ? tr("Not chosen yet.") : std::to_string(app.iosPackFiles.size()));
                    for (size_t i = 0; i < app.iosPackFiles.size(); ++i)
                    {
                        const std::string name = launcher::pathText(app.iosPackFiles[i].filename());
                        std::error_code ec;
                        cardText(c, std::filesystem::is_regular_file(app.iosPackFiles[i], ec) ? name : trf("Missing: {0}", {name}));
                        if (inlineButton(c.r(), c.y, tr("Remove"), ButtonStyle::Ghost, theme::icon::kCancel, free, std::to_string(i)))
                        {
                            app.iosPackFiles.erase(app.iosPackFiles.begin() + i);
                            app.iosOwnFile.clear();
                            app.saveSettings();
                            break;
                        }
                    }
                    offer(tr("Add code pack"), tr("Add code pack"), theme::icon::kOpenFile, free, [&app] { chooseIosPack(app); });
                    offerSide(tr("Use a disc"), theme::icon::kDisc, free, [&app] { useIosDisc(app); });
                }
                else
                {
                    statusRow(c.r(), c.y, app.disc.ok, tr("Your disc"), app.disc.ok ? launcher::pathText(app.iso.filename()) : tr("Not chosen yet."));
                    offer(tr("Choose your disc"), tr("Choose another"), theme::icon::kOpenFile, free, [] { chooseIso(); });
                    offerSide(tr("Choose code pack"), theme::icon::kOpenFile, free, [&app] { chooseIosPack(app); });
                }
                if (launcher::os::kMac)
                    offerSide(tr("Use Xcode instead"), theme::icon::kChip, free, [] { switchIosWay(false); });
                break;
            case 1: // the app without a game
                stepHeader(c, tr("Download the iPhone app (.ipa) from the release page, then choose it here. It has no game in it yet."));
                statusRow(c.r(), c.y, c.done(), tr("The app"), c.ws().detail);
                offer(tr("Choose the app (.ipa)"), tr("Choose another"), theme::icon::kOpenFile, free, [&app] { chooseIosShell(app); });
                break;
            case 2: // the two put together
            {
                stepHeader(c, tr("Puts your game into the app and saves it as a new file. You don't need a Mac for this."));
                statusRow(c.r(), c.y, c.done(), tr("Your own app"), c.ws().detail);
                bool blocked = false;
                if (!app.iosSourceReady())
                {
                    blocked = true;
                    if (blockedBy(c.r(), c.y, tr("Choose a disc or code pack first."), tr("Choose game source"), theme::icon::kOpenFile, free, "disc"))
                        go(c, 0);
                }
                else if (std::error_code ec; !std::filesystem::is_regular_file(app.iosShellFile, ec))
                {
                    blocked = true;
                    if (blockedBy(c.r(), c.y, tr("Choose the iPhone app first."), tr("Choose the app (.ipa)"), theme::icon::kOpenFile, free, "shell"))
                        chooseIosShell(app);
                }
                cardText(c, tr("Your game is in this file, so don't share it."), theme::kFaint);
                offer(tr("Make my iPhone app"), tr("Make it again"), theme::icon::kChip, free && !blocked, [&app] { app.startIosFile(); });
                if (c.done())
                    offerSide(tr("Show the file"), theme::icon::kFolder, true, showFile);
                break;
            }
            default: // on the device
                stepHeader(c, tr("Connect your iPhone or iPad, open a sideload tool such as iloader, sign in with your Apple ID and install your file."));
                smallHeading(c.r(), c.y, tr("THEN, ON THE DEVICE"));
                cardText(c, tr("1. In Settings > General > VPN & Device Management, trust your Apple ID."), theme::kText);
                cardText(c, tr("2. Turn on Developer Mode in Settings > Privacy & Security."), theme::kText);
                cardText(c, tr("3. Open the app. It asks for your disc: choose the .iso in Files."), theme::kText);
                cardText(c, tr("A free Apple ID's app stops after 7 days. Install it again; saves stay."), theme::kFaint);
                logsHint(c);
                if (!app.iosOwnFile.empty())
                    offerSide(tr("Show the file"), theme::icon::kFolder, true, showFile);
                break;
            }
            detailsFold(c, commands);
        }

        // ---- the iPhone / iPad steps -------------------------------------------------------------------------------
        void iosStep(Ctx &c, const mob::IosFlow &f)
        {
            launcher::App &app = c.app;
            const bool free = c.free;
            std::vector<std::string> commands;
            switch (c.step)
            {
            case 0: // your Mac
            {
                stepHeader(c, tr("Install Xcode and its command line tools on this Mac."));
                statusRow(c.r(), c.y, f.xcodeOk, tr("Xcode"), c.ws().detail);
                if (!f.xcodeOk)
                {
                    for (const std::string &m : f.macProblems)
                        cardText(c, m, theme::kAmber);
                    cardText(c, tr("Install Xcode from the App Store and open it once."));
                    cardText(c, tr("Missing tools? Run xcode-select --install."), theme::kFaint);
                }
                smallHeading(c.r(), c.y, tr("DEVELOPER MODE"));
                cardText(c, tr("Turn on Developer Mode on the device later: Settings > Privacy & Security."), theme::kFaint);
                offer(tr("Check again"), tr("Check again"), theme::icon::kRefresh, free, [&app] { app.startIosStatus(); });
                if (core::kGame.iosShell)
                    offerSide(tr("No Xcode? Make a file"), theme::icon::kDocument, free, [] { switchIosWay(true); });
                commands = {"python3 tools/ios.py setup --progress json"};
                break;
            }
            case 1: // your Apple ID
            {
                stepHeader(c, tr("Add your Apple ID in Xcode. With a free one, the app stops after 7 days."));
                if (g.confirm == "provision")
                {
                    cardText(c, tr("Xcode creates the permission to install the app on your device."), theme::kText);
                    const int pressed = ui::buttonRow(c.r(), c.y, {{tr("Yes, create the profile"), ButtonStyle::Primary, theme::icon::kCheck, free},
                                                               {tr("Not now"), ButtonStyle::Ghost, 0, true}}, 36);
                    if (pressed == 0)
                    {
                        g.confirm.clear();
                        app.startIosProvision();
                    }
                    else if (pressed == 1)
                        g.confirm.clear();
                }
                statusRow(c.r(), c.y, f.signingOk, tr("Signing"), c.ws().detail);
                for (size_t i = 1; i < f.signingProblems.size(); ++i)
                    cardText(c, f.signingProblems[i], theme::kAmber);
                if (f.freeAccount)
                    cardText(c, tr("A free Apple ID's app stops after 7 days. Install it again; saves stay."), theme::kFaint);
                if (f.needProfile)
                    offer(tr("Create the provisioning profile..."), tr("Create the provisioning profile..."), theme::icon::kCheck, free && g.confirm != "provision",
                          [] { g.confirm = "provision"; });
                else
                    offer(tr("Check again"), tr("Check again"), theme::icon::kRefresh, free, [&app] { app.startIosStatus(); });
                if (f.needProfile && !f.signingOk)
                    offerSide(tr("Check again"), theme::icon::kRefresh, free, [&app] { app.startIosStatus(); });
                commands = {"python3 tools/ios.py setup --progress json", "python3 tools/ios.py setup --provision --progress json"};
                break;
            }
            case 2: // your iPhone / iPad
            {
                stepHeader(c, tr("Choose a real iPhone or iPad for the app."));
                for (const mob::IosDevice &d : f.devices)
                {
                    std::string detail = trf("{0}  \xC2\xB7  iOS {1}", {d.model, d.os});
                    if (!d.usable)
                        detail += "  \xC2\xB7  " + d.problem;
                    statusRow(c.r(), c.y, d.usable, d.name.empty() ? tr("Device") : d.name, detail);
                }
                if (f.devices.empty())
                    cardText(c, tr("Connect and unlock your iPhone or iPad, tap Trust and turn on Developer Mode."), theme::kFaint);
                if (f.usable > 1)
                {
                    cardText(c, tr("Several devices are connected. Choose one."), theme::kAmber);
                    for (const mob::IosDevice &d : f.devices)
                    {
                        if (!d.usable)
                            continue;
                        const bool chosen = d.id == f.deviceId && f.deviceOk;
                        if (inlineButton(c.r(), c.y, chosen ? trf("Using {0}", {d.name}) : trf("Use {0}", {d.name}),
                                         chosen ? ButtonStyle::Primary : ButtonStyle::Ghost, theme::icon::kCheck, free && !chosen, d.id))
                            app.startIosSelect(d.id, d.name);
                    }
                }
                offer(tr("Look again"), tr("Look again"), theme::icon::kRefresh, free, [&app] { app.startIosStatus(); });
                commands = {"python3 tools/ios.py devices --progress json", "python3 tools/phone.py select --platform ios --id <id>"};
                break;
            }
            case 3: // build the app
            {
                stepHeader(c, tr("Builds the app from your disc and signs it with your Apple ID."));
                statusRow(c.r(), c.y, f.built, tr("The app"), c.ws().detail);
                const bool quick = app.iosOpt == "quick";
                if (ui::choiceRow("#iosopt-lto", {c.body.x, c.y, std::min(c.body.w, px(620)), px(54)}, tr("Optimised (recommended)"),
                                  tr("Slower to build, best for playing."), !quick, free))
                    app.iosOpt = "lto";
                c.y += px(58);
                if (ui::choiceRow("#iosopt-quick", {c.body.x, c.y, std::min(c.body.w, px(620)), px(54)}, tr("Quick"),
                                  tr("Builds much faster, but the game runs a bit slower."), quick, free))
                    app.iosOpt = "quick";
                c.y += px(66);
                bool blocked = false;
                if (!f.xcodeOk || !f.signingOk)
                {
                    blocked = true;
                    if (blockedBy(c.r(), c.y, !f.xcodeOk ? tr("Xcode needs a look first.") : tr("Signing isn't set up yet"), !f.xcodeOk ? tr("Your Mac") : tr("Your Apple ID"), theme::icon::kChevronRight, true, "togo"))
                        go(c, !f.xcodeOk ? 0 : 1);
                }
                else if (!f.discOk)
                {
                    blocked = true;
                    if (blockedBy(c.r(), c.y, tr("Choose your disc first."), tr("Choose your disc"), theme::icon::kOpenFile, free, "disc"))
                        chooseIso();
                }
                else if (f.codeMissing)
                {
                    blocked = true;
                    if (blockedBy(c.r(), c.y, tr("Build the game in Setup first, then come back."), tr("Open Setup"), theme::icon::kChevronRight, true, "setup"))
                        openSetup(kStepGame);
                }
                offer(tr("Build for iPhone / iPad"), tr("Build again"), theme::icon::kChip, free && !blocked, [&app] { app.startIosBuild(); });
                commands = {std::string("python3 tools/ios.py build --opt ") + (quick ? "quick" : "lto") + " --progress json"};
                break;
            }
            case 4: // install
            {
                stepHeader(c, tr("Keep the device unlocked and plugged in."));
                statusRow(c.r(), c.y, f.built, tr("The app"), f.built ? tr("The app is built") : tr("Not built yet"));
                statusRow(c.r(), c.y, f.deviceOk, tr("Device"), f.deviceOk ? f.deviceName : c.wiz->steps[2].detail);
                bool blocked = false;
                if (!f.built)
                {
                    blocked = true;
                    if (blockedBy(c.r(), c.y, tr("The app isn't built yet"), tr("Build the app"), theme::icon::kChevronRight, true, "togo"))
                        go(c, 3);
                }
                else if (!f.deviceOk)
                {
                    blocked = true;
                    if (blockedBy(c.r(), c.y, c.wiz->steps[2].detail, tr("Your iPhone / iPad"), theme::icon::kChevronRight, true, "togo"))
                        go(c, 2);
                }
                cardText(c, tr("You may need to trust your certificate on the device. The last step shows how."),
                     theme::kFaint);
                offer(tr("Install and open"), tr("Install again"), theme::icon::kDownload, free && !blocked, [&app] { app.startIosInstall(); });
                offerSide(tr("Show log"), theme::icon::kDocument, free && f.deviceOk, [&app] { app.startIosLog(); });
                commands = {"python3 tools/ios.py install --opt <quick|lto> --progress json", "python3 tools/ios.py run --progress json"};
                break;
            }
            case 5: // your disc
            {
                stepHeader(c, tr("Put your .iso on the device (AirDrop, iCloud Drive or Files). The app asks for it."));
                const std::string foldLabel = g.advanced ? tr("Hide") : tr("Copy the disc to the device over the cable (advanced)");
                const char32_t foldIcon = g.advanced ? theme::icon::kChevronDown : theme::icon::kChevronRight;
                if (ui::button(foldLabel + "##iosadv", {c.body.x, c.y, ui::buttonWidth(foldLabel, foldIcon), px(theme::tap(34))}, ButtonStyle::Ghost, foldIcon))
                {
                    g.advanced = !g.advanced;
                    g.ask = g.advanced;
                }
                const float foldTop = c.y;
                c.y += px(theme::tap(34) + 8);
                if (g.advanced)
                {
                    std::error_code ec;
                    const std::uintmax_t onDisk = app.disc.ok ? std::filesystem::file_size(app.iso, ec) : 0;
                    const double discSize = ec || onDisk == 0 ? 4.5 * double(1 << 30) : double(onDisk); // (not readable here: the usual size)
                    notice(c.r(), c.y, theme::kAmber, tr("This takes a while"),
                           tr("If you stop halfway, the game can't read the disc until you copy it again."));
                    if (g.confirm == "disc")
                    {
                        cardText(c, trf("Copies your disc ({0}) to the device. It needs that much free space.", {core::sizeText(discSize)}), theme::kText);
                        const int pressed = ui::buttonRow(c.r(), c.y, {{tr("Copy the disc now"), ButtonStyle::Primary, theme::icon::kDisc, free && f.deviceOk},
                                                                   {tr("Not now"), ButtonStyle::Ghost, 0, true}}, 36);
                        if (pressed == 0)
                        {
                            g.confirm.clear();
                            app.startIosPushDisc();
                        }
                        else if (pressed == 1)
                            g.confirm.clear();
                    }
                    else if (inlineButton(c.r(), c.y, tr("Copy disc to device"), ButtonStyle::Secondary, theme::icon::kDisc, free && f.deviceOk && app.disc.ok, "iosdisc"))
                        g.confirm = "disc";
                    if (!app.disc.ok)
                        cardText(c, tr("Choose your disc first."), theme::kAmber);
                    else if (!f.deviceOk)
                        cardText(c, tr("Connect and choose your iPhone or iPad first."), theme::kAmber);
                    showFold(c, foldTop);
                }
                offer(tr("Got it"), {}, theme::icon::kCheck, true, [&c] {
                    g.discAck = true;
                    go(c, c.step + 1);
                });
                commands = {"python3 tools/ios.py push-disc <your .iso> --progress json"};
                break;
            }
            default: // ready
            {
                stepHeader(c, f.installed ? tr("Installed. Do these once on the device.")
                                          : tr("Nothing to open yet: install the app first."));
                cardText(c, tr("1. In Settings > General > VPN & Device Management, trust your Apple ID."), theme::kText);
                cardText(c, tr("2. Turn on Developer Mode in Settings > Privacy & Security."), theme::kText);
                cardText(c, tr("3. Open the app. It asks for your disc: choose the .iso in Files."), theme::kText);
                cardText(c, tr("A free Apple ID's app stops after 7 days. Install it again; saves stay."), theme::kFaint);
                logsHint(c);
                offer(tr("Open the app on the device"), tr("Open the app on the device"), theme::icon::kPlay, free && f.installed && f.deviceOk,
                      [&app] { app.startIosRun(); });
                g_footer.keepPrimary = true;
                offerSide(tr("Show log"), theme::icon::kDocument, free && f.deviceOk, [&app] { app.startIosLog(); });
                commands = {"python3 tools/ios.py run --progress json", "python3 tools/ios.py log"};
                break;
            }
            }
            detailsFold(c, commands);
        }

        // the card's one-line state, for when the step data isn't there yet
        void waiting(Rect area, const std::string &line, const std::string &button, std::function<void()> run, bool busy)
        {
            ui::card(area);
            float y = area.y + px(28);
            const Rect r{area.x + px(26), y, area.w - px(52), 0};
            if (busy)
                ui::spinner(r.x + px(9), y + px(11), px(7), theme::kDim, px(1.8f));
            ui::label(kFontBody, px(theme::bodyText()), {r.x + (busy ? px(26) : 0), y, r.w, px(22)}, theme::kDim, line);
            y += px(40);
            if (!button.empty() && inlineButton(r, y, button, ButtonStyle::Secondary, theme::icon::kRefresh, !busy, "check"))
                run();
        }

        // what the page needs at its first frame after being closed, and the words a test fixture gives it ("open": ...)
        void arrive()
        {
            if (g.arrivedFrame == ui::state.frame)
                return;
            g.arrivedFrame = ui::state.frame;
            const bool fresh = g.lastFrame == 0 || g.lastFrame + 1 < ui::state.frame;
            g.lastFrame = ui::state.frame;
            launcher::App &app = *shell.app;
            if (fresh)
            {
                g.confirm.clear();
                g.details = g.advanced = false;
                if (shell.returned && shell.returnPos >= 0)
                {
                    // back from a task: the step that started it, with its result on the card
                    g.platform = std::clamp(shell.returnPos / 100, 0, 1);
                    g.step[g.platform] = shell.returnPos % 100;
                    g.outcomeAt = shell.outcome.valid ? shell.returnPos : -1;
                }
                else if (!shell.returned)
                {
                    g.step[0] = g.step[1] = -1; // opened again: from the first step
                    g.outcomeAt = -1;
                }
            }
            const std::string &words = app.mobileOpen;
            if (words.empty())
                return;
            if (words.find("overview") != std::string::npos)
            {
                g.overview = g.wantOverview = true; // the overview's own words stay for it to read
                return;
            }
            for (const std::string &w : core::splitParts(words, ' '))
            {
                if (w == "ios")
                    g.platform = kIos;
                else if (w == "android")
                    g.platform = kAndroid;
                else if (w.rfind("step:", 0) == 0)
                    g.wantStep = w.substr(5);
                else if (w.rfind("confirm:", 0) == 0)
                    g.confirm = w.substr(8);
                else if (w == "file")
                    g.iosFile = true;
                else if (w == "advanced")
                    g.advanced = g.ask = true;
                else if (w == "wdetails")
                    g.details = g.ask = true;
            }
            g.overview = g.wantOverview = false;
            app.mobileOpen.clear();
        }
    }

    // ---- what sheets.cpp and the other pages use ----------------------------------------------------------------------

    bool mobileOverview()
    {
        arrive();
        g.overview = g.wantOverview;
        return g.overview;
    }

    float drawMobileHeader(Rect content)
    {
        arrive();
        const float h = px(theme::tap(36));
        float y = content.y;
        const std::string label = g.overview ? tr("Step by step") : tr("Overview");
        const char32_t icon = g.overview ? theme::icon::kChevronRight : theme::icon::kList;
        const float bw = ui::buttonWidth(label, icon);
        if (!g.overview)
        {
            std::vector<std::string> options = {tr("Android"), tr("iPhone / iPad")};
            int selected = g.platform;
            if (ui::segmented("#mplatform", {content.x, y, std::min(px(300), content.w - bw - px(8)), h}, options, selected) && selected != g.platform)
            {
                g.platform = selected;
                g.confirm.clear();
                g.details = false;
            }
            if (!launcher::os::kMac && !core::kGame.iosShell)
                ui::label(kFontBody, px(theme::smallText()), {content.x + px(312), y, px(260), h}, theme::kFaint, tr("iPhone / iPad builds need a Mac"));
        }
        if (ui::button(label + "##moverview", {content.right() - bw, y, bw, h}, ButtonStyle::Ghost, icon))
            g.wantOverview = !g.overview;
        return y + h + px(14);
    }

    float drawMobileWizard(Rect content, Rect view)
    {
        arrive();
        launcher::App &app = *shell.app;
        const int p = g.platform;
        const bool fixture = app.mobileFixture;
        Rect area{content.x, content.y, content.w, std::max(view.bottom() - content.y - px(14), px(160))};
        const float bottom = area.bottom();

        // ---- what this platform knows ----
        mob::Flow flow;
        mob::IosFlow ios;
        mob::Wizard wiz;
        bool ready = false;
        if (p == kAndroid)
        {
            if (!fixture && !app.phoneAsked && !app.busy())
                app.startPhoneStatus();
            if (app.phone.isObject())
            {
                flow = mob::evaluate({app.phone, app.mobileDoctor, app.disc.ok, app.phoneInstalledRun, app.phoneChosen});
                wiz = mob::androidWizard(flow, app.disc.ok);
                ready = true;
            }
            else
                waiting(area, app.busy() && app.task->kind == "phone_status" ? tr("Checking the Android tools and the phone...") : tr("Not checked yet."),
                        tr("Check"), [&app] { app.startPhoneStatus(); }, app.busy());
        }
        else if (iosFileWay())
        {
            std::error_code ec;
            const std::string shellName = std::filesystem::is_regular_file(app.iosShellFile, ec) ? launcher::pathText(app.iosShellFile.filename()) : "";
            const std::string ownName = std::filesystem::is_regular_file(app.iosOwnFile, ec) ? launcher::pathText(app.iosOwnFile.filename()) : "";
            wiz = mob::iosFileWizard(app.iosSourceReady(), shellName, ownName);
            ready = true;
        }
        else if (!launcher::os::kMac)
        {
            ui::card(area);
            float y = area.y + px(26);
            const Rect r{area.x + px(26), y, area.w - px(52), 0};
            ui::label(kFontSemibold, px(theme::type(21)), {r.x, y, r.w, px(30)}, theme::kText, tr("You need a Mac with Xcode to build for iOS"));
            y += px(40);
        }
        else
        {
            if (!fixture && !app.iosAsked && !app.busy())
                app.startIosStatus();
            ios = mob::iosEvaluate({app.ios, app.iosDevices, app.iosLines, app.iosChosen, app.disc.ok, app.iosBuilt,
                                    app.iosInstalledRun, app.iosDiscPushed || g.discAck});
            if (ios.checked)
            {
                wiz = mob::iosWizard(ios);
                ready = true;
            }
            else
                waiting(area, app.busy() && app.task->kind.rfind("ios_", 0) == 0 ? tr("Checking Xcode, signing and your device...") : tr("Not checked yet."),
                        tr("Check again"), [&app] { app.startIosStatus(); }, app.busy());
        }
        if (!ready)
            return bottom;

        // a fixture asked for a step; else the first one
        if (!g.wantStep.empty())
        {
            for (size_t i = 0; i < wiz.steps.size(); ++i)
                if (wiz.steps[i].id == g.wantStep)
                    g.step[p] = int(i);
            g.wantStep.clear();
        }
        if (g.step[p] < 0 || g.step[p] >= int(wiz.steps.size()))
            g.step[p] = 0;
        const int cur = g.step[p];
        shell.pagePos = p * 100 + cur;

        // ---- the rail, then the card ----
        Ctx c{app, {}, 0, !app.busy(), p, cur, &wiz};
        const int clicked = drawRail(core::cutTop(area, px(56)), wiz, p, cur);
        if (clicked >= 0 && clicked != cur)
            go(c, clicked);
        core::cutTop(area, px(6));
        ui::card(area);
        render::pushClip(area);
        g_footer = Footer();
        const float footerH = g_footerH > 0 ? g_footerH : px(theme::touchFirst ? 80 : 72);
        Rect inner{area.x + px(26), area.y + px(22), area.w - px(52), area.h - px(22)};
        const Rect footer = core::cutBottom(inner, footerH);
        rect({area.x, footer.y, area.w, 1}, theme::ink(0.05f));
        const ui::Id scrollId = ui::id("#mobile-scroll", p * 10 + cur);
        ui::beginScroll(scrollId, {area.x, inner.y, area.w, inner.h - px(4)});
        c.body = inner;
        c.y = inner.y;
        c.scroll = scrollId;
        if (p == kAndroid)
            androidStep(c, flow);
        else if (iosFileWay())
            iosFileStep(c);
        else
            iosStep(c, ios);
        // a question that just opened sits at the top of the card: bring the top into view if the card was scrolled down
        static std::string lastConfirm;
        if (g.confirm != lastConfirm)
        {
            lastConfirm = g.confirm;
            if (!g.confirm.empty() && g.confirm != "disc")
                ui::scrollIntoView(scrollId, inner.y, inner.y + px(40));
        }
        ui::endScroll(scrollId, c.y + px(16));
        // the step's state, in the card's top right corner (it stays while the card scrolls)
        const bool failed = shell.outcome.valid && !shell.outcome.ok && !shell.outcome.cancelled && g.outcomeAt == p * 100 + cur;
        ui::statusBadge(ui::id("#mstepbadge", p * 10 + cur), area.right() - px(40), area.y + px(38), px(15),
                        app.busy() ? ui::Status::Running : failed ? ui::Status::Failed : wiz.steps[size_t(cur)].done ? ui::Status::Good : ui::Status::Missing, cur + 1);
        const float before = g_footerH;
        drawFooter(c, footer.inset(0, px(10)), cur + 1 == int(wiz.steps.size()));
        if (std::fabs(g_footerH - before) > 0.5f)
            ui::keepAnimating(); // the footer changed its rows: once more with the room it needs
        render::popClip();
        return bottom;
    }

    void chooseApk(launcher::App &app)
    {
        shell.pending = [&app] {
            std::filesystem::path picked;
            if (platform::openFileDialog(picked, tr("Choose the Android app (APK)").c_str(), {{tr("Android app (*.apk)").c_str(), "*.apk"}}))
            {
                app.apkPath = launcher::pathText(picked);
                app.phoneInstalledRun = false;
                app.saveSettings();
                app.startPhoneStatus();
            }
        };
    }

    std::vector<std::string> usbSteps()
    {
        return {tr("1. In Settings > About phone, tap Build number seven times."),
                tr("2. Turn on USB debugging under Developer options."),
                tr("3. Connect the phone with a data cable and choose File transfer."),
                tr("4. On the phone, tick Always allow and tap Allow."),
                tr("5. Choose Look again. Wireless debugging also works.")};
    }
}
