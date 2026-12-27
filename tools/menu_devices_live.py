#!/usr/bin/env python3
"""The settings menu (F2) on a phone and on a computer, on a running hidden game of any of the three (docs/UX_MENUS.md "Settings menu (F2)"):

    PS2X_HIDDEN=1 ... PS2X_CONTROL_PORT=7811 [SA_UI_TOUCH=1 SA_UI_DPI=420] GAME DISC
    python3 tools/menu_devices_live.py --port 7811 --kind phone|computer [--dump REGISTRY.json] [--shots DIR]

  - Customize screen is the first page; on a phone Move and resize buttons is in sight on it (page, row: two steps);
  - a phone's Controls starts with the on-screen buttons and lists no group of a keyboard, mouse or gamepad; a computer without a touch
    screen lists none of the on-screen buttons;
  - Multiplayer and Saves are right under Customize screen;
  - what is left out is behind one row, "Show keyboard and gamepad settings" or "Show touch settings", the first one of every page that leaves
    something out; it stays at its place when it is used, and the groups come in below it;
  - a group that is opened with a key has its rows in sight (as many as fit), its heading too;
  - --dump (GAME --dump-settings-json FILE): `menu row KEY`, the way a search opens a row, reaches every setting the menu can list, hidden
    by the device or not, and does not switch that row on;
  - San Andreas (`pad2`): a gamepad that is plugged in adds its groups to the open page, the selected row stays where it is.
Exits non-zero on a finding.
"""
import argparse
import json
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402

SHOW_ALL = {"phone": "Show keyboard and gamepad settings", "computer": "Show touch settings"}
EDIT = "Move and resize buttons"
TOUCH = {"On-screen buttons", "Button look", "Touch camera", "Touch gestures and vibration"}
check = gamectl.Checks()


class Menu:
    def __init__(self, port, shots):
        self.port, self.shots = port, shots

    def send(self, line, wait=0.25):
        r = gamectl.send_ok(line, self.port)
        time.sleep(wait)
        return r

    def rows(self):
        """[(kind, label), ...] of the open level."""
        return [tuple(r.split("\t")[:2]) for r in self.send("menu rows", 0)[3:].split("\x1e") if "\t" in r]

    def state(self):
        s = self.send("menu state", 0)
        out = dict(re.findall(r"(\w+)=(\S+)", s))
        page = re.search(r"page=(.*?) sel=", s)
        out["page"] = page.group(1) if page else ""
        return out

    def page(self, name):
        self.send("menu close")
        self.send("menu " + name)
        return self.rows()

    def select(self, label):
        """The selection moved to a row with the arrow keys."""
        rows = self.rows()
        want = [i for i, r in enumerate(rows) if r[1] == label][0]
        for _ in range(3 * len(rows)):
            at = int(self.state()["sel"])
            if at == want:
                return
            self.send("press %s 40" % ("Down" if at < want else "Up"), 0.12)

    def shot(self, name):
        if self.shots:
            self.send("screenshot " + os.path.join(self.shots, name + ".png"), 0.4)


