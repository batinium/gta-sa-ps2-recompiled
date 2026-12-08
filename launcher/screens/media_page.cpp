// The Media page: what the game's capture keys saved - screenshots (F8), videos (F12) and bug captures (F9) - newest first,
// with a thumbnail for each picture, and Open, Show in the file manager, Copy path and Delete (asked first) for each. Nothing
// is uploaded and nothing is decoded but PNGs: a video shows its length, not a frame. The model is model/media.h.
// docs/LAUNCHER.md "Media".
#include "shell.h"

#include "core/i18n.h"
#include "core/png.h"
#include "model/media.h"
#include "model/os.h"
#include "model/thumbs.h"
#include "model/system.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <map>

namespace fs = std::filesystem;

namespace screens
{
    using namespace render;
    using core::withAlpha;
    using core::mix;
    using core::rgb;
    using ui::ButtonStyle;
    namespace md = launcher::media;

    namespace
    {
        constexpr size_t kMaxItems = 300;

        constexpr float kAheadPx = 420; // rows this far outside the window are read ahead (after the visible ones)

        struct State
        {
            double scannedAt = -100;
            md::Roots roots;
            std::vector<md::Item> items;
            int filter = 0;                   // an index of kFilters
            std::string confirm;              // the path whose Delete is waiting for a yes
            std::string expanded;             // the capture whose state.txt is shown
            bool thumbPending = false;        // a picture is being read (model/thumbs.h, off the UI thread)
            std::string demo;                 // a state to show once the list is read (screenshots)
        };
        State g;

        // the filter's options, in order: all, then one kind each
        constexpr int kFilterAll = -1;
        constexpr int kFilters[] = {kFilterAll, int(md::Kind::Screenshot), int(md::Kind::Photo), int(md::Kind::Video), int(md::Kind::Capture)};

        // the item's thumbnail, read off the UI thread (and kept by model/thumbs.h, so it is there again after a scroll or a
        // return to the page); null while it is read or when it can't be. `visible`: on screen now, read before the rest.
        std::shared_ptr<const launcher::thumbs::Mosaic> mosaicFor(const md::Item &it, bool *pending, bool visible = true)
        {
            std::shared_ptr<const launcher::thumbs::Mosaic> m;
            const fs::path pic = md::picture(it);
            if (pic.empty())
                return m;
            if (launcher::thumbs::get(pic, md::fileStamp(it), m, visible) == launcher::thumbs::State::Pending && pending)
                *pending = true;
            return m;
        }

        // r lies within `margin` of the visible window. r and currentClip() are in the same coordinates (the clip comes back
        // without the offset a scrolled list draws under); comparing r moved by that offset against it put a scrolled row
        // far from where it was drawn, so after a scroll no row counted as on screen and no thumbnail was asked for.
        bool nearScreen(Rect r, float margin)
        {
            const Rect clip = render::currentClip();
            return r.bottom() > clip.y - margin && r.y < clip.bottom() + margin && r.right() > clip.x && r.x < clip.right();
        }
        bool onScreen(Rect r) { return nearScreen(r, 0); }

        const char *kindName(md::Kind k)
        {
            switch (k)
            {
            case md::Kind::Screenshot: return TR_NOOP("SCREENSHOT");
            case md::Kind::Video: return TR_NOOP("VIDEO");
            case md::Kind::Capture: return TR_NOOP("BUG CAPTURE");
            case md::Kind::Photo: return TR_NOOP("PHOTO");
            }
            return "";
        }

        core::Color kindColor(md::Kind k)
        {
            return k == md::Kind::Screenshot ? theme::kTeal : k == md::Kind::Video ? theme::kPink : k == md::Kind::Photo ? theme::kPinkHi : theme::kAmber;
        }

        void rescan(App &app, bool force, double every = 2.0)
        {
            if (!force && ui::state.wall - g.scannedAt < every)
                return;
            g.roots = md::rootsFor(app.screenshotsFolder(), app.recordingsFolder(), app.capturesFolder(), app.photosFolder());
            g.items = md::scan(g.roots);
            if (g.items.size() > kMaxItems)
                g.items.resize(kMaxItems);
            g.scannedAt = ui::state.wall;
        }

