// [android] The device check's Android side (docs/ANDROID.md "Device support"): the phone's facts from Java (Android,
// ABI, memory, make and model, SoC), the native probe run in its own process (ProbeService) with the driver the game
// would use, its JSON into a DeviceCheck.Probe, and the files the game leaves for the launcher (files/logs/:
// last_failure.txt, launch_state, driver_fallback.txt, game.log) with the reasons Android gives for the game process's
// last end. DeviceCheck decides; LauncherActivity shows.
package io.github.batinium.sarecomp;

import android.app.ActivityManager;
import android.app.ApplicationExitInfo;
import android.content.Context;
import android.content.Intent;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.ResultReceiver;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.Iterator;
import java.util.List;
import java.util.concurrent.atomic.AtomicBoolean;

final class DeviceInfo {
    private DeviceInfo() {}

    static final long PROBE_TIMEOUT_MS = 15000;

    interface Callback {
        void done(DeviceCheck.Probe probe, DeviceCheck.Result result);
    }

    /** The last check of this launcher process (null before the first) */
    static DeviceCheck.Probe lastProbe;
    static DeviceCheck.Result lastResult;

    static File logsDir(Context c) {
        return new File(c.getFilesDir(), "logs");
    }

    /** Android, ABI, memory, make / model / SoC: nothing that identifies the person or the phone itself */
    static DeviceCheck.Probe javaFacts(Context c) {
        DeviceCheck.Probe p = new DeviceCheck.Probe();
        p.sdk = Build.VERSION.SDK_INT;
        p.release = Build.VERSION.RELEASE == null ? "" : Build.VERSION.RELEASE;
        p.manufacturer = Build.MANUFACTURER == null ? "" : Build.MANUFACTURER;
        p.model = Build.MODEL == null ? "" : Build.MODEL;
        // Build.SOC_* exist from Android 12 (API 31); the app installs from Android 10 (tools/android_pins.py MIN_SDK)
        p.soc = Build.VERSION.SDK_INT < 31 ? "" : (Build.SOC_MANUFACTURER == null ? "" : Build.SOC_MANUFACTURER + " ") + (Build.SOC_MODEL == null ? "" : Build.SOC_MODEL);
        p.soc = p.soc.trim();
        p.hardware = Build.HARDWARE == null ? "" : Build.HARDWARE;
        p.abis = Build.SUPPORTED_ABIS;
        p.appVersion = BuildConfig.VERSION_NAME + " (" + BuildConfig.SA_BUILD_TAG + ")";
        p.customDriverSupport = BuildConfig.SA_ADRENOTOOLS;
        ActivityManager am = c.getSystemService(ActivityManager.class);
        if (am != null) {
            ActivityManager.MemoryInfo mi = new ActivityManager.MemoryInfo();
            am.getMemoryInfo(mi);
            p.ramMb = mi.totalMem >> 20;
        }
        return p;
    }

    /** Runs the check (the probe in its own process) with `driver` (null: the system's); the callback on the main thread */
    static void run(Context c, GpuDrivers.Driver driver, Callback cb) {
        Handler main = new Handler(Looper.getMainLooper());
        AtomicBoolean answered = new AtomicBoolean();
        DeviceCheck.Probe p = javaFacts(c);
        p.customDriver = driver != null ? driver.label() : null;
        Runnable finish = () -> {
            DeviceCheck.Result r = DeviceCheck.evaluate(p);
            lastProbe = p;
            lastResult = r;
            cb.done(p, r);
        };
        ResultReceiver receiver = new ResultReceiver(main) {
            @Override
            protected void onReceiveResult(int code, Bundle data) {
                if (!answered.compareAndSet(false, true))
                    return;
                parse(data != null ? data.getString(ProbeService.KEY_JSON) : null, p);
                finish.run();
            }
        };
        Intent i = ProjectRuntime.probe(c).putExtra(ProbeService.EXTRA_RECEIVER, receiver);
        if (driver != null)
            i.putExtra(ProbeService.EXTRA_DRIVER_DIR, driver.dir.getAbsolutePath()).putExtra(ProbeService.EXTRA_DRIVER_LIB,
                    driver.libraryName);
        try {
            c.startService(i);
        } catch (RuntimeException e) { // not allowed from the background
            answered.set(true);
            p.probeCrashed = false;
            finish.run();
            return;
        }
        main.postDelayed(() -> {
            if (!answered.compareAndSet(false, true))
                return;
            p.probeCrashed = true; // the probe's process died (a driver crash) or hung
            finish.run();
        }, PROBE_TIMEOUT_MS);
    }

