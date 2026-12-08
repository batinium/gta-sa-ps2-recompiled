// The Manual setup page: the downloads an antivirus, a company network or a proxy can block (a certificate error, a
// download that stops), listed one by one - what it is for, the address to copy, the file's name, the folder it goes in,
// what to do after - with Copy address, Open folder and Check (is it there, and does its checksum fit). Nothing is
// downloaded or unpacked here: the person saves the file in a browser and the next build finds it (tools/toolchain.py,
// android_deps.py, android_env.py). The list is launcher/data/offline_manifest.json (model/offline.h); the same list is
// docs/OFFLINE_SETUP.md. Reached from Settings, Logs, Setup's build-tools step and a failed download's card.
#include "shell.h"

#include "core/i18n.h"
#include "model/offline.h"
#include "model/os.h"
#include "model/system.h"

#include <map>
#include <set>

namespace fs = std::filesystem;

namespace screens
{
    using namespace render;
    using core::withAlpha;
    using ui::ButtonStyle;
    namespace of = launcher::offline;

    namespace
    {
        struct State
        {
            std::map<std::string, of::Status> status; // by entry id
            std::set<std::string> fullyChecked;       // the checksum was compared (Check): the quick look keeps that answer
            double scannedAt = -100, lastDraw = -100;
            std::string focus;                        // the entry to scroll to once (a failed download's, a link)
            std::set<std::string> open;               // the groups the person opened (the phone-tools group is folded)
            bool focused = false;
        };
        State g;

        // the groups in the order they are shown, with the heading's words (the manifest's "group")
        struct Group
        {
            const char *id, *title;
            bool folded;
        };
        const Group kGroups[] = {{"tools", TR_NOOP("BUILD TOOLS"), false},
                                 {"libs", TR_NOOP("LIBRARIES THE BUILD COMPILES"), false},
                                 {"update", TR_NOOP("UPDATES"), false},
                                 {"phone", TR_NOOP("ANDROID BUILD TOOLS (ONLY TO BUILD THE PHONE APP)"), true}};

        std::string sizeText(const of::Item &it)
        {
            if (it.size <= 0)
                return tr("size not listed");
            char t[32];
            const double mb = double(it.size) / 1e6;
            std::snprintf(t, sizeof(t), mb < 10 ? "%.1f MB" : "%.0f MB", mb);
            return (it.approx ? tr("about") + " " : std::string()) + t;
        }

        ui::Status badgeOf(const of::Status &s)
        {
            switch (s.state)
            {
            case of::State::Done: return ui::Status::Good;
            case of::State::Found: return ui::Status::Warning;
            case of::State::Wrong: return ui::Status::Failed;
            default: return ui::Status::Missing;
            }
        }

        std::string stateText(const of::Status &s)
        {
            switch (s.state)
            {
            case of::State::Done: return tr("Done");
            case of::State::Found: return tr("File found, not checked yet");
            case of::State::Wrong: return tr("Doesn't match");
            case of::State::Manual: return tr("Do it by hand");
            default: return tr("Missing");
            }
        }

        core::Color stateColor(const of::Status &s)
        {
            switch (s.state)
            {
            case of::State::Done: return theme::kTeal;
            case of::State::Found: return theme::kAmber;
            case of::State::Wrong: return theme::kRed;
            default: return theme::kDim;
            }
        }

        // the quick look at every entry here (no hashing); a checksum compared by Check stays until the file is gone or changes state
        void scan(App &app, bool full)
        {
            const of::Dirs dirs = of::dirsFor(app);
            for (const of::Item *it : of::itemsHere())
            {
                const bool kept = !full && g.fullyChecked.count(it->id);
                const of::Status quick = of::check(*it, dirs, full);
                if (full)
                    g.fullyChecked.insert(it->id);
                if (kept && quick.state == of::State::Found)
                    continue; // still the file Check compared
                if (!full && quick.state == of::State::Missing)
                    g.fullyChecked.erase(it->id);
                g.status[it->id] = quick;
            }
            g.scannedAt = ui::state.wall;
        }

        void checkOne(App &app, const of::Item &it)
        {
            const of::Status st = of::check(it, of::dirsFor(app), true);
            g.fullyChecked.insert(it.id);
            g.status[it.id] = st;
            toast(st.state == of::State::Done ? trf("{0}: done.", {tr(it.title)})
                  : st.state == of::State::Wrong ? trf("{0}: the file doesn't match.", {tr(it.title)})
                  : st.state == of::State::Manual ? trf("{0}: the launcher can't tell; follow the steps.", {tr(it.title)})
                                                  : trf("{0}: not there yet.", {tr(it.title)}),
                  st.state == of::State::Done ? theme::kTeal : 0);
        }

        // the folder as the person sees it ("~" for the home)
        std::string shownPath(const fs::path &p)
        {
            std::string t = launcher::pathText(p);
            const std::string home = launcher::pathText(launcher::knownFolder(launcher::Folder::Documents).parent_path());
            if (!home.empty() && t.rfind(home, 0) == 0)
                t = "~" + t.substr(home.size());
            return t;
        }
    }

