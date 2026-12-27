// See core/achievements/catalog.h.
#include "core/achievements/catalog.h"

#include "rc_api_request.h"
#include "rc_api_runtime.h"
#include "rc_api_user.h"
#include "rc_error.h"
#include "ui/achievement_card_core.h" // sanitizeText: the one sanitiser of website text
#include "util/file_io.h"
#include "util/kv.h"
#include "util/str.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <mutex>
#include <set>
#include <system_error>
#include <thread>

namespace core::ach
{
    namespace fs = std::filesystem;

    // ---- shared with the in-game page ---------------------------------------------------------------------------------------
    CatalogTotals totals(const std::vector<CatalogEntry> &entries)
    {
        CatalogTotals t;
        for (const CatalogEntry &e : entries)
        {
            ++t.total;
            t.pointsTotal += e.points;
            if (e.unlocked)
            {
                ++t.unlocked;
                t.points += e.points;
            }
        }
        return t;
    }

    std::string headerText(uint32_t unlocked, uint32_t total, uint32_t points, uint32_t pointsTotal)
    {
        return std::to_string(unlocked) + " of " + std::to_string(total) + " unlocked, " + std::to_string(points) + " of " +
               std::to_string(pointsTotal) + " points, casual"; // = kHeaderFormat with its four numbers
    }
    std::string headerText(const CatalogTotals &t) { return headerText(t.unlocked, t.total, t.points, t.pointsTotal); }

    int listRank(bool unlocked, bool almostThere) { return unlocked ? 2 : almostThere ? 0 : 1; }

    void orderForList(std::vector<CatalogEntry> &entries)
    {
        // the in-game page's order (game/sa_achievements_page.cpp uses listRank too): locked in the server's own order, unlocked after them
        std::stable_sort(entries.begin(), entries.end(), [](const CatalogEntry &a, const CatalogEntry &b) {
            const int ra = listRank(a.unlocked, false), rb = listRank(b.unlocked, false);
            return ra != rb ? ra < rb : a.order < b.order;
        });
    }

    bool passes(const CatalogEntry &e, Filter f) { return f == Filter::All || (f == Filter::Unlocked) == e.unlocked; }

    // ---- reading the answers ------------------------------------------------------------------------------------------------
    namespace
    {
        std::string cleanText(const char *s, size_t maxBytes) { return ui::achcard::sanitizeText(s ? s : "", maxBytes); }

        // a picture address a page may fetch is checked by HttpServer::badge; here only the control characters go
        std::string cleanUrl(const char *s)
        {
            std::string u = s ? s : "";
            if (u.size() > 512 || std::any_of(u.begin(), u.end(), [](unsigned char c) { return c < 0x20 || c == 0x7F; }))
                return std::string();
            return u;
        }

        rc_api_server_response_t asResponse(const std::string &body, int status)
        {
            rc_api_server_response_t sr;
            std::memset(&sr, 0, sizeof(sr));
            sr.body = body.c_str();
            sr.body_length = body.size();
            sr.http_status_code = status;
            return sr;
        }
    }

