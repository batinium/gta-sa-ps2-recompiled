// A desktop check of the touch controls' core (src/platform/touch): the layout schema, the layout on phone and tablet
// screens, the hit test and the touch state machine. No SDL, no Dear ImGui, no game:
//
//   python3 tools/touch_check.py
//
// For phone and tablet screens (16:9 to 21:9, 4:3 and 16:10 tablets, iPad sizes, cutouts on either side), sizes
// 80-120 %, both hands, in each stock context: no control overlaps another, the stick or the top row; all
// stay in the safe area and on their side's half; a touch on a control's middle or just inside its drawn edge presses
// it, a touch just outside its touch area does not. Then fingers: buttons, slides, the stick, the camera drag, the
// latch, the top row, context changes, the editor - and the pad bits the game would see.
#include "platform/touch/touch_controller.h"
#include "platform/touch/touch_editor.h"
#include "platform/touch/touch_json.h"
#include "platform/touch/touch_layout.h"
#include "platform/touch/touch_slots.h"
#include "util/file_io.h"
#include "game/sa_padlayout_core.h"
#include "platform/input_router.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace touch;

namespace
{
    int g_checks = 0, g_failures = 0;
    int g_passed = 0;           // checks passed over: what they look at is not part of this layout
    std::string g_passedNames; // and which

    void check(bool ok, const std::string &what)
    {
        ++g_checks;
        if (!ok && g_failures++ < 40)
            std::printf("FAIL %s\n", what.c_str());
    }

    // A check of San Andreas' own controls, on a layout without them: counted and named, neither passed nor failed. What a layout
    // must have is asked for by name in main(), so that a button taken out still fails
    void passOver(int checks, const std::string &what)
    {
        g_passed += checks;
        g_passedNames += (g_passedNames.empty() ? "" : "; ") + what;
    }

    // there is a car (and with it the controls San Andreas and GTA Stories share); Bully's layout has none
    bool hasCar(const Schema &s) { return s.context("car") >= 0; }

    bool overlap(const Placed &a, const Placed &b, float gap)
    {
        if (a.round() && b.round())
        {
            const float dx = a.cx - b.cx, dy = a.cy - b.cy, need = a.r + b.r + gap;
            return dx * dx + dy * dy < need * need;
        }
        return std::fabs(a.cx - b.cx) < a.halfW() + b.halfW() + gap && std::fabs(a.cy - b.cy) < a.halfH() + b.halfH() + gap;
    }

    // fold: 0 none, 1 down the middle (vertical), 2 across (horizontal)
    void screenCheck(const Schema &s, const std::string &name, float w, float h, float u, float scale, const float inset[4],
                     bool left, const Edits &edits, int fold = 0, bool pictureTop = false, float pictureAspect = 3.0f / 4.0f)
    {
        Layout t;
        Screen sc;
        sc.w = w;
        sc.h = h;
        sc.u = u;
        sc.scale = scale;
        sc.extras = s.extrasOn;
        sc.insetL = inset[0];
        sc.insetT = inset[1];
        sc.insetR = inset[2];
        sc.insetB = inset[3];
        sc.leftHanded = left;
        if (fold)
            setFold(sc, fold == 1, 6.0f / 25.4f * 135.0f * u); // a 6 mm crease
        if (pictureTop) // Android draws an upright screen's picture at the top
        {
            sc.picL = 0.0f;
            sc.picR = w;
            sc.picT = 0.0f;
            sc.picB = std::min(h, w * pictureAspect);
        }
        t.compute(s, sc, edits);
        char head[200];
        std::snprintf(head, sizeof head, "%s %.0fx%.0f size %.0f%% %s%s [%s]", name.c_str(), w, h, scale * 100.0f, left ? "left-handed" : "",
                      fold == 1 ? " fold down" : fold == 2 ? " fold across" : "", t.screenClass >= 0 ? s.classes[t.screenClass].id.c_str() : "-");
        const std::string where = head;
        const float mg = s.hingeMargin * u * 0.5f; // half the margin at least, after the layout's own clamps
        auto onFold = [&](float l, float tp, float r, float b) {
            return sc.hasFold() && r > sc.foldL - mg && l < sc.foldR + mg && b > sc.foldT - mg && tp < sc.foldB + mg;
        };
        // the Debug button: on the screen, clear of the fold, of every control (in any context) and of the top row
        {
            const float r = t.debugR;
            check(r > 0.0f && t.debugX - r >= sc.insetL && t.debugY - r >= sc.insetT && t.debugX + r <= w && t.debugY + r <= h,
                  where + ": the Debug button is on the screen");
            check(!onFold(t.debugX - r, t.debugY - r, t.debugX + r, t.debugY + r), where + ": the Debug button is off the fold");
            for (size_t i = 0; i < t.controls.size(); ++i)
            {
                Placed disc;
                disc.cx = t.debugX;
                disc.cy = t.debugY;
                disc.r = r;
                disc.shape = Shape::Disc;
                check(!overlap(t.controls[i], disc, 0.0f), where + ": the Debug button clear of " + s.controls[i].id);
            }
            for (size_t i = 0; i < t.tops.size(); ++i)
                check(s.top[i].extra >= 0 || std::fabs(t.debugX - t.tops[i].cx) > r + t.topHalfW || std::fabs(t.debugY - t.topY) > r + t.topHalfH,
                      where + ": the Debug button clear of top button " + s.top[i].id);
        }
        for (size_t i = 0; i < t.tops.size(); ++i)
            check(!onFold(t.tops[i].cx - t.topHalfW, t.topY - t.topHalfH, t.tops[i].cx + t.topHalfW, t.topY + t.topHalfH),
                  where + ": top button " + s.top[i].id + " off the fold");
        // nothing moves when the player gets into a vehicle: the car's face buttons, R1 and R3 are where the on-foot ones are
        {
            static const char *const kSame[][2] = {{"TRIANGLE", "TRIANGLE_CAR"}, {"CIRCLE", "CIRCLE_CAR"}, {"CROSS", "CROSS_CAR"},
                                                   {"SQUARE", "SQUARE_CAR"}, {"AIM", "HANDBRAKE"}, {"LOOK_BACK", "MISSION"}};
            for (const auto &pr : kSame)
            {
                const int a = s.control(pr[0]), b = s.control(pr[1]);
                if (a < 0 || b < 0)
                    continue; // another layout file
                check(std::fabs(t.controls[a].cx - t.controls[b].cx) < 0.5f && std::fabs(t.controls[a].cy - t.controls[b].cy) < 0.5f,
                      where + ": " + pr[1] + " sits where " + pr[0] + " does");
            }
        }
        const float rowB = t.topY + t.topHalfH * 1.5f;
        for (size_t ctx = 0; ctx < s.contexts.size(); ++ctx)
        {
            const std::string in = where + " " + s.contexts[ctx].id;
            float rowL = 1e9f, rowR = -1e9f; // the buttons the row has here ("not_in" takes one out of a context)
            for (size_t i = 0; i < t.tops.size(); ++i)
                if (t.topShown(static_cast<int>(i), static_cast<int>(ctx)))
                    rowL = std::min(rowL, t.tops[i].cx - t.topHalfW * 1.2f), rowR = std::max(rowR, t.tops[i].cx + t.topHalfW * 1.2f);
            for (size_t i = 0; i < t.controls.size(); ++i)
            {
                if (!t.shownIn(static_cast<int>(i), static_cast<int>(ctx)))
                    continue;
                const Placed &a = t.controls[i];
                const std::string &an = s.controls[i].id;
                check(a.cx - a.halfW() >= t.safeL - 0.5f && a.cx + a.halfW() <= t.safeR + 0.5f && a.cy - a.halfH() >= t.safeT - 0.5f &&
                          a.cy + a.halfH() <= t.safeB + 0.5f,
                      in + ": " + an + " in the safe area");
                if (a.side == 0)
                    check(a.cx + a.halfW() <= w / 2.0f + 0.5f, in + ": " + an + " on the left half");
                else
                    check(a.cx - a.halfW() >= w / 2.0f - 0.5f, in + ": " + an + " on the right half");
                check(!(a.cx + a.halfW() > rowL && a.cx - a.halfW() < rowR && a.cy - a.halfH() < rowB), in + ": " + an + " clear of the top row");
                check(!onFold(a.cx - a.halfW(), a.cy - a.halfH(), a.cx + a.halfW(), a.cy + a.halfH()), in + ": " + an + " off the fold");
                // a touch target of 9 mm or more (its drawn shape and the slop around it) at 100 % on a screen of normal size
                const ScreenClassSpec *cl = t.screenClass >= 0 ? &s.classes[t.screenClass] : nullptr;
                if (scale >= 1.0f && !(cl && (cl->maxShortIn > 0.0f || cl->fitWidth > 0.0f)) && a.shape != Shape::Stick) // not the classes made to squeeze
                {
                    const float mm = 2.0f * (std::min(a.halfW(), a.halfH()) + t.grow(a)) / (u * 135.0f) * 25.4f;
                    check(mm >= 9.0f, in + ": " + an + " touch target " + std::to_string(mm) + " mm");
                }
                for (size_t j = i + 1; j < t.controls.size(); ++j)
                    if (t.shownIn(static_cast<int>(j), static_cast<int>(ctx)))
                        check(!overlap(a, t.controls[j], 2.0f), in + ": " + an + " and " + s.controls[j].id + " apart");
                if (a.shape == Shape::Stick)
                    continue;
                check(t.hit(a.cx, a.cy, static_cast<int>(ctx)) == static_cast<int>(i), in + ": the middle of " + an + " hits it");
                for (int p = 0; p < 16; ++p)
                {
                    const float ang = p * 3.14159265f / 8.0f, c = std::cos(ang), sn = std::sin(ang);
                    float px, py;
                    if (a.round())
                    {
                        px = a.cx + c * a.r * 0.96f;
                        py = a.cy + sn * a.r * 0.96f;
                    }
                    else
                    {
                        const float k = std::fmin(a.halfW() / std::fmax(1e-3f, std::fabs(c)), a.halfH() / std::fmax(1e-3f, std::fabs(sn))) * 0.96f;
                        px = a.cx + c * k;
                        py = a.cy + sn * k;
                    }
                    const int got = t.hit(px, py, static_cast<int>(ctx));
                    check(got == static_cast<int>(i), in + ": the drawn edge of " + an + " (" + std::to_string(p) + ") hits it, not " +
                                                          (got < 0 ? std::string("nothing") : s.controls[got].id));
                    const float grow = t.grow(a) + 2.0f;
                    float ox, oy;
                    if (a.round())
                    {
                        ox = a.cx + c * (a.r + grow);
                        oy = a.cy + sn * (a.r + grow);
                    }
                    else
                    {
                        const float k = std::fmin((a.halfW() + grow) / std::fmax(1e-3f, std::fabs(c)), (a.halfH() + grow) / std::fmax(1e-3f, std::fabs(sn)));
                        ox = a.cx + c * (k + 1.0f);
                        oy = a.cy + sn * (k + 1.0f);
                    }
                    check(t.hit(ox, oy, static_cast<int>(ctx)) != static_cast<int>(i),
                          in + ": outside the touch area of " + an + " (" + std::to_string(p) + ") misses it");
                }
            }
        }
        for (size_t i = 0; i < t.tops.size(); ++i)
            check(s.top[i].extra >= 0 || t.topHit(t.tops[i].cx, t.topY) == static_cast<int>(i), where + ": top button " + s.top[i].id); // an extra's: extrasChecks
    }

    // ---- the state machine ----
    struct Rig
    {
        const Schema &s;
        Controller c;
        explicit Rig(const Schema &schema, bool left = false) : s(schema)
        {
            c.setSchema(&s);
            Screen sc;
            sc.w = 2400;
            sc.h = 1080;
            sc.u = 400.0f / 135.0f;
            sc.leftHanded = left;
            c.setScreen(sc);
            Options o;
            o.touchPrimary = true;
            o.extras = s.extrasOn;
            c.setOptions(o);
            c.setContext(s.context("on_foot"));
            c.setPlaying(true, true);
        }
        const Placed &at(const char *id) const { return c.layout().controls[s.control(id)]; }
        uint32_t buttons() const { return c.pad().buttons; }
        uint32_t tapBits(const char *id) // a finger on the control and off again: what was held
        {
            const Placed k = at(id);
            c.down(9, k.cx, k.cy);
            const uint32_t held = buttons();
            c.up(9, k.cx, k.cy);
            return held;
        }
    };

