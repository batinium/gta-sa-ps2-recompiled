// [shared] KBMPHONE: SDL's surface with the held mouse pointer's events passed on.
//
// While the game holds the pointer (SDL_SetWindowRelativeMouseMode -> View.requestPointerCapture), Android sends a mouse's
// motion and buttons to onCapturedPointerEvent with source SOURCE_MOUSE_RELATIVE: a move is ACTION_MOVE (not HOVER_MOVE),
// a button is ACTION_DOWN / UP / BUTTON_PRESS / BUTTON_RELEASE. SDL's listener at the pinned commit
// (SDLGenericMotionListener_API14.onGenericMotion) reads only HOVER_MOVE and SCROLL from a mouse there, so a held mouse
// neither turned the camera nor fired. Here a move goes to SDL as relative motion and every change of the button state as
// one press or release; the wheel and the rest stay SDL's.
//
// [shared] KBMKEYS: a hardware keyboard's keys before the input method. Android hands a key to the system's input method first
// (ViewRootImpl's IME stage) whenever the window has one attached, even for a view that is no text editor. Some input methods
// (seen: Honor's, Android 16, a Bluetooth keyboard) take a letter key there and send it back as a tap of the virtual keyboard
// (device -1, down and up in the same millisecond) however long it is held: W walked for no frame and CJ never moved, while
// Shift and Ctrl, which the input method leaves alone, held as they should. onKeyPreIme runs before that stage, on the focused
// view (this surface while the game plays; SDL's own text field has the focus while the on-screen keyboard types), so a real
// keyboard's keys go to SDL here as SDL's onKey would have sent them. System keys (Back, volume ...) and gamepad buttons keep
// their old way. SA_KBM_PHONE_OLD=1: the keys through the input method again.
//
// [shared] Which devices are there goes to the game too (NativeBridge.keyboardMouse): the setting Keyboard and mouse: On hides the
// on-screen controls only while one is connected, and SDL keeps no list of them on Android.
package io.github.batinium.recomp;

import android.content.Context;
import android.hardware.input.InputManager;
import android.os.Build;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;

import org.libsdl.app.SDLActivity;
import org.libsdl.app.SDLSurface;

public class CapturedMouseSurface extends SDLSurface implements InputManager.InputDeviceListener {
    private int buttons; // the button state SDL was last told

    public CapturedMouseSurface(Context context) {
        super(context);
    }

    @Override
    protected void onAttachedToWindow() {
        super.onAttachedToWindow();
        InputManager m = getContext().getSystemService(InputManager.class);
        if (m != null)
            m.registerInputDeviceListener(this, null); // told on this thread, the UI's
        tellDevices();
    }

    @Override
    protected void onDetachedFromWindow() {
        InputManager m = getContext().getSystemService(InputManager.class);
        if (m != null)
            m.unregisterInputDeviceListener(this);
        super.onDetachedFromWindow();
    }

    @Override
    public void onInputDeviceAdded(int id) {
        tellDevices();
    }

    @Override
    public void onInputDeviceRemoved(int id) {
        tellDevices();
    }

    @Override
    public void onInputDeviceChanged(int id) {
        tellDevices();
    }

    private static void tellDevices() {
        boolean there = false;
        for (int id : InputDevice.getDeviceIds())
            there |= isPlayersKeyboardOrMouse(InputDevice.getDevice(id));
        try {
            NativeBridge.keyboardMouse(there);
        } catch (UnsatisfiedLinkError e) {
            // no game library in this process
        }
    }

    /** A keyboard with letters or a mouse the player connected: not the phone's own keys, not a touch panel or a gamepad that says it is one as well */
    private static boolean isPlayersKeyboardOrMouse(InputDevice d) {
        if (d == null || d.isVirtual() || (Build.VERSION.SDK_INT >= 29 && !d.isExternal()))
            return false;
        int sources = d.getSources();
        if ((sources & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD || (sources & InputDevice.SOURCE_TOUCHSCREEN) == InputDevice.SOURCE_TOUCHSCREEN)
            return false;
        return d.getKeyboardType() == InputDevice.KEYBOARD_TYPE_ALPHABETIC || (sources & InputDevice.SOURCE_MOUSE) == InputDevice.SOURCE_MOUSE;
    }

    @Override
    public boolean onKeyPreIme(int keyCode, KeyEvent e) {
        if (e.getDeviceId() >= 0 && !e.isSystem() && (e.getSource() & InputDevice.SOURCE_KEYBOARD) == InputDevice.SOURCE_KEYBOARD
                && !KeyEvent.isGamepadButton(keyCode) && !"1".equals(System.getenv("SA_KBM_PHONE_OLD"))) {
            InputDevice d = InputDevice.getDevice(e.getDeviceId());
            if (d != null && !d.isVirtual() && d.getKeyboardType() == InputDevice.KEYBOARD_TYPE_ALPHABETIC)
                return SDLActivity.handleKeyEvent(this, keyCode, e, null);
        }
        return super.onKeyPreIme(keyCode, e);
    }

    @Override
    public boolean onCapturedPointerEvent(MotionEvent e) {
        if (e.getSource() != InputDevice.SOURCE_MOUSE_RELATIVE || e.getActionMasked() == MotionEvent.ACTION_SCROLL)
            return super.onCapturedPointerEvent(e);
        float dx = 0f, dy = 0f; // the motion of this event and of the ones batched into it
        for (int h = 0; h < e.getHistorySize(); ++h) {
            dx += e.getHistoricalX(h);
            dy += e.getHistoricalY(h);
        }
        dx += e.getX();
        dy += e.getY();
        if (dx != 0f || dy != 0f)
            SDLActivity.onNativeMouse(0, MotionEvent.ACTION_MOVE, dx, dy, true);
        int now = e.getButtonState() & 0x1F; // primary, secondary, tertiary, back, forward: the ones SDL names
        // one button at a time: SDL's native side names the button from the bits that changed since its last event
        for (int bit = 1; bit <= 0x10 && now != buttons; bit <<= 1) {
            if ((now & bit) != (buttons & bit)) {
                buttons ^= bit;
                SDLActivity.onNativeMouse(buttons, (now & bit) != 0 ? MotionEvent.ACTION_DOWN : MotionEvent.ACTION_UP, 0f, 0f, true);
            }
        }
        return true;
    }
}
