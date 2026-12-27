// [sa] A small question over the running game, in every game (docs/SHARED_CODE.md; moved here from San Andreas' src/game/sa_ask_card.h): a title, a line, one or two answers, gone by itself after some seconds. Nothing stops and
// no menu opens. Answers: a tap or a click on a button, D-pad right (yes) / left (no) as the game's own conversations have them, or on
// a keyboard Y or Enter (yes) and N or Backspace (no), and the owner's own key for yes (the quick load key). While a question is up those
// two pad buttons, those keys (takesKey) and a finger that starts on a button are the card's, not the game's.
// A card that only leads somewhere is answered by its key, a tap, or D-pad right held; the game keeps the pad.
// Control command `askcard`: its state, its buttons' places, `askcard demo` (tools/quicksave_live.py).
#pragma once

#include "platform/touch/touch.h"

#include <cstdint>
#include <functional>
#include <string>

namespace ui::askcard
{
    struct Ask
    {
        std::string title, text, yes, no; // English texts (ui/gametext.h), looked up where they are drawn
        int key = 0;                      // the key for yes, 0: none. Its owner asks answerYes() when it is pressed
        double seconds = 10.0;
        std::function<void()> onYes;      // main thread
        // Only leads somewhere: no buttons, small and at the top, the pad and the keys stay the game's. A tap or a click on it is onYes; `text` names the way there
        // and a keyboard (`text`, {0} the key) or a pad (`textPad`, {0} the button, which is held), `textTouch` is shown on a touchscreen
        bool leads = false;
        bool stays = false; // until hideCard(): after a while it is one small line
        std::string textTouch, textPad;
        // [shared] A question that belongs to something which goes on (a friend wants to start a mission): its owner's number (not 0) for hideCard, cardOwner and tellCard;
        // `text` may have several lines and stands as it is (put together in the player's language). onNo: only an answer, not the end of its time
        uint32_t owner = 0;
        std::function<void()> onNo; // main thread
    };

    void showCard(Ask ask);  // any thread; replaces the one that is up
    // A card that only leads somewhere and stays (multiplayer's notes: a friend wants in, waiting for the host): Y, a tap or D-pad right held
    void showLead(std::string title, const char *text, const char *textPad, const char *textTouch, std::function<void()> onYes);
    void hideCard(uint32_t owner = 0); // any thread: only that owner's card (Ask::owner)
    bool cardUp();           // any thread
    // Any thread. Whose card is up (0: one without an owner), kNoCard: none; whether it only leads somewhere; new text for an owner's own
    inline constexpr uint32_t kNoCard = 0xFFFFFFFFu;
    uint32_t cardOwner();
    bool cardLeads();
    void tellCard(uint32_t owner, const std::string &text);
    bool takesKey(int key);  // any thread: a question is up and this key answers it (Y, N, Enter, Backspace, Ask::key); the game and the mods do not see it
    bool answerYes();    // main thread: false when no card is up, or one of an owner (the quick load key is not its answer)
    void takePad(uint16_t &btns); // game thread, each pad poll: the report, active low
    bool cardFinger(const touch::Finger &f); // main thread; true: it is the card's
    // What the card asks of its game (each game hands these to install(); a null one: never / where it was asked)
    struct Host
    {
        bool (*menuOpen)() = nullptr;       // the game's own menu of ours (the trainer, F5) is open: the card waits and takes nothing
        bool (*pictureCovered)() = nullptr; // a fade: the card waits as well
        float (*below)(float x0, float x1, float y0, float h) = nullptr; // a leading card's top: below the game's own boxes at the top of the screen
    };
    void install(Host host);
    void draw();         // main thread, inside the Dear ImGui frame; nothing is done while no card is up
}
