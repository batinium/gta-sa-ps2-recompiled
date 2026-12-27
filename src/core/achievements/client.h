// [sa] RetroAchievements, the pure core (docs/ACHIEVEMENTS.md): owns the rc_client, answers its memory reads from a made-up or
// the live guest memory, forwards its events and its server calls through two small interfaces, and holds the session lock.
// No SDL, no runtime, no game addresses: tests/achievements runs it with made-up memory and a fake server on a computer
// (tools/achievements_check.py). The game side is sa_achievements.{h,cpp}.
//
// Casual only: rc_client_set_hardcore_enabled(0) is the first call after the client is created and nothing here turns it on.
// Threads: frame() and the memory reads run on the game thread; the server's `done` may be called from any thread; events
// are queued and handed to the listener from the next frame() / pump() on the caller's thread, so a listener never has to lock.
#pragma once

#include "core/achievements/journal.h"

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

struct rc_client_t; // rcheevos (rc_client.h)

namespace core::ach
{
    // ---- the memory RetroAchievements sees (PS2, rcheevos' consoleinfo.c) --------------------------------------------
    constexpr uint32_t kRaRamBytes = 0x02000000u;     // RA 0x00000000-0x01FFFFFF = EE RAM (RetroAchievements' map, not the guest RAM size)
    constexpr uint32_t kRaScratchBase = 0x02000000u;  // RA 0x02000000-0x02003FFF = scratchpad (0x70000000 on the EE): the RetroAchievements PS2 memory map
    constexpr uint32_t kRaScratchBytes = 0x4000u;

    // The memory behind the two RA regions. `ram` is the whole guest RAM (may be bigger than 32 MB: the moved tables live above it).
    struct GuestMemory
    {
        const uint8_t *ram = nullptr;
        uint32_t ramBytes = 0;
        const uint8_t *scratch = nullptr; // 16 KB
        uint32_t scratchBytes = 0;
    };

    // A table the build moved: the bytes RA names at [from, from + length) (the ORIGINAL address, scratchpad ones as RA
    // 0x0200xxxx) are read from guest RAM at `to` (same element layout, same index). Built from the build's constants in
    // sa_achievements_tables.h; tests pass their own.
    struct MovedRange
    {
        uint32_t from = 0;
        uint32_t length = 0;
        uint32_t to = 0;
        const char *name = "";
    };

    // The read callback's logic. read() returns `n` and fills `out`, or 0 when ANY byte is unreadable (outside the two RA
    // regions, a read crossing from one region into the other, past the end of the memory behind it, or a moved range whose new
    // place is outside the RAM). No partial reads. Any size and alignment up to 64 KB.
    class MemoryMap
    {
    public:
        using Provider = std::function<GuestMemory()>;
        MemoryMap() = default;
        explicit MemoryMap(Provider p, std::vector<MovedRange> ranges = {});
        void setProvider(Provider p) { provider_ = std::move(p); }
        void setRanges(std::vector<MovedRange> ranges); // sorted by `from`, overlapping ones are dropped
        const std::vector<MovedRange> &ranges() const { return ranges_; }
        uint32_t read(uint32_t raAddress, uint8_t *out, uint32_t n) const;

    private:
        Provider provider_;
        std::vector<MovedRange> ranges_;
    };

    // ---- local session eligibility --------------------------------------------------------------------------------
    // Record the first change. Strict local eligibility pauses frames and awards until the process ends.
    // Casual eligibility retains the reason and allows the normal client evaluation.
    class SessionLock
    {
    public:
        void cheatUsed(const char *reason); // any thread; the first reason is kept, later calls only count
        bool locked() const { return strict_.load(std::memory_order_acquire) && locked_.load(std::memory_order_acquire); }
        // Select once at game startup. Hits are retained even in casual eligibility mode.
        void setStrict(bool strict) { strict_.store(strict, std::memory_order_release); }
        std::string reason() const;         // the first reason ("" while unlocked)
        uint32_t calls() const { return calls_.load(); }
        void setObserver(std::function<void(const std::string &reason)> fn); // called once, on the thread of the first cheatUsed
        void resetForTest();                // tests only

