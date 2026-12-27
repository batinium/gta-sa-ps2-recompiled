// [android] Platform callbacks for launcher/model/android_bridge.cpp. Called by the SDL launcher thread.
package io.github.batinium.sarecomp;

import android.app.Activity;
import android.app.ActivityManager;
import android.content.Intent;
import android.net.Uri;
import android.database.Cursor;
import android.os.ParcelFileDescriptor;
import android.os.SystemClock;
import android.provider.OpenableColumns;
import android.util.Log;

import java.io.File;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

final class LauncherBridge {
    private LauncherBridge() {}

    // native side (launcher/model/android_bridge.cpp, in libsa_launcher.so)
    private static native void nativeInit();
    private static native void nativePicked(long token, String result);
    /** the system forgets what it holds of the file in memory: reading it again reads the card (StorageChoice) */
    static native void dropFileCache(int fd);
    // the achievements' HTTPS and token sealing (src/android/https_android.cpp, built into libsa_launcher.so with its own entry): the
    // two Java classes the native side keeps, found here because a native thread cannot find app classes
    private static native void nativeHttpsInit(Class<?> http, Class<?> vault);

    private static final int REQ_PICK = 0x5A10;
    private static final String TAG = "sa";
    private static volatile LauncherActivity activity;
    private static volatile DeviceUi device;
    private static final GameStart.Presence presence = new GameStart.Presence();
    // the picker in flight (the launcher has one dialog at a time)
    private static long pendingToken;
    private static int pendingKind;
    private static boolean pendingInPlace;

    static void attach(LauncherActivity a, DeviceUi deviceUi) {
        activity = a;
        device = deviceUi;
        nativeInit();
        nativeHttpsInit(AchievementsHttp.class, TokenVault.class);
    }

    static void detach(LauncherActivity a) {
        if (activity == a) {
            activity = null;
            device = null;
        }
    }

    // ---- the update check -----------------------------------------------------------------------------------------

    /** One plain GET for the update check (called off the UI thread): "status\nbody", "" when there was no answer. */
    static String updateGet(String url, String userAgent, String accept) {
        return BuildConfig.UNIFIED ? "" : UpdateFetch.get(url, userAgent, accept);
    }

    static boolean downloadApk(String url, long size, String patch, String apk, long apkSize) { return !BuildConfig.UNIFIED && ApkInstaller.fetch(url, size, patch, apk, apkSize, activity); }
    static int installApk() { return BuildConfig.UNIFIED ? -1 : ApkInstaller.install(activity); }

    // ---- documents -----------------------------------------------------------------------------------------------

    /** A descriptor for reading the document (the caller owns it), or -1. The launcher reads it as /proc/self/fd/N. */
    static int openFd(String uri) {
        Activity a = activity;
        if (a == null)
            return -1;
        try (ParcelFileDescriptor pfd = a.getContentResolver().openFileDescriptor(Uri.parse(uri), "r")) {
            return pfd == null ? -1 : pfd.detachFd();
        } catch (Exception e) {
            Log.w(TAG, "can't open " + uri + ": " + e);
            return -1;
        }
    }

    /** The name the provider shows for the document; the last segment of its address when it has none */
    static String documentName(String uri) {
        Activity a = activity;
        Uri u = Uri.parse(uri);
        if (a != null) {
            try (Cursor c = a.getContentResolver().query(u, new String[] {OpenableColumns.DISPLAY_NAME}, null, null, null)) {
                if (c != null && c.moveToFirst() && !c.isNull(0))
                    return c.getString(0);
            } catch (RuntimeException ignored) {
            }
        }
        String last = u.getLastPathSegment();
        return last == null ? "" : last;
    }

