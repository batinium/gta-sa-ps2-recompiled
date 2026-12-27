// See file_picker.h. Places at the left (home, downloads, every drive), the folder's content at the right. Mouse, finger and
// keyboard: up / down and Enter in the list, Backspace for the folder above, Tab for the buttons, Escape cancels.
// A controller uses up / down and A in the list, the shoulders for buttons, B to cancel.
#include "file_picker.h"

#include "shell.h"

#include "core/i18n.h"
#include "core/text.h"
#include "model/system.h"
#include "util/env.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace screens
{
    using namespace render;
    using core::withAlpha;
    using platform::PickRequest;
    using ui::ButtonStyle;

    namespace
    {
        constexpr size_t kMostEntries = 5000; // a folder with more shows its first ones
        constexpr float kRowHeight = 44;      // a finger's height

        struct Entry
        {
            fs::path path;
            std::string name, size;
            bool folder = false;
        };
        struct Place
        {
            std::string name;
            fs::path path;
            char32_t icon;
        };
        struct Picker
        {
            bool open = false, picked = false;
            PickRequest::Kind kind = PickRequest::Kind::Open;
            std::string title, fileName;
            std::vector<std::string> patterns; // lower case; empty: every file
            bool everyFile = false;
            fs::path folder, result, home;
            std::vector<Entry> entries;
            std::vector<Place> places;
            bool unreadable = false;
            int selected = -1;
        };
        Picker g;
        fs::path g_lastFolder; // where the last file was chosen: the next dialog without a folder of its own starts there

        // "*.zip;*.dff": the only patterns the launcher uses
        bool wantedFile(const std::string &name)
        {
            if (g.everyFile || g.patterns.empty())
                return true;
            const std::string low = core::lowerAscii(name);
            for (const std::string &p : g.patterns)
                if (core::endsWith(low, p))
                    return true;
            return false;
        }

        void readFolder(const fs::path &folder)
        {
            g.folder = folder;
            g.entries.clear();
            g.selected = -1;
            std::error_code ec;
            fs::directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec);
            g.unreadable = bool(ec);
            for (; !ec && it != fs::directory_iterator() && g.entries.size() < kMostEntries; it.increment(ec))
            {
                Entry e;
                e.path = it->path();
                e.name = launcher::pathText(e.path.filename());
                std::error_code entryError;
                e.folder = it->is_directory(entryError);
                if (e.name.empty() || e.name[0] == '.' || (!e.folder && (g.kind == PickRequest::Kind::Folder || !wantedFile(e.name))))
                    continue;
#if defined(__APPLE__) && !defined(SA_LAUNCHER_SDL3)
                // An unfiltered launcher selection accepts an app bundle just like the system picker.
                if (e.folder && g.kind == PickRequest::Kind::Open && g.patterns.empty() && e.path.extension() == ".app")
                    e.folder = false;
                else
#endif
                if (!e.folder)
                {
                    const auto bytes = it->file_size(entryError);
                    if (entryError) // a link to nothing, a socket
                        continue;
                    e.size = core::sizeText(double(bytes));
                }
                g.entries.push_back(std::move(e));
            }
            std::sort(g.entries.begin(), g.entries.end(), [](const Entry &a, const Entry &b) {
                if (a.folder != b.folder)
                    return a.folder;
                return core::lowerAscii(a.name) < core::lowerAscii(b.name);
            });
            platform::window.needsRedraw = true;
        }

        // the places: the person's folders and every mounted drive (a Deck's SD card is under /run/media)
        void readPlaces()
        {
            g.places.clear();
            auto add = [](const std::string &name, const fs::path &path, char32_t icon) {
                std::error_code ec;
                if (!path.empty() && fs::is_directory(path, ec))
                    g.places.push_back({name, path, icon});
            };
            const fs::path downloads = launcher::knownFolder(launcher::Folder::Downloads);
#ifdef _WIN32
            g.home = sa_env::strOr("USERPROFILE");
#else
            g.home = sa_env::strOr("HOME");
#endif
            add(tr("Home folder"), g.home, theme::icon::kFolder);
            if (downloads != g.home)
                add(tr("Downloads"), downloads, theme::icon::kDownload);
#if defined(_WIN32) && !defined(SA_LAUNCHER_SDL3)
            // Do not probe network shares and removable devices until the player chooses one.
            const unsigned drives = platform::pickerDriveMask();
            for (unsigned i = 0; i < 26; ++i)
                if (drives & (1u << i))
                {
                    const std::string drive = std::string(1, char('A' + i)) + ":";
                    g.places.push_back({drive, fs::path(drive + "/"), theme::icon::kDrive});
                }
#elif defined(__APPLE__)
            const fs::path volumes("/Volumes");
            add(launcher::pathText(volumes.filename()), volumes, theme::icon::kDrive);
#elif defined(__linux__)
            std::ifstream mounts("/proc/self/mounts");
            std::string line;
            while (std::getline(mounts, line) && g.places.size() < 12)
            {
                std::istringstream fields(line);
                std::string device, at;
                fields >> device >> at;
                for (size_t i; (i = at.find("\\040")) != std::string::npos;) // the kernel's way to write a space
                    at.replace(i, 4, " ");
                if (at.rfind("/run/media/", 0) == 0 || at.rfind("/media/", 0) == 0 || at.rfind("/mnt/", 0) == 0)
                    add(launcher::pathText(fs::path(at).filename()), at, theme::icon::kDrive);
            }
#endif
#ifndef _WIN32
            add(tr("Computer"), "/", theme::icon::kChip);
#endif
        }

        void pickerDone(const fs::path &path)
        {
            g.result = path;
            g.picked = !path.empty();
            g.open = false;
            g_lastFolder = g.folder;
        }

        // "name (2).ext" when the name is taken: this dialog never replaces a file
        fs::path freeName(const fs::path &folder, const std::string &name)
        {
            const fs::path original = launcher::pathFrom(name).filename();
            fs::path path = folder / original;
            std::error_code ec;
            for (int i = 2; fs::exists(path, ec); ++i)
            {
                if (i >= 1000)
                    return {};
                path = folder / original.stem();
                path += " (" + std::to_string(i) + ")";
                path += original.extension();
            }
            return ec ? fs::path{} : path;
        }

        void pickerEnter(const Entry &entry)
        {
            if (entry.folder)
                readFolder(fs::path(entry.path)); // a copy: the list it is in goes away
            else if (g.kind == PickRequest::Kind::Open)
                pickerDone(entry.path);
        }

        void listKeys(ui::Id scroll, Rect rows)
        {
            const platform::Input &in = platform::input;
            if (in.key(platform::kKeyBackspace) && g.folder.has_relative_path())
                return readFolder(g.folder.parent_path());
            const int count = int(g.entries.size());
            const int page = std::max(1, int(rows.h / px(kRowHeight)) - 1);
            int step = in.key(platform::kKeyDown) ? 1 : in.key(platform::kKeyUp) ? -1 : in.key(platform::kKeyPageDown) ? page : in.key(platform::kKeyPageUp) ? -page : 0;
            if (step && count)
            {
                g.selected = g.selected < 0 ? 0 : std::clamp(g.selected + step, 0, count - 1);
                ui::state.focusVisible = false; // Enter is the list's now, not the last button's
                const float top = rows.y + float(g.selected) * px(kRowHeight);
                ui::scrollIntoView(scroll, top, top + px(kRowHeight));
            }
            else if (in.key(platform::kKeyEnter) && !ui::state.focusVisible && g.selected >= 0 && g.selected < count)
                pickerEnter(Entry(g.entries[size_t(g.selected)]));
        }

        void entryRow(const Entry &entry, int index, Rect r, int &pressed)
        {
            const bool usable = entry.folder || g.kind == PickRequest::Kind::Open;
            const auto hit = ui::interact(ui::id("#entry", index), r, false, usable);
            if (hit.clicked)
                pressed = index;
            const float lit = g.selected == index ? 1.0f : hit.w->hover * 0.5f;
            if (lit > 0)
                rect(r.inset(0, px(1)), withAlpha(theme::kPink, 0.20f * lit), px(8));
            const char32_t icon = entry.folder ? theme::icon::kFolder : theme::icon::kDocument;
            drawIcon(kFontIcons, px(17), r.x + px(22), r.cy(), entry.folder ? theme::kAmber : theme::kDim, icon);
            const float sizeW = entry.folder ? 0 : px(90);
            ui::label(kFontBody, px(theme::bodyText()), {r.x + px(44), r.y, r.w - px(52) - sizeW, r.h}, usable ? theme::kText : theme::kFaint, entry.name);
            if (sizeW > 0)
                ui::label(kFontBody, px(theme::smallText()), {r.right() - sizeW - px(8), r.y, sizeW, r.h}, theme::kFaint, entry.size, ui::Align::Right);
        }
    }

    void openFilePicker(const PickRequest &request)
    {
        g = {};
        g.open = true;
        g.kind = request.kind;
        g.title = request.title;
        bool every = request.types.empty();
        for (const platform::FileType &t : request.types)
        {
            std::istringstream list(t.pattern);
            for (std::string p; std::getline(list, p, ';');)
                if (p == "*")
                    every = every || request.types.size() == 1;
                else if (!p.empty())
                    g.patterns.push_back(core::lowerAscii(p[0] == '*' ? p.substr(1) : p));
        }
        g.everyFile = every;
        fs::path start = request.start;
        if (request.kind == PickRequest::Kind::Save)
        {
            g.fileName = launcher::pathText(start.filename());
            start = start.parent_path();
        }
        readPlaces();
        std::error_code ec;
        for (const fs::path &p : {start, g_lastFolder, launcher::knownFolder(launcher::Folder::Downloads), g.home, g.home.root_path()})
            if (!p.empty() && fs::is_directory(p, ec))
            {
                readFolder(p);
                break;
            }
        if (g.folder.empty() && !g.places.empty())
            readFolder(g.places.front().path);
        ui::state.focus = 0; // Enter that opened this must not press the button again
        ui::state.focusVisible = false;
        platform::window.needsRedraw = true;
    }

    bool filePickerOpen() { return g.open; }
    void cancelFilePicker()
    {
        g.open = false;
        platform::window.needsRedraw = true;
    }
    bool filePickerResult(fs::path &out)
    {
        if (g.picked)
            out = g.result;
        return g.picked;
    }

    void drawFilePicker(Rect window)
    {
        if (!g.open)
            return;
        if (platform::input.key(platform::kKeyEscape))
            return cancelFilePicker();
        const Layer previous = setLayer(Layer::Overlay);
        ui::beginLayer(kLayerPicker, true);
        ui::pushId("picker");
        rect(window, theme::kScrim);
        ui::interact(ui::id("#scrim"), window, false);
        const float margin = px(24);
        Rect box{0, 0, std::min(window.w - 2 * margin, px(1000)), std::min(window.h - 2 * margin, px(660))};
        box.x = std::round((window.w - box.w) / 2);
        box.y = std::round((window.h - box.h) / 2);
        dialogPanel(box);
        const Rect in = box.inset(px(20), px(16));
        ui::label(kFontSemibold, px(theme::kHeading - 1), {in.x, in.y, in.w, px(28)}, theme::kText, g.title);

        // the folder above, and where this is
        const float tap = px(40), gap = px(8);
        const Rect bar{in.x, in.y + px(36), in.w, tap};
        const std::string up = tr("Folder above");
        const float upW = ui::buttonWidth(up, theme::icon::kBack);
        fs::path go;
        if (ui::button(up, {bar.x, bar.y, upW, tap}, ButtonStyle::Secondary, theme::icon::kBack, g.folder.has_relative_path()))
            go = g.folder.parent_path();
        ui::label(kFontMono, px(theme::smallText()), {bar.x + upW + px(12), bar.y, bar.w - upW - px(12), tap}, theme::kDim, launcher::pathText(g.folder));

        const float top = bar.bottom() + px(10), bottom = in.bottom() - tap - px(12);
        Rect list{in.x, top, in.w, bottom - top};
        if (!g.places.empty() && in.w > px(320))
        {
            const float placesW = std::min(px(190), in.w * .34f);
            const ui::Id places = ui::id("#places");
            ui::beginScroll(places, {in.x, top, placesW, list.h});
            float y = top;
            for (size_t i = 0; i < g.places.size(); ++i, y += tap + px(4))
                if (ui::button(g.places[i].name + "##place" + std::to_string(i), {in.x, y, placesW, tap},
                               g.places[i].path == g.folder ? ButtonStyle::Secondary : ButtonStyle::Ghost, g.places[i].icon))
                    go = g.places[i].path;
            ui::endScroll(places, y);
            list.x += placesW + px(12);
            list.w -= placesW + px(12);
        }

        const ui::Id scroll = ui::id("#list-" + launcher::pathText(g.folder)); // every folder starts at its top
        const Rect rows = list.inset(px(6), px(4));
        listKeys(scroll, rows);
        rect(list, theme::shade(0.18f), px(10));
        const float rowH = px(kRowHeight);
        int pressed = -1;
        const float offset = ui::beginScroll(scroll, rows);
        if (g.entries.empty())
            ui::paragraph(kFontBody, px(theme::bodyText()), {rows.x + px(10), rows.y + px(12), rows.w - px(20), 0}, theme::kFaint,
                          g.unreadable ? tr("This folder can't be opened.") : g.kind == PickRequest::Kind::Folder ? tr("No folders in here.") : tr("Nothing to choose in this folder."));
        const size_t first = size_t(std::max(0.0f, std::floor(offset / rowH))), last = first + size_t(rows.h / rowH) + 2;
        for (size_t i = first; i < std::min(last, g.entries.size()); ++i) // only the rows in view
            entryRow(g.entries[i], int(i), {rows.x, rows.y + float(i) * rowH, rows.w - px(8), rowH}, pressed);
        ui::endScroll(scroll, rows.y + float(g.entries.size()) * rowH);

        // the buttons
        const float y = in.bottom() - tap;
        float x = in.right();
        auto right = [&](const std::string &label, ButtonStyle style, char32_t icon) {
            const float w = ui::buttonWidth(label, icon);
            x -= w;
            const bool hit = ui::button(label, {x, y, w, tap}, style, icon);
            x -= gap;
            return hit;
        };
        if (g.kind == PickRequest::Kind::Folder && right(tr("Use this folder"), ButtonStyle::Primary, theme::icon::kCheck))
            pickerDone(g.folder);
        if (g.kind == PickRequest::Kind::Save && right(tr("Save here"), ButtonStyle::Primary, theme::icon::kSave))
            pickerDone(freeName(g.folder, g.fileName));
        if (right(tr("Cancel"), ButtonStyle::Ghost, 0))
            cancelFilePicker();
        if (g.kind == PickRequest::Kind::Save)
            ui::label(kFontBody, px(theme::bodyText()), {in.x, y, x - in.x, tap}, theme::kDim, g.fileName);
        else if (g.kind == PickRequest::Kind::Open && !g.patterns.empty())
        {
            bool every = g.everyFile;
            const float textX = in.x + px(58);
            if (ui::toggle(tr("All files"), {in.x, y + px(8), px(44), px(24)}, every))
            {
                g.everyFile = every;
                readFolder(fs::path(g.folder));
            }
            ui::label(kFontBody, px(theme::bodyText()), {textX, y, x - textX, tap}, theme::kDim, tr("All files"));
        }
        ui::popId();
        ui::endLayer();
        setLayer(previous);
        if (!g.open)
            return;
        if (!go.empty())
            readFolder(go);
        else if (pressed >= 0 && pressed < int(g.entries.size()))
            pickerEnter(Entry(g.entries[size_t(pressed)]));
    }
}
