// The player's saved layouts ("slots") and their file format, in plain C++ so tests/touch checks them without the game:
// up to kMaxSlots layouts with a name each, the size, hand, opacity and every screen class's editor changes. The file keeps
// them as the "custom" array of touch_controls.json; files from before names (three unnamed slots) read as Custom 1..3.
#pragma once

#include "platform/touch/touch_json.h"
#include "platform/touch/touch_layout.h"

#include <array>
#include <map>
#include <string>
#include <vector>

namespace touch
{
    constexpr int kMaxSlots = 8;  // the saved layouts
    constexpr int kNameMax = 20;  // bytes in a layout's name

    using ClassEdits = std::map<std::string, Edits>; // by screen class id

    struct Slot
    {
        bool used = false;
        std::string name; // "" = the default, "Custom <n>"
        int scale = 100, opacity = 65;
        bool leftHanded = false;
        ClassEdits edits[2]; // per hand (0 right, 1 left)
    };
    using Slots = std::array<Slot, kMaxSlots>;

    // What the layout editor's undo goes back to: the layout in use as a Slot (its name and `used` are not looked at) and
    // which named layout it was (-1: changed since).
    struct EditStep
    {
        Slot look;
        int layout = 0;
    };
    class EditHistory
    {
    public:
        static constexpr size_t kMax = 100;
        // The state before a change. `key`: changes in a row with the same one (taps on "+") are one step; "" is always its own.
        void push(const EditStep &before, const std::string &key = "");
        bool undo(EditStep &out); // false: nothing to undo
        void start(const EditStep &now); // the editor opens: no steps, `now` is what first() gives back
        const EditStep &first() const { return m_first; }
        bool empty() const { return m_steps.empty(); }

    private:
        EditStep m_first;
        std::vector<EditStep> m_steps;
        std::string m_key;
    };

    // A name as it is kept: control characters dropped, spaces trimmed and collapsed, at most kNameMax bytes (never cut
    // inside a UTF-8 character). May return "" (then the default name is shown).
    std::string cleanName(const std::string &raw);
    std::string defaultSlotName(int slot);          // "Custom 1"
    std::string slotName(const Slots &s, int slot); // its name, or the default
    int firstFreeSlot(const Slots &s);              // -1 when all are used
    // A slot's name that no other used slot has: "Mine", then "Mine 2"... ("" when `wanted` cleans to nothing).
    std::string uniqueName(const Slots &s, int slot, const std::string &wanted);

    // [sa] TOUCHNEON: the player's file (touch_controls.json): version 3 since the layout lost its pedals. A control id
    // of an older layout that was renamed ("GAS" -> "CROSS_CAR", "BRAKE" -> "SQUARE_CAR", "FIRE_CAR" -> "CIRCLE_CAR",
    // "EXIT" -> "TRIANGLE_CAR"): its saved move and size go to the new control. Unknown ids are dropped.
    constexpr int kFileVersion = 3;
    std::string renamedControl(const std::string &oldId); // "" when not renamed

    // [stories] "remap": {"SQUARE": "CROSS"}, only the buttons that press another one; what is no button is left out.
    // Read also as 16 numbers, what each index presses (the Android app of GTA Stories up to 0.3.4 kept it so)
    json::Value writeRemap(uint64_t map);
    uint64_t readRemap(const json::Value &v);

    json::Value writeEdits(const Edits &e, const Schema &schema);
    Edits readEdits(const json::Value &v, const Schema &schema);
    void readHands(const json::Value *v, const Schema &schema, ClassEdits out[2]);
    json::Value writeHands(const ClassEdits in[2], const Schema &schema);

    // The "custom" array: an entry is an object (a saved layout) or null (a free slot); more than kMaxSlots are ignored.
    void readSlots(const json::Value *array, const Schema &schema, Slots &out);
    json::Value writeSlots(const Slots &in, const Schema &schema);
}
