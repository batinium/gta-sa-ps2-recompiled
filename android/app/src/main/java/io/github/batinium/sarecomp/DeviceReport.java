// [android] The Device check's shareable text (docs/ANDROID.md "Device support"): the report with no personal data
// (no serial, IMEI, account, file names), the scrubbing of a log tail, and the parse of the last-failure file.
//
// Plain Java (no Android classes): DeviceCheckTest runs it on the computer's JVM.
package io.github.batinium.sarecomp;

import java.util.ArrayList;
import java.util.Collections;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.regex.Pattern;

final class DeviceReport {
    private DeviceReport() {}


    private static final Pattern[] SCRUB = {
            Pattern.compile("content://\\S+"),
            Pattern.compile("/storage/[^\\s:;,)]+"),
            Pattern.compile("/sdcard/[^\\s:;,)]+"),
            Pattern.compile("/data/(?:user|data)/\\d*/?[^\\s/]+"),
            Pattern.compile("/data/app/[^\\s:;,)]+"),
            Pattern.compile("[A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\\.[A-Za-z]{2,}"),
    };
    private static final String[] SCRUB_AS = {"content://<file>", "/storage/<file>", "/sdcard/<file>", "<app>", "<apk>", "<email>"};

    /** Text with file locations, document links and e-mail addresses replaced (a log tail for the report) */
    static String scrub(String text) {
        if (text == null)
            return "";
        for (int i = 0; i < SCRUB.length; i++)
            text = SCRUB[i].matcher(text).replaceAll(java.util.regex.Matcher.quoteReplacement(SCRUB_AS[i]));
        return text;
    }

    private static String mark(DeviceCheck.Level l) {
        switch (l) {
            case OK: return "[ok]  ";
            case WARN: return "[warn]";
            case FAIL: return "[FAIL]";
            default: return "[info]";
        }
    }

    /**
     * The shareable report: the app, the phone (make, model, SoC, Android, ABI, memory), the GPU and driver, each check;
     * then the last failure's lines and a scrubbed log tail when given. Nothing personal: no serial, IMEI, account,
     * phone number or file names.
     */
    static String report(DeviceCheck.Probe p, DeviceCheck.Result r, String failure, String logTail) {
        StringBuilder b = new StringBuilder();
        b.append("GTA San Andreas Recompiled - device report\n");
        b.append("App: ").append(p.appVersion).append('\n');
        b.append("Phone: ").append(p.manufacturer).append(' ').append(p.model)
                .append(p.soc.isEmpty() ? "" : " (SoC " + p.soc + ")").append('\n');
        b.append("Android: ").append(p.release).append(" (API ").append(p.sdk).append("), ABI ")
                .append(String.join(" ", p.abis)).append(", RAM ").append(String.format(Locale.ROOT, "%.1f GB", p.ramMb / 1024.0))
                .append('\n');
        b.append("Driver chosen: ").append(p.customDriver != null ? "custom: " + p.customDriver : "system")
                .append(p.customDriverSupport ? "" : " (this build has no custom driver support)").append('\n');
        if (p.probeRan && p.probeError == null) {
            b.append("Vulkan loader: ").append(DeviceCheck.version(p.loaderVersion)).append(", instance: ")
                    .append(String.join(" ", p.instanceExtensions)).append('\n');
            for (DeviceCheck.Gpu g : p.gpus) {
                b.append("GPU: ").append(g.name).append(String.format(Locale.ROOT, " [%s 0x%04X:0x%08X, type %d]",
                        DeviceCheck.vendorName(g.vendorId), g.vendorId, g.deviceId, g.type)).append(g == r.gpu ? " (used)" : "").append('\n');
                b.append("  Vulkan ").append(DeviceCheck.version(g.apiVersion)).append(", driver ").append(DeviceCheck.driverText(g))
                        .append(", ").append(g.deviceLocalMb).append(" MB device-local\n");
                b.append("  extensions: ").append(g.extensions.isEmpty() ? "(none of those checked)" : String.join(" ", g.extensions))
                        .append('\n');
                List<String> fs = new ArrayList<>();
                for (Map.Entry<String, Boolean> e : g.features.entrySet())
                    fs.add(e.getKey() + "=" + (e.getValue() ? "yes" : "no"));
                b.append("  features: ").append(String.join(" ", fs)).append('\n');
                List<String> m = DeviceCheck.missing(g);
                b.append("  missing for the game: ").append(m.isEmpty() ? "nothing" : String.join(", ", m)).append('\n');
            }
        } else if (p.probeError != null)
            b.append("Vulkan: ").append(p.probeError).append('\n');
        else
            b.append("Vulkan: the check ").append(p.probeCrashed ? "crashed or timed out" : "did not run").append('\n');
        b.append("\nVerdict: ").append(r.level).append(" - ").append(r.summary).append('\n');
        for (DeviceCheck.Item i : r.items) {
            b.append(mark(i.level)).append(' ').append(i.title).append(": ").append(i.detail);
            if (i.fix != null && i.level != DeviceCheck.Level.OK)
                b.append(" Fix: ").append(i.fix);
            b.append('\n');
        }
        if (failure != null && !failure.trim().isEmpty())
            b.append("\nLast failure:\n").append(scrub(failure.trim())).append('\n');
        if (logTail != null && !logTail.trim().isEmpty())
            b.append("\nLog (last lines):\n").append(scrub(logTail.trim())).append('\n');
        return b.toString();
    }

    /** "key: value" lines (files/logs/last_failure.txt, src/android/device_status.cpp) as a map */
    static Map<String, String> parseFailure(String text) {
        Map<String, String> m = new LinkedHashMap<>();
        if (text == null)
            return m;
        for (String line : text.split("\n")) {
            int colon = line.indexOf(": ");
            if (colon > 0)
                m.put(line.substring(0, colon).trim(), line.substring(colon + 2).trim());
        }
        return Collections.unmodifiableMap(m);
    }
}
