// [sa] Performance profiles (Display > Performance profile; docs/ANDROID.md "Speed on phones"): Battery, Balanced and
// High set the frame rate, render scale, filtering, distances and densities together (the values: sa_profile_pick.cpp).
// On a phone or tablet the first start picks one for the device (its GPU and memory) and says so; on a computer nothing
// is picked (the defaults stay as they are). SA_PROFILE=battery|balanced|high applies one at the start of a run.
#pragma once

namespace gtasa::profile
{
    // Display > Performance profile: three buttons and the recommendation.
    void registerSettings();
    // Main thread, each host frame (the renderer is up): the first start's pick on a handheld, SA_PROFILE; once.
    void frame();
}
