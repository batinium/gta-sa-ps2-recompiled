// [sa] See core/achievements/client.h and docs/ACHIEVEMENTS.md.
#include "core/achievements/client.h"

#include "rc_api_request.h"
#include "rc_api_runtime.h"
#include "rc_client.h"
#include "rc_consoles.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <ctime>

namespace core::ach
{
    // ---- MemoryMap -------------------------------------------------------------------------------------------------------

    MemoryMap::MemoryMap(Provider p, std::vector<MovedRange> ranges) : provider_(std::move(p))
    {
        setRanges(std::move(ranges));
    }

    void MemoryMap::setRanges(std::vector<MovedRange> ranges)
    {
        std::sort(ranges.begin(), ranges.end(), [](const MovedRange &a, const MovedRange &b) { return a.from < b.from; });
        ranges_.clear();
        for (const MovedRange &r : ranges)
        {
            if (r.length == 0)
                continue;
            if (!ranges_.empty() && uint64_t(ranges_.back().from) + ranges_.back().length > r.from) // overlap: the first one wins
                continue;
            ranges_.push_back(r);
        }
    }

    uint32_t MemoryMap::read(uint32_t ra, uint8_t *out, uint32_t n) const
    {
        if (!out || n == 0 || n > 0x10000u)
            return 0;
        const uint64_t end = uint64_t(ra) + n;
        const bool inRam = end <= kRaRamBytes;
        const bool inScratch = ra >= kRaScratchBase && end <= uint64_t(kRaScratchBase) + kRaScratchBytes;
        if (!inRam && !inScratch) // outside both regions, or across the end of one (RAM into the scratchpad is not one memory)
            return 0;
        const GuestMemory m = provider_ ? provider_() : GuestMemory{};
        uint32_t done = 0;
        while (done < n)
        {
            const uint32_t a = ra + done, left = n - done;
            uint32_t chunk = left;
            const uint8_t *src = nullptr;
            // the range with the greatest `from` <= a, and the first one after it
            auto next = std::upper_bound(ranges_.begin(), ranges_.end(), a, [](uint32_t v, const MovedRange &r) { return v < r.from; });
            const MovedRange *hit = nullptr;
            if (next != ranges_.begin())
            {
                const MovedRange &r = *(next - 1);
                if (uint64_t(a) < uint64_t(r.from) + r.length)
                    hit = &r;
            }
            if (hit)
            {
                const uint32_t off = a - hit->from;
                chunk = std::min(left, hit->length - off);
                const uint64_t to = uint64_t(hit->to) + off; // always a place in the guest RAM (it may be above 32 MB)
                if (!m.ram || to + chunk > m.ramBytes)
                    return 0;
                src = m.ram + to;
            }
            else
            {
                if (next != ranges_.end())
                    chunk = std::min(left, next->from - a);
                if (inRam)
                {
                    if (!m.ram || uint64_t(a) + chunk > m.ramBytes)
                        return 0;
                    src = m.ram + a;
                }
                else
                {
                    const uint32_t off = a - kRaScratchBase;
                    if (!m.scratch || uint64_t(off) + chunk > std::min(m.scratchBytes, kRaScratchBytes))
                        return 0;
                    src = m.scratch + off;
                }
            }
            std::memcpy(out + done, src, chunk);
            done += chunk;
        }
        return n;
    }

    // ---- SessionLock -------------------------------------------------------------------------------------------------------

    void SessionLock::cheatUsed(const char *reason)
    {
        calls_.fetch_add(1);
        std::function<void(const std::string &)> observer;
        std::string first;
        {
            std::lock_guard<std::mutex> lk(mutex_);
            if (locked_.load())
                return;
            reason_ = reason && *reason ? reason : "unspecified";
            first = reason_;
            if (strict_.load(std::memory_order_acquire))
                observer = observer_;
            locked_.store(true, std::memory_order_release);
        }
        if (observer)
            observer(first);
    }

    std::string SessionLock::reason() const
    {
        std::lock_guard<std::mutex> lk(mutex_);
        return reason_;
    }

