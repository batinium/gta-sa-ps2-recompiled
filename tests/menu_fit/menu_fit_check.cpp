// Plain C++ check of the menu sizes, widths and placement (src/ui/menu_fit.*, docs/UX_MENUS.md): desktop, phone upright and
// sideways, a tablet, a notched phone. No Dear ImGui, no game, no settings (the switches are the game side).
#include <cmath>
#include "ui/menu_fit.h"
#include "ui/theme_size.h"

static int g_fail = 0;
#define CHECK(c)                                                                                  \
    do                                                                                            \
    {                                                                                             \
        if (!(c))                                                                                 \
        {                                                                                         \
            std::printf("FAIL line %d: %s\n", __LINE__, #c);                                     \
            ++g_fail;                                                                             \
        }                                                                                         \
    } while (0)

using namespace ui::menufit;

static Screen screen(float w, float h, bool touch, float picH, float insetT = 0, float insetB = 0)
{
    Screen s;
    s.x0 = 0;
    s.y0 = insetT;
    s.x1 = w;
    s.y1 = h - insetB;
    s.picY1 = picH;
    s.touch = touch;
    return s;
}

int main()
{
    // ---- sizes ----
    const Sizes roomy = sizes(Style::Roomy);
    CHECK(roomy.row == 1.9f && roomy.pad == 0.8f && roomy.head == 2.9f && roomy.foot == 1.9f && roomy.helpLines == 2);
    const Sizes compact = sizes(Style::Compact);
    CHECK(compact.row < roomy.row && compact.pad < roomy.pad && compact.head < roomy.head && compact.foot < roomy.foot);
    CHECK(compact.helpLines == 2);

    // ---- width ----
    const float fs = 17.0f;
    CHECK(pageWidth(0.0f, fs, false, 1280.0f) == std::round(fs * 24.0f));    // not measured yet: the widest
    CHECK(pageWidth(100.0f, fs, false, 1280.0f) == std::round(fs * 15.0f));  // short rows: the minimum
    CHECK(pageWidth(300.0f, fs, false, 1280.0f) == 300.0f);                  // in between: the content
    CHECK(pageWidth(9000.0f, fs, false, 1280.0f) == std::round(fs * 24.0f)); // never wider
    CHECK(pageWidth(100.0f, fs, true, 1280.0f) == std::round(fs * 18.0f));   // touch: a wider minimum
    CHECK(pageWidth(9000.0f, fs, true, 300.0f) == 300.0f * 0.95f);           // a narrow screen: 95 %
    // the settings menu (F2): 18-30 fs fitted (touch 20-32), SA_F2_FIT=0 the fixed 30 fs
    CHECK(settingsWidth(100.0f, fs, false, 1280.0f, false) == std::round(fs * 30.0f));
    CHECK(settingsWidth(0.0f, fs, false, 1280.0f, true) == std::round(fs * 30.0f));
    CHECK(settingsWidth(100.0f, fs, false, 1280.0f, true) == std::round(fs * 18.0f));
    CHECK(settingsWidth(400.0f, fs, false, 1280.0f, true) == 400.0f);
    CHECK(settingsWidth(9000.0f, fs, false, 1280.0f, true) == std::round(fs * 30.0f));
    CHECK(settingsWidth(100.0f, fs, true, 1280.0f, true) == std::round(fs * 20.0f));
    CHECK(settingsWidth(9000.0f, fs, true, 300.0f, true) == 300.0f * 0.95f);

    Need n;
    n.begin("vehicle/tuning");
    n.add(200.0f);
    n.add(150.0f);
    CHECK(n.value() == 200.0f); // the widest seen
    n.begin("vehicle/tuning");
    CHECK(n.value() == 200.0f); // the same page: kept
    n.begin("player");
    CHECK(n.value() == 0.0f && n.key() == "player");

    // ---- placement ----
    // desktop 1280x720: the left panel
    Box b = placeFor(screen(1280, 720, false, 720), fs, true);
    CHECK(b.place == Place::Left && std::fabs(b.x0 - 32.0f) < 0.01f);
    // A touch tablet in landscape uses the expanded area too.
    CHECK(placeFor(screen(1280, 720, true, 720), fs, true).place == Place::Wide);
    // phone upright 390x844, 16:9 picture 219 tall: a sheet from under the picture (clamped to 72 % of the height at most)
    const float pfs = 21.0f;
    b = placeFor(screen(390, 844, true, 219.4f), pfs, true);
    CHECK(b.place == Place::Bottom);
    CHECK(b.x0 > 0 && b.x0 < 10 && b.x1 > 380 && b.x1 <= 390);
    CHECK(b.y0 >= 219.4f && b.y0 >= 844 - 844 * 0.72f - 0.5f && b.y1 <= 844);
    CHECK(b.y1 - b.y0 >= 844 * 0.40f);
    // The sheet switched off: the expanded safe-area panel.
    CHECK(placeFor(screen(390, 844, true, 219.4f), pfs, false).place == Place::Wide);
    // not touch (a tall desktop window): left
    CHECK(placeFor(screen(390, 844, false, 219.4f), pfs, true).place == Place::Left);
    // A sideways phone uses the safe area below the top controls.
    Screen landscape = screen(844, 390, true, 390, 24, 20);
    landscape.x0 = 32, landscape.x1 = 810, landscape.topInset = 60;
    b = placeFor(landscape, pfs, true);
    CHECK(b.place == Place::Wide && b.x0 >= 32 && b.x1 <= 810 && b.y0 >= 60 && b.y1 <= 370);
    CHECK(placeFor(screen(600, 640, true, 400), pfs, true).place == Place::Wide); // near square
    landscape.responsive = false;
    CHECK(placeFor(landscape, pfs, true).place == Place::Left); // rollback
    CHECK(placeFor(screen(844, 390, true, 390), pfs, false).place == Place::Wide); // sheet preference is independent
    // a tablet upright 768x1024 with a 4:3 picture 576 tall: under the picture, at least 40 % of the height
    b = placeFor(screen(768, 1024, true, 576), pfs, true);
    CHECK(b.place == Place::Bottom && b.y0 >= 576 && b.y1 - b.y0 >= 1024 * 0.40f - 1.0f);
    // a picture taller than 60 %: the sheet still gets its 40 %
    b = placeFor(screen(768, 1024, true, 900), pfs, true);
    CHECK(b.place == Place::Bottom && std::fabs((b.y0) - (1024 - 1024 * 0.40f)) < 1.0f);
    // a notched phone (insets 47 top, 34 bottom): inside the safe area
    b = placeFor(screen(390, 844, true, 266, 47, 34), pfs, true);
    CHECK(b.place == Place::Bottom && b.y0 >= 266 && b.y1 <= 844 - 34);
    // the touch controls' top row lower than the picture: the sheet starts under it
    Screen st = screen(390, 844, true, 219.4f);
    st.topInset = 300.0f;
    CHECK(placeFor(st, pfs, true).y0 >= 300.0f);
    CHECK(std::string(placeName(Place::Bottom)) == "bottom" && std::string(placeName(Place::Left)) == "left");

    // Normal logical and Android pixel sizes retain their target. A short viewport at the same
    // density fits the targets down to the floor, and portrait can cover a little more of the picture.
    CHECK(touchTarget(160.0f / 135.0f, 844, 390) == 40.0f);
    CHECK(std::fabs(touchTarget(400.0f / 135.0f, 2420, 1080) - 32.0f * 400.0f / 135.0f) < 0.01f);
    const float shortTarget = touchTarget(400.0f / 135.0f, 844, 390);
    CHECK(shortTarget >= 40 && shortTarget < 32.0f * 400.0f / 135.0f);
    Screen portrait = screen(360, 600, true, 350, 24, 20);
    portrait.target = 60, portrait.topInset = 44;
    b = placeFor(portrait, 20, true);
    CHECK(b.place == Place::Bottom && b.y0 >= 44 && b.y0 < 350 && b.y1 - b.y0 >= 480);
    portrait.responsive = false;
    CHECK(placeFor(portrait, 20, true).y0 >= 350);

    // ---- height: the rows first (phone layout 2026-11-29) ----
    {
        StackIn in;
        in.headH = 52, in.footH = 26, in.rowH = 44, in.pad = 10, in.helpMin = 30, in.rows = 20;
        // a sideways phone (390 tall): the 34 % help block (132) left 2 rows; now it gives way to 5
        in.room = 370, in.helpWant = 132;
        Stack s = stackRows(in);
        CHECK(s.shown == 5 && s.helpH >= in.helpMin && s.helpH < 132 && s.h <= in.room);
        // a tall screen: the help keeps what it wants, the rows stop at maxRows
        in.room = 1000;
        s = stackRows(in);
        CHECK(s.shown == 12 && s.helpH == 132 && s.h <= in.room);
        // a short page: its own rows are enough, the help is not cut for rows it does not have
        in.room = 370, in.rows = 2;
        s = stackRows(in);
        CHECK(s.shown == 2 && s.helpH == 132);
        // Menu size 150 % sideways: not even 5 rows fit with a one-line help: as many as fit, inside the room
        in.rows = 20, in.headH = 66, in.footH = 40, in.rowH = 66, in.helpMin = 45, in.pad = 15;
        s = stackRows(in);
        CHECK(s.helpH == in.helpMin && s.shown == 3 && s.h <= in.room);
        // nothing fits: one row, help at its minimum (the caller keeps the header on screen)
        in.room = 150;
        s = stackRows(in);
        CHECK(s.shown == 1 && s.helpH == in.helpMin);
    }

    // Compact phone chrome, including a chip strip and a two-line trainer row.
    {
        StackIn in;
        in.room = 340, in.headH = 48 + 46, in.footH = 22, in.pad = 10;
        in.rowH = 40, in.helpWant = 65, in.helpMin = 26, in.rows = 20;
        Stack s = stackRows(in);
        CHECK(s.shown >= 4 && s.h <= in.room);
        const std::vector<float> heights{55, 40, 55, 40, 40, 40, 40, 40, 40, 40, 40, 40};
        s = stackRows(in, heights);
        CHECK(s.shown >= 4 && s.helpH >= in.helpMin && s.h <= in.room);
    }

    // Couple the safe viewport, UI density, theme size and target as the touch menus do.
    {
        Screen phone = screen(844, 390, true, 390, 24, 20);
        phone.topInset = 60;
        const float safeH = phone.y1 - phone.y0;
        const auto sz = ui::theme::chooseSizes({safeH, 160, true, 100, 1});
        phone.target = touchTarget(160.0f / 135.0f, 844, safeH);
        const Box box = placeFor(phone, sz.body, true);
        StackIn in;
        in.room = box.y1 - box.y0;
        in.headH = std::max(std::round(sz.body * sizes(Style::Compact).head), phone.target + 8);
        in.footH = std::round(sz.body * 1.2f);
        in.pad = std::round(sz.body * sizes(Style::Compact).pad);
        in.rowH = std::max(std::round(sz.body * sizes(Style::Compact).row), phone.target);
        in.helpMin = std::ceil(sz.small * 1.21f + sz.body * 0.8f);
        in.helpWant = in.helpMin * 2;
        in.rows = 20;
        const Stack settings = stackRows(in);
        in.headH += phone.target + 6; // trainer chip strip
        std::vector<float> heights(12, in.rowH);
        heights[0] += 15, heights[1] += 15; // two-line rows
        const Stack trainer = stackRows(in, heights);
        CHECK(phone.target == 40 && settings.shown >= 5 && trainer.shown >= 3);
        std::printf("phone 844x390, safe 844x346, 160 dpi, target %.0f: settings %d, trainer %d rows\n",
                    phone.target, settings.shown, trainer.shown);
    }

    // ---- the tuning camera's free middle ----
    Box left;
    CHECK(std::fabs(freeCentreNdc(left, 384.0f, 0.0f, 1280.0f) - 0.3f) < 1e-4f);
    Box sheet;
    sheet.place = Place::Bottom;
    CHECK(freeCentreNdc(sheet, 390.0f, 0.0f, 390.0f) == 0.0f);
    CHECK(freeCentreNdc(left, 2000.0f, 0.0f, 1280.0f) == 0.8f); // clamped

    if (g_fail)
        std::printf("%d failed\n", g_fail);
    else
        std::printf("menu-fit-check: all passed\n");
    return g_fail ? 1 : 0;
}
