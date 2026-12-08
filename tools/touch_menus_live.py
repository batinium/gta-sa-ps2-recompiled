#!/usr/bin/env python3
"""Checks touch in the overlay menus on a running game (docs/CONTROLS.md "Touch in the menus"), over the control channel
with synthetic touches (`touch down|move|up`, SDL finger events). Start the game hidden with the control channel first:

    PS2X_HIDDEN=1 PS2X_AUDIO_SIM=1 PS2X_CONTROL=1 PS2X_CONTROL_PORT=50951 SA_DATA_DIR=<a copy of your data> ./sa <iso>
    python3 tools/touch_menus_live.py --port 50951 [--shots DIR] [--game]

Settings menu (always): a tap on a value's label changes nothing; its right / left arrow steps it once; a tap on a
switch's label changes nothing, the switch toggles it; a drag scrolls and changes nothing; a page opens with one tap;
the header's back and X work. With --game (a game is loaded, CJ on foot): the trainer's toggle / number / action rows
(second tap runs an action), a drag over a long list (nothing spawned), and the camera drag on / off (`touch look`).
Screenshots of each step go to --shots. Exits non-zero on a failure. Values are put back afterwards.
"""
import argparse
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402

PORT = 50951
SHOTS = None
FAILS = []


def send(cmd):
    return gamectl.send_ok(cmd, PORT)


def kv(reply):
    out = {}
    for m in re.finditer(r"(\w+)=([^ ]*)", reply):
        out[m.group(1)] = m.group(2)
    return out


def frames(n=4):
    time.sleep(0.05 * n)


shot = gamectl.Shots(send)  # numbered screenshots into --shots (its folder is set in main)


def check(ok, what):
    print(("ok   " if ok else "FAIL ") + what)
    if not ok:
        FAILS.append(what)


def tap(x, y, finger=0):
    send("touch down %d %.4f %.4f" % (finger, x, y))
    frames(3)
    send("touch up %d %.4f %.4f" % (finger, x, y))
    frames(4)


def drag(x, y0, y1, steps=10, finger=0, hold=4):
    send("touch down %d %.4f %.4f" % (finger, x, y0))
    frames(2)
    for i in range(1, steps + 1):
        send("touch move %d %.4f %.4f" % (finger, x, y0 + (y1 - y0) * i / steps))
        frames(1)
    frames(hold)  # held still: no fling
    send("touch up %d %.4f %.4f" % (finger, x, y1))
    frames(4)


def drag_xy(x0, y0, x1, y1, steps=12, finger=0, hold=4):
    send("touch down %d %.4f %.4f" % (finger, x0, y0))
    frames(2)
    for i in range(1, steps + 1):
        send("touch move %d %.4f %.4f" % (finger, x0 + (x1 - x0) * i / steps, y0 + (y1 - y0) * i / steps))
        frames(1)
    frames(hold)
    send("touch up %d %.4f %.4f" % (finger, x1, y1))
    frames(4)


def setting(key):
    return int(send("setting " + key).split()[1])


def menu_state():
    return kv(send("menu state"))


def scroll_top():
    """drags the list down past its start: the pixel scroll position is 0 again (row-aligned), whatever an earlier drag left"""
    st = menu_state()
    by, rowh, x = float(st["by"]), float(st["rowh"]), float(st["x0"]) + 0.3
    for _ in range(3):
        drag(x, by + rowh * 0.3, by + rowh * 4.5, steps=10)


def select_row(label_key, want_sel):
    """taps the label of row index want_sel (visible) and returns the state"""
    if int(menu_state()["top"]) > 0 or want_sel >= 0:
        scroll_top()  # rows are laid out from the pixel position; start from the top so the row maths below holds
    st = menu_state()
    top, by, rowh = int(st["top"]), float(st["by"]), float(st["rowh"])
    y = by + rowh * (want_sel - top + 0.5)
    tap(float(st["x0"]) + 0.06, y)
    return menu_state()


def page_rows():
    """the open settings page's rows: [kind, label, value, ...] in order (kind H = a heading)"""
    return [r.split("\t") for r in send("menu rows")[3:].split("\x1e") if r]


