// Where the game's picture is on the screen, for what is drawn over it and keeps clear of its HUD (the achievement pop-ups, the frame
// rate strip, the notices). UI coordinates; main thread, inside a Dear ImGui frame.
#pragma once

#include "ui/rect.h"

namespace ui
{
    Rect pictureRect(); // the touch layout's when the controls are up (it knows a phone's picture at the top), else as the presenter fits it
    // A box of the guest's 640x448 frame, as the renderer places it, on the screen
    inline Rect boxOnPicture(const Rect &picture, const Rect &box)
    {
        const float kx = picture.w() / 640.0f, ky = picture.h() / 448.0f;
        return {picture.l + box.l * kx, picture.t + box.t * ky, picture.l + box.r * kx, picture.t + box.b * ky};
    }
}
