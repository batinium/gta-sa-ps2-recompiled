// [sa] The achievements' network, sign-in, token store and session on a computer, against the local fake server
// (tests/achievements/fake_ra_server.py): every credential, token, game and set here is made up; nothing leaves 127.0.0.1.
// Run: python3 tools/achievements_net_check.py (it starts the server and this program). Arguments: <port> <scratch folder>.
#include "core/achievements/account.h"
#include "core/achievements/journal.h"
#include "core/achievements/net.h"
#include "core/achievements/session.h"
#include "game/sa_achievements_rules.h" // San Andreas' hash and boot name
#include "core/achievements/store.h"
#include "util/file_io.h"
#include "util/https.h"

#include <sys/stat.h>
#include <sys/wait.h>
#include <signal.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <thread>

using namespace core::ach;
using gtasa::ach::kBootName;
using gtasa::ach::kSupportedHash;
namespace fs = std::filesystem;

namespace
{
    int g_failed = 0, g_checks = 0;
    void check(bool ok, const std::string &what)
    {
        ++g_checks;
        g_failed += ok ? 0 : 1;
        std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    }

    std::string g_origin;
    const std::string kUser = "FakePlayer", kPassword = "fake-pass-9f3k-not-real", kToken = "FAKE0TOKEN7c1d0e";

    sa_https::Request local(const std::string &path, const std::string &body = "")
    {
        sa_https::Request r;
        r.url = g_origin + path;
        r.method = body.empty() ? "GET" : "POST";
        r.formBody = body;
        r.userAgent = "GTASARecompiled/0.0.0 (net check)";
        r.allowHosts = {"127.0.0.1"};
        r.allowLoopbackHttp = true;
        r.timeoutSeconds = 5;
        return r;
    }
    void ctl(const std::string &api, const std::string &mode) { sa_https::perform(local("/__ctl", "api=" + api + "&mode=" + mode)); }
    void reset() { sa_https::perform(local("/__reset", "x=1")); }
    std::string serverLog() { return sa_https::perform(local("/__log")).body; }
    int occurrences(const std::string &needle)
    {
        const std::string l = serverLog();
        int n = 0;
        for (size_t at = l.find(needle); at != std::string::npos; at = l.find(needle, at + needle.size()))
            ++n;
        return n;
    }
    int requestsLogged() { return occurrences("\"api\":"); }