    /** The probe's JSON (vk_probe.cpp) into `p` */
    static void parse(String json, DeviceCheck.Probe p) {
        if (json == null) {
            p.probeCrashed = true;
            return;
        }
        try {
            JSONObject o = new JSONObject(json);
            p.probeRan = true;
            p.loader = o.optString("loader", "system");
            if (o.has("error"))
                p.probeError = o.getString("error");
            p.loaderVersion = o.optLong("loaderVersion", 0);
            JSONArray ie = o.optJSONArray("instanceExtensions");
            for (int k = 0; ie != null && k < ie.length(); k++)
                p.instanceExtensions.add(ie.getString(k));
            JSONArray gpus = o.optJSONArray("gpus");
            for (int k = 0; gpus != null && k < gpus.length(); k++) {
                JSONObject g = gpus.getJSONObject(k);
                DeviceCheck.Gpu d = new DeviceCheck.Gpu();
                d.name = g.optString("name", "");
                d.vendorId = g.optInt("vendorId");
                d.deviceId = g.optInt("deviceId");
                d.type = g.optInt("type", 1);
                d.apiVersion = g.optLong("apiVersion");
                d.driverVersion = g.optLong("driverVersion");
                d.driverId = g.optInt("driverId");
                d.driverName = g.optString("driverName", "");
                d.driverInfo = g.optString("driverInfo", "");
                d.graphicsQueue = g.optBoolean("graphicsQueue", true);
                d.deviceLocalMb = g.optLong("deviceLocalMb");
                JSONArray ex = g.optJSONArray("extensions");
                for (int e = 0; ex != null && e < ex.length(); e++)
                    d.extensions.add(ex.getString(e));
                JSONObject f = g.optJSONObject("features");
                if (f != null)
                    for (Iterator<String> it = f.keys(); it.hasNext(); ) {
                        String key = it.next();
                        d.features.put(key, f.optBoolean(key));
                    }
                p.gpus.add(d);
            }
        } catch (JSONException e) {
            p.probeRan = true;
            p.probeError = "the check's answer could not be read (" + e.getMessage() + ")";
        }
    }

    // ---- what the game left ------------------------------------------------------------------------------------------

    static String readText(File f) {
        try {
            return new String(Files.readAllBytes(f.toPath()), StandardCharsets.UTF_8);
        } catch (IOException e) {
            return null;
        }
    }

    /** The last `lines` lines of files/logs/game.log (scrubbed in the report) */
    static String logTail(Context c, int lines) {
        String log = readText(new File(logsDir(c), "game.log"));
        if (log == null)
            return null;
        String[] all = log.split("\n");
        StringBuilder b = new StringBuilder();
        for (int k = Math.max(0, all.length - lines); k < all.length; k++)
            b.append(all[k]).append('\n');
        return b.toString();
    }

