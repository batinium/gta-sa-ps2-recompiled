// [android] The game's activity, the same class for every game's app (what differs is in BuildConfig, from tools/games/<game>.json):
// SDL3's own (org.libsdl.app.SDLActivity) with the game's native library, the on-screen
// controls over its surface. Started by the launcher (LauncherActivity), never from the home screen; in a process of its
// own (:game in the manifest), which ends with the game, so every Play starts clean.
package io.github.batinium.sarecomp;

import android.view.View;
import android.os.Build;
import android.content.pm.ActivityInfo;
import android.content.res.Configuration;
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
import android.content.Context;
import android.content.Intent;
import android.view.WindowManager;
import android.widget.RelativeLayout;

import io.github.batinium.recomp.NativeBridge;
import io.github.batinium.recomp.PhoneFeel;
import io.github.batinium.recomp.ScreenOrientation;
import io.github.batinium.recomp.ScreenShape;
import io.github.batinium.recomp.ShareHelper;
import org.libsdl.app.SDLActivity;
import org.libsdl.app.SDLSurface;

import java.io.File;
import java.io.IOException;

public class SAActivity extends SDLActivity {
    @Override
    protected void attachBaseContext(Context base) {
        super.attachBaseContext(ProjectApplication.scoped(base));
    }

    static final String EXTRA_SMOKE_TEST = "smokeTest";
    // [android] the custom GPU driver the launcher chose (GpuDrivers; none: the system's), for src/android/gpu_driver.h
    static final String EXTRA_DRIVER_DIR = "gpuDriverDir", EXTRA_DRIVER_LIB = "gpuDriverLib", EXTRA_DRIVER_NAME = "gpuDriverName";
    static final String EXTRA_TOUCH_EDIT = "touchEdit"; // with the graphics test: the touch layout editor
    // what the launcher's Play hands over (LauncherBridge.startGame): the disc (a document's address or a path), the
    // launcher's environment switches as name, value pairs, and a request to end the game (Stop game)
    static final String EXTRA_DISC = "disc", EXTRA_ENV = "env", EXTRA_QUIT = "quit";


    private ParcelFileDescriptor disc; // open for as long as the game runs: its fd is the game's disc path
    private TouchControls controls;
    private ScreenOrientation orientation; // the player's choice (F2 > Display > Orientation), every way up by default
    private volatile SecondScreen second; // a two-screen handheld's other display
    private final Handler handler = new Handler(Looper.getMainLooper());
    private Vibrator vibrator;
    private int lastRumble;
    private PhoneFeel feel; // null for a game without it
    private ScreenShape shape; // the hinge, the rounded corners and the cutout, for the on-screen controls

    private boolean smokeTest() {
        return getIntent().getBooleanExtra(EXTRA_SMOKE_TEST, false);
    }