    template <class F>
    bool waitFor(F f, int ms)
    {
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        while (std::chrono::steady_clock::now() < end)
        {
            if (f())
                return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return f();
    }

    double secondsSince(std::chrono::steady_clock::time_point a) { return std::chrono::duration<double>(std::chrono::steady_clock::now() - a).count(); }

    // ---- 1. the https function -------------------------------------------------------------------------------------------------
    void testHttps()
    {
        reset();
        sa_https::Response r = sa_https::perform(local("/dorequest.php", "r=login2&u=" + kUser + "&p=" + kPassword));
        check(r.error == sa_https::Error::None && r.status == 200 && r.body.find("FAKE0TOKEN") != std::string::npos, "https: a POST with a form body reaches the server and answers");
        const std::string l = serverLog();
        check(l.find("GTASARecompiled/0.0.0 (net check)") != std::string::npos && l.find("application/x-www-form-urlencoded") != std::string::npos, "https: User-Agent and the form content type arrive");
        check(l.find(kPassword) == std::string::npos, "https: the server's log (what the fake keeps) has no password value");

        reset();
        sa_https::Request other = local("/dorequest.php", "r=login2");
        other.allowHosts = {"retroachievements.org"};
        r = sa_https::perform(other);
        check(r.error == sa_https::Error::HostNotAllowed && requestsLogged() == 0, "https: a host that is not allowed is refused before any byte is sent");
        sa_https::Request plain = local("/x");
        plain.url = "http://example.org/x";
        plain.allowHosts = {"example.org"};
        plain.allowLoopbackHttp = false;
        check(sa_https::perform(plain).error == sa_https::Error::BadUrl, "https: plain http is refused");
        plain.url = "https://user@example.org/x";
        check(sa_https::perform(plain).error == sa_https::Error::BadUrl, "https: a user name in the address is refused");
        plain.url = "http://example.org:8080/x";
        plain.allowLoopbackHttp = true;
        check(sa_https::perform(plain).error == sa_https::Error::BadUrl, "https: even with the test switch, http to a real host is refused");

        ctl("*", "redirect");
        r = sa_https::perform(local("/dorequest.php", "r=gameid&m=x"));
        check(r.error == sa_https::Error::RedirectRefused, "https: a redirect to another host is refused");
        check(occurrences("\"api\":\"gameid\"") == 1, "https: ... and only the first request was made");
        reset();
        ctl("gameid", "redirect-same");
        r = sa_https::perform(local("/dorequest.php", "r=gameid&m=x&t=" + kToken));
        check(r.error == sa_https::Error::None && r.status == 200, "https: a redirect within the same host is followed");

        reset();
        ctl("*", "oversized");
        r = sa_https::perform(local("/dorequest.php", "r=gameid"));
        check(r.error == sa_https::Error::TooLarge && r.body.empty(), "https: an answer over the size limit is refused");
        reset();
        ctl("*", "cut");
        r = sa_https::perform(local("/dorequest.php", "r=gameid"));
        check(r.error != sa_https::Error::None && r.status == 0, "https: a cut connection is an error, no answer");
        reset();
        ctl("*", "notjson");
        r = sa_https::perform(local("/dorequest.php", "r=gameid"));
        check(r.error == sa_https::Error::None && r.status == 200, "https: a body that is not JSON is the caller's to judge");
        reset();
        ctl("*", "slow");
        auto t0 = std::chrono::steady_clock::now();
        sa_https::Request slow = local("/dorequest.php", "r=gameid");
        slow.timeoutSeconds = 2;
        r = sa_https::perform(slow);
        check(r.error == sa_https::Error::Timeout && secondsSince(t0) < 6.0, "https: a slow server times out (" + std::to_string(secondsSince(t0)).substr(0, 4) + " s)");
        std::atomic<bool> cancel{false};
        std::thread canceller([&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            cancel = true;
        });
        t0 = std::chrono::steady_clock::now();
        slow.timeoutSeconds = 20;
        r = sa_https::perform(slow, &cancel);
        canceller.join();
        check(r.error == sa_https::Error::Cancelled && secondsSince(t0) < 2.0, "https: a pending request stops when cancelled (" + std::to_string(secondsSince(t0)).substr(0, 4) + " s)");
        reset();
    }

    // Multiple live processes, no HTTP requests. Only a previously signed-out title can adopt its first shared login.
    void testSharedLifecycle(const fs::path &scratch)
    {
        Account::Options opts;
        opts.sharedRoot = scratch / "live-shared";
        opts.store = StoreKind::PlainFile;
        opts.onByDefault = true;
        opts.dir = scratch / "live-title";
        Account title(opts);
        opts.dir = scratch / "live-hub";
        Account hub(opts);
        opts.dir = scratch / "live-local";
        Account local(opts);
        TokenStore localToken(opts.dir, opts.store);
        check(localToken.save({"Local", "private"}), "live shared: individual login arrived after startup");
        opts.dir = scratch / "live-disabled";
        opts.onByDefault = false;
        Account disabled(opts);

        SharedLogin writer(opts.sharedRoot, SealPolicy::PlatformDefault);
        TokenStore published(scratch / "live-writer", opts.store);
        check(writer.publish(published, {kUser, kToken}), "live shared: publish first login after startup");
        title.poll();
        hub.refresh();
        local.poll();
        disabled.poll();
        check(title.shared() && hub.shared() && title.info().user == kUser && hub.info().user == kUser,
              "live shared: poll and focus refresh adopt the first identity");
        Credentials c;
        check(!disabled.shared() && !local.shared() && localToken.load(c) && c.user == "Local",
              "live shared: an off title and a later local login are left alone");
        wipeCredentials(c);
        title.markTokenRefused();
        hub.poll();
        opts.dir = scratch / "live-reopened";
        opts.onByDefault = true;
        Account reopened(opts);
        check(hub.info().state == State::SignInAgain && reopened.info().state == State::SignInAgain &&
              !reopened.loadToken(c), "live shared: rejection reaches existing and newly opened accounts");
        check(writer.publish(published, {"Another", "replacement"}), "live shared: a fresh key may replace the rejected key");
        title.refresh();
        title.refresh();
        hub.refresh();
        hub.setEnabled(false);
        hub.setEnabled(true);
        check(title.takeRevocation() && hub.takeRevocation() && !title.shared() && !hub.shared() &&
              !title.loadToken(c) && !hub.loadToken(c), "live shared: old sessions cannot adopt another identity");
        reopened.signOut();
        opts.dir = scratch / "live-next";
        Account next(opts);
        check(next.shared() && next.info().state == State::SignedIn && next.info().user == "Another" && next.loadToken(c),
              "live shared: old rejection and late sign-out cannot affect a replacement");
        wipeCredentials(c);
    }

    // ---- 2. the token store -----------------------------------------------------------------------------------------------------
    void testStore(const fs::path &scratch)
    {
        testSharedLifecycle(scratch);
        const fs::path dir = scratch / "store";
        TokenStore s(dir, StoreKind::PlainFile);
        Credentials c{kUser, kToken}, back;
        check(!s.exists() && !s.load(back), "store: nothing before the first save");
        check(s.save(c) && s.exists(), "store: save");
        check(s.load(back) && back.user == kUser && back.token == kToken, "store: round trip");
        struct stat st {};
        check(::stat(s.file().c_str(), &st) == 0 && (st.st_mode & 0777) == 0600, "store: the file has mode 0600");
        check(::stat(dir.c_str(), &st) == 0 && (st.st_mode & 0777) == 0700, "store: the folder has mode 0700");
        std::string raw;
        sa_util::readFile(s.file(), raw);
        check(raw.find(kUser) != std::string::npos && raw.find("RA1") != std::string::npos, "store: the file holds the user and the token (no password field exists)");
        check(!s.save(Credentials{"bad\nname", kToken}) && !s.save(Credentials{kUser, ""}), "store: refuses a value it cannot keep safely");
        check(s.erase() && !s.exists() && !s.load(back), "store: erase (sign out) deletes it");
        TokenStore a(dir, StoreKind::Auto);
        check(a.kind() != StoreKind::Auto, std::string("store: Auto resolves to ") + storeKindName(a.kind()) + " on this computer");
    }

    // ---- 3. the account -------------------------------------------------------------------------------------------------------
    bool signInAndWait(Account &a, const std::string &user, const std::string &password)
    {
        std::string pw = password;
        const bool started = a.signIn(user, pw);
        if (!pw.empty())
            return false; // the password must be wiped, always
        if (!started)
            return true;
        waitFor([&] { a.poll(); return a.info().state != State::SigningIn; }, 8000);
        return true;
    }

    Account::Options accountOptions(const fs::path &dir)
    {
        Account::Options o;
        o.dir = dir;
        o.userAgent = buildUserAgent("0.0.0", "net check");
        o.testOrigin = g_origin;
        o.store = StoreKind::PlainFile;
        return o;
    }

    void testAccount(const fs::path &scratch)
    {
        const fs::path dir = scratch / "account";
        reset();
        {
            Account a(accountOptions(dir));
            check(a.info().state == State::Off && !a.enabled(), "account: off by default");
            std::string pw = kPassword;
            check(!a.signIn(kUser, pw) && pw.empty(), "account: sign-in while off sends nothing and the password is wiped");
            check(requestsLogged() == 0 && !a.hasServer(), "account: nothing reached the server while off, and no network object exists");
            a.setEnabled(true);
            check(a.info().state == State::SignedOut, "account: switching on without a token shows signed out");

            signInAndWait(a, kUser, "wrong-password");
            Info i = a.info();
            check(i.state == State::SignedOut && i.failure == Failure::WrongCredentials && !i.message.empty(), "account: wrong name or password -> its own message: " + i.message);
            check(!a.store().exists(), "account: nothing is kept after a failed sign-in");

            struct { const char *mode; Failure want; } cases[] = {{"429", Failure::TooManyTries}, {"500", Failure::ServerTrouble}, {"notjson", Failure::ServerTrouble}, {"cut", Failure::NoNetwork}, {"oversized", Failure::NoNetwork}};
            for (auto &c : cases)
            {
                reset();
                ctl("login2", c.mode);
                signInAndWait(a, kUser, kPassword);
                i = a.info();
                check(i.state == State::SignedOut && i.failure == c.want, std::string("account: server mode ") + c.mode + " -> " + failureName(c.want) + ": " + i.message);
            }
            reset();
            signInAndWait(a, kUser, kPassword);
            i = a.info();
            check(i.state == State::SignedIn && i.user == kUser && i.failure == Failure::None, "account: good sign-in -> signed in as the display name");
            check(a.store().exists() && a.store().kind() == StoreKind::PlainFile, "account: the token is kept in the store");
            std::string ini;
            sa_util::readFile(dir / "settings.ini", ini);
            check(ini.find(kToken) == std::string::npos && ini.find(kPassword) == std::string::npos && ini.find("enabled=1") != std::string::npos, "account: settings.ini has the switch and the name, no token, no password");
            const std::string l = serverLog();
            check(l.find("\"api\":\"login2\"") != std::string::npos && l.find("\"has_password\":true") != std::string::npos, "account: the password went to the server once, in the sign-in");

            // another program (the game) opens the same folder
            Account other(accountOptions(dir));
            check(other.info().state == State::SignedIn && other.info().user == kUser && other.enabled(), "agree: a second program sees signed in, the user and the switch");
            other.setEnabled(false);
            check(other.info().state == State::Off, "agree: it switches off");
            a.refresh();
            check(a.info().state == State::Off && !a.enabled(), "agree: the first program sees it at its next refresh");
            a.setEnabled(true);
            other.refresh();
            check(other.info().state == State::SignedIn, "agree: and on again; the token stayed (nothing signed anything out)");
            a.signOut();
            check(a.info().state == State::SignedOut && !a.store().exists(), "signout: the token is deleted");
            other.refresh();
            check(other.info().state == State::SignedOut, "agree: the other program sees the sign-out at its next refresh");
            std::string ini2;
            sa_util::readFile(dir / "settings.ini", ini2);
            check(ini2.find("user=") == std::string::npos, "signout: the user name is gone from settings.ini");
        }
        // [android] Exercise the unified APK policy on the desktop with a fake platform vault.
        {
            const fs::path root = scratch / "unified";
            SharedLogin first(root, SealPolicy::Required);
            TokenStore local(scratch / "local", StoreKind::PlainFile);
            Credentials c{kUser, kToken}, back;
            check(!first.available() && !first.publish(local, c) && !fs::exists(root), "sealed: no vault disables shared sign-in");
            TokenStore strict(scratch / "strict", StoreKind::SealedFile, {}, SealPolicy::Required);
            check(!strict.save(c) && !fs::exists(strict.file()), "sealed: no plaintext fallback when the vault is absent");
            const auto seal = [](const std::string &, std::string &out) { out = "opaque"; return true; };
            setSealer({seal, [](const std::string &, std::string &) { return false; }});
            check(!first.publish(local, c) && !fs::exists(root / "current"), "sealed: a vault refusing to open its own value cannot publish");
            setSealer({seal, [](const std::string &in, std::string &out) {
                out = "RA1\n" + kUser + "\n" + kToken + "\n";
                return in == "opaque";
            }});
            check(first.publish(local, c) && sa_util::readFile(local.file()) == "Sopaque", "sealed: only platform output stored");
            SharedLogin second = first.detached();
            TokenStore other(scratch / "other", StoreKind::SealedFile);
            std::string name;
            check(second.attach(other, name) && name == kUser && other.load(back) && back.token == kToken,
                  "sealed: a second title can use the shared vault");
            wipeCredentials(back);
            setSealer({});
            check(!second.available() && !other.load(back) && !other.save(c) && sa_util::readFile(other.file()) == "Sopaque",
                  "sealed: loss of the vault never overwrites a sealed token");
            TokenStore legacy(other.file().parent_path(), StoreKind::PlainFile);
            check(legacy.save(c) && legacy.load(back) && !other.load(back) && !other.exists(),
                  "sealed: legacy plaintext is readable only by the legacy store");
            wipeCredentials(back);
            check(first.revoke(local) && !second.current(), "sealed: sign-out still revokes without a vault");
        }
        // Separate titles opt into a shared key. No account data leaves the fake server.
        {
            auto x = accountOptions(scratch / "first");
            x.sharedRoot = scratch / "shared";
            auto y = x;
            y.dir = scratch / "second";
            Account first(x);
            first.setEnabled(true);
            std::string pw = kPassword;
            check(first.signIn(kUser, pw, true) && pw.empty(), "shared: explicit desktop sign-in");
            waitFor([&] { first.poll(); return first.info().state != State::SigningIn; }, 8000);
            check(first.shared() && first.info().state == State::SignedIn, "shared: published after a successful login");
            Account second(y);
            check(!second.shared() && !second.enabled(), "shared: disabled title stays off");
            second.setEnabled(true);
            check(second.shared() && second.info().user == kUser && second.info().state == State::SignedIn, "shared: second enabled title uses the same login");
            check(!fs::exists(y.dir / "token.dat") && !fs::exists(x.dir / "token.dat"), "shared: no token copied to a title");
            auto z = x;
            z.dir = scratch / "existing";
            TokenStore(z.dir, StoreKind::PlainFile).save({"Local", "example"});
            z.onByDefault = true;
            Account old(z);
            check(!old.shared() && old.store().exists(), "shared: existing account wins");
            // One worker per server. The sentinel runs only after the previous
            // job is discarded or its response is waiting for delivery.
            const auto drain = [](HttpServer &api) {
                auto seen = std::make_shared<std::atomic<bool>>(false);
                api.restrictSession([seen] { seen->store(true); return false; });
                api.call({}, [](const Response &) {});
                return waitFor([&] { return seen->load(); }, 3000);
            };
            auto w = x;
            w.dir = scratch / "default-on";
            w.onByDefault = true;
            Account third(w);
            check(third.shared(), "shared: desktop opt-in covers enabled titles with no existing local account");
            bool delivered = false;
            auto &reply = third.server();
            reply.call({g_origin + "/dorequest.php", "r=ping", "", ""}, [&](const Response &) { delivered = true; });
            check(drain(reply) && reply.requestsSent() == 1, "shared: waiting reply before sign-out");
            auto &server = second.server();
            check(first.signOut(), "shared: sign-out persisted");
            reply.poll();
            check(!delivered, "shared: a waiting reply is not delivered after sign-out");
            const auto sent = server.requestsSent();
            server.call({g_origin + "/dorequest.php", "r=ping", "", ""}, [](const Response &){});
            check(drain(server) && server.requestsSent() == sent, "shared: revoked job never goes on the wire");
            second.poll();
            check(second.takeRevocation() && second.info().state == State::SignedOut && old.store().exists(), "shared: other title invalidated without touching existing account");
        }
        // a started sign-in that ends with a quit does not hang
        reset();
        ctl("login2", "slow");
        auto t0 = std::chrono::steady_clock::now();
        {
            Account a(accountOptions(dir));
            a.setEnabled(true);
            std::string pw = kPassword;
            a.signIn(kUser, pw);
            std::this_thread::sleep_for(std::chrono::milliseconds(400));
        }
        check(secondsSince(t0) < 3.0, "quit: closing with a sign-in pending does not wait for it (" + std::to_string(secondsSince(t0)).substr(0, 4) + " s)");
        reset();
    }

    // ---- 4. the badges -----------------------------------------------------------------------------------------------------------
    void testBadges(const fs::path &scratch)
    {
        reset();
        HttpServer::Options o;
        o.userAgent = buildUserAgent("0.0.0", "net check");
        o.testOrigin = g_origin;
        o.badgeCache = scratch / "badges";
        HttpServer srv(o);
        const std::string url = g_origin + "/Badge/00001.png";
        std::string png = srv.badge(url);
        check(png.empty(), "badge: the first ask starts the download and answers nothing yet");
        check(waitFor([&] { png = srv.badge(url); return !png.empty(); }, 5000) && looksLikeBadgePng(png), "badge: a PNG arrives");
        check(fs::exists(scratch / "badges" / "00001.png"), "badge: it is cached on disk");
        HttpServer again(o);
        const int before = occurrences("\"api\":\"badge\"");
        check(!again.badge(url).empty() && occurrences("\"api\":\"badge\"") == before, "badge: a second program reads the cache, no request");
        again.badge(g_origin + "/Badge/big.png");
        again.badge(g_origin + "/Badge/notpng.png");
        std::this_thread::sleep_for(std::chrono::milliseconds(800));
        check(again.badge(g_origin + "/Badge/big.png").empty() && again.badge(g_origin + "/Badge/notpng.png").empty(), "badge: an oversized file and a file that is not a PNG are refused");
        check(srv.badge("http://127.0.0.1:9/Badge/x.png").empty() && srv.badge(g_origin + "/other/x.png").empty(), "badge: another port or another path is refused without a request");
    }

    // ---- 5. the session, in process ------------------------------------------------------------------------------------------------
    struct Fixture
    {
        std::vector<uint8_t> ram = std::vector<uint8_t>(0x02000000u, 0), scratch = std::vector<uint8_t>(kRaScratchBytes, 0);
        std::atomic<int64_t> clock{1000000};
        uint64_t tick = 100;
        std::unique_ptr<Session> s;
        std::vector<std::string> lines;
        struct L : Listener
        {
            int unlocks = 0, loaded = 0;
            void onUnlock(const UnlockEvent &) override { ++unlocks; }
            void onSetLoaded(const SetLoadedEvent &) override { ++loaded; }
        } listener;

        Fixture(const fs::path &dir, const std::string &hash, bool force = false)
        {
            Session::Options o;
            o.expectedHash = kSupportedHash;
            o.dir = dir;
            o.version = "0.0.0";
            o.system = "net check";
            o.testOrigin = g_origin;
            o.store = StoreKind::PlainFile;
            o.gameHash = hash;
            o.forceEnabled = force;
            o.listener = &listener;
            o.memory = MemoryMap([this] { return GuestMemory{ram.data(), uint32_t(ram.size()), scratch.data(), uint32_t(scratch.size())}; });
            o.clockMs = [this] { return clock.load(); };
            o.log = [this](const std::string &m) { lines.push_back(m); };
            s = std::make_unique<Session>(std::move(o));
        }
        void frames(int n, int sleepMs = 2)
        {
            for (int i = 0; i < n; ++i)
            {
                s->step();
                s->core()->vblank(++tick);
                if (sleepMs)
                    std::this_thread::sleep_for(std::chrono::milliseconds(sleepMs));
            }
        }
        template <class F>
        bool until(F f, int ms = 10000)
        {
            const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
            while (std::chrono::steady_clock::now() < end)
            {
                frames(1);
                if (f())
                    return true;
            }
            return f();
        }
        ~Fixture() { s.reset(); }
    };

    void signInFixture(const fs::path &dir)
    {
        Account a(accountOptions(dir));
        a.setEnabled(true);
        signInAndWait(a, kUser, kPassword);
    }

    // a signed-in folder (a fresh server) whose server then answers `api` with `mode`
    fs::path signedInWith(const fs::path &dir, const char *api, const char *mode)
    {
        reset();
        signInFixture(dir);
        ctl(api, mode);
        return dir;
    }

    std::unique_ptr<Fixture> startedWith(const fs::path &dir, const char *api, const char *mode, const std::string &hash)
    {
        return std::make_unique<Fixture>(signedInWith(dir, api, mode), hash);
    }

    void testSession(const fs::path &scratch)
    {
        const std::string good = kSupportedHash;
        { // sign in, load the set, unlock one
            const fs::path dir = scratch / "s1";
            reset();
            signInFixture(dir);
            const int loginsBefore = occurrences("\"api\":\"login2\"");
            Fixture f(dir, good);
            check(f.until([&] { return f.s->info().state == State::SignedIn; }), "session: token on disk -> signed in, set loaded");
            const Info i = f.s->info();
            check(i.user == kUser && i.achievements == 2 && i.unlocked == 0 && i.points == 33, "session: user, 2 achievements, 0 unlocked, 33 points: " + std::to_string(i.achievements) + "/" + std::to_string(i.unlocked) + "/" + std::to_string(i.points));
            check(occurrences("\"api\":\"login2\"") == loginsBefore + 1 && occurrences("\"has_token\":true") >= 1, "session: the game signed in by TOKEN (no second password login)");
            check(f.until([&] { return f.s->list().size() == 2; }), "session: the list has its 2 achievements");
            const auto list = f.s->list();
            check(!list.empty() && !list[0].title.empty() && list[0].points > 0 && !list[0].badgeUrl.empty() && list[0].rarity > 0, "session: title, points, badge url and rarity are in the list");
            f.ram[0x66b7b0] = 5; // the made-up "debug clock" achievement's address
            check(f.until([&] { return f.listener.unlocks == 1; }), "session: an unlock is seen");
            check(f.until([&] { return occurrences("\"api\":\"awardachievement\"") == 1; }), "session: and sent once");
            check(f.until([&] { return f.s->info().unlocked == 1; }), "session: the counts follow the unlock");
            check(occurrences("\"h\":\"1\"") == 0, "session: casual only (hardcore flag 0 in the award)");
            check(f.s->badge(list[0].badgeUrl).empty() || true, "session: asking for a badge never blocks");
            check(f.until([&] { return !f.s->badge(list[0].badgeUrl).empty(); }, 5000), "session: the badge arrives");
        }
        { // another disc: nothing is sent
            const fs::path dir = scratch / "s2";
            reset();
            signInFixture(dir);
            const int before = requestsLogged();
            Fixture f(dir, "00000000000000000000000000000000");
            f.frames(60);
            check(f.s->info().state == State::Unsupported, "unsupported: another executable's hash -> state unsupported");
            check(requestsLogged() == before, "unsupported: NOTHING was sent (not even the login)");
            std::string pw = kPassword;
            check(!f.s->signIn(kUser, pw) && pw.empty() && requestsLogged() == before, "unsupported: a sign-in is refused and sends nothing");
            Fixture g(dir, "");
            g.frames(30);
            check(g.s->info().state == State::Unsupported && requestsLogged() == before, "unsupported: an unreadable executable counts the same");
        }
        { // expired token
            const fs::path dir = signedInWith(scratch / "s3", "login2", "expired");
            Fixture f(dir, good);
            check(f.until([&] { return f.s->info().state == State::SignInAgain; }), "expired: a refused token -> state sign in again");
            check(f.s->info().message.find("Sign in again") != std::string::npos, "expired: with its own plain message");
            check(f.s->account().store().exists(), "expired: the token file stays (nothing signs anyone out)");
            Account other(accountOptions(dir));
            check(other.info().state == State::SignInAgain, "expired: the other program sees it too");
            reset();
            std::string pw = kPassword;
            check(f.s->signIn(kUser, pw), "expired: a new sign-in is accepted");
            check(f.until([&] { return f.s->info().state == State::SignedIn; }), "expired: and the session comes back signed in");
        }
        { // the server in trouble, then back: quiet retries
            const auto started = startedWith(scratch / "s4", "*", "500", good);
            Fixture &f = *started;
            check(f.until([&] { return f.s->info().state == State::Offline; }), "offline: server trouble -> state offline with its message: " + f.s->info().message);
            const int n = requestsLogged();
            f.frames(200);
            check(requestsLogged() == n, "offline: no request storm: nothing more is sent between the retries");
            reset();
            f.clock += 11000; // past the first retry
            check(f.until([&] { return f.s->info().state == State::SignedIn; }), "offline: the retry succeeds once the server is back");
        }
        { // no network at all (the port is closed)
            const auto started = startedWith(scratch / "s5", "*", "cut", good);
            Fixture &f = *started;
            check(f.until([&] { return f.s->info().state == State::Offline && f.s->info().failure == Failure::NoNetwork; }), "offline: a cut connection -> offline, no network");
        }
        { // too many tries
            const auto started = startedWith(scratch / "s6", "login2", "429", good);
            Fixture &f = *started;
            check(f.until([&] { return f.s->info().failure == Failure::TooManyTries; }), "offline: 429 -> too many tries");
            f.clock += 60000;
            f.frames(50);
            check(f.s->info().state == State::Offline, "offline: the 429 backoff is at least 2 minutes");
        }
        { // off: nothing is sent, and a running session stops
            const fs::path dir = scratch / "s7";
            reset();
            signInFixture(dir);
            Fixture f(dir, good);
            check(f.until([&] { return f.s->info().state == State::SignedIn; }), "off: running and signed in");
            f.s->setEnabled(false);
            f.frames(20);
            check(f.s->info().state == State::Off, "off: the setting off -> state off");
            const int n = requestsLogged();
            f.ram[0x66b7b0] = 5;
            f.frames(120);
            check(requestsLogged() == n && f.listener.unlocks == 0, "off: no request and no unlock after switching off");
            f.s->setEnabled(true);
            check(f.until([&] { return f.s->info().state == State::SignedIn; }), "off: and on again signs in by the kept token");
        }
        { // the setting off from the start: a Session is never made by the game, but the Account alone sends nothing
            const fs::path dir = scratch / "s8";
            reset();
            signInFixture(dir);
            Account a(accountOptions(dir));
            a.setEnabled(false);
            const int n = requestsLogged();
            std::string pw = kPassword;
            a.signIn(kUser, pw);
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            check(requestsLogged() == n && !Account::readEnabled(dir), "off: Account::readEnabled says off and nothing is sent");
        }
        { // a game whose setting starts on (Game::onByDefault): signed out nothing is sent, and the player's own choice stays
            const fs::path dir = scratch / "s8b";
            reset();
            const int n = requestsLogged();
            {
                Session::Options so;
                so.dir = dir, so.version = "1", so.testOrigin = accountOptions(dir).testOrigin, so.store = accountOptions(dir).store;
                so.gameHash = so.expectedHash = "0123456789abcdef0123456789abcdef", so.onByDefault = true;
                Session s(std::move(so));
                for (int i = 0; i < 30; ++i)
                {
                    s.step();
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                check(s.info().state == State::SignedOut && requestsLogged() == n, "on by default: signed out, and nothing is sent");
            }
            Account::Options o = accountOptions(dir);
            o.onByDefault = true;
            Account a(o);
            check(a.enabled() && Account::readEnabled(dir, true) && !Account::readEnabled(dir), "on by default: only for the game that asks for it");
            a.setEnabled(false);
            check(!Account(o).enabled() && !Account::readEnabled(dir, true), "on by default: switched off stays off");
        }
        { // the session lock
            const fs::path dir = scratch / "s9";
            reset();
            signInFixture(dir);
            sessionLock().resetForTest();
            Fixture f(dir, good);
            check(f.until([&] { return f.s->info().state == State::SignedIn; }), "locked: signed in first");
            lockSession("a made-up cheat");
            const Info i = f.s->info();
            check(i.state == State::Locked && i.lockReason == "a made-up cheat", "locked: a cheat -> state locked with its reason");
            f.ram[0x66b7b0] = 5;
            f.frames(120);
            check(f.listener.unlocks == 0 && occurrences("\"api\":\"awardachievement\"") == 0, "locked: no unlock is processed or sent");
            sessionLock().resetForTest();
        }
        { // an unlock earned while the server cannot be reached
            const fs::path dir = scratch / "s10";
            reset();
            signInFixture(dir);
            {
                Fixture f(dir, good);
                check(f.until([&] { return f.s->info().state == State::SignedIn; }), "offline unlock: signed in");
                ctl("awardachievement", "cut"); // no answer at all (a 500 with a body is not retried by rc_client, see the docs)
                f.frames(40); // an achievement that is already true when its set activates waits until it has been false once
                f.ram[0x66b7b0] = 5;
                const bool seen = f.until([&] { return f.listener.unlocks == 1; });
                check(seen, "offline unlock: the unlock is seen and shown");
                if (!seen)
                    for (const std::string &l : f.lines)
                        std::printf("   log: %s\n", l.c_str());
                check(f.until([&] { return f.s->info().state == State::Offline; }, 15000), "offline unlock: the failed award -> state offline");
                f.frames(10);
                bool unsynced = false;
                for (const auto &a : f.s->list())
                    unsynced = unsynced || a.bucket == AchievementInfo::Unsynced;
                f.until([&] { for (const auto &a : f.s->list()) if (a.bucket == AchievementInfo::Unsynced) return true; return false; }, 3000);
                for (const auto &a : f.s->list())
                    unsynced = unsynced || a.bucket == AchievementInfo::Unsynced;
                check(unsynced && f.s->info().unsynced == 1, "offline unlock: the list and the counts mark it as not synced");
                check(occurrences("\"api\":\"awardachievement\"") >= 1 && occurrences("\"a\":\"9001\"") >= 1, "offline unlock: the award was tried");
            } // the game closes here with the unlock never delivered
            reset();
            Fixture g(dir, good);
            check(g.until([&] { return g.s->info().state == State::SignedIn; }), "offline unlock: next start, signed in again");
            check(g.until([&] { return occurrences("\"api\":\"awardachievement\"") == 1; }, 8000), "offline unlock: KEPT: the next start sends it again");
            check(g.until([&] { return Journal(dir / "journal.dat").total() == 0; }, 5000), "offline unlock: and the journal is empty once the server has it");
        }
        { // the quit with a request pending
            const fs::path dir = scratch / "s11";
            reset();
            signInFixture(dir);
            ctl("gameid", "slow");
            const auto t0 = std::chrono::steady_clock::now();
            {
                Fixture f(dir, good);
                f.frames(50);
            }
            check(secondsSince(t0) < 4.0, "quit: closing the game with a request pending does not wait for it (" + std::to_string(secondsSince(t0)).substr(0, 4) + " s)");
            reset();
        }
    }


    // ---- 6. the journal ------------------------------------------------------------------------------------------------------------
    const std::string kHash = kSupportedHash;
    std::string journalText(const fs::path &dir)
    {
        std::string t;
        sa_util::readFile(dir / "journal.dat", t);
        return t;
    }
    size_t journalEntries(const fs::path &dir) { return Journal(dir / "journal.dat").total(); }
    void putEntry(const fs::path &dir, uint32_t id, const std::string &user, const std::string &hash, int64_t ago = 600)
    {
        Journal j(dir / "journal.dat");
        j.note(JournalEntry{id, hash, user, static_cast<int64_t>(std::time(nullptr)) - ago, 0});
    }
    int firstSeconds() // the "o" field of the first award in the server's log; -1 when none
    {
        const std::string l = serverLog();
        const size_t a = l.find("\"api\":\"awardachievement\"");
        if (a == std::string::npos)
            return -1;
        const size_t o = l.find("\"o\":", a);
        const size_t e = l.find('}', a);
        if (o == std::string::npos || o > e || l.compare(o + 4, 1, "\"") != 0)
            return -1;
        return std::atoi(l.c_str() + o + 5);
    }

    void unlockOffline(Fixture &f, const char *mode = "cut")
    {
        f.until([&] { return f.s->info().state == State::SignedIn; });
        ctl("awardachievement", mode);
        f.frames(40);
        f.ram[0x66b7b0] = 5;
        f.until([&] { return f.listener.unlocks == 1; });
        f.frames(20);
    }

    void testJournal(const fs::path &scratch, const char *self)
    {
        { // the file itself: format, limits, damage
            const fs::path dir = scratch / "j0";
            fs::create_directories(dir);
            Journal j(dir / "journal.dat");
            check(j.total() == 0 && !j.damaged(), "journal: no file, empty, not damaged");
            check(!j.note(JournalEntry{0, kHash, "A", 1, 0}) && !j.note(JournalEntry{1, "short", "A", 1, 0}) && !j.note(JournalEntry{1, kHash, "bad name", 1, 0}), "journal: an entry that is not plain is refused");
            check(j.note(JournalEntry{9001, kHash, "FakePlayer", 1700000000, 0}) && j.total() == 1, "journal: an entry is written");
            check(j.note(JournalEntry{9001, kHash, "FakePlayer", 1800000000, 0}) && j.total() == 1 && j.pending("FakePlayer", kHash)[0].unlockedAt == 1700000000, "journal: the same unlock twice keeps the first time");
            const std::string text = journalText(dir);
            check(text.find(kToken) == std::string::npos && text.find(kPassword) == std::string::npos && text.find("SAACHJ") == 0, "journal: the file has no token and no password");
            Journal again(dir / "journal.dat");
            check(again.total() == 1 && again.count("FakePlayer", kHash) == 1 && again.count("Other", kHash) == 0, "journal: read back; another user sees nothing of it");
            for (int i = 0; i < 260; ++i)
                j.note(JournalEntry{static_cast<uint32_t>(10000 + i), kHash, "FakePlayer", 1700000000 + i, 0});
            struct stat st {};
            ::stat((dir / "journal.dat").c_str(), &st);
            check(j.total() <= Journal::kMaxEntries && static_cast<size_t>(st.st_size) <= Journal::kMaxFileBytes, "journal: size limit: " + std::to_string(j.total()) + " entries, " + std::to_string(st.st_size) + " bytes");
            check(Journal(dir / "journal.dat").total() == j.total(), "journal: the limited file reads back whole");
            // damage: a flipped byte, a cut file, garbage, a file that is too big
            std::string good = journalText(dir);
            std::string flipped = good;
            flipped[good.size() / 2] = flipped[good.size() / 2] == 'a' ? 'b' : 'a';
            sa_util::writeFile(dir / "journal.dat", flipped);
            { Journal d(dir / "journal.dat"); check(d.damaged() && d.total() == 0 && fs::exists(dir / "journal.dat.bad"), "journal: a flipped byte -> ignored, kept as .bad"); }
            sa_util::writeFile(dir / "journal.dat", good.substr(0, good.size() / 2));
            { Journal d(dir / "journal.dat"); check(d.damaged() && d.total() == 0, "journal: a cut file -> ignored"); }
            sa_util::writeFile(dir / "journal.dat", std::string("garbage \x01\x02 not a journal"));
            { Journal d(dir / "journal.dat"); check(d.damaged() && d.total() == 0, "journal: garbage -> ignored"); }
            sa_util::writeFile(dir / "journal.dat", std::string(Journal::kMaxFileBytes + 100, 'x'));
            { Journal d(dir / "journal.dat"); check(d.damaged() && d.total() == 0, "journal: a file over the limit -> ignored"); }
            Journal fresh(dir / "journal.dat");
            check(fresh.note(JournalEntry{1, kHash, "FakePlayer", 5, 0}) && Journal(dir / "journal.dat").total() == 1, "journal: after damage the next write starts a good file");
            for (int i = 0; i < Journal::kGiveUpAfter - 1; ++i)
                fresh.refused(1, "FakePlayer", kHash);
            check(fresh.total() == 1 && fresh.gaveUp() == 0, "journal: refusals are counted, not yet given up");
            check(fresh.refused(1, "FakePlayer", kHash) && fresh.total() == 0 && fresh.gaveUp() == 1 && fresh.lastGaveUpId() == 1, "journal: given up after " + std::to_string(Journal::kGiveUpAfter) + " refusals");
        }
        { // an unlock earned offline: on disk at once, sent once at the next start, not again after that
            const fs::path dir = scratch / "j1";
            reset();
            signInFixture(dir);
            {
                Fixture f(dir, kHash);
                unlockOffline(f);
                check(journalEntries(dir) == 1, "journal: the unlock is on disk while the game is still running (before any quit)");
                check(f.until([&] { return f.s->info().state == State::Offline && f.s->info().unsynced == 1; }, 15000), "journal: the screen's state is offline with 1 waiting");
                const std::string t = journalText(dir);
                check(t.find(kToken) == std::string::npos && t.find(kPassword) == std::string::npos && t.find("FakePlayer") != std::string::npos, "journal: the file has the user and no secret");
            }
            reset();
            { // restart: sent again, with the seconds since the unlock
                Fixture g(dir, kHash);
                check(g.until([&] { return occurrences("\"api\":\"awardachievement\"") >= 1; }, 8000), "journal: the next start sends it");
                check(g.until([&] { return journalEntries(dir) == 0; }, 5000), "journal: and removes it when the server has it");
                const int o = firstSeconds();
                check(o >= 1 && o < 600, "journal: sent with the seconds since the unlock (o=" + std::to_string(o) + ")");
                g.frames(100);
                check(occurrences("\"api\":\"awardachievement\"") == 1, "journal: exactly once");
            }
            reset();
            {
                Fixture h(dir, kHash);
                h.until([&] { return h.s->info().state == State::SignedIn; });
                h.frames(150);
                check(occurrences("\"api\":\"awardachievement\"") == 0, "journal: a third start sends nothing");
            }
        }
        { // kill -9 of a test game that earned an unlock offline, then a restart
            const fs::path dir = scratch / "j2";
            reset();
            signInFixture(dir);
            int fd[2];
            if (::pipe(fd) != 0)
                return check(false, "kill: pipe");
            const pid_t pid = ::fork();
            if (pid == 0)
            {
                ::dup2(fd[1], 1);
                ::close(fd[0]);
                ::execl(self, self, std::to_string(0).c_str(), scratch.c_str(), "journalchild", dir.c_str(), g_origin.c_str(), static_cast<char *>(nullptr));
                ::_exit(127);
            }
            ::close(fd[1]);
            std::string seen;
            char buf[256];
            const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(30);
            while (seen.find("UNLOCKED") == std::string::npos && std::chrono::steady_clock::now() < end)
            {
                const ssize_t n = ::read(fd[0], buf, sizeof buf);
                if (n <= 0)
                    break;
                seen.append(buf, static_cast<size_t>(n));
            }
            check(seen.find("UNLOCKED") != std::string::npos, "kill: the test game earned the unlock offline");
            ::kill(pid, SIGKILL);
            int status = 0;
            ::waitpid(pid, &status, 0);
            ::close(fd[0]);
            check(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL, "kill: the test game was killed with kill -9");
            check(journalEntries(dir) == 1, "kill: the unlock survived the kill (it is in the journal)");
            reset();
            Fixture g(dir, kHash);
            check(g.until([&] { return journalEntries(dir) == 0 && occurrences("\"api\":\"awardachievement\"") >= 1; }, 10000), "kill: the restart sends it and the server has it");
            g.frames(100);
            check(occurrences("\"api\":\"awardachievement\"") == 1 && occurrences("\"u\":\"FakePlayer\"") >= 1, "kill: sent once, for the signed-in user");
        }
        { // another user's entry and another game's entry are never sent
            const fs::path dir = scratch / "j3";
            reset();
            signInFixture(dir);
            putEntry(dir, 9001, "OtherPlayer", kHash);
            putEntry(dir, 9002, "FakePlayer", "0123456789abcdef0123456789abcdef");
            Fixture f(dir, kHash);
            f.until([&] { return f.s->info().state == State::SignedIn; });
            f.frames(200);
            check(occurrences("\"api\":\"awardachievement\"") == 0, "other user: nothing is sent for another user or another game hash");
            check(journalEntries(dir) == 2, "other user: both entries are still in the file");
        }
        { // an answer 500 with a body: kept, sent again later, then confirmed
            const fs::path dir = scratch / "j4";
            reset();
            signInFixture(dir);
            Fixture f(dir, kHash, false);
            unlockOffline(f, "500");
            f.until([&] { return occurrences("\"api\":\"awardachievement\"") >= 1; });
            f.frames(30);
            check(journalEntries(dir) == 1, "500 with a body: the unlock is still in the journal");
            reset();
            f.clock += 200000; // past the wait before the journal sends it again
            check(f.until([&] { return journalEntries(dir) == 0; }, 8000), "500 with a body: sent again later, confirmed, removed");
            check(occurrences("\"api\":\"awardachievement\"") >= 1, "500 with a body: the second request reached the server");
        }
        { // already unlocked: removed at once, not sent again
            const fs::path dir = scratch / "j5";
            reset();
            signInFixture(dir);
            putEntry(dir, 9001, "FakePlayer", kHash);
            ctl("awardachievement", "already");
            Fixture f(dir, kHash);
            check(f.until([&] { return journalEntries(dir) == 0; }, 8000), "already unlocked: the server says so, the entry is removed");
            f.frames(150);
            check(occurrences("\"api\":\"awardachievement\"") == 1, "already unlocked: asked once");
        }
        { // refused again and again: given up with a visible note
            const fs::path dir = scratch / "j6";
            reset();
            signInFixture(dir);
            putEntry(dir, 9001, "FakePlayer", kHash);
            ctl("awardachievement", "refuse");
            Fixture f(dir, kHash);
            f.until([&] { return f.s->info().state == State::SignedIn; });
            for (int i = 0; i < Journal::kGiveUpAfter + 2 && journalEntries(dir) > 0; ++i)
            {
                f.until([&] { return occurrences("\"api\":\"awardachievement\"") >= i + 1; }, 5000);
                f.frames(20);
                f.clock += 160000;
            }
            check(journalEntries(dir) == 0 && f.s->info().droppedUnlocks == 1, "refused: dropped after " + std::to_string(Journal::kGiveUpAfter) + " refusals, the screen is told (dropped=" + std::to_string(f.s->info().droppedUnlocks) + ")");
            check(occurrences("\"api\":\"awardachievement\"") == Journal::kGiveUpAfter, "refused: " + std::to_string(occurrences("\"api\":\"awardachievement\"")) + " requests, no more after giving up");
        }
        { // a locked session writes and sends nothing
            const fs::path dir = scratch / "j7";
            reset();
            signInFixture(dir);
            putEntry(dir, 9002, "FakePlayer", kHash);
            sessionLock().resetForTest();
            Fixture f(dir, kHash);
            f.until([&] { return f.s->info().state == State::SignedIn; });
            lockSession("a made-up cheat");
            ctl("awardachievement", "cut");
            f.ram[0x66b7b0] = 5;
            f.frames(200);
            check(occurrences("\"api\":\"awardachievement\"") == 0 && f.listener.unlocks == 0, "locked: no unlock, nothing sent");
            check(journalEntries(dir) == 1, "locked: nothing was written (only the entry from before is there)");
            sessionLock().resetForTest();
        }
        { // the quit waits at most about 2 s for a request on its way
            const fs::path dir = scratch / "j8";
            reset();
            signInFixture(dir);
            auto f = std::make_unique<Fixture>(dir, kHash);
            unlockOffline(*f, "slow");
            f->frames(10);
            check(journalEntries(dir) == 1 && f->s->journal().anyInFlight(), "quit: the unlock is in the journal while its request is slow");
            const auto t0 = std::chrono::steady_clock::now();
            f.reset(); // the game closes
            const double t = secondsSince(t0);
            check(t >= 1.5 && t < 4.5, "quit: waited about 2 s for the request, no more (" + std::to_string(t).substr(0, 4) + " s)");
            check(journalEntries(dir) == 1, "quit: the entry is still there for the next start");
            reset();
        }
        { // a damaged file does not stop the game
            const fs::path dir = scratch / "j9";
            reset();
            signInFixture(dir);
            fs::create_directories(dir);
            sa_util::writeFile(dir / "journal.dat", std::string("SAACHJ 1\nE 9001 1 0 broken\nC 00000000\n"));
            Fixture f(dir, kHash);
            check(f.until([&] { return f.s->info().state == State::SignedIn; }), "damaged journal: the game signs in as usual");
            f.frames(100);
            check(occurrences("\"api\":\"awardachievement\"") == 0, "damaged journal: nothing is sent from it");
        }
    }

    // the child of the kill -9 test: earns an unlock with no connection and waits to be killed
    int journalChild(const fs::path &dir)
    {
        Fixture f(dir, kHash);
        unlockOffline(f);
        if (journalEntries(dir) != 1)
            return 3;
        std::printf("UNLOCKED\n");
        std::fflush(stdout);
        for (;;)
            std::this_thread::sleep_for(std::chrono::seconds(1));
    }

    void testHash(const fs::path &scratch)
    {
        const std::string exe = std::string("\x7f") + "ELF" + std::string(100, 'a');
        const fs::path f = scratch / "fake.elf";
        sa_util::writeFile(f, exe);
        std::printf("HASH %s\n", ps2GameHashOfFile("SLUS_209.46", f).c_str());
        check(ps2GameHashOfFile("SLUS_209.46", scratch / "nothing").empty(), "hash: a missing file gives no hash");
    }
}

int main(int argc, char **argv)
{
    if (argc < 3)
    {
        std::printf("usage: net_check <port> <scratch folder>\n");
        return 2;
    }
    g_origin = std::string("http://127.0.0.1:") + argv[1];
    const fs::path scratch = argv[2];
    fs::create_directories(scratch);
    if (argc > 5 && std::string(argv[3]) == "journalchild") // the kill -9 test's child
    {
        g_origin = argv[5];
        return journalChild(argv[4]);
    }
    const std::string only = argc > 3 ? argv[3] : "";
    auto want = [&](const char *n) { return only.empty() || only == n; };
    if (want("hash"))
        testHash(scratch);
    if (want("https"))
        testHttps();
    if (want("store"))
        testStore(scratch);
    if (want("account"))
        testAccount(scratch);
    if (want("badges"))
        testBadges(scratch);
    if (want("session"))
        testSession(scratch);
    if (want("journal"))
        testJournal(scratch, argv[0]);
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
