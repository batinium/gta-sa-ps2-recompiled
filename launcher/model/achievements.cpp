#include "model/achievements.h"

#include "core/game.h" // kGame: which disc and which name
#include "core/i18n.h"
#include "core/achievements/account.h"
#include "core/achievements/catalog.h"
#include "core/achievements/eligibility.h"
#include "core/achievements/journal.h" // read only: how many unlocks the game kept for sending
#include "util/env.h"
#include "util/https.h"

#ifdef __ANDROID__
#include "android/https_android.h" // the app's HTTPS and Keystore through Java (the same shim as the game's)
#endif

#include <atomic>
#include <chrono>
#include <cstdio>
#include <memory>
#include <mutex>
#include <thread>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

namespace launcher::achievements
{
    using namespace core::ach;

    namespace
    {
        struct Impl
        {
            std::unique_ptr<Account> account;
            std::unique_ptr<Catalog> catalog;
            std::atomic<bool> built{false}, quit{false}, done{false}; // done: its thread has ended
        };
        std::shared_ptr<Impl> g_impl, g_last; // g_last: another title's, whose thread is still running
        std::filesystem::path g_dir;
        const char *g_hash = nullptr; // the open title's
        bool g_library = false;
        bool g_waits = false;         // g_impl is made as soon as g_last's thread has ended: it reads the product's name too
        // a demo: no files, no network, every call answers from here
        bool g_demo = false;
        View g_demoView;
        CatalogData g_demoList;
        Failure g_demoListFailure = Failure::None;
        uint32_t g_demoWaiting = 0;

        const char *systemName()
        {
#if defined(__ANDROID__)
            return "Android";
#elif defined(__APPLE__)
#if TARGET_OS_IPHONE
            return "iOS";
#else
            return "macOS";
#endif
#elif defined(_WIN32)
            return "Windows";
#else
            return "Linux";
#endif
        }
    }

    static void begin()
    {
        g_waits = false;
        g_last.reset();
#ifdef __ANDROID__
        sa_android_https::installBackends(); // false until LauncherBridge handed the classes over: poll() tries again
#endif
        g_impl = std::make_shared<Impl>();
        std::shared_ptr<Impl> impl = g_impl;
        setProduct(g_library ? "DiscTailor" : ::core::achievementsProductOf(::core::openTitle()));
        const std::string origin = testOriginFrom(sa_env::strOr("SA_ACHIEVEMENTS_SERVER"));
        const std::string version = std::to_string(SA_VERSION_MAJOR) + "." + std::to_string(SA_VERSION_MINOR) + "." + std::to_string(SA_VERSION_PATCH);
        std::thread([impl, dir = g_dir, hash = g_hash, onByDefault = g_library || ::core::openTitle().achievementsOn, origin, version] {
            struct Done
            {
                Impl &i;
                ~Done() { i.done.store(true, std::memory_order_release); }
            } done{*impl};
            Account::Options o;
            o.dir = dir;
            o.onByDefault = onByDefault;
            o.userAgent = buildUserAgent(version, systemName());
            o.testOrigin = origin;
            auto account = std::make_unique<Account>(o);
            Catalog::Options co;
            co.dir = dir;
            co.account = account.get();
            co.hash = hash ? hash : "";
            auto catalog = std::make_unique<Catalog>(co);
            if (hash)
                catalog->loadCache();
            if (impl->quit.load()) // the launcher closed before this was ready: it is simply dropped
                return;
            impl->account = std::move(account);
            impl->catalog = std::move(catalog);
            impl->built.store(true, std::memory_order_release);
        }).detach();
    }

    bool init(const std::filesystem::path &dir, bool library)
    {
        const char *hash = library ? nullptr : ::core::achievementsHashOf(::core::openTitle());
        if (dir == g_dir && hash == g_hash && library == g_library)
            return false;
        const std::shared_ptr<Impl> last = g_impl;
        shutdown();
        g_dir = dir;
        g_library = library;
        g_hash = hash;
        if (last && !last->done.load(std::memory_order_acquire))
            g_last = last;
        g_waits = g_last != nullptr;
        if (!g_waits)
            begin();
        return true;
    }

