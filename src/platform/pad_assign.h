// [sa] PADASSIGN: which connected controller plays player 1 and which player 2, and which are ignored (docs/CONTROLS.md
// "Which controller is which player"). Plain C++ (no SDL): the platform layer lists its devices, this decides; the same
// code runs on every platform and in tests/pad_assign on this computer.
//
// Some phones report several game controllers at once (a built-in "virtual" or "digital" controller next to the real
// pad, a pad's second node), so "the first one connected" can be the wrong player 1. The player's choice is kept by a
// stable id - vendor id, product id and name, never SDL's instance id, which changes at every connection - with "#2",
// "#3" for a second identical pad (in the order they were connected).
#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace padassign
{
    enum class Role : int
    {
        Auto = 0, // as connected: the first free pad plays player 1, the next player 2
        Player1 = 1,
        Player2 = 2,
        Ignore = 3, // never read
    };
    const char *roleName(Role r); // "auto", "p1", "p2", "ignore"
    bool roleFrom(const std::string &text, Role &out); // also "1" / "2" / "player1" / "none" (= auto)

    struct Device
    {
        uint32_t instance = 0; // the platform's handle for this connection (SDL instance id)
        std::string name;
        uint16_t vendor = 0, product = 0;
        uint64_t addedNs = 0, inputNs = 0; // connected, last pressed (0: not yet)
        uint64_t pressedNs = 0;            // the first button press that counted (Presses; 0: none yet)
        bool usable = true;                // false: the platform could not open it or knows it is no controller
        std::string id;                    // the stable id (fillIds)
    };

    // "045e:02ea Xbox Wireless Controller": vendor:product (hex) and the name, with ';' '=' and control characters
    // replaced (the rule text's separators).
    std::string baseId(const std::string &name, uint16_t vendor, uint16_t product);
    // Every device's id: its baseId, "#2" / "#3" ... for the second / third device with the same baseId (by addedNs).
    void fillIds(std::vector<Device> &devices);

    // The player's choices: a role per stable id (Auto ones are not kept). Saved as one line of text:
    // "1;045e:02ea Xbox Wireless Controller=p1;0000:0000 Virtual Controller=ignore" (the leading 1 is its version).
    struct Rules
    {
        std::vector<std::pair<std::string, Role>> items;
        Role roleOf(const std::string &id) const;
        void set(const std::string &id, Role r); // Auto removes it; Player1 / Player2 is taken from any other id
        bool empty() const { return items.empty(); }
        std::string format() const;
        // False with `error` for an unknown version or a malformed entry (the rules are then left empty).
        static bool parse(const std::string &text, Rules &out, std::string &error);
    };

    struct Options
    {
        bool preferRecent = false; // Auto player 1: the pad pressed last (Android: one pad at a time) instead of the first connected
        bool autoSecond = true;    // an Auto pad may become player 2; false: only a pad chosen as player 2
        bool needPress = false;    // an Auto pad gets a seat only once it has pressed a button (pressedNs)
        bool frozen = false;       // the Auto pads in heldP1 / heldP2 keep their seats; only an empty seat is filled
        uint32_t heldP1 = 0, heldP2 = 0; // the instances seated before this call (0: none)
    };
    // The seats of a phone: the pad pressed last plays player 1, another pad that has pressed something player 2. Some
    // phones report a controller that is none (it never presses) or one pad twice (Presses sorts that out), so being
    // connected is not enough. `frozen`: a two-player game, player 1 in a two-player marker, or an open menu.
    Options phoneOptions(bool frozen, uint32_t heldP1, uint32_t heldP2);

    constexpr uint64_t kMirrorNs = 50000000ull; // the same button on two pads this close together is one press

    // The button presses that count. A press of a button another pad pressed within kMirrorNs is a mirrored twin's and
    // does not count; when the twin's copy arrived first and gave it its first press, the pad that was here takes it back.
    class Presses
    {
    public:
        // One button going down (`ns`: the event's time). While `frozen` it counts as "has pressed" but not for who
        // pressed last, so nothing changes hands when the freeze ends. False: a mirrored press.
        bool press(uint32_t instance, int button, uint64_t ns, bool frozen);
        void remove(uint32_t instance); // disconnected
        void fill(Device &d) const;     // d.pressedNs, d.inputNs

    private:
        struct Pad
        {
            uint32_t instance = 0;
            uint64_t first = 0, last = 0;
        };
        struct Recent
        {
            uint32_t instance = 0;
            int button = 0;
            uint64_t ns = 0;
        };
        Pad &pad(uint32_t instance);
        std::vector<Pad> pads_;
        std::vector<Recent> recent_; // counted presses of the last kMirrorNs
    };

    // Controller mode (0 shared, 1 two players: the pad is player 2, 2 swapped): which seat (0 / 1, -1 none) each player
    // reads, given which seats have a pad. A seat the player chose for its pad (`chosen1` / `chosen2`) is never moved.
    // `pairShares` (a phone): with two pads, "two players" is one pad each; only a single pad leaves player 1 without one.
    void route(int mode, bool seat1, bool seat2, bool chosen1, bool chosen2, int &p1, int &p2, bool pairShares = false);

    struct Result
    {
        int p1 = -1, p2 = -1;      // indexes into the device list, -1: none
        std::vector<Role> applied; // per device: the rule that applied (Auto when none)
    };
    // Player 1: a pad chosen for it (the first connected of them), else an Auto pad (Options), never an ignored, an
    // unusable or a player-2 pad. Player 2: a pad chosen for it, else (autoSecond) the next Auto pad.
    Result assign(const std::vector<Device> &devices, const Rules &rules, const Options &opt);

    // One line per device for logs and the control channel: "<index> <p1|p2|-> <rule> <id>"
    std::string describeAssignment(const std::vector<Device> &devices, const Rules &rules, const Result &r);
}
