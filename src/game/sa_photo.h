// [sa] Photos of the in-game Camera weapon (weapon type 43, weapon slot 9, the ammo is the film).
//
// The PS2 game keeps no image of a photo, so the host saves one: each host frame the player's slot-9 weapon is watched, and when
// it is the Camera and its ammo went down (the shutter), the frame is saved exactly as the screenshot key (F8) saves it, as
// camera_<date>_<time>.png in SA_PHOTO_DIR, else <settings folder>/photos, and a "Photo saved" toast follows.
// SA_PHOTO_SAVE=0 turns it off. `photo state` (control channel) reports the watched values.
#pragma once

#include <filesystem>

namespace gtasa::photo
{
    // Main thread, once per host frame (next to the screenshot key). `settingsDir`: the folder the photos folder lives in.
    void frame(const std::filesystem::path &settingsDir);
}
