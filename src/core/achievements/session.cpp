// See session.h and docs/ACHIEVEMENTS.md "The interface for the screens".
#include "core/achievements/session.h"

#include "rc_error.h"

#include "util/file_io.h"
#include "util/md5.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <thread>

namespace core::ach
{
    namespace
    {
        constexpr int64_t kBackoffMs[] = {10000, 30000, 60000, 120000, 300000};
        constexpr int64_t kSnapshotEveryMs = 250;
    }

    std::string ps2GameHash(const std::string &bootName, const std::string &exe)
    {
        sa_util::Md5 m;
        m.update(bootName.data(), bootName.size());
        m.update(exe.data(), exe.size());
        return m.hex();
    }

    std::string ps2GameHashOfFile(const std::string &bootName, const std::filesystem::path &file)
    {
        std::string bytes;
        if (!sa_util::readFile(file, bytes) || bytes.size() < 4 || bytes.compare(0, 4, "\x7f" "ELF") != 0)
            return "";
        return ps2GameHash(bootName, bytes);
    }

    Session::Session(Options options)
        : opt_(std::move(options)), journal_(std::make_unique<Journal>(opt_.dir / "journal.dat")), account_(Account::Options{opt_.dir, buildUserAgent(opt_.version, opt_.system), opt_.testOrigin, opt_.store, nullptr, opt_.onByDefault}),
          inner_(opt_.listener), alive_(std::make_shared<bool>(true))
    {
        supported_ = !opt_.gameHash.empty() && opt_.gameHash == opt_.expectedHash;
        account_.setForced(opt_.forceEnabled);
        Config c;
        c.memory = opt_.memory;
        c.server = &account_.server();
        c.listener = this;
        c.host = opt_.testOrigin;
        c.userAgent = buildUserAgent(opt_.version, opt_.system);
        c.log = [this](const std::string &m) { say("rcheevos: " + m); };
        if (opt_.clockMs)
            c.clockMs = opt_.clockMs;
        c.journal = journal_.get();
        c.unixSeconds = opt_.unixSeconds;
        journal_->setLog([this](const std::string &m) { say(m); });
        core_ = enable(std::move(c));
    }

    Session::~Session()
    {
        drainJournal(2000); // an award on its way gets a moment to be confirmed; the journal has it either way
        *alive_ = false;
        disable(); // the core and its rc_client first (a late answer finds the gate closed), then the account and its server
    }

    int64_t Session::now() const
    {
        return opt_.clockMs ? opt_.clockMs()
                            : int64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
    }

    int64_t Session::realMs() const
    {
        return int64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
    }

    void Session::say(const std::string &line) const
    {
        if (opt_.log)
            opt_.log(line);
    }

    // ---- the game thread -------------------------------------------------------------------------------------------------------

    void Session::step()
    {
        account_.poll();
        if (account_.takeRevocation() || wantLogout_.exchange(false))
        {
            core_->unloadGame();
            core_->logout();
            std::lock_guard<std::mutex> lk(mutex_);
            phase_ = Phase::Idle;
            loginUser_.clear();
            list_.clear();
            summary_ = SetSummary();
            offline_ = false;
            failure_ = Failure::None;
            attempts_ = 0;
        }
        if (!account_.enabled())
        {
            bool wasOn;
            {
                std::lock_guard<std::mutex> lk(mutex_);
                wasOn = phase_ != Phase::Off;
                phase_ = Phase::Off;
            }
            if (wasOn) // switched off while running: log out locally; nothing is sent
            {
                core_->unloadGame();
                core_->logout();
                std::lock_guard<std::mutex> lk(mutex_);
                loginUser_.clear();
                list_.clear();
                summary_ = SetSummary();
                failure_ = Failure::None;
                offline_ = false;
                say("off: signed out locally, nothing is sent");
            }
            return;
        }
        Phase phase;
        {
            std::lock_guard<std::mutex> lk(mutex_);
            if (phase_ == Phase::Off)
                phase_ = Phase::Idle;
            phase = phase_;
        }
        const Info ai = account_.info();
        switch (phase)
        {
        case Phase::Idle:
            if (!supported_)
            {
                {
                    std::lock_guard<std::mutex> lk(mutex_);
                    phase_ = Phase::Unsupported;
                    failure_ = Failure::UnsupportedGame;
                }
                say("not supported: this executable's hash is not the one RetroAchievements has a set for; nothing is sent");
            }
            else if (ai.state == State::SignedIn)
                beginLogin();
            break;
        case Phase::Refused:
            if (ai.state == State::SignedIn) // a new sign-in replaced the refused token
            {
                std::lock_guard<std::mutex> lk(mutex_);
                phase_ = Phase::Idle;
                failure_ = Failure::None;
            }
            break;
        case Phase::Backoff:
            if (now() >= retryAt_)
            {
                if (core_->userLoggedIn())
                    beginLoad();
                else
                    beginLogin();
            }
            break;
        default:
            break;
        }
        stepJournal();
        bool snap;
        {
            std::lock_guard<std::mutex> lk(mutex_);
            if (journal_->version() != journalSeen_)
            {
                journalSeen_ = journal_->version();
                dirty_ = true; // an entry came or went: the "waiting to be sent" marks follow
            }
            snap = dirty_ && realMs() - lastSnapshotMs_ >= kSnapshotEveryMs; // the real clock: a test may stop `now()`
        }
        if (snap)
            refreshSnapshot();
    }