    /**
     * Opens the system's file (kind 0) or folder (kind 1) chooser; the answer comes back through nativePicked(token, ...):
     * null when cancelled. A file read in place (the disc image, the game pack: far too large to copy) is answered with its
     * address, with the read grant kept so it still opens after a restart; anything else is copied into the app's cache and
     * answered with the path of the copy (a mod's archive, or a mod's folder: the installers want names and folders).
     */
    static void pick(int kind, String title, boolean inPlace, long token) {
        LauncherActivity a = activity;
        if (a == null) {
            nativePicked(token, null);
            return;
        }
        synchronized (LauncherBridge.class) {
            pendingToken = token;
            pendingKind = kind;
            pendingInPlace = inPlace;
        }
        a.runOnUiThread(() -> {
            Intent i = kind == 1
                    ? new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
                    : new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*")
                            .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
            if (a.libraryHost() && kind == 0)
                i.setType("image/*").putExtra(Intent.EXTRA_MIME_TYPES, new String[]{"image/jpeg", "image/png"});
            try {
                a.startActivityForResult(i, REQ_PICK);
            } catch (RuntimeException e) {
                Log.w(TAG, "no file chooser: " + e);
                nativePicked(token, null);
            }
        });
    }

    /** From the activity's onActivityResult; true when the result was the chooser's */
    static boolean onResult(Activity a, int request, int result, Intent data) {
        if (request != REQ_PICK)
            return false;
        final long token;
        final int kind;
        final boolean inPlace;
        synchronized (LauncherBridge.class) {
            token = pendingToken;
            kind = pendingKind;
            inPlace = pendingInPlace;
        }
        final Uri uri = result == Activity.RESULT_OK && data != null ? data.getData() : null;
        if (uri == null) {
            nativePicked(token, null);
        } else if (kind == 0 && inPlace) {
            try {
                a.getContentResolver().takePersistableUriPermission(uri, Intent.FLAG_GRANT_READ_URI_PERMISSION);
            } catch (SecurityException ignored) {
                // a provider that grants no persisted permission: it works until the next reboot
            }
            nativePicked(token, uri.toString());
        } else {
            new Thread(() -> nativePicked(token, PickedCopy.stage(a, kind, uri)), "launcher-stage").start();
        }
        return true;
    }

    // ---- Play ----------------------------------------------------------------------------------------------------

