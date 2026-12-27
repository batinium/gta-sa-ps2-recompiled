# In-game menus: layout and keys (F2 settings, F5 trainer)

Design note for the menu UX round of 2026-11-29 (playtest feedback on the trainer, the tuning garage and the settings menu,
desktop and phone). It records what the menus looked like before, what they look like now, which keys open what, and what
can be switched back. The code: `src/ui/menu_fit.h` (sizes, widths, placement: plain C++, tested by
`python3 tools/menu_fit_check.py`), `src/ui/unified_menu_draw.cpp` (rail and page plan), `src/ui/tab_menu.cpp` (the trainer's
window; its pages are the game's: `src/game/sa_trainer_menu.inc`), `src/ui/settings_menu.cpp` (F2).

## 1. Before (audit of the code at d8ce7d6b)

All sizes are in body text sizes (`fs`, docs/SETTINGS.md "Menu size"); `fs` comes from the screen times Menu size (`ui.scale`).

| Part | Width | Rows | Other |
|---|---|---|---|
| Trainer page (F5) | fixed 24 fs (touch 27 fs), at most 95 % of the safe area | 1.9 fs (touch: the 44 pt target) | header 2.9 fs, footer 1.9 fs, padding 0.8 fs |
| Trainer rail (tab list) | 11 fs (touch 12.5 fs) | 1.75 fs | hidden inside a page (`SA_MENU_COMPACT`) |
| Trainer ABOUT panel | 17 fs, right of the page | - | the highlighted row's title, value, help text and the key hints |
| Trainer help line | page width | 2-5 lines | only where ABOUT is not shown |
| Settings menu (F2) | fixed 30 fs (touch 32 fs) | 1.9 fs | help line 2-5 lines, raised to the page's longest help (up to 34 % of the screen) |
| F2 / trainer help card (`ui.help_panel`, on) | 13-21 fs, right of the menu or below it | - | the highlighted row's name and help again |

Measured in a hidden run at 1280x720 (body size 17 px): the trainer page 408 px (32 % of the width) at 2.5 %, ABOUT 290 px
(23 %) at 35 %: together they end at 58 % of the width. On a 390x844 phone held upright (touch, 163 points per inch) the
page took 95 % of the width over the whole picture (the car in the tuning garage was under it).

What the playtest found:

1. **The same help three times.** ABOUT (trainer) and the help card (F2) repeat the help line under the rows, and ABOUT
   repeats the footer's key hints.
2. **Too wide.** The tuning garage's rows are short ("Spoiler  Stock") but the page keeps 24 fs, and page + ABOUT come to
   2.5 % + 24 + 0.5 + 17 fs: past the middle of a 16:9 window, over the car being tuned.
3. **Three keys for one menu.** F5, F6 (Mods tab) and F7 (CLEO tab) opened the same window; F6 and F7 were one more thing to
   learn and two slots taken (now free).
4. **Phones.** The trainer on a phone held upright is a column at the left that covers the picture; tuning a car on a
   6-inch screen means a narrow list over the car.

## 2. After

### Help: one place

- One help text, the line under the rows (two lines at most, whole sentences; the rest is cut at a sentence end).
- The ABOUT panel and the F2 help card are the same setting now, **General > Interface > Help panel** (`ui.help_panel`,
  `SA_UI_HELP_PANEL`), and it is **off** by default. On = the old look: ABOUT beside the trainer, the card beside F2.
- Key hints live in the footer only.

### Width, rows, padding: Menu layout

**General > Interface > Menu row height** (`ui.menu_fit`, `SA_MENU_FIT`):

| Value | Width | Rows | Padding, header, footer | Help line |
|---|---|---|---|---|
| Compact (2, default) | the page's widest row and its header, between 15 fs and 24 fs (touch 18-27 fs) | 1.45 fs | 0.55 / 2.3 / 1.5 fs | 2 lines |
| Roomy (1) | as Compact | 1.9 fs | 0.8 / 2.9 / 1.9 fs | 2 lines |

A mod name, key name or profile name too long for its row wraps and the row grows; it is never cut.

The width is measured per page (labels, values, arrows, switches, Go buttons at the size they are drawn) and only grows
while you stay on a page (a number that gets longer does not make the panel jump back and forth). On touch the row height
stays the 44 pt target in every layout. F2 takes the same rows, padding and help line, and (since the second round, below)
its width fits its page too: the widest row of the page (label on one line, value column, arrows / switch / key boxes) and its
header, between 18 and 30 fs (touch 20-32 fs), kept while the page stays open. The value column may take half of a fitted page
(a third before) so long values ("soft, the PS2's look") are not cut. `SA_F2_FIT=0` keeps the fixed 30 fs.

Since the ui_audit round (2026-11-29, `SA_MENU_FIT_FULL`, default on) the fitted width also holds what is around the rows,
measured as it is drawn: the section headings (small capitals with letter spacing; they were measured as plain text, and a
heading that did not fit would lose its last letters without a trace), the breadcrumb's page name with the page's live note,
and the footer's hints on one line beside the row counter (the fitted page dropped "drag: scroll" on the phone held sideways
and "Backspace back" on the desktop, with no trace in ui_audit). Hints still too long for one line (the full-width sheet of an
upright phone) step down to 80 % like the breadcrumb before the last one is left out; a heading past the 30 fs cap ends in
"...". Both a cut heading and a left-out hint are noted for `ui clipped` / ui_audit. The trainer's fitted page (F5) measures
its footer the same way (the desktop tuning garage with its chips lost "Backspace back"). `SA_MENU_FIT_FULL=0`: the rows and title
only, as UX2 shipped it.

### Short screens: the rows first, help a tap away (phone layout, 2026-11-29)

`SA_MENU_ROWS_FIRST` (default on; `=0` the old rule): F2's height is shared out rows first (`menufit::stackRows`, tested in
tests/menu_fit).

- The help block grows to the page's longest help (at most 34 % of the screen) only while about **5 rows** still fit; on a
  short screen (a phone held sideways, 390 pt tall) it gives its lines back to the rows, down to **one line**. Before, the
  sideways phone showed 2-3 rows under a mostly empty help block.
- The panel **stays on the screen at every Menu size**: header and footer are always visible and the rows scroll between
  them (as many as fit, at least one). Before, "at least 3 rows" pushed the footer under the bottom edge at 150 % sideways.
- The upright bottom sheet's three help lines are measured with the font (the old estimate was 0.6 px short, so a help of
  exactly three lines ended in "...").
- **A help that does not fit its block** shows what fits (whole sentences) and a **more** tag (`Tab: more` on a keyboard);
  a tap / click on the help block, Tab or Triangle opens the **help card** over the rows: the row's name, its whole help
  (a drag / the wheel scrolls it when even the card is too short) and how to close it (a tap, Tab, Back). Moving to another
  row or page closes it. So no help is out of reach with the help panel (`ui.help_panel`) off. A cut help with "more" is
  not reported by `ui clipped` (it is reachable); `menu state` shows `helpcut=`, `helpcard=` and the block's place
  (`helpwell=`).