    /** Why Android ended the game's process the last times (ApplicationExitInfo), newest first */
    static String exitReasons(Context c) {
        if (Build.VERSION.SDK_INT < 30) // ApplicationExitInfo: Android 11
            return null;
        ActivityManager am = c.getSystemService(ActivityManager.class);
        if (am == null)
            return null;
        List<String> out = new ArrayList<>();
        try {
            for (ApplicationExitInfo e : am.getHistoricalProcessExitReasons(c.getPackageName(), 0, 8)) {
                if (e.getProcessName() == null || !e.getProcessName().endsWith(ProjectRuntime.process("game")))
                    continue;
                out.add(android.text.format.DateFormat.format("yyyy-MM-dd HH:mm", e.getTimestamp()) + " " + reason(e.getReason())
                        + " status " + e.getStatus() + (e.getDescription() != null ? " (" + e.getDescription() + ")" : ""));
                if (out.size() >= 3)
                    break;
            }
        } catch (RuntimeException ignored) {
        }
        return out.isEmpty() ? null : String.join("\n", out);
    }

    /** Android recorded a crash or a hang of the game's process after `sinceMs` (Android 11+; older: never) */
    static boolean crashedSince(Context c, long sinceMs) {
        if (Build.VERSION.SDK_INT < 30)
            return false;
        ActivityManager am = c.getSystemService(ActivityManager.class);
        if (am == null)
            return false;
        try {
            for (ApplicationExitInfo e : am.getHistoricalProcessExitReasons(c.getPackageName(), 0, 8)) {
                if (e.getProcessName() == null || !e.getProcessName().endsWith(ProjectRuntime.process("game")) || e.getTimestamp() < sinceMs)
                    continue;
                int r = e.getReason();
                return r == ApplicationExitInfo.REASON_CRASH || r == ApplicationExitInfo.REASON_CRASH_NATIVE
                        || r == ApplicationExitInfo.REASON_ANR;
            }
        } catch (RuntimeException ignored) {
        }
        return false;
    }

    private static String reason(int r) {
        switch (r) {
            case ApplicationExitInfo.REASON_EXIT_SELF: return "EXIT_SELF";
            case ApplicationExitInfo.REASON_SIGNALED: return "SIGNALED";
            case ApplicationExitInfo.REASON_LOW_MEMORY: return "LOW_MEMORY";
            case ApplicationExitInfo.REASON_CRASH: return "CRASH";
            case ApplicationExitInfo.REASON_CRASH_NATIVE: return "CRASH_NATIVE";
            case ApplicationExitInfo.REASON_ANR: return "ANR";
            case ApplicationExitInfo.REASON_INITIALIZATION_FAILURE: return "INITIALIZATION_FAILURE";
            case ApplicationExitInfo.REASON_EXCESSIVE_RESOURCE_USAGE: return "EXCESSIVE_RESOURCE_USAGE";
            case ApplicationExitInfo.REASON_USER_REQUESTED: return "USER_REQUESTED";
            case ApplicationExitInfo.REASON_USER_STOPPED: return "USER_STOPPED";
            case ApplicationExitInfo.REASON_DEPENDENCY_DIED: return "DEPENDENCY_DIED";
            case ApplicationExitInfo.REASON_OTHER: return "OTHER";
            default: return "REASON_" + r;
        }
    }

    /** The game's process (":game") is still running */
    static boolean gameRunning(Context c) {
        ActivityManager am = c.getSystemService(ActivityManager.class);
        if (am == null || am.getRunningAppProcesses() == null)
            return false;
        for (ActivityManager.RunningAppProcessInfo p : am.getRunningAppProcesses())
            if (p.processName != null && p.processName.endsWith(ProjectRuntime.process("game")))
                return true;
        return false;
    }

    /** The full shareable report: the check, the last failure (when given), Android's exit reasons, the log's end */
    static String report(Context c, String failure) {
        DeviceCheck.Probe p = lastProbe != null ? lastProbe : javaFacts(c);
        DeviceCheck.Result r = lastResult != null ? lastResult : DeviceCheck.evaluate(p);
        String exits = exitReasons(c);
        String fail = failure;
        if (exits != null)
            fail = (fail == null ? "" : fail.trim() + "\n") + "Android's exit reasons (game process):\n" + exits;
        return DeviceReport.report(ProjectRuntime.LABEL, p, r, fail, logTail(c, 40));
    }
}
