// [android] The device check's native step (docs/ANDROID.md "Device support"), in a process of its own (":probe" in the
// manifest): libsaprobe.so (src/android/probe/vk_probe.cpp) loads Vulkan as the game will - the system's, or the chosen
// custom driver through libadrenotools - and lists what the GPU has, as JSON, sent back to the launcher through the
// ResultReceiver it passed. A driver that crashes or hangs here takes this process down, never the launcher (which then
// times out and says so). The process ends after each check, so no driver stays loaded.
package io.github.batinium.sarecomp;

import android.os.Build;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.os.Bundle;
import android.os.IBinder;
import android.os.ResultReceiver;
import android.util.Log;

public class ProbeService extends Service {
    @Override
    protected void attachBaseContext(Context base) {
        super.attachBaseContext(ProjectApplication.scoped(base));
    }

    static final String EXTRA_RECEIVER = "receiver";
    static final String EXTRA_DRIVER_DIR = "driverDir";
    static final String EXTRA_DRIVER_LIB = "driverLib";
    static final String KEY_JSON = "json";

    private static native String nativeProbe(String driverDir, String driverLib, String hookDir, String tmpDir);

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        if (intent == null) {
            stopSelf();
            return START_NOT_STICKY;
        }
        @SuppressWarnings("deprecation")
        ResultReceiver receiver = Build.VERSION.SDK_INT >= 33 ? intent.getParcelableExtra(EXTRA_RECEIVER, ResultReceiver.class)
                : intent.getParcelableExtra(EXTRA_RECEIVER);
        String dir = intent.getStringExtra(EXTRA_DRIVER_DIR), lib = intent.getStringExtra(EXTRA_DRIVER_LIB);
        new Thread(() -> {
            String json;
            try {
                System.loadLibrary(ProjectRuntime.STORIES ? "stories_saprobe" : "saprobe");
                java.io.File tmp = new java.io.File(getCacheDir(), "adrenotools");
                tmp.mkdirs();
                json = nativeProbe(dir, lib, getApplicationInfo().nativeLibraryDir, tmp.getAbsolutePath());
            } catch (Throwable t) { // UnsatisfiedLinkError: an APK without the probe
                json = "{\"error\":" + org.json.JSONObject.quote("the check's library could not be loaded: " + t) + "}";
            }
            Log.i("sa", "[device-check] " + json);
            if (receiver != null) {
                Bundle b = new Bundle();
                b.putString(KEY_JSON, json);
                receiver.send(0, b);
            }
            stopSelf();
            // the driver goes with the process: the next check (another driver) starts clean
            new android.os.Handler(android.os.Looper.getMainLooper())
                    .postDelayed(() -> android.os.Process.killProcess(android.os.Process.myPid()), 300);
        }, "device-check").start();
        return START_NOT_STICKY;
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }
}
