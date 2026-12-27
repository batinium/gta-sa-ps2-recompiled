// See multiplayer_page.h.
#include "core/net/multiplayer_page.h"

#include "core/host.h"
#include "core/net/play.h"
#include "net/invite.h"
#include "net/join_form.h"
#include "net/meet_address.h"
#include "platform/input_router.h"
#include "platform/share.h"
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "ui/gametext.h"
#include "ui/overlay_exit.h"
#include "ui/row_page.h"
#include "ui/text_form.h"
#include "ui/theme.h"
#include "util/clock.h"

#include "imgui.h"

#include <algorithm>
#include <cstdlib>
#include <functional>
#include <mutex>
#include <map>
#include <string>
#include <vector>

namespace ui::mppage
{
    namespace
    {
        namespace th = ui::theme;
        namespace net = core::net;
        using gametext::tagged;

        rowpage::Page g_page("multiplayer", "mppage", TR_NOOP("MULTIPLAYER"));
        std::mutex g_clipMu;
        std::string g_testClipboard; // g_clipMu; a hidden run never touches the computer's own
        double g_leaveUntil = 0.0;
        // which page of the page: the first one (Usual), one behind one of its rows, or a question in the place of the rows
        enum class View { Usual, Explain, Player, Blocked, Host, More, Invite, HostSettings, Games, Rules };
        View g_view = View::Usual;
        int g_player = 0;        // View::Player: whose
        uint64_t g_playerWho = 0;
        std::string g_playerName;
        size_t g_asking = 0;     // how many wait for a yes, and since when the page shows so many
        double g_askedAt = 0;

        // the reasons the session gives (net/session.cpp) and sa_net.cpp's own, looked up where they are shown
        [[maybe_unused]] constexpr const char *kReasons[] = {
            TR_NOOP("It ended."), TR_NOOP("The game is full."), TR_NOOP("The two games are different versions. Both need the same one."),
            TR_NOOP("The host ended the game."), TR_NOOP("No connection to the other game."), TR_NOOP("The join code is wrong."),
            TR_NOOP("That is no address. It looks like 192.168.1.20"), TR_NOOP("Finish or leave your mission first."),
            TR_NOOP("Multiplayer: you are in"), TR_NOOP("Multiplayer ended"), TR_NOOP("Nobody answers there. Is the host's game open?"),
            TR_NOOP("The host has removed you from the game."), TR_NOOP("The host has blocked you. You cannot join this game."),
            TR_NOOP("The host has locked the game: nobody new gets in now."), TR_NOOP("The host said no."), TR_NOOP("The host is being asked..."),
            TR_NOOP("That code is too short. A code for the internet has twelve letters."), TR_NOOP("Leave the game you are in first."),
            TR_NOOP("There is no meeting point in this version."), TR_NOOP("The players voted to kick you. You can come back in 5 minutes."),
            TR_NOOP("The host did not come back."), TR_NOOP("No multiplayer"),
            TR_NOOP("This code has run out. Ask the host for the new one."), TR_NOOP("The host has not said yes. Try again later."),
            TR_NOOP("It keeps trying."), TR_NOOP("What to check: Settings > Multiplayer")};

        int savedPlayers()
        {
            const int n = std::atoi(settings::state("net.players").c_str());
            return n >= 2 && n <= net::mostPlayers() ? n : std::min(sa_net::kUsualPlayers, net::mostPlayers());
        }
        // the code for this player's own games, kept: in the own network for good, for the internet an hour; "off" when switched off
        std::string savedCode()
        {
            std::string c = settings::state("net.code");
            const bool online = net::friendsOnline(); // a short code, or none, is not for the internet
            const auto over = [] { // an open game makes its next one itself, and what the launcher has planned stays what the launcher showed
                return net::ownCodeLeft() == 0 && !net::status().planned && net::status().phase != sa_net::Phase::Hosting;
            };
            if (c.empty() || (online && (sa_net::cleanCode(c).size() < sa_net::kOpenCodeLetters || over())))
                c = net::makeOwnCode();
            return c == "off" ? std::string() : c;
        }
        void sayBelow(const std::string &why, bool good = false) { g_page.say(why, good); }

        std::string testClipboard(const std::string &put = {})
        {
            std::lock_guard<std::mutex> l(g_clipMu);
            if (!put.empty())
                g_testClipboard = put;
            return g_testClipboard;
        }

        // ---- the invite (net/invite.h); main thread, as SDL asks for the clipboard ----
        void toClipboard(const std::string &t)
        {
            if (ps2control::hiddenMode())
                testClipboard(t);
            else
                ImGui::SetClipboardText(t.c_str());
        }
        void inviteToClipboard()
        {
            const std::string t = net::inviteForFriends();
            if (t.empty())
                return sayBelow(TR_NOOP("No network"));
            toClipboard(t);
            sayBelow(TR_NOOP("The invite is copied. Paste it into a message to your friends."), true);
        }
        void shareInvite()
        {
            const std::string t = net::inviteForFriends();
            if (t.empty())
                return sayBelow(TR_NOOP("No network"));
            if (!platform::openShareSheet(t, core::host::game().displayName))
                sayBelow(TR_NOOP("The share menu does not open. Copy the invite instead."));
        }
        void lookUp(const std::string &code);
        void pasteInvite()
        {
            const std::string own = testClipboard();
            const char *clip = ps2control::hiddenMode() ? own.c_str() : ImGui::GetClipboardText();
            sa_net::Invite i;
            if (const std::string alone = clip ? clip : ""; net::meetKnown() && alone.size() < 24 && alone.find('.') == std::string::npos && sa_net::cleanCode(alone).size() == sa_net::kOpenCodeLetters)
                return lookUp(alone); // a friend who sends the code and nothing else
            if (!sa_net::parseInvite(clip ? clip : "", i))
                return sayBelow(TR_NOOP("You have not copied an invite yet. Copy the host's whole message, then press this again."));
            if (!i.version.empty() && i.version != net::thisVersion())
                return sayBelow(tagged("The host has version {0}, you have {1}. Both need the same one.", {i.version, net::thisVersion()}));
            std::string at;
            for (const sa_net::Address &a : i.at)
                at += (at.empty() ? "" : ", ") + sa_net::addressText(a);
            settings::setState({{"net.address", at}, {"net.joincode", i.code}});
            sayBelow(net::joinGame(at, i.code));
        }

        // ---- "Check connection", and why a guest finds nobody (net/reach.h) ----
        std::string g_checked; // the address the last check asked
        std::string reachText(const sa_net::ReachResult &r)
        {
            return r.good() ? tagged(sa_net::reachLine(r.what), {std::to_string(r.ms)}) : std::string(sa_net::reachLine(r.what));
        }
        void checkNow()
        {
            g_checked = settings::state("net.address");
            sayBelow(net::checkConnection(g_checked, settings::state("net.joincode")));
        }

