// [android] The on-screen controls' Java side (docs/ANDROID.md "Touch controls"). The controls are native now: the
// platform-neutral core in src/platform/touch (SDL's finger events, drawn with Dear ImGui), the same on iOS and desktop
// touchscreens. In that (default) mode this view only hands the launcher's settings over (nativeSyncPrefs) and steps
// aside (GONE: every touch reaches SDL).
//
// RETIRED, kept as a fallback until the native controls have been played on phones: with the "java_touch" preference
// (true in SharedPreferences "touch_controls") this view is the overlay as before and the native one steps aside. Do
// not add features here (docs/PLATFORM_RULES.md); delete this class, TouchLayout and TouchLayoutCheck once retired.
//
// The fallback overlay: a plain View over SDL's surface that turns touches into a virtual PS2 pad and camera drags,
// sent to native code (src/android/touch_controls.cpp). The game reads the pad as a gamepad (merged with a real one).
//
// Where everything is and what a touch hits is TouchLayout's (one set of shapes for both, checked on a desktop JVM by
// TouchLayoutCheck). San Andreas gives the same pad buttons different jobs on foot and in a vehicle; the controls follow
// the game's controls context (game/sa_controls.h, read from game memory at each pad poll and published by main.cpp as
// the game state, nativeGameState) and show the button set of the moment with its words; in the pause menu and the
// trainer only the D-pad and the face buttons (with their PS2 symbols), while the settings menu is open only the top
// row. A drag on the free right half turns the camera (the game's mouse camera: Settings > Keyboard & mouse >
// sensitivity applies); a touch on the free left half starts the stick under the thumb.
//
// The look is San Andreas' own: flat translucent discs and pills with a thin rim, Grove green on the left and sunset
// orange on the right (Palette.java), words in a condensed face, a plain ring for the stick and four separate keys for
// the D-pad. The same view is the layout editor (Controls > Edit layout in the launcher): a mock picture behind, the
// button sets to switch between, size and opacity, and each group dragged where the thumb wants it.
package io.github.batinium.sarecomp;

import android.os.Build;
import android.app.Activity;
import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Canvas;
import android.graphics.DashPathEffect;
import android.graphics.Insets;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.graphics.Shader;
import android.graphics.Typeface;
import android.os.Handler;
import android.os.Looper;
import android.util.DisplayMetrics;
import android.util.Log;
import android.view.HapticFeedbackConstants;
import android.view.MotionEvent;
import android.view.View;
import android.view.WindowInsets;

import java.util.Locale;

import static io.github.batinium.sarecomp.TouchLayout.*;

final class TouchControls extends View {
    // native side (src/android/touch_controls.cpp)
    static native void nativeSetPad(boolean on, int buttons, float lx, float ly, float rx, float ry, float lt, float rt);
    static native void nativeLook(float dx, float dy);
    static native boolean nativeLookWanted();
    static native boolean nativeRealGamepad();
    static native void nativeToggleMenu();
    static native void nativeToggleTrainer();
    static native int nativeGameState();
    static native void nativeUseNativeControls(boolean on);
    static native void nativeSyncPrefs(int mode, int size, int opacity, boolean haptics, float[] groupOffsets);

    /** The retired Java overlay instead of the native controls (a fallback; no UI, set the preference by hand) */
    static boolean javaFallback(Context c) {
        return prefs(c).getBoolean("java_touch", false);
    }

    // touch_controls.h GameStateBits
    static final int STATE_IN_VEHICLE = 1, STATE_SETTINGS_MENU = 4, STATE_TRAINER = 8, STATE_GAME = 32,
            STATE_PAUSE_MENU = 64;

    // the settings (SharedPreferences "touch_controls", shared with the launcher)
    static final int DEFAULT_OPACITY = 65, DEFAULT_SIZE = 100;

    static SharedPreferences prefs(Context c) {
        return c.getSharedPreferences("touch_controls", Context.MODE_PRIVATE);
    }

