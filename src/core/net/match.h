// [bully] A race or a fight between players, for a game without mod scripts: who takes part, the invitation, the countdown, who passed which
// checkpoint, points, the order and the end. The rules are the Lua files of src/core/net/rules, the same San Andreas' races and fights run
// (examples/mods/multiplayer-race); this runs them on Lua 5.4 (third_party/lua) and hands their messages to the session as numbers.
//
// The game does the world: it looks at view() once a frame and brings its player to the start (then inPlace()), counts down, says when a
// checkpoint was reached (passed()) or its player went down (down()), and brings him back. Every game measures its own player only and nobody is
// the referee, so a match goes on when its maker leaves. Players are 1..8 here, 0..7 in the session. One thread. tests/net/match_test.cpp plays
// whole matches without a game. San Andreas does not build this file.
#pragma once

#include "net/protocol.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

struct lua_State;

namespace core::net
{
    class Match
    {
    public:
        static constexpr uint32_t kChannels = 2; // the numbers of its messages: firstEvent, firstEvent + 1

        struct Host
        {
            uint32_t firstEvent = 0;
            std::function<int64_t()> ms;                      // the game's clock
            std::function<int()> own;                         // this player, 1..8; 0: not connected
            std::function<std::string(int)> name;             // of player 1..8; "": nobody there
            std::function<bool(int, float &, float &)> place; // where player 1..8 is, for the order between checkpoints
            std::function<bool(const sa_net::ModEvent &)> send;
            std::function<std::string(const std::string &)> text; // an English text of the rules in the player's language
            std::function<void(const std::string &)> say;     // a short notice, in the player's language
            std::function<bool()> busy;                       // this player cannot be asked now (a mission, a class)
        };
        struct Vehicle
        {
            int model;
            const char *name;
        };
        struct Point
        {
            float x = 0.0f, y = 0.0f, z = 0.0f;
        };
        struct Course
        {
            int code = 0, laps = 1; // code: what the game knows it by, 0..999
            Point start;
            float heading = 0.0f; // degrees, 0 north, 90 west
            std::vector<Point> points; // the last one is the finish
        };
        enum class Phase { Free, Asking, Asked, Joined, Placing, Ready, Countdown, Playing, Over };
        struct Person
        {
            int id = 0, slot = 0, passed = 0, kills = 0, deaths = 0;
            double time = -1.0; // ms: finished
            bool ready = false, waiting = false; // waiting: has not answered
            std::string name, out;               // out: why not in it any more
        };
        struct View
        {
            Phase phase = Phase::Free;
            bool race = false, mine = false; // mine: this player made it
            bool over = false;               // nobody plays any more
            bool bound = false;              // this player has finished, others still race
            bool draw = false;
            int owner = 0, me = 0, id = 0;
            int64_t now = 0, goAt = -1, left = 0, lastCall = -1; // ms. left: to answer; lastCall: until the last ones are out
            Point place; // this player's place at the start of a race; the middle of a fight
            float heading = 0.0f;
            // a race
            int code = 0, laps = 1, vehicle = 0, total = 0;
            float length = 0.0f;
            bool hasNext = false, hasBehind = false, hasAfter = false;
            Point next, behind, after;
            // a fight
            int goal = 0, rounds = 0, arms = 0;
            std::vector<Person> people; // the best first
            const Person *own() const
            {
                for (const Person &p : people)
                    if (p.id == me)
                        return &p;
                return nullptr;
            }
        };

        // `fixed`: a course that is always driven with one vehicle (code, model); goals: the rounds to win; arms: how many kinds there are
        struct Setup
        {
            std::vector<Vehicle> vehicles; // the first one is the usual
            std::vector<std::pair<int, int>> fixed;
            float side = 1.0f, row = 2.5f; // metres at the start line
            std::vector<int> goals{3};
            std::vector<const char *> arms;
        };
        Match(Host host, const Setup &setup);
        ~Match();
        Match(const Match &) = delete;
        Match &operator=(const Match &) = delete;

        // the session
        void connected();
        void joined(); // somebody came
        void left(int player);
        void disconnected(int own); // the number this player had
        void receive(const sa_net::ModEvent &e); // any content: every value is checked
        void tick();

        // this player. "" or why not, in the player's language
        std::string race(const Course &c);
        std::string fight(int goal, int arms, const Point &middle);
        void answer(bool yes);
        void startNow();
        void giveUp(); // out of it; the maker who still asks: it is off for everybody
        void leave();  // the table goes away
        void inPlace();
        bool passed(); // the next checkpoint; true: that was the finish
        void down(int by); // 0: nobody
        void chooseVehicle(int model);

        const View &view(); // as it is now
        const std::string &error() const { return m_error; } // the last mistake in the rules, "" none (tests)

    private:
        struct Hooks;
        bool call(const char *function, int arguments, int results);
        void push(const char *function);
        Host m_host;
        lua_State *m_lua = nullptr;
        int64_t m_heard = 0; // while a message is taken: when it came. "Go" may have been said while this game stood in its menu
        int m_rules = 0; // the table of host.lua in the registry
        std::string m_error;
        View m_view;
    };

    struct RuleFile
    {
        const char *name; // "race"
        const char *text;
    };
    extern const RuleFile kRuleFiles[]; // made at build time (core.cmake recomp_core_net_rules); ends with a null name
}