- **F5 too (2026-11-29, the same switch):** the trainer / unified menu's help well (under a tab's rows when the ABOUT panel is
  not shown: phones, narrow windows) works the same way: whole sentences, **more**, the help card with the whole text over the
  rows. One implementation for both menus: `ui/help_card.h` (`helpcard::fitBlock`, `drawBlock`, `cardIn`, `drawCard`,
  `scrollCard`, `onKey`, `onTap`; moved out of settings_menu.cpp). Keys: Tab or Triangle on pages without categories; on
  pages with category chips Tab / L1 / R1 (and on the Mods tab Triangle / T) keep changing the category, so there the card
  opens with a tap / click on the well (the tag then says `click: more` on a keyboard) and, on the pad, Triangle (not on Mods).
  Back closes the card first; another row, page or tab closes it. `trainer menu` reports `helpcut=`, `helpcard=`,
  `helpwell=`. This made the four F5 helps ui_audit found cut on the phone reachable (Mods tab text, the Mods install note,
  the CLEO tab text, Teleport > Mod places). The F5 page's height is not shared out rows first (F2 only). Whole sentences: a step number ("1. ") no longer counts as one (the install note showed just "1.").

```
phone sideways 844x390, 100 %, before        after
+SETTINGS---------------------+               +SETTINGS---------------------+
| PRESETS                     |               | PRESETS                     |
| Original (PS2)      Apply Go|               | Original (PS2)      Apply Go|
| Balanced               Apply|               | Balanced               Apply|
|-----------------------------|               | SCREEN                      |
| The PS2's picture: 4:3, ... |               | Screen mode < Full screen > |
| ... (34 % of the screen)    |               |-----------------------------|
|                             |               | The PS2's picture: 4:3, ... |
|                             |               |                      more > |
| hints                1 / 20 |               | hints                1 / 20 |
+-----------------------------+               +-----------------------------+
```

Tuning garage: the panel sits at the left edge and is as narrow as its rows; the orbit camera puts the car in the middle of
what the panel leaves free (`tuning::setFrameShift`), on a phone held upright in the middle of the picture.

```
desktop 16:9, before                                desktop 16:9, after (Compact)
+------------------------------------------------+  +------------------------------------------------+
| +VEHICLE--------------+ +ABOUT---------+        |  | +VEHICLE-----------+                           |
| | Spoiler     Stock  >| | Spoiler       |       |  | | Spoiler   Stock >|                           |
| | Hood        Stock  >| | Stock         |  [car]|  | | Hood      Stock >|           [  car  ]       |
| | Wheels      Stock  >| | The parts ... |       |  | | Wheels    Stock >|                           |
| | Paint       1 / 1  >| |               |       |  | | Paint     1 / 1 >|                           |
| | ...                 | | Enter  open   |       |  | | ...              |                           |
| |---------------------| | Back   back   |       |  | | Opens the parts  |                           |
| | help line (hidden)  | +---------------+       |  | | of this slot.    |                           |
| | Enter ok  Back back | |                       |  | | Enter ok  Back   |                           |
| +---------------------+                         |  | +------------------+                           |
+------------------------------------------------+  +------------------------------------------------+
  page 24 fs + ABOUT 17 fs: covers the car            page fits its rows (measured: 255 px = 15 fs), no ABOUT
```

### Phone and tablet: responsive panels

On a touch screen held upright (taller than wide) the game picture sits at the top of the screen (present::fitRect; on a
390x844 phone it is a 3:4 picture 62 % of the height) and the space under it was black or covered by the menu. The menus use that space: **a bottom sheet** from under the picture to the bottom of the safe
area, the full safe width. **General > Advanced > Bottom sheet on phones** (`ui.menu_sheet`, `SA_MENU_SHEET`, default on).

- The picture (the car in the tuning garage, CJ elsewhere) stays visible above the sheet; the tuning camera stops
  shifting the car sideways there.
- The sheet normally takes 40–72 % of the safe height. If that leaves too little room for rows and controls, it expands
  upward over the picture, stopping below the touch controls. Turning off Bottom sheet on phones uses an expanded
  safe-area panel instead.
- Sideways and near-square touch screens use the safe width below the touch controls. Settings and trainer use compact
  footers and give rows priority over the help block. Wrapped and two-line trainer rows count at their actual heights.
- Touch targets fit short safe viewports down to a minimum of 40 UI coordinates. Normal-sized screens keep their usual
  targets. Text follows Menu size and remains at its chosen size. The second screen keeps its full-area placement.
- Rows are a touch target high (44 pt, at least 7 mm), the arrows, switches and Go buttons are on every row, as before.
- The header keeps the back and close buttons (back: one level up, then the tab list); a drag scrolls, a flick keeps going.
- The tab list (rail) is a page of the same sheet: one tap on a tab enters it, the header's back brings the list back. The
  tab list shown alone (the sheet, and the narrow layout on a small window) has its own **X** in the header that closes the
  menu (`SA_MENU_RAIL_X=0`: no X, as before; Back and the pause button still close it).
- Lists with categories (vehicles, peds, weapons, the Mods tab) keep their chip row under the header, scrolled sideways
  by a drag.
- Safe area: the sheet keeps out of notches and the home indicator (`SA_UI_INSETS` stands in for them in tests).

### Tuning categories (chips)

The garage's first page used to be one list of every slot (Wheels, Spoiler, Hood ... Paint, Nitro, Stereo, then the tools):
on a phone's sheet that is a long scroll, and every part is two taps away. Now the page has **category chips** under its
header, the same chip row as the vehicle / ped / weapon lists (**General > Advanced > Tuning categories**, `ui.tune_chips`,
`SA_TUNE_CHIPS`, default on):

| Chip | Rows |
|---|---|
| Body | the body slots the car takes (spoiler, hood, vents, roof, side skirts, bumpers, exhaust, lights, bull bars, misc) |
| Wheels | the wheels themselves (*Stock wheels*, then every rim): one tap fits one, the camera at the wheel |
| Paint | Paint (the four colours, the grid) and Paintjob (when the car has any) |
| Performance | Nitro and Hydraulics |
| Extras | the car's name, Stereo, Remove all parts, Vehicle tools, Hide the HUD, Reset the view, the camera keys |

- Only the categories the car has are shown (a car with no body parts starts at Wheels); a category with a single slot lists
  that slot's parts in place (Wheels always, Performance when the car takes only nitro).
- Tap a chip (or Left / Right, Tab / Shift+Tab, L1 / R1, as on the other lists); the chip used last is remembered
  (`trainer.ini`, section `[tuning]`).
