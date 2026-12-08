// [android] Where the on-screen controls are and what a touch hits (docs/ANDROID.md "Touch controls"). Plain Java, no
// Android: TouchControls draws from these shapes and hit-tests with the same ones, and tools/android.py touch-check runs
// TouchLayoutCheck on a desktop JVM (no control overlaps another or leaves the safe area, every control's middle hits
// itself, for a set of phone and tablet sizes).
//
// Sizes are physical (unit u: about 1/135 inch, as dp but from the screen's real density), so a button is the same size
// under the thumb on every phone; a short screen scales the whole layout down to fit its height. The left thumb has the
// stick with the D-pad under it, the right thumb the action buttons at the same height; the shoulder buttons sit in the
// top corners and the small top-centre row holds hide / pause / camera / settings / trainer. On a wide phone the 4:3
// picture leaves bars at its sides and the stick and the action cluster are centred in them, off the picture.
package io.github.batinium.sarecomp;

final class TouchLayout {
    // what a control looks like
    static final int DISC = 0, PILL = 1, PEDAL = 2, STICK = 3, DPAD = 4;
    // when it is shown (the game's controls context)
    static final int ON_FOOT = 1, VEHICLE = 2, MENU = 4;
    // its side: the accent colour (Grove green left, sunset orange right)
    static final int SIDE_LEFT = 0, SIDE_RIGHT = 1;
    // what moves together in the layout editor
    static final int G_STICK = 0, G_DPAD = 1, G_LEFT_TOP = 2, G_RIGHT_TOP = 3, G_ACTIONS = 4, G_CORNER = 5, GROUPS = 6;
    static final String[] GROUP_NAMES = {"Stick", "D-pad", "Left shoulder", "Right shoulder", "Action buttons", "Aim / look back"};

    // platform::GamepadButton bits (src/platform/platform.h), L2 / R2 bits of our own above them (sent as triggers)
    static final int CROSS = 1, CIRCLE = 1 << 1, SQUARE = 1 << 2, TRIANGLE = 1 << 3, SELECT = 1 << 4, START = 1 << 5,
            L3 = 1 << 6, R3 = 1 << 7, L1 = 1 << 8, R1 = 1 << 9, UP = 1 << 10, DOWN = 1 << 11, LEFT = 1 << 12,
            RIGHT = 1 << 13, L2 = 1 << 20, R2 = 1 << 21;

    static final class Control {
        final String name, label;
        final int shape, bits, when, side, group;
        final boolean latch; // a tap holds it until the next tap (AIM)
        float cx, cy, r;     // laid out, px: middle, size (a disc's radius, a pill's half width, a pedal's size)

        Control(String name, int shape, int bits, int when, int side, int group, String label, boolean latch) {
            this.name = name;
            this.shape = shape;
            this.bits = bits;
            this.when = when;
            this.side = side;
            this.group = group;
            this.label = label;
            this.latch = latch;
        }

        /** The drawn shape's half width and half height */
        float halfW() {
            return shape == PEDAL ? r * 0.72f : r;
        }

        float halfH() {
            return shape == PILL ? r * 0.62f : shape == PEDAL ? r * 1.08f : r;
        }

        boolean round() {
            return shape == DISC || shape == STICK || shape == DPAD;
        }
    }