def tap_row(label):
    """Selects the settings row called `label` by a tap on its label and returns the state. The F2 pages (docs/UX_MENUS.md)
    have folds and groups, so a row's index is not a constant: the row is found by its label, the keys bring a neighbour
    row on screen (the menu then tells that row's exact place, `sel_y`), and the tap goes to the target's place one row
    above / below it (every row has the same height)."""
    rows = page_rows()
    idx = next(i for i, r in enumerate(rows) if r[1] == label)
    st = menu_state()
    rowh, by, shown = float(st["rowh"]), float(st["by"]), int(st["shown"])
    for nb in (idx - 1, idx + 1):
        if nb < 0 or nb >= len(rows) or rows[nb][0] == "H":
            continue
        for _ in range(80):
            sel = int(menu_state()["sel"])
            if sel == nb:
                break
            send("press %s 60" % ("Down" if sel < nb else "Up"))
            frames(3)
        st = menu_state()
        if st["sel"] != str(nb):
            continue
        y = float(st["sel_y"]) + (idx - nb) * rowh
        if by + rowh * 0.25 <= y <= by + rowh * (shown - 0.25):
            tap(float(st["x0"]) + 0.06, y)
            return menu_state()
    raise RuntimeError("settings row not reachable by a tap: " + label)


def settings_checks():
    keys = ["touch.opacity", "touch.scale", "touch.haptics", "touch.mode", "touch.hand", "touch.look", "touch.look_sens"]
    before = {k: setting(k) for k in keys}
    send("menu Touch controls")
    frames(6)
    st = menu_state()
    check(st.get("touch") == "1", "touch mode is on (touch.menus forced / a finger used)")
    shot("settings_touch_page")
    # the Touch group of Controls: On-screen controls, Layout, Size, Opacity, Style, Vibrate on press
    st = tap_row("Opacity")
    check(st["sel"] == str(next(i for i, r in enumerate(page_rows()) if r[1] == "Opacity")), "a tap on the Opacity label selects it (sel=%s)" % st["sel"])
    check(setting("touch.opacity") == before["touch.opacity"], "a tap on the label does not change the value")
    shot("opacity_selected")
    tap(float(st["right"]), float(st["sel_y"]))
    v = setting("touch.opacity")
    check(v == min(100, before["touch.opacity"] + 3), "the right arrow steps Opacity once (%d -> %d)" % (before["touch.opacity"], v))
    shot("opacity_right_arrow")
    tap(float(st["left"]), float(st["sel_y"]))
    check(setting("touch.opacity") == before["touch.opacity"], "the left arrow steps it back")
    # the value text between the arrows changes nothing
    tap((float(st["left"]) + float(st["right"])) / 2, float(st["sel_y"]))
    check(setting("touch.opacity") == before["touch.opacity"], "a tap on the value text changes nothing")

    st = tap_row("Vibrate on press")
    check(st["sel"] == str(next(i for i, r in enumerate(page_rows()) if r[1] == "Vibrate on press")) and setting("touch.haptics") == before["touch.haptics"], "a tap on the switch row's label only selects it")
    tap(float(st["switch"]), float(st["sel_y"]))
    check(setting("touch.haptics") == 1 - before["touch.haptics"], "a tap on the switch toggles it")
    shot("haptics_switched")
    tap(float(st["switch"]), float(st["sel_y"]))
    check(setting("touch.haptics") == before["touch.haptics"], "a second tap on the switch toggles it back")

    # a drag up over the rows scrolls them; nothing changes, the selection stays
    st = menu_state()
    sel0, top0 = st["sel"], int(st["top"])
    by, rowh, x = float(st["by"]), float(st["rowh"]), float(st["x0"]) + 0.3
    drag(x, by + rowh * 4.5, by + rowh * 1.2, steps=12)
    st = menu_state()
    check(int(st["top"]) > top0, "a drag up scrolls the list (top %d -> %s)" % (top0, st["top"]))
    check(st["sel"] == sel0, "a drag does not select (sel %s -> %s)" % (sel0, st["sel"]))
    check({k: setting(k) for k in keys} == before, "a drag changes no value")
    shot("after_drag_up")
    # a drag that starts on an arrow does not press it
    st = tap_row("Size")
    check(st.get("right", "-1") != "-1", "the Size row shows its arrows")
    if st.get("right", "-1") != "-1":
        ls = setting("touch.scale")
        drag(float(st["right"]), float(st["sel_y"]), float(st["sel_y"]) - rowh * 1.5, steps=8)
        check(setting("touch.scale") == ls, "a drag starting on an arrow does not step the value")
    drag(x, by + rowh * 1.2, by + rowh * 5.5, steps=12)
    check(int(menu_state()["top"]) < int(st["top"]) or int(st["top"]) == 0, "a drag down scrolls back")

    # header: back goes to the page list, a page opens with one tap, X closes
    st = menu_state()
    head_y, head_h = float(st["head"].split(",")[0]), float(st["head"].split(",")[1])
    tap(float(st["x0"]) + 0.03, head_y + head_h / 2)
    st = menu_state()
    check(st["page"] == "(list)", "the header's back button goes to the page list")
    shot("page_list")
    st = select_row("page", 0)
    check(st["page"] != "(list)", "a page row opens with one tap (%s)" % st["page"])
    tap(float(st["x0"]) + 0.03, head_y + head_h / 2)
    st = menu_state()
    tap_close(head_y + head_h / 2)
    check(menu_state()["open"] == "0", "the header's X closes the menu")
    for k, v in before.items():
        if setting(k) != v:
            send("setting %s %d" % (k, v))


