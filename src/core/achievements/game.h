// RetroAchievements in a running game (docs/ACHIEVEMENTS.md): one evaluation per emulated PS2 vertical blank in every game state, the
// session lock, the pop-up cards (card.h) and the `ach` control command. What is the game's own - its disc, its memory, what counts as a
// cheat - comes in with Game. OFF by default: no rc_client, no memory read, no network, no VBlank hook. Casual mode only, no hardcore switch
// exists. A debug switch for tests: SA_ACHIEVEMENTS=1 with SA_ACHIEVEMENTS_DEBUG_SET=<file> loads a canned local set.
#pragma once

#include "core/achievements/rules.h"
#include "core/achievements/session.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

class PS2Runtime;

namespace core::achievements
{
    struct Game
    {
        const char *tag;      // its log lines start with "[tag]"
        const char *product;  // the User-Agent's first word: every client has its own
        const char *version;
        const char *bootName; // the executable on the disc, as the disc's SYSTEM.CNF writes it
        const char *hash;     // what RetroAchievements knows the disc by (session.h ps2GameHash)
        ach::rules::Table rules;
        // The game has filled its memory (false: the loader's zeroes are still there, and nothing is evaluated)
        bool (*memoryReady)(const uint8_t *ram);
        std::vector<ach::MovedRange> (*movedRanges)() = nullptr; // tables the build keeps elsewhere than the PS2 had them
        std::string (*status)() = nullptr;                       // more for the `ach` command
        bool onByDefault = false; // the setting until the player has chosen; on and signed out sends nothing. The launcher's Title says the same
    };
    // Main thread, after the ELF is loaded. `game` must stay. `dir`: the achievements folder (<settings folder>/achievements: the launcher
    // uses the same one: settings.ini, the token's file, badges/). `executable`: the one the runtime loads; its hash is compared with
    // Game::hash ("not supported" when it differs; nothing is sent then). The setting on (settings.ini, or SA_ACHIEVEMENTS=1) creates
    // the session; off creates nothing.
    void install(PS2Runtime &runtime, const Game &game, const std::filesystem::path &dir, const std::filesystem::path &executable);
    // The host's main thread, once per host frame (next to ui::achcard::draw): idles the client while the whole game is halted (no
    // emulated frame for half a second) and delivers its events on this thread then. Off: one atomic load. Never evaluates anything.
    void hostFrame();

    // A source records a gameplay change from any thread. Strict local eligibility pauses unlocks until process restart.
    // Casual eligibility keeps the reason without blocking evaluation.
    void cheatUsed(const char *reason);
    // What the sources call: `ruleId` is a row of the game's rules. The row counts: cheatUsed(its reason). It does not count, or is
    // unknown: nothing happens. After install().
    void ruleHit(const char *ruleId);
    // This local preference takes effect at the next game start.
    bool strictEligibilitySelected();
    bool setStrictEligibility(bool strict);
    bool sessionLocked();
    std::string lockReason(); // the first reason, "" while open
}

// ---- the interface of the screens (the achievements page, the trainer tab, the toasts; the next stage draws them) -----------------------
// Every call is safe from any thread and cheap. With achievements off all of them answer "off" / empty and send nothing.
namespace core::achievements
{
    // state (off, signed out, signing in, signed in, offline, locked + reason, unsupported, sign in again), user name, points, counts,
    // the plain message of the last failure, where the token is kept
    ach::Info currentInfo();
    // the set's achievements (title, description, points, badge urls, progress, unlocked, rarity, bucket): a snapshot the game thread
    // refreshes when the set loads or something unlocks. Empty until the set is loaded.
    std::vector<ach::AchievementInfo> achievementList();
    // the PNG bytes of a badge / avatar url from list() (a download starts on the first ask, "" until it has arrived)
    std::string badge(const std::string &url);
    // The setting (achievements.enabled, in settings.ini: the launcher and the game share it). On without a sign-in is fine ("signed out").
    // Turning it on in a running game creates the session then (nothing was sent before); off logs out locally and sends nothing more.
    void setOn(bool on);
    bool isOn();
    // One request to RetroAchievements; false (nothing sent) while off, unsupported or already signing in. `password` is wiped before
    // this returns. The result is currentInfo(): signing in, then signed in or the failure's message.
    bool signIn(const std::string &user, std::string &password);
    // Deletes the token (no network). The running session logs out at the next frame.
    void signOut();
    // The launcher may have changed settings.ini or the token: call at the game's start and when its window gets focus.
    void refreshShared();
}
