// [sa] A small text form over the game: a title, a few text fields, Save / Cancel. Used by the F5 > Mods page (rename a mod, edit its
// author and description, find a mod, install from a path). A keyboard types into real Dear ImGui fields; a phone gets the system
// keyboard from the same fields; a gamepad has no keyboard, so a letter picker feeds the focused field (D-pad left / right pick,
// up / down change the set, Cross adds, Circle erases, Square adds a blank, L1 / R1 change the field, Start saves, Select cancels).
// While it is open the game gets no input. Esc / a tap on Cancel closes it without saving. Control channel: `overlay close textform`.
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace ui::textform
{
    struct Field
    {
        std::string label, value;
        int maxLen = 120;
        bool multiline = false;
    };
    struct Form
    {
        std::string title, note;
        std::vector<Field> fields;
        std::string saveLabel = "Save";
        int focus = 0; // the field a keyboard and a controller begin in
        std::function<void(const std::vector<std::string> &values)> onSave; // called once, on Save, with every field's text
        std::function<void()> onClose;                                      // called once when the form goes away (saved or not)
    };
    void openForm(Form form);
    void requestForm(Form form); // from another thread (the game's): opened at the next draw()
    bool formOpen();
    void closeForm();   // without saving
    bool blocksKeys();  // open, or its keys still held: the game takes no input
    // Main thread, once per host frame (the settings menu's overlay pass): draws the form and takes its keys.
    void draw();
    // The control channel / tests: type into the open form (field index, text) and save it. false when no form is open.
    bool setField(int index, const std::string &text);
    bool save();
    std::string formState(); // "open=1 title=... fields=2" for probes
    // Registers the form with the overlay audit (ui/overlay_exit.h): `overlay open|close textform` (the test opens a sample form).
    void declareOverlay();
}
