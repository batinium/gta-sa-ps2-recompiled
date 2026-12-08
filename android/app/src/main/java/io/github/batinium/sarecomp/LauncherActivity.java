// [android] The app's front door: SDL3's activity hosting the shared launcher (libsa_launcher.so; launcher/, docs/LAUNCHER.md),
// the same screens as the desktop's with the phone's set of features. Every screen, row and rule is C++; this activity loads
// the library, hands the launcher its Java half (LauncherBridge) and passes the activity's callbacks on. The game is another
// activity in a process of its own (SAActivity, ":game"): SDL's native side can't start twice in one process, so Play starts
// it through the bridge and the process ends with the game.
package io.github.batinium.sarecomp;

import android.content.Context;
import android.content.Intent;
import android.graphics.Insets;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.View;
import android.view.WindowInsets;

import org.libsdl.app.SDLActivity;
import org.libsdl.app.SDLSurface;

public class LauncherActivity extends SDLActivity {
    private DeviceUi device;

    // One library, SDL3 linked into it: libsa_launcher.so (SDL_main is launcherMain)
    @Override
    protected String[] getLibraries() {
        return new String[] { "sa_launcher" };
    }

    // SDL's safe area also holds the system's gesture zones: on some phones 90 dp down each side when held sideways, which
    // squeezed every screen (the launcher is tapped, and a tap in a gesture zone reaches it). The safe area here is the bars
    // that are shown and the camera cutout, with a little room at the bottom for the home gesture's handle.
    private static final class Surface extends SDLSurface {
        Surface(Context context) {
            super(context);
        }

        @Override
        public WindowInsets onApplyWindowInsets(View v, WindowInsets insets) {
            WindowInsets result = super.onApplyWindowInsets(v, insets); // the keyboard's state, as SDL tracks it
            if (Build.VERSION.SDK_INT >= 30) {
                Insets solid = insets.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
                int handle = insets.getInsets(WindowInsets.Type.mandatorySystemGestures()).bottom;
                int room = Math.round(16 * getResources().getDisplayMetrics().density);
                SDLActivity.onNativeInsetsChanged(solid.left, solid.right, solid.top, Math.max(solid.bottom, Math.min(handle, room)));
            }
            return result;
        }
    }

    @Override
    protected SDLSurface createSDLSurface(Context context) {
        return new Surface(context);
    }

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        if (mBrokenLibraries)
            return; // SDL showed its message
        device = new DeviceUi(this);
        LauncherBridge.attach(this, device);
        ModsFolder.ensureFolders(this);
        device.runCheck(null); // the Device section's verdict, in the background (its own process)
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (device == null)
            return;
        ModsFolder.sync(this); // [android] drop folder + chosen mods folder -> the game's inbox
        device.afterGame(); // what the last start left: a failure's report, the safe mode's notice
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (device == null || LauncherBridge.onResult(this, request, result, data) || device.onResult(request, result, data))
            return;
        ModsFolder.onResult(this, request, result, data);
    }

    @Override
    protected void onDestroy() {
        LauncherBridge.detach(this);
        super.onDestroy();
        // The launcher's process ends with it: SDL's native side doesn't start twice in one process (as the game's, SAActivity)
        if (isFinishing())
            new Handler(Looper.getMainLooper()).postDelayed(() -> android.os.Process.killProcess(android.os.Process.myPid()), 300);
    }
}
