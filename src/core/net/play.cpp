// [bully] See play.h. Moved out of San Andreas' sa_net.cpp (2026-12-22); what it does there is unchanged, the game's own questions go through
// core::host::net. The page's calls and the control command only touch the session, under shared().mutex.
#include "core/net/play.h"

#include "core/net/multiplayer_page.h"
#include "net/finder.h"
#include "net/invite.h"
#include "net/meet_address.h"
#include "platform/platform.h"
#include "platform/share.h"
#include "settings/settings.h"
#include "ui/gametext.h"
#include "util/clock.h"
#include "util/env.h"
#include "util/sha256.h"
#include "util/str.h"
#include "util/strfmt.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <random>
#include <thread>
#include <utility>

namespace core::net
{
    namespace gamehost = ::core::host::net; // what the game answers (play.h)
    // dup-ok: the one multiplayer of the program, its entry point; the other functions of this name do other things
    Shared &shared()
    {
        static Shared &s = *new Shared; // never destroyed: the threads below may still take the lock while the program ends
        return s;
    }

    namespace
    {
        using sa_net::PlayerState;
        using sa_str::fmt;

        Shared &g = shared();
        std::mutex &g_mutex = g.mutex;
        std::unique_ptr<sa_net::Session> &g_session = g.session;
        sa_net::Limits g_limits;
        std::string g_game = "San Andreas"; // the invite's
        std::atomic<bool> g_keeping{false};
        std::atomic<bool> g_between{false}, g_betweenRuns{false};
        struct Planned // SA_NET_WAIT: what startWhenReady() starts; main thread
        {
            bool host = false;
            std::string where, code;
            int players = 0;
        };
        Planned g_planned;
        sa_net::Meet g_meet;           // g_mutex
        bool g_meetAsked = false;      // g_mutex: started from outside (SA_NET_JOIN=meet): the page opens when the game is found
        sa_net::Meeting g_meetEnd = sa_net::Meeting::Off; // g_mutex: NoWay when a guest's search ended like that
        std::atomic<bool> g_meetOn{false};
        std::string g_lookedUp; // g_mutex: the code of the guest's search
        const char *g_voteNote = ""; // with g_mutex
        double g_voteNoteUntil = 0;
        std::unique_ptr<sa_net::Finder> g_finder;
        sa_net::ReachCheck g_reach; // main thread, as the three below: the page's check, or the one for a guest who finds nobody
        sa_net::ReachResult g_noWay;
        double g_reachAt = 0;
        std::atomic<int> g_joins{0}; // counts the sessions a guest has begun
        double g_lastLook = 0; // when the page last asked for the games
        std::string g_code;    // the host's
        std::string g_hostName;     // a guest: whose game, "": not known
        sa_net::Address g_hostAt; // the host's: the one address it listens on, or ip 0 for every network
        sa_net::Phase g_lastPhase = sa_net::Phase::Off;
        uint8_t g_lastPlayers = 0;
        double g_welcome[sa_net::kMaxPlayers] = {}; // who just came: until when their name is waited for
        std::string g_shownNames[sa_net::kMaxPlayers]; // g_mutex: the names as last seen, for who has left

        void serveMeeting(double now);
        void tellVotes();
        void serveCode(double now);
        void tellAsking();
        void tellWaiting();

        // what this player chose for the games they host
        // Hidden test runs play with each other without anybody at the page: the trainer is allowed and nobody is asked, as long as nothing else is saved
        bool openForTests() { return ps2control::hiddenMode() && sa_env::is1("SA_NET_OPEN"); }
        bool hostChose(const char *key, bool usual)
        {
            const std::string v = settings::state(key);
            return v.empty() ? usual : v == "1";
        }
        uint8_t savedRules()
        {
            return static_cast<uint8_t>(((hostChose("net.trainer", openForTests()) ? 0 : sa_net::NoTrainer) | (settings::state("net.hurt") == "1" ? sa_net::PlayersHurt : 0) |
                                         (settings::state("net.map") == "0" ? 0 : sa_net::WholeMap)) &
                                        gamehost::rules());
        }
        std::atomic<bool> g_streetsOffered{false};
        // A phone with another app in front: both loops of the game stand, but the system lets the program run on for a while. This
        // thread only answers the others meanwhile, so the host's game stays up as long as that lasts. It ends with the session.
        void pollStanding(double now, bool here);
        void serveInBackground()
        {
            constexpr double kStandsMs = 1000.0;
            if (g_keeping.exchange(true))
                return;
            std::thread([] {
                do
                {
                    while (g.on.load())
                    {
                        const bool stands = sa_clock::nowMsF() - g.lastLoop > kStandsMs;
                        if (std::unique_lock<std::mutex> lock(g_mutex); stands && g_session)
                            pollStanding(sa_clock::nowMsF(), g.hadPlayer);
                        std::this_thread::sleep_for(std::chrono::milliseconds(stands ? 30 : 250));
                    }
                    g_keeping = false;
                } while (g.on.load() && !g_keeping.exchange(true)); // a session begun in between found this thread still there
            }).detach();
        }

        void serveThread()
        {
            if (!g_between || g_betweenRuns.exchange(true))
                return;
            std::thread([] {
                while (g.on.load() && g_between.load())
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    std::lock_guard<std::mutex> lock(g_mutex);
                    const double now = sa_clock::nowMsF();
                    if (g_session && now >= g.awayUntil) // no State: that is the game's to send
                        g_session->poll(now, nullptr);
                }
                g_betweenRuns = false;
            }).detach();
        }