    @Override
    protected void onCreate(Bundle state) {
        Log.i("sa", "[android] " + ProjectRuntime.LABEL + " " + BuildConfig.VERSION_NAME + " (" + BuildConfig.SA_BUILD_TAG + ")");
        // Where main.cpp keeps sa.ini (SA_APP_DIR: "next to the exe" on the desktop) and the memory card / caches
        // (SA_DATA_DIR): the app's private folder. Set before SDL starts the native main.
        try {
            ProjectRuntime.prepareGame(this);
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
            if (!BuildConfig.UNIFIED || ProjectRuntime.STORIES)
                GamePart.prepareGame(this);
            Os.setenv("SA_TOUCH_EDIT", getIntent().getBooleanExtra(EXTRA_TOUCH_EDIT, false) ? "1" : "0", true);
        } catch (ErrnoException e) {
            Log.e("sa", "setenv: " + e);
        }
        super.onCreate(state);
        if (BuildConfig.HAS_ACHIEVEMENTS)
            AchievementsHttp.init(); // the achievements' HTTPS and token sealing (src/android/https_android.cpp); nothing is sent by this
        // a Stop game that found no game: nothing to show; or the recent apps list while the mods are being moved: the launcher first
        boolean moving = ProjectRuntime.MODS && StorageMove.marker(GameFiles.dataDir(this)).exists();
        // [android] started without the launcher's Play (the system bringing the game back after an app update, or the recent
        // apps list after the process ended): no disc, GPU driver or switches came with it, and the game would fail with "The
        // disc image could not be read" on a disc that is fine. The launcher first: its Play opens the disc and starts the game
        // as chosen. A disc pushed with adb (development) still starts directly.
        boolean noPlay = !smokeTest() && !getIntent().getBooleanExtra(EXTRA_QUIT, false) && getIntent().getStringExtra(EXTRA_DISC) == null && GameFiles.pushedDisc(this) == null;
        if (noPlay)
            Log.i("sa", "[android] the game was started without the launcher's Play: back to the launcher");
        if (moving || noPlay || getIntent().getBooleanExtra(EXTRA_QUIT, false)) {
            if (moving || noPlay)
                startActivity(ProjectRuntime.launcher(this).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
            finish();
            return;
        }
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        // never a secure window: a screen-capture app the player runs (frame generation / scaling) must be able to read it
        getWindow().clearFlags(WindowManager.LayoutParams.FLAG_SECURE);
        orientation = new ScreenOrientation(this, ScreenOrientation.read(new File(getFilesDir(), ProjectRuntime.SETTINGS), ScreenOrientation.LANDSCAPE), // every game's default (registerOrientation)
                ActivityInfo.SCREEN_ORIENTATION_FULL_SENSOR);
        orientation.apply();
        hideBars();
        sendRefreshRate();
        if (!mBrokenLibraries && mLayout != null) {
            controls = new TouchControls(this);
            mLayout.addView(controls, new RelativeLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
            vibrator = getSystemService(Vibrator.class);
            if (!smokeTest())
                second = new SecondScreen(this);
            shape = new ScreenShape(this);
            if (ProjectRuntime.FEEL)
                feel = smokeTest() ? null : new PhoneFeel(this);
            else if (TouchControls.prefs(this).getBoolean("rumble", true))
                handler.post(rumble);
        }
    }

    // the game's vibration on the phone's vibrator, ten times a second (strongest motor, short pulses)
    private final Runnable rumble = new Runnable() {
        @Override
        public void run() {
            try {
                int packed = NativeBridge.rumbleLevel(), level = Math.max(packed >>> 16, packed & 0xFFFF);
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
            NativeBridge.displayRefresh(d.getRefreshRate());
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
        if (orientation != null) // the player's choice, whatever SDL asks
            orientation.apply();
    }

    @Override
    protected void onPause() {
        if (controls != null)
            controls.releaseAll(); // nothing stays held while the game is away
        if (feel != null)
            feel.pause();
        else if (vibrator != null)
            vibrator.cancel();
        if (shape != null)
            shape.pause();
        if (second != null)
            second.pause(); // before SDL stops the game's loop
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
        if (command == MSG_CHOOSE_MODS_FOLDER && ProjectRuntime.MODS) {
            ModsFolder.choose(this);
            return true;
        }
        if (command == MSG_EXIT_TO_LAUNCHER) {
            startActivity(ProjectRuntime.launcher(this)
                    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_REORDER_TO_FRONT));
            finish();
            return true;
        }
        if (command == ScreenOrientation.MSG_ORIENTATION && param instanceof Integer && orientation != null) {
            orientation.choose((Integer) param);
            return true;
        }
        return super.onUnhandledMessage(command, param);
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (ProjectRuntime.MODS)
            ModsFolder.onResult(this, request, result, data);
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (ProjectRuntime.MODS)
            ModsFolder.sync(this);
        hideBars();
        if (controls != null)
            controls.readSettings();
        if (second != null)
            second.resume();
        if (shape != null)
            shape.resume();
        if (feel != null)
            feel.resume();
    }

    @Override
    public void onConfigurationChanged(Configuration c) {
        super.onConfigurationChanged(c); // SDL resizes its surface; the touch layout follows on the next frame
        setOrientationBis(0, 0, true, null); // the other screen of a foldable may have another shape
        if (shape != null)
            shape.changed();
    }

    // [shared] KBMPHONE: SDL's surface, with a held mouse pointer's moves and buttons passed on (CapturedMouseSurface)
    @Override
    protected SDLSurface createSDLSurface(Context context) {
        return new io.github.batinium.recomp.CapturedMouseSurface(context);
    }

    // Back reaches the game as Escape (platform_sdl3.cpp): the pause menu (Start), as on a PC; it leaves the graphics test

    // One library per run, SDL3 linked into each: libmain.so the game, libsmoke.so the graphics test
    @Override
    protected String[] getLibraries() {
        return new String[] { smokeTest() ? (ProjectRuntime.STORIES ? "stories_smoke" : "smoke") : ProjectRuntime.GAME };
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

    /** [android] The same for a short text: a multiplayer invite (platform::shareText) */
    @SuppressWarnings("unused")
    public boolean shareText(String text, String title) {
        return ShareHelper.shareText(this, text, title);
    }

    /** [android] The game wants its window on the second display, or not (src/android/second_screen.cpp) */
    @SuppressWarnings("unused")
    public void secondScreen(boolean on) {
        SecondScreen s = second;
        if (s != null)
            s.want(on);
    }

    @Override
    protected void onDestroy() {
        if (second != null)
            second.destroy();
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
