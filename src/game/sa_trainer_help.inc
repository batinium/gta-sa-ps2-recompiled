// [uipolish2] The trainer's help: one line under the list and a longer text in the help panel (ui.help_panel) for the
// highlighted row. Included by sa_trainer_menu.inc (inside the trainer's anonymous namespace). Rows carry no text of
// their own: a table by label gives the specific words, and every row without an entry gets a sentence from its kind and the
// page it is on, so the help line is never empty (tools/ui_audit.py checks that over the control channel).
        struct HelpEntry
        {
            const char *label, *text;
        };
        // label (the start of it counts: "Wanted level" also covers "Wanted level: 3") -> what the row does
        constexpr HelpEntry kHelp[] = {
#include "game/sa_trainer_help_table.inc"
        };

        std::string rowHelp(const Level &lv, const Row &r)
        {
            // an information row with a value ("Money  500") says what it shows; the table is for rows you can press
            if (r.kind == Row::Info && !r.value.empty())
                return r.label + ": " + r.value + ". Information only; nothing to press.";
            for (const HelpEntry &e : kHelp)
            {
                const size_t n = std::strlen(e.label);
                if (r.label.compare(0, n, e.label) == 0)
                    return e.text;
            }
            // generic, by what the row is
            const std::string page = levelTitle(lv);
            if (r.item >= 0)
            {
                switch (lv.id)
                {
                case Lv::VehicleList: return "Enter spawns a " + r.label + " next to you (see Vehicle > Sit in the driver's seat). Left / Right or Tab change the category.";
                case Lv::Peds: return "Enter spawns the pedestrian " + r.label + " next to you. Left / Right or Tab change the category.";
                case Lv::Skin: return "Enter makes you the pedestrian " + r.label + " (not in a vehicle). Reset to CJ brings him back. Left / Right or Tab change the category.";
                case Lv::Weapons: return "Enter gives you " + r.label + " with the ammo set above. Left / Right or Tab change the category.";
                case Lv::TeleportList: return "Enter teleports you to " + r.label + ".";
                case Lv::Cheats: return "Enter runs the cheat \"" + r.label + "\" as if you had typed it.";
                default: break;
                }
            }
            switch (r.kind)
            {
            case Row::Sub: return "Enter opens " + r.label + ".";
            case Row::Toggle: return "Enter or Left / Right switches \"" + r.label + "\" " + (r.on ? "off" : "on") + ". It is " + (r.on ? "on" : "off") + " now.";
            case Row::Adjust:
                return "Left / Right change \"" + r.label + "\" (now " + r.value + ")" + (r.enter ? "; Enter applies it." : ".");
            case Row::Info: return r.label + (r.value.empty() ? "" : ": " + r.value) + ". Information only; nothing to press.";
            case Row::Item: return "Enter runs \"" + r.label + "\" (" + page + ").";
            }
            return "";
        }
