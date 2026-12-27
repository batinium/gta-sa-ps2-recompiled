// core::net's thread between the pictures (serveBetweenPictures, src/core/net/play.cpp) beside everything else that uses the session: the
// game thread's frame, the main thread's keepAlive() and the page's status(). Built with the thread sanitizer where the compiler has it
// (tools/net_check.py), so that a use of the session without the lock is a failure, and checks that a Ping is answered between two pictures.
#include "core/net/play.h"
#include "core/net/multiplayer_page.h"
#include "runtime/ps2_control.h"
#include "platform/share.h"
#include "settings/settings.h"
#include "ui/gametext.h"
#include "util/clock.h"
#include "util/https.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <thread>

namespace core::host::net // a game that is always there and has nothing of its own
{
    bool available(std::string &) { return true; } // dup-ok: a stand-in for the host functions every game defines once, for a test without a game
    bool playerHere() { return true; }
    bool missionRuns() { return false; }
    bool storyAway() { return false; }
    bool settling() { return false; } // dup-ok: a stand-in for the host functions every game defines once, for a test without a game
    uint32_t modSum() { return 0; }
    void started(bool) {}
    void say(const std::string &, float) {}
    void chime() {} // dup-ok: a stand-in for the host functions every game defines once, for a test without a game
    void ask(Question) {}
    void askGone() {}
    bool askUp() { return false; }
    void greet(sa_net::Session &, int) {} // dup-ok: a stand-in for the host functions every game defines once, for a test without a game
    void standing(sa_net::Session &, double, bool) {}
    void personSeen(int, float &away, bool &riding) { away = -1.0f, riding = false; }
    uint8_t rules() { return 0; }
    bool command(const std::string &, const std::string &, ps2control::Reply) { return false; } // dup-ok: a stand-in for the host functions every game defines once, for a test without a game
    const char *commandHelp() { return ""; }
}

// what play.cpp uses of the rest of the program, none of it here: no window, no settings file, no meeting point
void ps2control::addCommand(const std::string &, CommandHandler) {}
bool ps2control::hiddenMode() { return true; }
void ui::mppage::showMultiplayer(bool) {}
bool ui::mppage::multiplayerShown() { return false; }
std::string ui::gametext::trs(const std::string &english) { return english; }
std::string ui::gametext::trf(const char *pattern, std::initializer_list<std::string>) { return pattern; }
bool platform::shareIsSheet() { return false; }
std::string settings::state(const std::string &) { return std::string(); }
void settings::setState(const std::vector<std::pair<std::string, std::string>> &) {}
sa_https::Response sa_https::perform(const Request &, const std::atomic<bool> *) { return Response(); }
bool sa_https::splitUrl(const std::string &, bool, std::string &, std::string &, std::string &, std::string &) { return false; }
void sa_https::wipe(std::string &s) { s.clear(); }

int main()
{
    using namespace std::chrono_literals;
    int failed = 0;
    const auto check = [&](bool good, const char *what) { std::printf("  %s %s\n", good ? "ok  " : "FAIL", what), failed += !good; };
    core::net::serveBetweenPictures();
    core::net::start("test");
    check(core::net::hostGame(4, "").empty(), "a game is hosted");
    core::net::Shared &shared = core::net::shared();
    uint16_t port = 0;
    {
        std::lock_guard<std::mutex> lock(shared.mutex);
        port = shared.session->port();
    }
    std::atomic<bool> over{false};
    std::atomic<int> seen{0};
    std::thread game([&] { // a slow game: a picture every 50 ms
        while (!over)
        {
            {
                std::lock_guard<std::mutex> lock(shared.mutex);
                const double now = sa_clock::nowMsF();
                shared.lastLoop = shared.lastFrame = now;
                if (shared.session)
                {
                    sa_net::PlayerState me, other;
                    me.health = 100.0f, me.pos[0] = static_cast<float>(now / 1000.0);
                    shared.session->poll(now, &me), shared.lastMe = me, shared.lastMeGood = true;
                    seen += shared.session->remote(1, now, other);
                    sa_net::ModEvent e;
                    while (shared.session->takeEvent(e))
                        ;
                    for (const auto &v : shared.session->asking()) // the host's yes
                        shared.session->decide(v.who, true);
                    core::net::served(now);
                }
            }
            core::net::takeNews();
            std::this_thread::sleep_for(50ms);
        }
    });
    std::thread page([&] {
        while (!over)
            core::net::status(), std::this_thread::sleep_for(3ms);
    });
    double ping = -1;
    std::thread friends([&] {
        sa_net::Session guest(shared.gameVersion, sa_net::kSanAndreas);
        std::string why;
        if (!guest.join({0x7F000001, port}, "", why))
            return static_cast<void>(std::printf("       %s\n", why.c_str()));
        while (!over)
        {
            sa_net::PlayerState me;
            me.health = 100.0f;
            guest.poll(sa_clock::nowMsF(), &me);
            std::this_thread::sleep_for(1ms);
        }
        ping = guest.pingMs();
        guest.leave();
    });
    for (int k = 0; k < 400; ++k)
        core::net::keepAlive(), std::this_thread::sleep_for(16ms);
    over = true;
    game.join(), page.join(), friends.join();
    std::printf("       a game of 20 pictures a second answers a Ping within %.1f ms\n", ping);
    check(seen > 20, "the guest is seen");
    check(ping >= 0 && ping < 25.0, "answered between the pictures");
    core::net::shutdown(); // and straight out, as the game does: the thread may be waiting for the lock
    return failed != 0;
}