        // ---- the forms ----
        void askName()
        {
            textform::Form f;
            f.title = TR_NOOP("Your name");
            f.note = TR_NOOP("The others see it over your head. Up to 15 letters.");
            f.fields = {{TR_NOOP("Name"), net::ownName(), 15}};
            f.onSave = [](const std::vector<std::string> &v) { net::setOwnName(v[0]); };
            textform::openForm(std::move(f));
        }
        // A form that asks how to join: gone by itself when the player is in a game (the launcher's order can arrive meanwhile), or when the game he picked has ended
        bool g_joinForm = false;
        std::string g_picked; // the address of the game of the list it asks the code for; "": none
        double g_pickedSeen = 0;
        void openJoinForm(textform::Form f, const std::string &picked)
        {
            f.onClose = [] { g_joinForm = false; };
            textform::openForm(std::move(f)); // first: a form that was open calls its onClose
            g_joinForm = true, g_picked = picked, g_pickedSeen = sa_clock::nowMsF();
        }
        void closeJoinForm()
        {
            if (!g_joinForm)
                return;
            const double at = sa_clock::nowMsF();
            if (!g_picked.empty())
                for (const net::Found &g : net::foundGames())
                    if (g.address == g_picked)
                        g_pickedSeen = at;
            const sa_net::JoinForm now = sa_net::joinFormNow(net::status().phase == sa_net::Phase::Joined, g_picked.empty() ? 0.0 : at - g_pickedSeen);
            if (now == sa_net::JoinForm::Stays)
                return;
            textform::closeForm();
            if (now == sa_net::JoinForm::Gone)
                sayBelow(TR_NOOP("It ended."));
        }
        void joinTyped(const std::string &address, const std::string &code)
        {
            const sa_net::Typed t = sa_net::readTyped(address, code);
            if (t.address.empty() && !t.code.empty())
                return lookUp(t.code);
            settings::setState({{"net.address", t.address}, {"net.joincode", t.code}});
            sayBelow(net::joinGame(t.address, t.code));
        }
        void askAddress()
        {
            textform::Form f;
            f.title = TR_NOOP("Join a game");
            f.note = TR_NOOP("The host sees the address and the join code on this page. Leave the code empty when there is none.");
            f.saveLabel = TR_NOOP("Join");
            f.fields = {{TR_NOOP("Address"), settings::state("net.address"), 100}, {TR_NOOP("Join code"), settings::state("net.joincode"), 20}};
            f.focus = !f.fields[0].value.empty() && f.fields[1].value.empty() ? 1 : 0; // the first empty one
            f.onSave = [](const std::vector<std::string> &v) { joinTyped(v[0], v[1]); };
            openJoinForm(std::move(f), "");
        }
        // a game of the list: only its code is missing, so nothing else can be typed over
        void askCodeOf(const net::Found &g)
        {
            textform::Form f;
            f.title = g.name.empty() ? std::string(TR_NOOP("Join a game")) : tagged("Game of {0}", {g.name});
            f.note = TR_NOOP("The host sees the join code on this page.");
            f.saveLabel = TR_NOOP("Join");
            f.fields = {{TR_NOOP("Join code"), settings::state("net.address") == g.address ? settings::state("net.joincode") : std::string(), 20}}; // the last one, for the same game
            f.onSave = [at = g.address](const std::vector<std::string> &v) { joinTyped(at, v[0]); };
            openJoinForm(std::move(f), g.address);
        }

        // ---- friends on the internet (net/meet.h) ----
        void lookUp(const std::string &code)
        {
            if (sa_net::cleanCode(code).size() < sa_net::kOpenCodeLetters) // a short code is for the own network: the one game there that asks for one
            {
                std::vector<net::Found> near = net::foundGames();
                std::erase_if(near, [](const net::Found &g) { return !g.code || !g.sameVersion || g.players >= g.maxPlayers; });
                if (near.size() == 1 && sa_net::looksLikeCode(code))
                    return joinTyped(near[0].address, code);
            }
            settings::setState({{"net.joincode", code}});
            sayBelow(net::lookUpCode(code));
        }
        void askCode()
        {
            textform::Form f;
            f.title = TR_NOOP("Join with a code");
            f.note = TR_NOOP("The twelve letters your friend sent you. You see whose game it is before you join.");
            f.saveLabel = TR_NOOP("Continue");
            f.fields = {{TR_NOOP("Join code"), settings::state("net.joincode"), 20}};
            f.onSave = [](const std::vector<std::string> &v) { lookUp(v[0]); };
            openJoinForm(std::move(f), "");
        }
        // why a guest with a code is not in yet; nullptr: nothing to say
        const char *meetingLine(sa_net::Meeting m)
        {
            switch (m)
            {
            case sa_net::Meeting::Asking: return TR_NOOP("Looking for the game...");
            case sa_net::Meeting::Silent: return TR_NOOP("The meeting point does not answer. Invites, addresses and Tailscale work without it.");
            case sa_net::Meeting::NoGame: return TR_NOOP("No game with this code is open now. The host has to press Start the game for others first. A code runs out after an hour: then ask for the new one.");
            case sa_net::Meeting::Waiting: return TR_NOOP("Waiting for your friend's game...");
            case sa_net::Meeting::Trying: return TR_NOOP("Connecting to your friend's game...");
            case sa_net::Meeting::NoWay: return TR_NOOP("No direct connection between your two networks. A VPN or a security app such as Kaspersky can cause this: pause it and join again. Otherwise use the same Wi-Fi, or Tailscale on both devices.");
            case sa_net::Meeting::OtherVersion: return TR_NOOP("The two games are different versions. Both need the same one.");
            default: return nullptr;
            }
        }
        std::string meetingText(const net::Status &s) // the same with names in it, in the player's language; "": nothing to say
        {
            if (s.meeting == sa_net::Meeting::OtherGame)
                return gametext::trf("This code is for {0}. Start that game to join.", {s.card.game});
            if (s.meeting == sa_net::Meeting::OtherVersion && !s.card.version.empty())
                return gametext::trf("Your friend has version {0}, you have {1}. Both need the same one.", {s.card.version, net::thisVersion()});
            const char *const line = meetingLine(s.meeting);
            return line ? gametext::trs(line) : std::string();
        }
        bool hosting() { return net::status().phase == sa_net::Phase::Hosting; }
        // one step back
        View viewBehind(View v) { return v == View::Explain || v == View::Blocked ? (hosting() ? View::HostSettings : View::Host) : View::Usual; }
        void viewBack() { g_view = viewBehind(g_view); }
        void useOnline(bool on)
        {
            if (g_view == View::Explain)
                viewBack();
            net::chooseFriendsOnline(on);
            // a long code in the same network would be looked up on the internet by whoever types it; the launcher does the same
            if (!on && sa_net::cleanCode(settings::state("net.code")).size() == sa_net::kOpenCodeLetters)
                net::makeOwnCode();
            const std::string code = savedCode();
            if (!code.empty() && net::status().phase == sa_net::Phase::Hosting && net::status().code != sa_net::cleanCode(code))
                sayBelow(net::newCode(code));
        }