        // ---- the host's door ----
        sa_net::Key installSecret() // made once, never leaves this device
        {
            std::string hex = settings::state("net.key");
            if (hex.size() != 64)
            {
                std::random_device random;
                hex.clear();
                for (int i = 0; i < 8; ++i)
                    hex += fmt<16>("%08x", static_cast<unsigned>(random()));
                settings::setState({{"net.key", hex}});
            }
            sa_util::Sha256 s;
            s.update(reinterpret_cast<const uint8_t *>(hex.data()), hex.size());
            return sa_net::seal::digest(s);
        }
        // "9f02...:CJ,17aa...:Ryder": who it is and the name at that time (a name has no , or :)
        std::vector<sa_net::Session::Visitor> savedBlocked()
        {
            std::vector<sa_net::Session::Visitor> all;
            for (const std::string &one : sa_util::split(settings::state("net.blocked"), ','))
                if (const size_t eq = one.find(':'); eq == 16)
                    all.push_back({std::strtoull(one.substr(0, 16).c_str(), nullptr, 16), sa_net::playerNameFrom(one.substr(17))});
            return all;
        }
        void saveBlocked(const std::vector<sa_net::Session::Visitor> &all)
        {
            constexpr size_t kMost = 100; // the oldest go
            std::string t;
            for (size_t i = all.size() > kMost ? all.size() - kMost : 0; i < all.size(); ++i)
                t += (t.empty() ? "" : ",") + fmt<32>("%016llx:", static_cast<unsigned long long>(all[i].who)) + all[i].name;
            settings::setState({{"net.blocked", t}});
        }
        void applyBlocked() // g_mutex is held
        {
            std::vector<uint64_t> who;
            for (const auto &v : savedBlocked())
                who.push_back(v.who);
            g_session->setBlocked(who);
        }

        // ---- the meeting point ----
        sa_net::Meet::Setup meetSetup()
        {
            sa_net::Meet::Setup s;
            s.url = sa_net::meetAddress(), s.game = g_game, s.version = g.version;
            s.loopback = s.url.rfind("http://", 0) == 0; // a test's server, on this computer
            for (const std::string &t : sa_util::split(s.loopback ? sa_env::strOr("SA_NET_STUN") : std::string(), ','))
                if (sa_net::Address a; sa_net::parseAddress(t, false, a))
                    s.stun.push_back(a);
            return s;
        }
        // g_mutex is held. A host whose friends may come over the internet opens its room; anybody else has none.
        void openRoom()
        {
            const bool online = friendsOnline();
            g_session->setNearOnly(meetKnown() && !online);
            g_meetOn = online && g_meet.start(true, g_code, g.gameVersion, meetSetup());
            if (!g_meetOn)
                g_meet.stop();
        }
        // g_mutex is held, a host
        void useCode(const std::string &code)
        {
            g_session->changeCode(code);
            g_code = sa_net::cleanCode(code);
            openRoom();
        }
        // g_mutex is held. A code for the internet runs out after an hour (net/invite.h): a host makes the next one. Who is in stays, everybody else
        // needs the new one.
        void serveCode(double now)
        {
            static double next = 0, since = 0; // since: it has run out, but somebody is just coming in
            if (now < next || g_session->phase() != sa_net::Phase::Hosting)
                return;
            next = now + 1000.0;
            if (ownCodeLeft() != 0 || sa_net::cleanCode(settings::state("net.code")) != g_code)
                return void(since = 0);
            constexpr double kWaitMs = 600000.0; // not for ever: somebody could knock all the time
            if (!since)
                since = now;
            if ((g_meet.busy() || g_session->somebodyComes()) && now - since < kWaitMs)
                return;
            since = 0;
            useCode(makeOwnCode());
            gamehost::say(ui::gametext::trf("New join code: {0}. The old one has run out.", {shownCode(g_code)}), 10.0f);
        }
        // g_mutex is held. A host: somebody wants in. The card only leads to the question, so no press by accident lets a stranger in
        void tellAsking()
        {
            static std::vector<uint64_t> shown;
            static bool up = false;
            std::vector<uint64_t> who;
            std::string name;
            if (g_session->phase() == sa_net::Phase::Hosting)
                for (const sa_net::Session::Visitor &v : g_session->asking())
                    who.push_back(v.who), name = v.name;
            const bool seen = ui::mppage::multiplayerShown(); // the page has the question on top
            const bool same = who == shown;
            const bool more = std::any_of(who.begin(), who.end(), [](uint64_t w) { return std::find(shown.begin(), shown.end(), w) == shown.end(); });
            shown = who;
            if (seen || who.empty())
            {
                if (std::exchange(up, false))
                    gamehost::askGone();
                return;
            }
            if (up && !more && same && gamehost::askUp()) // it is there already. Gone, and still unanswered: it comes back
                return;
            gamehost::Question q;
            q.title = who.size() == 1 ? ui::gametext::trf("{0} wants to join your game", {name}) : ui::gametext::trf("{0} players want to join your game", {std::to_string(who.size())});
            q.text = TR_NOOP("Press {0} to answer"), q.textPad = TR_NOOP("Hold {0} to answer"), q.textTouch = TR_NOOP("Tap here to answer");
            q.onYes = [] { ui::mppage::showMultiplayer(false); };
            gamehost::ask(std::move(q));
            up = true;
            if (more)
                gamehost::chime();
        }
        // g_mutex is held. A guest whom the host has to let in
        void tellWaiting()
        {
            static bool up = false;
            const bool waits = g_session->waitsForYes() && !ui::mppage::multiplayerShown(); // the page says it too
            if (waits == up)
                return;
            up = waits;
            if (!waits)
                return gamehost::askGone();
            gamehost::Question q; // it stays until the host has answered: the question often comes while this game still loads
            q.title = waitingLine(g_hostName);
            q.text = TR_NOOP("Press {0} to give up"), q.textPad = TR_NOOP("Hold {0} to give up"), q.textTouch = TR_NOOP("Tap here to give up");
            q.onYes = [] { ui::mppage::showMultiplayer(false); };
            gamehost::ask(std::move(q));
        }
        // g_mutex is held; after the session's own poll
        void serveMeeting(double now)
        {
            if (!g_meetOn.load(std::memory_order_relaxed))
                return;
            sa_net::MeetCard own;
            own.name = g_session->name(0), own.maxPlayers = g_session->maxPlayers(), own.locked = g_session->locked();
            for (int p = 0; p < sa_net::kMaxPlayers; ++p)
                own.players += g_session->players() >> p & 1;
            g_meet.poll(*g_session, now, own);
            if (g_meet.accepted() && g_session->phase() == sa_net::Phase::Ended)
                g_meetEnd = g_meet.state() == sa_net::Meeting::NoWay ? sa_net::Meeting::NoWay : sa_net::Meeting::Off, g_meet.stop(), g_meetOn = false;
        }

