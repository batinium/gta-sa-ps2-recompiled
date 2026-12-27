// The 30-a-second step of the engine sounds (src/game/sa_timing_engine_core.h): how often it is due at every frame rate,
// and what that does to the game's wait of 10 frames after a gear change; what a script's constant per frame adds up to
// at every frame rate (src/game/sa_timing_scripts_core.h). Run: python3 tools/engine_tick_check.py
#include "game/sa_gang_core.h"
#include "game/sa_hudscript.h"
#include "game/sa_timing_beds_core.h"
#include "game/sa_timing_engine_core.h"
#include "game/sa_timing_hose_core.h"
#include "game/sa_timing_hud_core.h"
#include "game/sa_timing_script_ms_core.h"
#include "game/sa_timing_rhythm_core.h"
#include "game/sa_timing_scripts_core.h"

#include <cmath>
#include <cstdio>
#include <string_view>

using gtasa::timing::Ps2FrameTick;

namespace
{
    int g_failed = 0;

    // dup-ok: a headless check's own assert, no shared test header
    void expect(bool ok, const char *what, int fps)
    {
        if (!ok)
        {
            std::printf("FAIL: %s (at %d fps)\n", what, fps);
            ++g_failed;
        }
    }
}

int main()
{
    // A previous-frame camera marker falsely matched the old 30 Hz counter every 128 frames at 60 Hz.
    int oldFalseSkips = 0, oldFalseEvents = 0;
    uint32_t lastFalseSkip = 0;
    for (uint32_t frame = 1; frame <= 386; ++frame)
    {
        uint32_t counter = frame, camera = frame - 1u;
        const uint32_t at30 = frame / 2u; // exact 60 Hz clock; the rate matrix below also covers whole-millisecond clocks
        const uint32_t oldShown = (frame & ~0x3Fu) | (at30 & 0x3Fu);
        if (camera == oldShown)
        {
            if (!oldFalseSkips || frame - lastFalseSkip > 1u)
            {
                if (oldFalseEvents)
                    expect(frame - lastFalseSkip == 127u, "old false HUD skip events repeat every 128 frames", 60);
                ++oldFalseEvents;
            }
            ++oldFalseSkips;
            lastFalseSkip = frame;
        }
        {
            const gtasa::timing::HudFrameClock clock(reinterpret_cast<uint8_t *>(&counter), reinterpret_cast<uint8_t *>(&camera), at30);
            expect(camera != counter, "a previous-frame camera marker does not hide the HUD", 60);
        }
        expect(counter == frame && camera == frame - 1u, "HUD restores both original counters", 60);
    }
    expect(oldFalseSkips == 8 && oldFalseEvents == 4, "old 60 Hz HUD fault reproduced four times", 60);

    for (const int fps : {25, 30, 60, 90, 120, 144, 240, 500})
        for (uint32_t i = 0; i < 1024u; ++i)
            for (const uint32_t start : {0u, 0xFFFFFF00u})
                for (const uint32_t distance : {0u, 1u, 63u, 64u, 0xFFFFFFFFu})
                {
                    const uint32_t real = start + i, marker = real - distance;
                    const uint32_t at30 = static_cast<uint32_t>((uint64_t(i) * 1000u / fps) * 3u / 100u);
                    uint32_t counter = real, camera = marker;
                    {
                        const gtasa::timing::HudFrameClock clock(reinterpret_cast<uint8_t *>(&counter), reinterpret_cast<uint8_t *>(&camera), at30);
                        expect((camera == counter) == (marker == real), "camera HUD guard preserves real frame identity", fps);
                        expect((counter & 63u) == (at30 & 63u) && (counter & ~63u) == (real & ~63u), "HUD blink phase stays at 30 Hz", fps);
                    }
                    expect(counter == real && camera == marker, "HUD scope restores through low and high wraps", fps);
                }

    // a fire truck's hose: 30 points a second and 7.5 pushes at every rate, for each of the three cannons
    for (const int fps : {25, 30, 31, 60, 90, 120, 142, 144, 165, 240, 360, 500})
        for (uint32_t cannon = 0; cannon < 3; ++cannon)
        {
            gtasa::timing::HoseClock clock;
            const float step = 50.0f / static_cast<float>(fps);
            int next = 0, pushes = 0;
            for (uint32_t i = 0; i < static_cast<uint32_t>(fps) * 20u; ++i)
            {
                const uint32_t counter = 0xFFFFFF00u + i; // over the end of the counter too
                const gtasa::timing::HoseClock::Frame f = clock.frame(counter, cannon, step);
                next += f.next ? 1 : 0;
                // as the game asks: the low half of the argument, with its sign
                pushes += ((counter + static_cast<uint32_t>(static_cast<int16_t>(f.cannon))) & 3u) == 0u ? 1 : 0;
            }
            const int rate = std::min(fps, 30);
            expect(std::abs(next - rate * 20) <= 2, "a hose takes 30 points a second", fps);
            expect(std::abs(pushes - rate * 5) <= 2, "a hose pushes 7.5 times a second", fps);
        }

    // a dumper's bed, a blade, a fork: as many units a second at every rate, and the game's own sum gives the units asked for
    for (const int fps : {31, 60, 90, 120, 144, 165, 240, 360, 500})
        for (const double rate : {10.0, 20.0})
            for (const int stick : {11, 64, 100, 128})
            {
                const float step = 50.0f / static_cast<float>(fps);
                gtasa::timing::WholeSteps steps;
                int sum = 0;
                bool same = true;
                for (int f = 0; f < fps * 10; ++f)
                {
                    const int units = steps.next(rate, stick, step);
                    const int asked = gtasa::timing::stickForUnits(rate, units, step);
                    same = same && static_cast<int>(static_cast<float>(rate) * static_cast<float>(asked) * step / 128.0f) == units;
                    sum += units;
                }
                expect(same, "the game's sum gives the bed's units", fps);
                expect(std::fabs(sum - rate * stick / 128.0 * 500.0) <= 1.5, "the bed's units in 10 s", fps);
            }

    for (const int fps : {20, 25, 30, 33, 40, 50, 60, 90, 100, 120, 144, 165, 240, 480, 1000})
    {
        const double fraction = fps <= 30 ? 1.0 : 30.0 / fps;
        Ps2FrameTick tick;
        int due = 0, last = 0, longest = 0;
        for (int f = 0; f < fps * 60; ++f)
        {
            const bool d = tick.due(static_cast<uint32_t>(f), fraction);
            expect(tick.due(static_cast<uint32_t>(f), fraction) == d, "every vehicle of a frame gets one answer", fps);
            if (d)
            {
                longest = std::max(longest, f - last);
                last = f;
                ++due;
            }
        }
        expect(std::abs(due / 60.0 - std::min(fps, 30)) < 0.05, "due 30 times a second, in every frame below that", fps);
        expect(longest <= std::ceil(std::max(1.0, fps / 30.0)) + 1, "evenly spread", fps);

        // ten runs after a gear change: never sooner than the sound interface needs to report the new sound (about 0.1 s)
        Ps2FrameTick gear;
        int runs = 0, frame = 0;
        while (runs < 10)
            runs += gear.due(static_cast<uint32_t>(frame++), fraction) ? 1 : 0;
        expect(1000.0 * frame / fps > 280.0, "the wait after a gear change is the PS2's third of a second", fps);
    }
    namespace scripts = gtasa::timing::scripts;
    for (const int fps : {30, 60, 120, 144, 240})
    {
        const float r = 30.0f / fps;
        double fuel = 360000.0, keep = 1.0, way = 1.0;
        for (int f = 0; f < fps; ++f)
        {
            fuel -= scripts::perFrame(scripts::kRate, 45.0f, r);
            keep *= scripts::perFrame(scripts::kKeep, 0.9f, r);
            way -= way * scripts::perFrame(scripts::kEase, 0.2f, r);
        }
        expect(std::abs(fuel - (360000.0 - 45.0 * 30)) < 0.1, "Supply Lines: 1350 of fuel a second", fps);
        expect(std::abs(keep - std::pow(0.9, 30)) < 1e-4, "a damped value after a second", fps);
        expect(std::abs(way - std::pow(0.8, 30)) < 1e-4, "an eased value after a second", fps);
    }
    // a counter of milliseconds that is put back to 0 when it is over a limit: as often as at 30 fps. Interdiction's two and Fender Ketchup's meter
    for (const int fps : {60, 90, 120, 142, 144, 240, 500})
    {
        const float r = 30.0f / fps;
        int health = 0, counter = 0, fear = 0, a = 5000, b = 0, start = 0;
        bool touch = false;
        gtasa::timing::Ps2FrameTick tick;
        for (int f = 1; f <= fps * 60; ++f)
        {
            const int now = static_cast<int>(1000.0 * f / fps), ms = now - static_cast<int>(1000.0 * (f - 1) / fps);
            if ((a += ms) > 50)
                a = scripts::periodRest(a, 67), ++health;
            if ((b += ms) > 100)
                b = scripts::periodRest(b, 133), ++counter;
            const bool due = tick.due(static_cast<uint32_t>(f), r); // in every frame, as sa_timing_scripts.cpp allScripts
            if (!touch)
                start = now, touch = due;
            if (touch && now - start > 50 && due)
                ++fear, touch = false;
        }
        expect(std::abs(health - 900) <= 9, "Interdiction: the helicopter loses health 15 times a second", fps);
        expect(std::abs(counter - 450) <= 5, "Interdiction: the counter moves 7.5 times a second", fps);
        expect(std::abs(fear - 600) <= 6, "Fender Ketchup: ten steps of the fear meter a second", fps);
    }
    // a script's clock: ten seconds of frames, each a little uneven, cut to whole milliseconds by the game
    for (const int fps : {60, 120, 144, 240, 500})
    {
        gtasa::timing::LostMs lost;
        double exact = 0.0;
        int64_t cut = 0, clock = 0;
        for (int f = 0; f < fps * 10; ++f)
        {
            const double ms = 1000.0 / fps * (f % 2 ? 1.02 : 0.98);
            const int32_t whole = static_cast<int32_t>(ms);
            exact += ms;
            cut += whole;
            const int32_t more = lost.owed(static_cast<uint32_t>(f), ms, whole);
            clock += whole + more;
            expect(lost.owed(static_cast<uint32_t>(f), ms, whole) == more, "one answer a frame", fps);
        }
        expect(cut < exact - 100.0, "the game's own clock falls behind", fps);
        expect(std::abs(clock - exact) <= 1.0, "a script's clock keeps up with the time", fps);
    }
    // the game's other counters: their share of a lost millisecond, only when they moved by the frame's time
    using gtasa::timing::LostMs;
    expect(LostMs::share(100.0, 106.0, 6, 1) == 1.0 && LostMs::share(106.0, 100.0, 6, 1) == -1.0, "a counter gets the lost millisecond", 144);
    expect(std::abs(LostMs::share(100.0, 101.2, 6, 1) - 0.2) < 1e-9, "a slower counter gets its part", 144);
    expect(LostMs::share(4999.0, 0.0, 6, 1) == 0.0 && LostMs::share(0.0, 60000.0, 6, 1) == 0.0 && LostMs::share(50.0, 50.0, 6, 1) == 0.0,
           "a counter that was set or rests gets nothing", 144);
    expect(LostMs::wholeShare(100, 106, 6, 1) == 1 && LostMs::wholeShare(106, 100, 6, 1) == -1 && LostMs::wholeShare(100, 112, 6, 1, 2) == 2 &&
               LostMs::wholeShare(100, 107, 6, 1) == 0 && LostMs::wholeShare(900, 0, 6, 1) == 0,
           "a whole counter gets the lost millisecond", 144);
    expect(LostMs::wholeShare(7, 1, 6, 1) == 0 && LostMs::wholeShare(8, 2, 6, 1) == -1 && LostMs::wholeShare(6, 0, 6, 1) == 0, "the end of a countdown is the game's", 144);
    expect(LostMs::wholeShare(994, 1000, 6, 1, 1, 1001) == 0 && LostMs::wholeShare(995, 1001, 6, 1, 1, 1001) == 1, "no step over what the game waits for", 144);
    for (const int fps : {45, 60, 120, 144, 240, 400})
        for (const double part : {1.5, 0.5, 0.3})
        {
            LostMs lost;
            const double parts[2] = {part, 9.0}, ms = 1000.0 / fps;
            int64_t sum = 0;
            for (int f = 0; f < fps * 10; ++f)
            {
                const int32_t moved = static_cast<int32_t>(static_cast<int32_t>(ms) * part + 1e-6);
                sum += moved + lost.partOwed(static_cast<uint32_t>(f), 50, 50 + moved, static_cast<int32_t>(ms), ms, parts, 2, true);
            }
            expect(std::abs(sum - 10000.0 * part) <= 1.5, "a counter of a part of the time keeps up", fps);
        }
    // the exercise bike: every frame while it waits for the first frame of the pedalling, 30 a second otherwise; the others never
    int bikes = 0;
    for (const scripts::Program &p : scripts::kPrograms)
        for (int stage = 0; stage <= 6; ++stage)
            bikes += scripts::everyFrame(p, stage) ? (p.program == 0x73C1C647u && stage == 4 ? 1 : 100) : 0;
    expect(bikes == 1, "the exercise bike looks at every frame while CJ starts to pedal", 144);
    expect(scripts::perFrame(scripts::kRate, 45.0f, 1.0f) == 45.0f && scripts::perFrame(scripts::kKeep, 0.9f, 1.0f) == 0.9f,
           "the script's own constants", 30);
    namespace rhythm = gtasa::timing::rhythm;
    for (const int fps : {30, 60, 120, 144, 240})
    {
        const float r = 30.0f / fps;
        // the middle of the window: one frame of age less half a frame until the button is seen, plus the shift: the same everywhere
        const double frame = 1000.0 / fps, middle = frame / 2 + rhythm::beatShiftMs(r);
        expect(std::abs(middle - 1000.0 / 60) <= 0.51, "a beat is judged around the same moment", fps);

        // a song with a beat every 400 ms; the driver is 6 ms late with counting a block of 299 ms; a pause of 3 s; the next song
        {
            rhythm::SteadyBeats steady;
            int wrong = 0, late = 0, mended = 0;
            for (int f = 0; f < fps * 20; ++f)
            {
                const bool second = f >= fps * 12;
                const int64_t ns = static_cast<int64_t>(f * frame * 1e6) + (f >= fps * 6 ? 3000000000ll : 0) + (second ? 500000000ll : 0);
                const int place = static_cast<int>((second ? f - fps * 12 : f) * frame), into = place % 299;
                const int told = into < 6 && place >= 299 ? place - 299 : place;
                late += told != place ? 1 : 0;
                int32_t raw[40], index = told / 400 + 1;
                for (int i = 0; i < 20; ++i)
                {
                    const int beat = index + i - 10;
                    raw[i * 2 + 1] = beat < 0 ? 0 : 9 + beat % 7;
                    raw[i * 2] = beat < 0 ? 0 : beat * 400 - told == 0 ? 1 : beat * 400 - told;
                }
                mended += steady.mend(raw, index, ns) ? 1 : 0;
                wrong += index != place / 400 + 1 && place % 400 != 0 ? 1 : 0;
                for (int i = 0; i < 20; ++i)
                    wrong += raw[i * 2 + 1] && std::abs(raw[i * 2] - ((index + i - 10) * 400 - place)) > 1 ? 1 : 0;
            }
            expect(late > 0 && mended == late && wrong == 0, "an answer that is a block of the song back is put right, nothing else is touched", fps);
        }

        rhythm::FlashFade fade;
        int light = 255, frames = 0;
        while (light > 0 && frames < 10000)
            light -= fade.step(255, r), ++frames;
        expect(std::abs(frames * frame - 1000.0 / 3) <= 34.0, "the hit flash fades in a third of a second", fps);

        // the hydraulics' counter from 60: the game takes one off in every frame; one hiss
        Ps2FrameTick tick;
        uint32_t count = 60;
        int hiss = 0, sunk = 0;
        for (int f = 0; f < fps * 4; ++f)
        {
            const bool due = tick.due(static_cast<uint32_t>(f), r);
            const uint32_t given = rhythm::HeldCounter::before(count, due);
            uint32_t now = given;
            if (now > 0 && now <= 60)
            {
                --now;
                hiss += now == 0 ? 1 : 0;
            }
            count = rhythm::HeldCounter::after(count, given, now, due);
            if (count == 0 && !sunk)
                sunk = f + 1;
        }
        expect(hiss == 1 && std::abs(sunk * frame - 2000.0) < 50.0, "a raised car sinks back after two seconds, with one hiss", fps);

        // two keys, 20 ms apart, for a diagonal; a half that is held counts after a PS2 frame
        rhythm::HalfPress keys, half;
        bool early = false;
        double counted = -1.0;
        for (int f = 1; f * frame < 20.0; ++f)
            early |= !keys.hides(13, 11, static_cast<float>(frame));
        expect(!early && !keys.hides(11, 11, static_cast<float>(frame)), "the first key of a diagonal is not judged", fps);
        for (int f = 1; f < fps && counted < 0.0; ++f)
            if (!half.hides(13, 11, static_cast<float>(frame)))
                counted = f * frame;
        expect(counted >= 33.0 && counted < 70.0, "a half that stays is judged", fps);
    }
    // A recruit hint names the two gang actions, while other D-pad hints keep their own meaning.
    {
        using namespace gtasa::gang;
        expect(isGangPrompt("Hold ~j~ to target a gang member and press ~u~ or ~d~ to recruit him to your group.") &&
                   isGangPrompt("GANG: wait here ~d~") && !isGangPrompt("Press ~u~ to change radio station"),
               "gang help is scoped to gang commands", 30);
        expect(promptAction('u') && std::string_view(promptAction('u')) == "group_forward" &&
                   promptAction('D') && std::string_view(promptAction('D')) == "group_back" && !promptAction('j'),
               "gang help names the corresponding bound actions", 30);
    }
    // [sa] GANGKEYS: a gang command's button let go after 0.4 s is a tap, held for 1.2 s it disbands once, at every frame rate
    for (const int fps : {30, 60, 120, 144, 240})
        for (const double held : {0.004, 0.4, 1.2, 12.0})
        {
            Ps2FrameTick tick;
            uint32_t count = 0;
            int disbanded = 0, frames = std::max(1, static_cast<int>(held * fps));
            double at = 0.0;
            for (int f = 0; f < frames; ++f)
            {
                const bool due = tick.due(static_cast<uint32_t>(f), 30.0 / fps);
                const uint32_t given = gtasa::gang::givenCount(count, due), now = (given + 1u) & 0xFFu; // the game's own step, a byte
                if (now == gtasa::gang::kDisbandAt)
                    ++disbanded, at = static_cast<double>(f + 1) / fps;
                count = gtasa::gang::keptCount(count, given, now, due);
            }
            const bool tap = count >= 1u && count < gtasa::gang::kDisbandAt;
            expect(held < 1.0 ? tap && !disbanded : !tap && disbanded == 1 && std::abs(at - 1.0) < 0.05, "a gang command's tap and hold", fps);
        }
    {
        using gtasa::hudscript::cornersCovered;
        const float quarter[4][4] = {{0, 0, 320, 224}, {640, 0, 320, 224}, {640, 448, 320, 224}, {0, 448, 320, 224}}, whole[4] = {0, 0, 640, 448}, badge[4] = {200, 90, 456, 218};
        int all = 0;
        for (const auto &q : quarter)
            all |= cornersCovered(q);
        expect(all == 15 && cornersCovered(quarter[1]) == 2 && cornersCovered(whole) == 15 && cornersCovered(badge) == 0, "the pictures that cover the PS2's screen", 30);
        expect(rhythm::arrowOfButton(1) == 14 && rhythm::arrowOfButton(2) == 9 && rhythm::arrowOfButton(3) == 13 && rhythm::arrowOfButton(4) == 10 &&
                   rhythm::arrowOfButton(0) == 0 && rhythm::arrowOfButton(11) == 11,
               "a dance step's button as an arrow", 30);
    }
    for (const int polls : {30, 60, 144, 500}) // the same flick (60 counts right and up in 60 ms), read at different rates
    {
        rhythm::Flick f;
        const int64_t gap = 1000000000 / polls, t0 = 1000000000;
        const int n = polls * 60 / 1000 + 1;
        for (int i = 0; i < n; ++i)
            f.move(60.0f / static_cast<float>(n), -60.0f / static_cast<float>(n), 60.0f, t0 + i * gap);
        const int way = rhythm::direction(static_cast<int>(f.x * 128.0f), static_cast<int>(f.y * 128.0f));
        f.move(-20.0f, 20.0f, 60.0f, t0 + n * gap); // the hand goes back at once
        const bool noPush = f.x == 0.0f && f.y == 0.0f;
        f.move(-60.0f, 0.0f, 60.0f, t0 + n * gap + 200000000); // after a rest: a push to the left
        const int left = rhythm::direction(static_cast<int>(f.x * 128.0f), static_cast<int>(f.y * 128.0f));
        f.move(0.0f, 0.0f, 60.0f, t0 + n * gap + 300000000);
        expect(way == 11 && noPush && left == 9 && f.x == 0.0f, "a flick of the mouse or a finger is a push of the stick", polls);
    }
    expect(rhythm::beatShiftMs(1.0f) == 0 && rhythm::beatShiftMs(1.4f) == 0 && rhythm::shiftedBeat(-7, 14, 0) == -7, "the game's own beat times at 30 fps", 30);
    namespace places = gtasa::timing::scripts;
    expect(places::pullsEveryPass(0x91AF1435u, 11299) && places::pullsEveryPass(0x6AA92875u, 19949) && !places::pullsEveryPass(0x6AA92875u, 21232) &&
               !places::pullsEveryPass(0x12345678u, 19949),
           "a push repeated in every pass is scaled, a single kick is not", 60);
    for (const uint32_t ms : {33u, 17u, 7u, 2u}) // STEAL4: the pushes of its 0.3 s are worth ten whole ones, the first of them at once
    {
        float sum = 0.0f;
        uint32_t last = 0u;
        for (uint32_t now = 50000u; now < 50300u; last = now, now += ms)
            sum += places::firstOfWindow(places::kPushWindow, now, last) ? 1.0f : ms * 0.03f;
        expect(sum > 9.6f && sum < 10.1f, "STEAL4's pushes of 0.3 s are worth ten whole ones", 1000 / static_cast<int>(ms));
    }
    expect(!places::firstOfWindow(0x6AA92875u, 50000u, 0u), "a push that goes on has no whole first one", 120);
    expect(rhythm::forgivingHopMs(43) == 35 && rhythm::forgivingHopMs(-62) == -50 &&
               rhythm::forgivingHopMs(120) == 100 && rhythm::forgivingHopMs(0) == 0 &&
               rhythm::forgivingHopMs(200) == 200 && rhythm::forgivingHopMs(-300) == -300,
           "forgiving lowrider timing widens bands without changing distant beats or the zero sentinel", 60);
    expect(rhythm::widenedHopBand(42, 34) && rhythm::widenedHopBand(-119, -99) &&
               rhythm::widenedHopBand(35, 28) && !rhythm::widenedHopBand(43, 35) && !rhythm::widenedHopBand(150, 130),
           "only a newly reachable scoring band counts as assistance", 60);
    expect(rhythm::shiftedBeat(0, 0, 9) == 0 && rhythm::shiftedBeat(-9, 14, 9) == 1 && rhythm::shiftedBeat(100, 14, 9) == 109, "no beat stays none, a beat never becomes none", 60);
    expect(rhythm::HeldCounter::after(500, 500, 60, false) == 60 && rhythm::HeldCounter::after(0, 0, 20, false) == 20 &&
               rhythm::HeldCounter::after(0, 0, 60, false) == 60 && rhythm::HeldCounter::before(1, true) == 1,
           "the horn and the stick set the counter in any frame", 120);
    {
        const int codes[8][3] = {{0, -128, 13}, {90, -90, 11}, {128, 0, 10}, {90, 90, 16}, {0, 128, 14}, {-90, 90, 12}, {-128, 0, 9}, {-90, -90, 15}};
        bool same = rhythm::direction(40, -40) == 0;
        for (const auto &c : codes)
            same &= rhythm::direction(c[0], c[1]) == c[2];
        expect(same, "the eight directions of the stick", 30);
    }
    std::printf(g_failed ? "%d failed\n" : "engine tick: all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