    private final TouchLayout lay = new TouchLayout();
    private final Control[] controls = lay.controls;
    private final int[] pressed = new int[controls.length]; // bits each control holds now
    private int latched;                                     // the latch controls (AIM) held by a tap, as a bit per index
    private final int[] topPointer = {-1, -1, -1, -1, -1};

    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG), line = new Paint(Paint.ANTI_ALIAS_FLAG),
            text = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Path path = new Path();
    private final RectF rect = new RectF();
    private final Handler handler = new Handler(Looper.getMainLooper());
    private final SharedPreferences prefs;
    private final boolean editor; // the layout editor (the launcher's), not over the game: no native side
    private boolean nativeMode;   // the native controls draw and take the touches: this view is GONE

    // per pointer: what it holds
    private static final int MAX_POINTERS = 10;
    private static final int HOLD_NONE = -1, HOLD_STICK = -2, HOLD_LOOK = -3, HOLD_TOP = -4, HOLD_EDIT = -5;
    private final int[] hold = new int[MAX_POINTERS];
    private final float[] lastX = new float[MAX_POINTERS], lastY = new float[MAX_POINTERS];

    // the stick: where the thumb landed, its tilt
    private int stickPointer = -1;
    private float stickCx, stickCy, stickX, stickY;

    private float opacity = DEFAULT_OPACITY / 100f, dp = 1f;
    private boolean shown = true, haptics = true;
    private int mode; // 0 auto, 1 on, 2 off
    private int gameState;
    private boolean realPad;

    TouchControls(Context c) {
        this(c, false);
    }

    TouchControls(Context c, boolean editor) {
        super(c);
        this.editor = editor;
        prefs = prefs(c);
        java.util.Arrays.fill(hold, HOLD_NONE);
        line.setStyle(Paint.Style.STROKE);
        line.setStrokeCap(Paint.Cap.ROUND);
        line.setStrokeJoin(Paint.Join.ROUND);
        text.setTextAlign(Paint.Align.CENTER);
        text.setTypeface(Typeface.create("sans-serif-condensed", Typeface.BOLD));
        if (!editor) {
            nativeMode = !javaFallback(c);
            try {
                nativeUseNativeControls(nativeMode);
            } catch (UnsatisfiedLinkError e) {
                Log.w("sa", "touch controls: " + e);
                nativeMode = false;
            }
        }
        readSettings();
        setFocusable(false);
        if (nativeMode) {
            setVisibility(GONE);
            return;
        }
        if (!editor)
            poll.run();
    }

    /** The launcher's settings to the native controls (they keep their own when these did not change since) */
    private void syncPrefs() {
        float[] offsets = new float[GROUPS * 2];
        for (int g = 0; g < GROUPS; g++) {
            offsets[2 * g] = prefs.getFloat("group" + g + "_x", 0f);
            offsets[2 * g + 1] = prefs.getFloat("group" + g + "_y", 0f);
        }
        try {
            nativeSyncPrefs(prefs.getInt("mode", 0), prefs.getInt("size", DEFAULT_SIZE), prefs.getInt("opacity", DEFAULT_OPACITY),
                    prefs.getBoolean("haptics", true), offsets);
        } catch (UnsatisfiedLinkError e) {
            Log.w("sa", "touch controls: " + e);
        }
    }

    void readSettings() {
        if (nativeMode) {
            syncPrefs();
            return;
        }
        mode = prefs.getInt("mode", 0);
        opacity = prefs.getInt("opacity", DEFAULT_OPACITY) / 100f;
        haptics = prefs.getBoolean("haptics", true);
        for (int g = 0; g < GROUPS; g++) {
            lay.offsets[2 * g] = prefs.getFloat("group" + g + "_x", 0f);
            lay.offsets[2 * g + 1] = prefs.getFloat("group" + g + "_y", 0f);
        }
        layoutControls();
        invalidate();
    }

    // the game's state ten times a second (the button set), a real gamepad five times a second (Auto mode)
    private int pollCount;
    private final Runnable poll = new Runnable() {
        @Override
        public void run() {
            try {
                int s = nativeGameState();
                if ((pollCount++ & 1) == 0) {
                    boolean pad = nativeRealGamepad();
                    if (pad != realPad) {
                        realPad = pad;
                        if (visibleNow())
                            sendPad();
                        else
                            releaseAll();
                        invalidate();
                    }
                }
                setGameState(s);
            } catch (UnsatisfiedLinkError e) {
                Log.w("sa", "touch controls: " + e);
                return; // no native side: nothing to poll
            }
            handler.postDelayed(this, 100);
        }
    };

    private void setGameState(int s) {
        if (s == gameState)
            return;
        int before = set(gameState);
        gameState = s;
        if (set(s) != before)
            releaseControlsNotIn(set(s));
        invalidate();
    }

    /** The controls are drawn and take touches: On, or Auto without a real gamepad; and not hidden by the top button */
    boolean visibleNow() {
        return editor || mode == 1 || (mode == 0 && !realPad);
    }

    /** The button set of the moment: ON_FOOT, VEHICLE or MENU, or 0 (the settings menu: only the top row) */
    private static int set(int state) {
        if ((state & STATE_SETTINGS_MENU) != 0)
            return 0;
        if ((state & (STATE_PAUSE_MENU | STATE_TRAINER)) != 0)
            return MENU;
        return (state & STATE_IN_VEHICLE) != 0 ? VEHICLE : ON_FOOT;
    }

    private boolean controlShown(Control k) {
        return shown && visibleNow() && (k.when & set(gameState)) != 0;
    }

    @Override
    protected void onSizeChanged(int w, int h, int ow, int oh) {
        super.onSizeChanged(w, h, ow, oh);
        layoutControls();
        sendPad(); // the pad's state once laid out (the game sees the pad from the start)
    }

    @Override
    public WindowInsets onApplyWindowInsets(WindowInsets in) {
        layoutControls();
        invalidate();
        return super.onApplyWindowInsets(in);
    }

    /** px per physical unit (about 1/135 inch): the screen's real density when it reports a sane one */
    private float unit() {
        DisplayMetrics dm = getResources().getDisplayMetrics();
        float u = (dm.xdpi + dm.ydpi) / 2 / 135f;
        return u > dm.density * 0.6f && u < dm.density * 1.6f ? u : dm.density;
    }

    private void layoutControls() {
        int w = getWidth(), h = getHeight();
        if (w == 0 || h == 0)
            return;
        dp = getResources().getDisplayMetrics().density;
        float size = prefs.getInt("size", DEFAULT_SIZE) / 100f;
        // a punch hole or notch: nothing under it (the game draws there, LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS)
        Insets cut = Insets.NONE;
        WindowInsets wi = getRootWindowInsets();
        if (wi != null && Build.VERSION.SDK_INT >= 30)
            cut = wi.getInsetsIgnoringVisibility(WindowInsets.Type.displayCutout());
        else if (wi != null && wi.getDisplayCutout() != null) // Android 10
            cut = Insets.of(wi.getDisplayCutout().getSafeInsetLeft(), wi.getDisplayCutout().getSafeInsetTop(),
                    wi.getDisplayCutout().getSafeInsetRight(), wi.getDisplayCutout().getSafeInsetBottom());
        lay.layout(w, h, unit(), size, cut.left, cut.top, cut.right, cut.bottom);
        if (editor)
            layoutToolbar(w);
    }

    // ------------------------------------------------------------------------------------------------------ touches

    @Override
    public boolean onTouchEvent(MotionEvent e) {
        int action = e.getActionMasked();
        switch (action) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN: {
                int idx = e.getActionIndex();
                int id = e.getPointerId(idx);
                if (id >= MAX_POINTERS)
                    return true;
                boolean took = down(id, e.getX(idx), e.getY(idx));
                if (action == MotionEvent.ACTION_DOWN && !took)
                    return false; // to SDL (a menu's click)
                break;
            }
            case MotionEvent.ACTION_MOVE:
                for (int i = 0; i < e.getPointerCount(); i++) {
                    int id = e.getPointerId(i);
                    if (id < MAX_POINTERS)
                        move(id, e.getX(i), e.getY(i));
                }
                break;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP: {
                int idx = e.getActionIndex();
                int id = e.getPointerId(idx);
                if (id < MAX_POINTERS)
                    up(id, e.getX(idx), e.getY(idx));
                break;
            }
            case MotionEvent.ACTION_CANCEL:
                releaseAll();
                break;
            default:
                break;
        }
        return true;
    }

    private boolean down(int id, float x, float y) {
        if (editor)
            return editDown(id, x, y);
        int top = lay.topHit(x, y);
        if (top >= 0) {
            hold[id] = HOLD_TOP;
            topPointer[top] = id;
            if (top == TOP_PAUSE || top == TOP_CAMERA)
                sendPad();
            buzz();
            invalidate();
            return true;
        }
        if (!shown || !visibleNow())
            return false;
        int s = set(gameState);
        int i = lay.hit(x, y, s);
        if (i >= 0) {
            hold[id] = i;
            press(i, x, y);
            buzz();
            sendPad();
            invalidate();
            return true;
        }
        boolean look;
        try {
            look = nativeLookWanted();
        } catch (UnsatisfiedLinkError e) {
            look = false;
        }
        if (x < getWidth() / 2f && stickPointer < 0 && (s == ON_FOOT || s == VEHICLE) && (look || (gameState & STATE_GAME) == 0)) {
            // the stick, re-centred under the thumb
            stickPointer = id;
            hold[id] = HOLD_STICK;
            stickCx = x;
            stickCy = y;
            stickX = stickY = 0f;
            sendPad();
            invalidate();
            return true;
        }
        if (look && x >= getWidth() / 2f) {
            hold[id] = HOLD_LOOK;
            lastX[id] = x;
            lastY[id] = y;
            return true;
        }
        return false;
    }

    private void move(int id, float x, float y) {
        int h = hold[id];
        if (h == HOLD_EDIT) {
            editMove(id, x, y);
        } else if (h == HOLD_STICK) {
            Control k = controls[0];
            float dx = x - stickCx, dy = y - stickCy, max = k.r * 0.75f, len = (float) Math.hypot(dx, dy);
            if (len > max) { // the centre follows a thumb past the edge
                stickCx = x - dx / len * max;
                stickCy = y - dy / len * max;
                dx = dx / len * max;
                dy = dy / len * max;
            }
            stickX = dx / max;
            stickY = dy / max;
            sendPad();
            invalidate();
        } else if (h == HOLD_LOOK) {
            float dx = (x - lastX[id]) / dp * 3f, dy = (y - lastY[id]) / dp * 3f; // 3 mouse counts per dp
            lastX[id] = x;
            lastY[id] = y;
            if (dx != 0 || dy != 0)
                nativeLook(dx, dy);
        } else if (h >= 0) {
            Control k = controls[h];
            if (k.shape == DPAD) {
                press(h, x, y);
                sendPad();
                invalidate();
                return;
            }
            if (k.latch)
                return;
            // a finger slides from one button to its neighbour (Square to Cross, Gas to Brake)
            int now = lay.hit(x, y, set(gameState));
            if (now >= 0 && now != h && controls[now].shape != DPAD && !controls[now].latch) {
                pressed[h] = 0;
                hold[id] = now;
                press(now, x, y);
                buzz();
                sendPad();
                invalidate();
            }
        }
    }

    private void up(int id, float x, float y) {
        int h = hold[id];
        hold[id] = HOLD_NONE;
        if (h == HOLD_EDIT) {
            editUp(id, x, y);
            return;
        }
        if (h == HOLD_STICK) {
            stickPointer = -1;
            stickX = stickY = 0f;
        } else if (h == HOLD_TOP) {
            for (int t = 0; t < TOP_COUNT; t++)
                if (topPointer[t] == id) {
                    topPointer[t] = -1;
                    if (lay.topHit(x, y) == t)
                        topTapped(t);
                }
        } else if (h >= 0) {
            if (!controls[h].latch)
                pressed[h] = 0;
        }
        sendPad();
        invalidate();
    }

    private void topTapped(int t) {
        try {
            switch (t) {
                case TOP_HIDE:
                    shown = !shown;
                    if (!shown)
                        releaseControls();
                    break;
                case TOP_SETTINGS:
                    nativeToggleMenu();
                    break;
                case TOP_TRAINER:
                    nativeToggleTrainer();
                    break;
                default:
                    break; // pause / camera: held as Start / Select while touched (sendPad)
            }
        } catch (UnsatisfiedLinkError e) {
            Log.w("sa", "touch controls: " + e);
        }
    }

    private void press(int i, float x, float y) {
        Control k = controls[i];
        if (k.shape == DPAD) {
            pressed[i] = dpadBits(k, x, y);
        } else if (k.latch) {
            latched ^= 1 << i; // AIM: a tap holds it, the next lets go
            pressed[i] = (latched & (1 << i)) != 0 ? k.bits : 0;
        } else {
            pressed[i] = k.bits;
        }
    }

    private void buzz() {
        if (haptics)
            performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
    }

    private void releaseControlsNotIn(int set) {
        for (int id = 0; id < MAX_POINTERS; id++) {
            int h = hold[id];
            if (h >= 0 && (controls[h].when & set) == 0)
                hold[id] = HOLD_NONE;
            if (h == HOLD_STICK && set != ON_FOOT && set != VEHICLE) {
                hold[id] = HOLD_NONE;
                stickPointer = -1;
                stickX = stickY = 0;
            }
        }
        for (int i = 0; i < controls.length; i++)
            if ((controls[i].when & set) == 0) {
                pressed[i] = 0;
                latched &= ~(1 << i); // AIM lets go when CJ gets into a car or a menu opens
            }
        sendPad();
    }

    private void releaseControls() {
        for (int id = 0; id < MAX_POINTERS; id++)
            if (hold[id] != HOLD_TOP)
                hold[id] = HOLD_NONE;
        java.util.Arrays.fill(pressed, 0);
        latched = 0;
        stickPointer = -1;
        stickX = stickY = 0f;
    }

    /** Nothing held: the game went to the background, a gamepad took over */
    void releaseAll() {
        releaseControls();
        java.util.Arrays.fill(hold, HOLD_NONE);
        java.util.Arrays.fill(topPointer, -1);
        sendPad();
        invalidate();
    }

    private void sendPad() {
        if (editor || nativeMode)
            return;
        int bits = 0;
        for (int p : pressed)
            bits |= p;
        if (topPointer[TOP_PAUSE] >= 0)
            bits |= START;
        if (topPointer[TOP_CAMERA] >= 0)
            bits |= SELECT;
        boolean on = visibleNow();
        try {
            nativeSetPad(on, bits & 0x3FFF, stickX, stickY, 0f, 0f, (bits & L2) != 0 ? 1f : 0f, (bits & R2) != 0 ? 1f : 0f);
        } catch (UnsatisfiedLinkError e) {
            Log.w("sa", "touch controls: " + e);
        }
    }

    // ------------------------------------------------------------------------------------------------------ the editor

    // the toolbar: the button sets, size, opacity, reset, done
    private static final String[] TOOLS = {"On foot", "Vehicle", "Menus", "Size −", "Size +", "Opacity −", "Opacity +", "Reset", "Done"};
    private static final int TOOL_FOOT = 0, TOOL_CAR = 1, TOOL_MENU = 2, TOOL_SMALLER = 3, TOOL_BIGGER = 4,
            TOOL_FAINTER = 5, TOOL_STRONGER = 6, TOOL_RESET = 7, TOOL_DONE = 8;
    private final RectF[] toolRect = new RectF[TOOLS.length];
    private int editGroup = -1;
    private float editLastX, editLastY;

    /** Two centred rows between the shoulder buttons: the button sets, then size / opacity / reset / done */
    private void layoutToolbar(int w) {
        float u = unit(), hh = 14 * u, padX = 11 * u, gap = 6 * u;
        text.setTextSize(12.5f * u);
        float y = lay.safeT + 4 * u;
        int[][] rows = {{TOOL_FOOT, TOOL_CAR, TOOL_MENU}, {TOOL_SMALLER, TOOL_BIGGER, TOOL_FAINTER, TOOL_STRONGER, TOOL_RESET, TOOL_DONE}};
        for (int[] row : rows) {
            float total = -gap;
            for (int t : row)
                total += text.measureText(TOOLS[t]) + 2 * padX + gap;
            float x = (w - total) / 2;
            for (int t : row) {
                float bw = text.measureText(TOOLS[t]) + 2 * padX;
                toolRect[t] = new RectF(x, y, x + bw, y + 2 * hh);
                x += bw + gap;
            }
            y += 2 * hh + gap;
        }
    }

    private boolean editDown(int id, float x, float y) {
        for (int t = 0; t < TOOLS.length; t++)
            if (toolRect[t] != null && toolRect[t].contains(x, y)) {
                tool(t);
                buzz();
                return true;
            }
        int i = lay.hit(x, y, set(gameState));
        if (i < 0 && set(gameState) != MENU && Math.hypot(x - controls[0].cx, y - controls[0].cy) <= controls[0].r)
            i = 0; // the stick's resting place
        editGroup = i >= 0 ? controls[i].group : -1;
        if (editGroup >= 0) {
            hold[id] = HOLD_EDIT;
            editLastX = x;
            editLastY = y;
            buzz();
        }
        invalidate();
        return true;
    }

    private void editMove(int id, float x, float y) {
        if (editGroup < 0)
            return;
        lay.offsets[2 * editGroup] += (x - editLastX) / lay.d;
        lay.offsets[2 * editGroup + 1] += (y - editLastY) / lay.d;
        editLastX = x;
        editLastY = y;
        layoutControls();
        // the layout clamps the group into the safe area: keep the stored move where it ended up
        invalidate();
    }

    private void editUp(int id, float x, float y) {
        if (editGroup >= 0)
            saveOffsets();
        invalidate();
    }

    private void saveOffsets() {
        // what the clamp left of each move (dragged past an edge: the group stays at the edge, the offset with it)
        float[] before = lay.offsets.clone();
        java.util.Arrays.fill(lay.offsets, 0f);
        layoutControls();
        float[][] home = new float[GROUPS][];
        for (int g = 0; g < GROUPS; g++)
            home[g] = lay.groupBox(g, 0);
        System.arraycopy(before, 0, lay.offsets, 0, before.length);
        layoutControls();
        SharedPreferences.Editor e = prefs.edit();
        for (int g = 0; g < GROUPS; g++) {
            float[] now = lay.groupBox(g, 0);
            if (home[g] == null || now == null)
                continue;
            lay.offsets[2 * g] = (now[0] - home[g][0]) / lay.d;
            lay.offsets[2 * g + 1] = (now[1] - home[g][1]) / lay.d;
            e.putFloat("group" + g + "_x", lay.offsets[2 * g]).putFloat("group" + g + "_y", lay.offsets[2 * g + 1]);
        }
        e.apply();
    }

    private void tool(int t) {
        SharedPreferences.Editor e = prefs.edit();
        switch (t) {
            case TOOL_FOOT: setGameState(STATE_GAME); break;
            case TOOL_CAR: setGameState(STATE_GAME | STATE_IN_VEHICLE); break;
            case TOOL_MENU: setGameState(STATE_PAUSE_MENU); break;
            case TOOL_SMALLER: e.putInt("size", Math.max(70, prefs.getInt("size", DEFAULT_SIZE) - 10)); break;
            case TOOL_BIGGER: e.putInt("size", Math.min(140, prefs.getInt("size", DEFAULT_SIZE) + 10)); break;
            case TOOL_FAINTER: e.putInt("opacity", Math.max(30, prefs.getInt("opacity", DEFAULT_OPACITY) - 10)); break;
            case TOOL_STRONGER: e.putInt("opacity", Math.min(100, prefs.getInt("opacity", DEFAULT_OPACITY) + 10)); break;
            case TOOL_RESET:
                for (int g = 0; g < GROUPS; g++)
                    e.remove("group" + g + "_x").remove("group" + g + "_y");
                e.remove("size").remove("opacity");
                break;
            case TOOL_DONE:
                if (getContext() instanceof Activity)
                    ((Activity) getContext()).finish();
                return;
            default:
                break;
        }
        e.commit();
        editGroup = -1;
        readSettings();
    }

    /** For the editor's screenshots and the preview: which button set to show (TOOL_FOOT / TOOL_CAR / TOOL_MENU) */
    void showSet(String which) {
        tool("vehicle".equals(which) ? TOOL_CAR : "menu".equals(which) ? TOOL_MENU : TOOL_FOOT);
    }

    // ------------------------------------------------------------------------------------------------------ drawing

    private int col(float a, int rgb) {
        return Palette.a(a * opacity, rgb);
    }

    private static int accent(Control k) {
        return k.side == SIDE_LEFT ? Palette.GREEN : Palette.ORANGE;
    }

    @Override
    protected void onDraw(Canvas c) {
        line.setStrokeWidth(Math.max(1.5f, 1.5f * dp));
        if (editor)
            drawMockPicture(c);
        else
            drawTop(c);
        if (!shown || !visibleNow())
            return;
        for (int i = 0; i < controls.length; i++) {
            Control k = controls[i];
            if (!controlShown(k))
                continue;
            boolean held = pressed[i] != 0;
            switch (k.shape) {
                case STICK: drawStick(c, k); break;
                case DISC: drawDisc(c, k, held); break;
                case PILL: drawPill(c, k, held); break;
                case DPAD: drawDpad(c, k, pressed[i]); break;
                case PEDAL: drawPedal(c, k, held); break;
                default: break;
            }
        }
        if (editor)
            drawEditor(c);
    }

    /** A word centred at (x, y), shrunk to fit maxW */
    private void word(Canvas c, String s, float x, float y, float maxW, float size, int color) {
        text.setTextSize(size);
        text.setLetterSpacing(0.04f);
        float tw = text.measureText(s);
        if (tw > maxW && tw > 0)
            text.setTextSize(size * maxW / tw);
        text.setColor(color);
        c.drawText(s, x, y - (text.descent() + text.ascent()) / 2, text);
        text.setLetterSpacing(0);
    }

    /** The PS2's colours for its face buttons' symbols */
    private static int faceRgb(int b) {
        switch (b) {
            case TRIANGLE: return 0x5ADCAA;
            case CIRCLE: return 0xFF696E;
            case CROSS: return 0x7DAAFF;
            case SQUARE: return 0xF096DC;
            default: return Palette.INK;
        }
    }

    private void drawSymbol(Canvas c, int bits, float x, float y, float g) {
        switch (bits) {
            case TRIANGLE:
                path.reset();
                path.moveTo(x, y - g);
                path.lineTo(x + g * 0.95f, y + g * 0.7f);
                path.lineTo(x - g * 0.95f, y + g * 0.7f);
                path.close();
                c.drawPath(path, line);
                break;
            case CIRCLE:
                c.drawCircle(x, y, g * 0.85f, line);
                break;
            case CROSS:
                c.drawLine(x - g * 0.75f, y - g * 0.75f, x + g * 0.75f, y + g * 0.75f, line);
                c.drawLine(x - g * 0.75f, y + g * 0.75f, x + g * 0.75f, y - g * 0.75f, line);
                break;
            default:
                rect.set(x - g * 0.72f, y - g * 0.72f, x + g * 0.72f, y + g * 0.72f);
                c.drawRect(rect, line);
                break;
        }
    }

    /** A round button: translucent glass with a thin rim; its job in words (a face button also its PS2 symbol, small,
     *  above the word; in menus the symbol alone); filled with its colour while held */
    private void drawDisc(Canvas c, Control k, boolean held) {
        float x = k.cx, y = k.cy, r = k.r;
        boolean face = (k.bits & (TRIANGLE | CIRCLE | CROSS | SQUARE)) != 0 && k.shape == DISC && k.group == G_ACTIONS;
        boolean menu = set(gameState) == MENU;
        int ac = menu && face ? faceRgb(k.bits) : accent(k);
        if (held) {
            fill.setColor(col(0.22f, ac));
            c.drawCircle(x, y, r * 1.16f, fill);
        }
        fill.setColor(held ? col(0.88f, ac) : col(0.4f, Palette.GLASS));
        c.drawCircle(x, y, r, fill);
        line.setColor(col(held ? 1f : 0.7f, ac));
        c.drawCircle(x, y, r - line.getStrokeWidth() / 2, line);
        float sw = line.getStrokeWidth();
        if (face && menu) {
            line.setStrokeWidth(Math.max(sw, r * 0.1f));
            line.setColor(held ? col(1f, Palette.GLASS) : col(1f, ac));
            drawSymbol(c, k.bits, x, y, r * 0.4f);
            line.setStrokeWidth(sw);
            return;
        }
        int ink = held ? col(1f, Palette.GLASS) : col(0.95f, Palette.INK);
        if (face) {
            line.setStrokeWidth(Math.max(sw * 0.8f, r * 0.06f));
            line.setColor(held ? col(1f, Palette.GLASS) : col(0.95f, faceRgb(k.bits)));
            drawSymbol(c, k.bits, x, y - r * 0.38f, r * 0.15f);
            line.setStrokeWidth(sw);
            word(c, k.label, x, y + r * 0.14f, r * 1.6f, r * 0.36f, ink);
        } else {
            word(c, k.label, x, y, r * 1.62f, r * 0.38f, ink);
        }
    }

    /** A shoulder button: a pill with a rim; the weapon buttons carry an arrow towards their side */
    private void drawPill(Canvas c, Control k, boolean held) {
        float x = k.cx, y = k.cy, hw = k.halfW(), hh = k.halfH();
        int ac = accent(k);
        rect.set(x - hw, y - hh, x + hw, y + hh);
        fill.setColor(held ? col(0.88f, ac) : col(0.4f, Palette.GLASS));
        c.drawRoundRect(rect, hh, hh, fill);
        float sw = line.getStrokeWidth();
        rect.inset(sw / 2, sw / 2);
        line.setColor(col(held ? 1f : 0.7f, ac));
        c.drawRoundRect(rect, hh, hh, line);
        int ink = held ? col(1f, Palette.GLASS) : col(0.95f, Palette.INK);
        int arrow = k.name.equals("WEAPON_PREV") ? -1 : k.name.equals("WEAPON_NEXT") ? 1 : 0;
        if (arrow == 0) {
            word(c, k.label, x, y, hw * 1.55f, hh * 0.78f, ink);
            return;
        }
        // the arrow at the outer end, the word beside it
        float ax = x + arrow * hw * 0.62f, a = hh * 0.32f;
        line.setColor(ink);
        line.setStrokeWidth(sw * 1.4f);
        c.drawLine(ax - arrow * a * 0.5f, y - a, ax + arrow * a * 0.5f, y, line);
        c.drawLine(ax + arrow * a * 0.5f, y, ax - arrow * a * 0.5f, y + a, line);
        line.setStrokeWidth(sw);
        word(c, k.label, x - arrow * hw * 0.16f, y, hw * 1.2f, hh * 0.72f, ink);
    }

    /** Gas / Brake: a tall rounded tile with three grip lines and its word, filled while held */
    private void drawPedal(Canvas c, Control k, boolean held) {
        float x = k.cx, y = k.cy, hw = k.halfW(), hh = k.halfH();
        int ac = k.bits == CROSS ? Palette.GREEN : Palette.ORANGE;
        rect.set(x - hw, y - hh, x + hw, y + hh);
        fill.setColor(held ? col(0.88f, ac) : col(0.4f, Palette.GLASS));
        c.drawRoundRect(rect, hw * 0.45f, hw * 0.45f, fill);
        float sw = line.getStrokeWidth();
        rect.inset(sw / 2, sw / 2);
        line.setColor(col(held ? 1f : 0.75f, ac));
        c.drawRoundRect(rect, hw * 0.45f, hw * 0.45f, line);
        line.setColor(held ? col(0.7f, Palette.GLASS) : col(0.4f, Palette.INK));
        for (int i = 0; i < 3; i++) {
            float ly = y + hh * (0.2f + i * 0.2f);
            c.drawLine(x - hw * 0.45f, ly, x + hw * 0.45f, ly, line);
        }
        word(c, k.label, x, y - hh * 0.42f, hw * 1.6f, hw * 0.5f, held ? col(1f, Palette.GLASS) : col(0.95f, Palette.INK));
    }

    /** The stick: a plain ring (at the thumb while held) and a solid knob, tethered while tilted */
    private void drawStick(Canvas c, Control k) {
        boolean held = stickPointer >= 0;
        float x = held ? stickCx : k.cx, y = held ? stickCy : k.cy, r = k.r;
        int ac = accent(k);
        fill.setColor(col(0.25f, Palette.GLASS));
        c.drawCircle(x, y, r, fill);
        float sw = line.getStrokeWidth();
        line.setStrokeWidth(sw * 1.5f);
        line.setColor(col(held ? 0.9f : 0.55f, ac));
        c.drawCircle(x, y, r - sw, line);
        line.setStrokeWidth(sw);
        // four ticks: the directions
        line.setColor(col(0.4f, Palette.INK));
        for (int i = 0; i < 4; i++) {
            float ca = (float) Math.cos(i * Math.PI / 2), sa = (float) Math.sin(i * Math.PI / 2);
            c.drawLine(x + ca * r * 0.78f, y + sa * r * 0.78f, x + ca * r * 0.88f, y + sa * r * 0.88f, line);
        }
        float kr = r * 0.55f, kx = x + stickX * kr, ky = y + stickY * kr;
        if (held) {
            line.setColor(col(0.5f, ac));
            line.setStrokeWidth(sw * 2.5f);
            c.drawLine(x, y, kx, ky, line);
            line.setStrokeWidth(sw);
        }
        fill.setColor(col(held ? 0.85f : 0.55f, ac));
        c.drawCircle(kx, ky, r * 0.42f, fill);
        fill.setColor(col(0.5f, Palette.GLASS));
        c.drawCircle(kx, ky, r * 0.14f, fill);
    }

    /** The D-pad: four separate rounded keys around an empty middle, a chevron in each; "RADIO" over it in a vehicle */
    private void drawDpad(Canvas c, Control k, int held) {
        float x = k.cx, y = k.cy, r = k.r, a = r * 0.33f, o = r * 0.64f;
        int ac = accent(k);
        final int[] dirs = {UP, RIGHT, DOWN, LEFT};
        float sw = line.getStrokeWidth();
        for (int i = 0; i < 4; i++) {
            boolean on = (held & dirs[i]) != 0;
            c.save();
            c.rotate(90 * i, x, y);
            rect.set(x - a, y - o - a, x + a, y - o + a);
            fill.setColor(on ? col(0.88f, ac) : col(0.4f, Palette.GLASS));
            c.drawRoundRect(rect, a * 0.4f, a * 0.4f, fill);
            rect.inset(sw / 2, sw / 2);
            line.setColor(col(on ? 1f : 0.7f, ac));
            c.drawRoundRect(rect, a * 0.4f, a * 0.4f, line);
            line.setColor(on ? col(1f, Palette.GLASS) : col(0.9f, Palette.INK));
            float cy0 = y - o, w = a * 0.42f;
            c.drawLine(x - w, cy0 + w * 0.45f, x, cy0 - w * 0.45f, line);
            c.drawLine(x, cy0 - w * 0.45f, x + w, cy0 + w * 0.45f, line);
            c.restore();
        }
        if (set(gameState) == VEHICLE)
            word(c, "RADIO", x + r * 0.78f, y - r * 0.78f, r * 0.7f, r * 0.22f, col(0.9f, ac));
    }

    /** The top row: small faint pills with our own glyphs - three dots (hide / show), two bars (pause), a camera, a
     *  gear (settings), a four-point spark (trainer) */
    private void drawTop(Canvas c) {
        float hw = lay.topHalfW, hh = lay.topHalfH, tr = hh * 1.15f, ta = shown ? 1f : 0.7f, y = lay.topY;
        for (int i = 0; i < TOP_COUNT; i++) {
            boolean held = topPointer[i] >= 0;
            rect.set(lay.topX[i] - hw, y - hh, lay.topX[i] + hw, y + hh);
            fill.setColor(held ? Palette.a(0.85f, Palette.ORANGE) : Palette.a(0.35f * ta, Palette.GLASS));
            c.drawRoundRect(rect, hh, hh, fill);
            line.setColor(Palette.a(0.35f * ta, Palette.INK));
            c.drawRoundRect(rect, hh, hh, line);
        }
        // hide / show: three green dots, struck through while hidden
        float x = lay.topX[TOP_HIDE];
        fill.setColor(Palette.a(0.85f * ta, Palette.GREEN));
        for (int d = -1; d <= 1; d++)
            c.drawCircle(x + d * tr * 0.5f, y, tr * 0.15f, fill);
        if (!shown) {
            line.setColor(Palette.a(0.8f, Palette.INK));
            c.drawLine(x - hw * 0.6f, y + hh * 0.55f, x + hw * 0.6f, y - hh * 0.55f, line);
        }
        // pause: two bars
        x = lay.topX[TOP_PAUSE];
        fill.setColor(Palette.a(0.85f * ta, Palette.INK));
        rect.set(x - tr * 0.32f, y - tr * 0.36f, x - tr * 0.1f, y + tr * 0.36f);
        c.drawRoundRect(rect, tr * 0.05f, tr * 0.05f, fill);
        rect.set(x + tr * 0.1f, y - tr * 0.36f, x + tr * 0.32f, y + tr * 0.36f);
        c.drawRoundRect(rect, tr * 0.05f, tr * 0.05f, fill);
        // camera: a body and a lens
        x = lay.topX[TOP_CAMERA];
        line.setColor(Palette.a(0.85f * ta, Palette.INK));
        rect.set(x - tr * 0.5f, y - tr * 0.26f, x + tr * 0.5f, y + tr * 0.38f);
        c.drawRoundRect(rect, tr * 0.1f, tr * 0.1f, line);
        c.drawCircle(x, y + tr * 0.06f, tr * 0.17f, line);
        c.drawLine(x - tr * 0.2f, y - tr * 0.26f, x - tr * 0.1f, y - tr * 0.4f, line);
        c.drawLine(x - tr * 0.1f, y - tr * 0.4f, x + tr * 0.1f, y - tr * 0.4f, line);
        c.drawLine(x + tr * 0.1f, y - tr * 0.4f, x + tr * 0.2f, y - tr * 0.26f, line);
        // settings: an orange gear
        x = lay.topX[TOP_SETTINGS];
        line.setColor(Palette.a(0.9f * ta, Palette.ORANGE));
        c.drawCircle(x, y, tr * 0.32f, line);
        for (int t = 0; t < 8; t++) {
            double a = t * Math.PI / 4;
            float ca = (float) Math.cos(a), sa = (float) Math.sin(a);
            c.drawLine(x + ca * tr * 0.36f, y + sa * tr * 0.36f, x + ca * tr * 0.52f, y + sa * tr * 0.52f, line);
        }
        // trainer: a green four-point spark and a small gold twinkle
        x = lay.topX[TOP_TRAINER];
        float so = tr * 0.48f, si = tr * 0.12f, sx = x - tr * 0.1f, sy = y + tr * 0.04f;
        path.reset();
        for (int p = 0; p < 8; p++) {
            double a = -Math.PI / 2 + p * Math.PI / 4;
            float rad = (p & 1) == 0 ? so : si;
            float px = sx + (float) Math.cos(a) * rad, py = sy + (float) Math.sin(a) * rad;
            if (p == 0)
                path.moveTo(px, py);
            else
                path.lineTo(px, py);
        }
        path.close();
        fill.setColor(Palette.a(0.9f * ta, Palette.GREEN));
        c.drawPath(path, fill);
        fill.setColor(Palette.a(0.9f * ta, Palette.GOLD));
        c.drawCircle(x + tr * 0.42f, y - tr * 0.34f, tr * 0.1f, fill);
    }

    /** The editor's backdrop: a stand-in for the game - the 4:3 picture (a dusk sky over a dark street, our own
     *  drawing), the radar and the money / health corner where the game draws them, black bars beside it */
    private void drawMockPicture(Canvas c) {
        int w = getWidth(), h = getHeight();
        c.drawColor(0xFF000000);
        float pw = Math.min(w, h * 4f / 3f), left = (w - pw) / 2;
        fill.setShader(new LinearGradient(0, 0, 0, h, new int[] {0xFF2A1840, 0xFF7A3A3C, 0xFF2A2230, 0xFF1A1A1E},
                new float[] {0f, 0.45f, 0.62f, 1f}, Shader.TileMode.CLAMP));
        c.drawRect(left, 0, left + pw, h, fill);
        fill.setShader(null);
        fill.setColor(0xFF140E18); // a skyline
        float base = h * 0.6f;
        float[][] towers = {{0.05f, 0.14f, 0.3f}, {0.14f, 0.2f, 0.18f}, {0.24f, 0.33f, 0.36f}, {0.55f, 0.63f, 0.28f},
                {0.63f, 0.7f, 0.4f}, {0.78f, 0.9f, 0.22f}};
        for (float[] t : towers)
            c.drawRect(left + pw * t[0], base - h * t[2], left + pw * t[1], base + 1, fill);
        // the HUD: the radar bottom left, the weapon / clock / money / health top right (the 640x448 picture's places)
        float sx = pw / 640f, sy = h / 448f;
        line.setColor(0x80FFFFFF);
        fill.setColor(0x40000000);
        c.drawCircle(left + 78 * sx, 372 * sy, 40 * sy, fill);
        c.drawCircle(left + 78 * sx, 372 * sy, 40 * sy, line);
        rect.set(left + 440 * sx, 22 * sy, left + 612 * sx, 108 * sy);
        c.drawRoundRect(rect, 6 * sy, 6 * sy, fill);
        c.drawRoundRect(rect, 6 * sy, 6 * sy, line);
        word(c, "HUD", rect.centerX(), rect.centerY(), rect.width(), 16 * sy, 0x80FFFFFF);
    }

    private void drawEditor(Canvas c) {
        float u = unit();
        // the selected group's box and its name
        if (editGroup >= 0) {
            float[] b = lay.groupBox(editGroup, set(gameState));
            if (b != null) {
                line.setColor(0xE0000000 | Palette.GOLD);
                line.setPathEffect(new DashPathEffect(new float[] {8 * u, 5 * u}, 0));
                rect.set(b[0] - 5 * u, b[1] - 5 * u, b[2] + 5 * u, b[3] + 5 * u);
                c.drawRoundRect(rect, 8 * u, 8 * u, line);
                line.setPathEffect(null);
                word(c, GROUP_NAMES[editGroup], rect.centerX(), rect.top - 10 * u, 300 * u, 13 * u, 0xFF000000 | Palette.GOLD);
            }
        }
        // the toolbar
        int s = set(gameState);
        for (int t = 0; t < TOOLS.length; t++) {
            RectF r = toolRect[t];
            if (r == null)
                continue;
            boolean on = (t == TOOL_FOOT && s == ON_FOOT) || (t == TOOL_CAR && s == VEHICLE) || (t == TOOL_MENU && s == MENU);
            fill.setColor(on ? 0xF0000000 | Palette.ORANGE : 0xF0000000 | Palette.GLASS);
            c.drawRoundRect(r, r.height() / 2, r.height() / 2, fill);
            line.setColor(on ? 0xFF000000 | Palette.ORANGE : 0x80000000 | Palette.INK);
            c.drawRoundRect(r, r.height() / 2, r.height() / 2, line);
            word(c, TOOLS[t], r.centerX(), r.centerY(), r.width(), 12.5f * u,
                    on ? 0xFF000000 | Palette.GLASS : t == TOOL_DONE ? 0xFF000000 | Palette.GREEN : 0xFF000000 | Palette.INK);
        }
        String status = String.format(Locale.ROOT, "Size %d %%  ·  Opacity %d %%  ·  drag a button to move its group",
                prefs.getInt("size", DEFAULT_SIZE), prefs.getInt("opacity", DEFAULT_OPACITY));
        RectF last = toolRect[TOOL_DONE];
        if (last != null)
            word(c, status, getWidth() / 2f, last.bottom + 12 * u, getWidth() * 0.45f, 11.5f * u, 0xC0000000 | Palette.INK);
    }

    @Override
    protected void onDetachedFromWindow() {
        handler.removeCallbacksAndMessages(null);
        super.onDetachedFromWindow();
    }
}