        void drawThumbTile(Rect r, const md::Item &it, int index)
        {
            rect(r, theme::kWell, px(8));
            std::shared_ptr<const launcher::thumbs::Mosaic> m;
            const bool visible = onScreen(r);
            if (visible || nearScreen(r, kAheadPx))
                m = mosaicFor(it, &g.thumbPending, visible);
            if (m)
            {
                pushClip(r);
                drawMosaic(r, *m, 1.0f, px(8));
                popClip();
            }
            else
            {
                // waiting for its picture: a slow sheen over the well, so a row that is loading doesn't look empty
                if (visible && !md::picture(it).empty())
                {
                    const float t = float(0.5 + 0.5 * std::sin(ui::state.wall * 4.0 + double(index) * 0.7));
                    gradient(r, theme::ink(0.05f + 0.06f * t), theme::ink(0.015f), px(8));
                }
                const char32_t icon = it.kind == md::Kind::Video     ? theme::icon::kPlay
                                      : it.kind == md::Kind::Capture ? theme::icon::kBug
                                      : it.kind == md::Kind::Photo   ? theme::icon::kCamera
                                                                     : theme::icon::kImage;
                drawIcon(kFontIcons, px(it.kind == md::Kind::Video ? 30 : 24), r.cx(), r.cy(), theme::kFaint, icon);
            }
            if (it.kind == md::Kind::Video && it.seconds > 0)
            {
                const std::string len = md::lengthText(it.seconds);
                const float w = ui::pillWidth(len);
                ui::pill({r.right() - w - px(6), r.bottom() - px(24), w, px(18)}, len, theme::kDim);
            }
            if (it.kind == md::Kind::Capture && it.frames > 0)
            {
                const std::string n = trf("{0} frames", {std::to_string(it.frames)});
                const float w = ui::pillWidth(n);
                ui::pill({r.right() - w - px(6), r.bottom() - px(24), w, px(18)}, n, theme::kDim);
            }
            outline(r, theme::ink(0.12f), px(1), px(8));
            (void)index;
        }
    }

    // A thumbnail: the picture itself (render::image(), bilinear from the glyph atlas), the size closest above the one on
    // screen. With SA_LAUNCHER_THUMB_IMAGE=0 the old horizontal colour strips, each a gradient rectangle overlapping its
    // neighbours by half a pixel. Nothing is drawn (the well shows) for the one frame the atlas is full.
    void drawMosaic(Rect r, const launcher::thumbs::Mosaic &m, float alpha, float radius)
    {
        if (m.cols <= 0 || m.rows <= 0)
            return;
        if (launcher::thumbs::imageThumbs() && !m.small.empty())
        {
            const bool big = r.w > float(m.cols) * 1.25f;
            const bool placed = big ? render::image(r, m.id * 2 + 1, m.cols * 2, m.rows * 2, m.big.data(), alpha, radius)
                                    : render::image(r, m.id * 2, m.cols, m.rows, m.small.data(), alpha, radius);
            if (!placed)
                ui::wakeAt(ui::state.wall); // the atlas is cleared before the next frame: draw it again then
            return;
        }
        const float cw = r.w / float(m.cols), ch = r.h / float(m.rows);
        for (const launcher::thumbs::Seg &s : m.segs)
            rectEx({r.x + s.x0 * cw, r.y + float(s.y) * ch, (s.x1 - s.x0) * cw + 0.5f, ch + 0.5f}, core::fade(s.a, alpha),
                   core::fade(s.b, alpha), {}, 0, 0, Gradient::Horizontal);
    }

    void mediaDemo(const std::string &which) { g.demo = which; }