    void SessionLock::setObserver(std::function<void(const std::string &)> fn)
    {
        std::lock_guard<std::mutex> lk(mutex_);
        observer_ = std::move(fn);
    }

    void SessionLock::resetForTest()
    {
        std::lock_guard<std::mutex> lk(mutex_);
        locked_.store(false);
        calls_.store(0);
        reason_.clear();
        observer_ = nullptr;
    }

    SessionLock &sessionLock()
    {
        static SessionLock lock;
        return lock;
    }

    // ---- server, user agent ------------------------------------------------------------------------------------------------

    void OfflineServer::call(const Request &, std::function<void(const Response &)> done)
    {
        Response r;
        r.httpStatus = kRetryableClientError;
        r.body = "offline";
        done(r);
    }

    static std::string &productName()
    {
        static std::string name = "GTASARecompiled"; // the default from before there was a second game
        return name;
    }
    void setProduct(const char *name) { productName() = name; }
    const std::string &product() { return productName(); }
    std::string buildUserAgent(const std::string &version, const std::string &system)
    {
        auto clean = [](const std::string &s) {
            std::string o;
            for (char c : s)
                if (static_cast<unsigned char>(c) >= 0x20 && static_cast<unsigned char>(c) < 0x7F && c != '(' && c != ')')
                    o.push_back(c);
            const size_t a = o.find_first_not_of(' '), b = o.find_last_not_of(' ');
            return a == std::string::npos ? std::string() : o.substr(a, b - a + 1);
        };
        const std::string v = clean(version), sys = clean(system);
        return product() + "/" + (v.empty() ? std::string("unknown") : v) + " (" + (sys.empty() ? std::string("unknown") : sys) + ")";
    }

    namespace
    {
        // one field of a form-encoded request body ("r=awardachievement&u=NAME&t=...&a=9001&m=HASH&o=12"); "" when absent. Only the
        // fields the journal needs are ever read: the token's field is never touched.
        std::string formField(const std::string &post, const char *key)
        {
            const std::string k = std::string(key) + "=";
            size_t at = post.compare(0, k.size(), k) == 0 ? 0 : post.find("&" + k);
            if (at == std::string::npos)
                return "";
            at += (at == 0 ? 0 : 1) + k.size();
            const size_t end = post.find('&', at);
            return post.substr(at, end == std::string::npos ? std::string::npos : end - at);
        }
        bool isAwardRequest(const Request &r) { return r.postData.find("r=awardachievement") != std::string::npos || r.url.find("r=awardachievement") != std::string::npos; }
        // The journal entry an award request stands for ({} when it is not one the journal can keep: no user, no hash, hardcore).
        JournalEntry entryOfAward(const Request &r, int64_t unixNow)
        {
            JournalEntry e;
            if (formField(r.postData, "h") != "0")
                return e; // casual only; a request that says otherwise is not journaled (and cannot exist)
            const unsigned long id = std::strtoul(formField(r.postData, "a").c_str(), nullptr, 10);
            const unsigned long since = std::strtoul(formField(r.postData, "o").c_str(), nullptr, 10);
            e.id = static_cast<uint32_t>(id);
            e.user = formField(r.postData, "u");
            e.hash = formField(r.postData, "m");
            e.unlockedAt = std::max<int64_t>(0, unixNow - static_cast<int64_t>(since));
            if (!Journal::plainUser(e.user) || !Journal::plainHash(e.hash))
                return JournalEntry();
            return e;
        }
    }

    // ---- rcheevos' callbacks -------------------------------------------------------------------------------------------------

    struct Glue
    {
        static Core *self(rc_client_t *c) { return static_cast<Core *>(rc_client_get_userdata(c)); }

        static uint32_t read(uint32_t address, uint8_t *buffer, uint32_t numBytes, rc_client_t *c)
        {
            Core *core = self(c);
            ++core->stats_.reads;
            const uint32_t got = core->config_.memory.read(address, buffer, numBytes);
            if (!got)
                ++core->stats_.readsFailed;
            return got;
        }