    private:
        std::atomic<bool> strict_{true}; // tests and standalone clients retain the strict policy until configured
        std::atomic<bool> locked_{false};
        std::atomic<uint32_t> calls_{0};
        mutable std::mutex mutex_;
        std::string reason_;
        std::function<void(const std::string &)> observer_;
    };
    SessionLock &sessionLock();            // the process's one lock
    inline void lockSession(const char *reason) { sessionLock().cheatUsed(reason); }

    // ---- events out (the UI of a later stage consumes these) ---------------------------------------------------------
    struct UnlockEvent
    {
        uint32_t id = 0;
        std::string title, description, badgeName, badgeUrl;
        uint32_t points = 0;
        int type = 0; // rc_client's RC_CLIENT_ACHIEVEMENT_TYPE_*
    };
    struct ProgressEvent
    {
        enum Kind { Show, Update, Hide } kind = Show;
        uint32_t id = 0;
        std::string title, measured; // "12/50"
        float percent = 0.0f;
    };
    struct ChallengeEvent
    {
        bool show = true;
        uint32_t id = 0;
        std::string title, badgeUrl;
    };
    struct SetLoadedEvent
    {
        uint32_t gameId = 0;
        std::string title, user; // user: the signed-in player's display name ("" when unknown)
        uint32_t achievements = 0, unlocked = 0, points = 0, pointsUnlocked = 0;
    };
    struct ServerErrorEvent
    {
        std::string api, message;
        uint32_t relatedId = 0;
    };
    class Listener
    {
    public:
        virtual ~Listener() = default;
        virtual void onUnlock(const UnlockEvent &) {}
        virtual void onProgress(const ProgressEvent &) {}
        virtual void onChallenge(const ChallengeEvent &) {}
        virtual void onSetLoaded(const SetLoadedEvent &) {}
        virtual void onServerError(const ServerErrorEvent &) {}
        virtual void onDisconnected() {} // an unlock could not be sent (rc_client keeps it and retries)
        virtual void onReconnected() {}  // everything pending was sent
        virtual void onUnlockGivenUp(uint32_t /*achievementId*/) {} // the server refused an unlock again and again: it is dropped (the visible note)
    };

    // ---- the server (the only way out) ---------------------------------------------------------------------------------
    struct Request
    {
        std::string url, postData, contentType, userAgent;
    };
    struct Response
    {
        int httpStatus = 0; // the server's code; kClientError / kRetryableClientError when no answer came
        std::string body;
    };
    constexpr int kClientError = -1;          // rcheevos RC_API_SERVER_RESPONSE_CLIENT_ERROR: no answer, do not retry
    constexpr int kRetryableClientError = -2; // RC_API_SERVER_RESPONSE_RETRYABLE_CLIENT_ERROR: no answer, try again later
    class Server
    {
    public:
        virtual ~Server() = default;
        // `done` is called exactly once, on any thread, and not after the Core is destroyed.
        virtual void call(const Request &request, std::function<void(const Response &)> done) = 0;
        // Called by Core::pump() on the game thread (or the host's main thread while the game is halted), before the events go
        // out: a server that finishes its requests on worker threads hands the answers over HERE, so rc_client sees every
        // answer on the thread that evaluates the frames. The offline and the debug servers answer at once and have nothing.
        virtual void poll() {}
    };
    // The only implementation of this stage: no network at all, every call answers "offline".
    class OfflineServer : public Server
    {
    public:
        void call(const Request &, std::function<void(const Response &)> done) override;
    };

    // `GTASARecompiled/<VERSION> (<system and version>)`; control characters and parentheses in the parts are dropped.
    std::string buildUserAgent(const std::string &version, const std::string &system);
    // The program's name: the User-Agent's first word and the name its sign-in is kept under, so each game has its own. Said once, before
    // the first Account. Nothing said: "GTASARecompiled".
    void setProduct(const char *name);
    const std::string &product();

    // ---- the core --------------------------------------------------------------------------------------------------------
    using ResultFn = std::function<void(int result, const std::string &message)>; // result 0 = ok (rcheevos' RC_OK)

