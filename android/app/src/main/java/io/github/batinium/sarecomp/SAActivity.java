// [android] The game's activity: SDL3's own (org.libsdl.app.SDLActivity) with the game's native library, the on-screen
// controls over its surface. Started by the launcher (LauncherActivity), never from the home screen; in a process of its
// own (:game in the manifest), which ends with the game, so every Play starts clean.
package io.github.batinium.sarecomp;

import android.view.View;
import android.os.Build;
import android.content.pm.ActivityInfo;
import android.content.res.Configuration;
import android.hardware.Sensor;
import android.hardware.SensorEvent;
import android.hardware.SensorEventListener;
import android.hardware.SensorManager;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.system.ErrnoException;
import android.system.Os;
import android.util.Log;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.content.Intent;
import android.view.WindowManager;
import android.widget.RelativeLayout;

import org.libsdl.app.SDLActivity;

import java.io.File;
import java.io.IOException;

public class SAActivity extends SDLActivity {
    static final String EXTRA_SMOKE_TEST = "smokeTest";
    // [android] the custom GPU driver the launcher chose (GpuDrivers; none: the system's), for src/android/gpu_driver.h
    static final String EXTRA_DRIVER_DIR = "gpuDriverDir", EXTRA_DRIVER_LIB = "gpuDriverLib", EXTRA_DRIVER_NAME = "gpuDriverName";
    // The game's orientation, one switch (with AndroidManifest.xml's SAActivity screenOrientation, keep the two the same):
    // every way up. SCREEN_ORIENTATION_SENSOR_LANDSCAPE here and "sensorLandscape" there bring back the landscape lock.
    static final int GAME_ORIENTATION = ActivityInfo.SCREEN_ORIENTATION_FULL_SENSOR;
    static final String EXTRA_TOUCH_EDIT = "touchEdit"; // with the graphics test: the touch layout editor
    // what the launcher's Play hands over (LauncherBridge.startGame): the disc (a document's address or a path), the
    // launcher's environment switches as name, value pairs, and a request to end the game (Stop game)
    static final String EXTRA_DISC = "disc", EXTRA_ENV = "env", EXTRA_QUIT = "quit";

    // native side: the display's refresh rate (src/android/power.cpp), the game's vibration (touch_controls.cpp)
    private static native void nativeDisplayRefresh(float hz);
    private static native int nativeRumbleLevel();
    // a foldable's hinge for the touch layout (src/android/touch_controls.cpp): its angle (-1: none), the display's rotation
    private static native void nativeFold(float angle, int rotation);
    // the display's rounded corners' radius in pixels (0: square or unknown), for the touch layout's edge margin
    private static native void nativeCornerRadius(float px);
    // [sa] TOUCHGAP: the display cutout's safe insets in pixels as the screen is turned now (0s: none), for the touch layout:
    // SDL's safe area also holds the system gesture zones, which pushed the controls in on some phones
    private static native void nativeCutout(int left, int top, int right, int bottom);

    private ParcelFileDescriptor disc; // open for as long as the game runs: its fd is the game's disc path
    private TouchControls controls;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private Vibrator vibrator;
    private int lastRumble;
    private SensorManager sensors;
    private Sensor hinge;
    private float hingeAngle = -1f;
    // the hinge's angle as it changes: handed to native code with the rotation, which keeps the controls off the fold
    private final SensorEventListener hingeListener = new SensorEventListener() {
        @Override
        public void onSensorChanged(SensorEvent e) {
            hingeAngle = e.values[0];
            sendFold();
        }

        @Override
        public void onAccuracyChanged(Sensor s, int accuracy) {
        }
    };

