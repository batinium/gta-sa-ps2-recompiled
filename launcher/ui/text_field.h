// A one-line text box (a name, a note, a tag list): a click focuses it, typing fills it, Backspace removes the last
// character, Escape or a click elsewhere leaves it. The caret is at the end (short texts need no more). A phone raises its
// keyboard while it has focus (platform::wantTextInput). One field has the focus at a time.
#pragma once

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
    };

    // `text` as a field `width` px wide shows it: a long one loses its start (a "..." in front), the end stays in sight
    std::string fieldTail(float size, const std::string &text, float width);

    // `placeholder` shows while it is empty; `maxBytes` caps the UTF-8 length
    FieldEvent textField(std::string_view idLabel, Rect r, std::string &text, std::string_view placeholder, size_t maxBytes = 200);

    // the field takes the focus (a sheet that opens on it); clearFieldFocus(): none has it
    void focusField(std::string_view idLabel);
    void clearFieldFocus();
    bool fieldFocused(std::string_view idLabel);
}