    void machineChecks(const Schema &s)
    {
        using platform::AXIS_LEFT_TRIGGER;
        using platform::AXIS_LEFT_X;
        using platform::AXIS_LEFT_Y;
        using platform::AXIS_RIGHT_TRIGGER;
        {
            Rig r(s);
            const Placed &cross = r.at("CROSS"), &square = r.at("SQUARE");
            check(r.c.down(1, cross.cx, cross.cy), "a touch on Cross is the overlay's");
            check(r.buttons() == BIT_CROSS, "Cross held: the pad's Cross (South)");
            r.c.move(1, square.cx, square.cy);
            check(r.buttons() == BIT_SQUARE, "a finger sliding from Cross to Square holds Square");
            r.c.up(1, square.cx, square.cy);
            check(r.buttons() == 0, "lifted: nothing held");
            check(r.c.pad().on, "the pad is connected while the controls are shown");
            // two fingers at once
            if (hasCar(s))
            {
                const Placed &tri = r.at("TRIANGLE"), &action = r.at("ACTION");
                r.c.down(1, tri.cx, tri.cy);
                r.c.down(2, action.cx, action.cy);
                check(r.buttons() == (BIT_TRIANGLE | BIT_L1), "two fingers: Triangle and L1");
                r.c.up(1, tri.cx, tri.cy);
                check(r.buttons() == BIT_L1, "one lifted: L1 stays");
                r.c.up(2, action.cx, action.cy);
            }
            else
                passOver(2, "two fingers: Triangle and ACTION's L1");
            // L2 / R2 travel as the triggers
            const Placed &wn = r.at("WEAPON_NEXT");
            r.c.down(3, wn.cx, wn.cy);
            check(r.c.pad().axes[AXIS_RIGHT_TRIGGER] == 1.0f && r.buttons() == 0, "WEAPON next: the right trigger");
            r.c.up(3, wn.cx, wn.cy);
            // the stick (fixed, the default): its base stays where the layout puts it, the knob goes where the thumb is, full tilt at 3/4 of
            // its radius and beyond it (a thumb that leaves the ring keeps steering at the edge)
            {
                const Placed &st = r.at("STICK");
                const float bx = st.cx, by = st.cy, rad = st.r;
                check(!r.c.down(4, bx + rad * 4.0f, by), "a touch far from the stick ring does not take it");
                check(r.c.down(4, bx + rad * 0.2f, by + rad * 0.2f), "a touch on the ring takes the stick");
                check(r.c.stickCx() == bx && r.c.stickCy() == by, "the stick's base stays under the layout's place");
                r.c.move(4, bx + rad, by);
                check(std::fabs(r.c.pad().axes[AXIS_LEFT_X] - 1.0f) < 1e-3f && std::fabs(r.c.pad().axes[AXIS_LEFT_Y]) < 1e-3f, "stick pushed right: lx 1");
                r.c.move(4, bx, by - rad * 0.6f);
                check(r.c.pad().axes[AXIS_LEFT_Y] < -0.4f, "stick up: ly negative");
                r.c.move(4, bx - 3.0f * rad, by); // far past the ring (still on the left half): full tilt left, the base has not moved
                check(r.c.pad().axes[AXIS_LEFT_X] < -0.99f && r.c.stickCx() == bx && r.c.stickCy() == by, "dragged far out: full tilt, base fixed");
                r.c.up(4, 0, 0);
                check(r.c.pad().axes[AXIS_LEFT_X] == 0.0f, "stick let go: centred");
                r.c.down(4, bx + rad * 0.2f, by + rad * 0.2f);
                r.c.move(4, bx + rad, by);
                r.c.down(4, bx + rad * 4.0f, by); // the same finger again, its lift never came
                check(r.c.pad().axes[AXIS_LEFT_X] == 0.0f, "a lost lift does not leave the stick pushed");
                r.c.up(4, bx + rad * 4.0f, by);
                const Options saved = r.c.options();
                Options fo = saved;
                fo.stickFloating = true;
                r.c.setOptions(fo);
                const float sx = 300, sy = 700;
                check(r.c.down(4, sx, sy), "floating stick (opt-in): a free touch on the left half starts it");
                check(r.c.stickCx() == sx && r.c.stickCy() == sy, "floating stick: re-centred under the thumb");
                r.c.move(4, sx + rad, sy);
                check(std::fabs(r.c.pad().axes[AXIS_LEFT_X] - 1.0f) < 1e-3f, "floating stick: full tilt");
                r.c.up(4, 0, 0);
                r.c.setOptions(saved);
            }
            // the camera drag on the right half
            check(r.c.down(5, 1700, 400), "a free touch on the right half is the camera");
            r.c.move(5, 1710, 395);
            r.c.move(5, 1730, 385);
            r.c.tick(1 / 60.0f);
            float dx = 0, dy = 0;
            check(r.c.takeLook(dx, dy) && dx > 0 && dy < 0, "the camera drag: counts in the finger's direction");
            r.c.up(5, 1710, 395);
            if (hasCar(s))
            {
                // AIM: a tap holds it until the next tap
                const Placed &aim = r.at("AIM");
                r.c.down(6, aim.cx, aim.cy);
                r.c.up(6, aim.cx, aim.cy);
                check(r.buttons() == BIT_R1, "AIM tapped: R1 stays held");
                r.c.setContext(s.context("car"));
                check(r.buttons() == 0, "into a car: AIM lets go");
                // in a car: the corner diamond (Cross accelerates, Square brakes), the D-pad the radio
                const Placed &gas = r.at("CROSS_CAR"), &brake = r.at("SQUARE_CAR");
                r.c.down(7, gas.cx, gas.cy);
                check(r.buttons() == BIT_CROSS, "Cross in a car (accelerate)");
                r.c.move(7, brake.cx, brake.cy);
                check(r.buttons() == BIT_SQUARE, "sliding Cross to Square in a car: Square (brake)");
                r.c.up(7, brake.cx, brake.cy);
            }
            else
                passOver(4, "AIM's held R1; Cross and Square in a car");
            const Placed &dp = r.at("DPAD");
            r.c.down(8, dp.cx + dp.r * 0.7f, dp.cy);
            check(r.buttons() == BIT_RIGHT, "D-pad right");
            r.c.move(8, dp.cx + dp.r * 0.6f, dp.cy + dp.r * 0.6f);
            check(r.buttons() == (BIT_RIGHT | BIT_DOWN), "D-pad diagonal follows the finger");
            r.c.up(8, 0, 0);
            if (hasCar(s))
            {
                const Placed &behind = r.at("LOOK_BACK_CAR");
                r.c.down(9, behind.cx, behind.cy);
                check(r.c.pad().axes[AXIS_LEFT_TRIGGER] == 1.0f && r.c.pad().axes[AXIS_RIGHT_TRIGGER] == 1.0f, "BEHIND in a car: both triggers");
                r.c.up(9, behind.cx, behind.cy);
                // a held button in a context that drops it
                const Placed &held = r.at("CROSS_CAR");
                r.c.down(10, held.cx, held.cy);
                r.c.setContext(s.context("menu"));
                check(r.buttons() == 0, "a menu opens: Cross lets go");
                r.c.up(10, 0, 0);
            }
            else
            {
                passOver(2, "BEHIND in a car; a car's Cross let go by a menu");
                r.c.setContext(s.context("menu"));
            }
            check(!r.c.down(11, 300, 700), "in a menu a free touch is not the overlay's (a click)");
            // the settings menu: only the top row
            r.c.setContext(s.context("settings"));
            check(!r.c.down(12, cross.cx, cross.cy), "settings menu open: Cross is not there");
        }
        {
            // every button can be moved, resized and switched off in the editor, the small ones at the top too
            Rig r(s);
            const Layout &l = r.c.layout();
            const int gear = s.topButton("settings"), trainer = s.topButton("trainer"), hide = s.topButton("hide"), cross = s.control("CROSS"), start = s.control("START");
            const int first = static_cast<int>(s.controls.size());
            const Placed home = l.tops[gear];
            r.c.setEditing(true);
            r.c.down(1, home.cx, home.cy);
            check(r.c.editTop() == gear && r.c.editName() == "Settings", "editor: a tap picks the gear");
            r.c.move(1, home.cx + 80.0f, home.cy + 300.0f);
            r.c.up(1, home.cx + 80.0f, home.cy + 300.0f);
            check(l.tops[gear].cy > home.cy + 200.0f && l.tops[trainer].cy == l.topY, "editor: the gear is dragged, the others stay");
            r.c.setSelectionSize(1.5f);
            check(std::fabs(l.tops[gear].r - home.r * 1.5f) < 0.1f, "editor: the gear is larger");
            r.c.select(first + trainer);
            check(r.c.toggleSelection() && r.c.selectionOff() && l.topShown(trainer, -1), "editor: the trainer button off, still there to pick");
            r.c.select(cross);
            check(r.c.toggleSelection(), "editor: Cross off");
            const Edits made = r.c.edits();
            check(readEdits(writeEdits(made, s), s) == made, "saved and read again: the same");
            r.c.setEditing(false);
            check(!l.topShown(trainer, -1) && l.topHit(l.tops[trainer].cx, l.tops[trainer].cy) < 0, "off: no trainer button");
            r.c.down(2, r.at("CROSS").cx, r.at("CROSS").cy);
            check(!(r.buttons() & BIT_CROSS), "off: Cross is not pressed");
            r.c.up(2, 0, 0);
            r.c.takeActions();
            r.c.down(3, l.tops[gear].cx, l.tops[gear].cy);
            r.c.up(3, l.tops[gear].cx, l.tops[gear].cy);
            const std::vector<TopAction> a = r.c.takeActions();
            check(a.size() == 1 && a[0] == TopAction::SettingsMenu, "the gear works where it was moved to");
            check(l.topShown(gear, s.context("on_foot")) && !l.topShown(gear, s.context("settings")), "moved away from the top: not over our own menus");
            r.c.setEditing(true);
            r.c.select(start);
            check(r.c.toggleSelection(), "editor: Start off");
            r.c.select(first + gear);
            check(!r.c.toggleSelection() && !r.c.selectionOff(), "editor: without Start the gear stays");
            r.c.select(first + hide);
            check(r.c.toggleSelection(), "editor: the hide button off");
            r.c.select(first + gear);
            r.c.resetSelection();
            check(std::fabs(l.tops[gear].cx - home.cx) < 0.1f && std::fabs(l.tops[gear].cy - home.cy) < 0.1f, "editor: the gear back home");
        }
        {
            // Start and Select are controls; settings / trainer in the top row are taps
            Rig r(s);
            const Layout &l = r.c.layout();
            const int set = s.topButton("settings"), hide = s.topButton("hide");
            check(r.tapBits("START") == BIT_START, "Start");
            check(r.tapBits("SELECT") == BIT_SELECT, "Select");
            r.c.down(2, l.tops[set].cx, l.topY);
            r.c.up(2, l.tops[set].cx, l.topY);
            const std::vector<TopAction> a = r.c.takeActions();
            check(a.size() == 1 && a[0] == TopAction::SettingsMenu, "the gear: the settings menu");
            r.c.down(3, l.tops[hide].cx, l.topY);
            r.c.up(3, l.tops[hide].cx, l.topY);
            const Placed &cross = r.at("CROSS");
            check(!r.c.down(4, cross.cx, cross.cy) && r.c.hidden(), "hidden: Cross takes no touch");
            r.c.up(4, 0, 0);
            // a real gamepad in Auto: the controls go, the top row stays (a phone has no F2 key)
            r.c.down(5, l.tops[hide].cx, l.topY);
            r.c.up(5, l.tops[hide].cx, l.topY);
            r.c.setRealGamepad(true);
            check(!r.c.visible() && r.c.topRowShown() && !r.c.pad().on, "a real gamepad: the controls hide in Auto");
        }
        {
            // [shared] KBMPHONE: a keyboard / mouse in use hides the controls in Auto; a finger down brings them back and is theirs
            Rig r(s);
            const Placed &cross = r.at("CROSS");
            r.c.setKeyboardMouse(true);
            check(!r.c.visible() && r.c.topRowShown(), "keyboard / mouse in use: the controls hide in Auto");
            check(r.c.down(6, cross.cx, cross.cy) && r.c.visible(), "keyboard / mouse: a touch brings the controls back and presses Cross");
            r.c.up(6, cross.cx, cross.cy);
            Options on = r.c.options();
            on.mode = Mode::On;
            r.c.setOptions(on);
            r.c.setKeyboardMouse(true);
            check(r.c.visible(), "keyboard / mouse: Always on keeps the controls");
        }
        {
            // [shared] the hide button brings the controls back whatever hid them: a phone must not be left without any
            const int hide = s.topButton("hide");
            const auto tap = [&](Rig &r) {
                r.c.down(1, r.c.layout().tops[hide].cx, r.c.layout().tops[hide].cy);
                r.c.up(1, r.c.layout().tops[hide].cx, r.c.layout().tops[hide].cy);
            };
            const auto mode = [](Rig &r, Mode m) {
                Options o = r.c.options();
                o.mode = m;
                r.c.setOptions(o);
            };
            Rig r(s);
            tap(r);
            check(!r.c.drawn() && !r.c.forced(), "hide: a tap hides the controls");
            tap(r);
            check(r.c.drawn() && !r.c.forced(), "hide: the next one shows them");
            tap(r);
            mode(r, Mode::Off);
            check(!r.c.drawn() && r.c.topRowShown(), "hide: hidden and switched off, the row stays");
            tap(r);
            check(r.c.drawn() && r.c.forced() && r.tapBits("CROSS") == BIT_CROSS, "hide: switched off, one tap shows them and they work");
            mode(r, Mode::Auto);
            check(r.c.drawn(), "hide: the setting follows (Auto)");
            tap(r);
            check(!r.c.drawn(), "hide: and one tap hides them again");
            mode(r, Mode::On);
            check(r.c.drawn(), "hide: Always on chosen in the settings shows them");
            mode(r, Mode::Off);
            check(!r.c.drawn() && !r.c.forced(), "hide: Off chosen in the settings hides them");

            Rig kb(s); // Keyboard and mouse: On with one connected (the platform says it every frame)
            kb.c.setKeyboardMouse(true);
            kb.c.down(1, kb.c.layout().tops[hide].cx, kb.c.layout().tops[hide].cy);
            kb.c.setKeyboardMouse(true);
            kb.c.up(1, kb.c.layout().tops[hide].cx, kb.c.layout().tops[hide].cy);
            kb.c.setKeyboardMouse(true);
            check(kb.c.drawn(), "hide: a keyboard hides them, one tap shows them and they stay");
            Rig used(s); // Auto, a keyboard in use: the tap must not show and hide them at once
            used.c.setKeyboardMouse(true);
            tap(used);
            check(used.c.drawn() && !used.c.forced(), "hide: Auto and a keyboard, one tap shows them");
            used.c.setKeyboardMouse(true);
            check(!used.c.drawn(), "hide: and the next key hides them as before");

            Rig pad(s);
            pad.c.setRealGamepad(true);
            tap(pad);
            check(pad.c.drawn() && pad.c.forced(), "hide: a pad hides them, one tap shows them");
            pad.c.setRealGamepad(true);
            check(pad.c.drawn(), "hide: and the pad that is there does not take them away again");
            tap(pad);
            check(!pad.c.drawn(), "hide: until the next tap");
            pad.c.setRealGamepad(false);
            check(pad.c.drawn(), "hide: the pad gone, the controls are there");
            mode(pad, Mode::Off);
            tap(pad);
            pad.c.setRealGamepad(true);
            mode(pad, Mode::Auto);
            check(!pad.c.drawn() && !pad.c.forced(), "hide: a pad connected later hides them in Auto");

            Rig old(s); // SA_TOUCH_HIDE_OLD=1
            Options o = old.c.options();
            o.dotsShow = false, o.mode = Mode::Off;
            old.c.setOptions(o);
            tap(old);
            check(!old.c.drawn() && old.c.hidden(), "hide, the old way: a tap over Off only counts");
        }
        {
            // the button to the Multiplayer page: only while the player plays with others; nothing moves for it; it can be moved and switched off
            for (const bool trainerToo : {true, false})
            {
                Rig r(s);
                const Layout &l = r.c.layout();
                const int mp = s.topButton("multiplayer"), first = static_cast<int>(s.controls.size());
                Screen alone = l.screen;
                alone.noTrainer = !trainerToo, alone.noMultiplayer = true;
                r.c.setScreen(alone);
                const std::vector<Placed> before = l.tops;
                check(!l.topShown(mp, -1) && l.topHit(0.0f, l.topY) != mp, "nobody to play with: no multiplayer button");
                r.c.setEditing(true);
                check(!l.topShown(mp, -1), "nor in the editor, unless the overlay asks for it there");
                r.c.setEditing(false);
                Screen with = alone;
                with.noMultiplayer = false;
                r.c.setScreen(with);
                bool same = true;
                for (int i = 0; i < mp; ++i)
                    same = same && l.tops[i].cx == before[i].cx && l.tops[i].cy == before[i].cy;
                check(same && l.topShown(mp, s.context("on_foot")) && l.topShown(mp, s.context("car")) && l.topShown(mp, s.context("panel")), "with others: the button is there, the rest stays where it was");
                const auto tap = [&] {
                    r.c.down(1, l.tops[mp].cx, l.tops[mp].cy);
                    const uint32_t held = r.buttons();
                    r.c.up(1, l.tops[mp].cx, l.tops[mp].cy);
                    const std::vector<TopAction> a = r.c.takeActions();
                    return held == 0 && a.size() == 1 && a[0] == TopAction::Multiplayer;
                };
                check(tap(), "a tap on it: the Multiplayer page, no pad button");
                r.c.setEditing(true);
                const Placed home = l.tops[mp];
                r.c.down(2, home.cx, home.cy);
                check(r.c.editTop() == mp && r.c.editName() == "Multiplayer", "editor: it can be picked");
                r.c.move(2, home.cx + 60.0f, home.cy + 260.0f);
                r.c.up(2, home.cx + 60.0f, home.cy + 260.0f);
                r.c.setEditing(false);
                check(l.tops[mp].cy > home.cy + 200.0f && tap(), "moved: it works where it is now");
                r.c.setEditing(true);
                r.c.select(first + mp);
                check(r.c.toggleSelection(), "editor: it can be switched off");
                const Edits made = r.c.edits();
                check(readEdits(writeEdits(made, s), s) == made, "its place is saved");
                r.c.setEditing(false);
                check(!l.topShown(mp, -1) && !tap(), "off: it is gone");
            }
        }
        {
            // the Debug button (docs/DEBUGGING.md): not there unless switched on; a tap on it is TopAction::Debug and nothing else
            Rig r(s);
            float dx = 0.0f, dy = 0.0f, dr = 0.0f;
            check(!r.c.debugButton(dx, dy, dr), "Debug button: not shown by default");
            const Placed &stick = r.at("STICK");
            r.c.setDebugButton(true);
            check(r.c.debugButton(dx, dy, dr) && dr > 0.0f, "Debug button: shown once switched on");
            const Layout &l = r.c.layout();
            check(dx - dr >= l.screen.insetL && dy - dr >= l.screen.insetT && dx + dr < l.screen.w / 2.0f && dy + dr < stick.cy - stick.r,
                  "Debug button: in the safe area, top left, clear of the stick");
            check(r.c.down(1, dx, dy), "Debug button: a touch on it is the overlay's");
            check(r.c.debugHeld() && r.buttons() == 0 && r.c.pad().axes[AXIS_LEFT_X] == 0.0f, "Debug button: held, no pad button, no stick");
            r.c.up(1, dx, dy);
            const std::vector<TopAction> tap = r.c.takeActions();
            check(tap.size() == 1 && tap[0] == TopAction::Debug && !r.c.debugHeld(), "Debug button: a tap is the Debug action, once");
            r.c.down(2, dx, dy);
            r.c.move(2, dx + dr * 4.0f, dy + dr * 4.0f);
            r.c.up(2, dx + dr * 4.0f, dy + dr * 4.0f);
            check(r.c.takeActions().empty(), "Debug button: a finger slid off it is no tap");
            check(!r.c.down(3, dx + dr * 3.0f, dy + dr * 3.0f) || r.c.takeActions().empty(), "Debug button: beside it nothing happens");
            r.c.up(3, 0, 0);
            r.c.setDebugButton(false);
            const float px = dx, py = dy; // where it was
            const bool gone = !r.c.debugButton(dx, dy, dr);
            r.c.down(4, px, py); // the free half of the screen: the stick takes it, as before
            check(gone && !r.c.debugHeld(), "Debug button: switched off again, a touch where it was is no Debug touch");
            r.c.up(4, px, py);
            check(r.c.takeActions().empty(), "Debug button: switched off again, no action");
            r.c.setDebugButton(true);
            r.c.setRealGamepad(true);
            check(r.c.debugButtonShown(), "Debug button: stays with a real gamepad (the top row does)");
            r.c.setEditing(true);
            check(!r.c.debugButtonShown(), "Debug button: not while the layout editor is open");
        }
        {
            // a desktop: nothing until the touchscreen is touched
            Rig r(s);
            Options o;
            o.touchPrimary = false;
            r.c.setOptions(o);
            check(!r.c.visible() && !r.c.topRowShown(), "desktop Auto: no overlay before a touch");
            r.c.setTouchSeen();
            check(r.c.visible(), "desktop Auto: the overlay after a touch");
        }
        {
            // left-handed: the stick on the right, the camera on the left
            Rig r(s, true);
            check(r.at("STICK").cx > 1200 && r.at("CROSS").cx < 1200, "left-handed: stick right, buttons left");
            check(r.at("SQUARE").cx < r.at("CIRCLE").cx && r.at("TRIANGLE").cy < r.at("CROSS").cy,
                  "left-handed: the diamond moves across as it is (Square left, Circle right)");
            const Placed &lst = r.at("STICK");
            check(r.c.down(1, lst.cx, lst.cy), "left-handed: a touch on the ring starts the stick");
            r.c.move(1, lst.cx - lst.r, lst.cy);
            check(r.c.pad().axes[AXIS_LEFT_X] < -0.9f, "left-handed stick pushed left: lx -1");
            r.c.up(1, 0, 0);
        }
        {
            // the editor: a drag moves a group, the offsets are saved as the clamp left them
            Rig sep(s);
            sep.c.setEditing(true);
            sep.c.setSnap(false);
            check(!sep.c.editWhole(), "editor: a drag changes the one button by default");
            const Placed one = sep.at("CROSS"), other = sep.at("SQUARE");
            check(sep.c.down(1, one.cx, one.cy), "editor: a touch on Cross picks it");
            sep.c.move(1, one.cx - 100, one.cy - 50);
            sep.c.up(1, one.cx - 100, one.cy - 50);
            check(std::fabs(sep.at("CROSS").cx - (one.cx - 100)) < 0.5f && std::fabs(sep.at("SQUARE").cx - other.cx) < 0.5f &&
                      std::fabs(sep.at("SQUARE").cy - other.cy) < 0.5f,
                  "editor: Cross moved alone, Square stayed");
            Rig r(s);
            r.c.setEditing(true);
            r.c.setEditWhole(true);
            r.c.setSnap(false);
            const Placed before = r.at("CROSS");
            check(r.c.down(1, before.cx, before.cy), "editor: a touch on Cross takes its group");
            r.c.move(1, before.cx - 100, before.cy - 50);
            r.c.up(1, before.cx - 100, before.cy - 50);
            check(r.c.takeOffsetsChanged(), "editor: the move is to save");
            check(std::fabs(r.at("CROSS").cx - (before.cx - 100)) < 0.5f && std::fabs(r.at("SQUARE").cy - r.at("CIRCLE").cy) < 0.5f,
                  "editor: the group moved as one");
            const int g = s.group("actions");
            check(std::fabs(r.c.offsets()[2 * g] * r.c.layout().d + 100) < 0.5f, "editor: the offset in units (" + std::to_string(r.c.offsets()[2 * g] * r.c.layout().d) + ")");
            check(!r.c.pad().on, "editor: no pad for the game");
            check(!r.c.down(2, 1200, 540), "editor: a touch on no control goes to the toolbar");
            r.c.move(3, 0, 0);
            // dragged off the screen: kept in the safe area
            const Placed &st = r.at("STICK");
            r.c.down(4, st.cx, st.cy);
            r.c.move(4, st.cx - 5000, st.cy + 5000);
            r.c.up(4, st.cx - 5000, st.cy + 5000);
            const Layout &l = r.c.layout();
            check(r.at("STICK").cx - r.at("STICK").r >= l.safeL - 0.5f && r.at("STICK").cy + r.at("STICK").r <= l.safeB + 0.5f,
                  "editor: a group dragged off the screen stays in the safe area");
        }
    }

