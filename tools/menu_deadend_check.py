#!/usr/bin/env python3
"""Dead-end audit of the menus on a running hidden game (docs/UX_MENUS.md "No dead ends", docs/CONTROLS.md "Leaving a screen").
Start the game hidden with the control channel first (a save that loads at start; a scratch copy of the data):

    PS2X_HIDDEN=1 PS2X_AUDIO_SIM=1 PS2X_CONTROL=1 PS2X_CONTROL_PORT=50953 SA_DATA_DIR=<a copy of your data> ./sa <iso>
    python3 tools/menu_deadend_check.py --port 50953 [--only hub,f2,pad,chord,tools,controls] [--quick]

Walks every page of the F5 hub (every tab, then every sub page the rows open, like tools/ui_audit.py) and every page of F2 and checks, for
each one, the rules of docs/UX_MENUS.md:
  1. it has a row for the cursor to stand on (F5: any row, an info row too; F2: any row but a heading);
  2. keyboard: Backspace / Escape one level at a time reach the tab list and close (at most depth + 2 presses);
  3. pad: the pad's Circle (`padnav press back`) does the same, and Start (`padnav press close`) closes from any level;
  4. touch: the header's X (`overlay state` xclose=, a synthetic tap) closes the menu.
Also the pad map itself (`--only pad`: shoulders switch the tab / the page, Select goes to the tab list, the stick and the
D-pad move, Circle backs out), the pad chord (`--only chord`: Select then Start opens the menu, a tap does not, Start alone does not)
and the Tools tab (`--only tools`: every row is there, a tool row fires its tool exactly once, the choices step), and the F5 Controls page
(`--only controls`: the views, a rebind and a pad remap through the registry, every pad act, the ways out).
Exits non-zero on a dead end or a failed check; each finding names the page and the way out that failed.
"""
import argparse
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402

PORT = 50953
RS = "\x1e"
QUICK = False
check = gamectl.Checks()
FAILS = check.fails
MAX_PAGES = 150


def send(cmd):
    return gamectl.send_ok(cmd, PORT)


def frames(n=4):
    time.sleep(0.05 * n)


def fields(reply):
    return dict(re.findall(r"(\w+)=([^ ]*)", reply))


def hub():
    return fields(send("trainer menu"))


def records(reply):
    parts = reply.split(RS)
    return [p.split("\t") for p in parts[1:] if p]


def tap(fx, fy):
    send("touch down 0 %.4f %.4f" % (fx, fy))
    frames(3)
    send("touch up 0 %.4f %.4f" % (fx, fy))
    frames(6)


def x_pos():
    last = None
    for _ in range(10):
        m = re.search(r"xclose=([\d.]+),([\d.]+)", send("overlay state"))
        now = (float(m.group(1)), float(m.group(2))) if m else None
        if now is not None and now == last:
            return now
        last = now
        frames(3)
    return last


def hub_open():
    return hub().get("open") == "1"


def tab_ids():
    send("trainer open")
    frames(8)
    send("trainer tab player")
    frames(8)
    tabs = []
    for _ in range(40):
        tab = hub().get("tab", "")
        if not tab or tab in tabs:
            break
        tabs.append(tab)
        send("trainer tab next")
        frames(8)
    return tabs


def goto(tab, path):
    send("trainer open " + tab)
    frames(8)
    send("trainer tab content")
    frames(4)
    send("trainer goto " + path)
    frames(10)


def exit_by(way, depth, where):
    """From the current page: leave by `way` (keyboard / pad / start / touch); the menu is closed in the end."""
    if way == "keyboard":
        for i in range(depth + 2):
            if not hub_open():
                break
            send("press Backspace 60")
            frames(5)
    elif way == "pad":
        for i in range(depth + 2):
            if not hub_open():
                break
            send("padnav press back")
            frames(6)
    elif way == "start":
        send("padnav press close")
        frames(8)
    elif way == "touch":
        pos = x_pos()
        if pos is None:
            check(False, "%s: no close button (touch)" % where)
            send("trainer close")
            frames(4)
            return
        if depth > 1:
            # a sub page: the header has Back at its left and the X: the X closes the whole menu
            pass
        tap(*pos)
    ok = not hub_open()
    check(ok, "%s: %s exit closes the menu" % (where, way))
    if not ok:
        send("trainer close")
        frames(4)


