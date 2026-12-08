#ifndef PS2_PAD_H
#define PS2_PAD_H

#include <cstddef>
#include <cstdint>

class PSPadBackend
{
public:
    PSPadBackend() = default;
    ~PSPadBackend() = default;

    bool readState(int port, int slot, uint8_t *data, size_t size);

    // [gta-recomp] The game's own input mapping (src/game/vcs_input.cpp: the player's bindings) fills the report
    // instead of the built-in one below when set: data[2..3] buttons (active low), data[4..7] rx, ry, lx, ly. Game
    // thread; false falls back to the built-in mapping.
    using Reader = bool (*)(uint8_t *data);
    static void setReader(Reader reader);

    // [sa] The game layer's keyboard / mouse mapping (src/game/sa_controls.cpp: per context - on foot, in a vehicle,
    // menus). Called by readState after the gamepad was read, with that state: `buttons` active low (bit masks as the
    // report's data[2..3]), sticks -1..1 (y down positive). Game thread. true: the mapping took the keyboard and mouse;
    // false (or not set): the built-in mapping below (SA_KEYMAP=legacy).
    using KeyboardMapper = bool (*)(uint16_t &buttons, float &lx, float &ly, float &rx, float &ry);
    static void setKeyboardMapper(KeyboardMapper mapper);

    // [gta-recomp] The game's motor levels from scePadSetActDirect (act 0: small motor on / off, act 1: large motor
    // 0..255, the DualShock 2's usual alignment). Game thread.
    using ActuatorSink = void (*)(uint8_t small, uint8_t large);
    static void setActuatorSink(ActuatorSink sink);
    static void actuators(uint8_t small, uint8_t large);

    // [gta-recomp] The input snapshot (platform::inputSnapshotNs) the game's last pad read saw: where a frame's input
    // delay starts (gs_hw.cpp stamps it on the frame). Any thread.
    static int64_t lastInputNs();
};

#endif
