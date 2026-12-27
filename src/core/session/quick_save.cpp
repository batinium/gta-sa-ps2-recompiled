// See quick_save.h.
#include "core/session/quick_save.h"

#include "core/input/tool_keys.h"
#include "platform/platform.h"
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "ui/ask_card.h"
#include "ui/gametext.h"
#include "ui/prompts.h"
#include "ui/settings_menu.h"
#include "util/settings_rows.h"

namespace core::quicksave
{
    namespace
    {
        constexpr const char *kSaveKey = "controls.quicksave_key", *kLoadKey = "controls.quickload_key";

        bool quickKeyHeld(const char *setting)
        {
            const int k = settings::value(setting);
            return k > 0 && (platform::keyPressed(k) || ps2control::keyPressed(k));
        }
    }

    void registerAutosaveSettings()
    {
        const settings::Rows saving{"Game", "Saving"};
        saving.choice("save.auto", TR_NOOP("Autosave"), TR_NOOP("Saves by itself while you play, at a moment when that is safe. The three newest are kept, beside your own saves."),
                      {{TR_NOOP("Off"), 0}, {TR_NOOP("Every 5 minutes"), 5}, {TR_NOOP("Every 10 minutes"), 10}, {TR_NOOP("Every 15 minutes"), 15}}, 10, "SA_AUTOSAVE");
        saving.toggle("save.mission", TR_NOOP("Autosave after a mission"), TR_NOOP("Also saves after each mission you finish."), 1, "SA_AUTOSAVE_MISSION");
    }

    void registerBeforeMission(const char *help)
    {
        const settings::Rows saving{"Game", "Saving"};
        saving.toggle("save.before", TR_NOOP("Save before a mission"), help, 1, "SA_AUTOSAVE_BEFORE");
    }
    bool beforeMission() { return settings::value("save.before") != 0 && !(ps2control::hiddenMode() && !settings::overridden("save.before")); }

    void offerRetry(bool test, std::function<void()> load)
    {
        ui::askcard::Ask ask;
        ask.title = test ? TR_NOOP("Test failed") : TR_NOOP("Mission failed"), ask.text = TR_NOOP("Go back to before it and try again?");
        ask.yes = TR_NOOP("Try again"), ask.no = TR_NOOP("No");
        ask.key = settings::value(kLoadKey);
        ask.onYes = std::move(load);
        ui::askcard::showCard(std::move(ask));
    }

    void registerQuickKeys()
    {
        const settings::Rows keys{"Keyboard & mouse", "Menus"};
        keys.menuKey(kSaveKey, TR_NOOP("Quick save"), TR_NOOP("Saves where you stand, beside your own saves."), platform::KEY_F6);
        keys.menuKey(kLoadKey, TR_NOOP("Quick load"), TR_NOOP("Press it twice: loads the newest quick save."), platform::KEY_F7);
    }

    double autosaveSeconds() { return 60.0 * settings::value("save.auto"); }
    bool autosaveAfterMission() { return settings::value("save.mission") != 0; }

    Key pressedKey()
    {
        if (ui::settingsMenuWaitingForKey() || ui::settingsMenuBlocksInput())
            return Key::None;
        return quickKeyHeld(kSaveKey) ? Key::Save : quickKeyHeld(kLoadKey) ? Key::Load : Key::None;
    }
    bool isQuickKey(int key) { return key > 0 && (key == settings::value(kSaveKey) || key == settings::value(kLoadKey)); }
    std::string quickKeyText()
    {
        const int k = settings::value(kSaveKey);
        return k > 0 && !core::toolkeys::keylessScreen() && ui::prompts::device() != ui::prompts::Device::Touch ? platform::keyName(k) : "";
    }

    void AutosaveClock::tick(double now, bool playing)
    {
        const double dt = started_ ? now - last_ : 0.0;
        started_ = true, last_ = now;
        if (playing && dt > 0.0 && dt < 1.0) // a long gap (a pause, a load) is not play
            played_ += dt;
        const double every = every_ > 0.0 ? every_ : autosaveSeconds();
        if ((every > 0.0 && played_ >= every) || (dueAt_ > 0.0 && now >= dueAt_))
            due_ = true, dueAt_ = 0.0;
        if (every <= 0.0 && dueAt_ <= 0.0 && !due_)
            played_ = 0.0;
    }
    void AutosaveClock::missionPassed(double now, double afterSeconds)
    {
        if (autosaveAfterMission())
            dueAt_ = now + afterSeconds;
    }
    bool AutosaveClock::calm(double now, const std::string &unsafe)
    {
        if (!unsafe.empty())
            unsafeAt_ = now;
        return unsafe.empty() && now - unsafeAt_ > 1.0;
    }
}