    // ---- the layout editor: selection, moves of a group or one control, snapping, pinch, sizes, reset ----
    // [sa] A phone's edges: every control keeps the edge margin from the safe area, and the round ends of its controls stay
    // inside the screen's rounded corners (the schema's radius, or the display's own), with the editor's moves too.
    void edgeChecks(const Schema &s)
    {
        struct Scr
        {
            const char *name;
            float w, h, dpi;
            float in[4];
            float cornerR; // 0: the layout's usual radius
        };
        const Scr screens[] = {
            {"phone 2420x1080 notch left", 2420, 1080, 420, {100, 0, 0, 0}, 0},
            {"phone 2420x1080 plain", 2420, 1080, 420, {0, 0, 0, 0}, 0},
            {"phone 2400x1080 big corners", 2400, 1080, 400, {0, 0, 0, 60}, 150},
            {"phone 1920x1080", 1920, 1080, 440, {0, 0, 0, 0}, 0},
            {"tablet 2560x1600", 2560, 1600, 270, {0, 0, 0, 0}, 0},
            {"phone upright 1080x2420", 1080, 2420, 400, {0, 90, 0, 40}, 0},
        };
        Edits zero;
        zero.fit(s);
        Edits corners = zero; // every group pushed into a corner
        for (size_t g = 0; g < s.groups.size(); ++g)
            corners.groups[g] = Adjust{g % 2 ? 4000.0f : -4000.0f, g % 3 ? 4000.0f : -4000.0f, 1.0f};
        for (const Scr &c : screens)
            for (bool left : {false, true})
                for (int e = 0; e < 2; ++e)
                {
                    Layout t;
                    Screen sc;
                    sc.w = c.w;
                    sc.h = c.h;
                    sc.u = c.dpi / 135.0f;
                    sc.insetL = c.in[0];
                    sc.insetT = c.in[1];
                    sc.insetR = c.in[2];
                    sc.insetB = c.in[3];
                    sc.leftHanded = left;
                    sc.touch = true;
                    sc.cornerR = c.cornerR;
                    t.compute(s, sc, e ? corners : zero);
                    const std::string where = std::string(c.name) + (left ? " left-handed" : "") + (e ? " moved to corners" : "");
                    // [sa] TOUCHGAP: each edge at least the edge margin from the screen's edge and the plain margin past its inset
                    const float fit = t.d / (sc.u * sc.scale), k = std::min(1.0f, fit + 0.2f), m = s.edgeMargin * sc.u * k,
                                pm = s.margin * sc.u * k;
                    check(t.safeL >= m - 0.5f && t.safeT >= m - 0.5f && c.w - t.safeR >= m - 0.5f && c.h - t.safeB >= m - 0.5f,
                          where + ": the safe area keeps the edge margin");
                    check(t.safeL - c.in[0] >= pm - 0.5f && t.safeT - c.in[1] >= pm - 0.5f && (c.w - c.in[2]) - t.safeR >= pm - 0.5f &&
                              (c.h - c.in[3]) - t.safeB >= pm - 0.5f,
                          where + ": the safe area keeps the margin past the insets");
                    const float R = c.cornerR > 0.0f ? c.cornerR : s.cornerRadius * sc.u * std::min(1.0f, fit + 0.2f);
                    for (size_t i = 0; i < t.controls.size(); ++i)
                    {
                        const Placed &k = t.controls[i];
                        const float rho = std::min(k.halfW(), k.halfH()), ex = k.halfW() - rho, ey = k.halfH() - rho;
                        check(k.cx - k.halfW() >= t.safeL - 0.5f && k.cx + k.halfW() <= t.safeR + 0.5f && k.cy - k.halfH() >= t.safeT - 0.5f &&
                                  k.cy + k.halfH() <= t.safeB + 0.5f,
                              where + ": " + s.controls[i].id + " inside the safe area");
                        for (int ix = 0; ix < 2; ++ix)
                            for (int iy = 0; iy < 2; ++iy)
                            {
                                const float qx = ix == 0 ? k.cx - ex : c.w - (k.cx + ex), qy = iy == 0 ? k.cy - ey : c.h - (k.cy + ey);
                                if (qx >= R || qy >= R)
                                    continue;
                                const float dd = std::hypot(R - qx, R - qy);
                                check(dd <= R - rho + 1.0f, where + ": " + s.controls[i].id + " clear of a rounded corner");
                            }
                    }
                }
        // not a touch screen: the plain margin, no corners
        Layout a, b;
        Screen sc;
        sc.w = 2400;
        sc.h = 1080;
        sc.u = 400 / 135.0f;
        a.compute(s, sc, zero);
        sc.touch = true;
        b.compute(s, sc, zero);
        check(a.safeL < b.safeL && std::fabs(a.safeL - s.margin * sc.u) < 0.5f, "edges: a desktop window keeps the plain margin");
    }

    // [sa] TOUCHGAP: on common phones and tablets, both ways up, with no inset, a cutout on one side or the big system insets
    // one HONOR phone reported (gesture zones; 48,113,277,126 px): no two controls touch in any context, and each side's
    // controls reach their side's safe edge - the right cluster as close to the right edge as the left one to the left
    // (it sat about 340 px in on that phone), plain screens get equal margins.
    void hugChecks(const Schema &s)
    {
        struct Dev
        {
            float w, h, dpi;
        };
        const Dev devs[] = {{2400, 1080, 400}, {2420, 1080, 480}, {3120, 1440, 500}, {1920, 1080, 400}, {2560, 1600, 270}};
        Edits zero;
        zero.fit(s);
        for (const Dev &dv : devs)
            for (int land = 0; land < 2; ++land)
            {
                const float w = land ? dv.w : dv.h, h = land ? dv.h : dv.w;
                std::vector<std::array<float, 4>> insets = {{0, 0, 0, 0}};
                if (land)
                    insets.insert(insets.end(), {{113, 0, 0, 0}, {0, 0, 113, 0}, {48, 113, 277, 126}});
                else
                    insets.insert(insets.end(), {{0, 113, 0, 0}, {44, 113, 44, 126}});
                for (const auto &in : insets)
                    for (bool left : {false, true})
                    {
                        Screen sc;
                        sc.w = w;
                        sc.h = h;
                        sc.u = dv.dpi / 135.0f;
                        sc.insetL = in[0];
                        sc.insetT = in[1];
                        sc.insetR = in[2];
                        sc.insetB = in[3];
                        sc.touch = true;
                        sc.leftHanded = left;
                        const float pw = std::min(w, h * 4.0f / 3.0f);
                        sc.picL = (w - pw) / 2.0f;
                        sc.picR = sc.picL + pw;
                        sc.picT = h > w ? 0.0f : (h - pw * 0.75f) / 2.0f;
                        sc.picB = sc.picT + pw * 0.75f;
                        Layout t;
                        t.compute(s, sc, zero);
                        char head[160];
                        std::snprintf(head, sizeof head, "hug %.0fx%.0f insets %.0f,%.0f,%.0f,%.0f%s", w, h, in[0], in[1], in[2], in[3],
                                      left ? " left-handed" : "");
                        const std::string where = head;
                        if (in[0] == in[2])
                            check(std::fabs(t.safeL - (w - t.safeR)) < 0.5f, where + ": equal left and right margins");
                        for (size_t ctx = 0; ctx < s.contexts.size(); ++ctx)
                        {
                            float lo = 1e9f, hi = -1e9f;
                            int n = 0;
                            for (size_t i = 0; i < t.controls.size(); ++i)
                            {
                                if (!t.shownIn(static_cast<int>(i), static_cast<int>(ctx)))
                                    continue;
                                ++n;
                                const Placed &a = t.controls[i];
                                lo = std::min(lo, a.cx - a.halfW());
                                hi = std::max(hi, a.cx + a.halfW());
                                for (size_t j = i + 1; j < t.controls.size(); ++j)
                                    if (t.shownIn(static_cast<int>(j), static_cast<int>(ctx)))
                                        check(!overlap(a, t.controls[j], 2.0f), where + " " + s.contexts[ctx].id + ": " + s.controls[i].id + " and " +
                                                                                     s.controls[j].id + " apart");
                            }
                            if (s.contexts[ctx].stick && n > 0)
                            {
                                check(lo - t.safeL < 1.0f, where + " " + s.contexts[ctx].id + ": the left cluster at the left edge");
                                check(t.safeR - hi < 1.0f, where + " " + s.contexts[ctx].id + ": the right cluster at the right edge");
                            }
                        }
                    }
            }
    }

    // [sa] The lowrider contest and dancing ("hop", "dance"): the ring where the arrows are hit and the arrows coming to it (from there to
    // the right, 80 to 95 % of the picture's height) are free, a flick works everywhere and whatever the Look settings say, and nothing of
    // the other contexts is there. A layout without a "flick" context does not know any of it.
    void rhythmChecks(const Schema &s)
    {
        const int hop = s.context("hop"), dance = s.context("dance");
        for (const ContextSpec &c : s.contexts)
            check(!c.flick || !c.stick, "context " + c.id + ": a flick takes the whole screen, so no stick");
        if (hop < 0 || dance < 0)
            return;
        Edits zero;
        zero.fit(s);
        for (const auto &[w, h] : {std::pair{1024.0f, 768.0f}, {1920.0f, 1080.0f}, {2400.0f, 1080.0f}, {1080.0f, 2400.0f}, {2048.0f, 1536.0f}, {2560.0f, 1600.0f}})
            for (float aspect : {4.0f / 3.0f, 16.0f / 9.0f})
                for (float size : {0.8f, 1.0f, 1.2f})
                    for (int k = 0; k < 4; ++k)
                    {
                        if (w == 1024.0f && aspect > 1.5f && size > 1.0f) // a small old tablet, a low picture and larger buttons: no room for all
                            continue;
                        Screen sc;
                        sc.w = w, sc.h = h, sc.scale = size, sc.touch = true, sc.leftHanded = k & 1, sc.modern = k & 2;
                        sc.u = std::min(w, h) / (w == 2048.0f || w == 2560.0f ? 800.0f : 340.0f);
                        const float pw = std::min(w, h * aspect), ph = pw / aspect;
                        sc.picL = (w - pw) / 2.0f, sc.picR = sc.picL + pw;
                        sc.picT = h > w ? 0.0f : (h - ph) / 2.0f, sc.picB = sc.picT + ph;
                        Layout t;
                        t.compute(s, sc, zero);
                        for (size_t i = 0; i < t.controls.size(); ++i)
                            for (int ctx : {hop, dance})
                                if (t.shownIn(static_cast<int>(i), ctx))
                                {
                                    const Box b = t.controlBox(static_cast<int>(i));
                                    char at[120];
                                    std::snprintf(at, sizeof at, " %.0fx%.0f picture %.2f size %.1f: bottom at %.2f", w, h, aspect, size, (b.b - sc.picT) / ph);
                                    check(b.b <= sc.picT + 0.81f * ph || b.t >= sc.picT + 0.95f * ph || b.r <= sc.picL + 0.42f * pw,
                                          s.controls[i].id + " clear of the arrows" + at);
                                }
                    }
        // a flick on either half, also with every Look setting against it: the same way and the same length
        float least = 1e9f, most = 0.0f;
        for (float x : {500.0f, 1900.0f})
            for (bool other : {false, true})
            {
                Rig r(s);
                Options o = r.c.options();
                if (other)
                    o.look = false, o.lookInvertY = true, o.lookSmooth = 0.15f, o.lookFling = true, o.lookDegPerCm = 2.5f;
                r.c.setOptions(o);
                r.c.setContext(hop);
                check(r.c.down(1, x, 600), "contest: a finger anywhere is taken");
                r.c.move(1, x, 560);
                r.c.move(1, x, 400);
                r.c.tick(1 / 60.0f);
                float dx = 0, dy = 0, more = 0;
                r.c.takeLook(dx, dy);
                least = std::min(least, -dy), most = std::max(most, -dy);
                r.c.up(1, x, 400);
                r.c.tick(1 / 60.0f);
                check(!r.c.takeLook(dx, more), "contest: nothing after the finger is gone");
                check(r.buttons() == 0, "contest: a flick holds no button");
            }
        check(least > 0.0f && most - least < 0.01f, "contest: up is up, as far with every setting (" + std::to_string(least) + " to " + std::to_string(most) + ")");
        {
            Rig r(s);
            Options o = r.c.options();
            o.look = false;
            r.c.setOptions(o);
            check(!r.c.down(1, 1700, 300), "on foot with Drag to look around off: still no drag");
            r.c.setContext(hop);
            check(r.tapBits("GIVE_UP") == BIT_TRIANGLE && r.tapBits("PAUSE_GAME") == BIT_START, "contest: its two buttons");
            check(r.tapBits("CROSS_CAR") == 0 && r.tapBits("SQUARE_CAR") == 0 && r.tapBits("START") == 0, "contest: the car's buttons are gone");
            r.c.setContext(dance);
            check(r.tapBits("DANCE_CROSS") == BIT_CROSS && r.tapBits("DANCE_SQUARE") == BIT_SQUARE && r.tapBits("DANCE_CIRCLE") == BIT_CIRCLE &&
                      r.tapBits("DANCE_TRIANGLE") == BIT_TRIANGLE && r.tapBits("PAUSE_GAME") == BIT_START,
                  "dancing: the four buttons and pause");
            check(!r.c.down(2, 1000, 300), "dancing: a free touch is not a drag");
        }
    }