    struct Stats
    {
        uint64_t doFrames = 0;       // rc_client_do_frame calls (one per emulated video frame)
        uint64_t vblankCalls = 0;    // vblank() calls
        uint64_t idles = 0;          // rc_client_idle calls (the game halted, or the session locked)
        uint64_t lockedFrames = 0;   // frames that skipped processing because the session is locked
        uint64_t droppedUnlocks = 0; // unlock events and award requests refused by the lock
        uint64_t requests = 0;       // calls that reached the server interface
        uint64_t reads = 0, readsFailed = 0;
        uint64_t catchUpCut = 0;     // vblank() calls whose tick jump was cut to maxCatchUp
    };

    // What a screen shows about one achievement (rc_client_create_achievement_list, category core). Built on the game thread.
    struct AchievementInfo
    {
        enum Bucket { Unknown = 0, Locked = 1, Unlocked = 2, Unsupported = 3, Unofficial = 4, RecentlyUnlocked = 5, ActiveChallenge = 6, AlmostThere = 7, Unsynced = 8 };
        uint32_t id = 0;
        std::string title, description;
        uint32_t points = 0;
        std::string badgeUrl, badgeLockedUrl; // the pictures to fetch (HttpServer::badge); "" = none
        std::string progress;                 // "12/50" or ""
        float percent = 0.0f;                 // 0..100 of the measured progress (0 = none)
        bool unlocked = false;
        int64_t unlockTime = 0;               // UTC seconds, 0 = locked
        float rarity = 0.0f;                  // percent of players who have it; 0 = the server did not say
        int bucket = Unknown;                 // Bucket: AlmostThere = nearly done, Unsynced = unlocked here, not sent yet
        int type = 0;                         // RC_CLIENT_ACHIEVEMENT_TYPE_*
    };
    struct SetSummary
    {
        bool loaded = false;
        uint32_t gameId = 0;
        std::string title, user;
        uint32_t score = 0;                   // the player's softcore score (the sign-in's, kept up to date by rc_client)
        uint32_t achievements = 0, unlocked = 0, points = 0, pointsUnlocked = 0, unsynced = 0;
    };

    struct Config
    {
        MemoryMap memory;
        std::string host;                // "" = rcheevos' default (https://retroachievements.org); the test server's origin otherwise
        Server *server = nullptr;        // not owned; must outlive the Core
        Listener *listener = nullptr;    // not owned
        SessionLock *lock = nullptr;     // default: the process's lock
        std::string userAgent;           // buildUserAgent(...); rcheevos' own clause is appended
        std::function<int64_t()> clockMs; // default: the steady clock (tests: a fake one)
        std::function<void(const std::string &)> log; // rcheevos' error / warning lines (never request bodies); default: none
        int64_t idleEveryMs = 1000;      // while halted (or locked), rc_client_idle runs at most this often
        int64_t haltedAfterMs = 500;     // hostIdle(): no frame for this long means the whole game is halted
        uint32_t maxCatchUp = 8;         // vblank(): the most frames evaluated for one call (a tick count that jumped)
        Journal *journal = nullptr;      // not owned: every award request is noted here before it is sent, removed when the server has it
        std::function<int64_t()> unixSeconds; // default: the system clock (tests)
    };

    class Core
    {
    public:
        explicit Core(Config config); // creates the rc_client; hardcore is set off before anything else
        ~Core();
        Core(const Core &) = delete;
        Core &operator=(const Core &) = delete;

        // ONE evaluation = one emulated video frame, as a console emulator does it: in EVERY game state (play, pause menu, loading,
        // title, cutscenes), never skipped, because the "previous value" (delta) of every condition is the value of the frame before.
        // Skipping the frames of a loading screen makes a loaded save look like a jump inside play and can unlock a guarded
        // achievement. Game thread. halted false: rc_client_do_frame. halted true: only rc_client_idle (at most every idleEveryMs); the
        // game side never passes true while the game runs, see hostIdle(). Locked: idle only, never do_frame. Then the queued events
        // go to the listener.
        void frame(bool halted);
        // The emulated PS2 vertical blank number `tick` has started (59.94 per second of game time, whatever the display rate and the
        // game's own frame rate are): evaluates (tick - last tick) frames, the first call one. The same tick twice evaluates nothing;
        // a tick that went backwards (the emulator restarted) one; more than maxCatchUp are cut to maxCatchUp (counted in
        // Stats::catchUpCut). Game thread.
        void vblank(uint64_t tick);
        // Any thread (the host's main loop, once per host frame). When no frame has run for haltedAfterMs (the whole game is halted:
        // a stopped emulator, a stalled game thread), rc_client_idle runs at most every idleEveryMs and the events are delivered on
        // THIS thread; while frames run it does nothing. This is the only place the game side idles.
        void hostIdle();
        void pump(); // hand the server's answers (Server::poll) and then the queued events to the listener now (frame() does it)