        static void server(const rc_api_request_t *request, rc_client_server_callback_t callback, void *callbackData, rc_client_t *c)
        {
            Core *core = self(c);
            Request r;
            r.url = request->url ? request->url : "";
            r.postData = request->post_data ? request->post_data : "";
            r.contentType = request->content_type ? request->content_type : "";
            r.userAgent = core->fullUserAgent_;
            auto answer = [callback, callbackData](int status, const std::string &body) {
                rc_api_server_response_t sr;
                std::memset(&sr, 0, sizeof(sr));
                sr.body = body.c_str();
                sr.body_length = body.size();
                sr.http_status_code = status;
                callback(&sr, callbackData);
            };
            const bool award = isAwardRequest(r);
            if (award && core->lock_->locked()) // belt and braces: an unlock never leaves once the session is locked
            {
                ++core->stats_.droppedUnlocks;
                answer(kClientError, "session locked");
                return;
            }
            JournalEntry entry; // an unlock the server has not confirmed is on disk from here until it is
            if (award && core->config_.journal)
            {
                entry = entryOfAward(r, core->config_.unixSeconds());
                if (entry.id)
                {
                    core->config_.journal->note(entry);
                    core->config_.journal->setInFlight(entry.id, entry.user, entry.hash, true);
                }
            }
            ++core->stats_.requests;
            Server *srv = core->config_.server ? core->config_.server : &core->offline_;
            std::shared_ptr<Core::Gate> gate = core->gate_;
            srv->call(r, [gate, answer, core, entry](const Response &resp) {
                std::lock_guard<std::recursive_mutex> lk(gate->mutex);
                if (!gate->alive)
                    return;
                if (entry.id)
                    core->awardAnswered(entry, resp.httpStatus, resp.body);
                answer(resp.httpStatus, resp.body);
            });
        }

        static void event(const rc_client_event_t *e, rc_client_t *c)
        {
            Core *core = self(c);
            Core::Queued q;
            auto str = [](const char *s) { return std::string(s ? s : ""); };
            switch (e->type)
            {
            case RC_CLIENT_EVENT_ACHIEVEMENT_TRIGGERED:
                if (core->lock_->locked()) // a trigger that slipped through a frame the lock came in the middle of: not shown, not sent
                {
                    ++core->stats_.droppedUnlocks;
                    return;
                }
                q.type = Core::Queued::Unlock;
                q.unlock.id = e->achievement->id;
                q.unlock.title = str(e->achievement->title);
                q.unlock.description = str(e->achievement->description);
                q.unlock.badgeName = str(e->achievement->badge_name);
                q.unlock.badgeUrl = str(e->achievement->badge_url);
                q.unlock.points = e->achievement->points;
                q.unlock.type = e->achievement->type;
                break;
            case RC_CLIENT_EVENT_ACHIEVEMENT_PROGRESS_INDICATOR_SHOW:
            case RC_CLIENT_EVENT_ACHIEVEMENT_PROGRESS_INDICATOR_UPDATE:
            case RC_CLIENT_EVENT_ACHIEVEMENT_PROGRESS_INDICATOR_HIDE:
                q.type = Core::Queued::Progress;
                q.progress.kind = e->type == RC_CLIENT_EVENT_ACHIEVEMENT_PROGRESS_INDICATOR_SHOW     ? ProgressEvent::Show
                                  : e->type == RC_CLIENT_EVENT_ACHIEVEMENT_PROGRESS_INDICATOR_UPDATE ? ProgressEvent::Update
                                                                                                      : ProgressEvent::Hide;
                if (e->achievement)
                {
                    q.progress.id = e->achievement->id;
                    q.progress.title = str(e->achievement->title);
                    q.progress.measured = str(e->achievement->measured_progress);
                    q.progress.percent = e->achievement->measured_percent;
                }
                break;
            case RC_CLIENT_EVENT_ACHIEVEMENT_CHALLENGE_INDICATOR_SHOW:
            case RC_CLIENT_EVENT_ACHIEVEMENT_CHALLENGE_INDICATOR_HIDE:
                q.type = Core::Queued::Challenge;
                q.challenge.show = e->type == RC_CLIENT_EVENT_ACHIEVEMENT_CHALLENGE_INDICATOR_SHOW;
                if (e->achievement)
                {
                    q.challenge.id = e->achievement->id;
                    q.challenge.title = str(e->achievement->title);
                    q.challenge.badgeUrl = str(e->achievement->badge_url);
                }
                break;
            case RC_CLIENT_EVENT_SERVER_ERROR:
                q.type = Core::Queued::ServerError;
                if (e->server_error)
                {
                    q.serverError.api = str(e->server_error->api);
                    q.serverError.message = str(e->server_error->error_message);
                    q.serverError.relatedId = e->server_error->related_id;
                }
                break;
            case RC_CLIENT_EVENT_DISCONNECTED:
                q.type = Core::Queued::Disconnected;
                break;
            case RC_CLIENT_EVENT_RECONNECTED:
                q.type = Core::Queued::Reconnected;
                break;
            default: // leaderboards, game completed, reset: not used in this stage
                return;
            }
            core->push(std::move(q));
        }