def tap_close(fallback_y):
    """taps the X where the menu says it drew it (`menu state` xclose=x,y); else the old header-end guess"""
    st = kv(send("menu state"))
    xc = st.get("xclose")
    if xc:
        tap(*[float(v) for v in xc.split(",")])
    else:
        tap(float(st["x0"]) + float(st["w"]) - 0.035, fallback_y)


def trainer_info():
    """`trainer menu`: geometry, the selected row and the visible rows' labels"""
    r = send("trainer menu")
    head, _, vis = r.partition(" |rows|")
    m = re.search(r" row=(.*?)\|", head)
    st = kv(head[:m.start()] if m else head)
    st["row"] = m.group(1) if m else ""
    st["rows"] = vis.split("|")[:-1] if vis else []
    st["stack"] = [x[0] for x in re.findall(r"/([^:/]+):(\d+)", head)]
    return st


def trainer_y(st, i):
    return float(st["by"]) + float(st["rowh"]) * (i - int(st["top"]) + 0.5)


def trainer_find(label):
    """scrolls (by drag) until the row is visible; returns (info, index) without tapping it"""
    for _ in range(12):
        st = trainer_info()
        if label in st["rows"]:
            return st, int(st["top"]) + st["rows"].index(label)
        x = float(st["x0"]) + 0.15
        drag(x, trainer_y(st, int(st["top"]) + int(st["shown"]) - 1), trainer_y(st, int(st["top"])), steps=8)
    raise RuntimeError("trainer row not found: " + label)


def trainer_tap_label(label):
    st, i = trainer_find(label)
    tap(float(st["x0"]) + 0.05, trainer_y(st, i))
    return trainer_info()


def trainer_header(st, which):
    head_y, head_h = float(st["head"].split(",")[0]), float(st["head"].split(",")[1])
    if which != "back":
        tap_close(head_y + head_h / 2)
        return
    tap(float(st["x0"]) + 0.03, head_y + head_h / 2)


def status():
    return kv(send("trainer status"))


def trainer_checks():
    send("trainer god 0")  # the health checks need a hurt, mortal player
    send("trainer open")
    frames(8)
    st = trainer_info()
    check(st.get("touch") == "1", "trainer: touch mode")
    shot("trainer_root")
    if st.get("unified") == "1":  # the unified menu opens on a tab, there is no page list
        send("trainer open player")
        frames(8)
        st = trainer_info()
        check(st["stack"][-1:] == ["Player"], "trainer: the Player tab is open (%s)" % st["stack"])
    else:
        st = trainer_tap_label("Player")
        check(st["stack"][-1:] == ["Player"], "trainer: a page row opens with one tap (%s)" % st["stack"])
    shot("trainer_player")

    # a switch row: the label selects, the switch toggles
    st = trainer_tap_label("God mode")
    on0 = st.get("on")
    st = trainer_tap_label("God mode")
    check(st["row"] == "God mode" and st.get("on") == on0, "trainer: taps on a switch row's label do not toggle it")
    tap(float(st["switch"]), float(st["sel_y"]))
    check(trainer_info().get("on") != on0, "trainer: the switch toggles it")
    shot("trainer_god_switched")
    tap(float(st["switch"]), float(st["sel_y"]))
    check(trainer_info().get("on") == on0, "trainer: the switch toggles it back")

    # a number with an apply step: the arrows change the field, the label applies nothing
    send("trainer health 40")
    frames(10)
    st = trainer_tap_label("Health")
    v0 = st.get("value")
    hp0 = float(status()["hp"])
    check(st["row"] == "Health" and hp0 < 60, "trainer: the Health label selects it, health is not set (hp %.0f)" % hp0)
    tap(float(st["right"]), float(st["sel_y"]))
    v1 = trainer_info().get("value")
    check(v0 is not None and v1 == str(int(v0) + 10), "trainer: the right arrow steps the number (%s -> %s)" % (v0, v1))
    check(float(status()["hp"]) == hp0, "trainer: the arrow does not apply it")
    tap(float(st["left"]), float(st["sel_y"]))
    check(trainer_info().get("value") == v0, "trainer: the left arrow steps it back")

    # an action: the first tap selects (Go appears), the second runs it
    st = trainer_tap_label("Refill health and armour")
    frames(6)
    hp = float(status()["hp"])
    check(st["row"] == "Refill health and armour" and hp < 60, "trainer: the first tap on an action only selects it (hp %.0f)" % hp)
    check(st.get("go", "-1") != "-1", "trainer: the selected action shows Go")
    shot("trainer_refill_selected")
    st = trainer_tap_label("Refill health and armour")
    frames(10)
    hp2 = float(status()["hp"])
    check(hp2 >= 99, "trainer: the second tap runs it (hp %.0f -> %.0f)" % (hp, hp2))

    # back, then a long list: a drag scrolls, nothing teleports
    if st.get("unified") == "1":
        send("trainer open teleport")
        frames(8)
    else:
        trainer_header(st, "back")
        st = trainer_info()
        check(st["stack"] == ["Main"], "trainer: the header's back button (%s)" % st["stack"])
        trainer_tap_label("Teleport")
    st = trainer_tap_label("All places")
    check(st["stack"][-1:] == ["Places"], "trainer: All places opens (%s)" % st["stack"])
    pos0 = status()["pos"]
    st = trainer_info()
    top0, sel0 = int(st["top"]), st["sel"]
    x = float(st["x0"]) + 0.15
    drag(x, trainer_y(st, top0 + int(st["shown"]) - 1), trainer_y(st, top0), steps=14)
    st = trainer_info()
    shot("trainer_list_dragged")
    check(int(st["top"]) > top0, "trainer: a drag scrolls a long list (top %d -> %s)" % (top0, st["top"]))
    check(st["sel"] == sel0, "trainer: a drag does not select (sel %s -> %s)" % (sel0, st["sel"]))
    frames(10)
    check(status()["pos"] == pos0, "trainer: a drag over the places teleports nowhere")
    trainer_header(st, "close")
    check(trainer_info().get("open") == "0", "trainer: the header's X closes it")


