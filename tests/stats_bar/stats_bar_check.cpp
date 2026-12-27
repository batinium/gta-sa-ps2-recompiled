// Plain C++ check of the frame rate strip's rules (src/ui/stats_bar_core.*): the text, the colours, the room of its numbers, the size and
// the place. No Dear ImGui, no game. Run by tools/stats_bar_check.py.
#include "ui/gametext.h"
#include "ui/stats_bar_core.h"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace ui::gametext // no language files here: the texts stay English
{
    const EmbeddedLang kEmbedded[] = {{""}};
    const int kEmbeddedCount = 0;
}

using namespace ui::statsbar;
using ui::Rect;

namespace
{
    int g_fail = 0;
    void check(const char *what, bool ok, const std::string &got = {})
    {
        std::printf("[%s] %s%s%s\n", ok ? "ok" : "FAIL", what, got.empty() ? "" : ": ", got.c_str());
        g_fail += !ok;
    }
    void says(const char *what, const Numbers &n, bool detailed, const std::string &want)
    {
        Line l;
        l.update(n, detailed), l.update(n, detailed);
        check(what, l.text() == want, l.text());
    }
}

int main()
{
    // ---- what it says ----
    Numbers n;
    n.fps = 59.6, n.wanted = 60.0, n.frameMs = 16.72, n.worstMs = 25.0;
    says("simple: the frame rate alone", n, false, "60 fps");
    says("a computer: no phone's numbers", n, true, "60 fps | 16.7 ms max 25.0");
    n.gpuMs = 8.24, n.heat = 1, n.battery = 80;
    says("a phone", n, true, "60 fps | 16.7 ms max 25.0 | GPU 8.2 ms | warm | battery 80%");
    n.gpuMs = -1.0, n.heat = 5, n.battery = 0;
    says("no GPU time, too hot, empty", n, true, "60 fps | 16.7 ms max 25.0 | too hot (red) | battery 0% (red)");
    n.heat = 2, n.battery = 20, n.fps = 45.0;
    says("a low rate, hot, battery low", n, true, "45 fps (amber) | 16.7 ms max 25.0 | hot (amber) | battery 20% (amber)");
    n.heat = n.battery = -1, n.fps = 30.0;
    says("half the rate", n, false, "30 fps (red)");
    n.fps = 0.0;
    says("no picture at all is not a low rate", n, false, "0 fps");
    n.fps = 30.0, n.wanted = 0.0;
    says("no rate asked for", n, false, "30 fps");

    n = {};
    n.fps = 119.6, n.realFps = 59.8, n.maker = "DLSS", n.times = 2, n.screenHz = 240.0, n.frameMs = 16.7, n.worstMs = 18.0;
    says("frame generation, simple: the shown rate", n, false, "120 fps");
    says("frame generation, detailed", n, true, "120 fps 60 real | DLSS FG 2x | 240 Hz | 16.7 ms max 18.0");
    n.realFps = 0.0, n.paused = true, n.fps = 28.0;
    says("frame generation held off", n, true, "28 fps | FG paused: low frame rate (amber) | 240 Hz | 16.7 ms max 18.0");
    n.paused = false;
    says("no frame generation: no Hz", n, true, "28 fps | 16.7 ms max 18.0");

    // ---- calm: one slow half second has no colour, room once given stays ----
    Line l;
    Numbers slow;
    slow.fps = 20.0, slow.wanted = 60.0, slow.frameMs = 50.0, slow.worstMs = 120.0;
    Numbers quick = slow;
    quick.fps = 60.0, quick.frameMs = 8.3, quick.worstMs = 9.0;
    l.update(quick, true);
    check("one digit for 8.3 ms, two for the rate", l.update(quick, true)[1].digits == 1 && l.update(quick, true)[0].digits == 2);
    check("one slow update: no colour", l.update(slow, true)[0].level == Level::Plain);
    check("two: red", l.update(slow, true)[0].level == Level::Bad);
    const std::vector<Piece> &after = l.update(quick, true);
    check("quick again: plain at once", after[0].level == Level::Plain);
    check("the room for 50.0 and 120.0 stays", after[1].digits == 2 && after[2].digits == 3);

    for (int i = 0; i < 30; ++i)
        l.update(quick, true);
    check("and goes when it was not needed for ten seconds", l.update(quick, true)[1].digits == 1 && l.update(quick, true)[2].digits == 1);

    check("the rate asked for", wantedRate(30, 144.0) == 30.0 && wantedRate(0, 144.0) == 60.0 && wantedRate(-1, 50.0) == 50.0 && wantedRate(144, 60.0) == 144.0);

    // ---- how large ----
    const float mm = 400.0f / 25.4f; // a phone of 2400x1080, 400 to the inch
    check("a phone: 2 mm", std::fabs(stripTextSize(1080.0f, mm, 1.0f, true, Medium) / mm - 2.0f) < 0.05f);
    check("a computer: 1.6 % of the window", stripTextSize(1080.0f, 4.0f, 1.0f, false, Medium) == 17.0f && stripTextSize(2160.0f, 4.0f, 0.5f, false, Medium) == 34.5f);
    check("small < medium < large, never tiny", stripTextSize(720.0f, 4.0f, 1.0f, false, Small) >= 10.0f &&
                                                     stripTextSize(1080.0f, 4.0f, 1.0f, false, Small) < 17.0f && stripTextSize(1080.0f, 4.0f, 1.0f, false, Large) > 17.0f);

    // ---- where ----
    const Rect area{10.0f, 10.0f, 1010.0f, 510.0f};
    std::vector<Rect> busy;
    const auto taken = [&](const Rect &r) {
        for (const Rect &b : busy)
            if (ui::overlaps(r, b))
                return true;
        return false;
    };
    Placer p;
    const auto at = [&](int corner, float w = 100.0f) { return p.place(corner, w, 20.0f, area, taken); };
    check("the four corners and the middle", at(TopLeft).l == 10.0f && at(TopRight).r == 1010.0f && at(BottomLeft).b == 510.0f && at(BottomRight).b == 510.0f &&
                                                 at(TopCentre).l == 460.0f && at(TopCentre).t == 10.0f);
    at(TopRight);
    busy = {{900.0f, 0.0f, 1100.0f, 60.0f}};
    check("a button in its corner: the other top corner", at(TopRight).l == 10.0f && at(TopRight).t == 10.0f);
    busy.clear();
    check("it stays there while that is free", at(TopRight).l == 10.0f);
    check("another choice counts at once", at(BottomRight).b == 510.0f && at(TopRight).r == 1010.0f);
    busy = {{0.0f, 0.0f, 1100.0f, 60.0f}, {0.0f, 450.0f, 1100.0f, 600.0f}};
    check("all four taken: down the right edge", at(TopRight).r == 1010.0f && at(TopRight).t >= 60.0f && at(TopRight).t < 80.0f);
    check("the middle: under the top row", at(TopCentre).l == 460.0f && at(TopCentre).t >= 60.0f && at(TopCentre).t < 80.0f);
    busy = {{0.0f, 0.0f, 1100.0f, 60.0f}, {0.0f, 400.0f, 300.0f, 600.0f}, {800.0f, 60.0f, 1100.0f, 600.0f}}; // a phone's d-pad and buttons
    check("the right edge taken too: beside the d-pad", at(BottomLeft).l >= 300.0f && at(BottomLeft).l < 320.0f && at(BottomLeft).b == 510.0f);
    check("a top corner with nothing free above: the gap below", at(TopRight).b == 510.0f && at(TopRight).r <= 800.0f && at(TopRight).r > 780.0f);
    busy = {{0.0f, 0.0f, 1100.0f, 600.0f}};
    check("nothing free: where the player put it", at(BottomLeft).l == 10.0f && at(BottomLeft).b == 510.0f && !p.fits());
    busy = {{0.0f, 0.0f, 500.0f, 60.0f}};
    at(Off), at(TopRight);
    check("room again", p.fits());
    check("a strip that grew wider makes room too", at(TopRight).t == 10.0f && at(TopRight, 600.0f).b == 510.0f);

    // ---- the rate and the time say the same ----
    Numbers told;
    told.fps = 53.0;
    setTimes(told, 45.0);
    check("a known rate: its own time", std::fabs(told.fps * told.frameMs - 1000.0) < 1e-6 && told.worstMs == 45.0);
    told.fps = 60.0, told.realFps = 30.0;
    setTimes(told, 20.0);
    check("frame generation: the real rate's time, the longest never below it", std::fabs(told.frameMs - 1000.0 / 30.0) < 1e-6 && told.worstMs == told.frameMs);
    told = {};
    setTimes(told, 20.0);
    check("no rate: no times", told.frameMs == 0.0 && told.worstMs == 0.0);

    // ---- counting ----
    Meter m;
    m.start(100, 1.0);
    for (int i = 1; i <= 29; ++i)
        m.frame(100 + static_cast<uint64_t>(i), 1.0 + i / 60.0);
    m.frame(129, 1.49); // no new picture
    m.frame(130, 1.55); // a late one
    Numbers got;
    m.take(1.55, got);
    check("pictures counted", std::fabs(got.fps - 30.0 / 0.55) < 0.01 && std::fabs(got.frameMs - 550.0 / 30.0) < 0.01 && std::fabs(got.worstMs - (0.55 - 29.0 / 60.0) * 1000.0) < 0.01,
          std::to_string(got.fps) + " " + std::to_string(got.worstMs));
    check("the counted rate and its time agree", std::fabs(got.fps * got.frameMs - 1000.0) < 1e-6);
    m.take(2.05, got);
    check("none in a half second", got.fps == 0.0 && got.frameMs == 0.0);

    std::printf(g_fail ? "%d failure(s)\n" : "all ok\n", g_fail);
    return g_fail != 0;
}