        // "" or why not; any thread. A guest's `where`: one address or several (an invite's), or "meet": the game lookUpCode() has found; `forMs`: how long it asks them, 0: for ever
        std::string startSession(bool host, const std::string &where, int players, const std::string &typedCode, double forMs = 0.0)
        {
            sa_net::Address at;
            sa_net::Invite in;
            const bool meet = !host && where == "meet";
            if (host ? !sa_net::parseAddress(where, true, at) : !meet && !sa_net::parseInvite(where, in))
                return "That is no address. It looks like 192.168.1.20";
            const std::string &code = typedCode.empty() ? in.code : typedCode;
            if (std::string why; !gamehost::available(why))
                return why;
            if (gamehost::playerHere() && gamehost::missionRuns())
                return "Finish or leave your mission first.";
            const uint32_t mods = gamehost::modSum();
            std::lock_guard<std::mutex> lock(g_mutex);
            g.waiting = false, g.modSum = mods;
            if (!g_session)
                g_session = std::make_unique<sa_net::Session>(g.gameVersion, g_limits);
            std::string why;
            g_session->setSecret(installSecret());
            if (!meet)
                g_meet.stop(), g_meetOn = false;
            g_meetEnd = sa_net::Meeting::Off;
            if (!(host ? g_session->host(at, players, code, why) : meet ? g_session->joinOpen(code, why, forMs) : g_session->join(in.at, code, why, forMs)))
                return why;
            g_hostName = meet ? g_meet.card().name : std::string();
            if (meet)
                g_meet.accept();
            else if (g_finder && !host)
                for (const sa_net::FoundGame &f : g_finder->games())
                    if (in.at.size() == 1 && f.at == in.at[0])
                        g_hostName = f.name;
            g_session->setName(ownName());
            g_code = host ? sa_net::cleanCode(code) : std::string();
            g_hostAt = {at.ip, host ? g_session->port() : uint16_t{0}};
            // a game others take part in is not the one the achievements were made for
            gamehost::started(host);
            if (host)
                g_session->setRules(savedRules()), g_session->setChoices(hostSharesStreets() ? sa_net::SharedStreets : 0), g_session->setGuard(false, askFirst()), applyBlocked(), openRoom();
            g_lastPhase = g_session->phase();
            g_lastPlayers = 0;
            std::fill(std::begin(g_welcome), std::end(g_welcome), 0.0);
            g.on = true, g.lastLoop = sa_clock::nowMsF();
            if (platform::shareIsSheet()) // a phone or a tablet
                serveInBackground();
            if (host)
            {
                addNews(News::Started, 0);
                (void)sa_net::localNetworkRefused(); // an Apple device asks the player now, not when the first friend knocks
            }
            else
                ++g_joins;
            netLog(host ? fmt<256>("hosting on UDP port %u for up to %d players", g_session->port(), g_session->maxPlayers()) : std::string("joining"));
            return {};
        }
        // the port of `where`, or the next free one: another game on this computer may have it
        std::string hostOnFreePort(const sa_net::Address &first, int players, const std::string &code)
        {
            std::string why;
            for (int p = 0; p < sa_net::kPorts; ++p)
            {
                const sa_net::Address at{first.ip, static_cast<uint16_t>(first.port + p)};
                if (why = startSession(true, at.ip ? sa_net::addressText(at) : std::to_string(at.port), players, code); why.empty())
                    break;
            }
            return why;
        }

        // The launcher's "join with the code": joins when the game is found (SA_NET_AUTOJOIN=0: the Multiplayer page asks first)
        void lookUpPlanned(const std::string &code)
        {
            const std::string why = lookUpCode(code);
            if (!why.empty())
                return gamehost::say(ui::gametext::trs("No multiplayer") + ": " + ui::gametext::trs(why) + " " + ui::gametext::trs("Try again: Settings > Multiplayer"), 10.0f);
            gamehost::say(ui::gametext::trs("Multiplayer: looking for your friend's game..."), 6.0f);
            std::lock_guard<std::mutex> lock(g_mutex);
            g_meetAsked = true;
        }

        // SA_NET_WAIT: hosts or joins once, when the player has stood in the world for a moment; until then a notice says what it waits for
        void startWhenReady(double now)
        {
            static double since = 0, mission = 0;
            static bool told = false, toldMission = false;
            constexpr double kSettleMs = 2000.0;
            if (!gamehost::playerHere() || gamehost::settling() || now - g.lastGameFrame > 500.0)
            {
                since = mission = 0;
                if (!told) // the game loads the last save by itself, or begins a new one
                    told = true, gamehost::say(ui::gametext::trs("Multiplayer starts by itself when you are in the game."), 8.0f);
                return;
            }
            if (gamehost::missionRuns())
            {
                since = 0;
                if (!mission)
                    mission = now;
                if (!toldMission && now - mission > kSettleMs)
                    toldMission = true, gamehost::say(ui::gametext::trs("Finish your mission: multiplayer starts after it"), 10.0f);
                return;
            }
            mission = 0;
            if (!since)
                since = now;
            if (now - since < kSettleMs && !g.onlyJoins.load(std::memory_order_relaxed))
                return;
            g.waiting = false;
            const Planned p = std::move(g_planned);
            if (!p.host && p.where == "meet")
                return lookUpPlanned(p.code);
            sa_net::Address asked;
            std::string why;
            if (p.host)
                why = sa_net::parseAddress(p.where, true, asked) ? hostOnFreePort(asked, p.players, p.code) : startSession(true, p.where, p.players, p.code);
            else
                why = startSession(false, p.where, 0, p.code, sa_net::Session::kLookMs);
            if (!why.empty())
            {
                netLog("multiplayer did not start: " + why);
                return gamehost::say(ui::gametext::trs("No multiplayer") + ": " + ui::gametext::trs(why) + " " + ui::gametext::trs("Try again: Settings > Multiplayer"), 10.0f);
            }
            if (!p.host)
                return gamehost::say(ui::gametext::trs("Multiplayer: looking for your friend's game..."), 6.0f);
            std::lock_guard<std::mutex> lock(g_mutex);
            gamehost::say(g_hostAt.port == asked.port ? ui::gametext::trs("Multiplayer: your game is open")
                                                  : ui::gametext::trs("Your game is open, but its address is another one now. Send a new invite: Settings > Multiplayer"),
                      g_hostAt.port == asked.port ? 5.0f : 12.0f);
        }