    private void sendFold() {
        if (mBrokenLibraries)
            return;
        android.view.Display d = display();
        try {
            nativeFold(hinge != null ? hingeAngle : -1f, d != null ? d.getRotation() : 0);
            nativeCornerRadius(cornerRadius(d));
            android.view.DisplayCutout cut = d != null ? d.getCutout() : null; // Android 10+ (minSdk 29), for the rotation now
            if (cut != null)
                nativeCutout(cut.getSafeInsetLeft(), cut.getSafeInsetTop(), cut.getSafeInsetRight(), cut.getSafeInsetBottom());
            else
                nativeCutout(0, 0, 0, 0);
        } catch (UnsatisfiedLinkError e) {
            Log.w("sa", "nativeFold: " + e);
        }
    }

    /** The largest of the display's four rounded corners' radii in pixels (Android 12+: Display.getRoundedCorner); 0 when it has none or the system does not say */
    private static float cornerRadius(android.view.Display d) {
        if (d == null || Build.VERSION.SDK_INT < 31)
            return 0f;
        float r = 0f;
        for (int pos = 0; pos < 4; pos++) { // RoundedCorner.POSITION_TOP_LEFT .. POSITION_BOTTOM_LEFT
            android.view.RoundedCorner c = d.getRoundedCorner(pos);
            if (c != null)
                r = Math.max(r, c.getRadius());
        }
        return r;
    }

    private boolean smokeTest() {
        return getIntent().getBooleanExtra(EXTRA_SMOKE_TEST, false);
    }