def groups(rows):
    return [label for kind, label in rows if kind == "F"]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", type=int, required=True)
    ap.add_argument("--kind", choices=("phone", "computer"), required=True)
    ap.add_argument("--dump")
    ap.add_argument("--shots", help="a folder for pictures of the first page, Customize screen and Controls")
    ap.add_argument("--name", default="menu", help="what the pictures' names begin with")
    a = ap.parse_args()
    if a.shots:
        os.makedirs(a.shots, exist_ok=True)
    phone = a.kind == "phone"
    show_all = SHOW_ALL[a.kind]
    m = Menu(a.port, a.shots)

    first = m.page("Pages")
    pages = [label for kind, label in first if kind == "P"]
    check(pages[:1] == ["Customize screen"], "Customize screen is the first page (%s)" % pages[:2])
    at = [r[1] for r in first]
    own = [r for r in ("Multiplayer", "Saves") if r in at]
    check("Multiplayer" in own and at[at.index("Customize screen") + 1:][:len(own)] == own, "Multiplayer and Saves are right under it (%s)" % at[:5])
    m.shot(a.name + "_first_page")

    custom = m.page("Customize screen")
    m.shot(a.name + "_customize_screen")
    if phone:
        check(("S", EDIT) in custom, "phone: %s is one step from Customize screen (%s)" % (EDIT, custom[:3]))
        at = [r[1] for r in custom].index(EDIT) if ("S", EDIT) in custom else 99
        check(at < int(m.state()["shown"]), "phone: and in sight without scrolling (row %d)" % at)
    else:
        check(("S", EDIT) not in custom and not TOUCH & set(groups(custom)), "computer: Customize screen without on-screen buttons (%s)" % groups(custom))
    hud = "Move HUD parts"
    # (a game whose only group for a computer is this one has its rows without a heading)
    check(hud in groups(custom) if phone else groups(custom)[:1] in ([hud], []) and any(label == "Minimap position" for _, label in custom),
          "Customize screen has %s%s (%s)" % (hud, "" if phone else ", first and open", groups(custom)))

    controls = m.page("Controls")
    m.shot(a.name + "_controls")
    names = groups(controls)
    print("Controls: %d groups: %s" % (len(names), ", ".join(names)))
    if phone:
        check(names[:1] == ["On-screen buttons"], "phone: Controls starts with the on-screen buttons (%s)" % names[:1])
        check(not [n for n in names if "keys" in n.lower() or "mouse" in n.lower() or "pad" in n.lower()], "phone: no group of a keyboard, mouse or gamepad (%s)" % names)
    else:
        check(not TOUCH & set(names), "computer: no group of the on-screen buttons (%s)" % names)

    for page in pages:
        near = groups(m.page(page))
        shown = {r for r in m.rows() if r[0] != "S"}
        every = [r for r in m.page("expand " + page)]
        left_out = {r for r in every if r[0] == "F"} - shown
        listed = m.page(page)
        has = ("S", show_all) in listed
        check(not has or listed[0] == ("S", show_all), "%s: %s is the first row" % (page, show_all))
        check(has or not left_out, "%s: leaves out %s and says so" % (page, sorted(x[1] for x in left_out) or "nothing"))
        if not has:
            continue
        m.select(show_all)
        before = m.state()
        m.send("press Return 60", 0.5)
        after, opened = m.state(), groups(m.rows())
        check(after.get("selkey") == "ui.show_all_controls", "%s: %s stays selected (%s)" % (page, show_all, after.get("selkey")))
        moved = abs(float(after.get("sel_y", 9)) - float(before.get("sel_y", 0)))
        check(moved < 1.5 * float(after["rowh"]) or int(before["n"]) < int(after["n"]) and int(before["shown"]) < int(after["shown"]),
              "%s: and at its place (moved %.3f of the window)" % (page, moved))
        check(set(opened) >= set(groups(every)) and set(opened) >= set(near), "%s: every group is there (%s)" % (page, ", ".join(sorted(set(opened) - set(near)))))
        m.send("press Return 60", 0.5)
        check(set(groups(m.rows())) == set(near), "%s: off again: as before" % page)

    for page in pages:  # the last group of a page, opened with a key: its rows come into sight
        for name in groups(m.page(page))[-1:]:
            m.select(name)
            m.send("press Left 60", 0.3)  # (the pages were shown with every group open before)
            before = int(m.state()["n"])
            m.send("press Right 60", 0.5)
            st, rows = m.state(), m.rows()
            at, inside, fit = int(st["sel"]), int(st["n"]) - before, int(st["shown"])
            first = int(st["top"])
            check(inside > 0 and first <= at and first + fit > min(at + inside, first + fit - 1) and (at + inside < first + fit or at - first <= 1),
                  "%s: %s opened, its %d rows are in sight or fill the window (row %d, the window begins at %d and has %d)" % (page, name, inside, at, first, fit))
            m.send("press Left 60", 0.3)

    m.send("menu close")
    m.send("menu row ui.show_all_controls")
    st = m.state()
    check(st["page"] == "Controls" and st.get("selkey") == "ui.show_all_controls", "menu row: %s is on Controls (%s, %s)" % (show_all, st["page"], st.get("selkey")))

    if a.dump:
        with open(a.dump, encoding="utf-8") as f:
            reg = json.load(f)["settings"]
        missed, all_on = [], False
        for s in reg:
            if s.get("hidden"):
                continue
            if not gamectl.send("menu row " + s["key"], a.port).startswith("ok"):
                missed.append(s["key"])
                continue
            for _ in range(20):  # the next frames draw it
                st = m.state()
                if st.get("selkey") == s["key"]:
                    break
                time.sleep(0.03)
            ok = st.get("selkey") == s["key"] and st["page"] == s["f2Category"] and "sel_y" in st
            if not ok:
                check(False, "menu row %s: page %s, selected %s" % (s["key"], st["page"], st.get("selkey")))
        print("menu row: %d settings, not listed now: %s" % (len(reg), ", ".join(missed) or "none"))
        check(len(missed) <= len(reg) // 10, "nearly every setting has a row (%d of %d do not, now)" % (len(missed), len(reg)))
        back = groups(m.page("Controls"))
        check(back == names, "and Controls is as before afterwards (%s)" % (set(back) ^ set(names) or "the same"))

    if phone:
        m.page("Controls")
        m.select(names[-1])
        before = m.state()
        if gamectl.send("pad2 on", a.port).startswith("ok"):
            time.sleep(1.0)
            now, after = groups(m.rows()), m.state()
            check("Gamepad" in now, "a gamepad is plugged in: its groups come to the open page (%s)" % ", ".join(n for n in now if n not in names))
            check(m.rows()[int(after["sel"])][1] == names[-1], "and the selection stays on %s" % names[-1])
            check(abs(float(after["sel_y"]) - float(before["sel_y"])) < 0.5 * float(after["rowh"]) or int(after["shown"]) > int(before["shown"]),
                  "at its place (%s, then %s)" % (before["sel_y"], after["sel_y"]))
            gamectl.send("pad2 off", a.port)
            time.sleep(0.5)
            check("Gamepad" in groups(m.rows()), "unplugged: they stay")
            check("Gamepad" in groups(m.page("Controls")), "also when the page is opened again in this run")
    m.send("menu close")
    print("menu_devices_live: %s" % ("FAIL (%d)" % len(check.fails) if check.fails else "ok"))
    sys.exit(1 if check.fails else 0)


if __name__ == "__main__":
    main()