        // A guest who finds nobody: after ten seconds the player reads why, as far as this device can tell. The session goes on asking
        // meanwhile; this only looks beside it, at all addresses at once. Main thread, every picture.
        void watchJoining(double now)
        {
            constexpr double kFirstMs = 10000.0 - sa_net::kReachMs, kAgainMs = 10000.0;
            static int of = 0; // the join (and whether its host was lost) the answer belongs to; 0: none
            static bool told = false;
            std::vector<sa_net::Address> to;
            bool code = false, lost = false;
            if (g.on.load(std::memory_order_relaxed))
                if (std::lock_guard<std::mutex> lock(g_mutex); g_session && g_session->phase() == sa_net::Phase::Joining && !g_session->open())
                    to = g_session->asks(), code = g_session->hasCode(), lost = g_session->lost();
            const int now_of = to.empty() ? 0 : g_joins * 2 + lost;
            if (now_of != of)
            {
                of = now_of, told = false;
                g_noWay = {}, g_reachAt = now + kFirstMs;
                g_reach.stop();
            }
            if (!of || (gamehost::playerHere() && gamehost::missionRuns() && !gamehost::storyAway())) // in a mission nobody is asked
                return;
            if (g_reach.done())
            {
                g_noWay = g_reach.result();
                g_reach.stop();
                g_reachAt = now + kAgainMs;
                if (g_noWay.good()) // it will be in any moment
                    g_noWay = {};
                else
                {
                    if (!told)
                        netLog(std::string("nobody yet: ") + sa_net::reachLine(g_noWay.what));
                    if (!told && !lost)
                        gamehost::say(ui::gametext::trs(sa_net::reachLine(g_noWay.what)) + " " + ui::gametext::trs("What to check: Settings > Multiplayer"), 12.0f);
                    told = true;
                }
            }
            else if (!g_reach.running() && now >= g_reachAt)
                g_reach.start(to, g.gameVersion, code);
        }

