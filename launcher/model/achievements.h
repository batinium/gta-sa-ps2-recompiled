// RetroAchievements in the launcher (docs/ACHIEVEMENTS.md "The launcher's page"): the switch, the sign-in, the player's list. The
// launcher is the main place to sign in; the game reads the same shared files (src/core/achievements/{account,store,catalog}.*,
// <data home>/achievements/). Casual only. Nothing is sent while the setting is off.
//
// The Account (settings.ini, the token store) is made on a thread of its own at the start (a Secret Service can be slow to answer), the
// requests run on the module's worker threads, never on the drawing thread; poll() finishes them on the UI thread, once a frame.
// Quitting cancels what is pending and does not wait for it.
#pragma once

#include "core/achievements/catalog.h"

#include <string>

namespace launcher::achievements
{
    using core::ach::Failure;
    using core::ach::State;

    // Where the open title's achievements folder is (its game reads the same one): by the app at the start, and again when another title's
    // tab is opened (core::openTitle()): the last one's requests are cancelled, nothing of its account stays. false: the same folder again, nothing done.
    bool init(const std::filesystem::path &dir, bool library = false);
    void shutdown(); // cancels what is pending; never waits for the network

    // false until the account has been made (a moment after the start); the screens then show the setting as off
    bool isReady();
    // Once a frame (any screen): finishes the requests that have come back and steps the list's refresh.
    void poll();
    // A request is on its way (a sign-in, a refresh): the picture tests keep their clock still meanwhile; the window keeps asking for frames.
    bool isBusy();

    struct View
    {
        State state = State::Off;
        bool enabled = false, ready = false;
        std::string user;
        Failure failure = Failure::None;
        uint32_t points = 0;
        bool refreshing = false;
        bool canShare = false, shared = false;
    };
    View accountView();
    // The plain sentence for a failure ("" for None), in the launcher's language
    std::string failureLine(Failure f);

    void setSwitch(bool on);
    bool strictSelected();
    bool setStrict(bool strict);
    bool clearLocalProgress(std::filesystem::path &backup, std::string &error);

    // The password is wiped (the argument and every copy the module made) whatever happens. false: nothing was sent (off, or already signing in).
    bool startSignIn(const std::string &user, std::string &password, bool share = false);
    void cancelSignIn();
    bool forgetSignIn();
    // The player's list: kept answers first, a refresh on opening and on Refresh (not more often than every few minutes)
    const core::ach::CatalogData &catalogList();
    core::ach::Failure listFailure();
    bool refreshList(bool force = false); // a request started
    int64_t secondsUntilRefresh();
    int64_t clockNow();
    // A badge's PNG bytes once they are cached on the disk (a download starts the first time); "" while not there
    std::string badgePng(const std::string &url);
    uint32_t unsentCount(); // unlocks the game kept in its journal that the server has not confirmed (to be sent at the next start); 0 when none
    uint64_t requestsSent(); // for the tests: every request of this run (sign-in, refresh)
    // the page's demo (--demo achievements:...): a list and a state with no network and no files. Never reaches the server.
    void showDemo(const std::string &which);
}