        static void result(int result, const char *message, rc_client_t *, void *userdata)
        {
            std::unique_ptr<ResultFn> fn(static_cast<ResultFn *>(userdata));
            if (*fn)
                (*fn)(result, message ? message : "");
        }

        static void loaded(int res, const char *message, rc_client_t *c, void *userdata)
        {
            if (res == RC_OK)
                self(c)->queueSetLoaded();
            result(res, message, c, userdata);
        }

        static void log(const char *message, const rc_client_t *c)
        {
            Core *core = static_cast<Core *>(rc_client_get_userdata(c));
            if (core && core->config_.log)
                core->config_.log(message ? message : "");
        }
    };

    // ---- Core ---------------------------------------------------------------------------------------------------------------

    Core::Core(Config config) : config_(std::move(config)), gate_(std::make_shared<Gate>())
    {
        lock_ = config_.lock ? config_.lock : &sessionLock();
        if (!config_.unixSeconds)
            config_.unixSeconds = [] { return static_cast<int64_t>(std::time(nullptr)); };
        if (!config_.clockMs)
            config_.clockMs = [] {
                return int64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
            };
        client_ = rc_client_create(&Glue::read, &Glue::server);
        rc_client_set_hardcore_enabled(client_, 0); // FIRST: casual only (rc_client starts with hardcore ON), and no code turns it on
        rc_client_set_userdata(client_, this);
        rc_client_set_event_handler(client_, &Glue::event);
        if (!config_.host.empty())
        {
            rc_client_set_host(client_, config_.host.c_str());   // the local test server (core/achievements/net.h): never a real host
            rc_api_set_image_host(config_.host.c_str());         // its badge pictures too (a process-wide switch of rcheevos)
        }
        rc_client_set_allow_background_memory_reads(client_, 0); // every read happens in frame() / idle, on the game thread
        if (config_.log)
            rc_client_enable_logging(client_, RC_CLIENT_LOG_LEVEL_WARN, &Glue::log);
        char clause[64] = {};
        rc_client_get_user_agent_clause(client_, clause, sizeof(clause));
        fullUserAgent_ = config_.userAgent.empty() ? std::string(clause) : config_.userAgent + " " + clause;
    }

    Core::~Core()
    {
        {
            std::lock_guard<std::recursive_mutex> lk(gate_->mutex); // a late `done` of the server finds the gate closed
            gate_->alive = false;
        }
        if (client_)
            rc_client_destroy(client_);
        client_ = nullptr;
    }

    void Core::push(Queued q)
    {
        std::lock_guard<std::mutex> lk(queueMutex_);
        queue_.push_back(std::move(q));
    }

