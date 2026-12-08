// [android] A plain-JVM check of the on-screen controls' layout (TouchLayout), no Android or JUnit:
//
//   python3 tools/android.py touch-check
//
// For phone and tablet screens, sizes and moved groups: in each controls context (on foot, vehicle, menus) no control
// overlaps another, the top-centre row or the stick, all stay in the safe area (cutouts), the left-hand controls are on
// the left half and the right-hand ones on the right (the free halves are the stick and the camera), and the hit test
// matches the drawing - a touch on a control's middle or anywhere just inside its drawn edge presses that control, a
// touch just outside its touch area does not.
package io.github.batinium.sarecomp;

public final class TouchLayoutCheck {
    private static int failures, checks;

    private static void check(boolean ok, String what) {
        checks++;
        if (!ok && failures++ < 40)
            System.out.println("FAIL " + what);
    }

    private static final int[] SETS = {TouchLayout.ON_FOOT, TouchLayout.VEHICLE, TouchLayout.MENU};
    private static final String[] SET_NAMES = {"on foot", "vehicle", "menu"};

    private static boolean overlap(TouchLayout.Control a, TouchLayout.Control b, float gap) {
        if (a.round() && b.round()) {
            float dx = a.cx - b.cx, dy = a.cy - b.cy, need = a.r + b.r + gap;
            return dx * dx + dy * dy < need * need;
        }
        // boxes (a disc as its box: conservative)
        return Math.abs(a.cx - b.cx) < a.halfW() + b.halfW() + gap && Math.abs(a.cy - b.cy) < a.halfH() + b.halfH() + gap;
    }

    private static void screen(String name, int w, int h, float u, float size, float[] inset, float[] offsets) {
        TouchLayout t = new TouchLayout();
        if (offsets != null)
            System.arraycopy(offsets, 0, t.offsets, 0, offsets.length);
        t.layout(w, h, u, size, inset[0], inset[1], inset[2], inset[3]);
        String where = name + " " + w + "x" + h + " size " + Math.round(size * 100) + "%";
        for (int s = 0; s < SETS.length; s++) {
            int set = SETS[s];
            String in = where + " " + SET_NAMES[s];
            TouchLayout.Control[] ks = t.controls;
            for (int i = 0; i < ks.length; i++) {
                TouchLayout.Control a = ks[i];
                if ((a.when & set) == 0)
                    continue;
                // in the safe area
                check(a.cx - a.halfW() >= t.safeL - 0.5f && a.cx + a.halfW() <= t.safeR + 0.5f
                        && a.cy - a.halfH() >= t.safeT - 0.5f && a.cy + a.halfH() <= t.safeB + 0.5f, in + ": " + a.name + " in the safe area");
                // its side of the screen
                if (a.side == TouchLayout.SIDE_LEFT)
                    check(a.cx + a.halfW() <= w / 2f, in + ": " + a.name + " on the left half");
                else
                    check(a.cx - a.halfW() >= w / 2f, in + ": " + a.name + " on the right half");
                // clear of the top-centre row
                float rowL = t.topX[0] - t.topHalfW * 1.2f, rowR = t.topX[TouchLayout.TOP_COUNT - 1] + t.topHalfW * 1.2f,
                        rowB = t.topY + t.topHalfH * 1.5f;
                check(!(a.cx + a.halfW() > rowL && a.cx - a.halfW() < rowR && a.cy - a.halfH() < rowB),
                        in + ": " + a.name + " clear of the top row");
                for (int j = i + 1; j < ks.length; j++) {
                    TouchLayout.Control b = ks[j];
                    if ((b.when & set) == 0)
                        continue;
                    check(!overlap(a, b, 2f), in + ": " + a.name + " and " + b.name + " apart");
                }
                if (a.shape == TouchLayout.STICK)
                    continue;
                // the hit test matches the drawing: the middle, and points just inside the drawn edge
                check(t.hit(a.cx, a.cy, set) == i, in + ": the middle of " + a.name + " hits it");
                for (int p = 0; p < 16; p++) {
                    double ang = p * Math.PI / 8;
                    float px, py;
                    if (a.round()) {
                        px = a.cx + (float) Math.cos(ang) * a.r * 0.96f;
                        py = a.cy + (float) Math.sin(ang) * a.r * 0.96f;
                    } else {
                        float c = (float) Math.cos(ang), sn = (float) Math.sin(ang);
                        float k = Math.min(a.halfW() / Math.max(1e-3f, Math.abs(c)), a.halfH() / Math.max(1e-3f, Math.abs(sn))) * 0.96f;
                        px = a.cx + c * k;
                        py = a.cy + sn * k;
                    }
                    int got = t.hit(px, py, set);
                    check(got == i, in + ": the drawn edge of " + a.name + " (" + p + ") hits it, not "
                            + (got < 0 ? "nothing" : ks[got].name));
                    // and just outside the touch area: not this control
                    float ox, oy, grow = t.slop() + 2f;
                    if (a.round()) {
                        ox = a.cx + (float) Math.cos(ang) * (a.r + grow);
                        oy = a.cy + (float) Math.sin(ang) * (a.r + grow);
                    } else {
                        float c = (float) Math.cos(ang), sn = (float) Math.sin(ang);
                        float k = Math.min((a.halfW() + grow) / Math.max(1e-3f, Math.abs(c)), (a.halfH() + grow) / Math.max(1e-3f, Math.abs(sn)));
                        ox = a.cx + c * (k + 1f);
                        oy = a.cy + sn * (k + 1f);
                    }
                    check(t.hit(ox, oy, set) != i, in + ": outside the touch area of " + a.name + " (" + p + ") misses it");
                }
            }
        }
        // the top row hits its own buttons
        for (int i = 0; i < TouchLayout.TOP_COUNT; i++)
            check(t.topHit(t.topX[i], t.topY) == i, where + ": top button " + i);
    }

