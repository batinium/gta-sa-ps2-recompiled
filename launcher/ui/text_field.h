// A one-line text box (a name, a note, a tag list): a click focuses it, typing fills it, Backspace removes the last
// character, Escape or a click elsewhere leaves it. The caret is at the end (short texts need no more). A phone raises its
// keyboard while it has focus (platform::wantTextInput). One field has the focus at a time.
#pragma once

#include "platform/platform.h"
#include "ui/ui.h"

#include <string>
#include <string_view>

namespace ui
{
    enum class FieldEvent
    {
        None,
        Changed,
        Enter, // Enter pressed while it had the focus (the field keeps it)
        Tab,   // Tab pressed while it had the focus: the page moves the focus on (focusField), Shift is platform::input.shift
    };

    // What a field is for (the Achievements sign-in's two). A `secret` field is a password: drawn as dots (or as text while `reveal`),
    // edited in place with no copy of its text made by the field, never offered to undo (there is none), and never drawn as text in an
    // offscreen test picture. The soft keyboard gets `kind` (no autocorrect, suggestions or capitals; the system's password type).
    struct FieldOptions
    {
        platform::TextKind kind = platform::TextKind::Plain;
        bool secret = false;
        bool reveal = false;
        float rightRoom = 0; // pixels kept free at the right edge for a button laid over the field (the show button)
        bool wholePaste = false; // a paste replaces the text with all of the clipboard, line breaks as spaces (a message with the answer in it)
    };
    FieldEvent textFieldEx(std::string_view idLabel, Rect r, std::string &text, std::string_view placeholder, size_t maxBytes, const FieldOptions &options);
    // Where Paste (Ctrl / Cmd + V) reads the text from (the launcher sets the OS clipboard); a test sets its own.
    void setPasteSource(std::string (*source)());
    // Pictures made without a window (the launcher's test mode) never show a secret as text, `reveal` or not.
    void setSecretsMasked(bool on);
    // Overwrites a text in place (a password) and empties it; its capacity stays, so no earlier, smaller buffer was left behind by a growth.
    void wipeText(std::string &text);

    // `text` as a field `width` px wide shows it: a long one loses its start (a "..." in front), the end stays in sight
    std::string fieldTail(float size, const std::string &text, float width);

    // `placeholder` shows while it is empty; `maxBytes` caps the UTF-8 length
    FieldEvent textField(std::string_view idLabel, Rect r, std::string &text, std::string_view placeholder, size_t maxBytes = 200);

    // the field takes the focus (a sheet that opens on it); clearFieldFocus(): none has it
    void focusField(std::string_view idLabel);
    void clearFieldFocus();
    // Controller-only character grid. Consume navigation before focus traversal and draw after the page.
    void routePadTyping();
    void drawPadTyping();
    bool fieldFocused(std::string_view idLabel);
}