        // ---- the rows ----
        using rowpage::Row;
        std::string tagged2(const sa_net::Session::Visitor &v) { return (v.name.empty() ? std::string("?") : v.name) + " " + sa_net::visitorTag(v.who); }
        // What nobody should miss, wherever the code for the internet is shown or used. The launcher has the same sentences.
        const char *const kTheySee = TR_NOOP("Everybody who joins can see your internet address, and you see theirs.");
        void trustRows(std::vector<Row> &r, const char *warning, const char *what)
        {
            r.push_back({Row::Info, warning, "", what, {}, {}, false, Row::None, "", Row::Warning});
            r.push_back({Row::Info, what, "", what, {}, {}, false, Row::None, "", Row::Sentence});
        }
        void shareRows(std::vector<Row> &r) { trustRows(r, TR_NOOP("Share this only with friends you trust"), kTheySee); }
        // once, before a game is open to friends on the internet
        std::vector<Row> explainRows()
        {
            std::vector<Row> r;
            r.push_back({Row::Heading, TR_NOOP("Friends with my code"), "", "", {}, {}});
            trustRows(r, TR_NOOP("Play only with friends you trust"), kTheySee);
            for (const char *line : {TR_NOOP("The address can show your town, but not your name or street."), TR_NOOP("Friends in other homes join with your code alone."),
                                     TR_NOOP("To stop: end the game, or make a new code.")})
                r.push_back({Row::Info, line, "", "", {}, {}, false, Row::None, "", Row::Sentence}); // whole, on as many lines as it takes
            const char *const help = TR_NOOP("A small server, the meeting point, helps your games find each other. It sees your internet address, not your code or your name, and you do not play through it.");
            r.push_back({Row::Action, TR_NOOP("Continue"), "", help, [] { net::rememberExplained(), useOnline(true); }, {}});
            r.push_back({Row::Action, TR_NOOP("Only this network"), "", TR_NOOP("Friends in your Wi-Fi or your VPN, such as Tailscale, can join. Nobody on the internet is asked anything."), [] { useOnline(false); }, {}});
            return r;
        }
        void whoRow(std::vector<Row> &r)
        {
            if (!net::meetKnown())
                return;
            const bool on = net::friendsOnline();
            const auto flip = [on](int) {
                if (!on && !net::onlineExplained())
                    g_view = View::Explain;
                else
                    useOnline(!on);
            };
            r.push_back({Row::Choice, TR_NOOP("Who can find this game?"), on ? TR_NOOP("Friends with my code") : TR_NOOP("Only this network"),
                         on ? TR_NOOP("Friends anywhere join with the code. Whoever joins sees your internet address, and you see theirs.")
                            : TR_NOOP("Your Wi-Fi, and a VPN such as Tailscale. Nobody else gets an answer. For friends in other homes choose Friends with my code."),
                         [flip] { flip(1); }, flip});
        }
        void askRow(std::vector<Row> &r)
        {
            const bool on = net::askFirst();
            const auto flip = [on](int) { net::setAskFirst(!on); };
            r.push_back({Row::Choice, TR_NOOP("Ask me before somebody joins"), on ? TR_NOOP("On") : TR_NOOP("Off"),
                         TR_NOOP("On: who comes for the first time waits until you say yes on this page. Who has been in this game before comes back without asking."), [flip] { flip(1); }, flip});
        }
        void blockedRow(std::vector<Row> &r)
        {
            if (const size_t n = net::blockedPlayers().size())
                r.push_back({Row::Action, TR_NOOP("Blocked players"), std::to_string(n), TR_NOOP("They cannot join your games. The list stays on this device."), [] { g_view = View::Blocked; }, {}});
        }
        std::vector<Row> blockedRows()
        {
            std::vector<Row> r;
            r.push_back({Row::Heading, TR_NOOP("Blocked players"), "", "", {}, {}});
            for (const auto &v : net::blockedPlayers())
                r.push_back({Row::Action, tagged2(v), TR_NOOP("Unblock"), TR_NOOP("This player can join your games again."), [v] { net::unblock(v.who); }, {}});
            r.push_back({Row::Action, TR_NOOP("Back"), "", "", viewBack, {}});
            return r;
        }
        // a row that opens a page of this page
        Row door(const char *label, View to, const char *help, std::string value = {})
        {
            Row r{Row::Action, label, std::move(value), help, [to] { g_view = to; }, {}};
            r.leads = true;
            return r;
        }
        // the game's own games for everybody (San Andreas: the race, the fight, the games of modes/ and of the player's mods)
        bool anyGames() { return !ui::host::mppage::games().empty(); }
        std::vector<Row> gameRows()
        {
            std::vector<Row> r;
            for (const ui::host::mppage::GameRow &m : ui::host::mppage::games())
                r.push_back({Row::Action, m.name, m.value, m.help, [open = m.open] { g_page.leaveToGame(), open(); }, {}});
            return r;
        }
        std::vector<Row> playerRows(const net::Status &s)
        {
            std::vector<Row> r;
            const int p = g_player;
            const uint64_t who = g_playerWho;
            const bool host = s.phase == sa_net::Phase::Hosting;
            r.push_back({Row::Heading, s.people[p].name + (host ? " " + sa_net::visitorTag(who) : ""), "", "", {}, {}});
            const auto voteRow = [&] {
                r.push_back({Row::Action, TR_NOOP("Vote to kick"), "", TR_NOOP("Asks the others, for 30 seconds. More than half must say yes, without this player. Who is kicked can come back after five minutes."),
                             [p, name = g_playerName] { net::startVote(p, name), g_view = View::Usual; }, {}});
            };
            if (!host)
            {
                voteRow();
                r.push_back({Row::Action, TR_NOOP("Back"), "", "", [] { g_view = View::Usual; }, {}});
                return r;
            }
            r.push_back({Row::Action, TR_NOOP("Kick"), "", TR_NOOP("Out now. Can come back after a minute."), [p, who] { net::kickPlayer(p, who, false), g_view = View::Usual; }, {}});
            r.push_back({Row::Action, TR_NOOP("Block"), "", TR_NOOP("Out for good. You can undo it under Blocked players."), [p, who] { net::kickPlayer(p, who, true), g_view = View::Usual; }, {}});
            if (std::count_if(std::begin(s.people), std::end(s.people), [](const net::Person &w) { return w.here; }) >= 3)
                voteRow();
            r.push_back({Row::Action, TR_NOOP("Back"), "", "", [] { g_view = View::Usual; }, {}});
            return r;
        }
        // a guest has typed a code: whose game it is, and a yes before the two games hear of each other
        std::vector<Row> lookUpRows(const net::Status &s)
        {
            std::vector<Row> r;
            if (s.meeting == sa_net::Meeting::Found)
            {
                r.push_back({Row::Heading, s.card.name.empty() ? std::string(TR_NOOP("Join a game")) : tagged("Game of {0}", {s.card.name}), "", "", {}, {}});
                r.push_back({Row::Info, TR_NOOP("Players"), tagged("{0} of {1}", {std::to_string(s.card.players), std::to_string(s.card.maxPlayers)}), "", {}, {}});
                if (s.card.locked)
                    r.push_back({Row::Info, TR_NOOP("The host has locked the game: nobody new gets in now."), "", "", {}, {}});
                trustRows(r, TR_NOOP("Only join people you trust"), TR_NOOP("The other players can see your internet address, and you see theirs."));
                r.push_back({Row::Action, TR_NOOP("Join"), "", ui::host::mppage::joinHelp(), [] { sayBelow(net::joinFound()); }, {}});
                r.back().answer = true;
            }
            else
                r.push_back({Row::Heading, TR_NOOP("Join with a code"), "", "", {}, {}});
            r.push_back({Row::Action, TR_NOOP("Cancel"), "", TR_NOOP("Back to the page. Your friend's game hears nothing of it."), [] { net::forgetLookUp(); }, {}});
            return r;
        }
        void permissionRow(std::vector<Row> &r)
        {
            r.push_back({Row::Action, TR_NOOP("Open the settings"), "", TR_NOOP("Switch the game on under Privacy & Security > Local Network."),
                         [] { if (!ps2control::hiddenMode()) platform::openAddress(sa_net::permissionPage()); }, {}});
        }
        // what to look at, one under the other, and the way to the settings when one of them is a switch there
        void tipRows(std::vector<Row> &r, const sa_net::ReachResult &reach)
        {
            for (const char *tip : sa_net::reachTips(reach))
                r.push_back({Row::Info, tip, "", tip, {}, {}});
            if (reach.what == sa_net::Reach::NoPermission)
                permissionRow(r);
        }
        void checkRows(std::vector<Row> &r)
        {
            const std::string at = settings::state("net.address");
            if (at.empty())
                return;
            if (at != g_checked)
                net::forgetCheck(), g_checked = at;
            const sa_net::ReachResult c = net::checkResult();
            const std::string value = net::checkRuns()            ? std::string(TR_NOOP("Asking..."))
                                      : c.what == sa_net::Reach::Asking ? std::string()
                                      : c.answered() && c.ms > 0  ? tagged("Reached, {0} ms", {std::to_string(c.ms)})
                                      : c.answered()              ? std::string(TR_NOOP("Reached"))
                                                                  : std::string(TR_NOOP("Not reached"));
            r.push_back({Row::Action, TR_NOOP("Check connection"), value, TR_NOOP("Asks the game of your last invite or address whether it can be reached. You do not join."), [] { if (!net::checkRuns()) checkNow(); }, {}, c.good()});
            if (c.what != sa_net::Reach::Asking && !c.good())
            {
                const std::string line = reachText(c);
                r.push_back({Row::Info, line, "", line, {}, {}});
                tipRows(r, c);
            }
        }
        void newCodeRow(std::vector<Row> &r)
        {
            r.push_back({Row::Action, TR_NOOP("New code"), "", TR_NOOP("The old code opens nothing any more. Who is in stays. Send the new one to your friends."),
                         [] {
                             const std::string why = net::newCode(net::makeOwnCode());
                             sayBelow(why.empty() ? TR_NOOP("The code is a new one now.") : why, why.empty());
                         },
                         {}});
        }
        // a host: something keeps friends out, as far as this device can tell
        bool friendsKeptOut(const net::Status &s, bool friendsIn)
        {
            const bool online = net::friendsOnline();
            if (s.notAllowed || (online ? s.meeting != sa_net::Meeting::Open && s.meeting != sa_net::Meeting::Asking : s.keptOut))
                return true;
            if (friendsIn || s.asked)
                return false;
            return s.online == sa_net::Online::No || (s.online == sa_net::Online::MobileOnly && !online) || s.firewall == sa_net::Firewall::Blocked ||
                   s.firewall == sa_net::Firewall::Partly || s.firewall == sa_net::Firewall::NotAsked;
        }
        // whether friends get through to this device
        void reachableRows(std::vector<Row> &r, const net::Status &s, bool friendsIn)
        {
            if (net::friendsOnline())
            {
                r.push_back({Row::Info, TR_NOOP("Friends in other homes"), s.meeting == sa_net::Meeting::Open ? TR_NOOP("Can join with the code") : s.meeting == sa_net::Meeting::Asking ? TR_NOOP("One moment...") : TR_NOOP("No answer"),
                             s.meeting == sa_net::Meeting::Open ? TR_NOOP("They type the code under Join with a code.") : TR_NOOP("The meeting point does not answer. Invites, addresses and Tailscale work without it."), {}, {}, s.meeting == sa_net::Meeting::Open,
                             s.meeting == sa_net::Meeting::Open ? Row::Green : s.meeting == sa_net::Meeting::Asking ? Row::Grey : Row::Red});
            }
            const char *const label = TR_NOOP("Can friends reach you?");
            const auto windows = [&r] {
                r.push_back({Row::Action, TR_NOOP("Open Windows' firewall page"), "", TR_NOOP("Find this game in the list there and tick it for private and public networks. The game changes nothing itself."),
                             [] { if (!ps2control::hiddenMode()) sa_net::openFirewallPage(); }, {}});
            };
            if (s.notAllowed)
            {
                r.push_back({Row::Info, label, TR_NOOP("No, the game is not allowed"), TR_NOOP("This device does not let the game use the local network, so friends at home get no answer."), {}, {}});
                return permissionRow(r);
            }
            if (!net::friendsOnline() && s.keptOut)
                r.push_back({Row::Info, TR_NOOP("From the internet"), TR_NOOP("Kept out"), TR_NOOP("Somebody outside your network has asked and got no answer. If that is a friend, choose Friends with my code."), {}, {}});
            if (friendsIn || s.asked)
                return r.push_back({Row::Info, label, TR_NOOP("Yes"), TR_NOOP("Another device has got through to your game."), {}, {}, true});
            if (s.online == sa_net::Online::No)
                return r.push_back({Row::Info, label, TR_NOOP("No network"), TR_NOOP("Connect to a network first."), {}, {}});
            if (s.online == sa_net::Online::MobileOnly)
                return r.push_back({Row::Info, label, TR_NOOP("Only mobile data"), TR_NOOP("Nobody gets in over mobile data. Join a Wi-Fi, open a hotspot for your friends, or use the same VPN, such as Tailscale."), {}, {}});
            if (s.firewall == sa_net::Firewall::Blocked || s.firewall == sa_net::Firewall::Partly)
            {
                r.push_back({Row::Info, label, s.firewall == sa_net::Firewall::Blocked ? TR_NOOP("No, Windows blocks the game") : TR_NOOP("Windows blocks one network"),
                             TR_NOOP("Windows' firewall keeps friends out. It does so when its question was answered with Cancel."), {}, {}});
                return windows();
            }
            if (s.firewall == sa_net::Firewall::NotAsked)
            {
                r.push_back({Row::Info, label, TR_NOOP("Not allowed yet"), TR_NOOP("Windows asks once whether to allow the game. The question can be behind the game's window. Press Allow."), {}, {}});
                return windows();
            }
            r.push_back({Row::Info, label, TR_NOOP("Nobody has asked yet"),
                         TR_NOOP("It says Yes when a friend's device gets through. If a friend tries and it stays like this: the same Wi-Fi for both, no guest Wi-Fi, or the same VPN."), {}, {}});
        }
        // what the host chooses for everybody, before and during the game
        void ruleRows(std::vector<Row> &r)
        {
            const uint8_t offered = core::host::net::rules();
            const bool trainer = net::hostAllowsTrainer(), hurt = net::hostAllowsHurting(), map = net::hostOpensMap();
            const auto flipTrainer = [=](int) { net::chooseRules(!trainer, hurt, map); };
            const auto flipHurt = [=](int) { net::chooseRules(trainer, !hurt, map); };
            const auto flipMap = [=](int) { net::chooseRules(trainer, hurt, !map); };
            if (offered & sa_net::NoTrainer)
                r.push_back({Row::Choice, TR_NOOP("Trainer and cheats"), trainer ? TR_NOOP("Allowed") : TR_NOOP("Off for everybody"),
                         TR_NOOP("Off: nobody can use the trainer or the game's cheat codes, you included. Mods keep working."), [=] { flipTrainer(1); }, flipTrainer});
            if (offered & sa_net::PlayersHurt)
                r.push_back({Row::Choice, TR_NOOP("Players can hurt each other"), hurt ? TR_NOOP("On") : TR_NOOP("Off"),
                         TR_NOOP("On: bullets, fists, explosions and cars hurt the other players. God mode still protects whoever uses it."), [=] { flipHurt(1); }, flipHurt});
            if (offered & sa_net::WholeMap)
                r.push_back({Row::Choice, TR_NOOP("Whole map open"), map ? TR_NOOP("On") : TR_NOOP("Off"),
                         TR_NOOP("On: everybody can go to every city while you play together, without roadblocks and police. Nobody's own game or save changes."), [=] { flipMap(1); }, flipMap});
        }
        // [bully] everybody has the host's people and cars. Before the game starts it can be chosen, then it stays
        void streetsRow(std::vector<Row> &r, const net::Status &s)
        {
            if (!net::streetsOffered())
                return;
            const char *const label = TR_NOOP("Share people and cars");
            if (s.phase == sa_net::Phase::Hosting || s.phase == sa_net::Phase::Joined)
                return r.push_back({Row::Info, label, s.choices & sa_net::SharedStreets ? TR_NOOP("On") : TR_NOOP("Off"),
                                    s.phase == sa_net::Phase::Joined ? TR_NOOP("The host chooses this.") : TR_NOOP("Chosen under Host a game, before the game starts. It stays until the game ends."), {}, {}});
            const auto flip = [on = net::hostSharesStreets()](int) { net::shareStreets(!on); };
            r.push_back({Row::Choice, label, net::hostSharesStreets() ? TR_NOOP("On") : TR_NOOP("Off"), TR_NOOP("Everyone sees the same people and cars. Off: each game has its own."), [flip] { flip(1); }, flip});
        }
        // ---- not connected: the first page, and what is behind "Host a game" and "More" ----
        void startRows(std::vector<Row> &r)
        {
            r.push_back({Row::Action, TR_NOOP("Paste invite"), "", TR_NOOP("Copy the host's message first. This reads the address and the code out of it and joins."), pasteInvite, {}});
            if (net::meetKnown())
                r.push_back({Row::Action, TR_NOOP("Join with a code"), "", TR_NOOP("For a friend in another home who plays with Friends with my code: the twelve letters are enough."), askCode, {}});
            r.push_back(door(TR_NOOP("Host a game"), View::Host, TR_NOOP("Who can join, how many, and the rules.")));
            r.push_back(door(TR_NOOP("More"), View::More, TR_NOOP("Your name, joining by address, and a test of the connection.")));
            r.push_back({Row::Heading, TR_NOOP("Games nearby"), "", "", {}, {}}); // last: the list grows, and nothing else moves for it
            const std::vector<net::Found> found = net::foundGames();
            if (found.empty())
                r.push_back({Row::Info, TR_NOOP("Looking for games in your network..."), "", TR_NOOP("Games on the same Wi-Fi or cable network show up here by themselves."), {}, {}});
            for (const net::Found &g : found)
            {
                const bool full = g.players >= g.maxPlayers;
                const std::string note = !g.sameVersion ? std::string(TR_NOOP("Another version")) : full ? std::string(TR_NOOP("Full"))
                                         : g.code ? tagged("{0} of {1}, with a code", {std::to_string(g.players), std::to_string(g.maxPlayers)})
                                                  : tagged("{0} of {1}", {std::to_string(g.players), std::to_string(g.maxPlayers)});
                r.push_back({Row::Action, g.name.empty() ? g.address : tagged("Game of {0}", {g.name}), note, ui::host::mppage::joinHelp(),
                             [g, full] {
                                 if (!g.sameVersion)
                                     return sayBelow("The two games are different versions. Both need the same one.");
                                 if (full)
                                     return sayBelow("The game is full.");
                                 g.code ? askCodeOf(g) : sayBelow(net::joinGame(g.address, ""));
                             },
                             {}, g.sameVersion && !full});
            }
        }
        std::vector<Row> moreRows()
        {
            std::vector<Row> r;
            r.push_back({Row::Action, TR_NOOP("Your name"), net::ownName(), TR_NOOP("The others see it over your head."), askName, {}});
            r.push_back({Row::Action, TR_NOOP("Join by address"), "", TR_NOOP("For a game that is not found by itself: type the address the host sees on this page."), askAddress, {}});
            checkRows(r);
            return r;
        }
        std::vector<Row> hostRows(const net::Status &s)
        {
            std::vector<Row> r;
            const int n = savedPlayers();
            const int kChoices = net::mostPlayers() - 1; // 2 and up
            const auto players = [n, kChoices](int d) { settings::setState({{"net.players", std::to_string(2 + (n - 2 + d + kChoices) % kChoices)}}); };
            const std::string code = savedCode();
            whoRow(r);
            if (net::friendsOnline())
                shareRows(r);
            if (!code.empty()) // [shared] Join code Off: there is none to send
                r.push_back({Row::Info, TR_NOOP("Nobody can join yet. Start the game for others first, then send the code."), "", "", {}, {}, false, Row::None, "", Row::Sentence}); // [bully] the code below looked as if it were good already
            r.push_back({Row::Action, TR_NOOP("Start the game for others"), "", TR_NOOP("You keep playing as always. Others can join while your game runs."),
                         [n, code] {
                             const std::string why = net::hostGame(n, code);
                             sayBelow(why);
                             if (why.empty())
                                 g_view = View::Invite; // the next thing to do
                         },
                         {}});
            r.push_back({Row::Heading, TR_NOOP("Who may join"), "", "", {}, {}});
            r.push_back({Row::Choice, TR_NOOP("Players"), std::to_string(n), net::mostPlayers() > sa_net::kUsualPlayers ? TR_NOOP("How many can play, you included. Four is the usual choice. 5 to 8 ask more of the host: a fast line and a strong device.") : TR_NOOP("How many can play, you included."), [players] { players(1); }, players});
            const auto flip = [code](int) { code.empty() || net::friendsOnline() ? void(net::makeOwnCode()) : settings::setState({{"net.code", "off"}}); };
            r.push_back({Row::Choice, TR_NOOP("Join code"), code.empty() ? std::string(TR_NOOP("Off")) : net::shownCode(code),
                         TR_NOOP("Only who has the code can join, and nobody else can read along. Off: everybody in your network can join. Off and on makes a new code."), [flip] { flip(1); }, flip});
            if (!code.empty())
                r.back().note = gametext::trs(TR_NOOP("Works once you have started"));
            askRow(r);
            blockedRow(r);
            if (core::host::net::rules())
                r.push_back({Row::Heading, TR_NOOP("Rules"), "", "", {}, {}});
            ruleRows(r);
            streetsRow(r, s);
            return r;
        }
        // a vote to kick that runs: everybody but the one it is about answers here
        void voteRows(std::vector<Row> &r, const net::Status &s)
        {
            if (!s.voteNote.empty())
                r.push_back({Row::Info, s.voteNote, "", "", {}, {}, false, Row::None, "", Row::Sentence});
            if (!s.vote.id)
                return;
            r.push_back({Row::Heading, TR_NOOP("Vote to kick"), "", "", {}, {}});
            const std::string left = tagged("{0} seconds", {std::to_string(s.voteLeft)});
            if (s.vote.target == s.id)
            {
                r.push_back({Row::Info, TR_NOOP("The others vote whether to kick you"), left, TR_NOOP("You have no vote in this one."), {}, {}});
                return;
            }
            r.push_back({Row::Info, tagged("{0} wants to kick {1}.", {s.vote.byName, s.vote.targetName}), left, TR_NOOP("More than half must say yes. No answer is a no."), {}, {}});
            if (s.vote.said)
                r.push_back({Row::Info, TR_NOOP("You have voted"), "", TR_NOOP("More than half must say yes. No answer is a no."), {}, {}});
            else
                for (const bool yes : {true, false})
                    r.push_back({Row::Action, tagged(yes ? "Yes, kick {0}" : "No, {0} stays", {s.vote.targetName}), "", TR_NOOP("Who is kicked by a vote can come back after five minutes."), [id = s.vote.id, yes] { net::sayVote(id, yes); }, {}});
        }
        // what waits for an answer: on top of every page
        void urgentRows(std::vector<Row> &r, const net::Status &s)
        {
            voteRows(r, s);
            if (s.asking.size() != g_asking)
                g_asking = s.asking.size(), g_askedAt = ImGui::GetTime();
            if (!s.asking.empty())
                r.push_back({Row::Heading, TR_NOOP("Somebody wants to join"), "", "", {}, {}});
            for (const auto &v : s.asking)
            {
                r.push_back({Row::Action, tagged("Let {0} in", {tagged2(v)}), "", TR_NOOP("You and this player see each other's network address. Is it really your friend? The four signs behind the name stay the same for one player."), [v] { if (ImGui::GetTime() - g_askedAt > 0.8) net::answerVisitor(v.who, true); }, {}}); // not with a press that was meant for something else
                r.push_back({Row::Action, tagged("Not {0}", {tagged2(v)}), "", TR_NOOP("This player reads that you said no, and can ask again in two minutes."), [v] { net::answerVisitor(v.who, false); }, {}});
            }
        }
        // dup-ok: the rows of this page; the other file builds the rows of its own page
        void sessionRows(std::vector<Row> &r, const net::Status &s)
        {
            if (const std::string code = settings::state("net.joincode"); s.phase == sa_net::Phase::Joining && s.reach.what != sa_net::Reach::Asking && s.meeting == sa_net::Meeting::Off &&
                                                                          net::meetKnown() && sa_net::cleanCode(code).size() == sa_net::kOpenCodeLetters)
                r.push_back({Row::Action, TR_NOOP("Try over the internet"), "", TR_NOOP("Looks for the game with the code alone. You see whose game it is before you join."), [code] { net::leaveGame(), lookUp(code); }, {}});
            if (s.phase == sa_net::Phase::Joining && s.reach.what != sa_net::Reach::Asking && !sa_net::reachTips(s.reach).empty())
                r.push_back({Row::Heading, TR_NOOP("What to check"), "", "", {}, {}}), tipRows(r, s.reach);
            const auto gamesOwn = [&r](const std::vector<ui::host::mppage::GameRow> &rows, bool leave) {
                for (const ui::host::mppage::GameRow &m : rows)
                    r.push_back({Row::Action, m.name, m.value, m.help, [open = m.open, leave] {
                                     if (leave)
                                         g_page.leaveToGame();
                                     open();
                                 }, {}});
            };
            int others = 0;
            if (s.id < 0) // not in yet
                r.push_back({Row::Action, TR_NOOP("Your name"), net::ownName(), TR_NOOP("The others see it over your head."), askName, {}});
            else
                r.push_back({Row::Heading, TR_NOOP("Players"), "", "", {}, {}});
            for (int p = 0; p < sa_net::kMaxPlayers; ++p)
            {
                const net::Person &w = s.people[p];
                if (!w.here)
                    continue;
                others += p != s.id;
                const bool mine = s.phase == sa_net::Phase::Hosting && w.who != 0; // a guest of this host
                const std::string gameSays = p == s.id ? std::string() : ui::host::mppage::whereabouts(p);
                const std::string where = p == s.id     ? std::string(TR_NOOP("You"))
                                          : !gameSays.empty() ? gameSays
                                          : w.riding    ? std::string(TR_NOOP("In your car"))
                                          : w.away >= 0 ? tagged("{0} m away", {std::to_string(static_cast<int>(w.away + 0.5f))})
                                                        : std::string(TR_NOOP("Not in the streets"));
                // how the connection is, in a colour and in words
                const auto lined = [&](Row row) {
                    const char *const word = w.line == net::Person::Good ? TR_NOOP("good connection") : w.line == net::Person::Slow ? TR_NOOP("slow connection") : w.line == net::Person::Silent ? TR_NOOP("no answer") : "";
                    row.dot = w.line == net::Person::Good ? Row::Green : w.line == net::Person::Slow ? Row::Yellow : w.line == net::Person::Silent ? Row::Red : Row::None;
                    if (*word)
                        row.note = gametext::trs(where) + ", " + (w.ping >= 0 ? std::to_string(w.ping) + " ms, " : "") +
                                   (w.shownLate >= 0 && w.away >= 0 ? gametext::trf("shown {0} ms late", {std::to_string(w.shownLate)}) + ", " : "") + gametext::trs(word), row.value = row.value == where ? "" : row.value;
                    r.push_back(std::move(row));
                };
                if (p == s.id)
                {
                    lined({Row::Action, w.name, TR_NOOP("Change name"), TR_NOOP("The others see it over your head."), askName, {}, true});
                    r.back().note = r.back().note.empty() ? gametext::trs(where) : r.back().note;
                    continue;
                }
                if (mine)
                {
                    lined({Row::Action, w.name + " " + sa_net::visitorTag(w.who), TR_NOOP("Kick, block"), TR_NOOP("Press to kick or block. The four signs behind the name tell two players with the same name apart."),
                           [p, who = w.who, name = w.name] { g_player = p, g_playerWho = who, g_playerName = name, g_view = View::Player; }, {}});
                }
                else if (p != 0 && s.phase == sa_net::Phase::Joined) // the host cannot be voted out
                {
                    lined({Row::Action, w.name, TR_NOOP("Vote to kick"), TR_NOOP("Press to ask the others whether this player should leave. The host cannot be voted out."),
                           [p, name = w.name] { g_player = p, g_playerWho = 0, g_playerName = name, g_view = View::Player; }, {}});
                }
                else
                    lined({Row::Info, w.name, where, gameSays.empty() ? TR_NOOP("The radar and the map show the others. Next to a friend's car, the button that enters cars takes you along.")
                                                                      : TR_NOOP("The radar and the map show the others."), {}, {}});
                gamesOwn(ui::host::mppage::rowsAbout(p), true);
            }
            if (s.id >= 0)
                gamesOwn(ui::host::mppage::ownRows(), false);
            if (s.phase == sa_net::Phase::Hosting)
            {
                if (friendsKeptOut(s, others > 0))
                    reachableRows(r, s, others > 0);
                // (a code for the internet only stands where its warning does)
                r.push_back(door(TR_NOOP("Invite a friend"), View::Invite, TR_NOOP("The code, and a message to send."), s.code.empty() || net::friendsOnline() ? std::string() : net::shownCode(s.code)));
            }
            if (s.phase != sa_net::Phase::Joining && anyGames())
                r.push_back(door(TR_NOOP("Race, fight and more"), View::Games, TR_NOOP("Everybody gets an invitation and can say no.")));
            if (s.phase == sa_net::Phase::Hosting)
                r.push_back(door(TR_NOOP("Host settings"), View::HostSettings, TR_NOOP("Who may join, and what is allowed.")));
            else if (s.phase == sa_net::Phase::Joined && core::host::net::rules())
                r.push_back(door(TR_NOOP("Rules"), View::Rules, TR_NOOP("The host chooses them.")));
            const bool ask = others > 0 && ImGui::GetTime() > g_leaveUntil;
            r.push_back({Row::Action, s.phase == sa_net::Phase::Hosting ? TR_NOOP("End the game") : TR_NOOP("Leave the game"), ask ? "" : others ? TR_NOOP("Press again") : "",
                         s.phase == sa_net::Phase::Hosting ? TR_NOOP("Ends it for everybody. Each player goes on alone.") : TR_NOOP("You go on alone in your own world."),
                         [ask] {
                             if (ask)
                                 g_leaveUntil = ImGui::GetTime() + 3.0;
                             else
                                 net::leaveGame(), sayBelow("");
                         },
                         {}});
        }
        std::vector<Row> inviteRows(const net::Status &s)
        {
            std::vector<Row> r;
            const bool online = net::friendsOnline() && !s.code.empty();
            if (online)
                shareRows(r);
            if (platform::shareIsSheet())
                r.push_back({Row::Action, TR_NOOP("Share invite"), "", TR_NOOP("Sends the same message with an app of your phone."), shareInvite, {}});
            r.push_back({Row::Action, TR_NOOP("Copy invite"), "", TR_NOOP("Your addresses and the join code in one message. Send it to your friends: they press Paste invite."), inviteToClipboard, {}});
            if (online)
            {
                r.push_back({Row::Action, TR_NOOP("Join code"), net::shownCode(s.code), TR_NOOP("Press to copy it. A friend types it under Join with a code, or in the launcher under Multiplayer, Join."),
                             [code = net::shownCode(s.code)] { toClipboard(code), sayBelow(TR_NOOP("The code is copied. Send it to your friends."), true); }, {}});
                if (const int left = net::ownCodeLeft(); left >= 0)
                    r.back().note = gametext::trf("good for {0} min", {std::to_string(std::max(1, (left + 59) / 60))});
            }
            else
                r.push_back({Row::Info, TR_NOOP("Join code"), s.code.empty() ? std::string(TR_NOOP("Off")) : net::shownCode(s.code), TR_NOOP("Tell it to the people you play with."), {}, {}});
            if (!s.code.empty())
                newCodeRow(r);
            r.push_back({Row::Heading, TR_NOOP("Connection"), "", "", {}, {}});
            reachableRows(r, s, std::count_if(std::begin(s.people), std::end(s.people), [](const net::Person &p) { return p.here; }) > 1);
            const char *const help = TR_NOOP("In the same network your game is found by itself. Over the internet a VPN such as Tailscale or ZeroTier puts both in one network.");
            if (s.addresses.empty() && s.vpnAddresses.empty())
                r.push_back({Row::Info, TR_NOOP("Your address"), TR_NOOP("No network"), help, {}, {}});
            for (size_t i = 0; i < s.addresses.size(); ++i)
                r.push_back({Row::Info, i ? TR_NOOP("In another network") : TR_NOOP("Your address"), s.addresses[i],
                             s.addresses.size() > 1 ? TR_NOOP("This device is in more than one network. Friends need the address of the one they are in too, such as your hotspot.") : help, {}, {}});
            for (const std::string &a : s.vpnAddresses)
                r.push_back({Row::Info, TR_NOOP("In your VPN"), a, TR_NOOP("For friends in the same VPN, such as Tailscale. They type it under Join by address: games in a VPN are not found by themselves."), {}, {}});
            return r;
        }
        std::vector<Row> hostSettingRows(const net::Status &s)
        {
            std::vector<Row> r;
            r.push_back({Row::Heading, TR_NOOP("Who may join"), "", "", {}, {}});
            whoRow(r);
            const auto lock = [on = s.locked](int) { net::lockGame(!on); };
            r.push_back({Row::Choice, TR_NOOP("Lock the game"), s.locked ? TR_NOOP("On") : TR_NOOP("Off"), TR_NOOP("On: nobody new gets in. Who has been in this game can come back."), [lock] { lock(1); }, lock});
            askRow(r);
            blockedRow(r);
            if (core::host::net::rules())
                r.push_back({Row::Heading, TR_NOOP("Rules"), "", "", {}, {}});
            ruleRows(r);
            streetsRow(r, s);
            return r;
        }
        std::vector<Row> rulesOfHostRows(const net::Status &s)
        {
            std::vector<Row> r;
            const uint8_t offered = core::host::net::rules();
            if (offered & sa_net::NoTrainer)
                r.push_back({Row::Info, TR_NOOP("Trainer and cheats"), s.rules & sa_net::NoTrainer ? TR_NOOP("Off for everybody") : TR_NOOP("Allowed"), TR_NOOP("The host chooses this."), {}, {}});
            if (offered & sa_net::PlayersHurt)
                r.push_back({Row::Info, TR_NOOP("Players can hurt each other"), s.rules & sa_net::PlayersHurt ? TR_NOOP("On") : TR_NOOP("Off"), TR_NOOP("The host chooses this."), {}, {}});
            if (offered & sa_net::WholeMap)
                r.push_back({Row::Info, TR_NOOP("Whole map open"), s.rules & sa_net::WholeMap ? TR_NOOP("On") : TR_NOOP("Off"), TR_NOOP("The host chooses this."), {}, {}});
            streetsRow(r, s);
            return r;
        }
        // a search for a code is on, also one the launcher began
        bool lookedUp(const net::Status &s)
        {
            if (s.phase == sa_net::Phase::Hosting || s.phase == sa_net::Phase::Joining || s.phase == sa_net::Phase::Joined)
                return false;
            return s.meeting == sa_net::Meeting::Asking || s.meeting == sa_net::Meeting::Found || s.meeting == sa_net::Meeting::NoGame || s.meeting == sa_net::Meeting::Silent ||
                   s.meeting == sa_net::Meeting::OtherVersion || s.meeting == sa_net::Meeting::OtherGame;
        }
        // a page whose reason has gone (the game has ended, the player has left) gives way to the first one
        bool still(View v, const net::Status &s)
        {
            const bool host = s.phase == sa_net::Phase::Hosting, joined = s.phase == sa_net::Phase::Joined, out = !host && !joined && s.phase != sa_net::Phase::Joining && !lookedUp(s);
            switch (v)
            {
            case View::Player:
                return (host || joined) && s.people[g_player].here && s.people[g_player].who == g_playerWho && (g_playerWho || s.people[g_player].name == g_playerName);
            case View::Blocked: return !net::blockedPlayers().empty();
            case View::Host:
            case View::More: return out;
            case View::Invite:
            case View::HostSettings: return host;
            case View::Games: return (host || joined) && anyGames();
            case View::Rules: return joined && core::host::net::rules();
            default: return true;
            }
        }
        std::vector<Row> rowsOf(const net::Status &s)
        {
            if (!still(g_view, s))
                g_view = View::Usual;
            if (g_view == View::Explain)
                return explainRows();
            if (g_view == View::Usual && lookedUp(s))
                return lookUpRows(s);
            std::vector<Row> r;
            const bool in = s.phase == sa_net::Phase::Hosting || s.phase == sa_net::Phase::Joined || s.phase == sa_net::Phase::Joining;
            if (in)
                urgentRows(r, s);
            const auto with = [&r](std::vector<Row> more) { return r.insert(r.end(), more.begin(), more.end()), std::move(r); };
            switch (g_view)
            {
            case View::Player: return with(playerRows(s));
            case View::Blocked: return with(blockedRows());
            case View::Host: return with(hostRows(s));
            case View::More: return with(moreRows());
            case View::Invite: return with(inviteRows(s));
            case View::HostSettings: return with(hostSettingRows(s));
            case View::Games: return with(gameRows());
            case View::Rules: return with(rulesOfHostRows(s));
            default: break;
            }
            in ? sessionRows(r, s) : startRows(r);
            return r;
        }
        // the page's own name, in the header; nullptr: a question, with its heading in the rows
        const char *headerName(View v)
        {
            static const std::map<View, const char *> names = {
                {View::Host, TR_NOOP("Host a game")},           {View::More, TR_NOOP("More")},
                {View::Invite, TR_NOOP("Invite a friend")},     {View::HostSettings, TR_NOOP("Host settings")},
                {View::Games, TR_NOOP("Race, fight and more")}, {View::Rules, TR_NOOP("Rules")},
            };
            const auto it = names.find(v);
            return it == names.end() ? nullptr : it->second;
        }
        // the touch controls' button (platform/touch, only while the player plays with others): opens the page over the game, closes it again
        void touchButton()
        {
            static int left = 0; // pictures to wait for the menu in front: what closes can bring back what was behind it
            if (input::takeRequest(input::Request::Multiplayer) && !ui::textform::blocksKeys()) // (a form is in the player's hands)
            {
                if (g_page.shown())
                    return g_page.leaveToGame();
                left = 30;
            }
            if (left <= 0)
                return;
            --left;
            bool clear = true;
            for (const ui::overlay::Info &i : ui::overlay::all())
                if (i.isOpen())
                    clear = false, i.close();
            if (clear)
                left = 0, g_page.show(false);
        }
        std::string headLine(const net::Status &s, ImU32 &col)
        {
            const th::Palette &P = th::palette();
            int n = 0;
            for (const net::Person &p : s.people)
                n += p.here;
            col = P.green;
            if (g_view == View::Explain || (lookedUp(s) && s.meeting == sa_net::Meeting::Found))
                return col = P.text, gametext::trs(g_view == View::Explain ? TR_NOOP("Please read this once.") : TR_NOOP("Do you want to join this game?"));
            if (lookedUp(s))
                return col = P.text, meetingLine(s.meeting) || s.meeting == sa_net::Meeting::OtherGame ? meetingText(s) : gametext::trs(TR_NOOP("Looking for the game..."));
            if (!s.asking.empty())
                return gametext::trf("{0} wants to join. Say yes or no below.", {tagged2(s.asking[0])});
            switch (s.phase)
            {
            case sa_net::Phase::Hosting:
                return ui::host::mppage::missionsHeld() ? gametext::trf("Your game is open. {0} of {1} players. No missions while you play together.", {std::to_string(n), std::to_string(s.maxPlayers)})
                                            : gametext::trf("Your game is open. {0} of {1} players.", {std::to_string(n), std::to_string(s.maxPlayers)});
            case sa_net::Phase::Joined:
                return ui::host::mppage::missionsHeld() ? gametext::trf("You are in. {0} ms. No missions while you play together.", {std::to_string(static_cast<int>(std::max(0.0, s.ping) + 0.5))})
                                            : gametext::trf("You are in. {0} ms.", {std::to_string(static_cast<int>(std::max(0.0, s.ping) + 0.5))});
            case sa_net::Phase::Joining:
                if (s.waitsForYes)
                    return col = P.text, net::waitingLine(s.hostName);
                if (const std::string line = meetingText(s); !line.empty())
                    return col = P.text, line;
                if (s.reach.what != sa_net::Reach::Asking)
                    return col = P.text, gametext::trs(reachText(s.reach)) + " " + gametext::trs("It keeps trying.");
                return col = P.text, s.lost ? gametext::trs("Connection lost, looking for the host...") : gametext::trs("Joining...");
            case sa_net::Phase::Ended:
                if (s.meeting == sa_net::Meeting::NoWay)
                    return col = P.red, gametext::trs(meetingLine(s.meeting));
                if (!s.why.empty())
                    return col = P.red, gametext::trs(s.why);
                break;
            default: break;
            }
            if (s.planned)
                return col = P.text, gametext::trs("Multiplayer starts by itself when you are in the game.");
            col = P.dim;
            return gametext::trs("From the moment you host or join, achievements are off until you close the game.");
        }
    }