    // [sa] A cutscene that can be skipped ("scene", "always"): its one button is there for a touch player whatever hides the others, a pad or
    // keyboard player sees it only after a touch, and nothing beside it does anything.
    void sceneChecks(const Schema &s, const char *context, const char *button)
    {
        const int scene = s.context(context);
        if (scene < 0)
            return;
        const int foot = s.context("on_foot"), skip = s.control(button);
        const auto with = [](Rig &r, Mode mode, bool touchDevice) {
            Options o = r.c.options();
            o.mode = mode;
            o.touchPrimary = touchDevice;
            r.c.setOptions(o);
        };
        for (bool left : {false, true})
        {
            Rig r(s, left);
            r.c.setContext(scene);
            for (size_t i = 0; i < s.controls.size(); ++i)
                check(r.c.layout().shownIn(static_cast<int>(i), scene) == (static_cast<int>(i) == skip), "scene: only Skip, not " + s.controls[i].id);
            check((r.at(button).cx < 1200.0f) == left, "scene: Skip under the right thumb, the left one for a left-handed layout");
            check(r.c.drawn() && r.c.topRowShown(), "scene: Skip and the top row are there");
            r.c.setTime(1.0);
            check(r.tapBits(button) == BIT_CROSS && r.buttons() == BIT_CROSS, "scene: a tap on Skip is Cross, for a quarter of a second at least");
            r.c.setTime(1.3);
            r.c.tick(1 / 60.0f);
            check(r.buttons() == 0, "scene: and then let go");
            check(r.c.down(1, 1200, 500) && r.buttons() == 0 && !r.c.stickHeld(), "scene: a finger beside it does nothing and is no click");
            r.c.move(1, 1500, 700);
            float dx = 0, dy = 0;
            r.c.tick(1 / 60.0f);
            check(!r.c.takeLook(dx, dy), "scene: and turns no camera");
            r.c.setContext(foot);
            r.c.up(1, 1500, 700);
            check(r.tapBits("CROSS") == BIT_CROSS && !r.c.layout().shownIn(skip, foot), "after the scene: the buttons for walking");
        }
        {
            Rig r(s); // the scene ends under the finger
            r.c.setContext(scene);
            const Placed k = r.at(button);
            r.c.down(1, k.cx, k.cy);
            r.c.setContext(foot);
            check(r.buttons() == 0, "scene: over while Skip is held: nothing stays held");
            r.c.up(1, k.cx, k.cy);
        }
        {
            Rig r(s); // the player's hide button, then the controls switched off
            r.c.down(1, r.c.layout().tops[s.topButton("hide")].cx, r.c.layout().tops[s.topButton("hide")].cy);
            r.c.up(1, r.c.layout().tops[s.topButton("hide")].cx, r.c.layout().tops[s.topButton("hide")].cy);
            check(r.c.hidden() && !r.c.drawn(), "hidden: no buttons on foot");
            r.c.setContext(scene);
            check(r.c.drawn() && r.tapBits(button) == BIT_CROSS, "hidden: Skip is there all the same");
            r.c.setContext(foot);
            check(!r.c.drawn(), "hidden: and away again after the scene");
            with(r, Mode::Off, true);
            r.c.setContext(scene);
            check(r.c.drawn() && r.c.pad().on && r.tapBits(button) == BIT_CROSS, "off: Skip is there on a phone");
            r.c.setContext(foot);
            check(!r.c.visible() && !r.c.pad().on, "off: off after the scene");
        }
        for (int device = 0; device < 3; ++device) // a pad, a keyboard, a computer
        {
            Rig r(s);
            with(r, Mode::Auto, device < 2);
            r.c.setRealGamepad(device == 0);
            r.c.setKeyboardMouse(device == 1);
            r.c.setContext(scene);
            const std::string who = device == 0 ? "a pad: " : device == 1 ? "a keyboard: " : "a computer: ";
            check(!r.c.drawn() && !r.c.pad().on, who + "no Skip button");
            check(r.c.down(1, 1200, 500), who + "a touch is taken");
            r.c.up(1, 1200, 500);
            r.c.setKeyboardMouse(device == 1); // the platform says it again every frame
            check(r.c.drawn() && r.buttons() == 0, who + "the touch brings Skip and presses nothing");
            check(r.tapBits(button) == BIT_CROSS, who + "the next one skips");
            r.c.setKeyboardMouse(device == 1);
            r.c.setContext(foot);
            check(!r.c.drawn(), who + "away again after the scene");
        }
    }

    void editorChecks(const Schema &s)
    {
        Rig r(s);
        r.c.setEditing(true);
        r.c.setSnap(false);
        const Placed cross0 = r.at("CROSS"), square0 = r.at("SQUARE");
        // one control: only it moves
        r.c.setEditWhole(false);
        check(r.c.down(1, cross0.cx, cross0.cy) && r.c.editControl() == s.control("CROSS"), "editor: a touch selects Cross");
        r.c.move(1, cross0.cx - 30, cross0.cy - 60);
        r.c.up(1, cross0.cx - 30, cross0.cy - 60);
        check(r.c.takeOffsetsChanged() && r.c.selectionChanged() && !r.c.editHeld(), "editor: a control's move is to save");
        check(std::fabs(r.at("CROSS").cx - (cross0.cx - 30)) < 0.5f && std::fabs(r.at("CROSS").cy - (cross0.cy - 60)) < 0.5f,
              "editor: Cross moved alone");
        check(std::fabs(r.at("SQUARE").cx - square0.cx) < 0.01f, "editor: Square stayed");
        // a tap selects without moving
        const Placed tri = r.at("TRIANGLE");
        r.c.down(2, tri.cx, tri.cy);
        r.c.move(2, tri.cx + 2, tri.cy);
        r.c.up(2, tri.cx + 2, tri.cy);
        check(!r.c.takeOffsetsChanged() && std::fabs(r.at("TRIANGLE").cx - tri.cx) < 0.01f, "editor: a tap only selects");
        // its size: a step, then a pinch
        r.c.setSelectionSize(1.4f);
        check(std::fabs(r.at("TRIANGLE").r - tri.r * 1.4f) < 0.05f && r.c.takeOffsetsChanged(), "editor: the selection's size");
        const Placed tri2 = r.at("TRIANGLE");
        r.c.down(3, tri2.cx, tri2.cy);
        check(r.c.down(4, tri2.cx + 100, tri2.cy), "editor: a second finger pinches");
        r.c.move(4, tri2.cx + 50, tri2.cy); // half the distance
        check(std::fabs(r.c.selectionSize() - 0.7f) < 0.02f, "editor: pinched to half (" + std::to_string(r.c.selectionSize()) + ")");
        r.c.up(4, tri2.cx + 50, tri2.cy);
        r.c.up(3, tri2.cx, tri2.cy);
        check(r.c.takeOffsetsChanged(), "editor: a pinch is to save");
        r.c.resetSelection();
        check(std::fabs(r.at("TRIANGLE").r - tri.r) < 0.01f && std::fabs(r.at("TRIANGLE").cx - tri.cx) < 0.5f, "editor: reset this control");
        // the whole group, snapped to the grid
        r.c.setEditWhole(true);
        r.c.setSnap(true);
        const Placed st = r.at("STICK");
        r.c.down(5, st.cx, st.cy);
        r.c.move(5, st.cx + 37 * r.c.layout().d, st.cy - 3 * r.c.layout().d);
        r.c.up(5, st.cx + 37 * r.c.layout().d, st.cy - 3 * r.c.layout().d);
        const Adjust &g = r.c.edits().groups[s.group("stick")];
        check(std::fabs(g.dx - 40.0f) < 0.05f && std::fabs(g.dy) < 0.05f,
              "editor: the group's move snapped to the grid (" + std::to_string(g.dx) + ", " + std::to_string(g.dy) + ")");
        r.c.setEditing(false);
        check(!r.c.editing() && r.c.pad().on, "editor closed: the pad is back");
    }

    // ---- the camera drag: degrees per centimetre on any screen, the same turn at any frame rate ----
    // A drag of `cm` centimetres over `seconds`, fed as finger moves at `eventHz` and ticked at `fps`; then let go and ticked
    // for a second. The degrees turned.
    float dragDegrees(const Schema &s, float fps, float eventHz, float cm, float seconds, float u, float smooth, bool fling,
                      float *peakShare = nullptr)
    {
        Rig r(s);
        Screen sc;
        sc.w = 2400;
        sc.h = 1080;
        sc.u = u;
        r.c.setScreen(sc);
        Options o = r.c.options();
        o.lookDegPerCm = 20.0f;
        o.lookRadPerCount = 0.0025f;
        o.lookSmooth = smooth;
        o.lookFling = fling;
        r.c.setOptions(o);
        const float perCm = u * 135.0f / 2.54f, x0 = 1700.0f, y0 = 500.0f;
        const float slop = 2.7f * u; // up to the touch slop first (not turned)
        r.c.down(1, x0, y0);
        r.c.move(1, x0 + slop, y0);
        float total = 0.0f, t = 0.0f, nextEvent = 0.0f, first = 0.0f;
        const float dt = 1.0f / fps, de = 1.0f / eventHz;
        while (t < seconds + 1.0f)
        {
            t += dt;
            while (nextEvent + de <= std::min(t, seconds) + 1e-6f)
            {
                nextEvent += de;
                r.c.move(1, x0 + slop + cm * perCm * nextEvent / seconds, y0);
            }
            if (t >= seconds && t - dt < seconds)
                r.c.up(1, x0 + slop + cm * perCm, y0);
            r.c.tick(dt);
            float dx = 0, dy = 0;
            r.c.takeLook(dx, dy);
            if (t <= dt * 1.5f)
                first = dx;
            total += dx;
        }
        if (peakShare)
            *peakShare = total != 0.0f ? first / total : 0.0f;
        return total * 0.0025f * 57.29578f;
    }

    void lookChecks(const Schema &s)
    {
        const float u = 400 / 135.0f;
        for (float smooth : {0.0f, 0.05f})
        {
            const float a = dragDegrees(s, 30, 120, 1.0f, 0.25f, u, smooth, false);
            const float b = dragDegrees(s, 120, 120, 1.0f, 0.25f, u, smooth, false);
            const float c = dragDegrees(s, 60, 240, 1.0f, 0.25f, 450 / 135.0f, smooth, false);
            char buf[200];
            std::snprintf(buf, sizeof buf, "look (smoothing %.0f ms): 1 cm turns %.2f deg at 30 fps, %.2f at 120 fps, %.2f at 60 fps on a 450 dpi screen",
                          smooth * 1000, a, b, c);
            std::printf("%s\n", buf);
            check(std::fabs(a - 20.0f) < 0.2f && std::fabs(b - 20.0f) < 0.2f && std::fabs(c - 20.0f) < 0.2f, buf);
        }
        float share = 0.0f;
        dragDegrees(s, 60, 120, 1.0f, 0.25f, u, 0.08f, false, &share);
        check(share < 0.5f, "smoothing spreads the turn over frames");
        const float f30 = dragDegrees(s, 30, 120, 2.0f, 0.1f, u, 0.0f, true), f120 = dragDegrees(s, 120, 120, 2.0f, 0.1f, u, 0.0f, true);
        char buf[160];
        std::snprintf(buf, sizeof buf, "fling: a 2 cm flick turns %.1f deg at 30 fps, %.1f at 120 fps (40 without the fling)", f30, f120);
        std::printf("%s\n", buf);
        check(f30 > 45.0f && f120 > 45.0f && std::fabs(f30 - f120) < 0.15f * f120, buf);
        // inverted up / down
        Rig r(s);
        Options o = r.c.options();
        o.lookInvertY = true;
        r.c.setOptions(o);
        r.c.down(1, 1700, 500);
        r.c.move(1, 1700, 470);
        r.c.move(1, 1700, 440);
        r.c.tick(1 / 60.0f);
        float dx = 0, dy = 0;
        r.c.takeLook(dx, dy);
        check(dy > 0.0f, "inverted: a drag up looks down");
        // a resting finger does not turn the camera (the slop)
        r.c.up(1, 1700, 440);
        r.c.down(2, 1700, 500);
        r.c.move(2, 1701, 501);
        r.c.tick(1 / 60.0f);
        check(!r.c.takeLook(dx, dy), "a resting finger: no turn");
    }

    // ---- the editor's bar, tools and sheet on every screen class, hand and context: the bar covers no control and is not in the
    // middle; the tools stay on the screen, off the picked control and the bar; every button a touch target, apart, hit where it
    // is drawn; every action reachable ----
    PanelRect rectOf(const Box &b) { return PanelRect{b.l, b.t, b.r, b.b}; }

    void itemsCheck(const EditorPanel &ep, float w, float h, float least, const std::string &where)
    {
        for (const PanelRect *r : {&ep.bar, &ep.tools, &ep.sheet})
            check(!r->shown() || (r->x0 >= -0.5f && r->y0 >= -0.5f && r->x1 <= w + 0.5f && r->y1 <= h + 0.5f), where + ": on the screen");
        for (size_t i = 0; i < ep.items.size(); ++i)
        {
            const PanelItem &a = ep.items[i];
            const std::string name = where + ": item " + std::to_string(static_cast<int>(a.act)) + " " + a.label;
            check(a.r.x1 > a.r.x0 && a.r.y1 > a.r.y0, name + " has a place");
            if (a.act == PanelAct::None || a.act == PanelAct::Grip)
                continue;
            check(a.r.w() >= least - 0.5f && a.r.h() >= least - 0.5f, name + " big enough");
            const float x = (a.r.x0 + a.r.x1) / 2, y = (a.r.y0 + a.r.y1) / 2;
            const bool under = i < ep.sheetFrom && ep.sheet.contains(x, y);
            check(!a.enabled || under || ep.hit(x, y) == static_cast<int>(i), name + " hit");
            check(!under || ep.hit(x, y) != static_cast<int>(i), name + " not hit through the sheet");
            for (size_t j = i + 1; j < ep.items.size(); ++j)
                check((i < ep.sheetFrom) != (j < ep.sheetFrom) || overlapArea(a.r, ep.items[j].r) <= 0.0f, name + " apart from " + ep.items[j].label);
        }
    }