        void endSession()
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            if (!g_session)
                return;
            if (g_session->phase() == sa_net::Phase::Hosting || g_session->phase() == sa_net::Phase::Joined)
                addNews(News::Ended, -1);
            g_session->leave();
            g_meet.stop(), g_meetOn = false, g_meetEnd = sa_net::Meeting::Off;
            g_lastPhase = sa_net::Phase::Off;
            g_lastPlayers = 0;
            std::fill(std::begin(g_welcome), std::end(g_welcome), 0.0);
        }

        int chosenPlayers() { return sa_env::intClamped("SA_NET_PLAYERS", std::min(sa_net::kUsualPlayers, mostPlayers()), 2, mostPlayers()); }

        void command(const std::string &args, ps2control::Reply reply)
        {
            std::string verb, rest;
            sa_util::splitVerb(args, verb, rest);
            if (verb == "host" || verb == "join")
            {
                std::string where, code; // several addresses: with commas, no spaces
                sa_util::splitVerb(rest, where, code);
                const std::string why = startSession(verb == "host", where, chosenPlayers(), code.empty() ? sa_env::strOr("SA_NET_CODE") : code);
                return reply(why.empty() ? "ok" : "error " + why);
            }
            if (verb == "leave")
                return endSession(), reply("ok");
            if (verb == "look")
            {
                const std::string why = lookUpCode(rest);
                return reply(why.empty() ? "ok" : "error " + why);
            }
            if (verb == "yes")
            {
                const std::string why = joinFound();
                return reply(why.empty() ? "ok" : "error " + why);
            }
            if (verb == "who")
                return chooseFriendsOnline(rest == "code"), reply("ok");
            if (verb == "guard" || verb == "kick" || verb == "let")
            {
                std::string one, two;
                sa_util::splitVerb(rest, one, two);
                if (verb == "guard")
                    lockGame(one == "1"), setAskFirst(two == "1");
                else if (verb == "let")
                    answerVisitor(std::strtoull(one.c_str(), nullptr, 16), two == "1");
                else
                    kickPlayer(std::atoi(one.c_str()), 0, two == "block");
                return reply("ok");
            }
            if (verb == "rules") // tests, this run only: 1 no trainer, 2 players hurt each other, 4 whole map open
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                if (!g_session || g_session->phase() != sa_net::Phase::Hosting)
                    return reply("error only the host chooses");
                g_session->setRules(static_cast<uint8_t>(std::atoi(rest.c_str()) & sa_net::AllRules));
                return reply("ok");
            }
            if (verb == "streets") // tests
                return shareStreets(rest == "1"), reply("ok");
            if (verb == "codeage") // tests: the saved code is so many seconds old
                return settings::setState({{"net.codetime", std::to_string(std::time(nullptr) - std::atoi(rest.c_str()))}}), reply("ok");
            if (verb == "between") // tests: serveBetweenPictures() on or off while it runs
                return g_between = std::atoi(rest.c_str()) != 0, reply("ok");
            if (verb == "away") // tests: what a phone does when another app comes to the front
                return g.awayUntil = sa_clock::nowMsF() + 1000.0 * std::atof(rest.c_str()), serveInBackground(), reply("ok");
            if (gamehost::command(verb, rest, reply))
                return;
            std::lock_guard<std::mutex> lock(g_mutex);
            if (verb == "trace") // tests: a line for every frame into a file; without a name: no more
            {
                if (g.trace)
                    std::fclose(g.trace);
                g.trace = rest.empty() ? nullptr : std::fopen(rest.c_str(), "w");
                return reply(rest.empty() || g.trace ? "ok" : "error cannot write there");
            }
            if (verb == "link")
            {
                int delay = 0, jitter = 0, loss = 0;
                if (!g_session || std::sscanf(rest.c_str(), "%d %d %d", &delay, &jitter, &loss) != 3)
                    return reply("error usage: net link DELAY_MS JITTER_MS LOSS_PERCENT (in a session)");
                g_session->setTestLink(delay, jitter, loss);
                return reply("ok");
            }
            if (!verb.empty())
                return reply(std::string("error usage: net [host [ADDRESS:]PORT | join ADDRESS:PORT | leave | look CODE | yes | who near|code | guard LOCKED ASK | kick N [block] | let WHO 0|1") +
                             gamehost::commandHelp() + " | rules 0..7 | away SECONDS | link DELAY_MS JITTER_MS LOSS_PERCENT | trace FILE]");
            static const char *const kMeeting[] = {"off", "asking", "open", "silent", "nogame", "found", "waiting", "trying", "noway", "otherversion", "othergame"};
            std::string meeting = fmt<96>(" meet=%s requests=%d card=%d/%d", kMeeting[static_cast<int>(g_meetOn ? g_meet.state() : g_meetEnd)], g_meet.requests(), g_meet.card().players, g_meet.card().maxPlayers);
            if (std::string game = g_meet.card().game; !game.empty()) // one word: tests read the line word by word
                sa_util::replaceEvery(game, " ", "_"), meeting += " codefor=" + game + "/" + g_meet.card().version;
            if (g_session)
                for (const auto &v : g_session->asking())
                    meeting += fmt<96>(" asks=%016llx:%s", static_cast<unsigned long long>(v.who), v.name.c_str());
            if (!g_session || !g.on)
                return reply("ok off" + meeting + (g_session && !g_session->why().empty() ? " (" + g_session->why() + ")" : std::string()));
            static const char *const kPhase[] = {"off", "hosting", "joining", "joined", "ended"};
            const char *const phase = g_session->lost() ? "looking" : kPhase[static_cast<int>(g_session->phase())];
            const sa_net::Counters &c = g_session->counters();
            reply(fmt<512>("ok %s id=%d players=%u ping=%.0f sent=%llu received=%llu bad=%llu strange=%llu limited=%llu most=%u,%u sentkb=%llu version=%u", phase,
                           g_session->id(), g_session->players(), g_session->pingMs(), static_cast<unsigned long long>(c.sent),
                           static_cast<unsigned long long>(c.received), static_cast<unsigned long long>(c.bad), static_cast<unsigned long long>(c.strange),
                           static_cast<unsigned long long>(c.limited), c.mostStates, c.mostEvents, static_cast<unsigned long long>(c.sentBytes / 1000), g.gameVersion) +
                  meeting + g.report);
        }

        // g_mutex is held. A vote to kick: a short message in the game, the answer is on the page (no key could be hit by accident)
        void tellVotes()
        {
            sa_net::Session::VoteNews n;
            while (g_session->takeVoteNews(n))
            {
                using VoteNews = sa_net::Session::VoteNews;
                const int own = g_session->id();
                if (n.what == VoteNews::Refused)
                {
                    static const char *const kWhy[] = {"", TR_NOOP("Another vote runs now."), TR_NOOP("A vote needs at least three players."), TR_NOOP("This player cannot be voted on."),
                                                       TR_NOOP("You can start a vote every two minutes."), TR_NOOP("There was a vote about this player. Wait five minutes.")};
                    static_assert(std::size(kWhy) == static_cast<size_t>(sa_net::Ballot::Answer::Count), "one line per answer");
                    g_voteNote = kWhy[static_cast<size_t>(n.why)], g_voteNoteUntil = sa_clock::nowMsF() + 10000.0;
                }
                else if (n.what == VoteNews::Kicked)
                    gamehost::say(ui::gametext::trf("The players voted to kick {0}", {n.vote.targetName}), 0.0f);
                else if (n.what == VoteNews::Stays)
                    gamehost::say(n.vote.target == own ? ui::gametext::trs("The vote is over: you stay") : ui::gametext::trf("The vote is over: {0} stays", {n.vote.targetName}), 0.0f);
                else if (n.vote.by != own && !ui::mppage::multiplayerShown())
                    gamehost::say(n.vote.target == own ? ui::gametext::trs("The others vote whether to kick you")
                                                   : ui::gametext::trf("{0} wants to kick {1}.", {n.vote.byName, n.vote.targetName}) + " " + ui::gametext::trs("Answer: Settings > Multiplayer"),
                              8.0f);
            }
        }
        // g_mutex is held. The pause menu: the others go on seeing this player, and their car keeps the friends who ride along.
        void pollStanding(double now, bool here)
        {
            PlayerState still = g.lastMe;
            std::fill(std::begin(still.vel), std::end(still.vel), 0.0f);
            still.flags = static_cast<uint16_t>((still.flags & ~(PlayerState::Firing | PlayerState::Aiming)) | PlayerState::Paused);
            g_session->poll(now, here && g.lastMeGood ? &still : nullptr);
            served(now);
        }
    }

    int mostPlayers() { return g_limits.mostPlayers; }

    void netLog(const std::string &text) { std::fprintf(stderr, "[net] %s\n", text.c_str()); }
    void addNews(News::Kind kind, int player, const sa_net::ModEvent &e)
    {
        if (g.news.size() < 512)
            g.news.push_back({kind, player, e});
    }
    std::vector<News> takeNews()
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        return std::move(g.news);
    }

    std::string playerName(int p)
    {
        const std::string given = g_session ? g_session->name(p) : std::string();
        return given.empty() ? ui::gametext::trf("Player {0}", {std::to_string(p + 1)}) : given;
    }

    void served(double now)
    {
        serveMeeting(now);
        tellVotes(), serveCode(now), tellAsking(), tellWaiting();
    }

    void logChanges()
    {
        const sa_net::Phase phase = g_session->phase();
        const bool in = phase == sa_net::Phase::Hosting || phase == sa_net::Phase::Joined;
        if (phase != g_lastPhase)
        {
            if (phase == sa_net::Phase::Joined)
            {
                netLog(fmt<256>("joined as player %d", g_session->id()));
                gamehost::say(ui::gametext::trs("Multiplayer: you are in"), 0.0f);
                addNews(News::Started, g_session->id());
            }
            else if (phase == sa_net::Phase::Joining && g_session->lost())
            {
                netLog("connection lost, looking for the host");
                gamehost::say(ui::gametext::trs("Connection lost, looking for the host..."), 8.0f);
                addNews(News::Ended, -1);
            }
            else if (phase == sa_net::Phase::Ended)
            {
                netLog("ended: " + g_session->why());
                const bool wasIn = g_lastPhase == sa_net::Phase::Joined;
                gamehost::say(ui::gametext::trs(wasIn ? "Multiplayer ended" : "No multiplayer") + ": " + ui::gametext::trs(g_session->why()) +
                              (wasIn ? "" : " " + ui::gametext::trs("Try again: Settings > Multiplayer")),
                          wasIn ? 6.0f : 10.0f);
                if (wasIn)
                    addNews(News::Ended, -1);
            }
            g_lastPhase = phase;
        }
        const uint8_t players = g_session->players();
        for (int p = 0; p < sa_net::kMaxPlayers; ++p)
            if (in && p != g_session->id() && ((players ^ g_lastPlayers) >> p & 1))
            {
                const bool came = players >> p & 1;
                netLog(fmt<256>("player %d %s", p, came ? "is here" : "has left"));
                g_welcome[p] = came ? sa_clock::nowMsF() + 3000.0 : 0.0;
                if (!came)
                    if (!ui::mppage::multiplayerShown()) // (its list says so, and a notice would cover values)
                        gamehost::say(ui::gametext::trf("{0} left", {g_shownNames[p].empty() ? playerName(p) : g_shownNames[p]}), 0.0f);
                addNews(came ? News::Joined : News::Left, p);
                if (came)
                    gamehost::greet(*g_session, p);
            }
        g_lastPlayers = players;
        for (int p = 0; p < sa_net::kMaxPlayers; ++p)
        {
            if (g_welcome[p] && (!g_session->name(p).empty() || sa_clock::nowMsF() > g_welcome[p])) // the name comes with the first Ping
            {
                g_welcome[p] = 0.0;
                if (in && players >> p & 1 && !ui::mppage::multiplayerShown())
                    gamehost::say(ui::gametext::trf("{0} joined", {playerName(p)}), 0.0f);
            }
            g_shownNames[p] = in && players >> p & 1 ? playerName(p) : std::string();
        }
    }

    // dup-ok: the one multiplayer of the program, its entry point; the other functions of this name do other things
    void start(const std::string &version, const sa_net::Limits &limits, const std::string &game)
    {
        g.version = version, g_limits = limits, g_game = game;
        g.gameVersion = sa_net::versionNumber(version, game);
        ps2control::addCommand("net", command);
        const char *hostAt = sa_env::nonEmpty("SA_NET_HOST"), *join = sa_env::nonEmpty("SA_NET_JOIN");
        if (!hostAt && !join)
            return;
        const int players = chosenPlayers();
        if (!(hostAt && join) && (sa_env::is1("SA_NET_WAIT") || (join && std::string(join) == "meet")))
        {
            g_planned = {hostAt != nullptr, hostAt ? hostAt : join, sa_env::strOr("SA_NET_CODE"), players};
            g.waiting = true;
            return netLog("multiplayer waits for the player to be in the world");
        }
        const std::string why = hostAt && join ? "SA_NET_HOST and SA_NET_JOIN are both set: only one can be"
                                               : startSession(hostAt != nullptr, hostAt ? hostAt : join, players, sa_env::strOr("SA_NET_CODE"));
        if (!why.empty())
            netLog("multiplayer stays off: " + why);
    }

    void serveBetweenPictures() { g_between = sa_env::defaultOn("SA_NET_BETWEEN"); }

    void keepAlive()
    {
        constexpr double kIdleMs = 250.0;
        const double now = sa_clock::nowMsF();
        if (now < g.awayUntil)
            return;
        if (g.on.load(std::memory_order_relaxed))
            serveThread();
        if (g_finder && now - g_lastLook > 2000.0) // the page was closed
            g_finder.reset();
        if (g.waiting.load(std::memory_order_relaxed))
            startWhenReady(now);
        watchJoining(now);
        if (g_meetOn.load(std::memory_order_relaxed))
        {
            std::unique_lock<std::mutex> lock(g_mutex);
            if (!g.on.load(std::memory_order_relaxed))
                serveMeeting(now); // a guest who only looks whose game it is
            if (g_meetAsked && (g_meet.state() == sa_net::Meeting::Found || g_meet.state() == sa_net::Meeting::NoGame || g_meet.state() == sa_net::Meeting::Silent || g_meet.state() == sa_net::Meeting::OtherVersion ||
                                g_meet.state() == sa_net::Meeting::OtherGame))
            {
                g_meetAsked = false;
                // "Start and join" in the launcher was the yes; only a locked game or a fault is shown on the page
                const bool go = g_meet.state() == sa_net::Meeting::Found && !g_meet.card().locked && sa_env::defaultOn("SA_NET_AUTOJOIN");
                const std::string name = go ? g_meet.card().name : std::string();
                lock.unlock();
                if (go && joinFound().empty())
                    gamehost::say(ui::gametext::trf("Multiplayer: joining the game of {0}...", {name}), 6.0f);
                else
                    ui::mppage::showMultiplayer(false);
            }
        }
        if (!g.on.load(std::memory_order_relaxed) || now - g.lastFrame < kIdleMs)
            return;
        std::lock_guard<std::mutex> lock(g_mutex);
        if (!g_session)
            return;
        const bool here = gamehost::playerHere();
        g.lastLoop = now;
        pollStanding(now, here);
        gamehost::standing(*g_session, now, here);
        logChanges();
    }

    bool sessionOn() { return g.on.load(std::memory_order_relaxed) || g.waiting.load(std::memory_order_relaxed); }

    bool joinUnderWay()
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g.waiting.load(std::memory_order_relaxed) ? !g_planned.host : g_meetAsked)
            return true;
        return g_session && (g_session->phase() == sa_net::Phase::Joining || g_session->phase() == sa_net::Phase::Joined);
    }

    void shutdown()
    {
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            g.on = g_meetOn = false;
            g_finder.reset();
            g_reach.stop();
            if (g_session)
                g_session->leave();
            g_meet.stop();
        }
        g_meet.waitGone(1500.0); // the room at the meeting point goes too; if not, it runs out by itself
    }

    // ---- the page ----
    namespace
    {
        // looked up again every two seconds: a hotspot or a VPN may be switched on while the game is open
        void ownAddresses(Status &s)
        {
            static double next = 0;
            static std::vector<sa_net::Network> networks;
            if (g_hostAt.ip)
                return s.addresses.push_back(sa_net::addressText(g_hostAt));
            if (const double now = sa_clock::nowMsF(); now >= next)
                networks = sa_net::ownNetworks(), next = now + 2000.0;
            for (const sa_net::Network &n : networks)
                if (std::vector<std::string> &to = n.vpn ? s.vpnAddresses : s.addresses; to.size() < 4)
                    to.push_back(sa_net::addressText({n.ip, g_hostAt.port}));
        }
    }
    Status status()
    {
        Status s;
        s.planned = g.waiting;
        s.reach = g_noWay;
        std::lock_guard<std::mutex> lock(g_mutex);
        if (!g_session)
            return s;
        s.phase = g_session->phase(), s.lost = g_session->lost();
        s.id = g_session->id(), s.maxPlayers = g_session->maxPlayers(), s.ping = g_session->pingMs();
        s.why = g_session->why(), s.code = g_code, s.hostName = g_hostName;
        s.meeting = g_meetOn ? g_meet.state() : g_meetEnd, s.card = g_meet.card();
        s.locked = g_session->locked(), s.keptOut = g_session->keptOut(), s.waitsForYes = g_session->waitsForYes();
        if (s.phase == sa_net::Phase::Hosting)
            s.asking = g_session->asking();
        s.rules = g_session->rules(), s.choices = g_session->choices();
        if (const double now = sa_clock::nowMsF(); g_session->vote().id)
            s.vote = g_session->vote(), s.voteLeft = static_cast<int>(std::max(0.0, s.vote.until - now) / 1000.0 + 0.5);
        else if (now < g_voteNoteUntil)
            s.voteNote = g_voteNote;
        if (s.phase == sa_net::Phase::Hosting)
        {
            ownAddresses(s);
            static double next = 0;
            static bool refused = false;
            static sa_net::Online online = sa_net::Online::Yes;
            if (const double now = sa_clock::nowMsF(); now >= next)
                refused = sa_net::localNetworkRefused(), online = sa_net::ownOnline(), next = now + 3000.0;
            s.online = online, s.firewall = sa_net::firewallNow("", g_hostAt.port);
            s.notAllowed = refused || g_session->cannotAnswer(), s.asked = g_session->asked();
        }
        for (int p = 0; p < sa_net::kMaxPlayers; ++p)
            if (g_session->players() >> p & 1)
            {
                s.people[p].here = true, s.people[p].name = playerName(p);
                float away = -1.0f;
                bool riding = false;
                gamehost::personSeen(p, away, riding);
                if (away > 0.0f)
                    s.people[p].away = away;
                s.people[p].riding = riding;
                s.people[p].who = g_session->visitor(p).who;
                if (const double quiet = g_session->quietMs(p); p != s.id && quiet >= 0)
                {
                    if (const double way = g_session->wayMs(p); way >= 0)
                        s.people[p].ping = static_cast<int>(way + 0.5);
                    if (const double late = g_session->shownLateMs(p); late > 0)
                        s.people[p].shownLate = static_cast<int>(late + 0.5);
                    s.people[p].line = quiet > 3000.0 ? Person::Silent : quiet > 1000.0 || s.people[p].ping > 150 ? Person::Slow : Person::Good;
                }
            }
        return s;
    }
    std::string ownName()
    {
        std::string name = sa_net::playerNameFrom(settings::state("net.name"));
        if (name.empty()) // never typed one, or emptied it: a random one, kept from now on
            settings::setState({{"net.name", name = sa_net::randomName(std::random_device{}())}});
        return name;
    }
    void setOwnName(const std::string &typed)
    {
        settings::setState({{"net.name", sa_net::playerNameFrom(typed)}});
        const std::string name = ownName();
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_session)
            g_session->setName(name);
    }
    std::string hostGame(int players, const std::string &code)
    {
        return hostOnFreePort({0, sa_net::kDefaultPort}, players, code);
    }
    bool hostAllowsTrainer() { return !(savedRules() & sa_net::NoTrainer); }
    bool hostAllowsHurting() { return savedRules() & sa_net::PlayersHurt; }
    bool hostOpensMap() { return savedRules() & sa_net::WholeMap; }
    void chooseRules(bool trainerAllowed, bool hurting, bool mapOpen)
    {
        settings::setState({{"net.trainer", trainerAllowed ? "1" : "0"}, {"net.hurt", hurting ? "1" : "0"}, {"net.map", mapOpen ? "1" : "0"}});
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_session && g_session->phase() == sa_net::Phase::Hosting)
            g_session->setRules(savedRules());
    }
    void offerStreets() { g_streetsOffered = true; }
    bool streetsOffered() { return g_streetsOffered; }
    bool hostSharesStreets() { return g_streetsOffered && hostChose("net.streets", true); }
    void shareStreets(bool on) { settings::setState({{"net.streets", on ? "1" : "0"}}); }
    std::string joinGame(const std::string &address, const std::string &code)
    {
        return startSession(false, address, 0, code, sa_net::Session::kLookMs);
    }
    std::string checkConnection(const std::string &address, const std::string &code)
    {
        sa_net::Invite in;
        if (!sa_net::parseInvite(address, in))
            return "That is no address. It looks like 192.168.1.20";
        g_reach.start(in.at, g.gameVersion, !code.empty() || !in.code.empty());
        return {};
    }
    void forgetCheck() { g_reach.stop(); }
    bool checkRuns() { return g_reach.running(); }
    sa_net::ReachResult checkResult() { return g_reach.result(); }
    std::string inviteForFriends()
    {
        const Status s = status();
        sa_net::Invite i;
        i.code = s.code, i.version = g.version, i.game = g_game;
        // the home network's first; a VPN's one always has a place
        const size_t home = std::min(s.addresses.size(), sa_net::kInviteAddresses - (s.vpnAddresses.empty() ? 0u : 1u));
        std::vector<std::string> all(s.addresses.begin(), s.addresses.begin() + static_cast<std::ptrdiff_t>(home));
        all.insert(all.end(), s.vpnAddresses.begin(), s.vpnAddresses.end());
        for (const std::string &t : all)
            if (sa_net::Address a; i.at.size() < sa_net::kInviteAddresses && sa_net::parseAddress(t, false, a))
                i.at.push_back(a);
        return i.at.empty() ? std::string() : sa_net::inviteText(i);
    }
    const std::string &thisVersion() { return g.version; }
    void leaveGame() { endSession(); }

    bool meetKnown()
    {
        static const bool known = !sa_net::meetAddress().empty();
        return known;
    }
    bool friendsOnline() { return meetKnown() && settings::state("net.who") == "code"; }
    void chooseFriendsOnline(bool on)
    {
        settings::setState({{"net.who", on ? "code" : "near"}});
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_session && g_session->phase() == sa_net::Phase::Hosting)
            openRoom();
    }
    bool onlineExplained() { return settings::state("net.online") == "1"; }
    void rememberExplained() { settings::setState({{"net.online", "1"}}); }
    std::string lookUpCode(const std::string &code)
    {
        if (!sa_net::Meet::fits(code))
            return "That code is too short. A code for the internet has twelve letters.";
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g.on)
            return "Leave the game you are in first.";
        if (!g_session)
            g_session = std::make_unique<sa_net::Session>(g.gameVersion, g_limits);
        g_lookedUp = sa_net::cleanCode(code), g_meetEnd = sa_net::Meeting::Off;
        g_meetOn = g_meet.start(false, code, g.gameVersion, meetSetup());
        return g_meetOn ? "" : "There is no meeting point in this version.";
    }
    std::string joinFound()
    {
        std::string code;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            if (!g_meetOn || g_meet.state() != sa_net::Meeting::Found)
                return "It ended.";
            code = g_lookedUp;
        }
        return startSession(false, "meet", 0, code, sa_net::Session::kLookMs);
    }
    void forgetLookUp()
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (!g.on)
            g_meet.stop(), g_meetOn = false, g_meetEnd = sa_net::Meeting::Off;
    }

    bool askFirst() { return hostChose("net.ask", !openForTests()); }
    void setAskFirst(bool on)
    {
        settings::setState({{"net.ask", on ? "1" : "0"}});
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_session)
            g_session->setGuard(g_session->locked(), on);
    }
    void lockGame(bool on)
    {
        const bool ask = askFirst();
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_session)
            g_session->setGuard(on, ask);
    }
    void answerVisitor(uint64_t who, bool yes)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_session)
            g_session->decide(who, yes);
    }
    void startVote(int player, const std::string &name)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_session && g_session->players() >> player & 1 && playerName(player) == name)
            g_voteNoteUntil = 0, g_session->startVote(player);
    }
    void sayVote(uint32_t vote, bool yes)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_session && g_session->vote().id == vote)
            g_session->sayVote(yes);
    }
    void kickPlayer(int player, uint64_t who, bool block)
    {
        sa_net::Session::Visitor v;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            if (!g_session || !(v = g_session->visitor(player)).who || (who && v.who != who))
                return;
            g_session->kick(player, block);
        }
        if (!block)
            return;
        std::vector<sa_net::Session::Visitor> all = savedBlocked();
        all.push_back(v);
        saveBlocked(all);
    }
    std::string newCode(const std::string &code)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (!g_session || g_session->phase() != sa_net::Phase::Hosting)
            return "It ended.";
        useCode(code);
        return {};
    }
    std::string makeOwnCode()
    {
        const std::string c = sa_net::freshCode(friendsOnline() ? sa_net::kOpenCodeLetters : 8);
        settings::setState({{"net.code", c}, {"net.codetime", std::to_string(std::time(nullptr))}});
        return c;
    }
    int ownCodeLeft()
    {
        if (!friendsOnline() || sa_net::cleanCode(settings::state("net.code")).size() < sa_net::kOpenCodeLetters)
            return -1;
        return static_cast<int>(sa_net::codeSecondsLeft(std::strtoll(settings::state("net.codetime").c_str(), nullptr, 10), std::time(nullptr)));
    }
    std::string waitingLine(const std::string &host)
    {
        return host.empty() ? ui::gametext::trs("Waiting for the host to let you in.") : ui::gametext::trf("Waiting for {0} to let you in.", {host});
    }
    std::vector<sa_net::Session::Visitor> blockedPlayers() { return savedBlocked(); }
    void unblock(uint64_t who)
    {
        std::vector<sa_net::Session::Visitor> all = savedBlocked();
        all.erase(std::remove_if(all.begin(), all.end(), [who](const auto &v) { return v.who == who; }), all.end());
        saveBlocked(all);
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_session)
            applyBlocked();
    }
    std::vector<Found> foundGames()
    {
        const double now = sa_clock::nowMsF();
        g_lastLook = now;
        if (!g_finder)
        {
            g_finder = std::make_unique<sa_net::Finder>(g.gameVersion);
            g_finder->start();
        }
        g_finder->poll(now);
        std::vector<Found> out;
        for (const sa_net::FoundGame &f : g_finder->games())
            out.push_back({sa_net::addressText(f.at), f.name, f.players, f.maxPlayers, f.sameVersion, f.code});
        return out;
    }
    std::string shownCode(const std::string &code)
    {
        return sa_net::codeText(code);
    }
}
