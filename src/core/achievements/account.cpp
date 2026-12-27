// [sa] See core/achievements/account.h and docs/ACHIEVEMENTS.md "Sign-in".
#include "core/achievements/account.h"

#include "rc_api_request.h"
#include "rc_api_user.h"
#include "rc_error.h"

#include "util/file_io.h"
#include "util/kv.h"
#include "util/playtime_lock.h" // keep OS headers out of the shared sign-in interface
#include "util/sa_home.h"
#include "util/str.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <system_error>
#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

namespace core::ach
{
    namespace fs = std::filesystem;
    namespace
    {
        void zeroC(const char *s) // wipes a C string the request / response buffers own (they are heap memory, writable)
        {
            if (s)
                std::memset(const_cast<char *>(s), 0, std::strlen(s));
        }

#ifdef __ANDROID__
        constexpr SealPolicy kSharedPolicy = SealPolicy::Required;
#else
        constexpr SealPolicy kSharedPolicy = SealPolicy::PlatformDefault;
#endif

        fs::path defaultLoginRoot()
        {
#if defined(__ANDROID__)
            // [android] Only the unified app supplies its private, non-backed-up root. Standalone APKs keep their own login.
            const fs::path root(sa_env::strOr("DT_SHARED_ROOT"));
            return root.is_absolute() ? root / "retroachievements" : fs::path();
#elif defined(__APPLE__) && TARGET_OS_IPHONE
            return {};
#else
            const auto home = sa_home::defaultHome();
            return home.is_absolute() ? home / "metadata" / "library" / "retroachievements" : fs::path();
#endif
        }
    }

    std::string SharedLogin::active() const
    {
        std::string key;
        if (root_.empty() || !sa_util::readFile(root_ / "current", key) || key.empty() || key.size() > 24 ||
            !std::all_of(key.begin(), key.end(), [](char c) { return c >= '0' && c <= '9'; }))
            return {};
        return key;
    }

    bool SharedLogin::refused() const
    {
        return linked() && sa_util::readFile(root_ / key_ / "refused") == "1";
    }

    void SharedLogin::markRefused() const
    {
        if (linked() && current())
            sa_util::writeFileAtomic(root_ / key_ / "refused", "1");
    }

    bool SharedLogin::attach(TokenStore &target, std::string &name)
    {
        if (!available())
            return false;
        const auto key = active();
        if (key.empty() || target.exists())
            return false;
        auto candidate = store(key, target.kind());
        if (sa_util::readFile(root_ / key / "store") != storeKindName(candidate.kind()) ||
            (policy_ == SealPolicy::Required && !candidate.exists()))
            return false;
        // A toggle can run on the UI thread. Leave the keyring lookup to the
        // catalogue worker, and only read the public display name here.
        const auto user = sa_util::readFile(root_ / key / "user");
        if (user.empty() || user.size() > 64 || active() != key ||
            std::any_of(user.begin(), user.end(), [](unsigned char c) { return c < 32; }))
            return false;
        name = user;
        key_ = key;
        target = std::move(candidate);
        return true;
    }

    bool SharedLogin::publish(TokenStore &target, const Credentials &c)
    {
        if (!available())
            return false;
        sa_util::playtime::MetadataLock lock(root_);
        if (!lock || active() != key_)
            return false;
        const auto key = std::to_string(std::chrono::system_clock::now().time_since_epoch().count());
        std::error_code ec;
        if (!std::filesystem::create_directory(root_ / key, ec))
            return false;
        auto candidate = store(key, target.kind());
        if (!sa_util::writeFileAtomic(root_ / key / "store", storeKindName(candidate.kind())) ||
            !sa_util::writeFileAtomic(root_ / key / "user", c.user) || !candidate.save(c) ||
            !sa_util::writeFileAtomic(root_ / "current", key))
        {
            candidate.erase();
            fs::remove(root_ / key / "user", ec);
            fs::remove(root_ / key / "store", ec);
            fs::remove(root_ / key, ec);
            return false;
        }
        if (linked())
            target.erase();
        key_ = key;
        target = std::move(candidate);
        return true;
    }

    bool SharedLogin::revoke(TokenStore &target)
    {
        if (linked())
        {
            sa_util::playtime::MetadataLock lock(root_);
            std::error_code ec;
            if (!lock)
                return false;
            if (current() && !std::filesystem::remove(root_ / "current", ec))
                return false;
            if (ec)
                return false;
        }
        target.erase();
        if (linked())
        {
            std::error_code ec;
            std::filesystem::remove(root_ / key_ / "user", ec);
        }
        return true;
    }