def walk_hub():
    visited = set()
    queue = [(t, "/", 1) for t in tab_ids()]
    n_pages = 0
    while queue and n_pages < MAX_PAGES:
        tab, path, want = queue.pop(0)
        goto(tab, path)
        send("trainer rows")
        frames(4)
        reply = send("trainer rows")
        head = reply.split(RS)[0].split(" ", 2)
        depth = int(head[1]) if len(head) > 1 and head[1].isdigit() else -1
        title = head[2] if len(head) > 2 else "?"
        if not hub_open():  # a row opened another menu (All settings): not a hub page
            send("menu close")
            frames(4)
            continue
        if depth != want or (tab, title) in visited:
            continue
        visited.add((tab, title))
        n_pages += 1
        recs = records(reply)
        where = "hub/%s/%s" % (tab, path.strip("/") or "tab page")
        # the F5 menu's cursor stands on any row, an info row too (it scrolls a read-only list and shows the row's help): a page needs one
        check(bool(recs), "%s: has a row for the cursor (%d rows)" % (where, len(recs)))
        for r in recs:
            if r[0] == "S":
                queue.append((tab, (path.rstrip("/") + "/" + r[1]) if path != "/" else r[1], depth + 1))
        ways = ("keyboard", "pad", "start", "touch") if not QUICK or depth <= 1 else (("keyboard", "pad", "start", "touch")[n_pages % 4],)
        for i, way in enumerate(ways):
            if i:
                goto(tab, path)
            exit_by(way, depth, where)
    print("hub: %d pages walked" % n_pages, flush=True)
    return n_pages


def walk_f2():
    send("menu close")
    frames(6)
    send("menu Pages")
    frames(8)
    pages = [r[1] for r in records(send("menu rows")) if r[0] == "P"]
    for page in pages:
        for way in ("keyboard", "pad", "start", "touch"):
            if QUICK and way == "touch" and pages.index(page) % 3:
                continue
            send("menu close")
            frames(6)
            send("menu expand " + page)
            frames(10)
            rows = records(send("menu rows"))
            if way == "keyboard":
                check(any(r[0] != "H" for r in rows), "f2/%s: has a selectable row" % page)
            for _ in range(5):
                if "open=1" not in send("menu state"):
                    break
                if way == "keyboard":
                    send("press Backspace 60")
                elif way == "pad":
                    send("padnav press back")
                elif way == "start":
                    send("padnav press close")
                elif way == "touch":
                    pos = x_pos()
                    if pos is None:
                        check(False, "f2/%s: no close button (touch)" % page)
                        break
                    tap(*pos)
                frames(8)
                if way in ("start", "touch"):
                    break
            ok = "open=0" in send("menu state")
            check(ok, "f2/%s: %s exit closes the menu" % (page, way))
            if not ok:
                send("menu close")
                frames(6)
    print("f2: %d pages walked" % len(pages), flush=True)


def pad_map():
    """The shared pad map in the F5 hub and F2 (padnav press <act>)."""
    send("trainer open player")
    frames(10)
    t0 = hub().get("tab")
    send("padnav press tabnext")
    frames(10)
    t1 = hub().get("tab")
    check(t1 != t0 and t1 == "vehicle", "pad R1 (tabnext): the next tab (%s -> %s)" % (t0, t1))
    check(hub().get("focus") == "page", "pad R1 from a page: the new tab's page has the focus")
    send("padnav press tabprev")
    frames(10)
    check(hub().get("tab") == t0, "pad L1 (tabprev): back to %s (%s)" % (t0, hub().get("tab")))
    send("padnav press home")
    frames(10)
    check(hub().get("focus") == "rail", "pad Select (home): the tab list")
    send("padnav press tabnext")
    frames(10)
    check(hub().get("focus") == "rail" and hub().get("tab") == "vehicle", "pad R1 on the tab list moves the tab and keeps the list")
    send("padnav press accept")
    frames(10)
    check(hub().get("focus") == "page", "pad Cross enters the page")
    row0 = hub().get("row", "")
    send("padnav press down")
    frames(10)
    check(hub().get("row", "") != row0 or hub().get("sel", "") != "", "pad D-pad down moves the cursor")
    send("padnav press back")
    frames(10)
    check(hub().get("focus") == "rail", "pad Circle from a first page: the tab list")
    send("padnav press back")
    frames(10)
    check(not hub_open(), "pad Circle on the tab list closes")
    # the shoulders on F2: the next page
    send("menu close")
    frames(6)
    send("menu expand Display")
    frames(10)
    p0 = fields(send("menu state")).get("page", "")
    send("padnav press tabnext")
    frames(10)
    p1 = fields(send("menu state")).get("page", "")
    check(p0 and p1 and p1 != p0, "F2: pad R1 opens the next page (%s -> %s)" % (p0, p1))
    send("padnav press tabprev")
    frames(10)
    check(fields(send("menu state")).get("page", "") == p0, "F2: pad L1 goes back to %s" % p0)
    send("padnav press home")
    frames(10)
    check(fields(send("menu state")).get("page", "") == "(list)", "F2: pad Select goes to the page list")
    send("padnav press close")
    frames(8)
    check("open=0" in send("menu state"), "F2: pad Start closes")
    st = send("padnav state")
    check(st.startswith("ok enabled=1"), "padnav state: %s" % st)