    void shutdown()
    {
        g_waits = false;
        if (!g_impl)
            return;
        g_impl->quit.store(true);
        if (g_impl->built.load(std::memory_order_acquire))
        {
            g_impl->catalog.reset();
            g_impl->account.reset(); // cancels the pending requests and stops the workers (a running curl is killed within 50 ms)
        }
        g_impl.reset();
    }

    static Impl *impl()
    {
        return g_impl && g_impl->built.load(std::memory_order_acquire) ? g_impl.get() : nullptr;
    }

    bool isReady() { return g_demo || impl() != nullptr; }

    void poll()
    {
        if (g_demo)
            return;
#ifdef __ANDROID__
        static bool installed = false;
        if (!installed)
            installed = sa_android_https::installBackends();
#endif
        if (g_waits && g_last->done.load(std::memory_order_acquire))
            begin();
        Impl *i = impl();
        if (!i)
            return;
        i->account->poll();
        if (i->account->takeRevocation())
            i->catalog->clear();
        i->catalog->tick();
    }

    bool isBusy()
    {
        if (g_demo)
            return false;
        Impl *i = impl();
        if (!i)
            return g_waits || (g_impl && !g_impl->quit.load()); // the account is still being made
        return i->account->info().state == State::SigningIn || i->catalog->loading();
    }

    View accountView()
    {
        if (g_demo)
            return g_demoView;
        View v;
        Impl *i = impl();
        if (!i)
            return v;
        const Info info = i->account->info();
        v.canShare = i->account->canShare();
        v.shared = i->account->shared();
        v.ready = true;
        v.state = info.state;
        v.enabled = info.enabled;
        v.user = info.user;
        v.failure = info.failure;
        v.points = info.points ? info.points : i->catalog->data().score;
        v.refreshing = i->catalog->loading();
        return v;
    }

    std::string failureLine(Failure f)
    {
        // dup-ok: a table of plain messages, the same shape as the other pages' name tables
        switch (f)
        {
        case Failure::None: return std::string();
        case Failure::WrongCredentials: return tr("Wrong user name or password.");
        case Failure::NoNetwork: return tr("Can't reach RetroAchievements. Check your connection.");
        case Failure::ServerTrouble: return tr("RetroAchievements is having trouble right now. Try again later.");
        case Failure::TooManyTries: return tr("Too many tries. Wait a few minutes and try again.");
        case Failure::UnsupportedGame: return tr("This version of the game isn't supported by RetroAchievements.");
        case Failure::TokenRefused: return tr("Your sign-in has run out. Sign in again.");
        case Failure::AccountRefused: return tr("RetroAchievements did not accept this account.");
        case Failure::CannotKeep: return tr("Signed in, but this device could not keep the sign-in safely. Nothing was saved.");
        }
        return std::string();
    }

    bool strictSelected() { return !g_demo && core::ach::strictEligibility(g_dir); }
    bool setStrict(bool strict) { return !g_demo && core::ach::saveStrictEligibility(g_dir, strict); }
    bool clearLocalProgress(std::filesystem::path &backup, std::string &error)
    {
        if (g_demo || isBusy())
        {
            error = "The achievements page is busy.";
            return false;
        }
        return core::ach::backupAndClearProgress(g_dir, backup, error);
    }

    void setSwitch(bool on)
    {
        if (g_demo)
        {
            g_demoView.enabled = on;
            g_demoView.state = on ? State::SignedOut : State::Off;
            return;
        }
        if (Impl *i = impl())
        {
            i->account->setEnabled(on);
            if (on)
                i->catalog->loadCache();
        }
    }

