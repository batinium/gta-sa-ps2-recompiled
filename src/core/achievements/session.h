// RetroAchievements, the game's session (docs/ACHIEVEMENTS.md "The interface for the screens"): ties the shared account
// (sign-in, token, setting), the network (HttpServer) and the rc_client core together and says in one Info what the player sees.
// This is what the achievements page, the trainer's tab and the toasts call; the launcher uses the Account alone (it has no game).
// No game headers, no SDL: tests/achievements runs it against a fake server on a computer.
//
// THREADS. step() runs on the game thread (the VBlank hook), once per emulated frame, and is where every rc_client call and every
// server answer is handled. Every other method is safe from any thread (the UI thread, the control channel). The list is a
// SNAPSHOT: step() rebuilds it on the game thread when the set or an unlock changed (at most 4 times a second) and a screen copies it.
//
// THE FLOW. Setting on + token + a supported disc: login by token (rc_client), then the set by the disc's hash. Offline or a
// server in trouble: quiet retries (10 s, 30 s, 1 min, 2 min, then every 5 min), unlocks are kept by rc_client meanwhile. A refused token:
// state SignInAgain (the token stays until a new sign-in). Another disc, or an executable whose hash is not ours: state Unsupported,
// NOTHING is sent (not even the login). Setting off: nothing is sent at all, and a running session logs out locally.
#pragma once

#include "core/achievements/account.h"
#include "core/achievements/client.h"

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace core::ach
{
    // How RetroAchievements names a PS2 disc (rc_hash_ps2): md5(bootName + the executable's bytes), lower case; "" when the file cannot be read
    std::string ps2GameHash(const std::string &bootName, const std::string &executableBytes);
    std::string ps2GameHashOfFile(const std::string &bootName, const std::filesystem::path &executable);

    class Session : private Listener
    {
    public:
        struct Options
        {
            std::filesystem::path dir;       // the achievements folder (the same one the launcher uses)
            std::string version, system;     // for the User-Agent: <product>/<version> (<system>), client.h setProduct
            std::string testOrigin;          // testOriginFrom(SA_ACHIEVEMENTS_SERVER); "" = the real servers
            StoreKind store = StoreKind::Auto;
            std::string gameHash;            // computed from the running executable by the game; "" = could not
            std::string expectedHash;        // the disc the recompiled code belongs to
            bool forceEnabled = false;       // SA_ACHIEVEMENTS=1
            bool onByDefault = false;        // Game::onByDefault
            MemoryMap memory;
            Listener *listener = nullptr;    // gets every event after the session has seen it (the pop-up cards)
            std::function<void(const std::string &)> log;      // one line per state change; never a token or a request
            std::function<int64_t()> clockMs;                  // tests
            std::function<int64_t()> unixSeconds;              // tests: the clock the journal's unlock times use (default: the system clock)
            int64_t journalRetryMs = 150000;                   // an unlock rc_client sent itself is left alone this long before the journal resends it
        };
        explicit Session(Options options); // creates the rc_client core (ach::enable); nothing is sent yet
        ~Session();
        Session(const Session &) = delete;
        Session &operator=(const Session &) = delete;

        // ---- the game thread ---------------------------------------------------------------------------------------------
        void step();

        // ---- any thread ----------------------------------------------------------------------------------------------------
        Info info() const;                              // the state, the user, the points, the counts, the message, the lock reason
        std::vector<AchievementInfo> list() const;      // the snapshot (empty until the set is loaded)
        std::string badge(const std::string &url);      // a badge's PNG bytes once fetched (a download starts the first time), else ""
        void setEnabled(bool on);                       // the setting (writes settings.ini); on without a token is fine
        bool signIn(const std::string &user, std::string &password); // Account::signIn; refused (false) while unsupported or off
        void signOut();                                 // deletes the token; the running session logs out on the next step()
        void refresh() { account_.refresh(); }          // the launcher may have changed the files: at start and at focus
        Account &account() { return account_; }
        Core *core() { return core_; }
        Journal &journal() { return *journal_; }
        std::string describe() const;                   // one line for the `ach` control command: no token, no password

    private:
        enum class Phase { Off, Idle, LoggingIn, LoadingSet, Ready, Backoff, Refused, Unsupported };
        void onUnlock(const UnlockEvent &e) override;
        void onProgress(const ProgressEvent &e) override { if (inner_) inner_->onProgress(e); }
        void onChallenge(const ChallengeEvent &e) override { if (inner_) inner_->onChallenge(e); }
        void onSetLoaded(const SetLoadedEvent &e) override;
        void onServerError(const ServerErrorEvent &e) override;
        void onDisconnected() override;
        void onReconnected() override;
        void onUnlockGivenUp(uint32_t id) override;
        void stepJournal();
        void drainJournal(int maxMs);

        void beginLogin();
        void beginLoad();
        void loginDone(int result);
        void loadDone(int result);
        void backoff(Failure why);
        void refreshSnapshot();
        void say(const std::string &line) const;
        int64_t now() const;     // the clock the retries use (a test may replace it)
        int64_t realMs() const;  // the steady clock, always

        Options opt_;
        std::unique_ptr<Journal> journal_;
        Account account_;
        Listener *inner_ = nullptr;
        Core *core_ = nullptr;
        mutable std::mutex mutex_;
        Phase phase_ = Phase::Off;
        bool supported_ = false, offline_ = false, dirty_ = false;
        std::atomic<bool> wantLogout_{false};
        Failure failure_ = Failure::None;
        int attempts_ = 0;
        int64_t retryAt_ = 0, lastSnapshotMs_ = 0;
        SetSummary summary_;
        std::vector<AchievementInfo> list_;
        std::string loginUser_;              // the login name of this session's token (what the journal is keyed by); no secret
        std::map<uint32_t, int64_t> nextTry_; // journal: the earliest next resend of an entry (the session's clock)
        uint64_t journalSeen_ = 0;
        int64_t lastJournalMs_ = 0;
        std::shared_ptr<bool> alive_;
    };
}
