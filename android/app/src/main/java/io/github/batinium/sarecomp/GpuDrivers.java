// [android] Custom GPU drivers (docs/ANDROID.md "Custom GPU driver"), Qualcomm Adreno only, as the Switch / PS2
// emulators have them: a Vulkan driver package the player got themselves (Mesa Turnip, or a patched Qualcomm driver: a
// .zip with meta.json and the driver's .so) is imported here into the app's private folder, files/gpu_drivers/<id>/,
// and loaded by the game and the device check through libadrenotools (src/android/gpu_driver.h). The app ships no
// driver and downloads none. Nothing in a package is run by the launcher itself; the device check loads it in its own
// process (ProbeService) first.
//
// The import's checks (names, sizes, meta.json, ARM64 ELF) are GpuDriverZip's, run on the computer's JVM by DeviceCheckTest.
// A driver that failed a start (LaunchGuard) is remembered as "bad" with the reason: the list says so and choosing it again
// asks first. The player can also force the system driver for a start with SA_GPU_DRIVER_OFF=1 in files/env.txt.
package io.github.batinium.sarecomp;

import android.content.Context;
import android.content.SharedPreferences;
import android.net.Uri;
import android.os.Build;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Locale;

final class GpuDrivers {
    private GpuDrivers() {}

    static final class Driver {
        String id = "", name = "", vendor = "", driverVersion = "", description = "", libraryName = "", author = "";
        int minApi;
        File dir;

        String label() {
            return name + (driverVersion.isEmpty() ? "" : " " + driverVersion);
        }
    }

    /** What the last import said besides "ok" (a vendor other than Qualcomm...): for the dialog that offers the driver */
    static volatile List<String> lastWarnings = new ArrayList<>();

    static File root(Context c) {
        return new File(c.getFilesDir(), "gpu_drivers");
    }

    private static SharedPreferences prefs(Context c) {
        return c.getSharedPreferences("gpu_driver", Context.MODE_PRIVATE);
    }

    /** Custom drivers can be used: this build has libadrenotools and the GPU is an Adreno (Qualcomm) */
    static boolean usable(Context c, DeviceCheck.Gpu probed) {
        return BuildConfig.SA_ADRENOTOOLS && isAdrenoPhone(probed);
    }

    /** The last check's GPU when there is one, else the SoC maker (Qualcomm) */
    static boolean isAdrenoPhone(DeviceCheck.Gpu probed) {
        if (probed != null)
            return DeviceCheck.isAdreno(probed);
        String soc = Build.VERSION.SDK_INT < 31 || Build.SOC_MANUFACTURER == null ? "" : Build.SOC_MANUFACTURER.toLowerCase(Locale.ROOT);
        return soc.contains("qti") || soc.contains("qualcomm");
    }

    static List<Driver> list(Context c) {
        List<Driver> out = new ArrayList<>();
        File[] dirs = root(c).listFiles();
        if (dirs == null)
            return out;
        Arrays.sort(dirs);
        for (File d : dirs) {
            if (!d.isDirectory() || d.getName().startsWith("."))
                continue;
            try {
                GpuDriverZip.Meta m = GpuDriverZip.parseMeta(new String(Files.readAllBytes(new File(d, "meta.json").toPath()), StandardCharsets.UTF_8));
                if (!new File(d, m.libraryName).isFile())
                    continue;
                Driver x = new Driver();
                x.id = d.getName();
                x.dir = d;
                x.name = m.name;
                x.vendor = m.vendor;
                x.driverVersion = m.driverVersion;
                x.description = m.description;
                x.libraryName = m.libraryName;
                x.author = m.author;
                x.minApi = m.minApi;
                out.add(x);
            } catch (IOException | IllegalArgumentException ignored) {
            }
        }
        return out;
    }

    static Driver find(Context c, String id) {
        if (id == null || id.isEmpty())
            return null;
        for (Driver d : list(c))
            if (d.id.equals(id))
                return d;
        return null;
    }

    /** The chosen driver, or null: the system's (also when the chosen one is gone or can't be used here) */
    static Driver selected(Context c) {
        if (!BuildConfig.SA_ADRENOTOOLS)
            return null;
        return find(c, prefs(c).getString("selected", ""));
    }

    static void select(Context c, String id) {
        prefs(c).edit().putString("selected", id == null ? "" : id).commit();
    }

    static boolean delete(Context c, String id) {
        Driver d = find(c, id);
        if (d == null)
            return false;
        if (id.equals(prefs(c).getString("selected", "")))
            select(c, null);
        prefs(c).edit().remove("bad:" + id).apply();
        GpuDriverZip.deleteTree(d.dir);
        return true;
    }

    // ---- a driver that failed a start ------------------------------------------------------------------------------

    /** The safe mode reverted to the system driver because of this one: remember why, until it is deleted or imported again */
    static void markBad(Context c, String id, String reason) {
        if (id != null && !id.isEmpty())
            prefs(c).edit().putString("bad:" + id, reason == null ? "it failed to start the game" : reason).apply();
    }

    /** Why the driver failed last time, or null when it did not */
    static String badReason(Context c, String id) {
        return id == null ? null : prefs(c).getString("bad:" + id, null);
    }

    // ---- the import -----------------------------------------------------------------------------------------------

    /** "ok:<id>", or why the package was not imported */
    static String importZip(Context c, Uri uri) {
        try (InputStream raw = c.getContentResolver().openInputStream(uri)) {
            if (raw == null)
                return "The file could not be opened.";
            GpuDriverZip.Result r = GpuDriverZip.importStream(raw, root(c), Build.VERSION.SDK_INT);
            if (r.error != null)
                return r.error;
            lastWarnings = r.warnings;
            prefs(c).edit().remove("bad:" + r.id).apply(); // a new copy gets a new chance
            return "ok:" + r.id;
        } catch (IOException | SecurityException e) {
            return "Not a readable .zip: " + e.getMessage();
        }
    }

    static void deleteTree(File f) {
        GpuDriverZip.deleteTree(f);
    }
}