    void panelChecks(const Schema &s)
    {
        struct P
        {
            const char *name;
            float w, h, u;
            float inset[4];
        };
        const P screens[] = {{"phone", 2420, 1080, 450 / 135.0f, {0, 0, 0, 0}}, {"phone with a cutout", 2400, 1080, 420 / 135.0f, {110, 0, 0, 40}},
                             {"phone 16:9", 1920, 1080, 440 / 135.0f, {0, 0, 0, 0}}, {"tablet 4:3", 2048, 1536, 264 / 135.0f, {0, 0, 0, 0}},
                             {"tablet 16:10", 2560, 1600, 270 / 135.0f, {0, 0, 0, 0}}, {"iPad (points)", 1366, 1024, 132 / 135.0f, {0, 24, 0, 20}},
                             {"unfolded", 2352, 2172, 400 / 135.0f, {0, 0, 0, 0}}, {"unfolded upright", 2172, 2352, 400 / 135.0f, {0, 0, 0, 0}},
                             {"upright phone", 1080, 2420, 400 / 135.0f, {0, 90, 0, 40}}, {"iPhone SE upright (points)", 320, 568, 160 / 135.0f, {0, 0, 0, 0}}, {"window narrower than a phone (points)", 300, 568, 160 / 135.0f, {0, 0, 0, 0}},
                             {"tiny", 1200, 540, 400 / 135.0f, {0, 0, 0, 0}}, {"iPhone SE (points)", 568, 320, 160 / 135.0f, {0, 0, 0, 0}},
                             {"desktop window", 1280, 720, 160 / 135.0f, {0, 0, 0, 0}}};
        for (const P &sc : screens)
            for (bool left : {false, true})
                for (const ContextSpec &cs : s.contexts)
                {
                    if (cs.id == "settings" || cs.id == "panel")
                        continue;
                    const int ctx = s.context(cs.id);
                    Screen screen;
                    screen.w = sc.w;
                    screen.h = sc.h;
                    screen.u = sc.u;
                    screen.insetL = sc.inset[0];
                    screen.insetT = sc.inset[1];
                    screen.insetR = sc.inset[2];
                    screen.insetB = sc.inset[3];
                    screen.leftHanded = left;
                    screen.touch = true;
                    const float pw = std::min(sc.w, sc.h * 4.0f / 3.0f);
                    screen.picL = (sc.w - pw) / 2.0f;
                    screen.picR = screen.picL + pw;
                    screen.picT = sc.h > sc.w ? 0.0f : (sc.h - pw * 0.75f) / 2.0f;
                    screen.picB = screen.picT + pw * 0.75f;
                    Controller c;
                    c.setSchema(&s);
                    c.setScreen(screen);
                    c.setContext(ctx);
                    c.setEditing(true);
                    const Layout &l = c.layout();
                    const std::string where = std::string("editor on ") + sc.name + (left ? " left-handed " : " ") + cs.id;
                    const PanelRect safe{sc.inset[0], sc.inset[1], sc.w - sc.inset[2], sc.h - sc.inset[3]};

                    PanelModel m;
                    m.canFade = s.extras & extraBit(Extra::ButtonOpacity);
                    m.contexts = {"On foot", "Car", "Bike", "Boat", "Aircraft", "Menus"};
                    std::vector<int> shown;
                    auto look = [&] {
                        m.obstacles.clear();
                        shown.clear();
                        for (size_t i = 0; i < l.controls.size() + l.tops.size(); ++i)
                        {
                            const int n = static_cast<int>(i), top = n - static_cast<int>(l.controls.size());
                            if (top >= 0 ? l.topShown(top, -1) : l.shownIn(n, ctx))
                            {
                                shown.push_back(n);
                                m.obstacles.push_back(rectOf(l.controlBox(n)));
                            }
                        }
                    };
                    look();
                    EditorPanel ep;
                    ep.layout(m, safe, sc.u);
                    const float mm = ep.target / (sc.u * 135.0f) * 25.4f;
                    check(ep.target >= 44.0f && mm >= 6.9f, where + ": targets of 7 mm and 44 points (" + std::to_string(mm) + ")");
                    // at rest: the bar alone, slim, at an edge, over no control
                    itemsCheck(ep, sc.w, sc.h, ep.target, where + ", at rest");
                    check(ep.bar.shown() && !ep.tools.shown() && !ep.sheet.shown(), where + ": at rest only the bar");
                    check(ep.bar.h() <= ep.target * 1.25f, where + ": the bar is one slim line");
                    float over = 0.0f;
                    for (const PanelRect &o : m.obstacles)
                        over += overlapArea(ep.bar, o);
                    check(over <= 0.0f, where + ": the bar covers no control (" + std::to_string(over) + ")");
                    check(!ep.bar.contains(sc.w / 2, sc.h / 2), where + ": the bar is not in the middle");
                    // a line of text at the bar, and the "Esc done" hint beside it: neither on the other nor on the bar
                    m.status = "Drag a button to move it, pinch to resize it";
                    ep.layout(m, safe, sc.u);
                    const PanelRect hint = ep.spotFor(ep.target * 1.2f, ep.target * 0.4f);
                    check(ep.toast.shown() && overlapArea(ep.toast, ep.bar) < 1.0f, where + ": the tip is off the bar");
                    check(overlapArea(hint, ep.toast) + overlapArea(hint, ep.bar) < 1.0f, where + ": the key hint is off the tip and the bar");
                    m.status.clear();
                    ep.layout(m, safe, sc.u);
                    // each control picked: the tools on the screen, off it and off the bar, and they stay put while it grows a little
                    for (int i : shown)
                    {
                        c.select(i);
                        for (bool whole : {false, true})
                        {
                            c.setEditWhole(whole);
                            m.selection = i;
                            m.selectionBox = rectOf(c.editBox());
                            m.hasGroup = c.editGroup() >= 0;
                            EditorPanel tp = ep;
                            tp.layout(m, safe, sc.u);
                            const std::string at = where + ", " + c.editName() + " picked";
                            itemsCheck(tp, sc.w, sc.h, tp.target, at);
                            check(tp.tools.shown(), at + ": the tools are there");
                            check(overlapArea(tp.tools, m.selectionBox) <= 0.0f, at + ": the tools are off the control");
                            check(overlapArea(tp.tools, tp.bar) <= 0.0f, at + ": the tools are off the bar (" + std::to_string(overlapArea(tp.tools, tp.bar)) + ")");
                            const PanelRect before = tp.tools;
                            m.selectionBox = m.selectionBox.grown(2.0f);
                            tp.layout(m, safe, sc.u);
                            check(tp.tools == before, at + ": the tools do not run away from the finger");
                        }
                    }
                    m.selection = -1;
                    // the sheet's pages
                    for (int k = 0; k < 12; ++k)
                        m.layouts.push_back({k, "Custom name " + std::to_string(k), k == 5, k == 5});
                    m.slotPicked = true;
                    for (PanelPage page : {PanelPage::Contexts, PanelPage::More, PanelPage::Layouts, PanelPage::Rename})
                    {
                        m.page = page;
                        EditorPanel sp = ep;
                        sp.layout(m, safe, sc.u);
                        const std::string at = where + ", page " + std::to_string(static_cast<int>(page));
                        check(sp.sheet.shown(), at + ": the sheet is open");
                        const bool small = std::min(sc.w, sc.h) / sc.u / 135.0f < 2.2f || sc.w < 400.0f; // under 2.2 inches: the sheet's buttons may shrink to 4.5 mm
                        itemsCheck(sp, sc.w, sc.h, small ? sp.target * 0.64f : sp.target, at);
                    }
                }

        // every action is on the bar, on the tools or one or two taps into the sheet
        PanelModel m;
        m.canFade = true;
        m.contexts = {"On foot", "Car"};
        m.layouts = {{0, "Default", true, false}, {4, "Custom 1", false, true}};
        m.selection = 0;
        m.selectionBox = {900, 500, 1000, 600};
        m.hasGroup = m.selectionChanged = m.canUndo = m.slotPicked = true;
        std::vector<bool> found(static_cast<size_t>(PanelAct::RenameCancel) + 1, false);
        for (PanelPage page : {PanelPage::None, PanelPage::Contexts, PanelPage::More, PanelPage::Layouts, PanelPage::Rename})
        {
            m.page = page;
            EditorPanel ep;
            ep.layout(m, {0, 0, 2400, 1080}, 3.0f);
            for (const PanelItem &it : ep.items)
                found[static_cast<size_t>(it.act)] = found[static_cast<size_t>(it.act)] || it.enabled;
            check((page == PanelPage::Rename) == (std::count_if(ep.items.begin(), ep.items.end(), [](const PanelItem &it) { return it.field; }) == 1), "editor: the name field on its page");
            if (page == PanelPage::None)
                check(std::count_if(ep.items.begin(), ep.items.end(), [](const PanelItem &it) { return it.act >= PanelAct::Contexts && it.act <= PanelAct::Done; }) == 4,
                      "editor: four buttons on the bar");
            if (page == PanelPage::Rename)
                check(ep.sheet.y1 < 1080 * 0.4f, "editor: the name field is clear of the on-screen keyboard");
        }
        for (size_t i = 1; i < found.size(); ++i)
            check(found[i], "editor: action " + std::to_string(i) + " is reachable");

        // the bar dragged: it stays where it was put, on the screen, also over a control; a new screen places it again
        m.page = PanelPage::None;
        m.selection = -1;
        EditorPanel ep;
        ep.layout(m, {0, 0, 2400, 1080}, 3.0f);
        ep.moveBar(5000, 300);
        m.obstacles = {{2000, 250, 2300, 500}};
        ep.layout(m, {0, 0, 2400, 1080}, 3.0f);
        check(std::fabs(ep.bar.x1 - 2400) < 0.5f && ep.bar.y0 == 300, "editor: the bar stays where it was dragged");
        ep.layout(m, {0, 0, 2048, 1536}, 2.0f);
        check(overlapArea(ep.bar, m.obstacles[0]) <= 0.0f && ep.bar.y0 != 300, "editor: another screen: the bar finds its place again");
        // a finger on a control: no tools, the bar does not jump
        const PanelRect rest = ep.bar;
        m.selection = 0;
        m.busy = true;
        m.obstacles = {rest};
        ep.layout(m, {0, 0, 2048, 1536}, 2.0f);
        check(ep.bar == rest && !ep.tools.shown(), "editor: nothing moves under a finger that drags a control");
        m.busy = false;
        ep.layout(m, {0, 0, 2048, 1536}, 2.0f);
        check(overlapArea(ep.bar, rest) <= 0.0f, "editor: a control dropped on the bar: the bar makes room");
    }

    // ---- the editor offers every context of the layout (touch.cpp editorContexts): the list fits the smallest phones, every control of
    // every context can be moved, stays on the screen however far it is dragged, and its change is written and read back ----
    // [shared] a finger on a small button of the top row that the system takes away (a call) is no tap
    void lostFingerChecks(const Schema &s)
    {
        Rig r(s);
        const Layout &l = r.c.layout();
        const int gear = s.topButton("settings");
        r.c.takeActions();
        r.c.down(1, l.tops[gear].cx, l.tops[gear].cy);
        r.c.lost(1);
        check(r.c.takeActions().empty() && !r.c.ownsFinger(1), "the settings button: a finger that is taken away is no tap");
        r.c.down(1, l.tops[gear].cx, l.tops[gear].cy);
        r.c.up(1, l.tops[gear].cx, l.tops[gear].cy);
        check(r.c.takeActions().size() == 1, "the settings button: the next tap counts");
    }

    // [shared] a saved layout (from an older version, or edited by hand) that hides a control of an "always" context shows it all the same
    void savedHiddenChecks(const Schema &s)
    {
        Edits saved;
        saved.fit(s);
        for (Adjust &t : saved.controls)
            t.off = true;
        Rig r(s);
        r.c.setEdits(readEdits(writeEdits(saved, s), s));
        for (size_t c = 0; c < s.contexts.size(); ++c)
            for (size_t i = 0; i < s.controls.size(); ++i)
                if (s.contexts[c].always && (s.controls[i].when >> c & 1u))
                    check(r.c.layout().shownIn(static_cast<int>(i), static_cast<int>(c)), "a saved layout that hides " + s.controls[i].id + ": it is there");
    }

    void editorContextChecks(const Schema &s)
    {
        PanelModel m;
        std::vector<int> all;
        for (size_t c = 0; c < s.contexts.size(); ++c)
            if (s.contexts[c].id != "settings" && s.contexts[c].id != "panel")
            {
                all.push_back(static_cast<int>(c));
                m.contexts.push_back(s.contexts[c].name + "xxxx"); // (a translation is longer)
            }
        m.page = PanelPage::Contexts;
        const float screens[][3] = {{320, 568, 160 / 135.0f}, {568, 320, 160 / 135.0f}, {1080, 2420, 400 / 135.0f}, {2420, 1080, 450 / 135.0f}, {1200, 540, 400 / 135.0f}};
        for (const auto &sc : screens)
        {
            EditorPanel ep;
            ep.layout(m, {0, 0, sc[0], sc[1]}, sc[2]);
            const std::string where = "the list of contexts on " + std::to_string(static_cast<int>(sc[0])) + "x" + std::to_string(static_cast<int>(sc[1]));
            const auto rows = std::count_if(ep.items.begin(), ep.items.end(), [](const PanelItem &it) { return it.act == PanelAct::Context; });
            check(ep.sheet.shown() && rows == static_cast<std::ptrdiff_t>(all.size()), where + ": all " + std::to_string(all.size()));
            for (const PanelItem &it : ep.items)
                check(it.r.x0 >= -0.5f && it.r.y0 >= -0.5f && it.r.x1 <= sc[0] + 0.5f && it.r.y1 <= sc[1] + 0.5f, where + ": on the screen: " + it.label);
        }
        Rig r(s);
        r.c.setEditing(true);
        r.c.setSnap(false);
        r.c.setEditWhole(false);
        for (const int ctx : all)
        {
            r.c.setContext(ctx);
            for (size_t i = 0; i < s.controls.size(); ++i)
            {
                const int n = static_cast<int>(i);
                if (!r.c.layout().shownIn(n, ctx))
                    continue;
                const std::string what = "editor, " + s.contexts[static_cast<size_t>(ctx)].id + ", " + s.controls[i].id;
                for (const float to : {-4000.0f, 4000.0f})
                {
                    const Placed at = r.c.layout().controls[i];
                    r.c.down(1, at.cx, at.cy);
                    r.c.move(1, at.cx + to, at.cy + to);
                    r.c.up(1, at.cx + to, at.cy + to);
                    const Box b = r.c.layout().controlBox(n);
                    check(b.valid && b.l >= -1.0f && b.t >= -1.0f && b.r <= 2401.0f && b.b <= 1081.0f, what + ": dragged off, it stays on the screen");
                }
                r.c.select(n);
                // the button that is there whatever the player hid (a context with "always") cannot be switched off itself
                if (s.contexts[static_cast<size_t>(ctx)].always)
                    check(!r.c.toggleSelection() && !r.c.selectionOff(), what + ": it cannot be switched off");
                r.c.setSelectionSize(1.2f);
                const Edits back = readEdits(writeEdits(r.c.edits(), s), s);
                check(std::fabs(back.controls[i].size - 1.2f) < 0.01f, what + ": its change is kept");
                r.c.resetSelection();
            }
        }
    }

    // ---- undo: steps back one by one, taps on the same button are one step, the state the editor opened with ----
    void undoChecks()
    {
        EditHistory h;
        auto step = [](int scale) {
            EditStep e;
            e.look.scale = scale;
            e.layout = scale;
            return e;
        };
        EditStep out;
        h.start(step(100));
        check(h.empty() && !h.undo(out), "undo: nothing to undo at first");
        h.push(step(100), "scale");
        h.push(step(105), "scale");
        h.push(step(110));
        h.push(step(111));
        check(h.undo(out) && out.look.scale == 111 && h.undo(out) && out.look.scale == 110, "undo: the last change first");
        check(h.undo(out) && out.look.scale == 100 && out.layout == 100 && h.empty(), "undo: taps in a row are one step");
        h.push(step(1), "scale");
        check(h.undo(out), "undo: the same key after an undo is a new step");
        for (int i = 0; i < 150; ++i)
            h.push(step(i));
        int n = 0;
        while (h.undo(out))
            ++n;
        check(n == static_cast<int>(EditHistory::kMax) && out.look.scale == 50 && h.first().look.scale == 100, "undo: the oldest steps go, the start stays");
    }

    json::Value wrapCustom(json::Value arr)
    {
        json::Value v = json::Value::makeObject();
        v.set("custom", arr);
        return v;
    }

