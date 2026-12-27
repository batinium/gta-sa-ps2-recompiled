// [sa] RetroAchievements: the sign-in, the token and the shared settings, ONE module for the launcher and the game
// (docs/ACHIEVEMENTS.md "Sign-in"). It knows nothing about the game's memory or rc_client's frames: it asks the server for a token
// once (user name + password), keeps only the token (core/achievements/store.h), and says in one `Info` whether achievements are
// off, signed out, signing in, signed in or must be signed in again. The game adds what only it knows (offline, locked by cheats,
// unsupported disc) in core/achievements/session.h.
//
// The files, in `dir` (the achievements folder of the data home; the launcher and the game are given the same one):
//   settings.ini   enabled=0|1, user=<display name>, refused=0|1     (plain text, no secret; NOT sa.ini and NOT launcher.ini)
//   token.dat      the token store's file (or nothing: Keychain / Secret Service / sealed file in the platform's place)
//   badges/        the badge picture cache
// Each program re-reads settings.ini and the token's presence at its start and when asked (refresh(): at focus). Nothing here
// signs the other program out: only signOut() deletes the token, and it is only called by a player's own button.
//
// The PASSWORD: signIn() takes it by reference, uses it for the one request, and wipes it (the argument, the request body, the
// copies in the worker) before the answer is looked at. It never reaches a log, a file, a crash report, a command line, an
// environment variable or the control channel. Nothing is sent while achievements are off.
// Threads: every method may be called from any thread; poll() finishes the sign-in on the thread that calls it.
#pragma once

#include "core/achievements/net.h"
#include "core/achievements/shared_login.h"

#include <filesystem>
#include <memory>
#include <mutex>
#include <string>

namespace core::ach
{
    enum class State
    {
        Off,          // achievements.enabled is off: nothing is read, nothing is sent
        SignedOut,    // on, no token
        SigningIn,    // a sign-in (password or token) or the loading of the set is on its way
        SignedIn,     // a token is kept (the game: and the set is loaded)
        Offline,      // (game) on and signed in, the server can't be reached: retries quietly, unlocks are kept
        Locked,       // (game) a cheat was used: no unlocks until the game is restarted (Info::lockReason)
        Unsupported,  // (game) this disc / executable is not the one RetroAchievements has a set for: nothing is sent
        SignInAgain,  // the server refused the token (expired / revoked): sign in again with the password
    };
    const char *accountStateName(State s); // "off", "signed-out", "signing-in", "signed-in", "offline", "locked", "unsupported", "sign-in-again"

    struct Info
    {
        State state = State::Off;
        bool enabled = false;
        std::string user;        // display name ("" = unknown / signed out)
        Failure failure = Failure::None; // why the last attempt did not work (None after a good one)
        std::string message;     // failureMessage(failure) or "" (one plain sentence for the screen)
        std::string lockReason;  // Locked: what the first cheat was
        uint32_t points = 0;     // the player's score (0 until known)
        uint32_t achievements = 0, unlocked = 0, setPoints = 0, setPointsUnlocked = 0; // the set (0 until loaded)
        uint32_t unsynced = 0;   // unlocked here, not known to be on the server yet (offline): kept in the journal and sent at the next chance
        uint32_t droppedUnlocks = 0; // unlocks the server refused again and again: given up (the screen says so)
        std::string storeKind;   // storeKindName: where the token is kept
    };

    class Account
    {
    public:
        struct Options
        {
            std::filesystem::path dir;       // the achievements folder
            std::string userAgent;           // buildUserAgent(version, system) (+ rcheevos' clause when the game's)
            std::string testOrigin;          // testOriginFrom(env): "" in production
            StoreKind store = StoreKind::Auto;
            HttpServer *server = nullptr;    // borrowed (the game's, shared with its rc_client); null = made when first needed
            bool onByDefault = false;
            std::filesystem::path sharedRoot{}; // tests may supply an isolated root
        };
        // the setting alone, read from settings.ini without opening the token store (the game asks this before it creates anything)
        static bool readEnabled(const std::filesystem::path &dir, bool onByDefault = false);
        explicit Account(Options options);
        ~Account();
        Account(const Account &) = delete;
        Account &operator=(const Account &) = delete;

        // ---- the setting -----------------------------------------------------------------------------------------------
        bool enabled() const;
        // SA_ACHIEVEMENTS=1 (a test / debug switch): on for this run whatever settings.ini says; nothing is written
        void setForced(bool on);
        void setEnabled(bool on); // writes settings.ini; switching ON without a token is fine ("signed out"); OFF drops a pending sign-in
        // re-reads settings.ini and looks for the token again (the other program may have changed them): call at start and at focus
        void refresh();

        // ---- sign in / out -----------------------------------------------------------------------------------------------
        // One request, asynchronous. Returns false (and sends nothing) when achievements are off, a sign-in is already running or the
        // user name is empty. `password` is wiped before the call returns (and on every path).
        bool signIn(const std::string &user, std::string &password, bool share = false);
        // The player's Cancel while a sign-in is on its way: the answer is dropped when it comes (nothing is kept, no state changes
        // but "not signing in"); an earlier token stays as it was. false when no sign-in was running.
        bool cancelSignIn();
        // Deletes the token (and every copy the store made), clears the user name, ends a pending sign-in. Needs no network.
        bool signOut();
        bool canShare() const { std::lock_guard<std::mutex> lk(mutex_); return sharing_.available(); }
        bool shared() const { std::lock_guard<std::mutex> lk(mutex_); return sharing_.linked(); }
        bool takeRevocation() { return revoked_.exchange(false); }
        // The token for rc_client's login by token ("" user = none). The caller wipes it (wipeCredentials).
        bool loadToken(Credentials &out) const;
        // The server refused the kept token (the game found out): state SignInAgain until a new sign-in (the token file stays until then).
        void markTokenRefused();
        // Completes finished requests on THIS thread. true when Info changed.
        bool poll();

        Info info() const;
        // the game fills the set's numbers here (it owns the rc_client)
        void setScore(uint32_t points);
        HttpServer &server(); // made on first use; never made while the setting is off and nothing asked
        bool hasServer() const;
        const std::filesystem::path &dir() const { return opt_.dir; }
        TokenStore store() const { std::lock_guard<std::mutex> lk(mutex_); return *store_; }

    private:
        void readSettings();
        void writeSettings();
        void finishSignIn(uint64_t generation, int status, const std::string &body);

        bool clearLogin(bool external);
        void inspectLogin();
        void guardLogin();
        Options opt_;
        SharedLogin sharing_;
        bool publish_ = false;
        bool waitingForFirstLogin_ = true; // never adopt a replacement identity in a running session
        std::atomic<bool> revoked_{false};
        std::chrono::steady_clock::time_point inspect_{};
        std::unique_ptr<TokenStore> store_;
        std::unique_ptr<HttpServer> ownServer_;
        mutable std::mutex mutex_;
        bool forced_ = false, enabled_ = false, refused_ = false, signingIn_ = false, hasToken_ = false, changed_ = false;
        std::string user_;
        Failure failure_ = Failure::None;
        uint32_t points_ = 0;
        uint64_t generation_ = 0; // bumped by signOut / setEnabled(false): an answer of an older sign-in is dropped
    };
}