def pad_chord():
    """Hold Select, then press Start: the F5 menu opens; a short Select does not; Start alone does not (padchord hold <report bits>)."""
    send("trainer close")
    send("menu close")
    frames(8)
    base = send("padchord")
    check(base.startswith("ok mode=1"), "padchord is on by default (%s)" % base)
    send("padchord hold 8")  # Start alone: the game's own pause
    frames(14)
    send("padchord none")
    frames(14)
    check(not hub_open(), "Start alone does not open the menu")
    check("menu=1" in send("ctx"), "Start alone reaches the game (its pause menu opens)")
    send("padchord hold 8")  # resume
    frames(14)
    send("padchord none")
    frames(14)
    check("menu=0" in send("ctx"), "Start again resumes the game (%s)" % send("ctx"))
    send("padchord hold 1")  # Select
    frames(6)
    send("padchord none")
    frames(10)
    check(not hub_open(), "a Select tap does not open the menu")
    send("padchord hold 1")
    frames(16)
    send("padchord hold 9")  # Select + Start
    frames(14)
    send("padchord none")
    frames(14)
    check(hub_open(), "Select, then Start opens the F5 menu")
    check(hub().get("focus") == "rail", "the pad chord opens it on the tab list")
    check("bychord=1" in send("padchord"), "the menu opened by the chord owns the pad")
    send("padnav press close")
    frames(10)
    check(not hub_open() and "bychord=0" in send("padchord"), "Start closes it and gives the pad back")
    # Select + R3 = capture now
    before = send("toolkeys")
    send("padchord hold 1")
    frames(14)
    send("padchord hold 5")  # Select + R3
    frames(14)
    send("padchord none")
    frames(14)
    fired = int(re.search(r"bugshot=\S*/(\d+)", send("toolkeys")).group(1))
    was = int(re.search(r"bugshot=\S*/(\d+)", before).group(1))
    check(fired == was + 1, "Select + R3 takes Capture now once (%d -> %d)" % (was, fired))
    send("setting controls.pad_menu_chord 0")
    frames(6)
    send("padchord hold 1")
    frames(16)
    send("padchord hold 9")
    frames(14)
    send("padchord none")
    frames(10)
    check(not hub_open(), "the chord does nothing when switched off")
    send("setting controls.pad_menu_chord 1")


def tools_tab():
    send("trainer open tools")
    frames(12)
    check(hub().get("tab") == "tools", "the Tools tab opens (%s)" % hub().get("tab"))
    send("trainer tab content")
    frames(6)
    send("trainer rows")
    frames(4)
    recs = records(send("trainer rows"))
    labels = [r[1] for r in recs]
    for want in ("Report a problem", "Capture now", "Screenshot", "Debug overlay", "Performance log", "Tool keys", "Tool keys chord",
                 "Pad menu chord", "Keys"):
        check(want in labels, "Tools page row: %s" % want)
    check(any(l in ("Record video", "Stop recording") for l in labels), "Tools page row: Record video")
    # a tool row fires its tool once: select it by going down, Enter
    before = send("toolkeys")

    def count(text, tool):
        return int(re.search(tool + r"=\S*/(\d+)", text).group(1))

    send("press Down 60")  # row 0 is Report a problem, row 1 Capture now
    frames(8)
    send("press Enter 60")
    frames(10)
    after = send("toolkeys")
    check(count(after, "bugshot") == count(before, "bugshot") + 1, "Capture now takes the bug capture once (%s)" % after)
    send("trainer open tools")
    frames(8)
    send("trainer tab content")
    frames(4)
    send("trainer goto /")  # the cursor back on the first row
    frames(8)
    for _ in range(4):  # Report, Capture now, Screenshot, Record video, Debug overlay
        send("press Down 60")
        frames(6)
    send("press Enter 60")
    frames(10)
    check(count(send("toolkeys"), "debug") == count(after, "debug") + 1, "Debug overlay takes the overlay once")
    send("trainer close")
    frames(6)
    # the shown key follows the mode
    send("setting controls.tool_keys 2")
    frames(6)
    st = send("toolkeys")
    check("bugshot=F9/" in st, "Plain mode: the row shows F9 (%s)" % st)
    send("setting controls.tool_keys 1")
    frames(6)
    check("bugshot=Ctrl+Shift+F9/" in send("toolkeys"), "Chord mode: the row shows Ctrl+Shift+F9")