    // ---- saved layouts: names, slots, the file format, the old three-slot file ----
    // [sa] TOUCHNEON: every control is a PS2 button glyph (no words, no pedals); a vehicle has the four face buttons and R1;
    // a pedal is refused in version 3 and read as a disc in an older file
    void neonChecks(const Schema &s, const std::string &text)
    {
        check(s.version >= 3, "the layout is version 3 or newer");
        for (size_t at = text.find("\"pedal\""); at != std::string::npos; at = text.find("\"pedal\"", at + 1))
            check(at >= 20 && text.compare(at - 20, 20, "\"pedals\": {\"shape\": ") == 0, "a pedal only where the player asked for pedals");
        for (const ControlSpec &c : s.controls)
        {
            const Glyph g = controlGlyph(c.bits, c.shape == Shape::Stick);
            check(c.word || g != Glyph::None || (c.extra == static_cast<int>(Extra::VehicleStunts) && !c.icon.empty()), c.id + ": drawn as a PS2 button glyph (" + controlGlyphName(g) + ")");
            if (c.symbol)
                check(g == Glyph::Triangle || g == Glyph::Circle || g == Glyph::Cross || g == Glyph::Square, c.id + ": a face symbol");
        }
        check(controlGlyph(BIT_L2 | BIT_R2) == Glyph::L2R2 && controlGlyph(BIT_UP | BIT_DOWN) == Glyph::Dpad && controlGlyph(BIT_START) == Glyph::Start &&
                  controlGlyph(BIT_CROSS | BIT_SQUARE) == Glyph::None,
              "glyphFor: combinations");
        for (const char *ctx : {"car", "bike", "boat", "aircraft"})
        {
            uint32_t have = 0;
            const int ci = s.context(ctx);
            if (ci < 0)
            {
                passOver(1, std::string(ctx) + ": the face buttons, R1 and the shoulders");
                continue;
            }
            for (const ControlSpec &c : s.controls)
                if (c.when >> ci & 1u)
                    have |= c.bits;
            const uint32_t need = BIT_CROSS | BIT_SQUARE | BIT_CIRCLE | BIT_TRIANGLE | BIT_R1 | BIT_L1 | BIT_L2 | BIT_R2;
            check((have & need) == need, std::string(ctx) + ": the face buttons, R1 and the shoulders are there");
        }
        // a version 3 file with a pedal is refused; an older one reads it as a face disc
        std::string pedal = text;
        const size_t at = pedal.find("\"shape\": \"disc\"");
        pedal.replace(at, 15, "\"shape\": \"pedal\"");
        Schema p3;
        std::string error;
        check(!p3.load(pedal, error) && error.find("pedal") != std::string::npos, "version 3: a pedal is refused (" + error + ")");
        std::string v2 = pedal;
        const size_t vat = v2.find("\"version\": 3");
        if (vat != std::string::npos)
        {
            v2.replace(vat, 12, "\"version\": 2");
            Schema p2;
            check(p2.load(v2, error), "version 2 with a pedal loads (" + error + ")");
            bool disc = true;
            for (const ControlSpec &c : p2.controls)
                disc = disc && (c.shape == Shape::Disc || c.shape == Shape::Pill || c.shape == Shape::Stick || c.shape == Shape::Dpad);
            check(disc, "version 2: the pedal is drawn as a disc");
        }
        // the player's saved changes of a version 2 layout: the pedals' moves go to the corner diamond's buttons
        json::Value old;
        check(json::parse("{\"groups\": {\"actions\": [5, -3, 1]}, \"controls\": {\"GAS\": [10, 20, 1.2], \"BRAKE\": [-4, 0, 1], "
                          "\"FIRE_CAR\": [1, 1, 1], \"EXIT\": [2, 2, 0.9], \"NOPE\": [9, 9, 1]}}",
                          old, error),
              "a version 2 edits block parses");
        const Edits e = readEdits(old, s);
        check(e.groups[s.group("actions")].dx == 5.0f, "migrated: the group move is kept");
        if (hasCar(s))
        {
            const Adjust &cr = e.controls[s.control("CROSS_CAR")];
            check(cr.dx == 10.0f && cr.dy == 20.0f && std::fabs(cr.size - 1.2f) < 1e-6f, "migrated: GAS's change is CROSS_CAR's");
            check(e.controls[s.control("SQUARE_CAR")].dx == -4.0f && e.controls[s.control("CIRCLE_CAR")].dx == 1.0f &&
                      std::fabs(e.controls[s.control("TRIANGLE_CAR")].size - 0.9f) < 1e-6f,
                  "migrated: BRAKE / FIRE_CAR / EXIT");
            const json::Value back = writeEdits(e, s);
            const json::Value *bc = back.find("controls");
            check(bc && bc->find("CROSS_CAR") && !bc->find("GAS") && !bc->find("NOPE"), "migrated: written under the new ids only");
        }
        else
            passOver(3, "migrated: the pedals' changes under CROSS_CAR and the rest");
        check(renamedControl("GAS") == "CROSS_CAR" && renamedControl("CROSS").empty(), "renamedControl");
    }

    void slotChecks(const Schema &s)
    {
        check(cleanName("  My   layout  ") == "My layout", "name: spaces trimmed and collapsed");
        check(cleanName("a\"b\\c\t\n") == "abc", "name: quotes, backslashes and control characters dropped");
        check(cleanName("").empty() && cleanName("   ").empty(), "name: empty stays empty");
        check(cleanName(std::string(50, 'x')).size() == static_cast<size_t>(kNameMax), "name: cut at the limit");
        const std::string cut = cleanName(std::string(19, 'a') + "\xC3\xA9\xC3\xA9"); // 19 + two 2-byte letters
        check(cut == std::string(19, 'a'), "name: never cut inside a UTF-8 letter");
        check(kMaxSlots >= 8, "at least eight slots");

        // the old file: three slots, no names, the second free
        json::Value old;
        std::string error;
        const char *oldText = "{\"custom\": [{\"scale\": 90, \"opacity\": 50, \"hand\": \"left\", \"edits\": {\"left\": {}}}, null, "
                              "{\"scale\": 120, \"opacity\": 80, \"hand\": \"right\"}]}";
        check(json::parse(oldText, old, error), "old file parses: " + error);
        Slots slots;
        readSlots(old.find("custom"), s, slots);
        check(slots[0].used && !slots[1].used && slots[2].used, "old file: slots 1 and 3 used");
        check(slots[0].scale == 90 && slots[0].opacity == 50 && slots[0].leftHanded && slots[2].scale == 120, "old file: values kept");
        check(slotName(slots, 0) == "Custom 1" && slotName(slots, 2) == "Custom 3", "old file: default names");
        for (int i = 3; i < kMaxSlots; ++i)
            check(!slots[i].used, "old file: new slots free");
        check(firstFreeSlot(slots) == 1, "first free slot is the hole");

        // names, rename, a duplicate gets a number
        slots[1].used = true;
        slots[1].name = uniqueName(slots, 1, "  Driving  ");
        check(slots[1].name == "Driving", "rename: cleaned");
        slots[3].used = true;
        slots[3].name = uniqueName(slots, 3, "Driving");
        check(slots[3].name == "Driving 2", "rename: a taken name gets a number (" + slots[3].name + ")");
        check(uniqueName(slots, 1, "Driving") == "Driving", "rename: keeping its own name is fine");
        check(uniqueName(slots, 4, "Custom 1") == "Custom 1 2", "rename: a default name of a used slot is taken");
        check(uniqueName(slots, 4, "   ").empty(), "rename: nothing back to the default");
        slots[4].used = true;
        slots[4].name = uniqueName(slots, 4, std::string(kNameMax, 'z'));
        slots[5].used = true;
        slots[5].name = uniqueName(slots, 5, std::string(kNameMax, 'z'));
        check(slots[5].name.size() <= static_cast<size_t>(kNameMax) && slots[5].name != slots[4].name, "rename: a long duplicate still fits");
        slots[5].name = "Neon \xC3\xA9";

        // an edit survives the round trip, with names
        Edits e;
        e.fit(s);
        e.groups[0].dx = 12.5f;
        e.groups[0].dy = -7.0f;
        const std::string cls = s.classes.empty() ? "" : s.classes[0].id;
        slots[1].edits[0][cls] = e;
        for (int i = 6; i < kMaxSlots; ++i)
            slots[i].used = false;
        const std::string text = json::write(wrapCustom(writeSlots(slots, s)));
        json::Value back;
        check(json::parse(text, back, error), "slots file parses: " + error);
        Slots again;
        readSlots(back.find("custom"), s, again);
        bool same = true;
        for (int i = 0; i < kMaxSlots; ++i)
            same = same && again[i].used == slots[i].used && again[i].name == slots[i].name && again[i].scale == slots[i].scale &&
                   again[i].opacity == slots[i].opacity && again[i].leftHanded == slots[i].leftHanded;
        check(same, "slots: names, values and holes survive a round trip");
        check(again[5].name == "Neon \xC3\xA9", "slots: a UTF-8 name survives");
        const auto it = again[1].edits[0].find(cls);
        check(it != again[1].edits[0].end() && it->second.groups[0].dx == 12.5f && it->second.groups[0].dy == -7.0f, "slots: the editor's changes survive");
        // more than the limit in a file: the rest is ignored
        json::Value many = json::Value::makeArray();
        for (int i = 0; i < kMaxSlots + 4; ++i)
        {
            json::Value o = json::Value::makeObject();
            o.set("name", json::Value::makeString("n" + std::to_string(i)));
            many.arr.push_back(o);
        }
        Slots capped;
        readSlots(&many, s, capped);
        check(capped[kMaxSlots - 1].used && capped[kMaxSlots - 1].name == "n" + std::to_string(kMaxSlots - 1) && firstFreeSlot(capped) < 0, "file with too many slots: capped");
        // a damaged name in a file is cleaned
        json::Value bad = json::Value::makeArray();
        json::Value o = json::Value::makeObject();
        o.set("name", json::Value::makeString("  x\ty  "));
        bad.arr.push_back(o);
        Slots cleaned;
        readSlots(&bad, s, cleaned);
        check(cleaned[0].name == "xy", "file: a name is cleaned on reading");
        Slots none;
        check(writeSlots(none, s).arr.empty(), "no slots: an empty array");
    }
}

namespace
{
    // The gestures' timing alone (touch_gestures.h), u = 1
    void gestureChecks()
    {
        using G = Gestures;
        const auto tap = [](G &g, double t, float x = 100.0f) { return g.down(1, x, 100, t, 1) | g.up(1, x, 100, t + 0.1, 1); };
        {
            G g;
            check(tap(g, 0.0) == 0, "gestures: one tap does nothing");
            check(g.down(1, 105, 100, 0.25, 1) == G::FireOn, "gestures: a second finger down soon after it fires");
            check(g.move(1, 180, 100, 0.6, 1) == 0 && g.up(1, 180, 100, 1.0, 1) == G::FireOff, "gestures: dragging aims meanwhile, the lift ends it");
        }
        {
            G g;
            tap(g, 0.0);
            check(g.down(1, 100, 100, 0.1 + G::kGapS + 0.01, 1) == 0, "gestures: too late after the tap: none");
        }
        {
            G g;
            tap(g, 0.0);
            check(g.down(1, 100 + G::kNear + 1, 100, 0.2, 1) == 0, "gestures: too far from the tap: none");
        }
        {
            G g;
            tap(g, 0.0);
            g.down(1, 100, 100, 0.2, 1);
            check(g.move(1, 100 + G::kSlop + 1, 100, 0.25, 1) == G::FireOff && g.up(1, 111, 100, 0.5, 1) == 0, "gestures: a drag right after a tap is no shot");
        }
        {
            G g;
            g.down(1, 100, 100, 0.0, 1);
            g.up(1, 100, 100, G::kTapS + 0.05, 1);
            check(g.down(1, 100, 100, 0.3, 1) == 0, "gestures: a long press is no tap");
        }
        const auto two = [](G &g, double second, double last, float moved) {
            unsigned e = g.down(1, 100, 100, 0.0, 1) | g.down(2, 200, 100, second, 1);
            e |= g.move(2, 200 + moved, 100, second + 0.01, 1);
            return e | g.up(1, 100, 100, last - 0.02, 1) | g.up(2, 200 + moved, 100, last, 1);
        };
        G a, b, c, d;
        check(two(a, 0.05, 0.2, 0) == G::TwoFingerTap, "gestures: a tap with two fingers");
        check(two(b, 0.05, G::kTwoS + 0.1, 0) == 0, "gestures: two fingers held: none");
        check(two(c, 0.05, 0.2, G::kSlop + 1) == 0, "gestures: two fingers dragged: none");
        d.otherDown();
        check(two(d, 0.05, 0.2, 0) == 0, "gestures: with a finger on a control: none");
        d.otherUp();
        check(two(d, 0.05, 0.2, 0) == G::TwoFingerTap, "gestures: that one lifted: again");
        {
            G g;
            unsigned e = g.down(1, 100, 100, 0, 1) | g.down(2, 200, 100, 0.02, 1) | g.down(3, 300, 100, 0.04, 1);
            e |= g.up(3, 300, 100, 0.1, 1) | g.up(2, 200, 100, 0.12, 1) | g.up(1, 100, 100, 0.14, 1);
            check(e == 0, "gestures: three fingers: none");
        }
        check(G::swipe(31, 5, 1) == 1 && G::swipe(-31, 5, 1) == -1 && G::swipe(20, 5, 1) == 0 && G::swipe(5, 13, 1) == 2 && G::swipe(5, 5, 1) == 0,
              "gestures: a swipe to the sides, up or down, not yet");
    }

    // What a layout offers besides plain presses (touch_layout.h Extra)
    // [sa] Vehicle helpers are physical input chords: no injected game state or automatic balancing.
    void vehicleStuntChecks(const Schema &s)
    {
        if (!(s.extras & extraBit(Extra::VehicleStunts)))
            return;
        using platform::AXIS_LEFT_X;
        using platform::AXIS_LEFT_Y;
        const auto held = [](Rig &r, int finger, const char *id) {
            const Placed k = r.at(id);
            check(r.c.down(finger, k.cx, k.cy), std::string("stunts: touch ") + id);
        };
        for (bool left : {false, true})
        {
            Rig r(s, left);
            r.c.setContext(s.context("bike"));
            const Placed st = r.at("STICK");
            r.c.down(1, st.cx, st.cy);
            r.c.move(1, st.cx + st.r, st.cy - st.r * 0.5f);
            const float steering = r.c.pad().axes[AXIS_LEFT_X], lean = r.c.pad().axes[AXIS_LEFT_Y];
            held(r, 2, "BURNOUT");
            check(r.buttons() == (BIT_CROSS | BIT_SQUARE) && r.c.pad().axes[AXIS_LEFT_X] == steering && r.c.pad().axes[AXIS_LEFT_Y] == lean,
                  "stunts: burnout holds both pedals without taking the steering stick");
            gtasa::padlayout::Layout native;
            input::VirtualPad routed;
            routed.on = true;
            routed.buttons = r.buttons(); // touch bits 0..13 are the platform button order
            for (int a = 0; a < platform::AXIS_COUNT; ++a) routed.axes[a] = r.c.pad().axes[a];
            input::setVirtualPad(input::Source::Touch, routed);
            routed = input::virtualPadBound();
            const uint16_t chord = static_cast<uint16_t>((routed.buttons & BIT_CROSS ? gtasa::padlayout::kCross : 0) | (routed.buttons & BIT_SQUARE ? gtasa::padlayout::kSquare : 0));
            check(routed.axes[AXIS_LEFT_X] == steering && routed.axes[AXIS_LEFT_Y] == lean, "stunts: router retains steering with both pedals");
            check((native.apply(static_cast<uint16_t>(~chord), gtasa::padlayout::Kind::Drive, chord) & 0xC000u) == 0,
                  "stunts: Modern SA pad arbitration keeps both touch pedals");
            r.c.lost(2);
            check(native.apply(0xFFFFu, gtasa::padlayout::Kind::Drive) == 0xFFFFu, "stunts: SA pad releases both pedals after cancellation");
            check(r.buttons() == 0, "stunts: cancellation releases burnout");
            input::setVirtualPad(input::Source::Touch, {});
            check(input::virtualPadBound().buttons == 0, "stunts: router releases cancelled pedals");
            held(r, 2, "WHEELIE");
            check(r.buttons() == BIT_CROSS && r.c.pad().axes[AXIS_LEFT_Y] == 1 && r.c.pad().axes[AXIS_LEFT_X] == steering,
                  "stunts: wheelie gas plus back, independent steering");
            held(r, 3, "STOPPIE");
            check(r.buttons() == (BIT_CROSS | BIT_SQUARE) && r.c.pad().axes[AXIS_LEFT_Y] == 0,
                  "stunts: opposite lean helpers cancel their axis");
            r.c.lost(2);
            check(r.buttons() == BIT_SQUARE && r.c.pad().axes[AXIS_LEFT_Y] == -1,
                  "stunts: stoppie brake plus forward, never gas");
            const Placed k = r.at("STOPPIE");
            r.c.up(3, k.cx, k.cy);
            check(r.buttons() == 0 && r.c.pad().axes[AXIS_LEFT_Y] == lean,
                  "stunts: releasing restores the analog stick");
            held(r, 2, "WHEELIE");
            r.c.setContext(s.context("car"));
            check(r.buttons() == 0 && r.c.pad().axes[AXIS_LEFT_Y] == lean && !r.c.layout().shownIn(s.control("WHEELIE"), s.context("car")),
                  "stunts: leaving a bike releases its helper");
            r.c.lost(2);
            held(r, 2, "BURNOUT");
            r.c.setContext(s.context("menu"));
            check(r.buttons() == 0 && r.c.pad().axes[AXIS_LEFT_Y] == 0, "stunts: menu releases everything");
            r.c.releaseAll();
            for (const char *ctx : {"on_foot", "boat", "aircraft", "menu", "settings"})
                for (const char *id : {"BURNOUT", "WHEELIE", "STOPPIE"})
                    check(!r.c.layout().shownIn(s.control(id), s.context(ctx)), std::string("stunts: no ") + id + " in " + ctx);
            r.c.setContext(s.context("bike"));
            held(r, 2, "WHEELIE");
            Options off = r.c.options();
            off.extras &= ~extraBit(Extra::VehicleStunts);
            r.c.setOptions(off);
            check(r.buttons() == 0 && r.c.pad().axes[AXIS_LEFT_Y] == 0 && !r.c.layout().shownIn(s.control("WHEELIE"), s.context("bike")),
                  "stunts: disabling releases and hides the helpers");
            r.c.releaseAll();
            off.extras |= extraBit(Extra::VehicleStunts);
            off.remap = withRemap(withRemap(kRemapNone, 0, 3), 2, 1);
            r.c.setOptions(off);
            held(r, 2, "BURNOUT");
            check(r.buttons() == (BIT_CROSS | BIT_SQUARE), "stunts: named composite stays gas plus brake under button remaps");
            r.c.releaseAll();
            held(r, 2, "WHEELIE");
            r.c.releaseAll();
            check(r.buttons() == 0 && r.c.pad().axes[AXIS_LEFT_Y] == 0, "stunts: focus loss releases axis and gas");
        }
        if (s.context("bicycle") >= 0) {
            Rig r(s);
            const int ctx = s.context("bicycle");
            check(!r.c.layout().shownIn(s.control("BURNOUT"), ctx), "stunts: bicycle has no burnout");
            check(r.c.layout().shownIn(s.control("WHEELIE"), ctx) && r.c.layout().shownIn(s.control("STOPPIE"), ctx), "stunts: bicycle retains both balance helpers");
        }
        if (s.control("LOCK") >= 0)
        {
            Rig r(s);
            r.c.setContext(s.context("bike"));
            check(r.tapBits("LOCK") == BIT_CROSS && r.buttons() == BIT_CROSS, "stunts: accelerator locked before test");
            held(r, 2, "BURNOUT");
            r.c.lost(2);
            check(r.buttons() == 0, "stunts: burnout brake cancels accelerator lock without restoring gas");
            r.tapBits("LOCK");
            held(r, 2, "STOPPIE");
            check(r.buttons() == BIT_SQUARE, "stunts: stoppie cancels accelerator lock before output");
            r.c.lost(2);
            check(r.buttons() == 0, "stunts: stoppie release does not restore locked gas");
        }
    }