    void Session::beginLogin()
    {
        Credentials c;
        if (!account_.loadToken(c))
        {
            backoff(Failure::CannotKeep); // the store cannot be read right now: try again later, say nothing
            return;
        }
        {
            std::lock_guard<std::mutex> lk(mutex_);
            phase_ = Phase::LoggingIn;
        }
        {
            std::lock_guard<std::mutex> lk(mutex_);
            loginUser_ = c.user; // the login name only (no secret): the journal sends for this user and no other
        }
        core_->loginWithToken(c.user, c.token, [this](int r, const std::string &) { loginDone(r); });
        wipeCredentials(c);
    }

    void Session::beginLoad()
    {
        {
            std::lock_guard<std::mutex> lk(mutex_);
            phase_ = Phase::LoadingSet;
        }
        core_->loadGame(opt_.gameHash, [this](int r, const std::string &) { loadDone(r); });
    }

    void Session::loginDone(int r)
    {
        if (r == RC_OK)
        {
            beginLoad();
            return;
        }
        if (r == RC_INVALID_CREDENTIALS || r == RC_EXPIRED_TOKEN || r == RC_ACCESS_DENIED)
        {
            account_.markTokenRefused();
            {
                std::lock_guard<std::mutex> lk(mutex_);
                phase_ = Phase::Refused;
                failure_ = Failure::TokenRefused;
            }
            say("the token was refused: sign in again");
            return;
        }
        Failure f = account_.server().lastFailure();
        backoff(f == Failure::None ? Failure::ServerTrouble : f);
    }

    void Session::loadDone(int r)
    {
        if (r == RC_OK)
            return; // onSetLoaded made it Ready
        if (r == RC_NO_GAME_LOADED)
        {
            std::lock_guard<std::mutex> lk(mutex_);
            phase_ = Phase::Unsupported;
            failure_ = Failure::UnsupportedGame;
            say("not supported: RetroAchievements does not know this game's hash");
            return;
        }
        Failure f = account_.server().lastFailure();
        backoff(f == Failure::None ? Failure::ServerTrouble : f);
    }

    void Session::backoff(Failure why)
    {
        std::lock_guard<std::mutex> lk(mutex_);
        const bool first = phase_ != Phase::Backoff || failure_ != why;
        phase_ = Phase::Backoff;
        failure_ = why;
        int64_t delay = kBackoffMs[std::min<size_t>(static_cast<size_t>(attempts_), sizeof(kBackoffMs) / sizeof(kBackoffMs[0]) - 1)];
        if (why == Failure::TooManyTries)
            delay = std::max<int64_t>(delay, 120000);
        ++attempts_;
        retryAt_ = now() + delay;
        if (first) // quiet: one line when the reason changes, none for each retry
            say(std::string("cannot reach the server (") + failureName(why) + "): retrying quietly, unlocks are kept");
    }