    @Override
    protected void onCreate(Bundle state) {
        Log.i("sa", "[android] GTA San Andreas Recompiled " + BuildConfig.VERSION_NAME + " (" + BuildConfig.SA_BUILD_TAG + ")");
        // Where main.cpp keeps sa.ini (SA_APP_DIR: "next to the exe" on the desktop) and the memory card / caches
        // (SA_DATA_DIR): the app's private folder. Set before SDL starts the native main.
        try {
            File data = GameFiles.dataDir(this);
            data.mkdirs();
            Os.setenv("SA_APP_DIR", getFilesDir().getAbsolutePath(), true);
            Os.setenv("SA_DATA_DIR", data.getAbsolutePath(), true);
            // the game pack the launcher imported (files/pack): libmain.so opens it at start (src/android/pack_loader.cpp)
            Os.setenv("SA_PACK_PATH", new File(getFilesDir(), "pack/libsa_game.so").getAbsolutePath(), true);
            // the launcher's switches (Settings: native drawing...); only its own names (GameStart.envAllowed)
            String[] env = getIntent().getStringArrayExtra(EXTRA_ENV);
            for (int k = 0; env != null && k + 1 < env.length; k += 2)
                if (GameStart.envAllowed(env[k]))
                    Os.setenv(env[k], env[k + 1], true);
            // [android] a custom GPU driver (Adreno, libadrenotools: src/android/gpu_driver.h); a fresh process each Play
            String driverDir = getIntent().getStringExtra(EXTRA_DRIVER_DIR), driverLib = getIntent().getStringExtra(EXTRA_DRIVER_LIB);
            if (driverDir != null && driverLib != null) {
                File tmp = new File(getCacheDir(), "adrenotools");
                tmp.mkdirs();
                Os.setenv("SA_GPU_DRIVER_DIR", driverDir, true);
                Os.setenv("SA_GPU_DRIVER_LIB", driverLib, true);
                String name = getIntent().getStringExtra(EXTRA_DRIVER_NAME);
                Os.setenv("SA_GPU_DRIVER_NAME", name != null ? name : driverLib, true);
                Os.setenv("SA_GPU_HOOK_DIR", getApplicationInfo().nativeLibraryDir, true);
                Os.setenv("SA_GPU_TMP_DIR", tmp.getAbsolutePath(), true);
                Log.i("sa", "[android] custom GPU driver: " + driverDir + "/" + driverLib);
            }
            Os.setenv("SA_TOUCH_EDIT", getIntent().getBooleanExtra(EXTRA_TOUCH_EDIT, false) ? "1" : "0", true);
        } catch (ErrnoException e) {
            Log.e("sa", "setenv: " + e);
        }
        super.onCreate(state);
        if (getIntent().getBooleanExtra(EXTRA_QUIT, false)) { // a Stop game that found no game: nothing to show
            finish();
            return;
        }
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        // never a secure window: a screen-capture app the player runs (frame generation / scaling) must be able to read it
        getWindow().clearFlags(WindowManager.LayoutParams.FLAG_SECURE);
        setRequestedOrientation(GAME_ORIENTATION);
        hideBars();
        sendRefreshRate();
        if (!mBrokenLibraries && mLayout != null) {
            controls = new TouchControls(this);
            mLayout.addView(controls, new RelativeLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
            vibrator = getSystemService(Vibrator.class);
            sensors = getSystemService(SensorManager.class);
            hinge = sensors != null ? sensors.getDefaultSensor(Sensor.TYPE_HINGE_ANGLE) : null;
            if (TouchControls.prefs(this).getBoolean("rumble", true))
                handler.post(rumble);
        }
    }

    // the game's vibration on the phone's vibrator, ten times a second (strongest motor, short pulses)
    private final Runnable rumble = new Runnable() {
        @Override
        public void run() {
            try {
                int packed = nativeRumbleLevel(), level = Math.max(packed >>> 16, packed & 0xFFFF);
                if (vibrator != null && vibrator.hasVibrator()) {
                    if (level > 2000)
                        vibrator.vibrate(VibrationEffect.createOneShot(110, Math.max(1, Math.min(255, level >> 8))));
                    else if (lastRumble > 2000)
                        vibrator.cancel();
                }
                lastRumble = level;
            } catch (UnsatisfiedLinkError e) {
                return;
            }
            handler.postDelayed(this, 100);
        }
    };

    private void sendRefreshRate() {
        if (mBrokenLibraries)
            return;
        android.view.Display d = display();
        if (d == null)
            return;
        try {
            nativeDisplayRefresh(d.getRefreshRate());
        } catch (UnsatisfiedLinkError e) {
            Log.w("sa", "nativeDisplayRefresh: " + e);
        }
    }

    /** The display this activity is on (Context.getDisplay is Android 11; Android 10 asks the window manager) */
    @SuppressWarnings("deprecation")
    private android.view.Display display() {
        return Build.VERSION.SDK_INT >= 30 ? getDisplay() : getWindowManager().getDefaultDisplay();
    }

    @SuppressWarnings("deprecation")
    private void hideBars() {
        if (Build.VERSION.SDK_INT >= 30) {
            getWindow().setDecorFitsSystemWindows(false);
            WindowInsetsController c = getWindow().getInsetsController();
            if (c != null) {
                c.hide(WindowInsets.Type.systemBars());
                c.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
            }
        } else { // Android 10: the system-UI flags
            getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_LAYOUT_STABLE | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                    | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_FULLSCREEN
                    | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY);
        }
        WindowManager.LayoutParams lp = getWindow().getAttributes();
        lp.layoutInDisplayCutoutMode = Build.VERSION.SDK_INT >= 30 ? WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS
                : WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        getWindow().setAttributes(lp);
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus)
            hideBars(); // the system shows the bars again after a dialog, the shade, a task switch
    }

    @Override
    public void setOrientationBis(int w, int h, boolean resizable, String hint) {
        setRequestedOrientation(GAME_ORIENTATION); // the switch above, whatever SDL asks
    }

    @Override
    protected void onPause() {
        if (controls != null)
            controls.releaseAll(); // nothing stays held while the game is away
        if (vibrator != null)
            vibrator.cancel();
        if (hinge != null)
            sensors.unregisterListener(hingeListener);
        super.onPause();
    }

    // [android] UNTESTED: the in-game Mods tab's "Choose mods folder..." (platform::requestExternalModsFolder) arrives as an SDL
    // Android message; the answer comes back through onActivityResult. A sync on every resume copies new items of the chosen
    // folder into the game's inbox (ModsFolder.java), where the shared C++ inbox finds them.
    static final int MSG_CHOOSE_MODS_FOLDER = 0x8001;
    // "Exit to launcher" in the game's menus (src/platform/exit_game.cpp): the launcher comes to the front, this activity ends
    // and its process with it (onDestroy). The game's C++ side asked its loop to end at the same time, so saves are flushed.
    static final int MSG_EXIT_TO_LAUNCHER = 0x8002;

    @Override
    protected boolean onUnhandledMessage(int command, Object param) {
        if (command == MSG_CHOOSE_MODS_FOLDER) {
            ModsFolder.choose(this);
            return true;
        }
        if (command == MSG_EXIT_TO_LAUNCHER) {
            startActivity(new Intent(this, LauncherActivity.class)
                    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_REORDER_TO_FRONT));
            finish();
            return true;
        }
        return super.onUnhandledMessage(command, param);
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        ModsFolder.onResult(this, request, result, data);
    }

    @Override
    protected void onResume() {
        super.onResume();
        ModsFolder.sync(this);
        hideBars();
        if (controls != null)
            controls.readSettings();
        if (hinge != null)
            sensors.registerListener(hingeListener, hinge, SensorManager.SENSOR_DELAY_UI);
        sendFold();
    }

    @Override
    public void onConfigurationChanged(Configuration c) {
        super.onConfigurationChanged(c); // SDL resizes its surface; the touch layout follows on the next frame
        sendFold();
        handler.postDelayed(this::sendFold, 300); // the cutout once the turn has settled (the display may report it late)
    }

    // Back reaches the game as Escape (platform_sdl3.cpp): the pause menu (Start), as on a PC; it leaves the graphics test

    // One library per run, SDL3 linked into each: libmain.so the game, libsmoke.so the graphics test
    @Override
    protected String[] getLibraries() {
        return new String[] { smokeTest() ? "smoke" : "main" };
    }

    // The game's main.cpp takes the disc as argv[1]: the launcher's choice (a picked document's address, opened here and
    // handed over as /proc/self/fd/N, which native code maps like any file; or a plain path). None given:
    // Android/data/<app>/files/disc.iso (a copy pushed with adb, development). The graphics test takes none.
    @Override
    protected String[] getArguments() {
        if (smokeTest())
            return new String[0];
        String chosen = getIntent().getStringExtra(EXTRA_DISC);
        if (chosen != null && chosen.startsWith("content://")) {
            try {
                disc = getContentResolver().openFileDescriptor(Uri.parse(chosen), "r");
                if (disc != null)
                    return new String[] { "/proc/self/fd/" + disc.getFd() };
            } catch (IOException | SecurityException e) {
                Log.e("sa", "can't open the disc: " + e);
            }
        } else if (chosen != null && new File(chosen).isFile()) {
            return new String[] { chosen };
        }
        File pushed = GameFiles.pushedDisc(this);
        return pushed != null ? new String[] { pushed.getAbsolutePath() } : new String[0];
    }

    // Stop game from the launcher: the game ends, and its process with it (onDestroy)
    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        if (intent != null && intent.getBooleanExtra(EXTRA_QUIT, false))
            finish();
    }

    /** [android] Called by the game's native side (src/android/share.cpp, platform::shareFiles): the share sheet for debug files */
    @SuppressWarnings("unused")
    public int shareFiles(String[] paths, String mime, String title) {
        return ShareHelper.share(this, paths, mime, title);
    }

    @Override
    protected void onDestroy() {
        handler.removeCallbacksAndMessages(null);
        super.onDestroy();
        if (disc != null) {
            try {
                disc.close();
            } catch (IOException ignored) {
            }
            disc = null;
        }
        // [android] closed normally before its first frame: not a crash for the launcher's safe mode (LaunchGuard)
        if (isFinishing())
            LaunchGuard.closedNormally(new File(getFilesDir(), "logs"));
        // The game's own process (:game in the manifest) ends with it: SDL's native side doesn't start twice in one process
        if (isFinishing())
            new Handler(Looper.getMainLooper()).postDelayed(() -> android.os.Process.killProcess(android.os.Process.myPid()), 300);
    }
}