    const char *accountStateName(State s)
    {
        static const char *const kNames[] = {"off", "signed-out", "signing-in", "signed-in", "offline", "locked", "unsupported", "sign-in-again"};
        const size_t i = static_cast<size_t>(s);
        return i < sizeof kNames / sizeof kNames[0] ? kNames[i] : kNames[0];
    }

    Account::Account(Options options) : opt_(std::move(options)),
        sharing_(!opt_.sharedRoot.empty() ? opt_.sharedRoot : opt_.testOrigin.empty() && opt_.store == StoreKind::Auto ? defaultLoginRoot() : fs::path(), kSharedPolicy)
    {
        store_ = std::make_unique<TokenStore>(opt_.dir, opt_.store);
        readSettings();
        hasToken_ = store_->exists();
        waitingForFirstLogin_ = !hasToken_;
        if (enabled_)
            inspectLogin();
    }

    void Account::inspectLogin()
    {
        if (shared() && clearLogin(true))
        {
            revoked_.store(true);
            return;
        }
        std::lock_guard<std::mutex> lk(mutex_);
        if (waitingForFirstLogin_ && enabled_ && !signingIn_ && sharing_.attach(*store_, user_))
        {
            waitingForFirstLogin_ = false;
            hasToken_ = true;
            refused_ = false;
            failure_ = Failure::None;
            changed_ = true;
            guardLogin();
        }
        if (sharing_.linked() && !refused_ && sharing_.refused())
        {
            refused_ = true;
            failure_ = Failure::TokenRefused;
            changed_ = true;
        }
    }

    void Account::guardLogin()
    {
        if (hasServer() && sharing_.linked())
            (opt_.server ? opt_.server : ownServer_.get())->restrictSession([snapshot = sharing_] { return snapshot.current(); });
    }

    Account::~Account()
    {
        {
            std::lock_guard<std::mutex> lk(mutex_);
            ++generation_; // an answer that arrives later finds nothing to do
            signingIn_ = false;
        }
        if (opt_.server)
            opt_.server->cancelPending();
    }

    bool Account::readEnabled(const fs::path &dir, bool onByDefault)
    {
        std::string text;
        if (!sa_util::readFile(dir / "settings.ini", text))
            return onByDefault;
        for (const std::string &line : sa_util::splitParts(text, '\n'))
        {
            std::string k, v;
            if (sa_util::splitLine(line, k, v) && k == "enabled")
                return sa_util::truthy(v);
        }
        return onByDefault;
    }

    void Account::readSettings()
    {
        std::string text;
        bool en = opt_.onByDefault, ref = false;
        std::string user;
        if (sa_util::readFile(opt_.dir / "settings.ini", text))
        {
            for (const std::string &line : sa_util::splitParts(text, '\n'))
            {
                std::string k, v;
                if (!sa_util::splitLine(line, k, v))
                    continue;
                if (k == "enabled")
                    en = sa_util::truthy(v);
                else if (k == "refused")
                    ref = sa_util::truthy(v);
                else if (k == "user" && v.size() < 64 && std::none_of(v.begin(), v.end(), [](unsigned char c) { return c < 0x20; }))
                    user = v;
            }
        }
        std::lock_guard<std::mutex> lk(mutex_);
        enabled_ = en;
        if (!sharing_.linked())
        {
            refused_ = ref;
            user_ = user;
        }
    }

    void Account::writeSettings()
    {
        std::string text = "# RetroAchievements: shared by the launcher and the game (no secret in this file)\n";
        {
            std::lock_guard<std::mutex> lk(mutex_);
            text += std::string("enabled=") + (enabled_ ? "1" : "0") + "\n";
            text += std::string("refused=") + (refused_ && !sharing_.linked() ? "1" : "0") + "\n";
            if (!user_.empty())
                text += "user=" + user_ + "\n";
        }
        std::error_code ec;
        fs::create_directories(opt_.dir, ec);
        sa_util::writeFileAtomic(opt_.dir / "settings.ini", text);
    }

    void Account::refresh()
    {
        readSettings();
        {
            std::lock_guard<std::mutex> lk(mutex_);
            hasToken_ = sharing_.current() && store_->exists();
            if (hasToken_)
                waitingForFirstLogin_ = false;
            else
                refused_ = false;
            changed_ = true;
        }
        inspectLogin();
    }