    float drawMediaBody(App &app, Rect r)
    {
        rescan(app, false);
        if (!g.demo.empty() && !g.items.empty())
        {
            for (const md::Item &it : g.items)
            {
                if (g.demo == "details" && it.kind == md::Kind::Capture)
                    g.expanded = launcher::pathText(it.path);
                if (g.demo == "delete")
                    g.confirm = launcher::pathText(it.path);
                if ((g.demo == "details" && it.kind == md::Kind::Capture) || (g.demo == "delete"))
                    break;
            }
            if (g.demo == "videos")
                g.filter = 3;
            if (g.demo == "photos")
                g.filter = 2;
            g.demo.clear();
        }
        ui::wakeAt(g.scannedAt + 2.0);
        g.thumbPending = false;
        launcher::thumbs::newFrame();
        float y = r.y;
        const bool hasFileManager = launcher::caps().hasFileManager;

        y += ui::paragraph(kFontBody, px(theme::bodyText()), {r.x, y, r.w, 0}, theme::kDim,
                           tr("Newest first. Everything stays on this computer."))
             + px(14);

        // the folders: where each kind goes (F8 screenshots, F12 videos, F9 bug captures)
        if (hasFileManager)
        {
            struct Place
            {
                const char *label;
                fs::path path;
            };
            const Place places[] = {{TR_NOOP("Screenshots (F8)"), g.roots.screenshots},
                                    {TR_NOOP("Photos (camera)"), g.roots.photos},
                                    {TR_NOOP("Videos (F12)"), g.roots.recordings},
                                    {TR_NOOP("Bug captures (F9)"), g.roots.captures}};
            constexpr size_t kPhotos = 1; // made when it is opened: the game writes it only once a photo is taken
            const float lineH = px(theme::tap(34));
            std::vector<float> widths;
            for (const Place &p : places)
                widths.push_back(ui::buttonWidth(tr(p.label), theme::icon::kFolder));
            std::vector<Rect> rects;
            const float h = flowRects(widths, r.x, y, r.w, lineH, &rects);
            for (size_t i = 0; i < std::size(places); ++i)
            {
                std::error_code ec;
                const bool there = fs::is_directory(places[i].path, ec);
                const std::string &label = tr(places[i].label);
                if (ui::button(label, rects[i], ButtonStyle::Ghost, i == kPhotos ? theme::icon::kCamera : theme::icon::kFolder,
                               there || (i == kPhotos && !places[i].path.empty())))
                {
                    if (i == kPhotos && !there)
                        fs::create_directories(places[i].path, ec);
                    launcher::openFolder(places[i].path);
                }
                ui::tooltip(ui::id(label, 1), rects[i],
                            there ? launcher::pathText(places[i].path) : trf("Nothing yet: {0}", {launcher::pathText(places[i].path)}));
            }
            y += h + px(12);
        }

        // the filter, with the counts
        int counts[5] = {int(g.items.size()), 0, 0, 0, 0}; // by kFilters
        uint64_t total = 0;
        for (const md::Item &it : g.items)
        {
            for (size_t f = 1; f < std::size(kFilters); ++f)
                counts[f] += kFilters[f] == int(it.kind) ? 1 : 0;
            total += it.bytes;
        }
        {
            const bool narrow = r.w < px(560);
            const std::vector<std::string> options = {
                narrow ? trf("All {0}", {std::to_string(counts[0])}) : trf("All ({0})", {std::to_string(counts[0])}),
                narrow ? trf("Shots {0}", {std::to_string(counts[1])}) : trf("Screenshots ({0})", {std::to_string(counts[1])}),
                narrow ? trf("Photos {0}", {std::to_string(counts[2])}) : trf("Photos ({0})", {std::to_string(counts[2])}),
                narrow ? trf("Videos {0}", {std::to_string(counts[3])}) : trf("Videos ({0})", {std::to_string(counts[3])}),
                narrow ? trf("Bugs {0}", {std::to_string(counts[4])}) : trf("Bug captures ({0})", {std::to_string(counts[4])})};
            ui::segmented("#media-filter", {r.x, y, std::min(r.w, px(760)), px(theme::tap(38))}, options, g.filter);
            y += px(theme::tap(38)) + px(10);
        }
        ui::label(kFontBody, px(theme::smallText()), {r.x, y, r.w, px(18)}, theme::kFaint,
                  trf("{0} in all", {md::sizeText(total)}));
        y += px(26);

        const bool wide = r.w >= px(560);
        const float pad = px(12);
        int shown = 0;
        for (size_t i = 0; i < g.items.size(); ++i)
        {
            const md::Item &it = g.items[i];
            if (g.filter > 0 && g.filter < int(std::size(kFilters)) && kFilters[g.filter] != int(it.kind))
                continue;
            ++shown;
            const std::string pathStr = launcher::pathText(it.path);
            const bool confirming = g.confirm == pathStr;
            const bool expanded = g.expanded == pathStr;

            // geometry: a thumbnail beside the text (wide) or above it (narrow)
            const float thumbW = wide ? px(176) : r.w - 2 * pad;
            const float thumbH = std::round(thumbW * 9.0f / 16.0f);
            const float textW = wide ? r.w - 3 * pad - thumbW : r.w - 2 * pad;
            const float lineH = px(theme::tap(34));

            // the buttons, by what the row does now
            struct Btn
            {
                std::string label, id;
                char32_t icon;
                ButtonStyle style;
            };
            std::vector<Btn> btns;
            const std::string idx = "##m" + std::to_string(i);
            if (confirming)
            {
                btns.push_back({tr("Delete"), "Delete" + idx + "y", theme::icon::kCancel, ButtonStyle::Danger});
                btns.push_back({tr("Keep"), "Keep" + idx, 0, ButtonStyle::Secondary});
            }
            else
            {
                if (hasFileManager)
                {
                    btns.push_back({it.kind == md::Kind::Capture ? tr("Open folder") : tr("Open"), "Open" + idx, theme::icon::kOpen, ButtonStyle::Secondary});
                    btns.push_back({trf("Show in {0}", {launcher::os::kFileManager}), "Show" + idx, theme::icon::kFolder, ButtonStyle::Ghost});
                }
                btns.push_back({tr("Copy path"), "Copy" + idx, theme::icon::kLink, ButtonStyle::Ghost});
                if (it.kind == md::Kind::Capture)
                    btns.push_back({expanded ? tr("Hide details") : tr("Details"), "Details" + idx, expanded ? theme::icon::kChevronDown : theme::icon::kChevronRight,
                                    ButtonStyle::Ghost});
                btns.push_back({tr("Delete"), "Delete" + idx, theme::icon::kCancel, ButtonStyle::Ghost});
            }
            std::vector<float> widths;
            for (const Btn &b : btns)
                widths.push_back(ui::buttonWidth(b.label, b.icon));
            const float btnH = flowRects(widths, 0, 0, textW, lineH, nullptr);

            std::vector<std::string> details;
            if (expanded)
                details = md::captureDetails(it, 16);
            const float detailsH = expanded ? px(14) + float(details.size()) * px(18) + (it.files.empty() ? 0.0f : px(22)) : 0.0f;
            const bool hasSummary = it.kind == md::Kind::Capture && !it.summary.empty();
            const float confirmH = confirming ? px(24) : 0.0f;
            const float textH = px(24) + px(20) + (hasSummary ? px(20) : 0.0f) + px(8) + confirmH + btnH;
            const float inner = wide ? std::max(thumbH, textH) : thumbH + px(12) + textH;
            const float cardH = inner + 2 * pad + detailsH;
            const Rect card{r.x, y, r.w, cardH};
            ui::card(card);

            const Rect thumb{card.x + pad, card.y + pad, thumbW, thumbH};
            drawThumbTile(thumb, it, int(i));
            const ui::Interaction tin = ui::interact(ui::id("#media-thumb", int(i)), thumb, true);
            if (tin.hovered)
                rect(thumb, theme::ink(0.07f), px(8));
            if (tin.clicked)
            {
                if (it.kind == md::Kind::Capture)
                    g.expanded = expanded ? "" : pathStr;
                else if (hasFileManager)
                    launcher::openFile(it.path);
            }
            if (tin.hovered && hasFileManager)
                ui::setCursor(platform::Cursor::Hand);

            const float tx = wide ? thumb.right() + pad : card.x + pad;
            float ty = wide ? card.y + pad : thumb.bottom() + px(12);
            // title line: the kind's tag, then the name
            {
                const std::string tag = tr(kindName(it.kind));
                const float tw = ui::pillWidth(tag);
                ui::pill({tx, ty + px(3), tw, px(18)}, tag, kindColor(it.kind));
                ui::label(kFontSemibold, px(theme::bodyText()), {tx + tw + px(8), ty, textW - tw - px(8), px(24)}, theme::kText, it.name);
                ty += px(24);
            }
            {
                std::string meta = md::timeText(it.time) + "  \xC2\xB7  " + md::sizeText(it.bytes);
                if (it.kind == md::Kind::Video && it.seconds > 0)
                    meta += "  \xC2\xB7  " + md::lengthText(it.seconds);
                if (it.kind == md::Kind::Capture)
                    meta += "  \xC2\xB7  " + trf("{0} frames", {std::to_string(it.frames)});
                if (it.kind == md::Kind::Screenshot || it.kind == md::Kind::Photo)
                    if (std::shared_ptr<const launcher::thumbs::Mosaic> t; launcher::thumbs::cached(md::picture(it), md::fileStamp(it), t))
                        meta += "  \xC2\xB7  " + std::to_string(t->srcW) + " \xC3\x97 " + std::to_string(t->srcH);
                ui::label(kFontBody, px(theme::smallText()), {tx, ty, textW, px(20)}, theme::kDim, meta);
                ty += px(20);
            }
            if (hasSummary)
            {
                ui::label(kFontBody, px(theme::smallText()), {tx, ty, textW, px(20)}, theme::kFaint, it.summary);
                ty += px(20);
            }
            ty += px(8);
            if (confirming)
            {
                const char *what = it.kind == md::Kind::Capture ? TR_NOOP("Delete this capture and everything in its folder? This can't be undone.")
                                   : it.kind == md::Kind::Video ? TR_NOOP("Delete this video? This can't be undone.")
                                   : it.kind == md::Kind::Photo ? TR_NOOP("Delete this photo? This can't be undone.")
                                                                : TR_NOOP("Delete this screenshot? This can't be undone.");
                ui::label(kFontBody, px(theme::smallText()), {tx, ty, textW, px(22)}, theme::kAmber, tr(what));
                ty += px(24);
            }
            std::vector<Rect> rects;
            flowRects(widths, tx, ty, textW, lineH, &rects);
            for (size_t b = 0; b < btns.size(); ++b)
            {
                if (!ui::button(btns[b].label + btns[b].id.substr(btns[b].id.find("##")), rects[b], btns[b].style, btns[b].icon))
                    continue;
                const std::string &id = btns[b].id;
                if (id.rfind("Open", 0) == 0)
                    it.kind == md::Kind::Capture ? launcher::openFolder(it.path) : launcher::openFile(it.path);
                else if (id.rfind("Show", 0) == 0)
                    it.kind == md::Kind::Capture ? launcher::openFolder(it.path.parent_path()) : launcher::revealFile(it.path);
                else if (id.rfind("Copy", 0) == 0)
                    toast(launcher::copyText(pathStr) ? tr("The path is copied.") : tr("Couldn't reach the clipboard."));
                else if (id.rfind("Details", 0) == 0)
                    g.expanded = expanded ? "" : pathStr;
                else if (id.rfind("Delete", 0) == 0 && id.back() == 'y')
                {
                    std::string error;
                    if (md::remove(g.roots, it, error))
                    {
                        toast(tr("Deleted."));
                        g.confirm.clear();
                        if (expanded)
                            g.expanded.clear();
                        rescan(app, true);
                        ui::keepAnimating();
                        return y + cardH; // the list changed under the loop: the next frame draws it again
                    }
                    toast(trf("Couldn't delete it: {0}", {error}), theme::kAmber);
                    g.confirm.clear();
                }
                else if (id.rfind("Delete", 0) == 0)
                    g.confirm = pathStr;
                else if (id.rfind("Keep", 0) == 0)
                    g.confirm.clear();
            }

            if (expanded)
            {
                const Rect well{card.x + pad, card.bottom() - detailsH - pad + px(6), card.w - 2 * pad, detailsH - px(6)};
                rect(well, theme::kWell, px(8));
                float dy = well.y + px(8);
                for (const std::string &line : details)
                {
                    ui::label(kFontBody, px(theme::smallText()), {well.x + px(10), dy, well.w - px(20), px(18)}, theme::kDim, line);
                    dy += px(18);
                }
                if (!it.files.empty())
                    ui::label(kFontBody, px(theme::smallText()), {well.x + px(10), dy + px(4), well.w - px(20), px(18)}, theme::kFaint,
                              trf("Also in the folder: {0}", {it.files}));
            }
            y += cardH + px(10);
        }

        if (shown == 0)
        {
            const Rect box{r.x, y, r.w, px(96)};
            ui::card(box);
            drawIcon(kFontIcons, px(24), box.x + px(34), box.cy(), theme::kFaint, theme::icon::kOpenFile);
            ui::paragraph(kFontBody, px(theme::bodyText()), {box.x + px(66), box.y + px(16), box.w - px(82), 0}, theme::kDim,
                          g.items.empty() ? tr("Nothing yet. In the game, press F8 for a screenshot or F12 for a video.")
                                          : tr("Nothing of this kind yet."));
            y += box.h + px(10);
        }
        else if (g.items.size() >= kMaxItems)
            y += ui::paragraph(kFontBody, px(theme::smallText()), {r.x, y, r.w, 0}, theme::kFaint,
                               trf("The newest {0} are shown. Older ones are in the folders above.", {std::to_string(kMaxItems)}));
        if (g.thumbPending)
            ui::wakeAt(ui::state.wall + 0.05); // pictures are being read off the UI thread: pick them up as they land
        return y;
    }