        // The session. Stage 3 drives these over the real server; the tests drive them over a fake one.
        void loginWithToken(const std::string &user, const std::string &token, ResultFn done);
        void loadGame(const std::string &hash, ResultFn done); // after the login; the set is active from the next frame()
        void unloadGame();
        void logout();
        // Sends one journaled unlock again through rcheevos' own request builder (the same award request rc_client makes, with the
        // seconds since the unlock). `token` is used for this one request only. Any thread that may call the server. Refused while the
        // session is locked. `done` (any thread): Confirmed (the server has it now or already had it: the entry is removed), Refused
        // (the server answered and did not take it: counted, dropped after Journal::kGiveUpAfter), NoAnswer (kept) or Locked.
        enum class Award { Confirmed, Refused, NoAnswer, Locked };
        void resendAward(const JournalEntry &entry, const std::string &token, std::function<void(Award)> done);
        // The set, for a screen: both run on the game thread (the one that evaluates the frames) and build a fresh copy each call.
        // The achievements are sorted by rc_client's progress buckets (nearly done, locked, unlocked, ...) and by rc_client's own order inside one.
        std::vector<AchievementInfo> achievements();
        SetSummary summary();

        bool hardcoreEnabled() const; // always false
        bool userLoggedIn() const;
        bool gameLoaded() const;
        std::string userAgent() const { return config_.userAgent; }
        const Stats &stats() const { return stats_; }
        const MemoryMap &memory() const { return config_.memory; }
        SessionLock &lock() { return *lock_; }
        rc_client_t *client() { return client_; } // tests

    private:
        friend struct Glue; // core/achievements/client.cpp: rcheevos' callbacks
        struct Gate
        {
            std::recursive_mutex mutex;
            bool alive = true;
        };
        struct Queued
        {
            enum Type { Unlock, Progress, Challenge, ServerError, Disconnected, Reconnected, SetLoaded, GivenUp } type = Unlock;
            uint32_t givenUpId = 0;
            UnlockEvent unlock;
            ProgressEvent progress;
            ChallengeEvent challenge;
            ServerErrorEvent serverError;
            SetLoadedEvent setLoaded;
        };
        void push(Queued q);
        void queueSetLoaded();
        Award awardAnswered(const JournalEntry &entry, int status, const std::string &body); // journal bookkeeping for one answer

        Config config_;
        SessionLock *lock_;
        rc_client_t *client_ = nullptr;
        std::shared_ptr<Gate> gate_;
        OfflineServer offline_;
        std::string fullUserAgent_;
        Stats stats_;
        int64_t lastIdleMs_ = -1;
        std::mutex frameMutex_;                // frame() and the idle of hostIdle() never overlap
        std::atomic<uint64_t> frameCount_{0};  // frames evaluated or idled; hostIdle() compares it between two looks
        uint64_t hostSeenFrames_ = ~0ull;      // hostIdle() only (one thread)
        int64_t hostSeenMs_ = 0;
        bool haveTick_ = false;
        uint64_t lastTick_ = 0;
        std::mutex queueMutex_;
        std::deque<Queued> queue_;
    };

    // ---- the process's one Core: OFF by default (a null pointer, no rc_client) -------------------------------------------------
    extern std::atomic<Core *> g_current;
    inline Core *running() { return g_current.load(std::memory_order_acquire); }
    Core *enable(Config config); // creates it (the one that exists is returned when called twice)
    void disable();             // destroys it
    // The game thread's per-VBlank call: while off it is this one load and one branch.
    inline void onVBlank(uint64_t tick)
    {
        if (Core *c = running())
            c->vblank(tick);
    }
}