    void Core::queueSetLoaded()
    {
        const rc_client_game_t *g = rc_client_get_game_info(client_);
        rc_client_user_game_summary_t s;
        std::memset(&s, 0, sizeof(s));
        rc_client_get_user_game_summary(client_, &s);
        Queued q;
        q.type = Queued::SetLoaded;
        q.setLoaded.gameId = g ? g->id : 0;
        q.setLoaded.title = g && g->title ? g->title : "";
        const rc_client_user_t *u = rc_client_get_user_info(client_);
        q.setLoaded.user = u && u->display_name ? u->display_name : "";
        q.setLoaded.achievements = s.num_core_achievements;
        q.setLoaded.unlocked = s.num_unlocked_achievements;
        q.setLoaded.points = s.points_core;
        q.setLoaded.pointsUnlocked = s.points_unlocked;
        push(std::move(q));
    }

    void Core::pump()
    {
        if (config_.server)
            config_.server->poll(); // the answers of the worker threads reach rc_client here (its callbacks may queue events)
        std::deque<Queued> batch;
        {
            std::lock_guard<std::mutex> lk(queueMutex_);
            batch.swap(queue_);
        }
        Listener *l = config_.listener;
        if (!l)
            return;
        for (const Queued &q : batch)
            switch (q.type)
            {
            case Queued::Unlock: l->onUnlock(q.unlock); break;
            case Queued::Progress: l->onProgress(q.progress); break;
            case Queued::Challenge: l->onChallenge(q.challenge); break;
            case Queued::ServerError: l->onServerError(q.serverError); break;
            case Queued::Disconnected: l->onDisconnected(); break;
            case Queued::Reconnected: l->onReconnected(); break;
            case Queued::SetLoaded: l->onSetLoaded(q.setLoaded); break;
            case Queued::GivenUp: l->onUnlockGivenUp(q.givenUpId); break;
            }
    }

    void Core::frame(bool halted)
    {
        if (!client_)
            return;
        std::lock_guard<std::mutex> lk(frameMutex_);
        frameCount_.fetch_add(1, std::memory_order_relaxed);
        if (rc_client_get_hardcore_enabled(client_)) // cannot happen (nothing enables it); the cost is one load
            rc_client_set_hardcore_enabled(client_, 0);
        const bool locked = lock_->locked();
        if (locked || halted)
        {
            if (locked)
                ++stats_.lockedFrames;
            const int64_t now = config_.clockMs();
            if (lastIdleMs_ < 0 || now - lastIdleMs_ >= config_.idleEveryMs)
            {
                lastIdleMs_ = now;
                ++stats_.idles;
                rc_client_idle(client_);
            }
        }
        else
        {
            ++stats_.doFrames;
            rc_client_do_frame(client_);
        }
        pump();
    }

    void Core::vblank(uint64_t tick)
    {
        ++stats_.vblankCalls;
        uint64_t n = 1;
        if (haveTick_ && tick >= lastTick_)
        {
            n = tick - lastTick_;
            if (n > config_.maxCatchUp)
            {
                n = config_.maxCatchUp;
                ++stats_.catchUpCut;
            }
        }
        haveTick_ = true;
        lastTick_ = tick;
        for (uint64_t i = 0; i < n; ++i)
            frame(false);
    }

    void Core::hostIdle()
    {
        if (!client_)
            return;
        const int64_t now = config_.clockMs();
        const uint64_t f = frameCount_.load(std::memory_order_relaxed);
        if (f != hostSeenFrames_)
        {
            hostSeenFrames_ = f; // the game is running: nothing to do here
            hostSeenMs_ = now;
            return;
        }
        if (now - hostSeenMs_ < config_.haltedAfterMs)
            return;
        {
            std::unique_lock<std::mutex> lk(frameMutex_, std::try_to_lock);
            if (!lk.owns_lock() || (lastIdleMs_ >= 0 && now - lastIdleMs_ < config_.idleEveryMs))
                return;
            lastIdleMs_ = now;
            ++stats_.idles;
            rc_client_idle(client_);
        }
        pump();
    }