    /**
     * Play: the device check first, then the game's activity (its own process) with the launch as the Intent's extras.
     * Null when the game was started, else why not (a phone that can't run it, with what to do). Blocks the launcher's
     * thread for the check (a second or two; 25 s at most).
     */
    static String startGame(String disc, String[] env) {
        LauncherActivity a = activity;
        DeviceUi d = device;
        if (a == null || d == null)
            return "The launcher is closing.";
        CountDownLatch checked = new CountDownLatch(1);
        a.runOnUiThread(() -> d.runCheck(checked::countDown));
        try {
            checked.await(25, TimeUnit.SECONDS);
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
        }
        DeviceCheck.Result r = DeviceInfo.lastResult;
        if (r != null && r.blocksPlay()) {
            DeviceCheck.Item f = r.firstFailure();
            return f.detail + (f.fix != null ? " What to do: " + f.fix : "");
        }
        ArrayList<String> allowed = new ArrayList<>();
        if (LaunchGuard.safeGraphics(DeviceInfo.logsDir(a), BuildConfig.SA_BUILD_TAG)) // first: the launcher's own win
            Collections.addAll(allowed, LaunchGuard.SAFE_ENV);
        for (int k = 0; env != null && k + 1 < env.length; k += 2)
            if (GameStart.envAllowed(env[k], ProjectRuntime.ENV)) {
                allowed.add(env[k]);
                allowed.add(env[k + 1]);
            }
        Intent i = new Intent(a, ProjectRuntime.gameClass()).putExtra(SAActivity.EXTRA_DISC, disc)
                .putExtra(SAActivity.EXTRA_ENV, allowed.toArray(new String[0]));
        if (!ProjectRuntime.selectGame(i, env))
            return "Select a Stories game before starting.";
        // the chosen GPU driver for it, and the start's state for the safe mode (LaunchGuard)
        GpuDrivers.Driver driver = GpuDrivers.selected(a);
        File logs = DeviceInfo.logsDir(a);
        //noinspection ResultOfMethodCallIgnored
        new File(logs, "last_failure.txt").delete();
        LaunchGuard.write(logs, "starting", driver != null ? driver.id : null);
        if (driver != null)
            i.putExtra(SAActivity.EXTRA_DRIVER_DIR, driver.dir.getAbsolutePath()).putExtra(SAActivity.EXTRA_DRIVER_LIB, driver.libraryName)
                    .putExtra(SAActivity.EXTRA_DRIVER_NAME, driver.label());
        if (StorageChoice.busy())
            return "The mods are being moved. Start the game when that is done.";
        presence.started(SystemClock.elapsedRealtime()); // from here on a move refuses
        i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_REORDER_TO_FRONT);
        a.runOnUiThread(() -> a.startActivity(i));
        // Some window managers (foldables, desktop-like modes) leave the game's task behind the launcher: the game runs
        // but its screen never comes forward. If the launcher still has the focus a moment later, move the game's task up.
        for (int delay : new int[] {1500, 4000})
            new android.os.Handler(android.os.Looper.getMainLooper()).postDelayed(() -> bringGameToFront(a), delay);
        return null;
    }

    /** The game's task to the front when the launcher still holds the focus (own app tasks: no permission needed) */
    private static void bringGameToFront(Activity a) {
        try {
            if (!gameAlive() || !a.hasWindowFocus())
                return;
            ActivityManager am = (ActivityManager) a.getSystemService(Activity.ACTIVITY_SERVICE);
            for (ActivityManager.AppTask t : am.getAppTasks()) {
                ActivityManager.RecentTaskInfo info = t.getTaskInfo();
                if (info.baseIntent != null && info.baseIntent.getComponent() != null
                        && ProjectRuntime.gameClass().getName().equals(info.baseIntent.getComponent().getClassName())) {
                    t.moveToFront();
                    return;
                }
            }
        } catch (RuntimeException e) {
            Log.w("sa", "bring game to front: " + e);
        }
    }

    /** The game's process is running (or just started and not in Android's list yet) */
    static boolean gameAlive() {
        Activity a = activity;
        return a != null && presence.running(SystemClock.elapsedRealtime(), DeviceInfo.gameRunning(a));
    }

    /** Back to the game: the app's icon opened the launcher while the game runs (Home, then the icon) */
    static void showGame() {
        LauncherActivity a = activity;
        if (a != null && DeviceInfo.gameRunning(a)) // its one window comes up (singleInstance); never a new start
            a.runOnUiThread(() -> a.startActivity(new Intent(a, ProjectRuntime.gameClass()).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)));
    }

    /** Stop game: the game's activity is asked to finish (it ends its process with it) */
    static void closeGame() {
        LauncherActivity a = activity;
        if (a != null && DeviceInfo.gameRunning(a))
            a.runOnUiThread(() -> a.startActivity(new Intent(a, ProjectRuntime.gameClass()).putExtra(SAActivity.EXTRA_QUIT, true)));
    }

    /** What follows when it did not close */
    static void killGame() {
        Activity a = activity;
        ActivityManager am = a != null ? a.getSystemService(ActivityManager.class) : null;
        List<ActivityManager.RunningAppProcessInfo> list = am != null ? am.getRunningAppProcesses() : null;
        if (list != null)
            for (ActivityManager.RunningAppProcessInfo p : list)
                if (p.processName != null && p.processName.endsWith(ProjectRuntime.process("game")))
                    android.os.Process.killProcess(p.pid);
    }

    // ---- the problem report's share sheet (the launcher's "Report a problem"; ShareHelper does the work) -----------------------

    /** How many files the system's share sheet was opened for (0: it could not be). Files under files/reports or files/share. */
    static int shareFiles(String[] paths, String mime, String title) {
        Activity a = activity;
        return a == null ? 0 : io.github.batinium.recomp.ShareHelper.share(a, paths, mime, title);
    }

    /** The installed game pack as a .sapack in Downloads: its name there, "" when it was not saved (PackSaver; a worker thread) */
    static String savePack(String packDir, String library, String sha256, String name) {
        Activity a = activity;
        return a == null ? "" : PackSaver.save(a.getApplicationContext(), packDir, library, sha256, name);
    }

    // Only a title launcher hands navigation back to the library process.
    static boolean unifiedLibrary() { return BuildConfig.UNIFIED && !libraryHost(); }
    static boolean libraryHost() { return activity != null && activity.libraryHost(); }
    static String libraryCommand(String command) {
        LauncherActivity owner = activity;
        return owner == null ? "" : owner.libraryCommand(command);
    }
    static void returnToLibrary() { OtherApps.library(activity, "library"); }
    static void librarySettings() { OtherApps.library(activity, "settings"); }
    static void libraryAccount() { OtherApps.library(activity, "account"); }

    static String otherApp(String id) { return OtherApps.start(activity, id, null) ? id : ""; }
    static boolean openOtherApp(String id, String title) { return OtherApps.start(activity, id, title); }

    // ---- the game's own launcher part (games/<game>/launcher) ----------------------------------------------------------------

    /** GamePart.tool: a command's answer as JSON ("" for none). Off the UI thread. */
    static String gameTool(String[] args) {
        Activity a = activity;
        return a == null || (BuildConfig.UNIFIED && !ProjectRuntime.STORIES) ? "" : GamePart.tool(a.getApplicationContext(), args);
    }

    // ---- building the game pack on the phone (BuildService does it; launcher/model/phone_build.h) -------------------------

    static boolean buildAvailable() {
        Activity a = activity;
        return a != null && BuildPrograms.available(a);
    }

    // the compiler and Python are in the app (tools/android.py with SA_PHONE_TOOLS=1): the build downloads nothing
    static boolean buildToolsCarried() { return BuildPrograms.toolsCarried(activity); }

    static boolean buildRunning() {
        Activity a = activity;
        return a != null && BuildService.running(a);
    }

    /** BuildService.REQUEST's texts and the stage names, a line each, in the launcher's language */
    static void buildStart(String request) {
        LauncherActivity a = activity;
        if (a != null)
            a.runOnUiThread(() -> BuildService.start(a, request.split("\n", -1)));
    }

    static void buildStop() {
        Activity a = activity;
        if (a != null)
            BuildService.stop(a);
    }

    /** Pause or Continue was pressed (the marker is written): the service acts on it at once */
    static void buildHold() {
        Activity a = activity;
        if (a != null)
            BuildService.hold(a);
    }

    static String deviceSummary() {
        DeviceUi d = device;
        return d == null ? "" : d.checkLine();
    }

    /** 0 not checked, 1 ready, 2 warning, 3 can't run */
    static int deviceLevel() {
        DeviceUi d = device;
        DeviceCheck.Result r = DeviceInfo.lastResult;
        if (d == null || d.isChecking() || r == null)
            return 0;
        return r.level == DeviceCheck.Level.FAIL ? 3 : r.level == DeviceCheck.Level.WARN ? 2 : 1;
    }
    static boolean deviceUnsupportedChip() {
        DeviceCheck.Result r = DeviceInfo.lastResult;
        return r != null && r.unsupportedChip && deviceLevel() != 0;
    }
    /** At level 3: the check's own words for its first failure, "what is wrong\nwhat to do" (the launcher shows them in Setup) */
    static String deviceBlocker() {
        DeviceCheck.Result r = DeviceInfo.lastResult;
        DeviceCheck.Item i = r == null ? null : r.firstFailure();
        return i == null ? "" : i.detail + (i.fix == null ? "" : "\n" + i.fix);
    }

    /** The Vulkan name of the GPU the game would use ("" before the check has run): the launcher decides what it means (C++, sa_profile_pick) */
    static String deviceGpuName() {
        DeviceCheck.Result r = DeviceInfo.lastResult;
        return r == null || r.gpu == null || r.gpu.name == null ? "" : r.gpu.name;
    }

    /** Settings > Device: where the mods are kept now ("Phone (12.3 GB free)", "SD card (...)") */
    static String storageLine() {
        LauncherActivity a = activity;
        return a == null || !ProjectRuntime.MODS ? "" : StorageChoice.line(a);
    }

    /** "Make the disc image smaller (CHD)": the app out of sight (the copy waits), the battery (percent, +1000 charging) */
    static boolean inBackground() { return PowerState.background; }
    static int battery() { return PowerState.battery(activity); }

    static String driverLine() {
        DeviceUi d = device;
        return d == null ? "" : d.driverLine();
    }

    /** 0 the check's items, 1 the GPU driver chooser, 2 the last problem's report, 3 the mod storage chooser: system dialogs on the UI thread */
    static void deviceAction(int which) {
        LauncherActivity a = activity;
        DeviceUi d = device;
        if (a == null || d == null)
            return;
        a.runOnUiThread(() -> {
            if (which == 0)
                d.showCheck();
            else if (which == 1)
                d.driverMenu();
            else if (which == 3 && ProjectRuntime.MODS)
                a.storage().choose();
            else
                d.showProblem();
        });
    }
}