    bool startSignIn(const std::string &user, std::string &password, bool share)
    {
        struct Wipe
        {
            std::string &p;
            ~Wipe() { sa_https::wipe(p); }
        } wipe{password};
        if (g_demo)
            return false;
        Impl *i = impl();
        return i ? i->account->signIn(user, password, share) : false;
    }

    void cancelSignIn()
    {
        if (Impl *i = impl())
            i->account->cancelSignIn();
    }

    bool forgetSignIn()
    {
        if (g_demo)
        {
            g_demoView.state = State::SignedOut;
            g_demoView.user.clear();
            g_demoList = CatalogData();
            return true;
        }
        if (Impl *i = impl(); i && i->account->signOut())
        {
            i->catalog->clear();
            return true;
        }
        return false;
    }

    static const CatalogData &empty()
    {
        static const CatalogData d;
        return d;
    }

    const CatalogData &catalogList()
    {
        if (g_demo)
            return g_demoList;
        Impl *i = impl();
        return i ? i->catalog->data() : empty();
    }

    Failure listFailure()
    {
        if (g_demo)
            return g_demoListFailure;
        Impl *i = impl();
        return i ? i->catalog->failure() : Failure::None;
    }

    bool refreshList(bool force)
    {
        if (g_demo || !g_hash)
            return false;
        Impl *i = impl();
        return i && i->catalog->start(force);
    }

    int64_t secondsUntilRefresh()
    {
        if (g_demo)
            return 0;
        Impl *i = impl();
        return i ? i->catalog->secondsUntilDue() : 0;
    }

    int64_t clockNow()
    {
        if (Impl *i = impl())
            return i->catalog->now();
        return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    }

    std::string badgePng(const std::string &url)
    {
        if (g_demo || url.empty())
            return std::string();
        Impl *i = impl();
        if (!g_hash || !i || !i->account->enabled())
            return std::string();
        return i->account->server().badge(url);
    }

    uint32_t unsentCount()
    {
        if (g_demo)
            return g_demoWaiting;
        Impl *i = impl();
        if (!i || !i->account->enabled())
            return 0;
        // the game's journal (journal.dat, docs/ACHIEVEMENTS.md "Offline"): read, never written, at most every 3 s
        static double at = -100;
        static uint32_t cached = 0;
        static std::string forUser;
        static const char *forHash = nullptr;
        const double t = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        const std::string user = i->account->info().user;
        if (t - at < 3.0 && user == forUser && g_hash == forHash)
            return cached;
        at = t;
        forUser = user;
        forHash = g_hash;
        cached = 0;
        if (!user.empty() && std::filesystem::exists(g_dir / "journal.dat"))
        {
            core::ach::Journal j(g_dir / "journal.dat");
            j.load();
            cached = uint32_t(j.count(user, g_hash));
        }
        return cached;
    }

    uint64_t requestsSent()
    {
        Impl *i = impl();
        return i ? (i->account->hasServer() ? i->account->server().requestsSent() : 0) : 0;
    }
}