    bool parseCatalog(const std::string &setsBody, const std::string &unlocksBody, CatalogData &out, Failure *why)
    {
        auto fail = [&](Failure f) {
            if (why)
                *why = f;
            return false;
        };
        const rc_api_server_response_t sr = asResponse(setsBody, 200);
        rc_api_fetch_game_sets_response_t gs;
        std::memset(&gs, 0, sizeof(gs));
        const int rc = rc_api_process_fetch_game_sets_server_response(&gs, &sr);
        if (rc != RC_OK || !gs.response.succeeded)
        {
            rc_api_destroy_fetch_game_sets_response(&gs);
            return fail(rc == RC_INVALID_JSON ? Failure::ServerTrouble : Failure::UnsupportedGame);
        }
        CatalogData d;
        d.gameId = gs.session_game_id ? gs.session_game_id : gs.id;
        d.gameTitle = cleanText(gs.title, kMaxCatalogTitle);
        std::set<uint32_t> seen;
        for (uint32_t s = 0; s < gs.num_sets; ++s)
        {
            const rc_api_achievement_set_definition_t &set = gs.sets[s];
            if (set.type != RC_ACHIEVEMENT_SET_TYPE_CORE && set.type != RC_ACHIEVEMENT_SET_TYPE_BONUS)
                continue;
            for (uint32_t i = 0; i < set.num_achievements && d.entries.size() < kMaxCatalogEntries; ++i)
            {
                const rc_api_achievement_definition_t &a = set.achievements[i];
                if (a.category != RC_ACHIEVEMENT_CATEGORY_CORE || !a.id || !seen.insert(a.id).second)
                    continue; // unofficial, a stray entry, or one that came twice
                CatalogEntry e;
                e.id = a.id;
                e.title = cleanText(a.title, kMaxCatalogTitle);
                e.description = cleanText(a.description, kMaxCatalogDescription);
                e.points = std::min<uint32_t>(a.points, 1000000);
                e.badgeUrl = cleanUrl(a.badge_url);
                e.badgeLockedUrl = cleanUrl(a.badge_locked_url);
                e.type = int(a.type);
                e.rarity = a.rarity >= 0.0f && a.rarity <= 100.0f ? a.rarity : 0.0f;
                e.order = uint32_t(d.entries.size());
                d.entries.push_back(std::move(e));
            }
        }
        rc_api_destroy_fetch_game_sets_response(&gs);
        if (!unlocksBody.empty())
        {
            const rc_api_server_response_t ur = asResponse(unlocksBody, 200);
            rc_api_fetch_user_unlocks_response_t us;
            std::memset(&us, 0, sizeof(us));
            if (rc_api_process_fetch_user_unlocks_server_response(&us, &ur) == RC_OK && us.response.succeeded)
            {
                const std::set<uint32_t> ids(us.achievement_ids, us.achievement_ids + us.num_achievement_ids);
                for (CatalogEntry &e : d.entries)
                    e.unlocked = ids.count(e.id) != 0;
            }
            else
            {
                rc_api_destroy_fetch_user_unlocks_response(&us);
                return fail(Failure::ServerTrouble);
            }
            rc_api_destroy_fetch_user_unlocks_response(&us);
        }
        orderForList(d.entries);
        d.totals = totals(d.entries);
        d.valid = true;
        out = std::move(d);
        if (why)
            *why = Failure::None;
        return true;
    }

    // ---- the refresh --------------------------------------------------------------------------------------------------------
    // what the token-reading thread hands over
    struct Catalog::Shared
    {
        std::mutex mutex;
        bool done = false, found = false;
        Credentials creds;
    };

    Catalog::Catalog(Options options) : opt_(std::move(options)), shared_(std::make_shared<Shared>()) {}

    Catalog::~Catalog()
    {
        wipeCredentials(creds_);
        std::lock_guard<std::mutex> lk(shared_->mutex);
        wipeCredentials(shared_->creds); // a reader thread that is still on its way hands its answer to nobody
        shared_->done = false;
    }

    int64_t Catalog::now() const
    {
        if (opt_.clock)
            return opt_.clock();
        return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    }

    bool Catalog::due() const
    {
        return !data_.valid || data_.fetchedAt <= 0 || now() - data_.fetchedAt >= kMinRefreshSeconds || now() < data_.fetchedAt;
    }

    int64_t Catalog::secondsUntilDue() const
    {
        if (due())
            return 0;
        return std::max<int64_t>(1, kMinRefreshSeconds - (now() - data_.fetchedAt));
    }

    void Catalog::loadCache()
    {
        data_ = CatalogData();
        const fs::path dir = opt_.dir / "catalog";
        std::string sets, unlocks, meta;
        if (!sa_util::readFile(dir / "sets.json", sets) || !sa_util::readFile(dir / "unlocks.json", unlocks) || !sa_util::readFile(dir / "meta.ini", meta))
            return;
        std::string user;
        int64_t at = 0;
        uint32_t score = 0;
        for (const std::string &line : sa_util::splitParts(meta, '\n'))
        {
            std::string k, v;
            if (!sa_util::splitLine(line, k, v))
                continue;
            if (k == "user")
                user = v;
            else if (k == "fetched")
                at = std::atoll(v.c_str());
            else if (k == "score")
                score = uint32_t(std::atoll(v.c_str()));
        }
        const Info info = opt_.account->info();
        if (user.empty() || user != info.user)
            return; // another player's list: not shown to this one
        CatalogData d;
        if (!parseCatalog(sets, unlocks, d))
            return;
        d.user = user;
        d.fetchedAt = at;
        d.score = score;
        data_ = std::move(d);
    }