    public static void main(String[] args) {
        float[] none = {0, 0, 0, 0};
        float[] sizes = {0.8f, 1f, 1.2f};
        // landscape phones and tablets: px, the physical unit (xdpi / 135)
        Object[][] screens = {
                {"phone 20:9 (2420x1080, 450 dpi)", 2420, 1080, 450 / 135f},
                {"phone 20:9 (2400x1080, 400 dpi)", 2400, 1080, 400 / 135f},
                {"phone 16:9 (1920x1080, 440 dpi)", 1920, 1080, 440 / 135f},
                {"small phone (1600x720, 270 dpi)", 1600, 720, 270 / 135f},
                {"phone 21:9 (2520x1080, 400 dpi)", 2520, 1080, 400 / 135f},
                {"tablet 16:10 (2560x1600, 270 dpi)", 2560, 1600, 270 / 135f},
                {"tablet 4:3 (2048x1536, 264 dpi)", 2048, 1536, 264 / 135f},
                {"emulator (2400x1080, 420 dpi)", 2400, 1080, 420 / 135f},
        };
        for (Object[] s : screens)
            for (float size : sizes)
                screen((String) s[0], (Integer) s[1], (Integer) s[2], (Float) s[3], size, none, null);
        // a punch-hole / notch on either side (landscape) and gesture insets at the bottom
        screen("cutout left", 2400, 1080, 400 / 135f, 1f, new float[] {110, 0, 0, 0}, null);
        screen("cutout right", 2400, 1080, 400 / 135f, 1f, new float[] {0, 0, 110, 0}, null);
        screen("cutout + bottom inset", 2340, 1080, 400 / 135f, 1.2f, new float[] {90, 0, 0, 40}, null);
        // groups moved in the editor (stay in the safe area; moved apart from each other)
        float[] moved = new float[TouchLayout.GROUPS * 2];
        moved[2 * TouchLayout.G_STICK] = 30;
        moved[2 * TouchLayout.G_STICK + 1] = -20;
        moved[2 * TouchLayout.G_ACTIONS] = -40;
        moved[2 * TouchLayout.G_ACTIONS + 1] = -30;
        screen("moved groups", 2400, 1080, 400 / 135f, 1f, none, moved);
        // dragged far off the screen: clamped back into the safe area (overlaps are the player's choice there)
        TouchLayout t = new TouchLayout();
        for (int g = 0; g < TouchLayout.GROUPS; g++) {
            t.offsets[2 * g] = g % 2 == 0 ? -5000 : 5000;
            t.offsets[2 * g + 1] = 5000;
        }
        t.layout(2400, 1080, 400 / 135f, 1f, 0, 0, 0, 0);
        for (TouchLayout.Control k : t.controls)
            check(k.cx - k.halfW() >= t.safeL - 0.5f && k.cx + k.halfW() <= t.safeR + 0.5f
                    && k.cy - k.halfH() >= t.safeT - 0.5f && k.cy + k.halfH() <= t.safeB + 0.5f, "clamped: " + k.name + " in the safe area");
        // the D-pad's directions
        TouchLayout.Control dp = t.find("DPAD");
        check(TouchLayout.dpadBits(dp, dp.cx, dp.cy - dp.r * 0.8f) == TouchLayout.UP, "D-pad up");
        check(TouchLayout.dpadBits(dp, dp.cx + dp.r * 0.8f, dp.cy) == TouchLayout.RIGHT, "D-pad right");
        check(TouchLayout.dpadBits(dp, dp.cx, dp.cy) == 0, "D-pad middle: none");
        check(TouchLayout.dpadBits(dp, dp.cx + dp.r * 0.6f, dp.cy + dp.r * 0.6f) == (TouchLayout.RIGHT | TouchLayout.DOWN), "D-pad diagonal");
        System.out.println((failures == 0 ? "ok" : "FAILED") + ": " + (checks - failures) + " of " + checks + " checks passed");
        System.exit(failures == 0 ? 0 : 1);
    }
}