    void Session::refreshSnapshot()
    {
        std::vector<AchievementInfo> list = core_->achievements();
        SetSummary sum = core_->summary();
        account_.setScore(sum.score);
        std::vector<uint32_t> waiting; // the journal's entries for this user and game that no request is carrying right now
        {
            std::string user;
            {
                std::lock_guard<std::mutex> lk(mutex_);
                user = loginUser_;
            }
            for (const JournalEntry &e : journal_->pending(user, opt_.gameHash))
                if (!journal_->inFlight(e.id, e.user, e.hash))
                    waiting.push_back(e.id);
        }
        std::lock_guard<std::mutex> lk(mutex_);
        sum.unsynced = 0;
        for (AchievementInfo &a : list)
            if (std::find(waiting.begin(), waiting.end(), a.id) != waiting.end() && a.unlocked)
            {
                a.bucket = AchievementInfo::Unsynced;
                ++sum.unsynced;
            }
        list_ = std::move(list);
        summary_ = std::move(sum);
        dirty_ = false;
        lastSnapshotMs_ = realMs();
    }

    // ---- events from the core (game thread) --------------------------------------------------------------------------------------

    void Session::onUnlock(const UnlockEvent &e)
    {
        {
            std::lock_guard<std::mutex> lk(mutex_);
            nextTry_[e.id] = now() + opt_.journalRetryMs; // rc_client sends this one itself; the journal waits before it would send it again
        }
        refreshSnapshot();
        if (inner_)
            inner_->onUnlock(e);
    }
    void Session::onSetLoaded(const SetLoadedEvent &e)
    {
        {
            std::lock_guard<std::mutex> lk(mutex_);
            phase_ = Phase::Ready;
            attempts_ = 0;
            failure_ = Failure::None;
            offline_ = false;
            dirty_ = true;
        }
        refreshSnapshot(); // the counts and the list are there when the state says signed in
        say("set loaded: \"" + e.title + "\", " + std::to_string(e.achievements) + " achievements, " + std::to_string(e.unlocked) + " unlocked");
        if (inner_)
            inner_->onSetLoaded(e);
    }
    void Session::onServerError(const ServerErrorEvent &e)
    {
        say("server error (" + e.api + ")"); // the message is the server's; kept out of the line
        if (inner_)
            inner_->onServerError(e);
    }
    void Session::onDisconnected()
    {
        {
            std::lock_guard<std::mutex> lk(mutex_);
            offline_ = true;
        }
        refreshSnapshot(); // the achievement that could not be sent moves to the "waiting to be sent" bucket (the journal has it)
        if (inner_)
            inner_->onDisconnected();
    }
    void Session::onReconnected()
    {
        {
            std::lock_guard<std::mutex> lk(mutex_);
            offline_ = false;
            nextTry_.clear(); // the connection is back: whatever the journal still holds is sent now
            dirty_ = true;
        }
        if (inner_)
            inner_->onReconnected();
    }
    void Session::onUnlockGivenUp(uint32_t id)
    {
        say("an unlock was refused by the server again and again and is dropped");
        {
            std::lock_guard<std::mutex> lk(mutex_);
            dirty_ = true;
        }
        if (inner_)
            inner_->onUnlockGivenUp(id);
    }

    // The journal (docs/ACHIEVEMENTS.md "Offline"): signed in with the set loaded, connected, not locked: every entry of THIS user and
    // THIS game hash that no request is carrying is sent again with the seconds since the unlock; the server's answer removes it.
    // Entries of another user or another hash are never touched. A resend of an unlock the client sent itself waits journalRetryMs.
    void Session::stepJournal()
    {
        std::string user;
        {
            std::lock_guard<std::mutex> lk(mutex_);
            if (phase_ != Phase::Ready || offline_ || loginUser_.empty())
                return;
            if (now() - lastJournalMs_ < 1000)
                return;
            lastJournalMs_ = now();
            user = loginUser_;
        }
        if (sessionLock().locked() || !supported_)
            return;
        const std::vector<JournalEntry> list = journal_->pending(user, opt_.gameHash);
        for (const JournalEntry &e : list)
        {
            if (journal_->inFlight(e.id, e.user, e.hash))
                continue;
            {
                std::lock_guard<std::mutex> lk(mutex_);
                const auto it = nextTry_.find(e.id);
                if (it != nextTry_.end() && now() < it->second)
                    continue;
                nextTry_[e.id] = now() + opt_.journalRetryMs;
            }
            Credentials c;
            if (!account_.loadToken(c) || c.user != user)
            {
                wipeCredentials(c);
                return; // the token is not this session's user any more: nothing is sent for anyone else
            }
            core_->resendAward(e, c.token, [this](Core::Award a) {
                if (a == Core::Award::Confirmed)
                    say("a kept unlock was sent");
                std::lock_guard<std::mutex> lk(mutex_);
                dirty_ = true;
            });
            wipeCredentials(c);
        }
    }

