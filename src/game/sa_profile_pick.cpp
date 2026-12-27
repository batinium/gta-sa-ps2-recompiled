// [sa] See sa_profile_pick.h.
#include "game/sa_profile_pick.h"

namespace gtasa::profile
{
    namespace
    {
        // The same keys in every profile, so switching from one to another leaves nothing of the last behind.
        // display.vsync 1: frames wait for the panel's refresh (even pacing of the 30 fps game frames on a phone, no
        // queue of finished frames thrown away). display.msaa 1 = off. Densities: the PS2's 100% on Battery; the
        // desktop's defaults (175 / 150 / 125) only on High.
        const std::vector<Value> kBatteryValues = {
            {"display.frame_cap", 30},       {"display.vsync", 1},        {"display.scale", 1},
            {"display.msaa", 1},             {"display.aniso", 0},        {"graphics.view_distance", 100},
            {"graphics.lod_distance", 100},  {"game.traffic_density", 100}, {"game.ped_density", 100},
            {"game.spawn_distance", 100},    {"graphics.grass", 2},
            {"graphics.dither", 1}, // PS2 pattern with the PS2 detail
        };
        const std::vector<Value> kBalancedValues = {
            {"display.frame_cap", 30},       {"display.vsync", 1},        {"display.scale", 2},
            {"display.msaa", 1},             {"display.aniso", 2},        {"graphics.view_distance", 100},
            {"graphics.lod_distance", 100},  {"game.traffic_density", 125}, {"game.ped_density", 125},
            {"game.spawn_distance", 100},    {"graphics.grass", 2}, // [sa] 0.1.3: Simple, wheat costs a tablet's GPU most (issue #68)
            {"graphics.dither", 2},
        };
        const std::vector<Value> kHighValues = {
            {"display.frame_cap", 60},       {"display.vsync", 1},        {"display.scale", 2},
            {"display.msaa", 1},             {"display.aniso", 4},        {"graphics.view_distance", 125},
            {"graphics.lod_distance", 125},  {"game.traffic_density", 175}, {"game.ped_density", 150},
            {"game.spawn_distance", 125},    {"graphics.grass", 1},
            {"graphics.dither", 2},
        };
    }

    const std::vector<Value> &values(Level level)
    {
        return level == kBattery ? kBatteryValues : level == kHigh ? kHighValues : kBalancedValues;
    }

    std::vector<Value> extFramegenValues(int cap, bool hideTouch)
    {
        return {
            {"display.frame_cap", cap == 60 ? 60 : 30}, // a fixed rate, never "Unlimited" / "Match display" (uneven for the capture)
            {"display.vsync", 1},                       // frames wait for the panel: even frame times, nothing thrown away
            {"display.frame_interp", 0},                // the game's own in-between frames would fight the app's
            {"display.upscaler", 0},                    // the app does the scaling: one scaler at a time
            {"display.render_pct", 100},
            {"display.scale", 1},                       // the original's resolution: the app's input, the cheapest for the GPU
            {"display.msaa", 1},                        // off
            {"touch.mode", hideTouch ? 2 : 0},          // Off / Auto: the buttons would be interpolated with the picture
        };
    }
}
