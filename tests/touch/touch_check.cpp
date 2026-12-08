// A desktop check of the touch controls' core (src/platform/touch): the layout schema, the layout on phone and tablet
// screens, the hit test and the touch state machine. No SDL, no Dear ImGui, no game:
//
//   python3 tools/touch_check.py
//
// For phone and tablet screens (16:9 to 21:9, 4:3 and 16:10 tablets, iPad sizes, cutouts on either side), sizes
// 80-120 %, both hands and moved groups, in each context: no control overlaps another, the stick or the top row; all
// stay in the safe area and on their side's half; a touch on a control's middle or just inside its drawn edge presses
// it, a touch just outside its touch area does not. Then fingers: buttons, slides, the stick, the camera drag, the
// latch, the top row, context changes, the editor - and the pad bits the game would see.
#include "platform/touch/touch_controller.h"
#include "platform/touch/touch_editor.h"
#include "platform/touch/touch_json.h"
#include "platform/touch/touch_layout.h"
#include "platform/touch/touch_slots.h"
#include "util/file_io.h"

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

    void check(bool ok, const std::string &what)
    {
        ++g_checks;
        if (!ok && g_failures++ < 40)
            std::printf("FAIL %s\n", what.c_str());
    }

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
                     bool left, const Edits &edits, int fold = 0, bool pictureTop = false)
    {
        Layout t;
        Screen sc;
        sc.w = w;
        sc.h = h;
        sc.u = u;
        sc.scale = scale;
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
            sc.picB = std::min(h, w * 3.0f / 4.0f);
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
            for (size_t i = 0; i < t.topX.size(); ++i)
                check(std::fabs(t.debugX - t.topX[i]) > r + t.topHalfW || std::fabs(t.debugY - t.topY) > r + t.topHalfH,
                      where + ": the Debug button clear of top button " + s.top[i].id);
        }
        for (size_t i = 0; i < t.topX.size(); ++i)
            check(!onFold(t.topX[i] - t.topHalfW, t.topY - t.topHalfH, t.topX[i] + t.topHalfW, t.topY + t.topHalfH),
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
        const float rowL = t.topX.front() - t.topHalfW * 1.2f, rowR = t.topX.back() + t.topHalfW * 1.2f, rowB = t.topY + t.topHalfH * 1.5f;
        for (size_t ctx = 0; ctx < s.contexts.size(); ++ctx)
        {
            const std::string in = where + " " + s.contexts[ctx].id;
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
                    const float mm = 2.0f * (std::min(a.halfW(), a.halfH()) + t.slop()) / (u * 135.0f) * 25.4f;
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
                    const float grow = t.slop() + 2.0f;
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
        for (size_t i = 0; i < t.topX.size(); ++i)
            check(t.topHit(t.topX[i], t.topY) == static_cast<int>(i), where + ": top button " + s.top[i].id);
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
            c.setOptions(o);
            c.setContext(s.context("on_foot"));
            c.setPlaying(true, true);
        }
        const Placed &at(const char *id) const { return c.layout().controls[s.control(id)]; }
        uint32_t buttons() const { return c.pad().buttons; }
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
            const Placed &tri = r.at("TRIANGLE"), &action = r.at("ACTION");
            r.c.down(1, tri.cx, tri.cy);
            r.c.down(2, action.cx, action.cy);
            check(r.buttons() == (BIT_TRIANGLE | BIT_L1), "two fingers: Triangle and L1");
            r.c.up(1, tri.cx, tri.cy);
            check(r.buttons() == BIT_L1, "one lifted: L1 stays");
            r.c.up(2, action.cx, action.cy);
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
            const Placed &dp = r.at("DPAD");
            r.c.down(8, dp.cx + dp.r * 0.7f, dp.cy);
            check(r.buttons() == BIT_RIGHT, "D-pad right");
            r.c.move(8, dp.cx + dp.r * 0.6f, dp.cy + dp.r * 0.6f);
            check(r.buttons() == (BIT_RIGHT | BIT_DOWN), "D-pad diagonal follows the finger");
            r.c.up(8, 0, 0);
            const Placed &behind = r.at("LOOK_BACK_CAR");
            r.c.down(9, behind.cx, behind.cy);
            check(r.c.pad().axes[AXIS_LEFT_TRIGGER] == 1.0f && r.c.pad().axes[AXIS_RIGHT_TRIGGER] == 1.0f, "BEHIND in a car: both triggers");
            r.c.up(9, behind.cx, behind.cy);
            // a held button in a context that drops it
            r.c.down(10, gas.cx, gas.cy);
            r.c.setContext(s.context("menu"));
            check(r.buttons() == 0, "a menu opens: Cross lets go");
            check(!r.c.down(11, 300, 700), "in a menu a free touch is not the overlay's (a click)");
            r.c.up(10, 0, 0);
            // the settings menu: only the top row
            r.c.setContext(s.context("settings"));
            check(!r.c.down(12, cross.cx, cross.cy), "settings menu open: Cross is not there");
        }
        {
            // the top row: pause holds Start, settings / trainer are taps
            Rig r(s);
            const Layout &l = r.c.layout();
            const int pause = s.topButton("pause"), set = s.topButton("settings"), hide = s.topButton("hide");
            r.c.down(1, l.topX[pause], l.topY);
            check(r.buttons() == BIT_START, "pause held: Start");
            r.c.up(1, l.topX[pause], l.topY);
            r.c.down(2, l.topX[set], l.topY);
            r.c.up(2, l.topX[set], l.topY);
            const std::vector<TopAction> a = r.c.takeActions();
            check(a.size() == 1 && a[0] == TopAction::SettingsMenu, "the gear: the settings menu");
            r.c.down(3, l.topX[hide], l.topY);
            r.c.up(3, l.topX[hide], l.topY);
            const Placed &cross = r.at("CROSS");
            check(!r.c.down(4, cross.cx, cross.cy) && r.c.hidden(), "hidden: Cross takes no touch");
            r.c.up(4, 0, 0);
            // a real gamepad in Auto: the controls go, the top row stays (a phone has no F2 key)
            r.c.down(5, l.topX[hide], l.topY);
            r.c.up(5, l.topX[hide], l.topY);
            r.c.setRealGamepad(true);
            check(!r.c.visible() && r.c.topRowShown() && !r.c.pad().on, "a real gamepad: the controls hide in Auto");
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
        check(r.c.takeOffsetsChanged(), "editor: a control's move is to save");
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

    // ---- the editor's panel: on every screen, every button a touch target, inside the screen, apart, hit where drawn ----
    void panelChecks()
    {
        struct P
        {
            const char *name;
            float w, h, u;
        };
        const P screens[] = {{"phone", 2420, 1080, 450 / 135.0f}, {"unfolded", 2352, 2172, 400 / 135.0f}, {"unfolded upright", 2172, 2352, 400 / 135.0f},
                             {"iPad (points)", 1366, 1024, 132 / 135.0f}, {"upright phone", 1080, 2420, 400 / 135.0f},
                             {"tiny", 1200, 540, 400 / 135.0f}, {"desktop window", 1280, 720, 160 / 135.0f}};
        PanelModel m;
        m.contexts = {"On foot", "Car", "Bike", "Boat", "Air", "Menus"};
        m.screenClass = "Unfolded / square";
        m.selection = "Action buttons";
        m.layout = "Custom 1 (in use)";
        m.layoutSavable = m.layoutLoadable = m.layoutCustom = true;
        m.status = "Saved as Custom 1";
        for (const P &sc : screens)
            for (int place = 0; place < 3; ++place)
            {
                m.place = place;
                EditorPanel ep;
                ep.layout(m, sc.w, sc.h, sc.u, 0.0f, 0.0f);
                const std::string where = std::string("panel on ") + sc.name + " place " + std::to_string(place);
                const float mm = ep.target / (sc.u * 135.0f) * 25.4f;
                check(mm >= 4.4f && (sc.h / sc.u / 135.0f < 2.5f || mm >= 6.9f || ep.target >= 44.0f), where + ": buttons " + std::to_string(mm) + " mm");
                check(ep.frame.x0 >= -0.5f && ep.frame.x1 <= sc.w + 0.5f && ep.frame.y0 >= -0.5f && ep.frame.y1 <= sc.h + 0.5f, where + ": on the screen");
                int buttons = 0;
                for (size_t i = 0; i < ep.items.size(); ++i)
                {
                    const PanelItem &a = ep.items[i];
                    if (a.act == PanelAct::None)
                        continue;
                    ++buttons;
                    check(a.r.w() >= ep.target - 0.5f && a.r.h() >= ep.target - 0.5f, where + ": " + a.label + " big enough");
                    check(a.r.x0 >= ep.frame.x0 && a.r.x1 <= ep.frame.x1 && a.r.y1 <= ep.frame.y1, where + ": " + a.label + " in the panel");
                    check(ep.hit((a.r.x0 + a.r.x1) / 2, (a.r.y0 + a.r.y1) / 2) == static_cast<int>(i) || !a.enabled, where + ": " + a.label + " hit");
                    for (size_t j = i + 1; j < ep.items.size(); ++j)
                    {
                        const PanelRect &b = ep.items[j].r;
                        check(a.r.x1 <= b.x0 || b.x1 <= a.r.x0 || a.r.y1 <= b.y0 || b.y1 <= a.r.y0, where + ": " + a.label + " apart from " + ep.items[j].label);
                    }
                }
                check(buttons >= 22, where + ": every button there");
                // the rename mode: a field, OK and Cancel, on the screen
                PanelModel rm = m;
                rm.renaming = true;
                EditorPanel rp;
                rp.layout(rm, sc.w, sc.h, sc.u, 0.0f, 0.0f);
                int fields = 0, acts = 0;
                for (const PanelItem &it : rp.items)
                {
                    fields += it.field ? 1 : 0;
                    acts += it.act == PanelAct::RenameOk || it.act == PanelAct::RenameCancel ? 1 : 0;
                    check(!it.field || (it.r.h() >= rp.target - 0.5f && it.r.w() >= rp.target * 2.0f && it.r.x1 <= sc.w && it.r.y1 <= sc.h), where + ": the name field fits");
                }
                check(fields == 1 && acts == 2, where + ": rename mode has a field, OK and Cancel");
                check(rp.frame.x0 >= -0.5f && rp.frame.x1 <= sc.w + 0.5f && rp.frame.y1 <= sc.h + 0.5f, where + ": rename panel on the screen");
            }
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
        check(text.find("\"pedal\"") == std::string::npos, "no pedal in the layout");
        for (const ControlSpec &c : s.controls)
        {
            const Glyph g = controlGlyph(c.bits, c.shape == Shape::Stick);
            check(g != Glyph::None, c.id + ": drawn as a PS2 button glyph (" + controlGlyphName(g) + ")");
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
            for (const ControlSpec &c : s.controls)
                if (ci >= 0 && (c.when >> ci & 1u))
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
        const Adjust &cr = e.controls[s.control("CROSS_CAR")];
        check(cr.dx == 10.0f && cr.dy == 20.0f && std::fabs(cr.size - 1.2f) < 1e-6f, "migrated: GAS's change is CROSS_CAR's");
        check(e.controls[s.control("SQUARE_CAR")].dx == -4.0f && e.controls[s.control("CIRCLE_CAR")].dx == 1.0f &&
                  std::fabs(e.controls[s.control("TRIANGLE_CAR")].size - 0.9f) < 1e-6f,
              "migrated: BRAKE / FIRE_CAR / EXIT");
        const json::Value back = writeEdits(e, s);
        const json::Value *bc = back.find("controls");
        check(bc && bc->find("CROSS_CAR") && !bc->find("GAS") && !bc->find("NOPE"), "migrated: written under the new ids only");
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
                    if (square) // an unfolded foldable: its fold either way (book posture, tabletop)
                    {
                        screenCheck(s, sc.name, sc.w, sc.h, sc.u, size, none, left, zero, 1, sc.pictureTop);
                        screenCheck(s, sc.name, sc.w, sc.h, sc.u, size, none, left, zero, 2, sc.pictureTop);
                    }
                }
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
        screenCheck(s, "moved groups", 2400, 1080, 400 / 135.0f, 1.0f, none, false, moved);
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
        editorChecks(s);
        lookChecks(s);
        panelChecks();
        slotChecks(s);
    }
    std::printf("%s: %d of %d checks passed\n", g_failures == 0 ? "ok" : "FAILED", g_checks - g_failures, g_checks);
    return g_failures == 0 ? 0 : 1;
}