    void Catalog::writeCache(const std::string &sets, const std::string &unlocks)
    {
        const fs::path dir = opt_.dir / "catalog";
        std::error_code ec;
        fs::create_directories(dir, ec);
        sa_util::writeFileAtomic(dir / "sets.json", sets);
        sa_util::writeFileAtomic(dir / "unlocks.json", unlocks);
        sa_util::writeFileAtomic(dir / "meta.ini", "user=" + data_.user + "\nfetched=" + std::to_string(data_.fetchedAt) + "\nscore=" + std::to_string(data_.score) + "\n");
    }

    void Catalog::clear()
    {
        ++generation_; // a refresh that is on its way is dropped
        loading_ = false;
        data_ = CatalogData();
        failure_ = Failure::None;
        wipeCredentials(creds_);
        setsBody_.clear();
        std::error_code ec;
        fs::remove_all(opt_.dir / "catalog", ec);
    }

    bool Catalog::start(bool force)
    {
        if (!opt_.account || loading_)
            return false;
        const Info info = opt_.account->info();
        if (!info.enabled || (info.state != State::SignedIn && info.state != State::Offline))
            return false; // off: NOTHING is sent; signed out or "sign in again": there is no token to ask with
        if (!force && !due())
            return false;
        loading_ = true;
        called_ = false;
        failure_ = Failure::None;
        shared_ = std::make_shared<Shared>();
        std::shared_ptr<Shared> shared = shared_;
        const auto store = opt_.account->store();
        // the token is read on a thread of its own: a Secret Service or a sealing call can take a moment, the window never waits for it
        std::thread([shared, store] {
            Credentials c;
            const bool ok = store.load(c);
            std::lock_guard<std::mutex> lk(shared->mutex);
            shared->found = ok && !c.token.empty();
            if (shared->found)
                shared->creds = c;
            wipeCredentials(c);
            shared->done = true;
        }).detach();
        return true;
    }

    void Catalog::send(const std::string &api)
    {
        HttpServer &server = opt_.account->server();
        rc_api_host_t host;
        std::memset(&host, 0, sizeof(host));
        host.host = server.testOrigin().empty() ? nullptr : server.testOrigin().c_str();
        host.media_host = host.host;
        rc_api_request_t req;
        std::memset(&req, 0, sizeof(req));
        int rc = RC_INVALID_STATE;
        if (api == "login")
        {
            rc_api_login_request_t p;
            std::memset(&p, 0, sizeof(p));
            p.username = creds_.user.c_str();
            p.api_token = creds_.token.c_str();
            rc = rc_api_init_login_request_hosted(&req, &p, &host);
        }
        else if (api == "sets")
        {
            rc_api_fetch_game_sets_request_t p;
            std::memset(&p, 0, sizeof(p));
            p.username = creds_.user.c_str();
            p.api_token = creds_.token.c_str();
            p.game_hash = opt_.hash.c_str();
            rc = rc_api_init_fetch_game_sets_request_hosted(&req, &p, &host);
        }
        else
        {
            rc_api_fetch_user_unlocks_request_t p;
            std::memset(&p, 0, sizeof(p));
            p.username = creds_.user.c_str();
            p.api_token = creds_.token.c_str();
            p.game_id = pendingGameId_; // set by onSets
            p.hardcore = 0;           // casual only: the hardcore list is never asked for
            rc = rc_api_init_fetch_user_unlocks_request_hosted(&req, &p, &host);
        }
        if (rc != RC_OK)
        {
            finish(Failure::ServerTrouble);
            return;
        }
        Request r;
        r.url = req.url ? req.url : "";
        r.postData = req.post_data ? req.post_data : "";
        r.contentType = req.content_type ? req.content_type : "";
        if (req.post_data) // the body holds the token: the library's copy is wiped before it is freed
            std::memset(const_cast<char *>(req.post_data), 0, std::strlen(req.post_data));
        rc_api_destroy_request(&req);
        ++sent_;
        const uint64_t gen = generation_;
        auto handle = [this, gen, api](const Response &resp) {
            if (gen != generation_ || !loading_)
                return; // cleared, or finished, meanwhile
            if (api == "login")
                onLogin(resp.httpStatus, resp.body);
            else if (api == "sets")
                onSets(resp.httpStatus, resp.body);
            else
                onUnlocks(resp.httpStatus, resp.body);
        };
        server.call(r, handle);
        sa_https::wipe(r.postData);
    }

