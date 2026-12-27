// [sa] Y and N answer the game's own yes / no questions on the keyboard (docs/CONTROLS.md "Yes / no questions").
//
// Two kinds of question:
// - the front end's (start and pause menu): a page with a Yes and a No row ("Are you sure you wish to save?", "All unsaved
//   progress ... will be lost", delete, new game, the safehouse's "Do you wish to save the current game?" with Save Game /
//   Cancel). Y chooses the Yes row and presses Cross, N the No (Cancel) row, as a click of the menu mouse does (sa_menumouse.h).
// - a help text that names a button for yes and one for no ("~>~ YES or ~<~ NO", "~X~ Buy~N~~T~ Back", "Press ~K~ to buy this
//   property": sa_yesno_text.h). The font hooks (sa_glyphs.cpp) note every such text drawn; while one was drawn in the last
//   quarter second, Y holds the yes button and N the no button, and the keyboard's prompt names them (Y) and (N).
// While a question is up Y and N are its own: a game action bound to them waits until the key is let go. The pad is unchanged.
// On foot without a question Y and N are the D-pad's right and left: the good and the bad answer to people who talk to CJ, as on the PC,
// unless the player gave the key to something else (SA_TALK_KEYS=0: not).
// Not with the old key layout (SA_KEYMAP=legacy). SA_YESNO_KEYS=0: none of this.
#pragma once

#include <cstdint>

namespace gtasa::yesno
{
    // Font hooks (game thread): a text the game draws now.
    void noteDrawnText(const char *text);
    // The keyboard prompt shows (Y) / (N) for this text's yes / no buttons (on when the keys answer it).
    bool namesKeys();

    // The pad mapper (game thread, once per pad poll, before the keys are read): `menu` the menu context, `blocked` another
    // overlay owns the keys. Presses the answer into `btns` (active low). Our own question cards and the F5 menu keep their keys.
    void apply(uint8_t *ram, uint16_t &btns, bool menu, bool blocked);
    // The control command `yesno` (state, answers given).
    void install();
    // Y or N answers a question now: the game's own key bindings do not see it.
    bool answersKey(int key);
    // [sa] Whether the default positive conversation reply is available on Y.
    bool positiveReplyAvailable();
}
