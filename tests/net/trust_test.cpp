// What Bully's host believes of a friend in a mission together (games/bully/net_trust.h), without the game: tools/net_world_check.py.
// Honest players on a bad line first (nothing may be left out), then changed ones.
#include "../../games/bully/net_trust.h"

#include <cstdio>
#include <deque>
#include <functional>
#include <random>
#include <string>

using namespace bully::nettrust;

namespace
{
    int g_failed = 0;
    void check(bool ok, const std::string &what)
    {
        g_failed += !ok;
        std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    }
    constexpr float kFar = 1e9f;

    // How the host sees somebody who moves along `where` (seconds -> place): told 30 times a second, `delay` ms late, up to `jitter` more, `loss` % never
    struct Line
    {
        double delay, jitter;
        int loss;
    };
    void hostWatches(Friend &f, const Line &l, double seconds, Moves how, const std::function<Place(double)> &where, const std::function<void(double)> &each, double cutFrom = 1e9)
    {
        std::mt19937 r(7);
        double lastSent = -1.0, heard = 0.0;
        Place shown = where(0.0);
        std::deque<std::pair<double, double>> way; // comes at, was sent at
        for (double now = 0.0; now < seconds * 1000.0; now += 16.7)
        {
            if (static_cast<int>(now / 33.4) != static_cast<int>((now - 16.7) / 33.4) && !(now > cutFrom && now < cutFrom + 3000.0) && static_cast<int>(r() % 100) >= l.loss)
                way.push_back({now + l.delay + r() % static_cast<unsigned>(l.jitter + 1), now});
            for (auto i = way.begin(); i != way.end();)
                if (i->first <= now)
                {
                    heard = now;
                    if (i->second > lastSent)
                        lastSent = i->second, shown = where(lastSent / 1000.0);
                    i = way.erase(i);
                }
                else
                    ++i;
            f.seen(now, shown, how, kFar, now - heard);
            if (each)
                each(now);
        }
    }
    const Line kLines[] = {{5, 2, 0}, {150, 40, 5}, {250, 100, 20}};
    std::string onLine(const Line &l) { return std::to_string(int(l.delay)) + "/" + std::to_string(int(l.jitter)) + " ms, " + std::to_string(l.loss) + " % lost: "; }

