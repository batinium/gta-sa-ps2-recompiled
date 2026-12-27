// [android] Building the game pack on the phone (docs/ANDROID.md "Build the pack on the phone"): the foreground service
// around the job in C++ (launcher/model/phone_build.h). Here only what C++ can't do: keep the phone awake, show the
// notification, wait while the phone is hot, HTTPS and xz, and open the picked disc. No rules, no layout.
package io.github.batinium.sarecomp;

import android.Manifest;
import android.app.Activity;
import android.app.ActivityManager;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import android.content.pm.ServiceInfo;
import android.net.Uri;
import android.os.Build;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.os.PowerManager;
import android.system.Os;
import android.system.OsConstants;
import android.util.Log;

import org.tukaani.xz.XZInputStream;

import java.io.BufferedInputStream;
import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.FileReader;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.util.List;

public class BuildService extends Service {
    @Override
    protected void attachBaseContext(Context base) {
        super.attachBaseContext(ProjectApplication.scoped(base));
    }

    private static final String TAG = "sa-build";
    private static final String CHANNEL = ProjectRuntime.STORIES ? "stories_build" : "build";
    private static final int ID = ProjectRuntime.STORIES ? 3 : 1, DONE_ID = ID + 1;
    private static final String EXTRA_DISC = "disc", EXTRA_TITLE = "title", EXTRA_DONE = "done", EXTRA_FAILED = "failed";
    private static final String EXTRA_STOP = "stop", EXTRA_HOLD = "hold", EXTRA_SOURCE = "source"; // source: another server, debug builds only
    // the notification's second line, in the launcher's language: while paused for heat, and the stage names in the order
    // of launcher/model/phone_build.h stageIndex (build tools, disc, translate, compile, pack)
    private static final String EXTRA_PAUSED = "paused", EXTRA_LIMIT = "limit", EXTRA_HELD = "held", EXTRA_STAGES = "stages";
    private static final String EXTRA_FOLDER = "folder"; // the build's folder in the app's files (launcher/model/phone_build.h)
    // what a request holds, in order; the stage names follow
    private static final String[] REQUEST = {EXTRA_DISC, EXTRA_TITLE, EXTRA_DONE, EXTRA_FAILED, EXTRA_PAUSED, EXTRA_LIMIT, EXTRA_HELD, EXTRA_FOLDER};
    // the wake lock is held a few minutes at a time and renewed from the 5 s tick: a build of hours keeps the phone awake,
    // and a lock nobody renews (this process gone wrong) lets go by itself
    private static final long AWAKE_MS = 10 * 60 * 1000L;

    private static native boolean nativeRun(String root, String kit, String programs, String source, int disc);

    private final Handler handler = new Handler(Looper.getMainLooper());
    private PowerManager.WakeLock awake;
    private boolean started;
    private String title = "";
    private String pausedText = "";
    private String limitText = "";
    private String heldText = "";
    private boolean held; // the programs were stopped for the player's Pause
    private File buildRoot;
    private String[] stageNames = new String[0];

    static boolean running(Context c) {
        ActivityManager am = c.getSystemService(ActivityManager.class);
        List<ActivityManager.RunningAppProcessInfo> list = am != null ? am.getRunningAppProcesses() : null;
        if (list != null)
            for (ActivityManager.RunningAppProcessInfo p : list)
                if (p.processName != null && p.processName.endsWith(ProjectRuntime.process("build")))
                    return true;
        return false;
    }

    /** request: REQUEST's texts, then the stage names */
    static void start(Activity a, String[] request) {
        if (Build.VERSION.SDK_INT >= 33 && a.checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED)
            a.requestPermissions(new String[] {Manifest.permission.POST_NOTIFICATIONS}, 0x5A11);
        Intent i = ProjectRuntime.build(a);
        for (int k = 0; k < REQUEST.length && k < request.length; k++)
            i.putExtra(REQUEST[k], request[k]);
        if (request.length > REQUEST.length)
            i.putExtra(EXTRA_STAGES, java.util.Arrays.copyOfRange(request, REQUEST.length, request.length));
        a.startForegroundService(i);
    }