    bool Account::enabled() const
    {
        std::lock_guard<std::mutex> lk(mutex_);
        return enabled_ || forced_;
    }

    void Account::setForced(bool on)
    {
        std::lock_guard<std::mutex> lk(mutex_);
        forced_ = on;
    }

    void Account::setEnabled(bool on)
    {
        {
            std::lock_guard<std::mutex> lk(mutex_);
            if (enabled_ == on)
                return;
            enabled_ = on;
            if (!on)
            {
                ++generation_;
                signingIn_ = false;
            }
            changed_ = true;
        }
        if (on)
            inspectLogin();
        if (!on && hasServer())
            server().cancelPending();
        writeSettings();
    }

    bool Account::hasServer() const { return opt_.server || ownServer_; }

    HttpServer &Account::server()
    {
        if (opt_.server)
            return *opt_.server;
        std::lock_guard<std::mutex> lk(mutex_);
        if (!ownServer_)
        {
            HttpServer::Options o;
            o.userAgent = opt_.userAgent;
            o.testOrigin = opt_.testOrigin;
            o.badgeCache = opt_.dir / "badges";
            ownServer_ = std::make_unique<HttpServer>(std::move(o));
            guardLogin();
        }
        return *ownServer_;
    }

    bool Account::signIn(const std::string &user, std::string &password, bool share)
    {
        struct WipeOnExit
        {
            std::string &p;
            ~WipeOnExit() { sa_https::wipe(p); }
        } wipeGuard{password};
        {
            std::lock_guard<std::mutex> lk(mutex_);
            if (!(enabled_ || forced_) || signingIn_ || user.empty() || user.size() > 64 || password.empty() || password.size() > 256)
                return false; // off: NOTHING is sent
            if (share && (!sharing_.available() || (hasToken_ && !sharing_.linked())))
                return false;
            publish_ = share || sharing_.linked();
            signingIn_ = true;
            failure_ = Failure::None;
        }
        rc_api_login_request_t params;
        std::memset(&params, 0, sizeof(params));
        params.username = user.c_str();
        params.password = password.c_str();
        rc_api_host_t host;
        std::memset(&host, 0, sizeof(host));
        host.host = opt_.testOrigin.empty() ? nullptr : opt_.testOrigin.c_str();
        host.media_host = host.host;
        rc_api_request_t req;
        const int rc = rc_api_init_login_request_hosted(&req, &params, &host);
        if (rc != RC_OK)
        {
            std::lock_guard<std::mutex> lk(mutex_);
            signingIn_ = false;
            failure_ = Failure::ServerTrouble;
            changed_ = true;
            return false;
        }
        Request r;
        r.url = req.url ? req.url : "";
        r.postData = req.post_data ? req.post_data : "";
        r.contentType = req.content_type ? req.content_type : "";
        zeroC(req.post_data);
        rc_api_destroy_request(&req);
        sa_https::wipe(password); // the request body is all that holds it now
        uint64_t gen;
        {
            std::lock_guard<std::mutex> lk(mutex_);
            gen = generation_;
        }
        HttpServer &srv = server();
        if (!shared())
            srv.restrictSession({});
        srv.call(r, [this, gen](const Response &resp) {
            {
                std::lock_guard<std::mutex> lk(mutex_);
                if (gen != generation_) // signed out, or switched off, meanwhile: this answer is not wanted
                    return;
            }
            finishSignIn(gen, resp.httpStatus, resp.body);
        });
        sa_https::wipe(r.postData);
        return true;
    }