def rail_checks():
    """unified menu: a drag on the tab list scrolls it and never taps a tab; a drag on the category chips changes no category"""
    send("trainer open vehicle")
    frames(10)
    send("trainer tab rail")  # `open TAB` enters the page, and a medium window then hides the rail: give the rail the focus back
    frames(10)
    st = trainer_info()
    if st.get("unified") != "1" or st.get("rail", "0").split(",")[0] != "1":
        # a window too narrow for the rail beside the page (a medium layout hides it once a page has the focus): nothing to
        # check, but the menu must not stay open under the checks that follow (a drag would scroll it, not turn the camera)
        print("skip rail checks (no unified rail: a narrow window shows the page or the rail, not both)")
        send("trainer close")
        frames(8)
        return
    x = float(st["rail"].split(",")[1]) + 0.1
    first0, tab0 = st["railfirst"], st["tab"]
    ys = (0.75, 0.25)
    drag_xy(x, ys[0], x, ys[1])
    st = trainer_info()
    moved = st["railfirst"] != first0
    fits = "railtabs" in st and int(st.get("railshown", 0)) >= int(st["railtabs"])  # every tab is in view: nothing to scroll
    if fits:
        print("skip rail scroll: all %s tabs fit in the window (a taller window than the tab list)" % st["railtabs"])
    else:
        check(moved or int(first0) > 0, "rail: a drag up scrolls the tab list (first %s -> %s, in view %s of %s)"
              % (first0, st["railfirst"], st.get("railshown", "?"), st.get("railtabs", "?")))
    check(st["tab"] == tab0, "rail: a drag does not change the tab (%s -> %s)" % (tab0, st["tab"]))
    drag_xy(x, ys[1], x, ys[0])
    check(trainer_info()["tab"] == tab0, "rail: a drag down does not change the tab")
    # the chip bar: a sideways drag scrolls the chips, the category (and so the list) stays
    send("trainer goto /Vehicle/Spawn a vehicle")
    frames(10)
    stable_since, last = time.time(), None
    for _ in range(60):  # wait until the list has not changed for ~1 s (right after boot it still settles)
        cur = send("trainer rows")
        if cur != last:
            last, stable_since = cur, time.time()
        elif time.time() - stable_since >= 1.0:
            break
        time.sleep(0.15)
    s0 = trainer_info()
    cx0, cw = float(s0["x0"]), float(s0["w"])  # the chip bar is the page's own strip under its header
    cy = (float(s0["head"].split(",")[0]) + float(s0["head"].split(",")[1]) + float(s0["by"])) / 2
    drag_xy(cx0 + cw * 0.9, cy, cx0 + cw * 0.4, cy)
    s1 = trainer_info()
    check(s1["stack"] == s0["stack"] and s1["row"] == s0["row"], "chips: a sideways drag changes no category")
    if s1["stack"] != s0["stack"] or s1["row"] != s0["row"]:
        print("   %s/%s -> %s/%s" % (s0["stack"], s0["row"], s1["stack"], s1["row"]))
    send("trainer close")