    void honestLosesNothing()
    {
        for (const Line &l : kLines)
        {
            struct
            {
                const char *what;
                Moves how;
                float speed;
            } const ways[] = {{"sprints", Moves::Foot, 8.0f}, {"skateboard", Moves::Board, 13.0f}, {"bicycle downhill", Moves::Rides, 20.0f}, {"car", Moves::Rides, 32.0f}};
            for (const auto &w : ways)
            {
                Friend f;
                int off = 0, missed = 0, thrown = 0;
                const auto at = [&](double s) { return Place{static_cast<float>(s) * w.speed, 3.0f * std::sin(static_cast<float>(s)), 1.0f, 0}; };
                hostWatches(f, l, 60.0, w.how, at, [&](double now) {
                    off += !f.counts(now);
                    // he strikes somebody 1.5 m in front of him; the word comes as fast as the line can, his places behind it
                    if (now > 1000.0 && static_cast<int>(now) % 500 < 17)
                    {
                        Place who = at((now - l.delay) / 1000.0);
                        who.x += 1.5f, who.area = kAnywhere;
                        missed += !f.near(now, who, limitOf(Kind::Bare, w.how == Moves::Rides).reach);
                        who.x += 45.0f;
                        thrown += !f.near(now, who, limitOf(Kind::Shot, w.how == Moves::Rides).reach);
                    }
                });
                check(off == 0 && f.jumps() == 0, onLine(l) + w.what + ": every place counts");
                check(missed == 0 && thrown == 0, onLine(l) + w.what + ": no strike and no shot is left out");
            }
            // deeds: he sprays or picks for two seconds and runs on; the word goes at once. An alarm: he runs on at once, his game says it up to a second later
            {
                Friend f;
                int wall = 0, alarm = 0;
                const auto at = [](double s) { return Place{static_cast<float>(std::max(0.0, std::fmod(s, 6.0) - 4.0) * 8.0 + std::floor(s / 6.0) * 16.0), 0.0f, 1.0f, 0}; };
                hostWatches(f, l, 60.0, Moves::Foot, at, [&](double now) {
                    const double sent = (now - l.delay) / 1000.0, since = std::fmod(sent, 6.0) - 4.0; // since he let go
                    if (sent < 4.0 || since < 0.0)
                        return;
                    const Place thing{static_cast<float>(std::floor(sent / 6.0) * 16.0 + 1.0), 0.8f, 2.5f, kAnywhere};
                    wall += since < 0.3 && !f.near(now, thing, kDeedReach);
                    alarm += since < 1.0 && !f.near(now, thing, kDeedReach);
                });
                check(wall == 0 && alarm == 0, onLine(l) + "walls, locks and alarms: no deed is left out");
            }
            // the line is dead for three seconds while he runs on, and while he rides on
            for (const Moves how : {Moves::Foot, Moves::Rides})
            {
                Friend f;
                int off = 0;
                const float speed = how == Moves::Foot ? 8.0f : 25.0f;
                hostWatches(f, l, 30.0, how, [&](double s) { return Place{static_cast<float>(s) * speed, 0.0f, 0.0f, 0}; }, [&](double now) { off += !f.counts(now); }, 10000.0);
                check(off == 0, onLine(l) + "the line dead for three seconds, " + std::to_string(int(speed)) + " m/s: his place counts all the time");
            }
        }
        Friend f;
        for (double now = 0; now < 5000; now += 16.7)
            f.seen(now, {static_cast<float>(now) * 0.008f, 0, 0, 0}, Moves::Foot, kFar);
        f.seen(7900.0, {40.0f, 0, 0, 0}, Moves::Foot, kFar, 2900.0);
        f.seen(7950.0, {40.0f, 0, 0, 0}, Moves::Foot, kFar); // his first word after three seconds is no place
        f.seen(8000.0, {64.0f, 0, 0, 0}, Moves::Foot, kFar);
        check(f.counts(8000.0), "three seconds without a word, 24 m on: walked");

        // through a door, alone: soon; beside the host: at once
        f.seen(8016.0, {-600.0f, -300.0f, 5.0f, 2}, Moves::Foot, kFar);
        check(!f.counts(8016.0), "a door: not at once");
        for (double now = 8033.0; now < 8800.0; now += 16.7)
            f.seen(now, {-600.0f, -300.0f, 5.0f, 2}, Moves::Foot, kFar);
        check(f.counts(8750.0), "a door: after 0.7 s");
        f.seen(9000.0, {500.0f, 100.0f, 5.0f, 0}, Moves::Foot, 1.0f);
        check(f.counts(9000.0), "brought beside the host: at once");
        // the camera: he faces the person, more or less
        const Place me{0, 0, 0, 0, 0.0f};
        check(looksAt(me, {0.0f, 20.0f, 0}) && looksAt(me, {15.0f, 5.0f, 0}) && looksAt(me, {-15.0f, 5.0f, 0}), "a picture ahead and to either side");
        check(looksAt({0, 0, 0, 0, -1.5708f}, {20.0f, 0.0f, 0}), "facing east (heading -90 degrees)");
        Bucket b;
        int landed = 0;
        for (int i = 0; i < 32; ++i)
            landed += b.take(100.0, limitOf(Kind::Bang, false).burst, limitOf(Kind::Bang, false).aSecond);
        check(landed == 32, "one bang in a crowd of sixteen, two words for each");
        Bucket blows;
        landed = 0;
        for (int i = 0; i < 100; ++i)
            landed += blows.take(i * 200.0, limitOf(Kind::Bare, false).burst, limitOf(Kind::Bare, false).aSecond);
        check(landed == 100, "five blows a second, twenty seconds long");
    }
    void cheatsAreLeftOut()
    {
        Friend f;
        const Place there{300.0f, 0.0f, 0.0f, 0};
        double now = 0.0;
        const auto stand = [&](const Place &p, double ms) {
            for (const double end = now + ms; now < end; now += 16.7)
                f.seen(now, p, Moves::Foot, kFar);
        };
        stand({0, 0, 0, 0}, 5000.0);
        check(!f.near(now, there, limitOf(Kind::Shot, false).reach), "a hit from 300 m is left out");
        check(!f.near(now, {40.0f, 0, 0, 0}, kDeedReach) && !f.near(now, {40.0f, 0, 0, 0}, kHoseReach), "a wall and a fire 40 m away are left out");
        stand(there, 200.0);
        check(!f.counts(now) && !f.near(now, there, 10.0f), "he says he is there: neither place nor hit counts");
        stand({0, 0, 0, 0}, 200.0), stand(there, 2000.0);
        check(!f.counts(now), "to and fro: still not");
        stand(there, 1000.0);
        check(f.counts(now), "stays there: it counts (nothing more can be known)");
        int counted = 0, frames = 0;
        for (int i = 0; i < 600; ++i, now += 16.7) // 60 m/s in small steps
        {
            f.seen(now, {300.0f + static_cast<float>(i), 0, 0, 0}, Moves::Foot, kFar);
            counted += f.counts(now), ++frames;
        }
        check(counted < frames / 4, "60 m/s on foot does not count (" + std::to_string(counted) + " of " + std::to_string(frames) + " frames)");
        f.seen(now += 16.7, {0, 0, 0, 0}, Moves::Foot, kFar);
        check(!looksAt({0, 0, 0, 0, 0.0f}, {0.0f, -20.0f, 0}), "a picture of who stands behind him");
        Bucket b;
        int landed = 0;
        for (int i = 0; i < 160; ++i) // as fast as the old gate let them through
            landed += b.take(i * 62.5, limitOf(Kind::Bare, false).burst, limitOf(Kind::Bare, false).aSecond);
        check(landed <= 90, "16 blows a second for ten seconds: " + std::to_string(landed) + " land, not 160");
    }
}

int main()
{
    honestLosesNothing(), cheatsAreLeftOut();
    std::printf(g_failed ? "trust: %d FAILED\n" : "trust: all passed\n", g_failed);
    return g_failed != 0;
}
