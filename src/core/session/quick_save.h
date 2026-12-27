// Quick save and autosave, the part that does not depend on a game (docs/SAVES.md "Quick saves and autosaves", docs/SHARED_CODE.md):
// the settings (F2 > Gameplay > Saving: Autosave, Autosave after a mission; F2 > Controls > Menu and tool keys: Quick save, Quick load), the
// two keys, and the autosave's clock. What a save is (which guest function, which moments are safe, the files) is each game's own:
// San Andreas' src/game/sa_quicksave.cpp, Bully's games/bully/quicksave.cpp. The files are util/quicksave_file.h.
#pragma once

#include <functional>
#include <string>

namespace core::quicksave
{
    // Main thread, before settings::load(): the autosave rows (save.auto, SA_AUTOSAVE; save.mission, SA_AUTOSAVE_MISSION) ...
    void registerAutosaveSettings();
    // ... and the two keys (controls.quicksave_key F6, controls.quickload_key F7). San Andreas adds its own row between the two calls.
    void registerQuickKeys();

    // Save before a mission (docs/SAVES.md "Try a mission again"): the row Game > Saving > Save before a mission (save.before,
    // SA_AUTOSAVE_BEFORE, on), between the autosave rows and the keys. `help` says when this game makes that save.
    void registerBeforeMission(const char *help);
    bool beforeMission(); // on; in a hidden test run only when its setting was given
    // The card after a mission (or a school's test) that failed: Try again / No, the quick load key is yes too (ui/ask_card.h).
    // `load` loads the save from before it (main thread).
    void offerRetry(bool test, std::function<void()> load);

    double autosaveSeconds(); // 0: off
    bool autosaveAfterMission();

    enum class Key { None, Save, Load };
    // Main thread, once per host frame: which of the two keys went down now (none while a settings menu waits for a key or has the input).
    Key pressedKey();
    bool isQuickKey(int key);     // the quick save or the quick load key
    std::string quickKeyText(); // "F6", "" without a key or on a phone

    // The autosave's clock. Time counts only while the game is played (`playing`); a mission passed asks for a save soon.
    class AutosaveClock
    {
    public:
        // `now` in seconds on any steady clock; call it every frame. `playing`: the game runs and nobody is in a menu.
        void tick(double now, bool playing);
        void missionPassed(double now, double afterSeconds = 4.0); // a save after a mission is due in `afterSeconds`
        void saved() { played_ = 0.0, due_ = false, dueAt_ = 0.0; } // any save, of any kind, starts the interval again
        // A save is wanted now (the interval is over, or a mission was passed); the game still decides whether this moment is safe.
        bool due() const { return due_; }
        void setInterval(double seconds) { every_ = seconds; } // a test's interval in seconds; 0: the setting's
        // The game says whether now is safe (`unsafe` is why not, "" when it is); true once it has been safe for a second.
        bool calm(double now, const std::string &unsafe);

    private:
        double last_ = 0.0, every_ = 0.0, played_ = 0.0, dueAt_ = 0.0, unsafeAt_ = 0.0;
        bool due_ = false, started_ = false;
    };
}