    // ---- Home's gallery tile ----------------------------------------------------------------------------------------
    // The newest pictures (screenshots, camera photos, a bug capture's middle frame), one at a time, crossfading every few
    // seconds; a click opens the Media page. The pictures are mosaics read off the UI thread (model/thumbs.h): a slide
    // waits until its picture is in, so the tile never shows a half-read one and the window never waits for a PNG.
    namespace
    {
        constexpr int kSlides = 8;            // the newest pictures it cycles through
        constexpr double kSlideSeconds = 4.0; // each one's time
        constexpr double kFadeSeconds = 0.8;  // the crossfade at the end of it

        struct Gallery
        {
            double start = -1; // the slide's clock (wall)
            int shown = 0;     // the slide on screen
            int next = -1;     // the one fading in (-1: none)
            double fadeFrom = 0;
        };
        Gallery gal;

        std::vector<const md::Item *> galleryPictures()
        {
            std::vector<const md::Item *> out;
            for (const md::Item &it : g.items)
                if (!md::picture(it).empty())
                {
                    out.push_back(&it);
                    if (int(out.size()) == kSlides)
                        break;
                }
            return out;
        }
    }

    float galleryTileHeight(float width) { return px(44) + std::round((width - px(24)) * 9.0f / 16.0f) + px(44); }