def overlay_checks():
    """Mod Bay and CLEO list opened from the trainer's Misc page by touch, closed by their X"""
    if trainer_info().get("unified") == "1" or kv(send("trainer menu")).get("unified") == "1":
        print("skip overlays: with the unified menu Mods and CLEO are tabs (tools/unified_menu_live.py)")
        return
    send("touch on")
    for label in ("Mod Bay (mods)", "CLEO scripts"):  # touch: no key names in the labels
        send("trainer open")
        frames(8)
        if trainer_info()["stack"] != ["Main"]:
            trainer_header(trainer_info(), "back")
        trainer_tap_label("Misc / Debug")
        st, i = trainer_find(label)
        if label.startswith("CLEO") and label not in st["rows"]:
            continue
        trainer_tap_label(label)  # selects
        check(kv(send("touch")).get("context") == "panel", label + ": the first tap does not open it yet")
        trainer_tap_label(label)  # runs
        frames(10)
        check(trainer_info().get("open") == "0" and kv(send("touch")).get("context") == "panel",
              label + ": the second tap opens it (touch context %s)" % kv(send("touch")).get("context"))
        shot(label.split()[0].lower() + "_open")
        # its X: where the menus say their last close button was drawn ("menu state" xclose=), else the right end of
        # its header (Mod Bay: centred panel; CLEO: left panel)
        xc = kv(send("menu state")).get("xclose")
        if xc:
            tap(*[float(v) for v in xc.split(",")])
        elif label.startswith("Mod"):
            send("touch down 0 0.9450 0.1340")
            frames(3)
            send("touch up 0 0.9450 0.1340")
        else:
            for x in (0.50, 0.55, 0.60, 0.40, 0.45):  # its width depends on the screen: try along the header
                if kv(send("touch")).get("context") != "panel":
                    break
                tap(x, 0.11)
        frames(8)
        check(kv(send("touch")).get("context") != "panel", label + ": its X closes it")
    send("touch auto")


def look_checks():
    def yaw():
        r = send("mlook")
        m = re.search(r" a=(-?\d+)", r)  # the camera's heading (x1000)
        return int(m.group(1)) if m else None
    send("touch on")
    frames(10)
    for on in (1, 0):
        send("touch look " + ("on" if on else "off"))
        frames(4)
        y0 = yaw()
        send("touch down 3 0.70 0.40")
        frames(2)
        for i in range(1, 11):
            send("touch move 3 %.3f 0.40" % (0.70 + 0.02 * i))
            frames(1)
        send("touch up 3 0.90 0.40")
        frames(10)
        y1 = yaw()
        moved = y0 is not None and y1 is not None and y1 != y0
        check(moved == bool(on), "camera drag with look %s: yaw %s -> %s" % ("on" if on else "off", y0, y1))
    send("touch look on")
    # a menu open: a drag scrolls it, the camera stays
    send("trainer open")
    frames(8)
    y0 = yaw()
    send("touch down 3 0.70 0.40")
    for i in range(1, 11):
        send("touch move 3 %.3f 0.40" % (0.70 + 0.02 * i))
        frames(1)
    send("touch up 3 0.90 0.40")
    frames(10)
    check(yaw() == y0, "no camera drag while the trainer is open")
    send("trainer close")
    send("touch auto")


def main():
    global PORT, SHOTS
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", type=int, default=int(os.environ.get("PS2X_CONTROL_PORT", "50951")))
    ap.add_argument("--shots", help="folder for a screenshot of each step")
    ap.add_argument("--game", action="store_true", help="a game is loaded: also the trainer and the camera drag")
    a = ap.parse_args()
    PORT = a.port
    if a.shots:
        SHOTS = os.path.abspath(a.shots)
        os.makedirs(SHOTS, exist_ok=True)
        shot.folder = SHOTS
    forced = setting("touch.menus")
    send("setting touch.menus 1")
    try:
        settings_checks()
        if a.game:
            trainer_checks()
            rail_checks()
            overlay_checks()
            look_checks()
    finally:
        send("setting touch.menus %d" % forced)
        send("menu close")
    print("touch menus: %d failure(s)" % len(FAILS))
    sys.exit(1 if FAILS else 0)


if __name__ == "__main__":
    main()