    bool multiplayerShown() { return g_page.shown(); }
    void showMultiplayer(bool fromSettingsMenu) { g_page.show(fromSettingsMenu); }
    void showMultiplayerFromTab(const std::string &tab) { g_page.showFromTab(tab); }
    void install()
    {
        g_page.install([](const std::string &verb, const std::string &rest, const ps2control::Reply &reply) {
            if (verb == "explained") // tests
                return net::rememberExplained(), reply("ok"), true;
            if (verb != "clip") // the hidden run's own clipboard: set it, or read it
                return false;
            std::string line = testClipboard(rest);
            std::replace(line.begin(), line.end(), '\n', ' ');
            reply(rest.empty() ? "ok " + line : "ok");
            return true;
        });
    }

    void draw()
    {
        touchButton();
        closeJoinForm();
        g_page.draw([](bool opened) {
            if (opened)
                g_leaveUntil = 0.0, g_view = View::Usual, g_asking = 0;
            const net::Status s = net::status();
            rowpage::Content c;
            c.head = headLine(s, c.headColour);
            c.rows = rowsOf(s);
            const bool asks = g_view == View::Usual && lookedUp(s);
            c.title = headerName(g_view);
            c.view = asks ? -1 : static_cast<int>(g_view);
            c.question = c.view && !c.title;
            if (c.view)
                c.back = [] { g_view != View::Usual ? viewBack() : net::forgetLookUp(); };
            c.state = "view=" + std::to_string(c.view) + " phase=" + std::to_string(static_cast<int>(s.phase)) + " ";
            return c;
        });
    }
}
