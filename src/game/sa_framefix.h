// [sa] CARS9 frame fix: a CARLOGIC stand-in car (sa_carlogic.h) has its console frames at the PC file's pivots. When the car mod
// is turned off at runtime (moddraw HOTSWAP drops the PC model at once) while the game still has that model in memory, the
// console parts were drawn at those pivots: bumpers ~2 m out to the sides like wings, until the game loaded the model again
// (it never does while a car of it exists; the police car never goes). The frame fix moves the pivots back in guest memory:
// the frame positions of the model's own clump (new cars are copies of it) and of every live car of that model, from one frame
// layout (the stand-in's) to another (the disc's); turned on again while the game still has it: the other way.
// The modelling matrix (position AND, since MODREVERT, orientation) of a frame whose position is the `from` layout's moves, and its LTM (and its
// subtree's) is rebuilt from the modelling matrices, so nothing waits for RenderWare's dirty-frame sync. Runs on the game thread (trainer::postGuest).
// [sa] WHEELSTALE: the wheel dummies move too. The collision and the other vehicle dummies (seats, lamps) stay the stand-in's until the game loads the model again.
// Switch: SA_MODDRAW_FRAMEFIX=0 / `moddraw framefix off` (the parts stay where the stand-in put them, as before).
// `framefix dump ID`: the guest frame tree of the model's clump and of its first live car (modelling positions, frame names).
#pragma once

#include "game/sa_rwpc.h"

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace sa::framefix
{
    extern std::atomic<bool> g_on; // SA_MODDRAW_FRAMEFIX (default on)
    extern std::atomic<bool> g_pair; // [sa] FIX2 SA_FRAMEFIX_PAIR (default on): frames on one pivot paired by frame-list order
    extern std::atomic<bool> g_wheels; // [sa] WHEELSTALE SA_FRAMEFIX_WHEELS (default on): the wheel dummies move back too
    extern std::atomic<bool> g_rot; // [sa] MODREVERT SA_FRAMEFIX_ROT (default on): the frames' orientation goes back too, not only the position
    extern std::atomic<bool> g_evict; // [sa] FIX2 SA_FRAMEFIX_EVICT (default on): evict the model once no car of it is left

    // Moves the frames of vehicle model `id` (name for the log) whose local position is `from`'s to `to`'s position, in the
    // model's clump and in every live car of it. `from` / `to`: the same clump's frame list (stand-in and disc DFF: the same
    // frames, the same parents). Posted to the game thread; false when the trainer hook is not there or the queue is full.
    // [sa] FIX2: several guest frames on one position whose layout frames move to different places are paired with those
    // frames in frame-list order (the order RenderWare keeps the children in is voted from the frames matched without doubt).
    // modOff: the mod went off, so once no car of the model is left the model is evicted and comes back from the disc (with
    // the disc's collision and dummies); a later call with modOff false (turned on again) cancels that.
    bool postMove(int id, const std::string &name, std::vector<sa::rwpc::Frame> from, std::vector<sa::rwpc::Frame> to, bool modOff);

    // counters for the `moddraw` line: jobs run, frames moved, clumps touched
    std::string moddrawFields();

    void install(); // control command `framefix dump ID`
}
