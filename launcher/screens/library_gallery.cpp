// Offline, read-only gallery. The library never scans a player's screenshot folder.
#include "library_features.h"
#include "model/library_covers.h"

#include <algorithm>
#include <span>

namespace screens
{
    namespace
    {
        using namespace render;

#include "gallery_bully_campus.inc"
#include "gallery_bully_gate_disc.inc"
#include "gallery_bully_gate_hd_pack.inc"

        struct Photo
        {
            const char *caption;
            std::span<const unsigned char> bytes;
        };
        constexpr Photo campus[] = {
            {TR_NOOP("Bullworth Academy"), bully_campus},
            {TR_NOOP("School gate · Original"), bully_gate_disc},
            {TR_NOOP("School gate · HD Texture Overhaul"), bully_gate_hd_pack},
        };
        struct Album
        {
            std::string_view id;
            std::span<const Photo> photos;
        };
        constexpr Album albums[] = {{"bully", campus}};

        void drawLibraryPhoto(Rect frame, const Photo &photo)
        {
            const auto *art = launcher::library::galleryPhoto(photo.bytes.data(), photo.bytes.size());
            if (!art)
                return;
            const float scale = std::min(frame.w / art->width, frame.h / art->height);
            const auto dst = core::centred(frame, scale * art->width, scale * art->height);
            if (!image(dst, art->key, art->width, art->height, art->rgb.data(), 1, px(10)))
                ui::keepAnimating();
        }
    }

    void libraryGallery(render::Rect r, float &y, const core::library::Entry &entry)
    {
        using namespace render;
        const auto album = std::find_if(std::begin(albums), std::end(albums),
                                        [&](const Album &a) { return a.id == entry.id; });
        if (album == std::end(albums) || album->photos.empty())
            return;
        const auto photos = album->photos;
        static const Album *last = nullptr;
        static size_t current = 0;
        if (last != album)
        {
            current = 0;
            last = album;
        }
        // Same image bounds on every selection, so comparing the two views never moves the controls.
        const bool side = r.w >= px(610);
        const float gap = px(10);
        const float w = side ? std::min(px(580), r.w * .60f) : r.w;
        const Rect main{r.x, y, w, w * .70f};
        const float cell = side ? (main.h + gap) / photos.size() : (r.w + gap) / photos.size();
        const float thumbW = side ? std::min(px(128), (cell - gap) / .70f) : cell - gap;
        const float thumbH = thumbW * .70f;
        const float font = px(theme::smallText());
        const float listX = main.right() + gap;
        float rowY = main.y;
        for (size_t i = 0; i < photos.size(); ++i)
        {
            const auto label = tr(photos[i].caption);
            const float textW = std::max(px(1), r.right() - listX - thumbW - px(20));
            const float textH = side ? ui::paragraphHeight(kFontSemibold, font, textW, label) : 0;
            const Rect row = side ? Rect{listX, rowY, r.right() - listX, std::max(cell - gap, textH + px(10))}
                                  : Rect{r.x + cell * i, main.bottom() + gap, thumbW, thumbH};
            if (side)
                rowY = row.bottom() + gap;
            const auto hit = ui::interact(ui::id("#preview-photo", int(i)), row, true);
            if (hit.clicked)
                current = i;
            const bool selected = i == current;
            if (side)
            {
                rect(row, theme::ink(selected ? .11f : .045f), px(10));
                ui::paragraph(kFontSemibold, font, {row.x + thumbW + gap, row.cy() - textH / 2, textW, textH},
                              selected ? theme::kText : theme::kDim, label);
            }
            drawLibraryPhoto({row.x, row.cy() - thumbH / 2, thumbW, thumbH}, photos[i]);
            outline(row, selected ? theme::kPink : theme::ink(.14f + .28f * hit.w->hover), px(selected ? 2 : 1), px(10));
            ui::focusRing(row.inset(-px(3)), hit.w->focus, px(13));
        }
        drawLibraryPhoto(main, photos[current]);
        y = side ? std::max(main.bottom() + gap, rowY) : main.bottom() + gap * 2 + thumbH;
        if (!side)
            y += ui::paragraph(kFontSemibold, font, {r.x, y, r.w, 0}, theme::kText, tr(photos[current].caption)) + gap;
        y += px(6);
    }
}