    // The controls, in drawing order. The words are the jobs in San Andreas (docs/CONTROLS.md), not PS2 names.
    final Control[] controls = {
            new Control("STICK", STICK, 0, ON_FOOT | VEHICLE, SIDE_LEFT, G_STICK, "", false),
            new Control("CROUCH", DISC, L3, ON_FOOT, SIDE_LEFT, G_STICK, "CROUCH", false),
            new Control("HORN", DISC, L3, VEHICLE, SIDE_LEFT, G_STICK, "HORN", false),
            new Control("DPAD", DPAD, UP | DOWN | LEFT | RIGHT, ON_FOOT | VEHICLE | MENU, SIDE_LEFT, G_DPAD, "", false),
            new Control("WEAPON_PREV", PILL, L2, ON_FOOT, SIDE_LEFT, G_LEFT_TOP, "WEAPON", false),
            new Control("LOOK_LEFT", PILL, L2, VEHICLE, SIDE_LEFT, G_LEFT_TOP, "LOOK L", false),
            new Control("ACTION", PILL, L1, ON_FOOT | VEHICLE, SIDE_LEFT, G_LEFT_TOP, "ACTION", false),
            new Control("WEAPON_NEXT", PILL, R2, ON_FOOT, SIDE_RIGHT, G_RIGHT_TOP, "WEAPON", false),
            new Control("LOOK_RIGHT", PILL, R2, VEHICLE, SIDE_RIGHT, G_RIGHT_TOP, "LOOK R", false),
            new Control("MISSION", PILL, R3, VEHICLE, SIDE_RIGHT, G_RIGHT_TOP, "MISSION", false),
            new Control("LOOK_BACK_CAR", PILL, L2 | R2, VEHICLE, SIDE_RIGHT, G_RIGHT_TOP, "BEHIND", false),
            // the action cluster: the PS2's diamond on foot (and in menus, where only the symbols are drawn)
            new Control("TRIANGLE", DISC, TRIANGLE, ON_FOOT | MENU, SIDE_RIGHT, G_ACTIONS, "ENTER", false),
            new Control("CIRCLE", DISC, CIRCLE, ON_FOOT | MENU, SIDE_RIGHT, G_ACTIONS, "FIRE", false),
            new Control("CROSS", DISC, CROSS, ON_FOOT | MENU, SIDE_RIGHT, G_ACTIONS, "SPRINT", false),
            new Control("SQUARE", DISC, SQUARE, ON_FOOT | MENU, SIDE_RIGHT, G_ACTIONS, "JUMP", false),
            // in a vehicle: two pedals in the corner, fire and the handbrake above, exit out of the way
            new Control("GAS", PEDAL, CROSS, VEHICLE, SIDE_RIGHT, G_ACTIONS, "GAS", false),
            new Control("BRAKE", PEDAL, SQUARE, VEHICLE, SIDE_RIGHT, G_ACTIONS, "BRAKE", false),
            new Control("HANDBRAKE", DISC, R1, VEHICLE, SIDE_RIGHT, G_ACTIONS, "H-BRAKE", false),
            new Control("FIRE_CAR", DISC, CIRCLE, VEHICLE, SIDE_RIGHT, G_ACTIONS, "FIRE", false),
            new Control("EXIT", DISC, TRIANGLE, VEHICLE, SIDE_RIGHT, G_ACTIONS, "EXIT", false),
            // on foot, the bottom-right corner: aim (a tap holds R1 until the next tap) and look back
            new Control("AIM", DISC, R1, ON_FOOT, SIDE_RIGHT, G_CORNER, "AIM", true),
            new Control("LOOK_BACK", DISC, R3, ON_FOOT, SIDE_RIGHT, G_CORNER, "BEHIND", false),
    };

    // the top-centre row: hide / show, pause (Start), camera (Select), settings menu, trainer
    static final int TOP_HIDE = 0, TOP_PAUSE = 1, TOP_CAMERA = 2, TOP_SETTINGS = 3, TOP_TRAINER = 4, TOP_COUNT = 5;
    final float[] topX = new float[TOP_COUNT];
    float topY, topHalfW, topHalfH;

    float d = 1f;                                   // px per layout unit (u times the size setting times the fit)
    float safeL, safeT, safeR, safeB;               // the area controls stay in, px
    final float[] offsets = new float[GROUPS * 2];  // the editor's moves per group, in layout units

    Control find(String name) {
        for (Control k : controls)
            if (k.name.equals(name))
                return k;
        return null;
    }