    // The quit: an award request on its way gets at most maxMs to be answered (its answer removes the journal entry); a slow or
    // dead server does not hold the game, the entry stays on disk.
    void Session::drainJournal(int maxMs)
    {
        if (!journal_->anyInFlight() || !core_)
            return;
        const int64_t end = realMs() + maxMs;
        while (journal_->anyInFlight() && realMs() < end)
        {
            core_->pump(); // hands the server's answers to rc_client / the journal
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }

    // ---- any thread ------------------------------------------------------------------------------------------------------------

    Info Session::info() const
    {
        Info i = account_.info();
        if (i.state == State::Off)
            return i;
        std::lock_guard<std::mutex> lk(mutex_);
        if (phase_ == Phase::Unsupported)
        {
            i.state = State::Unsupported;
            i.failure = Failure::UnsupportedGame;
            i.message = failureMessage(Failure::UnsupportedGame);
            return i;
        }
        if (i.state == State::SignedIn)
        {
            const SessionLock &lock = sessionLock();
            if (lock.locked())
            {
                i.state = State::Locked;
                i.lockReason = lock.reason();
            }
            else
                switch (phase_)
                {
                case Phase::Ready: i.state = offline_ ? State::Offline : State::SignedIn; break;
                case Phase::Backoff:
                    i.state = State::Offline;
                    i.failure = failure_;
                    i.message = failureMessage(failure_);
                    break;
                case Phase::Refused:
                    i.state = State::SignInAgain;
                    i.failure = Failure::TokenRefused;
                    i.message = failureMessage(Failure::TokenRefused);
                    break;
                case Phase::Idle:
                case Phase::LoggingIn:
                case Phase::LoadingSet: i.state = State::SigningIn; break;
                default: break;
                }
        }
        if (summary_.loaded)
        {
            if (!summary_.user.empty())
                i.user = summary_.user;
            i.points = summary_.score;
            i.achievements = summary_.achievements;
            i.unlocked = summary_.unlocked;
            i.setPoints = summary_.points;
            i.setPointsUnlocked = summary_.pointsUnlocked;
            i.unsynced = summary_.unsynced;
        }
        i.droppedUnlocks = journal_->gaveUp();
        return i;
    }

    std::vector<AchievementInfo> Session::list() const
    {
        std::lock_guard<std::mutex> lk(mutex_);
        return list_;
    }

    std::string Session::badge(const std::string &url) { return account_.enabled() ? account_.server().badge(url) : std::string(); }

    void Session::setEnabled(bool on) { account_.setEnabled(on); }

    bool Session::signIn(const std::string &user, std::string &password)
    {
        {
            std::lock_guard<std::mutex> lk(mutex_);
            if (phase_ == Phase::Unsupported)
            {
                sa_https::wipe(password);
                return false; // another disc: nothing is sent, not even the sign-in
            }
        }
        return account_.signIn(user, password);
    }

    void Session::signOut()
    {
        if (account_.signOut())
            wantLogout_.store(true);
    }

    std::string Session::describe() const
    {
        const Info i = info();
        char buf[320];
        std::snprintf(buf, sizeof(buf), "state=%s enabled=%d user=\"%s\" failure=%s points=%u achievements=%u unlocked=%u store=%s requests=%llu hash_ok=%d",
                      accountStateName(i.state), i.enabled ? 1 : 0, i.user.c_str(), failureName(i.failure), i.points, i.achievements, i.unlocked, i.storeKind.c_str(),
                      static_cast<unsigned long long>(account_.hasServer() ? const_cast<Account &>(account_).server().requestsSent() : 0), supported_ ? 1 : 0);
        return buf;
    }
}