namespace launcher::achievements
{
    namespace
    {
        // a set as the server would send it: `n` achievements, every seventh with a text that must not reach the screen as it is
        std::string demoSets(int n, bool hostile)
        {
            auto esc = [](const std::string &t) { // JSON string content
                std::string o;
                for (unsigned char c : t)
                {
                    if (c == '"' || c == '\\')
                        o += std::string("\\") + char(c);
                    else if (c < 0x20)
                    {
                        char b[8];
                        std::snprintf(b, sizeof(b), "\\u%04x", c);
                        o += b;
                    }
                    else
                        o += char(c);
                }
                return o;
            };
            std::string j = "{\"Success\":true,\"GameId\":4242,\"Title\":\"Demo Game\",\"ConsoleId\":21,\"ImageIconUrl\":\"\",\"RichPresenceGameId\":4242,"
                            "\"RichPresencePatch\":\"\",\"Sets\":[{\"AchievementSetId\":1,\"GameId\":4242,\"Title\":\"Demo\",\"Type\":\"core\",\"ImageIconUrl\":\"\",\"Achievements\":[";
            static const char *kTitles[] = {"First Steps", "Getaway", "Under Pressure", "Wheels of Steel", "Safe Cracker", "On the Map", "Top of the Hill"};
            for (int i = 0; i < n; ++i)
            {
                std::string title = std::string(kTitles[i % 7]) + " " + std::to_string(i + 1);
                std::string desc = "Finish part " + std::to_string(i + 1) + " of the story without being seen by anyone at all.";
                if (hostile && i % 7 == 3)
                {
                    title = "Wheels\x07 of \xE2\x80\xAE" "gnirts\xE2\x80\xAC Steel %s%n";
                    desc = "Line one\nline two\ttab \x01 <b>not bold</b> %d \xE2\x80\x8B zero width " + std::string(500, 'x');
                }
                else if (hostile && i % 7 == 5)
                {
                    title = std::string(300, 'W');
                    desc = "Broken \xFF\xFE bytes and a cut \xE2\x82";
                }
                j += (i ? "," : "");
                j += "{\"ID\":" + std::to_string(1000 + i) + ",\"Title\":\"" + esc(title) + "\",\"Description\":\"" + esc(desc) + "\",\"Points\":" +
                     std::to_string(((i % 5) + 1) * 5) + ",\"Author\":\"x\",\"BadgeName\":\"0\",\"MemAddr\":\"0xH0000=1\",\"Flags\":3,\"Type\":\"\","
                     "\"BadgeURL\":\"\",\"BadgeLockedURL\":\"\",\"Rarity\":" + std::to_string(5 + i % 40) + ".5,\"RarityHardcore\":1.0,\"Created\":1,\"Modified\":1}";
            }
            j += "],\"Leaderboards\":[]}]}";
            return j;
        }
    }

    void showDemo(const std::string &which)
    {
        g_demo = true;
        g_demoView = View();
        g_demoView.ready = true;
        g_demoView.enabled = which != "off";
        g_demoView.state = which == "off" ? State::Off : State::SignedIn;
        g_demoList = CatalogData();
        g_demoListFailure = Failure::None;
        g_demoWaiting = 0;
        if (which.rfind("signedout", 0) == 0 || which.rfind("failure", 0) == 0 || which.rfind("signingin", 0) == 0)
            g_demoView.state = which.rfind("signingin", 0) == 0 ? State::SigningIn : State::SignedOut;
        if (which.rfind("failure", 0) == 0)
            g_demoView.failure = Failure::WrongCredentials;
        if (which.rfind("nonet", 0) == 0)
        {
            g_demoView.state = State::SignedOut;
            g_demoView.failure = Failure::NoNetwork;
        }
        if (which.rfind("again", 0) == 0)
        {
            g_demoView.state = State::SignInAgain;
            g_demoView.user = "FakePlayer";
            g_demoView.failure = Failure::TokenRefused;
        }
        if (g_demoView.state == State::SignedIn)
        {
            g_demoView.user = "FakePlayer";
            g_demoView.points = 120;
            const int n = which.rfind("signedin300", 0) == 0 ? 300 : which.rfind("empty", 0) == 0 ? 0 : 14;
            if (n > 0 || which.rfind("empty", 0) != 0)
            {
                std::string unlocks = "{\"Success\":true,\"UserUnlocks\":[";
                for (int i = 0; i < n; ++i)
                    if (i % 3 == 0)
                        unlocks += (unlocks.back() == '[' ? "" : ",") + std::to_string(1000 + i);
                unlocks += "]}";
                core::ach::parseCatalog(demoSets(n, true), unlocks, g_demoList);
                g_demoList.user = "FakePlayer";
                g_demoList.score = 120;
                g_demoList.fetchedAt = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count() - 7 * 60;
            }
            if (which.find("offline") != std::string::npos)
                g_demoListFailure = Failure::NoNetwork;
            if (which.find("waiting") != std::string::npos)
                g_demoWaiting = 3;
        }
    }
}