    /**
     * Lays out for a w x h landscape screen. u: px per physical unit (about 1/135 inch), size: the Size setting (1 =
     * 100 %), inset*: the display cutout (and any other edge to keep clear), px.
     */
    void layout(int w, int h, float u, float size, float insetL, float insetT, float insetR, float insetB) {
        float fit = Math.min(1f, h / u / 340f);
        d = u * size * fit;
        float m = 12 * u * Math.min(1f, fit + 0.2f);
        safeL = insetL + m;
        safeT = insetT + m;
        safeR = w - insetR - m;
        safeB = h - insetB - m;
        float bar = Math.max(0, (w - h * 4f / 3f) / 2); // each bar beside the 4:3 picture

        float rStick = 56 * d, rPad = 40 * d, rFace = 27 * d, rSmall = 20 * d, rSh = 27 * d, rPedal = 34 * d;
        float off = 1.72f * rFace, gap = 10 * d;

        // the top-centre row (its own size: small, the same on every setting)
        topHalfH = 8.5f * u;
        topHalfW = 13 * u;
        topY = insetT + 6 * u + topHalfH;
        float step = 2 * topHalfW + 8 * u;
        for (int i = 0; i < TOP_COUNT; i++)
            topX[i] = w / 2f + (i - (TOP_COUNT - 1) / 2f) * step;

        // left: the stick centred in the bar (or at the edge), the D-pad under it, L3 down and to its right
        float dpY = safeB - rPad;
        float sy = dpY - rPad - 16 * d - rStick;
        float sx = Math.max(safeL + rStick, Math.min(bar / 2, w / 2f - rStick));
        place("STICK", sx, sy, rStick);
        place("DPAD", Math.max(safeL + rPad, sx - rStick * 0.3f), dpY, rPad);
        float diag = (rStick + rSmall + 8 * d) * 0.7071f;
        place("CROUCH", sx + diag, sy + diag, rSmall);
        place("HORN", sx + diag, sy + diag, rSmall * 1.15f);

        // the shoulders in the top corners, below the top-centre row's height on a narrow screen
        float shY = safeT + rSh * 0.62f;
        float l1 = safeL + rSh, l2 = l1 + 2 * rSh + gap;
        place("WEAPON_PREV", l1, shY, rSh);
        place("LOOK_LEFT", l1, shY, rSh);
        place("ACTION", l2, shY, rSh);
        float r1 = safeR - rSh, r2 = r1 - 2 * rSh - gap;
        place("WEAPON_NEXT", r1, shY, rSh);
        place("LOOK_RIGHT", r1, shY, rSh);
        place("MISSION", r2, shY, rSh);
        place("LOOK_BACK_CAR", r1, shY + 2 * rSh * 0.62f + gap, rSh); // under LOOK R

        // right: the diamond at the stick's height, centred in the bar (or at the edge)
        float fx = Math.min(safeR - rFace - off, Math.max(w - bar / 2, w / 2f + rFace + off));
        float fy = sy;
        place("TRIANGLE", fx, fy - off, rFace);
        place("CIRCLE", fx + off, fy, rFace);
        place("CROSS", fx, fy + off, rFace);
        place("SQUARE", fx - off, fy, rFace);
        // the corner: aim, look back to its left
        float aimR = rFace * 0.82f;
        place("AIM", safeR - aimR, safeB - aimR, aimR);
        place("LOOK_BACK", safeR - 2 * aimR - gap - rSmall, safeB - rSmall, rSmall);

        // in a vehicle: Gas in the corner, Brake beside it, the handbrake beside that; fire over Gas, exit over Brake
        float pw = rPedal * 0.72f, ph = rPedal * 1.08f;
        float gx = safeR - pw, gy = safeB - ph;
        float bx = gx - 2 * pw - gap;
        place("GAS", gx, gy, rPedal);
        place("BRAKE", bx, gy, rPedal);
        place("HANDBRAKE", bx - pw - gap - rFace, safeB - rFace, rFace);
        place("FIRE_CAR", gx - pw + rFace, gy - ph - gap - rFace, rFace);
        place("EXIT", bx, gy - ph - gap - rSmall, rSmall);

        applyOffsets(w, h);
    }