    void Catalog::tick()
    {
        if (!loading_ || called_)
            return;
        Credentials c;
        bool found = false;
        {
            std::lock_guard<std::mutex> lk(shared_->mutex);
            if (!shared_->done)
                return;
            found = shared_->found;
            if (found)
                c = shared_->creds;
            wipeCredentials(shared_->creds);
        }
        called_ = true;
        if (!found)
        {
            opt_.account->refresh(); // no token any more (the other program signed out): the account looks again, the page shows "signed out"
            finish(Failure::None);
            return;
        }
        creds_ = c;
        wipeCredentials(c);
        send("login");
    }

    void Catalog::finish(Failure f)
    {
        failure_ = f;
        loading_ = false;
        wipeCredentials(creds_);
        setsBody_.clear();
    }

    // a refusal of the token at any of the three calls: the account says "sign in again"
    static bool tokenGone(Failure f) { return f == Failure::TokenRefused || f == Failure::WrongCredentials; }

    void Catalog::onLogin(int status, const std::string &bodyIn)
    {
        std::string body = bodyIn; // the answer holds the token: this copy is wiped below
        Failure f = classifyAnswer(status, body, true);
        if (f == Failure::None)
        {
            const rc_api_server_response_t sr = asResponse(body, status);
            rc_api_login_response_t lr;
            std::memset(&lr, 0, sizeof(lr));
            const int rc = rc_api_process_login_server_response(&lr, &sr);
            if (rc == RC_OK && lr.response.succeeded)
                score_ = lr.score_softcore;
            else
                f = rc == RC_INVALID_CREDENTIALS ? Failure::TokenRefused : rc == RC_ACCESS_DENIED ? Failure::AccountRefused : Failure::ServerTrouble;
            if (lr.api_token)
                std::memset(const_cast<char *>(lr.api_token), 0, std::strlen(lr.api_token));
            rc_api_destroy_login_response(&lr);
        }
        sa_https::wipe(body);
        if (tokenGone(f))
            opt_.account->markTokenRefused();
        if (f != Failure::None)
        {
            finish(f);
            return;
        }
        opt_.account->setScore(score_);
        send("sets");
    }

    void Catalog::onSets(int status, const std::string &body)
    {
        Failure f = classifyAnswer(status, body, false);
        CatalogData d;
        if (f == Failure::None && !parseCatalog(body, "", d, &f) && f == Failure::None)
            f = Failure::ServerTrouble;
        if (tokenGone(f))
            opt_.account->markTokenRefused();
        if (f != Failure::None)
        {
            finish(f);
            return;
        }
        pendingGameId_ = d.gameId;
        setsBody_ = body;
        send("unlocks");
    }

    void Catalog::onUnlocks(int status, const std::string &body)
    {
        Failure f = classifyAnswer(status, body, false);
        CatalogData d;
        if (f == Failure::None && !parseCatalog(setsBody_, body, d, &f) && f == Failure::None)
            f = Failure::ServerTrouble;
        if (tokenGone(f))
            opt_.account->markTokenRefused();
        if (f != Failure::None)
        {
            finish(f);
            return;
        }
        const Info info = opt_.account->info();
        d.user = info.user.empty() ? creds_.user : info.user;
        d.score = score_;
        d.fetchedAt = now();
        data_ = std::move(d);
        writeCache(setsBody_, body);
        finish(Failure::None);
    }
}