    void drawGalleryTile(App &app, Rect box, bool still)
    {
        rescan(app, false, 6.0);
        launcher::thumbs::newFrame();
        ui::wakeAt(g.scannedAt + 6.0); // a new screenshot shows up without a click
        const std::vector<const md::Item *> pics = galleryPictures();
        const int n = int(pics.size());
        const ui::Interaction in = ui::interact(ui::id("#gallery-tile"), box, true);
        ui::Widget &w = *in.w;
        const Rect card = glassPanel(box, w.hover, 0.80f, 0.72f);
        // the header: the icon, "Gallery", how many, the way in
        const float hy = card.y + px(22);
        drawIcon(kFontIcons, px(15), card.x + px(22), hy, theme::kPink, theme::icon::kImage);
        ui::label(kFontSemibold, px(theme::bodyText()), {card.x + px(40), card.y + px(10), card.w - px(120), px(24)}, theme::kText, tr("Gallery"));
        const float arrowX = card.right() - px(20);
        drawIcon(kFontIcons, px(11), arrowX, hy, withAlpha(theme::kDim, 0.4f + 0.6f * w.hover), theme::icon::kChevronRight);
        if (!g.items.empty())
        {
            const std::string count = std::to_string(int(g.items.size()));
            const float cw = ui::pillWidth(count);
            ui::pill({arrowX - px(14) - cw, hy - px(9), cw, px(18)}, count, theme::kDim);
        }
        const Rect pic{card.x + px(12), card.y + px(44), card.w - px(24), std::round((card.w - px(24)) * 9.0f / 16.0f)};
        rect(pic, theme::kWell, px(8));

        if (n == 0)
        {
            drawIcon(kFontIcons, px(28), pic.cx(), pic.cy() - px(14), theme::kFaint, theme::icon::kImage);
            ui::label(kFontBody, px(theme::smallText()), {pic.x + px(12), pic.cy() + px(8), pic.w - px(24), px(20)}, theme::kDim,
                      tr("No pictures yet"), ui::Align::Centre);
            ui::label(kFontBody, px(theme::smallText()), {pic.x, card.bottom() - px(36), pic.w, px(24)}, theme::kFaint,
                      tr("Ctrl+Shift+F8 in the game takes a screenshot"));
            gal = Gallery{};
        }
        else
        {
            const double now = ui::state.wall;
            if (gal.start < 0)
                gal.start = now;
            if (gal.shown >= n || gal.next >= n)
                gal.shown = 0, gal.next = -1;
            bool pending = false;
            std::shared_ptr<const launcher::thumbs::Mosaic> cur = mosaicFor(*pics[size_t(gal.shown)], &pending);
            std::shared_ptr<const launcher::thumbs::Mosaic> nxt;
            const int upcoming = gal.next >= 0 ? gal.next : (gal.shown + 1) % n;
            if (n > 1)
                nxt = mosaicFor(*pics[size_t(upcoming)], &pending, false); // read ahead: in before its turn
            // its time is up and the next picture is in: fade to it (at once with reduced motion or while the game runs)
            if (n > 1 && gal.next < 0 && now - gal.start >= kSlideSeconds && nxt)
            {
                gal.next = upcoming;
                gal.fadeFrom = now;
            }
            float t = 0;
            if (gal.next >= 0)
            {
                t = still ? 1.0f : float(std::clamp((now - gal.fadeFrom) / kFadeSeconds, 0.0, 1.0));
                if (t >= 1.0f)
                {
                    gal.shown = gal.next;
                    gal.next = -1;
                    gal.start = now;
                    cur = nxt;
                    t = 0;
                }
                t = t * t * (3 - 2 * t);
            }
            pushClip(pic);
            if (cur)
                drawMosaic(pic, *cur, 1.0f, px(8));
            else
                drawIcon(kFontIcons, px(24), pic.cx(), pic.cy(), theme::kFaint, theme::icon::kImage);
            if (gal.next >= 0 && nxt)
                drawMosaic(pic, *nxt, t, px(8));
            // a soft shade at the bottom: the dots read over any picture
            gradient({pic.x, pic.bottom() - px(28), pic.w, px(28)}, withAlpha(rgb(0x000000), 0), withAlpha(rgb(0x000000), 0.45f));
            popClip();
            outline(pic, theme::ink(0.10f), px(1), px(8));
            const int on = gal.next >= 0 && t > 0.5f ? gal.next : gal.shown;
            // the dots: which of the newest it is
            if (n > 1)
            {
                const float dx = px(10), x0 = pic.cx() - dx * float(n - 1) * 0.5f;
                for (int i = 0; i < n; ++i)
                    circle(x0 + dx * float(i), pic.bottom() - px(10), px(i == on ? 3.0f : 2.2f),
                           withAlpha(rgb(0xFFFFFF), i == on ? 0.95f : 0.45f));
            }
            // the caption: what it is, when
            const md::Item &it = *pics[size_t(on)];
            const std::string tag = tr(kindName(it.kind));
            const float tw = ui::pillWidth(tag);
            const float cy = card.bottom() - px(22);
            ui::pill({pic.x, cy - px(9), tw, px(18)}, tag, kindColor(it.kind));
            ui::label(kFontBody, px(theme::smallText()), {pic.x + tw + px(8), cy - px(11), pic.w - tw - px(8), px(22)}, theme::kDim,
                      md::timeText(it.time));
            // the clock: a frame for each step of a fade, else one when the next fade is due
            if (gal.next >= 0)
                ui::keepAnimating();
            else if (n > 1)
                ui::wakeAt(gal.start + kSlideSeconds);
            if (pending)
                ui::wakeAt(now + 0.1);
        }
        if (in.hovered)
            ui::setCursor(platform::Cursor::Hand);
        ui::tooltip(ui::id("#gallery-tile"), box, tr("Screenshots, photos, videos and bug captures: open the Media page"));
        if (w.focus > 0.01f)
            outline(card.inset(-px(3)), withAlpha(theme::kPink, w.focus), px(2), px(theme::kRadius + 3));
        if (in.clicked)
            openSheet(Sheet::Media);
    }

    // buttons laid in rows that wrap; returns the height. With `out`, each button's rectangle (declared in shell.h)
    float flowRects(const std::vector<float> &widths, float x, float y, float w, float lineH, std::vector<Rect> *out)
    {
        float cx = x, cy = y;
        for (float bw : widths)
        {
            bw = std::min(bw, w);
            if (cx > x && cx + bw > x + w)
            {
                cx = x;
                cy += lineH + px(6);
            }
            if (out)
                out->push_back({cx, cy, bw, lineH});
            cx += bw + px(6);
        }
        return widths.empty() ? 0.0f : cy + lineH - y;
    }
}