    private void place(String name, float x, float y, float r) {
        Control k = find(name);
        k.cx = x;
        k.cy = y;
        k.r = r;
    }

    /** The editor's moves, each group kept inside the safe area as a whole */
    private void applyOffsets(int w, int h) {
        for (int g = 0; g < GROUPS; g++) {
            float dx = offsets[2 * g] * d, dy = offsets[2 * g + 1] * d;
            float[] b = groupBox(g, 0);
            if (b == null)
                continue;
            if (b[0] + dx < safeL)
                dx = safeL - b[0];
            if (b[2] + dx > safeR)
                dx = safeR - b[2];
            if (b[1] + dy < safeT)
                dy = safeT - b[1];
            if (b[3] + dy > safeB)
                dy = safeB - b[3];
            for (Control k : controls)
                if (k.group == g) {
                    k.cx += dx;
                    k.cy += dy;
                }
        }
    }

    /** A group's box over every set {left, top, right, bottom}, px; set 0 = all sets */
    float[] groupBox(int g, int set) {
        float[] b = null;
        for (Control k : controls) {
            if (k.group != g || (set != 0 && (k.when & set) == 0))
                continue;
            float l = k.cx - k.halfW(), t = k.cy - k.halfH(), r = k.cx + k.halfW(), bo = k.cy + k.halfH();
            if (b == null)
                b = new float[] {l, t, r, bo};
            else {
                b[0] = Math.min(b[0], l);
                b[1] = Math.min(b[1], t);
                b[2] = Math.max(b[2], r);
                b[3] = Math.max(b[3], bo);
            }
        }
        return b;
    }

    /** How far a touch may land outside a shape and still press it: a little, never as far as a neighbour */
    float slop() {
        return 7 * d;
    }

    /** (x, y) on the shape as drawn, grown by grow px on every side */
    static boolean contains(Control k, float x, float y, float grow) {
        float dx = x - k.cx, dy = y - k.cy;
        if (k.round()) {
            float rr = k.r + grow;
            return dx * dx + dy * dy <= rr * rr;
        }
        float hw = k.halfW() + grow, hh = k.halfH() + grow;
        return Math.abs(dx) <= hw && Math.abs(dy) <= hh;
    }

    /** The control (not the stick) a touch at (x, y) presses in this set, or -1: on its shape, or within the slop of
     *  it; of two, the one whose middle is nearer (relative to its size) */
    int hit(float x, float y, int set) {
        int best = -1;
        float bestD = Float.MAX_VALUE, grow = slop();
        for (int i = 0; i < controls.length; i++) {
            Control k = controls[i];
            if ((k.when & set) == 0 || k.shape == STICK)
                continue;
            if (!contains(k, x, y, grow))
                continue;
            float nx = (x - k.cx) / k.halfW(), ny = (y - k.cy) / k.halfH();
            float dd = nx * nx + ny * ny;
            if (dd < bestD) {
                best = i;
                bestD = dd;
            }
        }
        return best;
    }

    /** The top-centre button at (x, y), or -1 (its touch area a little larger than its drawing) */
    int topHit(float x, float y) {
        for (int i = 0; i < TOP_COUNT; i++)
            if (Math.abs(x - topX[i]) <= topHalfW * 1.2f && Math.abs(y - topY) <= topHalfH * 1.5f)
                return i;
        return -1;
    }

    /** The D-pad's directions at (x, y): none in its middle, two at the diagonals */
    static int dpadBits(Control k, float x, float y) {
        float dx = x - k.cx, dy = y - k.cy;
        if (Math.hypot(dx, dy) < k.r * 0.22f)
            return 0;
        double a = Math.toDegrees(Math.atan2(dy, dx)); // 0 right, 90 down
        int b = 0;
        if (a > -67.5 && a < 67.5)
            b |= RIGHT;
        if (a > 22.5 && a < 157.5)
            b |= DOWN;
        if (a > 112.5 || a < -112.5)
            b |= LEFT;
        if (a > -157.5 && a < -22.5)
            b |= UP;
        return b;
    }
}