    void offlineOpen(App &app, const std::string &entry)
    {
        (void)app;
        g.focus = entry;
        g.focused = false;
        g.scannedAt = -100;
        if (!entry.empty())
            if (const of::Item *it = of::find(entry))
                g.open.insert(it->group); // a folded group opens for the entry it holds
        openSheet(Sheet::Offline);
    }

    // --screen sheet:offline, offline-blocked (a failed download's entry in view), offline-phone (the folded group open)
    void offlineDemo(const std::string &which)
    {
        g = State();
        if (which == "blocked")
            g.focus = of::hostKey() == "windows" ? "llvm-mingw" : "lib-zlib";
        if (which == "phone") // the folded group, opened and scrolled to
        {
            g.open.insert("phone");
            g.focus = "android-gradle";
        }
    }

    float drawOfflineBody(App &app, Rect r)
    {
        const bool phone = r.w < px(560);
        const bool hasFileManager = launcher::caps().hasFileManager;
        if (ui::state.wall - g.lastDraw > 0.6 || ui::state.wall - g.scannedAt > 2.0)
            scan(app, false); // the first frame after it opened, and again every couple of seconds (a file just saved shows up)
        g.lastDraw = ui::state.wall;
        const of::Dirs dirs = of::dirsFor(app);
        const std::vector<const of::Item *> here = of::itemsHere();

        float y = r.y;
        y += ui::paragraph(kFontBody, px(theme::bodyText()), {r.x, y, std::min(r.w, px(720)), 0}, theme::kDim,
                           launcher::caps().runsTools
                               ? tr("Downloads blocked? Save these files in a browser and put them in the folders shown.")
                               : tr("To update the app, open the address in the phone's browser.")) + px(10);

        // the summary and the page-wide buttons
        int need = 0, done = 0;
        for (const of::Item *it : here)
            if (it->required)
            {
                ++need;
                done += g.status[it->id].state == of::State::Done ? 1 : 0;
            }
        if (here.empty())
        {
            y += ui::paragraph(kFontBody, px(theme::bodyText()), {r.x, y, r.w, 0}, theme::kDim,
                               tr("There is nothing to put here on this device.")) + px(10);
        }
        else
        {
            ui::label(kFontSemibold, px(theme::bodyText()), {r.x, y, r.w, px(24)}, done == need && need > 0 ? theme::kTeal : theme::kText,
                      need > 0 ? trf("{0} of {1} needed files are in place", {std::to_string(done), std::to_string(need)})
                               : tr("Nothing here is required on this system"));
            y += px(30);
        }
        {
            const float lineH = px(theme::tap(36));
            std::vector<std::string> labels = {tr("Check all")};
            std::vector<char32_t> icons = {theme::icon::kRefresh};
            const fs::path guide = app.root / "docs" / "OFFLINE_SETUP.md";
            std::error_code ec;
            const bool hasGuide = hasFileManager && fs::is_regular_file(guide, ec);
            if (hasGuide)
            {
                labels.push_back(tr("Open the guide"));
                icons.push_back(theme::icon::kDocument);
            }
            std::vector<float> widths;
            for (size_t i = 0; i < labels.size(); ++i)
                widths.push_back(ui::buttonWidth(labels[i], icons[i]));
            std::vector<Rect> rects;
            const float h = flowRects(widths, r.x, y, r.w, lineH, &rects);
            if (!here.empty() && ui::button(labels[0], rects[0], ButtonStyle::Secondary, icons[0], need > 0))
            {
                scan(app, true);
                toast(tr("Checked."));
            }
            if (hasGuide && ui::button(labels[1], rects[1], ButtonStyle::Ghost, icons[1]))
                launcher::openFile(guide);
            y += h + px(18);
        }

        const float pad = px(14);
        const float lineH = px(theme::tap(34));
        for (const Group &grp : kGroups)
        {
            std::vector<const of::Item *> list;
            for (const of::Item *it : here)
                if (it->group == grp.id)
                    list.push_back(it);
            if (list.empty())
                continue;
            const bool folded = grp.folded && !g.open.count(grp.id);
            if (grp.folded)
            {
                const std::string head = trf("{0} ({1})", {tr(grp.title), std::to_string(list.size())});
                const std::string label = (folded ? tr("Show") : tr("Hide")) + "##grp" + grp.id;
                const float bw = ui::buttonWidth(tr(folded ? "Show" : "Hide"), folded ? theme::icon::kChevronRight : theme::icon::kChevronDown);
                ui::eyebrow(r.x, y + px(6), theme::kFaint, ui::shownText(head));
                if (ui::button(label, {r.right() - bw, y - px(4), bw, px(theme::tap(32))}, ButtonStyle::Ghost, folded ? theme::icon::kChevronRight : theme::icon::kChevronDown))
                {
                    if (folded)
                        g.open.insert(grp.id);
                    else
                        g.open.erase(grp.id);
                }
                y += px(theme::tap(32)) + px(8);
            }
            else
            {
                ui::eyebrow(r.x, y, theme::kFaint, tr(grp.title));
                y += px(26);
            }
            if (folded)
                continue;
            for (const of::Item *itp : list)
            {
                const of::Item &it = *itp;
                const of::Status st = g.status[it.id];
                const float textX = r.x + pad + px(34);
                const float textW = r.w - pad * 2 - px(34);
                const std::string title = tr(it.title);
                const std::string why = tr(it.why);
                const std::string steps = tr(it.steps);
                const std::string saveAs = it.kind == "page" ? std::string() : trf("Save as: {0}  ({1})", {it.filename, sizeText(it)});
                const std::string putIn = trf("Put it in: {0}", {shownPath(of::targetDir(it, dirs))});
                const float small = px(theme::smallText());
                const float body = px(theme::bodyText());

                std::vector<std::string> labels = {tr("Copy address") + "##a" + it.id, tr("Open page") + "##p" + it.id};
                std::vector<char32_t> icons = {theme::icon::kLink, theme::icon::kOpen};
                if (hasFileManager)
                {
                    labels.push_back(tr("Open folder") + "##f" + it.id);
                    icons.push_back(theme::icon::kFolder);
                }
                else
                {
                    labels.push_back(tr("Copy folder path") + "##f" + it.id);
                    icons.push_back(theme::icon::kLink);
                }
                labels.push_back(tr("Check") + "##c" + it.id);
                icons.push_back(theme::icon::kCheck);
                std::vector<float> widths;
                for (size_t i = 0; i < labels.size(); ++i)
                    widths.push_back(ui::buttonWidth(ui::shownText(labels[i]), icons[i]));
                const float buttonsH = flowRects(widths, 0, 0, textW, lineH, nullptr);

                const std::string status = stateText(st) + (st.detail.empty() ? std::string() : " - " + st.detail);
                const float titleH = ui::paragraphHeight(kFontSemibold, body, textW, title, 1.3f);
                float h = pad + titleH + px(4) + ui::paragraphHeight(kFontBody, small, textW, why) + px(6);
                if (!saveAs.empty())
                    h += ui::paragraphHeight(kFontBody, small, textW, saveAs) + px(2);
                h += ui::paragraphHeight(kFontBody, small, textW, putIn) + px(2);
                h += px(6) + ui::paragraphHeight(kFontBody, small, textW, steps) + px(6);
                h += ui::paragraphHeight(kFontSemibold, small, textW, status) + px(10) + buttonsH + pad;

                const Rect box{r.x, y, r.w, h};
                if (g.focus == it.id && !g.focused)
                {
                    ui::scrollIntoView(ui::id("#sheet-scroll", int(Sheet::Offline)), box.y - px(8), box.bottom() + px(8));
                    g.focused = true;
                }
                ui::card(box, g.focus == it.id ? withAlpha(theme::kPink, 0.10f) : 0, st.state == of::State::Done ? theme::kTeal : st.state == of::State::Wrong ? theme::kRed : 0);
                ui::statusBadge(ui::id("#off" + it.id), r.x + pad + px(12), box.y + pad + px(12), px(10), badgeOf(st));
                float ty = box.y + pad;
                ty += ui::paragraph(kFontSemibold, body, {textX, ty, textW, 0}, theme::kText, title, 1.3f) + px(4);
                ty += ui::paragraph(kFontBody, small, {textX, ty, textW, 0}, theme::kDim, why) + px(6);
                if (!saveAs.empty())
                    ty += ui::paragraph(kFontBody, small, {textX, ty, textW, 0}, theme::kText, saveAs) + px(2);
                ty += ui::paragraph(kFontBody, small, {textX, ty, textW, 0}, theme::kText, putIn) + px(2);
                ty += px(6);
                ty += ui::paragraph(kFontBody, small, {textX, ty, textW, 0}, theme::kDim, steps) + px(6);
                ty += ui::paragraph(kFontSemibold, small, {textX, ty, textW, 0}, stateColor(st), status) + px(10);
                std::vector<Rect> rects;
                flowRects(widths, textX, ty, textW, lineH, &rects);
                if (ui::button(labels[0], rects[0], ButtonStyle::Secondary, icons[0]))
                    toast(launcher::copyText(it.url) ? tr("The address is copied.") : tr("Couldn't reach the clipboard."));
                if (ui::button(labels[1], rects[1], ButtonStyle::Ghost, icons[1]))
                    launcher::openUrl(it.url);
                if (ui::button(labels[2], rects[2], ButtonStyle::Ghost, icons[2]))
                {
                    const fs::path dir = of::targetDir(it, dirs);
                    if (hasFileManager)
                    {
                        std::error_code ec;
                        fs::create_directories(dir, ec); // a folder that does not exist yet: made, so there is somewhere to save into
                        launcher::openFolder(dir);
                    }
                    else
                        toast(launcher::copyText(launcher::pathText(dir)) ? tr("The folder's path is copied.") : tr("Couldn't reach the clipboard."));
                }
                if (ui::button(labels[3], rects[3], ButtonStyle::Ghost, icons[3]))
                    checkOne(app, it);
                y += h + px(10);
            }
            y += px(10);
        }
        (void)phone;
        return y;
    }
}