    void Core::loginWithToken(const std::string &user, const std::string &token, ResultFn done)
    {
        rc_client_begin_login_with_token(client_, user.c_str(), token.c_str(), &Glue::result, new ResultFn(std::move(done)));
    }

    void Core::loadGame(const std::string &hash, ResultFn done)
    {
        rc_client_begin_load_game(client_, hash.c_str(), &Glue::loaded, new ResultFn(std::move(done)));
    }

    void Core::unloadGame() { rc_client_unload_game(client_); }
    void Core::logout() { rc_client_logout(client_); }

    // The journal's bookkeeping for one answer to an award request (rc_client's own, or a resend): confirmed (or "already unlocked")
    // removes the entry, an answer with a body that is not a confirmation counts a refusal, no answer changes nothing.
    Core::Award Core::awardAnswered(const JournalEntry &entry, int status, const std::string &body)
    {
        Journal *j = config_.journal;
        if (!j)
            return Award::NoAnswer;
        j->setInFlight(entry.id, entry.user, entry.hash, false);
        if (status <= 0 || body.empty())
            return Award::NoAnswer; // nobody answered (or nothing useful): kept, sent again later
        rc_api_server_response_t sr;
        std::memset(&sr, 0, sizeof(sr));
        sr.body = body.c_str();
        sr.body_length = body.size();
        sr.http_status_code = status;
        rc_api_award_achievement_response_t resp;
        const int result = rc_api_process_award_achievement_server_response(&resp, &sr);
        const bool ok = result == RC_OK && resp.response.succeeded; // rcheevos counts "User already has ..." as a success
        rc_api_destroy_award_achievement_response(&resp);
        if (ok)
        {
            j->confirm(entry.id, entry.user, entry.hash);
            return Award::Confirmed;
        }
        if (status >= 500 || status == 429)
            return Award::NoAnswer; // the server is in trouble, not refusing this unlock: kept, no refusal counted
        if (j->refused(entry.id, entry.user, entry.hash))
        {
            Queued q;
            q.type = Queued::GivenUp;
            q.givenUpId = entry.id;
            push(std::move(q));
        }
        return Award::Refused;
    }