    void Account::finishSignIn(uint64_t generation, int status, const std::string &bodyIn)
    {
        std::string body = bodyIn; // the answer holds the token: this copy is wiped below (the caller's is the server's)
        Failure f = classifyAnswer(status, body, false);
        Credentials creds;
        uint32_t score = 0;
        if (f == Failure::None)
        {
            rc_api_server_response_t sr;
            std::memset(&sr, 0, sizeof(sr));
            sr.body = body.c_str();
            sr.body_length = body.size();
            sr.http_status_code = status;
            rc_api_login_response_t lr;
            const int rc = rc_api_process_login_server_response(&lr, &sr);
            if (rc == RC_OK && lr.response.succeeded && lr.api_token && lr.api_token[0] && ((lr.display_name && lr.display_name[0]) || (lr.username && lr.username[0])))
            {
                creds.user = lr.display_name && lr.display_name[0] ? lr.display_name : lr.username;
                creds.token = lr.api_token;
                score = lr.score_softcore;
            }
            else if (rc == RC_INVALID_CREDENTIALS)
                f = Failure::WrongCredentials;
            else if (rc == RC_ACCESS_DENIED)
                f = Failure::AccountRefused;
            else
                f = Failure::ServerTrouble;
            zeroC(lr.api_token);
            rc_api_destroy_login_response(&lr);
        }
        sa_https::wipe(body);
        {
            std::lock_guard<std::mutex> lk(mutex_);
            if (generation != generation_)
            {
                wipeCredentials(creds);
                return;
            }
            if (f == Failure::None && !(publish_ ? sharing_.publish(*store_, creds) : store_->save(creds)))
                f = Failure::CannotKeep;
            signingIn_ = false;
            failure_ = f;
            changed_ = true;
            if (f == Failure::None)
            {
                refused_ = false;
                guardLogin();
                hasToken_ = true;
                waitingForFirstLogin_ = false;
                points_ = score;
                user_ = creds.user;
            }
            wipeCredentials(creds);
        }
        if (f == Failure::None)
            writeSettings();
    }

    bool Account::cancelSignIn()
    {
        {
            std::lock_guard<std::mutex> lk(mutex_);
            if (!signingIn_)
                return false;
            ++generation_; // the answer of this sign-in finds nothing to do (and a token it held is never kept)
            signingIn_ = false;
            failure_ = Failure::None;
            changed_ = true;
        }
        if (opt_.server)
            opt_.server->cancelPending();
        else if (ownServer_)
            ownServer_->cancelPending();
        return true;
    }

    bool Account::signOut() { return clearLogin(false); }

    bool Account::clearLogin(bool external)
    {
        {
            std::lock_guard<std::mutex> lk(mutex_);
            if (external && sharing_.current())
                return false;
            if (!external && !sharing_.revoke(*store_))
                return false;
            if (sharing_.linked())
            {
                sharing_ = sharing_.detached();
                *store_ = TokenStore(opt_.dir, store_->kind());
            }
            ++generation_;
            signingIn_ = false;
            hasToken_ = false;
            waitingForFirstLogin_ = false;
            refused_ = false;
            user_.clear();
            failure_ = Failure::None;
            points_ = 0;
            changed_ = true;
        }
        if (opt_.server)
            opt_.server->cancelPending();
        else if (ownServer_)
            ownServer_->cancelPending();
        if (!external)
            writeSettings();
        return true;
    }

    bool Account::loadToken(Credentials &out) const
    {
        std::lock_guard<std::mutex> lk(mutex_);
        return hasToken_ && sharing_.current() && !(sharing_.linked() && (refused_ || sharing_.refused())) && store_->load(out);
    }

    void Account::markTokenRefused()
    {
        {
            std::lock_guard<std::mutex> lk(mutex_);
            if (refused_)
                return;
            refused_ = true;
            failure_ = Failure::TokenRefused;
            changed_ = true;
            if (sharing_.linked())
            {
                sharing_.markRefused();
                return;
            }
        }
        writeSettings();
    }

    void Account::setScore(uint32_t points)
    {
        std::lock_guard<std::mutex> lk(mutex_);
        points_ = points;
    }

    bool Account::poll()
    {
        if (std::chrono::steady_clock::now() >= inspect_)
        {
            inspect_ = std::chrono::steady_clock::now() + std::chrono::seconds(1);
            inspectLogin();
        }
        if (opt_.server)
            opt_.server->poll();
        else if (ownServer_)
            ownServer_->poll();
        std::lock_guard<std::mutex> lk(mutex_);
        const bool c = changed_;
        changed_ = false;
        return c;
    }

    Info Account::info() const
    {
        Info i;
        std::lock_guard<std::mutex> lk(mutex_);
        i.enabled = enabled_ || forced_;
        i.user = user_;
        i.failure = failure_;
        i.message = failureMessage(failure_);
        i.points = points_;
        i.storeKind = storeKindName(store_->kind());
        if (!(enabled_ || forced_))
            i.state = State::Off;
        else if (signingIn_)
            i.state = State::SigningIn;
        else if (refused_)
            i.state = State::SignInAgain;
        else
            i.state = hasToken_ ? State::SignedIn : State::SignedOut;
        return i;
    }
}