    static void stop(Context c) {
        if (running(c))
            c.startService(ProjectRuntime.build(c).putExtra(EXTRA_STOP, true));
    }

    static void hold(Context c) {
        if (running(c))
            c.startService(ProjectRuntime.build(c).putExtra(EXTRA_HOLD, true));
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        if (intent == null || intent.getBooleanExtra(EXTRA_STOP, false)) {
            end(); // the compilers are this process's children and go with it
            return START_NOT_STICKY;
        }
        if (intent.getBooleanExtra(EXTRA_HOLD, false)) {
            if (started) {
                hold(buildRoot);
                progress(buildRoot);
            } else {
                stopSelf();
            }
            return START_NOT_STICKY;
        }
        if (started)
            return START_NOT_STICKY;
        started = true;
        title = text(intent, EXTRA_TITLE, getString(R.string.app_name));
        pausedText = text(intent, EXTRA_PAUSED, "");
        limitText = text(intent, EXTRA_LIMIT, "");
        heldText = text(intent, EXTRA_HELD, "");
        String[] stages = intent.getStringArrayExtra(EXTRA_STAGES);
        stageNames = stages != null ? stages : new String[0];
        getSystemService(NotificationManager.class)
                .createNotificationChannel(new NotificationChannel(CHANNEL, title, NotificationManager.IMPORTANCE_LOW));
        Notification n = notification(title, 0, 0, true);
        if (Build.VERSION.SDK_INT >= 29)
            startForeground(ID, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC);
        else
            startForeground(ID, n);
        PowerManager power = getSystemService(PowerManager.class);
        awake = power.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "sa:build");
        awake.setReferenceCounted(false); // one release in end() whatever the number of acquire()s; each acquire(timeout) restarts the timeout
        awake.acquire(AWAKE_MS);
        File root = new File(getFilesDir(), text(intent, EXTRA_FOLDER, "phonebuild"));
        buildRoot = root;
        power.addThermalStatusListener(status -> cool(root, status));
        handler.postDelayed(new Runnable() {
            @Override
            public void run() {
                hold(root);
                cool(root, power.getCurrentThermalStatus());
                progress(root);
                handler.postDelayed(this, 5000);
            }
        }, 5000);
        new Thread(() -> work(intent, root), "build").start();
        return START_NOT_STICKY;
    }

    // Android 15 (API 35) stops a dataSync service after about 6 hours in 24 in the background and calls this: stop at once
    // (the system kills a service that doesn't within seconds). The marker file tells the launcher why (phone_build.cpp "limit");
    // the compiled units stay, so Continue goes on. On older Androids the system never calls it.
    @Override
    public void onTimeout(int startId, int fgsType) {
        if (buildRoot != null) {
            try {
                new FileOutputStream(new File(buildRoot, "stopped_by_limit")).close();
            } catch (IOException e) {
                Log.w(TAG, "can't mark the time limit: " + e);
            }
        }
        Log.i(TAG, "Android's time limit for this service was reached");
        getSystemService(NotificationManager.class).notify(DONE_ID, notification(limitText.isEmpty() ? title : limitText, 0, 0, false));
        end();
    }

    private static String text(Intent i, String name, String otherwise) {
        String s = i.getStringExtra(name);
        return s == null || s.isEmpty() ? otherwise : s;
    }

    private void work(Intent intent, File root) {
        boolean ok = false;
        try {
            File kit = new File(getCacheDir(), "kit.tar");
            try (InputStream in = getAssets().open(ProjectRuntime.asset("phonebuild/kit.tar")); OutputStream out = new FileOutputStream(kit)) {
                copy(in, out);
            }
            System.loadLibrary(ProjectRuntime.LAUNCHER);
            boolean debug = (getApplicationInfo().flags & ApplicationInfo.FLAG_DEBUGGABLE) != 0;
            try (BuildPrograms programs = new BuildPrograms(this)) {
                ok = nativeRun(root.getAbsolutePath(), kit.getAbsolutePath(), programs.directory,
                        debug ? text(intent, EXTRA_SOURCE, "") : "", openDisc(text(intent, EXTRA_DISC, "")));
            }
            //noinspection ResultOfMethodCallIgnored
            kit.delete();
        } catch (Exception | UnsatisfiedLinkError e) {
            Log.e(TAG, "the build could not run", e);
        }
        Log.i(TAG, ok ? "the pack is built" : "the build stopped");
        final String end = text(intent, ok ? EXTRA_DONE : EXTRA_FAILED, title);
        handler.post(() -> {
            getSystemService(NotificationManager.class).notify(DONE_ID, notification(end, 0, 0, false));
            end();
        });
    }

    private int openDisc(String disc) {
        try {
            ParcelFileDescriptor p = disc.startsWith("content:") ? getContentResolver().openFileDescriptor(Uri.parse(disc), "r")
                    : ParcelFileDescriptor.open(new File(disc), ParcelFileDescriptor.MODE_READ_ONLY);
            return p == null ? -1 : p.detachFd();
        } catch (Exception e) {
            Log.w(TAG, "can't open the disc: " + e);
            return -1;
        }
    }

    private void end() {
        handler.removeCallbacksAndMessages(null);
        if (awake != null && awake.isHeld())
            awake.release();
        stopForeground(STOP_FOREGROUND_REMOVE);
        stopSelf();
        handler.postDelayed(() -> {
            // the programs it started, then this process; never the process group: the launcher on screen is in it
            int me = android.os.Process.myPid();
            for (int round = 0; round < 2; ++round) // twice: one that started a compiler in between
                for (int pid : ProcessTree.under(new File("/proc"), me))
                    try {
                        Os.kill(pid, OsConstants.SIGKILL);
                    } catch (Exception e) {
                        Log.i(TAG, "already gone: " + pid);
                    }
            android.os.Process.killProcess(me);
        }, 300);
    }

    // The player's Pause (launcher/model/phone_build.cpp markHeld): every program of the build stands still where it is, and the
    // phone may sleep. Asked again every few seconds, for one that was just being started. Without the marker they go on.
    private void hold(File root) {
        boolean want = new File(root, "paused_by_user").exists();
        if (want || held) {
            List<Integer> all = ProcessTree.under(new File("/proc"), android.os.Process.myPid());
            if (!want)
                java.util.Collections.reverse(all); // those waited for first
            for (int pid : all)
                try {
                    Os.kill(pid, want ? OsConstants.SIGSTOP : OsConstants.SIGCONT);
                } catch (Exception e) {
                    Log.i(TAG, "already gone: " + pid);
                }
        }
        held = want;
        if (!want)
            awake.acquire(AWAKE_MS);
        else if (awake.isHeld())
            awake.release();
    }

    // new compiles wait while the phone is hot (the file the runner looks for): from SEVERE on, or with the player's
    // "Keep going when warm" (launcher/model/phone_build.cpp setWarmOk) from CRITICAL on
    private void cool(File root, int status) {
        File pause = new File(root, "work/pause");
        boolean warmOk = new File(root, "keep_going_warm").exists();
        int wait = warmOk ? PowerManager.THERMAL_STATUS_CRITICAL : PowerManager.THERMAL_STATUS_SEVERE;
        try {
            if (status >= wait && !pause.exists() && pause.getParentFile().isDirectory())
                new FileOutputStream(pause).close();
            else if (status < wait && pause.exists() && !pause.delete())
                Log.w(TAG, "can't remove the pause file");
        } catch (IOException e) {
            Log.w(TAG, "can't pause: " + e);
        }
    }

    // the stage's place in stageNames (launcher/model/phone_build.cpp stageIndex, for the stages status.txt names), -1: unknown
    private static int stageIndex(String stage) {
        switch (stage) {
            case "download": case "unpack": return 0;
            case "disc": return 1;
            case "recompile": return 2;
            case "headers": case "compile": return 3;
            case "link": return 4;
            default: return -1;
        }
    }

    // status.txt: state, stage, done, total. The second line of the notification: the stage and its whole percent, or
    // why it stands still while the phone is hot (the pause file cool() writes)
    private void progress(File root) {
        try (BufferedReader in = new BufferedReader(new FileReader(new File(root, "status.txt")))) {
            in.readLine();
            String stage = in.readLine();
            long done = Long.parseLong(in.readLine()), total = Long.parseLong(in.readLine());
            int percent = total > 0 ? (int) Math.min(100, 100 * done / total) : 0;
            String line = "";
            int at = stage == null ? -1 : stageIndex(stage);
            if (at >= 0 && at < stageNames.length)
                line = stageNames[at] + (total > 0 ? "  ·  " + percent + "%" : "");
            if (new File(root, "work/pause").exists() && !pausedText.isEmpty())
                line = pausedText;
            if (held && !heldText.isEmpty())
                line = heldText;
            getSystemService(NotificationManager.class).notify(ID, notification(title, line, percent, 100, true));
        } catch (Exception ignored) {
            // not written yet
        }
    }

    private Notification notification(String text, int done, int total, boolean ongoing) {
        return notification(text, "", done, total, ongoing);
    }

    private Notification notification(String text, String line, int done, int total, boolean ongoing) {
        PendingIntent open = PendingIntent.getActivity(this, 0, ProjectRuntime.launcher(this), PendingIntent.FLAG_IMMUTABLE);
        Notification.Builder b = new Notification.Builder(this, CHANNEL).setSmallIcon(android.R.drawable.stat_sys_download)
                .setContentTitle(text).setContentIntent(open).setOngoing(ongoing).setOnlyAlertOnce(true);
        if (!line.isEmpty())
            b.setContentText(line).setStyle(new Notification.BigTextStyle().bigText(line));
        if (ongoing)
            b.setProgress(total, done, total == 0);
        return b.build();
    }

    private static void copy(InputStream in, OutputStream out) throws IOException {
        byte[] buf = new byte[1 << 16];
        for (int n; (n = in.read(buf)) > 0;)
            out.write(buf, 0, n);
    }

    /** From C++: `url` into `path`, going on after what it holds. 200 complete, 404 gone, 0 no connection. */
    static int fetch(String url, String path) {
        File to = new File(path);
        HttpURLConnection c = null;
        try {
            c = (HttpURLConnection) new URL(url).openConnection();
            c.setConnectTimeout(30000);
            c.setReadTimeout(60000);
            c.setRequestProperty("User-Agent", "Debian APT-HTTP/1.3"); // the server refuses some defaults; says nothing of the phone
            c.setRequestProperty("Accept-Encoding", "identity");
            long have = to.length();
            if (have > 0)
                c.setRequestProperty("Range", "bytes=" + have + "-");
            int code = c.getResponseCode();
            if (code == 416)
                return 200; // nothing left to fetch: the checksum says whether it is right
            if (code == 404 || code == 410)
                return 404;
            if (code != 200 && code != 206)
                return 0;
            try (InputStream in = c.getInputStream(); OutputStream out = new FileOutputStream(to, code == 206)) {
                copy(in, out);
            }
            return 200;
        } catch (IOException e) {
            Log.w(TAG, "fetch: " + e);
            return 0;
        } finally {
            if (c != null)
                c.disconnect();
        }
    }

    /** From C++: an .xz file unpacked */
    static boolean unxz(String xz, String plain) {
        try (InputStream in = new XZInputStream(new BufferedInputStream(new FileInputStream(xz)));
             OutputStream out = new FileOutputStream(plain)) {
            copy(in, out);
            return true;
        } catch (IOException e) {
            Log.w(TAG, "unxz: " + e);
            return false;
        }
    }
}