    void Core::resendAward(const JournalEntry &entry, const std::string &token, std::function<void(Award)> done)
    {
        if (!client_ || !config_.journal || lock_->locked())
        {
            ++stats_.droppedUnlocks;
            if (done)
                done(Award::Locked);
            return;
        }
        rc_api_award_achievement_request_t params;
        std::memset(&params, 0, sizeof(params));
        params.username = entry.user.c_str();
        params.api_token = token.c_str();
        params.achievement_id = entry.id;
        params.hardcore = 0; // casual only
        params.game_hash = entry.hash.c_str();
        const int64_t since = std::max<int64_t>(1, config_.unixSeconds() - entry.unlockedAt); // 0 would leave the field out
        params.seconds_since_unlock = static_cast<uint32_t>(std::min<int64_t>(since, 0x7FFFFFFF));
        rc_api_host_t host;
        std::memset(&host, 0, sizeof(host));
        host.host = config_.host.empty() ? nullptr : config_.host.c_str();
        rc_api_request_t request;
        if (rc_api_init_award_achievement_request_hosted(&request, &params, &host) != RC_OK)
        {
            if (done)
                done(Award::NoAnswer);
            return;
        }
        Request r;
        r.url = request.url ? request.url : "";
        r.postData = request.post_data ? request.post_data : "";
        r.contentType = request.content_type ? request.content_type : "";
        r.userAgent = fullUserAgent_;
        rc_api_destroy_request(&request); // wipes the buffer the token was written to
        config_.journal->setInFlight(entry.id, entry.user, entry.hash, true);
        ++stats_.requests;
        Server *srv = config_.server ? config_.server : &offline_;
        std::shared_ptr<Gate> gate = gate_;
        srv->call(r, [this, gate, entry, done](const Response &resp) {
            std::lock_guard<std::recursive_mutex> lk(gate->mutex);
            if (!gate->alive)
                return;
            const Award a = awardAnswered(entry, resp.httpStatus, resp.body);
            if (done)
                done(a);
        });
        std::memset(&r.postData[0], 0, r.postData.size()); // the token is in it
    }
    std::vector<AchievementInfo> Core::achievements()
    {
        std::vector<AchievementInfo> out;
        if (!client_ || !rc_client_is_game_loaded(client_))
            return out;
        rc_client_achievement_list_t *list = rc_client_create_achievement_list(client_, RC_CLIENT_ACHIEVEMENT_CATEGORY_CORE, RC_CLIENT_ACHIEVEMENT_LIST_GROUPING_PROGRESS);
        if (!list)
            return out;
        char url[256];
        for (uint32_t b = 0; b < list->num_buckets; ++b)
        {
            const rc_client_achievement_bucket_t &bucket = list->buckets[b];
            for (uint32_t i = 0; i < bucket.num_achievements; ++i)
            {
                const rc_client_achievement_t *a = bucket.achievements[i];
                AchievementInfo info;
                info.id = a->id;
                info.title = a->title ? a->title : "";
                info.description = a->description ? a->description : "";
                info.points = a->points;
                if (rc_client_achievement_get_image_url(a, RC_CLIENT_ACHIEVEMENT_STATE_UNLOCKED, url, sizeof(url)) == RC_OK)
                    info.badgeUrl = url;
                if (rc_client_achievement_get_image_url(a, RC_CLIENT_ACHIEVEMENT_STATE_ACTIVE, url, sizeof(url)) == RC_OK)
                    info.badgeLockedUrl = url;
                info.progress = a->measured_progress;
                info.percent = a->measured_percent;
                info.unlocked = a->unlocked != 0;
                info.unlockTime = static_cast<int64_t>(a->unlock_time);
                info.rarity = a->rarity;
                info.bucket = bucket.bucket_type;
                info.type = a->type;
                out.push_back(std::move(info));
            }
        }
        rc_client_destroy_achievement_list(list);
        return out;
    }

    SetSummary Core::summary()
    {
        SetSummary s;
        if (!client_)
            return s;
        const rc_client_user_t *u = rc_client_get_user_info(client_);
        if (u)
        {
            s.user = u->display_name ? u->display_name : "";
            s.score = u->score_softcore;
        }
        s.loaded = rc_client_is_game_loaded(client_) != 0;
        if (!s.loaded)
            return s;
        const rc_client_game_t *g = rc_client_get_game_info(client_);
        s.gameId = g ? g->id : 0;
        s.title = g && g->title ? g->title : "";
        rc_client_user_game_summary_t sum;
        std::memset(&sum, 0, sizeof(sum));
        rc_client_get_user_game_summary(client_, &sum);
        s.achievements = sum.num_core_achievements;
        s.unlocked = sum.num_unlocked_achievements;
        s.points = sum.points_core;
        s.pointsUnlocked = sum.points_unlocked;
        return s;
    }

    bool Core::hardcoreEnabled() const { return client_ && rc_client_get_hardcore_enabled(client_) != 0; }
    bool Core::userLoggedIn() const { return client_ && rc_client_get_user_info(client_) != nullptr; }
    bool Core::gameLoaded() const { return client_ && rc_client_is_game_loaded(client_) != 0; }

    std::atomic<Core *> g_current{nullptr};
    namespace
    {
        std::unique_ptr<Core> g_owned;
        std::mutex g_ownedMutex;
    }

    Core *enable(Config config)
    {
        std::lock_guard<std::mutex> lk(g_ownedMutex);
        if (!g_owned)
        {
            g_owned.reset(new Core(std::move(config)));
            g_current.store(g_owned.get(), std::memory_order_release);
        }
        return g_owned.get();
    }

    void disable()
    {
        std::lock_guard<std::mutex> lk(g_ownedMutex);
        g_current.store(nullptr, std::memory_order_release);
        g_owned.reset();
    }
}