- Desktop Compact: the page grows just enough for the five chips to fit (about 19 fs at most, still left of the middle at
  16:9, narrower than the old 24 fs); the long lists' chips still scroll sideways.
- Off (`ui.tune_chips` = 0): the one list of before.
- Tests: `trainer menu` shows `chip=` and `chips=` on the garage page; `trainer goto tuning/wheels` picks the Wheels chip
  when the page has no row of that name.

```
phone upright, Tuning garage (Wheels chip)   desktop Compact, Body chip
+--------------------------+   +TUNING GARAGE---------------------------+
|   game picture (3:4)     |   | [Body] Wheels Paint Performance Extras |
|        [ car ]           |   | Spoiler                       Stock  > |
+--------------------------+   | Hood                          Stock  > |
| < TUNING GARAGE        X |   | Front bumper                  Stock  > |
| Body [Wheels] Paint  ... |   | Exhaust                       Stock  > |
|  Stock wheels     fitted |   | one help line                          |
|  Offroad                 |   +----------------------------------------+
|  Shadow                  |
|  Mega                    |
|  ... (drag to scroll)    |
+--------------------------+
```

Held sideways, the menu uses the safe area below the touch controls. The picture remains behind the panel.
Desktop panels retain their fitted widths and leave room for the car beside the menu.

The same C++ draws every platform (docs/PLATFORM_RULES.md): the placement is `ui::menufit::placeFor` in `src/ui/menu_fit.cpp`,
fed by the theme's safe area and the presenter's picture rectangle; touches go through the input router as before.

## 3. Keys

| Key | Before | After |
|---|---|---|
| F2 | settings | settings (also F5 > Settings > All settings) |
| F5 / Insert | trainer, tab list | **the hub**: every page below is a tab or a row of it |
| F6 | trainer at Mods | quick save (F5 > Mods has the mods) |
| F7 | trainer at CLEO | quick load, pressed twice (F5 > CLEO has the scripts) |
| F10 | report page | **no key on a new install**: *Report a problem* is F5 > Tools (an sa.ini from before `defaults.version` 5 keeps F10). Bind a key in F2 > Controls > Menu and tool keys > Report a problem page (`controls.report_key`; Delete or a right click on the key box = no key) |
| F3 / F4 / F8 / F9 / F12 | debug overlay / CSV / screenshot / bug capture / video | **Ctrl+Shift+F3 / F4 / F8 / F9 / F12** on a new install (*Tool keys* = Chord); the plain F-keys are free for mods. An sa.ini from before `defaults.version` 5 keeps the plain keys (`controls.tool_keys` = 2, `SA_TOOL_KEYS=2` brings them back) |
| Esc / F2 / F5 / Insert | pause, settings, hub | the port's: never handed to a mod script |
| Numpad (in F2 and F5) | game keys | **8 / 2 / 4 / 6** move, **5** (and Enter) selects, **0** goes back, **+ / -** the next / previous page or tab |

**Tool keys** (`controls.tool_keys`, `SA_TOOL_KEYS=0|1|2`; F2 > Controls > Advanced > *Tool keys*): *Chord* (1, a new
install) = Ctrl+Shift plus the tool's key, *Plain F-keys* (2, the old behaviour; what an sa.ini from before `defaults.version` 5
gets), *Off* (0, no direct tool keys: the tools are reached from F5). The chord is *Tool keys chord* (`controls.tool_chord`:
Ctrl+Shift, Alt+Shift, Ctrl+Alt; Ctrl+Shift avoids Alt+F4 on Windows and the macOS Ctrl+F-key shortcuts). The per-tool keys
(`controls.screenshot_key`, `bugshot_key`, `record_key`, `report_key`, and the new `dbg_key` F3 and `perf_key` F4) keep their
meaning: the mode only adds the modifiers, so a key you chose yourself stays. ONE dispatcher (`src/core/input/tool_keys.*`) reads all
six tool keys; a toast names the new keys when the mode is changed. On a Mac whose function row is the media keys, hold Fn too, or
use F5 (the tools' rows).

**The trainer menu can be switched off** (`ui.trainer_menu`, `SA_TRAINER_MENU=0`, F2 > General > Interface > *Trainer menu (F5)*, default on). One gate
decides: `trainer::draw()` (src/game/sa_trainer.cpp) drops the key press (F5 or the rebound key, Insert), the pad chord's request and the touch
button's request before the menu sees them, and `trainer::openTab()` (what the Controls page and the mod text forms call when they close) refuses.
The touch top row has no trainer button, the pad chord's toast and the help texts that name F5 (the report page, the mod list's messages, the key
rows) say where to go instead (the launcher for mods and CLEO scripts). Switching it off closes an open menu at once. F2, F10, toasts, mod
scripts and co-op are not touched. The control channel (`trainer open`) is not player input and still opens it.

**Menus lock the game's controls** (`ui.menu_locks_input`, `SA_MENU_LOCKS_INPUT=0`: off; F2 > Controls > Advanced): while
F2 or the F5 hub is open, CJ gets no keyboard, mouse or pad input at all (a pad's every button and both sticks, not only the
buttons the hub uses). Off: the hub leaves what it does not use (Square, L2 / R2, Select, the sticks, the movement keys) to the game,
as before.