    void extrasChecks(const Schema &s)
    {
        using platform::AXIS_LEFT_TRIGGER;
        using platform::AXIS_RIGHT_TRIGGER;
        const uint64_t swapped = withRemap(withRemap(kRemapNone, 2, 14), 14, 2); // Square and L2
        check(remapBits(swapped, BIT_SQUARE | BIT_CROSS) == (BIT_L2 | BIT_CROSS) && remapBits(swapped, BIT_L2 | BIT_UP) == (BIT_SQUARE | BIT_UP), "remap: Square and L2 change places");
        check(readRemap(writeRemap(swapped)) == swapped && writeRemap(kRemapNone).obj.empty(), "remap: written and read back");
        json::Value numbers;
        std::string why;
        check(json::parse("[0, 1, 14, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 2, 99]", numbers, why) && readRemap(numbers) == swapped, "remap: read as 16 numbers");
        check(cleanRemap(withRemap(swapped, 0, 11)) == swapped && cleanRemap(withRemap(kRemapNone, 10, 0)) == kRemapNone, "remap: the D-pad stays out of it");
        if (!s.extras)
        {
            for (const ControlSpec &k : s.controls)
                check(k.extra < 0 && !k.until, "no extras offered: none on " + k.id);
            return;
        }
        // The rest exercises Stories' optional legacy controls, not every layout offering one extra.
        if (!(s.extras & extraBit(Extra::SprintToggle)))
            return;
        const uint32_t all = s.extras;
        const auto with = [](Rig &r, uint32_t extras, uint64_t remap = kRemapNone) {
            Options o = r.c.options();
            o.extras = extras;
            o.remap = remap;
            r.c.setOptions(o);
        };
        const auto in = [&](Rig &r, const char *context) { r.c.setContext(s.context(context)); };
        const auto tap = [](Rig &r, const char *id, double at, double held = 0.1) {
            const Placed k = r.at(id);
            r.c.setTime(at);
            r.c.down(9, k.cx, k.cy);
            r.c.setTime(at + held);
            r.c.up(9, k.cx, k.cy);
        };
        { // sprint toggle
            Rig r(s);
            with(r, all & ~extraBit(Extra::SprintToggle));
            tap(r, "CROSS", 1);
            check(r.buttons() == 0, "sprint toggle off: a tap on Cross is a tap");
            with(r, all);
            tap(r, "CROSS", 2);
            check(r.buttons() == BIT_CROSS, "sprint toggle: a tap keeps Cross");
            tap(r, "CROSS", 3);
            check(r.buttons() == 0, "sprint toggle: the next one lets go");
            tap(r, "CROSS", 4);
            r.c.setScene(true);
            r.c.setPlaying(true, true);
            check(r.buttons() == 0, "sprint toggle: a scene lets go");
            r.c.setScene(false);
            tap(r, "CROSS", 5);
            in(r, "menu");
            check(r.buttons() == 0, "sprint toggle: a menu lets go");
            tap(r, "CROSS", 6);
            check(r.buttons() == 0, "sprint toggle: Cross in a menu is a plain press");
        }
        for (const char *vehicle : {"car", "bike", "boat", "aircraft"}) // accelerator lock, look latch
        {
            const std::string at = std::string(vehicle) + ": ";
            Rig r(s);
            with(r, all & ~extraBit(Extra::AcceleratorLock));
            in(r, vehicle);
            const int lock = s.control("LOCK"), ctx = s.context(vehicle);
            check(!r.c.layout().shownIn(lock, ctx), at + "accelerator lock off: no button");
            with(r, all);
            check(r.c.layout().shownIn(lock, ctx), at + "accelerator lock on: its button");
            tap(r, "LOCK", 1);
            check(r.buttons() == BIT_CROSS, at + "the lock holds Cross");
            tap(r, "CIRCLE_CAR", 2);
            check(r.buttons() == BIT_CROSS, at + "firing leaves the lock");
            tap(r, "SQUARE_CAR", 3);
            check(r.buttons() == 0, at + "the brake lets go of the lock");
            tap(r, "LOCK", 4);
            tap(r, "LOCK", 5);
            check(r.buttons() == 0, at + "a second tap lets go of the lock");
            tap(r, "LOCK", 6);
            in(r, "on_foot");
            check(r.buttons() == 0, at + "getting out lets go of the lock");
            in(r, vehicle);
            const auto left = [&] { return r.c.pad().axes[AXIS_LEFT_TRIGGER] > 0.5f; };
            const auto right = [&] { return r.c.pad().axes[AXIS_RIGHT_TRIGGER] > 0.5f; };
            tap(r, "LOOK_LEFT", 10);
            check(left() && !right(), at + "a tap keeps looking left");
            tap(r, "LOOK_LEFT", 11);
            check(!left(), at + "the next one looks ahead");
            tap(r, "LOOK_LEFT", 12);
            tap(r, "LOOK_RIGHT", 13);
            check(!left() && right(), at + "a tap on the other side changes to it");
            tap(r, "LOOK_RIGHT", 14);
            tap(r, "LOOK_RIGHT", 15, 0.6);
            check(!right(), at + "a hold looks as long as it lasts");
            with(r, all & ~extraBit(Extra::LookLatch));
            tap(r, "LOOK_LEFT", 16);
            check(!left(), at + "look latch off: a tap is a tap");
        }
        { // the buttons of extras: a second row at the top while one is on, over no control
            const int save = s.topButton("quick_save");
            check(save >= 0, "quick save has its button");
            struct Look
            {
                float w, h, u;
                int fold;
            };
            for (const Look &k : {Look{2400, 1080, 400 / 135.0f, 0}, Look{1920, 1080, 440 / 135.0f, 0}, Look{2352, 2172, 400 / 135.0f, 0}, Look{2352, 2172, 400 / 135.0f, 1}, Look{2048, 1536, 264 / 135.0f, 0},
                                  Look{1080, 2420, 400 / 135.0f, 0}, Look{1200, 540, 400 / 135.0f, 0}, Look{720, 1280, 400 / 135.0f, 0}})
                for (bool left : {false, true})
                    for (bool modern : {false, true})
                    {
                        Screen sc;
                        sc.w = k.w, sc.h = k.h, sc.u = k.u, sc.leftHanded = left, sc.modern = modern, sc.touch = true;
                        if (k.fold)
                            setFold(sc, true, 6.0f / 25.4f * 135.0f * k.u);
                        Edits none;
                        Layout off, on;
                        off.compute(s, sc, none);
                        sc.extras = all;
                        on.compute(s, sc, none);
                        const std::string at = "extra buttons " + std::to_string(static_cast<int>(k.w)) + "x" + std::to_string(static_cast<int>(k.h)) + (left ? " left" : "") + (k.fold ? " fold" : "") + ": ";
                        for (size_t t = 0; t < s.top.size(); ++t)
                        {
                            const Placed &b = on.tops[t];
                            if (s.top[t].extra < 0)
                            {
                                check(b.cx == off.tops[t].cx && b.cy == off.tops[t].cy, at + s.top[t].id + " does not move for them");
                                continue;
                            }
                            check(!off.topShown(static_cast<int>(t), 0) && on.topShown(static_cast<int>(t), 0) && !on.topShown(static_cast<int>(t), s.context("settings")), at + s.top[t].id + " is there while it is on, not in our menus");
                            check(on.topHit(b.cx, b.cy, 0) == static_cast<int>(t), at + s.top[t].id + " takes a finger");
                            check(b.cx - b.halfW() >= 0 && b.cx + b.halfW() <= k.w && (!k.fold || b.cx + b.halfW() <= sc.foldL || b.cx - b.halfW() >= sc.foldR), at + s.top[t].id + " on the screen, off the fold");
                            for (size_t o = 0; o < t; ++o)
                                check(!on.topShown(static_cast<int>(o), 0) || !overlap(b, on.tops[o], 0), at + s.top[t].id + " clear of " + s.top[o].id);
                            for (size_t i = 0; i < on.controls.size(); ++i)
                                check(s.controls[i].when == 1u << s.context("menu") || !overlap(b, on.controls[i], 0), at + s.top[t].id + " clear of " + s.controls[i].id);
                        }
                        check(on.topRowBottom() == off.topRowBottom(), at + "the menus begin where they did");
                        // gas and brake as pedals: tall, on the screen, nothing on another button, the stick's half untouched
                        const Placed &gas = on.controls[s.control("CROSS_CAR")], &brake = on.controls[s.control("SQUARE_CAR")];
                        check(gas.shape == Shape::Pedal && brake.shape == Shape::Pedal && gas.halfH() > gas.halfW() * 1.4f && off.controls[s.control("CROSS_CAR")].shape == Shape::Disc, at + "gas and brake are pedals only while that is on");
                        for (const ContextSpec &cs : s.contexts)
                            for (size_t i = 0; i < on.controls.size(); ++i)
                            {
                                if (!on.shownIn(static_cast<int>(i), s.context(cs.id)))
                                    continue;
                                const Placed &c = on.controls[i];
                                check(c.cx - c.halfW() >= -0.5f && c.cx + c.halfW() <= k.w + 0.5f && c.cy - c.halfH() >= -0.5f && c.cy + c.halfH() <= k.h + 0.5f, at + "pedals: " + s.controls[i].id + " on the screen");
                                for (size_t j = 0; j < i; ++j)
                                    if (on.shownIn(static_cast<int>(j), s.context(cs.id)))
                                        check(!overlap(c, on.controls[j], 0) || overlap(off.controls[i], off.controls[j], 0), at + "pedals, " + cs.id + ": " + s.controls[i].id + " clear of " + s.controls[j].id);
                            }
                        check(on.hit(gas.cx, gas.cy - gas.halfH() * 0.95f, s.context("car")) == s.control("CROSS_CAR"), at + "the gas pedal takes a finger at its top end");
                    }
        }
        { // one button's opacity: its own times its group's, saved behind the size, and an older file reads as before
            Edits e;
            e.fit(s);
            const int cross = s.control("CROSS");
            check(e.opacityOf(s, cross) == 1.0f && writeEdits(e, s).find("controls")->obj.empty(), "opacity: nothing of its own at first, nothing in the file");
            e.controls[cross].opacity = 0.5f;
            e.groups[s.controls[cross].group].opacity = 1.4f;
            e.tops[0].opacity = 0.3f;
            const Edits back = readEdits(writeEdits(e, s), s);
            check(back == e && std::fabs(back.opacityOf(s, cross) - 0.7f) < 0.001f && !back.controls[cross].off, "opacity: kept in the file");
            json::Value v;
            std::string why;
            check(json::parse("{\"controls\": {\"CROSS\": [8, 0, 1.2, 1], \"CIRCLE\": [0, 0, 1, 0, 9]}}", v, why), "opacity: the text parses");
            const Edits old = readEdits(v, s);
            check(old.controls[cross].off && old.controls[cross].opacity == 1.0f && old.controls[s.control("CIRCLE")].opacity == kOpacityMax, "opacity: an older entry has none, a wild one is kept in range");
            Rig r(s);
            r.c.setEditing(true);
            r.c.select(cross);
            r.c.setSelectionOpacity(0.4f);
            check(r.c.takeOffsetsChanged() && r.c.selectionChanged() && r.c.edits().opacityOf(s, cross) == 0.4f, "opacity: set for the picked button");
            r.c.resetSelection();
            check(r.c.edits().opacityOf(s, cross) == 1.0f, "opacity: back with the rest");
        }
        { // the camera's stick: the thumb's place is its middle, it turns on while held, a drag no longer counts
            Rig r(s);
            Options o = r.c.options();
            o.extras = extraBit(Extra::LookStick);
            r.c.setOptions(o);
            const float x = 1500.0f, y = 400.0f, far = r.at("STICK").r;
            float dx = 0.0f, dy = 0.0f;
            check(r.c.layout().hit(x, y, r.c.context()) < 0 && r.c.down(4, x, y) && r.c.lookStickHeld() && r.c.pad().axes[platform::AXIS_RIGHT_X] == 0.0f, "camera stick: a touch on the free half holds it");
            r.c.move(4, x + far, y);
            r.c.tick(0.016f);
            check(r.c.pad().axes[platform::AXIS_RIGHT_X] > 0.99f && std::fabs(r.c.pad().axes[platform::AXIS_RIGHT_Y]) < 0.01f && !r.c.takeLook(dx, dy), "camera stick: full to the right, no drag");
            check(r.c.lookStickCx() > x, "camera stick: past its travel its middle follows");
            r.c.down(5, x, y + 200.0f);
            r.c.move(5, x - far, y + 200.0f);
            check(r.c.pad().axes[platform::AXIS_RIGHT_X] > 0.99f, "camera stick: a second finger does not take it");
            r.c.up(5, x, y);
            r.c.up(4, x + far, y);
            r.c.tick(0.016f);
            check(!r.c.lookStickHeld() && r.c.pad().axes[platform::AXIS_RIGHT_X] == 0.0f && !r.c.takeLook(dx, dy), "camera stick: let go, it rests");
            r.c.down(4, x, y);
            r.c.move(4, x, y + far);
            r.c.setContext(s.context("menu"));
            check(r.c.pad().axes[platform::AXIS_RIGHT_Y] == 0.0f, "camera stick: a menu lets go of it");
            o.extras = 0;
            Rig drag(s);
            drag.c.setOptions(o);
            drag.c.down(4, x, y);
            drag.c.move(4, x + far, y);
            drag.c.tick(0.016f);
            check(drag.c.pad().axes[platform::AXIS_RIGHT_X] == 0.0f && drag.c.takeLook(dx, dy), "camera stick off: a drag, as before");
        }
        { // remap: while playing, not in menus
            Rig r(s);
            with(r, 0, withRemap(kRemapNone, 0, 2));
            check(r.tapBits("CROSS") == BIT_SQUARE, "remap: Cross presses Square");
            in(r, "menu");
            check(r.tapBits("CROSS") == BIT_CROSS, "remap: not in a menu");
        }
        // gestures: a free place on the camera's side
        const float x = 1500, y = 420;
        const auto touch = [&](Rig &r, int f, float fx, double down, double up) {
            r.c.setTime(down);
            r.c.down(f, fx, y);
            if (up > 0)
            {
                r.c.setTime(up);
                r.c.up(f, fx, y);
            }
        };
        {
            Rig r(s);
            with(r, all, withRemap(kRemapNone, 0, 1));
            touch(r, 1, x, 1.0, 1.1);
            touch(r, 1, x, 1.2, 0);
            check(r.buttons() == BIT_CIRCLE, "double-tap: Circle, whatever is remapped");
            r.c.setTime(2.0);
            r.c.up(1, x, y);
            check(r.buttons() == 0, "double-tap: the lift ends it");
            with(r, all & ~extraBit(Extra::DoubleTapFire));
            touch(r, 1, x, 3.0, 3.1);
            touch(r, 1, x, 3.2, 0);
            check(r.buttons() == 0, "double-tap off: nothing");
        }
        {
            Rig r(s);
            with(r, all);
            const auto both = [&](double at) {
                touch(r, 1, x, at, 0);
                touch(r, 2, x + 200, at + 0.05, at + 0.15);
                r.c.setTime(at + 0.2);
                r.c.up(1, x, y);
            };
            both(1);
            check(r.buttons() == BIT_R1, "two fingers: AIM held");
            both(3);
            check(r.buttons() == 0, "two fingers again: let go");
            in(r, "car");
            both(5);
            check(r.buttons() == 0, "two fingers in a car: nothing");
            in(r, "on_foot");
            with(r, all & ~extraBit(Extra::TwoFingerAim));
            both(7);
            check(r.buttons() == 0, "two-finger aim off: nothing");
        }
        {
            Rig r(s);
            with(r, all);
            r.c.setWeaponBox(Box{1700, 130, 2050, 330, true});
            const auto swipe = [&](float to, double at) {
                r.c.setTime(at);
                const bool ours = r.c.down(1, 1850, 200);
                r.c.move(1, 1850 + to, 200);
                const float l = r.c.pad().axes[AXIS_LEFT_TRIGGER], rt = r.c.pad().axes[AXIS_RIGHT_TRIGGER];
                r.c.setTime(at + 0.2);
                r.c.tick(0.016f);
                const bool over = r.c.pad().axes[AXIS_LEFT_TRIGGER] == 0.0f && r.c.pad().axes[AXIS_RIGHT_TRIGGER] == 0.0f;
                r.c.up(1, 1850 + to, 200);
                return !ours || !over ? 9 : rt > 0.5f ? 1 : l > 0.5f ? -1 : 0;
            };
            check(swipe(150, 1) == 1, "weapon swipe right: R2 for a moment");
            check(swipe(-150, 2) == -1, "weapon swipe left: L2 for a moment");
            check(swipe(20, 3) == 0, "weapon swipe: too short");
            in(r, "car");
            check(swipe(150, 4) == 0, "weapon swipe in a car: a camera drag");
            in(r, "on_foot");
            with(r, all & ~extraBit(Extra::WeaponSwipe));
            check(swipe(150, 5) == 0, "weapon swipe off: a camera drag");
        }
    }
}