def controls_page():
    """The F5 Controls page (docs/UX_MENUS.md "Controls page"): the F5 row, the four views, a key rebind and a pad remap through the same
    settings as F2, every pad act, and the ways out (Esc / Circle cancel a wait before they close; Start closes)."""
    send("trainer open settings")
    frames(12)
    send("trainer tab content")
    frames(6)
    send("trainer rows")
    frames(4)
    labels = [r[1] for r in records(send("trainer rows"))]
    check("Controls (keys, mouse, pad)" in labels, "F5 > Settings has the Controls row (%s)" % labels)
    send("trainer close")
    frames(6)
    send("keymap open")
    frames(10)
    st = fields(send("keymap state"))
    check(st.get("open") == "1" and st.get("remap") == "1", "the Controls page opens with the rebinding on (%s)" % st)
    for view in ("picture", "list", "actions", "pad"):
        send("keymap view " + view)
        frames(8)
        got = fields(send("keymap state")).get("view")
        check(got == view or (view == "picture" and got == "list"), "view %s (%s)" % (view, got))
    # Actions: pick a row, Enter waits for a key, the next key binds it (F2's rule), Delete clears, Esc cancels the wait
    send("keymap select controls.k_crouch")
    frames(8)
    old = send("setting controls.k_crouch")
    check(fields(send("keymap state")).get("view") == "actions", "select <setting> opens Actions")
    send("press Return 80")
    frames(14)
    check(fields(send("keymap state")).get("cap") == "controls.k_crouch", "Enter waits for a key")
    send("press Escape 60")
    frames(10)
    st = fields(send("keymap state"))
    check(st.get("cap") == "-" and st.get("open") == "1", "Esc cancels the wait and the page stays (%s)" % st)
    send("press Return 80")
    frames(14)
    send("press U 80")
    frames(10)
    check(fields(send("keymap state")).get("cap") == "-", "the awaited key binds")
    check(send("keymap key U").startswith("ok U;game"), "the key U now crouches (%s)" % send("keymap key U"))
    send("padnav press more")  # Triangle; the Delete key is the same act (the control channel has no name for it)
    frames(10)
    check(send("setting controls.k_crouch") == "ok 0", "Triangle / Delete clears the optional binding (%s)" % send("setting controls.k_crouch"))
    # the same rule as F2: a bind from the control channel
    check(send("keymap bind controls.k_crouch C").startswith("ok"), "keymap bind goes through ui::rebindSetting")
    # Controller: Right on a pad row steps it, Triangle (more) puts it back
    send("keymap select controls.padmap_cross")
    frames(8)
    check(fields(send("keymap state")).get("view") == "pad", "select <padmap> opens Controller")
    send("padnav press right")
    frames(8)
    check(send("setting controls.padmap_cross") == "ok 1", "the pad act Right steps the remap (%s)" % send("setting controls.padmap_cross"))
    send("padnav press more")
    frames(8)
    check(send("setting controls.padmap_cross") == "ok 0", "the pad act More restores Default")
    # the picture: a free key is picked, Circle cancels the pick, the pick names the key
    send("keymap view picture")
    send("keymap select Q")
    frames(8)
    send("padnav press accept")
    frames(10)
    st = fields(send("keymap state"))
    check(st.get("pick") not in (None, "-") or st.get("cap") not in (None, "-"), "Enter on a key picks or waits (%s)" % st)
    send("padnav press back")
    frames(10)
    st = fields(send("keymap state"))
    check(st.get("open") == "1" and st.get("pick") == "-" and st.get("cap") == "-", "Circle cancels the pick, the page stays (%s)" % st)
    for acts in ("alt", "tabnext", "tabprev", "pagenext", "pageprev", "home", "up", "down", "left", "right"):
        send("padnav press " + acts)
        frames(6)
    check(fields(send("keymap state")).get("open") == "1", "no pad act closes the page by accident")
    send("padnav press back")
    frames(10)
    check(fields(send("keymap state")).get("open") != "1", "Circle closes the page from the top")
    send("keymap open")
    frames(8)
    send("padnav press close")
    frames(10)
    check(fields(send("keymap state")).get("open") != "1", "Start closes the page")
    send("trainer close")


def main():
    global PORT, QUICK
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", type=int, default=PORT)
    ap.add_argument("--only", default="tools,pad,chord,hub,f2,controls")
    ap.add_argument("--quick", action="store_true", help="touch / start exits on every other page, one way per deep page")
    a = ap.parse_args()
    PORT, QUICK = a.port, a.quick
    only = a.only.split(",")
    send("touch on")
    frames(6)
    tap(0.5, 0.97)  # a first touch on nothing: the menus take their touch size now
    for name, fn in (("tools", tools_tab), ("pad", pad_map), ("chord", pad_chord), ("hub", walk_hub), ("f2", walk_f2), ("controls", controls_page)):
        if name in only:
            print("== " + name, flush=True)
            fn()
    send("trainer close")
    send("menu close")
    print("FAILED: %d" % len(FAILS) if FAILS else "no dead ends")
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