Reachable from F5: Player, Vehicle (spawn, **Tuning garage**, vehicle tools), Weapons,
World, **Teleport**, Local 2 players, Experimental, **Mods** (a switch and a what-it-changes line per mod, Enter opens the mod's page, install, conflicts, load order, Mod Bay (card view)), **CLEO**,
**Tools** (see below), **Settings** (the trainer's options, *Controls (keys, mouse, pad)* = the remap page, and *All settings* = F2 with Display, Controls, Sound ...). The F2
menu itself keeps its key: it is the one menu the game's own pause menu does not replace.

The separate windows of before (the trainer's own list and window, the F7 CLEO list and the F6 key for the card page, with
`ui.unified_menu` = 0 / `SA_UNIFIED_MENU=0`, `SA_TRAINER_UI=legacy` and *Direct menu keys* / `SA_KEYS_LEGACY=1`) are removed: the
switches are ignored, and the two sa.ini lines are kept as they are. F6 and F7 are free for mods.

### Tools tab (F5 > Tools, 2026-11-30)

The Reports tab became **Tools**, a normal page tab before Settings. Every port tool is a row with the key it has now as its value
("Ctrl+Shift+F9", "F9", nothing with no key): *Report a problem* (the report page: capture, what happened, the zip), *Capture now*, *Screenshot*
(closes the menu first, so the picture shows the game), *Record video* / *Stop recording* (with the time), *Debug overlay*, *Performance
log*. A row starts its tool through the one dispatcher (`toolkeys::request`: the tool's next `pressed()` is true once, in any mode and
with no key bound), so it does what its key does. The page also has the choices that decide the keys - *Tool keys*, *Tool keys chord*, *Pad
menu chord* (plain Value rows: Left / Right, Cross) - a **Keys** page (the Mod keys page: the keys the enabled mods claim with the mod
that owns each, clashes red; its second page lists the port's own keys, the tool chords and the pad chord) and the **Keyboard map**.
So a pad or a phone user reaches what F8 / F9 / F12 do without a chord. Checked by `tools/menu_deadend_check.py --only tools`
(every row, one fire per Enter, the key shown follows the mode) and `tools/unified_menu_check.py` (the registry has every row).

### Pad navigation (2026-11-30)

One pad map for every menu (`src/ui/pad_nav_core.h`, plain C++; `ui.pad_nav`, `SA_PAD_NAV=0`: each menu's older map): D-pad or left stick
move (stick past half way, the longer axis, repeat 0.38 s then 0.07 s), Cross enters, Circle goes back (from the tab list it closes), Triangle is
the help card, **L1 / R1 switch the tab** (F5) or the page (F2) from anywhere, **L2 / R2** page a long list or change the category on a page
with chips, Select goes to the tab list / page list, Start closes. Once per frame `ui/pad_nav.cpp` turns the pad (the real one, the touch
controls' virtual one, and the control channel's `padnav press|hold <acts>`) into the fourteen acts; F2, the keyboard map and the report
page (Dear ImGui's focus keys are fed from the acts) read that tracker, the F5 menu gets the same acts through the pad mapping
(`src/core/input/pad_lock.h`, which also hides them from the game). The change: L1 / R1 were categories (F5) and page up / down (F2); the categories
are L2 / R2 now. The report page's note is typed with the letter picker (`ui/pad_typer.h`) when a pad is in use.

**Opening a menu with a pad** (`controls.pad_menu_chord`, `SA_PAD_CHORD=0`: off): hold Select, press Start = the F5 menu on its tab list;
Select + R3 = Capture now (docs/CONTROLS.md "Opening the menus with a pad"). The decisions (a Select tap is delayed to the release and handed to
the game, a layer press is not, Start alone is the game's) are `src/core/input/pad_chord_core.h`, checked by `tools/pad_nav_check.py`. A menu the pad
opened owns the whole pad until it closes.

**Dead ends** (`tools/menu_deadend_check.py`): every F5 page and every F2 page has a row the cursor can stand on (the F5 menu's cursor also stops on info rows, so a read-only list scrolls and a page that shows only information still has a way out) and is left by Backspace / Esc one level
at a time, by the pad's Circle, by Start (at once) and by a tap on the header's X.

### Mod keys (F5 > Mods > Mod keys)

A page of the Mods tab (added 2026-11-29, `src/game/sa_modkeys.*`, docs/MODS.md "Mod keys"): the keys the enabled mods' scripts
react to, one row each (key; mod and file on the dim second line; marks *clash* red, *game key* amber, *N mods* purple, *seen*,
*guess*; the state stripe red / amber), clashes first, and a sub page *The game's own keys* (every key the port and the controls
use, read from the current settings). Plain rows of the trainer page, so Compact width, the bottom sheet on an upright phone and the
one help line apply as on every page; no new launcher text. `SA_MODKEYS=0` removes the row and the page.

```
phone upright, Mods > Mod keys                 desktop, Compact
+--------------------------+                   +MOD KEYS---------------------+
|   game picture           |                   | Mod keys        3 keys, 1 clash
+--------------------------+                   | The game's own keys      21 >|
| < MOD KEYS             X |                   | Scan again                   |
|  Mod keys  3 keys, 1 clash                   |#F12                          |
|  The game's own keys  21>|                   |  Some mod - help.cs   clash  |
|  Scan again              |                   | K                            |
|# F12                     |                   |  Other mod - a.cs     guess  |
|   Some mod - help  clash |                   +-----------------------------+
+--------------------------+
```

### Keyboard map (F2 > Controls > Menu and tool keys > Keyboard map, 2026-11-30)

Before this page the only key lists were the table in docs/CONTROLS.md and the Mods tab's *The game's own keys* (a list of the keys
the port and the controls use, to compare with a mod's). Nothing drew the keyboard. *Keyboard map* (Show) is a page of its own
(`src/game/sa_keymap_view.*`; `SA_KEYMAP_PAGE=0` removes the row and the `keymap` command):

```
KEYBOARD MAP                                                        X
Tool keys: chord, Ctrl+Shift + the tool's key              [ List ]
[Game control] [Port menu] [Port tool] [Tool chord] [Mod key] [Free] [Clash]
[Esc] [F1][F2][F3][F4] [F5][F6][F7][F8] [F9][F10][F11][F12]   [Ins][Hom][PgU]
[`][1][2] ...  [0][-][=][ Bksp ]                              [Del][End][PgD]
[ Tab ][Q][W][E][R] ...                                          [Up]
[ Caps ][A][S][D] ...                      [Enter]    [<][v][>]    numpad
[ Shift ][Z][X][C] ...                     [ Shift ]
[Ctrl]    [Alt][        Space        ][Alt]    [Ctrl]
[LMB][MMB][RMB][X1][X2][Whl up][Whl dn]
F9: Port tool key
Port tool: Bug capture, pressed as Ctrl+Shift+F9 (controls.bugshot_key)
A plain press of F9 does not reach the tool: mods may use it.
Arrows: move   Tab: list   Esc: close
```

- **Colours**: blue = a game control (the bindings of Keyboard & mouse and the fixed keys: arrows, Enter, Backspace, I J K L, the
  wheel), orange = a menu key of the port (F2, F5 / Insert, Esc; F6 / F7 are free), teal = a tool key of the
  port (screenshot, bug capture, recording, report page, F3 / F4), purple = a key the enabled mods' scripts react to (the Mod
  keys scan), dark = free. A faint teal key with a teal border is a **chord** tool: only Ctrl+Shift + that key reaches it, so the
  plain key is free for mods (Ctrl and Shift themselves show as chord keys). A purple corner = a mod uses it too. A red border =
  a clash: a plain press reaches the port and a mod.
- **Tool keys mode**: the page reads `controls.tool_keys` (Chord / Plain F-keys / Off) and `controls.tool_chord`, and every
  binding from the settings as they are now, so a rebound key or a changed mode shows at once. Plain: the tool's key itself is
  teal; Off: the tool keys are free (F3 / F4 are fixed keys of the runtime and stay teal until the dispatcher covers them); the
  PS2 layout (Key layout) shows its own fixed keys. F6 / F7 are free; the report page key
  shows where it is bound, and is free when you clear it.
- **Selecting**: arrow keys, the D-pad or the left stick move from key to key (the nearest key in that direction, every key can be
  reached); a click or tap selects; the detail under the picture says what the key does (the setting that binds it) and which mod
  uses it (seen while the game ran = exact; found in its files = a guess for CLEO and ini).
- **List** (Tab, Square, the List button; chosen by itself when the keys would be too small, a phone upright): the same keys
  grouped by owner (port menu, port tool, game control, mod key), one row per use, then the free keys. The finger drags it, the
  wheel and Page Up / Down scroll it; the selected row's detail is under it.
- Leaving: Esc, B / Circle, Start, the header's X (the overlay rules of docs/CONTROLS.md "Leaving a screen"); it gives back to F2.
- One source: `keymap::snapshot()` (`sa_keymap.cpp`) fills `sa_keymap_core.h` `resolve()` from the settings registry and the Mod
  keys scan (`modkeys::keyUses()`); the page and the control command `keymap` (`keymap list`, `keymap key F9`, `keymap open`,
  `keymap view list`, `keymap select F9`, `keymap state`) print the same owners. `python3 tools/keymap_check.py` tests the rules
  (modes, clashes, layout, navigation) without a game.

### Controls page (F5 > Settings > Controls, 2026-12-09)

F2 > Controls stays as it is (list rows, good on a phone). The F5 side had no remap at all, and the Keyboard map only showed. The
**Controls page** is the Keyboard map page grown by rebinding and two list views, reached from **F5 > Settings > Controls (keys,
mouse, pad)** (F5 > Tools > Keyboard map opens the same page; F2 > Controls > Menu and tool keys > Keyboard map too, back to F2). It has no data of its own: every row is
a row of the settings registry, the same Specs F2 lists, so a change made here shows in F2 and the other way round.

```
CONTROLS                                                            X
Tool keys: chord, Ctrl+Shift + the tool's key
[ Picture ] [ List ] [ Actions ] [ Controller ]
...the keyboard picture (as in Keyboard map)...
F9: Port tool key
Enter or a second click: press a new key for "Bug capture".
Arrows: move   Enter: rebind   Delete: clear   Tab: view   Esc: close
```

- **Picture / List** (the keyboard map): select a key, then Enter or a second click / tap on it: its first rebindable use (the setting
  that binds it) waits for the next key, mouse button or wheel notch. A key with nothing rebindable on it (a free key) is *picked*: the
  page goes to Actions and Enter on an action puts that key on it. Esc / B / the Cancel button cancels the wait or the pick (the page
  stays open); Delete (Triangle on a pad) clears an optional binding.
- **Actions**: every Key setting grouped by its F2 section (Movement keys, Menu keys, ...), then the mouse rows (Mouse look,
  sensitivity, invert, Aim, Auto lock, Mouse drive-by). A key row's box shows the key; Enter / a tap on it waits for a key; the other
  rows step with Left / Right or Enter. A row an environment variable or the PS2 key layout decides is dim and says why.
- **Controller**: the 16 `controls.padmap_<button>` rows (which pad button presses each PS2 button; Default keeps it) and *Restore
  the pad's defaults*. `SA_PADMAP=0` turns the remap itself off (the page says so).
- **One rule**: a binding made here calls `ui::rebindSetting` (settings_menu.cpp), which is F2's own rule: keys of one group stay
  exclusive (an optional action that had the key loses it), a menu key refuses a key another control has, Escape and the
  modifiers are refused where F2 refuses them. The refusal text is shown in the status line and as a toast.
- **Views**: Tab / Square / L1 / R1 step through them (Shift+Tab back), the chips under the status line jump. The picture is left out
  when its keys would be too small (a phone upright: List, Actions, Controller). On a pad every act of the 14 does something here:
  D-pad / stick move or step, Cross rebinds / changes, Circle cancels or closes, Square and L1 / R1 change the view, L2 / R2 page,
  Triangle clears, Start closes; during a capture Circle and Start cancel, so no state is a dead end.
- Checked by `python3 tools/keymap_check.py` (the view order, headless), `tools/menu_deadend_check.py --only controls` (the page from
  F5, every view, a rebind and a pad remap through the control channel, the pad acts, leaving) and `tools/ui_audit.py --only keymap`.
- Off switch: `SA_CONTROLS_PAGE=0` removes the F5 row, the chips, Actions, Controller and every rebind: the page is the old read-only
  Keyboard map. `SA_KEYMAP_PAGE=0` removes the whole page and the `keymap` command.
- Control channel: `keymap view picture|list|actions|pad`, `keymap select <key or setting>`, `keymap bind <setting> <key|none>`,
  `keymap state` (view, remap, cap = the setting waiting for a key, pick, row). Not done: click an action first, then a key; touch
  rebinding without a keyboard.

### Teleport page (2026-11-30)

The page used to open with a list of regions, then Saved places (one more list), the map marker, a second way to save a
position (Remember / Go back) and, last, where you are. Now it is one column in the order of use: *You are at*, *Save this
position*, the saved places, *Edit saved places*, recent places, the map marker, the regions (city order, with place counts),
*All places*, *Mod places*, *Mark this spot* / *Return to the marked spot*. Same rows and the same Compact width on a
keyboard, a pad and a phone's bottom sheet; the saved places are plain Go rows, so a tap on the Go button teleports. Every row
has its own one-line help (no row falls back to the generic text). There is no search: the menu has no text entry that works on
a pad and on a phone; the region lists and the sorted *All places* are the way to find a place.

### Settings menu (F2): categories (2026-11-30, eight categories since 2026-12-25)

The F2 menu once had eleven pages named after where each setting was first added. On 2026-11-30 it got nine fixed categories;
on 2026-12-22 they became **seven**, because Language was a category for one row, Interface and Profiles were small, System
held the bug-report material of the whole game (46 rows in one Advanced fold) and Controls had 17 folds. On 2026-12-25 **Customize
screen** came first, because players did not find where the on-screen buttons are moved. Every setting has its home in
one category, and no key changed, so a saved `sa.ini` / `settings.json` loads as before:

```
Customize screen   On-screen buttons | Button look | Move HUD parts | HUD
Display    Window | HUD | Upscaling | Frame generation | Advanced
Graphics   Quality and speed | Effects | Distance | Advanced
Audio      (no folds: Volume, Cutscene volume, Speaker layout, Trainer beep)
Controls   Movement keys | Action keys | Vehicle keys | Mouse | Menu and tool keys | Gamepad | Players | On-screen buttons | Touch camera | Touch gestures and vibration | Advanced
Gameplay   Population | Aiming and camera | Vehicles | Saving | Advanced
General    Interface | Language | Profiles | Start-up | Recording | Memory | Advanced
Support    Capacity in use | Bug capture | Reports and debug | Overrides
```

- **Customize screen** is the first page and its first fold starts open: gear, Customize screen, *Move and resize buttons*; on a computer without a touch screen that is *Move HUD parts*. There is no other
  shortcut to the button editor on the page list.
- **A second way in.** `ALSO(key, category, sub-category)` in the layout table lists a row on another page too: *Move and resize buttons*,
  *Button size* and *Button opacity* in Controls, *Show HUD*, *HUD position* and *HUD layout* in Display; a game's own row does the same with `GameRow::also` (Bully: *Resolution* in Graphics too). It is the same `Spec`, so there is no
  second state; *Reset this page to defaults* counts it on both pages.
- **Only what fits the device.** Each group of Controls and Customize screen belongs to a device (`kDevices` in `settings_layout.cpp`:
  touch, keys, pad, or none for all). A phone or tablet lists touch first, then what is for every device, and keys or pad once a keyboard or mouse
  is in use, a pad connected, or either was used in this run. A computer lists keys, pad, the rest, and touch last: with a touch screen
  (`platform/input_devices.h`), once a finger touched, or with *On-screen controls* on Always. A device that comes while the page is open adds
  its groups at once, and the selected row stays where it is on the screen; nothing goes away before the page is opened again. **Show
  keyboard and gamepad settings** (a computer: **Show touch settings**; this run only) is the first row of every page that leaves something out, so a wrong guess never locks a row away. `menu PAGE` with a group's old
  name shows that group for the visit, `menu expand PAGE` shows all, `menu row KEY` opens the menu at one setting. The dump and the launcher
  have every row, with `f2Device` and `f2Also`.
- **Keys in help texts.** A help text names no key: the menu adds how to open a group or set a key for the device used last
  (`mrowHelp`, `helpText`), and the footers come from `prompts_menus.h`.
- **Folds.** A category with more than one sub-category lists them as rows with one arrow in front, to the right (closed, with the number of
  rows it holds) or down (open); a `>` at the end is a page's. A group that is opened scrolls its rows into view, its heading stays; all but the first of Customize screen start closed. **Enter**, a **tap** or a click, **Right** (pad: D-pad right) opens, **Left** closes - the same
  keys and the same one tap as a page. A category whose rows are all in one sub-category (Audio) has no fold, and a sub-category that holds a single row on this device (Frame generation on a Windows build without the GPU upscalers) is a plain row. Open or closed is
  remembered until the game is closed. A fold has at most 8 rows (Support's two long lists, Capacity in use 17 and Overrides 16,
  are the exception) and never one row: `tools/f2_layout_check.py` checks both.
- **Advanced** is the last row of a category that has rare or technical rows: the three distances and
  Model memory, the 16 pad remaps, the menu chord, the tool-key mode and the debug / performance / bug-capture keys, the mod
  reload switches, the profile export / import. It starts closed and has small headings inside.
- **Support** is the last category and its folds start closed. Its page help says "For bug reports and testing. You do not need
  these to play." It holds the capacity counters, bug capture, the report limits, the stats and debug overlays and the
  environment overrides (the `env.txt` switches).
- **One choice for the performance profile.** *Graphics > Quality and speed > Performance* is Battery / Balanced / High (Custom
  when something was changed since); the three buttons it replaces are hidden and still answer `setting profile.battery` and so on.
  *Faster frames* is now *Draw on a second core*.
- **Rows that were hidden** (the two presets, the achievement pop-ups, the three trainer-state rows, the three profile buttons)
  are not in the layout table; their keys still work.
- **Order:** most used first, the same order on a keyboard, a pad and the phone's bottom sheet. Row labels are plain words; a label
  that was used twice was told apart (Debug overlay key / Debug overlay, Video frame rate / Game frame rate, Model memory in use).
- **Same navigation:** rows, folds and pages are the same list; Up / Down, the pad's D-pad, a drag and the wheel move as before; the
  footer counts the fold rows too; on the phone's sheet a fold is a row of 44 pt like any other; Compact width measures the rows
  of the open page (a closed fold adds no width). *Reset this page to defaults* resets the whole category, closed folds included.
- **The control channel** takes both names: `menu Keyboard & mouse` opens Controls, `menu Touch controls` opens Controls with On-screen buttons
  open, `menu Edit layout` and `menu HUD` open Customize screen, `menu System` opens General, `menu Language`, `menu Profiles`, `menu Interface` and `menu Recording` open General with that
  fold open, `menu Expert` and `menu Overrides` open Support; `menu rows` marks a fold row with the kind `F`.
- **Bully** has the same eight categories. Its key rows are in Movement keys, Action keys, Item keys, Riding keys and Menu and
  tool keys; the three env switches it used to list under Overrides are rows: *Skip the movies* (General > Start-up),
  *Timing fixes* (Gameplay) and *Draw from the game's models* (Graphics > Advanced). **Stories** uses the same table: its Interface
  and System rows are in General, its two `env.txt` switches in Gameplay.
- **Search.** *Search settings* is the first row of the first page: typed on a keyboard, with a pad's letters or a phone's keyboard, it
  finds rows by name, help, old name and other words (`src/ui/settings_search.h`).

Where the rows went (old category > sub-category -> new), by group:

| Old | New |
|---|---|
| Display > Window (HUD position, Show HUD, HUD layout) | Customize screen > HUD, and in Display > HUD too; the eight part positions, HUD parts at the very edge and Reset HUD layout: Customize screen > Move HUD parts |
| Display > Frame rate (V-sync, Game frame rate, FPS counter) | Display > Window; the FPS counter with its text and size: Display > Frame rate again (*Show frame rate*, *What it shows*, *Size*); Low latency, Reflex: Display > Advanced |
| Graphics > Look, Quality, Performance | Graphics > Quality and speed (the three buttons are one choice, Performance; Faster frames is Draw on a second core) |
| Graphics > Filters, Grass | Graphics > Effects |
| Graphics > Draw distance, Lights | Graphics > Distance; the three distances, Model memory, Graphics card, Renderer stay in Advanced |
| Graphics > Presets | no row any more (the keys `presets.*` still work) |
| Audio > Volume; Interface > Trainer beep | Audio (four rows, no fold) |
| Controls > Turn signal keys | Controls > Vehicle keys |
| Controls > Menu keys, Tool keys | Controls > Menu and tool keys; Tool keys mode and modifiers, the debug, performance and bug-capture keys: Controls > Advanced |
| Controls > Gamepad (menu chord rows), Pad buttons, Pad shoulders and D-pad | Controls > Advanced (Menu chord, Remap buttons); Gyro aiming: Controls > Gyro aiming |
| Controls > Local 2 players | Controls > Players |
| Controls > Touch layout, Touch (size, opacity, layout, style, icons, top button size and opacity); Session > Edit layout | Customize screen > On-screen buttons, Button look |
| Controls > Touch, Touch gestures | Controls > On-screen buttons, Touch gestures and vibration |
| Controls > Walking | Controls > Movement keys; Stick response on foot: Controls > Gamepad |
| Gameplay > Aiming, Camera | Gameplay > Aiming and camera |
| Gameplay > Mods | Gameplay > Advanced |
| Interface > Menus (size, rows, help panel, trainer menu, touch menus) | General > Interface; Bottom sheet and Tuning categories: General > Advanced |
| Language | General > Language (with Menu language) |
| Profiles | General > Profiles (Restore every default joins it); Delete, Export, Import, Restore backup: General > Advanced |
| System > Start-up, Memory and limits, Recording | General > Start-up, Memory, Recording (Split files and Encoder join it) |
| System > Advanced > Capacity in use, Bug capture, Reports, Debug, Overrides | Support > Capacity in use, Bug capture, Reports and debug, Overrides |

Rows with every Advanced fold closed: about 195 before, about 151 now; the biggest category is Controls (still about 100 rows,
but 11 folds and 28 of them in Advanced; a phone with nothing connected sees 5 folds); the longest fold is Capacity in use (17, in Support).

## 4. What stays opt-in (switches back)

| Old behaviour | Switch |
|---|---|
| ABOUT panel beside the trainer, help card beside F2 | `ui.help_panel` = 1, `SA_UI_HELP_PANEL=1` |
| Tall rows | `ui.menu_fit` = 1 (Roomy), `SA_MENU_FIT=1` |
| Expanded panel instead of a bottom sheet on an upright phone | `ui.menu_sheet` = 0, `SA_MENU_SHEET=0` |
| Previous touch menu sizing and placement | `PS2X_UI_RESPONSIVE=0` |
| The garage's one long list (no category chips) | `ui.tune_chips` = 0, `SA_TUNE_CHIPS=0` |
| No X on the tab list shown alone | `SA_MENU_RAIL_X=0` |
| F2 at the fixed 30 fs | `SA_F2_FIT=0` |
| Fitted F2 measures only its rows and title (headings, breadcrumb and footer hints may be cut or dropped) | `SA_MENU_FIT_FULL=0` |
| F2's help block keeps its height (2-3 rows on a sideways phone), at least 3 rows even off the screen, a long help ends in "..." (F2 and F5: no "more", no help card) | `SA_MENU_ROWS_FIRST=0` |
| The tool keys as plain F-keys (F3 / F4 / F8 / F9 / F12, F10 on) | `controls.tool_keys` = 2, `SA_TOOL_KEYS=2` (an sa.ini from before `defaults.version` 5 has it already) |
| The F5 menu leaves the pad's other buttons, the sticks and the movement keys to the game | `ui.menu_locks_input` = 0, `SA_MENU_LOCKS_INPUT=0` |
| No Mod keys page (Mods tab without it, no run-time key log) | `SA_MODKEYS=0` |
| Each menu's own pad map (no stick; L1 / R1 = category in F5, page in F2) | `ui.pad_nav` = 0, `SA_PAD_NAV=0` |
| No menu chord on the pad (Select + Start, Select + R3) | `controls.pad_menu_chord` = 0, `SA_PAD_CHORD=0` |
| The F5 Controls page without rebinding (the read-only Keyboard map only: no chips, Actions, Controller or F5 > Settings row) | `SA_CONTROLS_PAGE=0` |
| No Keyboard map / Controls page at all | `SA_KEYMAP_PAGE=0` |

## 5. Checks

- `python3 tools/menu_fit_check.py`: the sizes, the width rule and the placement for desktop, phone upright, phone sideways,
  tablet and a notched phone (plain C++, no game).
- `python3 tools/menu_ux_live.py --exe ... --iso ... --data ...`: hidden run; F5 hub, tuning garage and F2 at a desktop
  size and at phone sizes (the window turned live with `touch viewport`), the page's place read from `trainer menu`
  (the sheet below the picture, the panel left of the car, no ABOUT), F6 opens nothing; the
  garage's chips (Wheels lists the wheels, the chip is remembered, Paint), the tab list's X on the upright phone (a tap
  closes the menu), F2 narrower than 30 fs on the desktop. `--old-tuning`: SA_TUNE_CHIPS=0. `--car`: the model (560).
- `python3 tools/f2_layout_check.py`: the F2 categories (every setting placed once, sub-categories of at most 8 rows, unique labels,
  the old layout unchanged), from `sa --dump-settings-json`; no game run.
- `python3 tools/ui_audit.py` (clipped text, empty help, footer hints left out) covers the new widths: run it after changing
  the width rule. `--phone` runs it as a touch phone (390x844 upright, then 844x390), `--live` resizes one game instead of
  starting one per size, `--env SA_F2_FIT=0` gives the old widths as a baseline. Its trainer crawl (`--only trainer`) walks
  the F5 hub tab by tab (`trainer tab ID` + `trainer tab content`: with the tab list focused the keys moved the tab), each tab
  breadth-first and once per page (a visited set of the pages a `trainer goto` reached), so nested paths no longer multiply:
  31 pages at 1280x720 in about 3 minutes.
- `python3 tools/gametext_check.py` (plain C++) and `python3 tools/i18n.py check-game` (the menus' texts per language): the lookup, the
  English fallback, `{0}` patterns, tagged toasts and the search that finds the translated and the English word; the `.lang` files'
  placeholders. `ui_audit.py --env SA_MENU_LANG=de` (or `tr`) is the clip check in another language (docs/SETTINGS.md "Menu language").
- `python3 tools/keymap_check.py`: the keyboard map's rules (owners under the Tool keys modes, clashes, the picture's cells,
  key-to-key steps), headless. In a hidden run `keymap list`, `keymap key F9`, `keymap open` + `keymap state`, and
  `python3 tools/ui_audit.py --only keymap` (the page at each window size: clipped text, picture and list).
- `python3 tools/pad_nav_check.py`: the pad act map, the F5 menu's pad filter, auto-repeat and the pad chord's timing, headless.
  `python3 tools/menu_deadend_check.py --port N` (a hidden run): the dead-end audit, the pad map, the chord and the Tools tab.
- `python3 tools/modkeys_check.py`: the Mod keys scanner (CLEO bytes, Lua text, ini text, mod.ini `keys =`) on synthetic input, headless. In a
  hidden run `modkeys` lists the page's rows and `trainer tab mods` + `trainer goto mod keys` opens it.

### Menus on a second screen (2026-12-13)

With a second display (docs/ANDROID.md "A second screen") the F2 menu, the trainer, the achievements, the keyboard map, the mod pages and
the report page are drawn there. No menu knows about it: `platform::second::Scope` around its draw call makes the main viewport,
`theme::metrics()` and the touch sizes those of the second screen. Toasts, achievement pop-ups and the Lua HUD stay on the
main screen. Their safe area there is as wide as is comfortable to read, in the middle or beside the HUD (`platform::second::setMenuArea`), their
place is `menufit::Place::Full`: full width and height of it, rows 44 units high, text 12 % larger than Menu size says.
Opened with the pad or a key, a menu owns the pad; opened by a finger on the second screen it does not
(`ui::overlay::setTouchOwned`), so the game can be played beside it. A new overlay that should be there needs the Scope around its draw
call and its id in the game's list of `overlays` (src/game/sa_screen2.cpp, games/stories/common/stories_second.cpp).

### The Multiplayer page

`src/core/net/multiplayer_page.{h,cpp}` (shared: San Andreas and Bully), overlay id `multiplayer`. Entry: F2's first page ("Multiplayer") and the F5 Link tab. Three states: not connected
(Paste invite, Join with a code, Games nearby; behind a row: Host a game, More), hosting (who is here; behind a row: Race, fight and more, Invite a friend, Host settings; End the game) and
joined (the same with Rules instead of the host's two, Leave the game). One level deep; a new row goes behind one of these rows unless most
players need it each time. Who wants to join and a running vote stand on top of every page. The touch controls' button to it (`TopAction::Multiplayer`) is there while `net::withOthers()`. What went wrong stands at the bottom in a full sentence. A guest without an answer for ten
seconds reads the reason and what to check (`src/net/reach.h`). Typing uses the text form (`textform`). Test command:
`mppage open|close|state|sel N|go|left|right|back`; tools/mp_button_check.py and net_play_check.py play through it.

### The Saves page
`src/ui/saves_page.{h,cpp}` (shared; each game hands in a `Host`), overlay id `saves`. Entry: F2's first page ("Saves", Session section, above Multiplayer). Not in F5: the trainer can be
off, and a host can forbid it. Rows: Quick save now; the quick saves and autosaves, newest first, then the player's own eight (a first press asks, a second loads); the eight slots to save in;
when the game saves by itself. A red line on top says why a save is not possible now. Test command: `savespage open|close|state|sel N|go|left|right`.

Saves and Multiplayer are drawn by one page, `src/ui/row_page.{h,cpp}` (`ui::rowpage::Page`): rows with a value and a help line, for pad, keys,
mouse and finger. A new page of plain rows takes it and only says what its rows are.

### Achievements page (2026-12-12)
`src/core/achievements/page.{h,cpp}`, overlay id `achievements`. Entry: F2's first page ("Achievements", Session section; the trainer may be off) and the F5 Link tab "Achievements" (Enter / tap); closing returns to F2 / the F5 Player tab. A window like the keyboard map: header with A- / A+ / X, summary line, one state line (a button next to it for Turn on / Sign in), the cheat rule line, chips All / Locked / Unlocked / Account (Tab or L1 / R1 cycle them), a virtual list (`ui::list::ListView`, uniform rows, touch drag and wheel) and a key hint. On a touch screen the page is compact so the list keeps the room: title, counts and account in one slim header (text at 85 %, buttons at 3/4 of a touch target), small chips that also take taps just around them, full width, no key hint, the cheat rule line on the Account page only. The sign-in box is its own ImGui window at the top of the screen (clear of a phone's keyboard); Esc / B / Start close the box first. Details and the password rules: docs/ACHIEVEMENTS.md.

### Achievement pop-ups (2026-12-12)
`src/core/achievements/card.{h,cpp}` draws the cards; `achievement_card_core.{h,cpp}` is the plain C++ half (queue, text cut, size, place;
`python3 tools/achcards_check.py`). `push(Card)` from any thread, `draw()` once per host frame (after the toasts, in `drawSettingsMenu`).
No RetroAchievements code here: the achievements core only calls `push`. Kinds: Unlocked (badge or a drawn star, "Achievement unlocked",
title up to 2 lines, description up to 2 lines then cut with an ellipsis, points at the right), Progress (small, 3 s, replaces an older
Progress card), SignedIn ("12 of 261 unlocked"), Locked ("Cheats used: achievements are off until you restart the game", 3 lines so it is
never cut), Connection (lost / back).
- **Queue**: one card at a time, one after another, none dropped; each is shown for less time when many wait (5 s alone, 1.8 s with 9 waiting).
  Time stands still while the pause menu, a loading screen / the title or a fade to black hides the picture (`trainer::pictureCovered`).
- **Look**: the toasts' own (slate panel, edge, a stripe in the kind's colour: gold, orange, green, red); text sizes are the menus' body size
  (so Menu size, phones and 4K scale together); slides in from the nearer screen edge and fades. No input, nothing paused, nothing drawn
  and a flag test per frame while the list is empty.
- **Place**: inside the safe area. First a band outside the game's picture (a portrait phone: above or under it), else the top centre of
  the picture, narrower if needed (the text wraps more); only when the top is taken, under the HUD block. It keeps clear of the HUD
  (money / weapon / clock / stars, radar, help text, mission timers, subtitles: the boxes of `sa_hudplace.h`, squeezed for the
  picture's aspect and HUD layout, or `hud::blockBoxes` when the layout moved them), the touch controls and the top row
  (`touch::hudKeepOut`, `topRowReserve`) and the toast stack (`trainer::toastRect`).
- **Sound**: the game's frontend sound 1 (the pause menu's "select") through the trainer beep's path (`trainer::playFrontendSound`), for
  Unlocked cards only.
- **Settings** (hidden rows for now, no place in the F2 table): `ui.achievement_popups` (`SA_ACH_POPUPS`), `audio.achievement_sound`
  (`SA_ACH_SOUND`), both default on. The in-game menus are English only, so are the cards (strings in `achievement_card_core.cpp`).
- **Control channel**: `achcard demo unlock|progress|signedin|locked|offline|online|many|long|badge` (made-up names), `achcard state`,
  `achcard clear`. `python3 tools/achcards_live.py --exe ... --iso ... --data ... --shots DIR` is the hidden run with screenshots.

## 6. Decisions of the second round (2026-11-29, UX2)

The open questions of the first round, decided:

1. **F10** stayed bound by default in this round (and is also F5 > Tools). Since 2026-11-30 a new install has no key for the page
   (see section 3, Tool keys); its key is a normal binding: bind one, or clear it (Delete / right click on the key box) in F2 >
   Controls > Menu and tool keys > Report a problem page (`controls.report_key`); with no key the page is still F5 > Tools.
2. **Tuning on a phone**: category chips (above, "Tuning categories"), on every layout.
3. **The tab list alone** gets an X (above).
4. **The upright sheet** normally keeps its 40 % minimum height. On short screens it can extend over the picture to show more rows.
5. **F2** fits its page's width in Compact / Fit width (above). Its value names were not shortened.

The game's menus stay English only (no translation layer was added).

### Mods tab: what a mod does (2026-11-30)
A mod's row has two actions: the switch (a tap on it, Left / Right) and the page (Enter, a tap on the row or its chevron: row kind
`ToggleGo` in `src/ui/menu_touch.*`). Names that come from the player's files (mods, scripts, places) are cut with "..." on purpose and the
description panel starts with the whole name (`Row::longName`), so they are not a clipped-text finding. The open help card scrolls with
the wheel, a drag, Up / Down, PgUp / PgDn and the right stick. See docs/MODS.md "Mod Manager".
