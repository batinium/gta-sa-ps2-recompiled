// [android] What the games' activities and overlays call in the shared phone code (src/android), the same class in every
// game's app: the game's library holds the other side (JNI finds it by this class' name). The game's activity loads the
// library first; before that every call here is an UnsatisfiedLinkError. Any thread.
package io.github.batinium.recomp;

public final class NativeBridge {
    private NativeBridge() {
    }

    // ---- the display and the phone (power.cpp, touch_controls.cpp) ----
    public static native void displayRefresh(float hz);
    /** The hinge's angle in degrees (-1: no hinge) and Display.getRotation() */
    public static native void fold(float angle, int rotation);
    public static native void cornerRadius(float px);
    /** The display cutout's safe insets in pixels as the screen is turned now (0: no cutout) */
    public static native void cutout(int left, int top, int right, int bottom);
    /** A keyboard or mouse of the player's is connected (CapturedMouseSurface) */
    public static native void keyboardMouse(boolean connected);
    /** The game's vibration now: low motor << 16 | high motor, 0..65535 each */
    public static native int rumbleLevel();
    /** What the phone has goes in; the settings menu's choices for PhoneFeel come out (feel.cpp has the order) */
    public static native void phoneFeel(boolean hasGyro, boolean hasVibrator, int[] out);

    // ---- the on-screen controls (touch_controls.cpp) ----
    /** A Java overlay's pad: buttons 1 << platform::GamepadButton, sticks -1..1, triggers 0..1 */
    public static native void setPad(boolean on, int buttons, float lx, float ly, float rx, float ry, float lt, float rt);
    /** A camera movement in mouse counts (a drag, a gyroscope) */
    public static native void look(float dx, float dy);
    public static native boolean lookWanted();
    public static native boolean realGamepad();
    public static native void toggleMenu();
    public static native void toggleTrainer();
    /** touch_controls.h GameStateBits */
    public static native int gameState();
    /** false: a Java overlay draws the controls, the native ones step aside */
    public static native void useNativeControls(boolean on);
    /** An older launcher's Controls settings; the native controls take them when they changed since the last time */
    public static native void syncPrefs(int mode, int size, int opacity, boolean haptics, float[] groupOffsets);

    // ---- the controllers (gamepads.cpp) ----
    /** gamepads.h PadChoice, and for a chosen pad its ids and name */
    public static native void setPadChoice(int choice, int vendor, int product, String name);
    /** A line per controller: name, vendor, product, state, devices, seconds since its last input, why ignored */
    public static native String padList();
}