int main(int argc, char **argv)
{
    if (argc < 2)
    {
        std::printf("usage: touch_check <layout.json> [more.json...]\n");
        return 2;
    }
    for (int a = 1; a < argc; ++a)
    {
        Schema s;
        std::string error;
        const std::string text = sa_util::readFile(argv[a]);
        check(!text.empty(), std::string("read ") + argv[a]);
        if (!s.load(text, error))
        {
            check(false, std::string(argv[a]) + ": " + error);
            continue;
        }
        // what every layout of ours must have, and one with a car besides: without one of these the other checks mean nothing
        {
            std::vector<const char *> need = {"STICK", "DPAD", "CROSS", "CIRCLE", "SQUARE", "TRIANGLE", "START", "SELECT", "WEAPON_NEXT"};
            if (hasCar(s))
                need.insert(need.end(), {"ACTION", "AIM", "CROSS_CAR", "SQUARE_CAR", "CIRCLE_CAR", "TRIANGLE_CAR", "LOOK_BACK_CAR"});
            bool all = true;
            for (const char *id : need)
            {
                check(s.control(id) >= 0, std::string(argv[a]) + ": no control " + id);
                all = all && s.control(id) >= 0;
            }
            for (const char *id : {"hide", "settings", "trainer", "multiplayer"})
            {
                check(s.topButton(id) >= 0, std::string(argv[a]) + ": no top button " + id);
                all = all && s.topButton(id) >= 0;
            }
            if (!all)
                continue;
        }
        const int passedBefore = g_passed;
        g_passedNames.clear();
        // schema sanity: every context but the settings menu and our own menus (panel: they take a finger directly) has
        // controls; groups and labels are used
        for (size_t c = 0; c < s.contexts.size(); ++c)
        {
            bool any = false;
            for (const ControlSpec &k : s.controls)
                any = any || (k.when >> c & 1u);
            check(any || s.contexts[c].id == "settings" || s.contexts[c].id == "panel", "context " + s.contexts[c].id + " has controls");
        }
        // malformed layouts are refused
        Schema bad;
        check(!bad.load("{\"schema\":\"sa-touch-layout\",\"version\":" + std::to_string(kLayoutVersion + 1) + "}", error), "a newer version is refused");
        neonChecks(s, text);
        std::string typo = text;
        const size_t at = typo.find("\"when\": [");
        typo.replace(at, 6, "\"wehn\"");
        check(!bad.load(typo, error), "an unknown key is refused (" + error + ")");
        // a button of the top row that is not there in one context
        if (std::string rows = sa_util::readFile(argv[1]); rows.find("\"action\": \"trainer\"") != std::string::npos)
        {
            Schema with;
            if (with.load(rows, error))
            {
                const std::string key = "\"action\": \"trainer\"";
                rows.replace(rows.find(key), key.size(), key + ", \"not_in\": [\"" + with.contexts.back().id + "\"]");
                Schema less;
                check(less.load(rows, error), "not_in loads (" + error + ")");
                Rig r(less);
                const Layout &l = r.c.layout();
                const int t = l.schema->topButton("trainer"), away = static_cast<int>(less.contexts.size()) - 1;
                check(l.topShown(t, 0) && !l.topShown(t, away) && l.topHit(l.tops[t].cx, l.tops[t].cy, 0) == t && l.topHit(l.tops[t].cx, l.tops[t].cy, away) != t, "not_in: the button is gone there and nowhere else");
            }
        }

        const float none[4] = {0, 0, 0, 0};
        struct Scr
        {
            const char *name;
            float w, h, u;
            const char *cls; // the screen class it must get ("" = any)
            bool pictureTop;
        };
        const Scr screens[] = {
            {"phone 20:9 450 dpi", 2420, 1080, 450 / 135.0f, "phone"}, {"phone 20:9 400 dpi", 2400, 1080, 400 / 135.0f, "phone"},
            {"phone 16:9 440 dpi", 1920, 1080, 440 / 135.0f, "phone"}, {"small phone 270 dpi", 1600, 720, 270 / 135.0f, "phone"},
            {"phone 21:9", 2520, 1080, 400 / 135.0f, "phone"},         {"tablet 16:10", 2560, 1600, 270 / 135.0f, "tablet"},
            {"tablet 4:3", 2048, 1536, 264 / 135.0f, "tablet"},        {"emulator", 2400, 1080, 420 / 135.0f, "phone"},
            // iPad in points (UI coordinates are points there: 1 pt ~ 1/132 in on iPad)
            {"iPad Pro 13 (points)", 1376, 1032, 132 / 135.0f, "tablet"}, {"iPad 12.9 (points)", 1366, 1024, 132 / 135.0f, "tablet"},
            {"iPad mini (points)", 1133, 744, 163 / 135.0f, "tablet"},
            {"desktop 1280x720 (window)", 1280, 720, 160 / 135.0f, "phone"},
            // a book foldable: the outer screen, the inner one turned to landscape and upright (an Android 16 large screen
            // may not be turned), half of it in split screen; an upright phone; a small window
            {"foldable outer 2376x1060", 2376, 1060, 400 / 135.0f, "phone"},
            {"unfolded landscape 2352x2172", 2352, 2172, 400 / 135.0f, "square"},
            {"unfolded upright 2172x2352", 2172, 2352, 400 / 135.0f, "square", true},
            {"unfolded split half 1176x2172", 1176, 2172, 400 / 135.0f, "upright", true},
            {"phone upright 1080x2420", 1080, 2420, 400 / 135.0f, "upright", true},
            {"tiny 1200x540 400 dpi", 1200, 540, 400 / 135.0f, "tiny"},
            {"tiny window 560x315", 560, 315, 160 / 135.0f, "tiny"},
            // a small screen held upright gets the upright layout (fitted to its width), not the small one (an iPhone SE in points, a
            // small Android phone)
            {"tiny upright iPhone SE 320x568 (points)", 320, 568, 160 / 135.0f, "upright", true},
            {"tiny upright 720x1280 400 dpi", 720, 1280, 400 / 135.0f, "upright", true},
        };
        Edits zero;
        zero.fit(s);
        for (const Scr &sc : screens)
        {
            const int c = s.classFor(sc.w, sc.h, sc.u);
            check(!*sc.cls || (c >= 0 && s.classes[c].id == sc.cls),
                  std::string(sc.name) + ": screen class " + (c >= 0 ? s.classes[c].id : "-") + ", wanted " + sc.cls);
            const bool square = c >= 0 && s.classes[c].id == "square";
            for (float size : {0.8f, 1.0f, 1.2f})
                for (bool left : {false, true})
                {
                    screenCheck(s, sc.name, sc.w, sc.h, sc.u, size, none, left, zero, 0, sc.pictureTop);
                    if (sc.pictureTop) // and a picture that fills most of it: L1 / L2 were drawn on the stick
                        screenCheck(s, std::string(sc.name) + ", tall picture", sc.w, sc.h, sc.u, size, none, left, zero, 0, true, 1.7f);
                    if (square) // an unfolded foldable: its fold either way (book posture, tabletop)
                    {
                        screenCheck(s, sc.name, sc.w, sc.h, sc.u, size, none, left, zero, 1, sc.pictureTop);
                        screenCheck(s, sc.name, sc.w, sc.h, sc.u, size, none, left, zero, 2, sc.pictureTop);
                    }
                }
        }
        for (bool flat : {false, true}) // a fold down the middle: half open the top row stands on both sides of it, flat it stays together
        {
            Layout t;
            Screen sc;
            sc.w = 2172;
            sc.h = 2352;
            sc.u = 400 / 135.0f;
            setFold(sc, true, 4.0f / 25.4f * 135.0f * sc.u);
            sc.foldFlat = flat;
            t.compute(s, sc, zero);
            float least = 1e9f, most = 0.0f, last = -1.0f;
            for (size_t i = 0; i < t.tops.size(); ++i)
                if (t.topShown(static_cast<int>(i), -1))
                {
                    if (last >= 0.0f)
                        least = std::min(least, t.tops[i].cx - last), most = std::max(most, t.tops[i].cx - last);
                    last = t.tops[i].cx;
                }
            check(flat ? most - least < 1.0f : most > least * 1.2f, std::string("unfolded ") + (flat ? "flat: the top row's buttons stand evenly" : "half open: the top row is split at the fold"));
        }
        for (const Scr &sc : screens) // no hinge: the word "flat" changes nothing
        {
            Layout a, b;
            Screen one;
            one.w = sc.w, one.h = sc.h, one.u = sc.u;
            Screen two = one;
            two.foldFlat = true;
            a.compute(s, one, zero);
            b.compute(s, two, zero);
            bool same = a.tops.size() == b.tops.size() && a.topY == b.topY;
            for (size_t i = 0; same && i < a.tops.size(); ++i)
                same = a.tops[i].cx == b.tops[i].cx;
            check(same, std::string(sc.name) + ": without a hinge the top row is the same");
        }
        const float cutL[4] = {110, 0, 0, 0}, cutR[4] = {0, 0, 110, 0}, cutB[4] = {90, 0, 0, 40}, ipad[4] = {0, 24, 0, 20};
        screenCheck(s, "cutout left", 2400, 1080, 400 / 135.0f, 1.0f, cutL, false, zero);
        screenCheck(s, "cutout right", 2400, 1080, 400 / 135.0f, 1.0f, cutR, false, zero);
        screenCheck(s, "cutout right", 2400, 1080, 400 / 135.0f, 1.0f, cutR, true, zero);
        screenCheck(s, "cutout + bottom inset", 2340, 1080, 400 / 135.0f, 1.2f, cutB, false, zero);
        screenCheck(s, "iPad safe area", 1376, 1032, 132 / 135.0f, 1.0f, ipad, false, zero);
        Edits moved = zero;
        moved.groups[s.group("stick")] = Adjust{30, -20, 1.0f};
        moved.groups[s.group("actions")] = Adjust{-40, -30, 1.0f};
        // [sa] Custom groups may deliberately overlap. Verify the requested moves, not stock collision freedom.
        Screen customScreen;
        customScreen.w = 2400, customScreen.h = 1080, customScreen.u = 400 / 135.0f;
        customScreen.extras = s.extrasOn;
        Layout stockLayout, customLayout;
        stockLayout.compute(s, customScreen, zero);
        customLayout.compute(s, customScreen, moved);
        for (size_t i = 0; i < s.controls.size(); ++i)
        {
            const int group = s.controls[i].group;
            if (group != s.group("stick") && group != s.group("actions"))
                continue;
            const Adjust &a = moved.groups[group];
            check(std::fabs(customLayout.controls[i].cx - stockLayout.controls[i].cx - a.dx * customLayout.d) < 0.01f &&
                      std::fabs(customLayout.controls[i].cy - stockLayout.controls[i].cy - a.dy * customLayout.d) < 0.01f &&
                      customLayout.controls[i].r == stockLayout.controls[i].r,
                  "custom groups: " + s.controls[i].id + " keeps its exact requested offset and size");
        }
        const Edits customRoundTrip = readEdits(writeEdits(moved, s), s);
        check(customRoundTrip.groups == moved.groups, "custom groups: stored offsets remain unchanged");
        // dragged far off the screen, grown, single controls moved: clamped back into the safe area
        Edits far = zero;
        for (size_t g = 0; g < s.groups.size(); ++g)
            far.groups[g] = Adjust{g % 2 == 0 ? -5000.0f : 5000.0f, 5000.0f, 1.6f};
        for (size_t i = 0; i < s.controls.size(); ++i)
            far.controls[i] = Adjust{i % 2 ? 900.0f : -900.0f, -900.0f, 1.3f};
        Layout t;
        Screen sc;
        sc.w = 2400;
        sc.h = 1080;
        sc.u = 400 / 135.0f;
        t.compute(s, sc, far);
        for (size_t i = 0; i < t.controls.size(); ++i)
        {
            const Placed &k = t.controls[i];
            check(k.cx - k.halfW() >= t.safeL - 0.5f && k.cx + k.halfW() <= t.safeR + 0.5f && k.cy - k.halfH() >= t.safeT - 0.5f &&
                      k.cy + k.halfH() <= t.safeB + 0.5f,
                  "clamped: " + s.controls[i].id + " in the safe area");
        }
        // sizes: a control's own size and its group's multiply
        {
            Layout a, b;
            a.compute(s, sc, zero);
            Edits e = zero;
            e.controls[s.control("CROSS")].size = 1.5f;
            e.groups[s.group("stick")].size = 1.25f;
            b.compute(s, sc, e);
            check(std::fabs(b.controls[s.control("CROSS")].r - 1.5f * a.controls[s.control("CROSS")].r) < 0.01f, "a control's size");
            check(std::fabs(b.controls[s.control("STICK")].r - 1.25f * a.controls[s.control("STICK")].r) < 0.01f, "a group's size");
            check(std::fabs(b.controls[s.control("SQUARE")].r - a.controls[s.control("SQUARE")].r) < 0.01f, "the others keep theirs");
        }
        const int dp = s.control("DPAD");
        t.compute(s, sc, zero);
        const Placed &d = t.controls[dp];
        check(t.dpadBits(dp, d.cx, d.cy - d.r * 0.8f) == BIT_UP, "D-pad up");
        check(t.dpadBits(dp, d.cx + d.r * 0.8f, d.cy) == BIT_RIGHT, "D-pad right");
        check(t.dpadBits(dp, d.cx, d.cy) == 0, "D-pad middle: none");
        check(t.dpadBits(dp, d.cx + d.r * 0.6f, d.cy + d.r * 0.6f) == (BIT_RIGHT | BIT_DOWN), "D-pad diagonal");
        machineChecks(s);
        edgeChecks(s);
        hugChecks(s);
        rhythmChecks(s);
        sceneChecks(s, "scene", "SKIP");
        sceneChecks(s, "scene_fast", "SKIP_FAST");
        sceneChecks(s, "scene_fast_active", "SKIP_FAST");
        if (const int active = s.context("scene_fast_active"); active >= 0)
        {
            const auto &button = s.controls[s.control("SKIP_FAST")];
            check(button.labelIn(active) == "Normal speed", "fast scene: the button restores normal speed");
            check(button.labelIn(s.context("scene_fast")) == "Speed up scene", "next scene: the button speeds up again");
        }
        editorChecks(s);
        lookChecks(s);
        panelChecks(s);
        editorContextChecks(s);
        savedHiddenChecks(s);
        lostFingerChecks(s);
        undoChecks();
        slotChecks(s);
        gestureChecks();
        vehicleStuntChecks(s);
        extrasChecks(s);
        if (g_passed > passedBefore)
            std::printf("passed over: %d checks, %s has no car or AIM: %s\n", g_passed - passedBefore, argv[a], g_passedNames.c_str());
    }
    std::printf("%s: %d of %d checks passed\n", g_failures == 0 ? "ok" : "FAILED", g_checks - g_failures, g_checks);
    return g_failures == 0 ? 0 : 1;
}
