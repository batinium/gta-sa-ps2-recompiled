// Android compatibility verdict from Java device facts and the isolated native Vulkan probe.
// Plain Java: DeviceCheckTest runs on the computer's JVM.
package io.github.batinium.sarecomp;

import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.regex.Pattern;

final class DeviceCheck {
    private DeviceCheck() {}

    /** OK green, WARN yellow (plays, with a note), FAIL red (Play blocked); INFO a note that changes no colour */
    enum Level { OK, INFO, WARN, FAIL }

    static final class Item {
        final Level level;
        final String title, detail, fix;

        Item(Level level, String title, String detail, String fix) {
            this.level = level;
            this.title = title;
            this.detail = detail;
            this.fix = fix;
        }
    }

    /** One GPU as the probe lists it */
    static final class Gpu {
        String name = "";
        int vendorId, deviceId, type = 1; // VkPhysicalDeviceType: 1 integrated, 2 discrete, 3 virtual, 4 CPU, 0 other
        long apiVersion, driverVersion;
        String driverName = "", driverInfo = "";
        int driverId;
        final Set<String> extensions = new LinkedHashSet<>();
        final Map<String, Boolean> features = new LinkedHashMap<>();
        boolean graphicsQueue = true;
        long deviceLocalMb;

        boolean has(String extension) { return extensions.contains(extension); }

        boolean feature(String name) {
            Boolean b = features.get(name);
            return b != null && b;
        }
    }

    static final class Probe {
        int sdk;
        String release = "", manufacturer = "", model = "", soc = "", hardware = "", appVersion = "";
        String[] abis = new String[0];
        long ramMb;
        boolean probeRan;      // the probe answered
        boolean probeCrashed;  // it did not (its process died or it timed out)
        String probeError;     // what the probe could not do (no Vulkan library, vkCreateInstance failed ...)
        String loader = "system";
        long loaderVersion;
        final Set<String> instanceExtensions = new LinkedHashSet<>();
        final List<Gpu> gpus = new ArrayList<>();
        String customDriver;   // "name version" of the custom driver the probe used, or null: the system's
        boolean customDriverSupport; // this APK was built with libadrenotools
    }

    static final class Result {
        Level level = Level.OK;
        final List<Item> items = new ArrayList<>();
        Gpu gpu; // the one the game would use, or null
        String summary = "";
        boolean untested;
        boolean unsupportedChip; // a known Exynos/Kirin family is a warning, never a hard blocker

        boolean blocksPlay() { return level == Level.FAIL; }

        Item firstFailure() {
            for (Item i : items)
                if (i.level == Level.FAIL)
                    return i;
            return null;
        }
    }

    static final int MIN_SDK = 29; // build.gradle minSdk (tools/android_pins.py)
    static final long VK_1_3 = makeVersion(1, 3, 0);
    static final String PUSH_DESCRIPTOR = "VK_KHR_push_descriptor";
    static final String SWAPCHAIN = "VK_KHR_swapchain";
    static final String[] INSTANCE_REQUIRED = {"VK_KHR_surface", "VK_KHR_android_surface"};
    static final String[][] FEATURES_REQUIRED = {
            {"dynamicRendering", "drawing without render passes (Vulkan 1.3)"},
            {"synchronization2", "the renderer's barriers (Vulkan 1.3)"},
            {"shaderDemoteToHelperInvocation", "the PS2's alpha test in shaders (Vulkan 1.3)"},
    };

    static final int VENDOR_QUALCOMM = 0x5143, VENDOR_ARM = 0x13B5, VENDOR_SAMSUNG = 0x144D, VENDOR_IMG = 0x1010,
            VENDOR_NVIDIA = 0x10DE, VENDOR_GOOGLE = 0x1AE0, VENDOR_MESA = 0x10005;

    static long makeVersion(int major, int minor, int patch) { return ((long) major << 22) | ((long) minor << 12) | patch; }

    static String version(long v) { return ((v >> 22) & 0x7F) + "." + ((v >> 12) & 0x3FF) + "." + (v & 0xFFF); }

    static String vendorName(int id) {
        switch (id) {
            case VENDOR_QUALCOMM: return "Qualcomm";
            case VENDOR_ARM: return "ARM";
            case VENDOR_SAMSUNG: return "Samsung";
            case VENDOR_IMG: return "Imagination";
            case VENDOR_NVIDIA: return "NVIDIA";
            case VENDOR_GOOGLE: return "Google";
            case VENDOR_MESA: return "Mesa";
            default: return String.format(Locale.ROOT, "0x%04X", id);
        }
    }

    static boolean isAdreno(Gpu g) {
        return g != null && (g.vendorId == VENDOR_QUALCOMM || g.name.toLowerCase(Locale.ROOT).contains("adreno")
                || g.name.toLowerCase(Locale.ROOT).contains("turnip"));
    }

    /** The Adreno model number ("Adreno (TM) 740" / "Turnip Adreno (TM) 650" -> 740 / 650), or 0 */
    static int adrenoModel(Gpu g) {
        if (!isAdreno(g))
            return 0;
        java.util.regex.Matcher m = Pattern.compile("(\\d{3,4})").matcher(g.name);
        return m.find() ? Integer.parseInt(m.group(1)) : 0;
    }

    static String family(Gpu g) {
        if (g == null)
            return "unknown";
        String n = g.name.toLowerCase(Locale.ROOT);
        if (g.type == 4 || n.contains("swiftshader") || n.contains("llvmpipe"))
            return "software renderer";
        if (isAdreno(g)) {
            int m = adrenoModel(g);
            return m >= 100 ? "Adreno " + (m >= 1000 ? m / 1000 + "xxx" : m / 100 + "xx") : "Adreno";
        }
        if (g.vendorId == VENDOR_ARM || n.contains("mali") || n.contains("immortalis"))
            return "Mali / Immortalis";
        if (g.vendorId == VENDOR_SAMSUNG || n.contains("xclipse"))
            return "Xclipse";
        if (g.vendorId == VENDOR_IMG || n.contains("powervr"))
            return "PowerVR";
        if (g.vendorId == VENDOR_NVIDIA)
            return "NVIDIA Tegra";
        return "other";
    }

    /** The driver's version as its vendor writes it; the driver's own name / info string when it has one */
    static String driverText(Gpu g) {
        String info = g.driverInfo != null && !g.driverInfo.isEmpty() ? g.driverInfo : "";
        String name = g.driverName != null && !g.driverName.isEmpty() ? g.driverName : "";
        String raw;
        if (g.vendorId == VENDOR_NVIDIA)
            raw = ((g.driverVersion >> 22) & 0x3FF) + "." + ((g.driverVersion >> 14) & 0xFF);
        else
            raw = version(g.driverVersion);
        String own = (name + " " + info).trim();
        return own.isEmpty() ? raw : own + " (" + raw + ")";
    }

    /** The probe asked and the answer was no (a probe that did not ask is not a no) */
    private static boolean lacks(Gpu g, String feature) { return Boolean.FALSE.equals(g.features.get(feature)); }

    /** What the game's renderer misses on this GPU (empty: it can use it) */
    static List<String> missing(Gpu g) {
        List<String> m = new ArrayList<>();
        if (g.apiVersion < VK_1_3)
            m.add("Vulkan 1.3");
        if (!g.has(SWAPCHAIN))
            m.add(SWAPCHAIN);
        if (g.apiVersion >= VK_1_3)
            for (String[] f : FEATURES_REQUIRED)
                if (!g.feature(f[0]))
                    m.add(f[0]);
        if (!g.graphicsQueue)
            m.add("a graphics queue");
        if (lacks(g, "depthD32"))
            m.add("a D32F depth buffer");
        return m;
    }

    /** The GPU the renderer would pick (rhi_vulkan.cpp pickDevice: usable first, discrete > integrated > virtual) */
    static Gpu choose(List<Gpu> gpus) {
        Gpu best = null;
        int bestScore = -1;
        for (Gpu g : gpus) {
            int score = g.type == 2 ? 4 : g.type == 1 ? 3 : g.type == 3 ? 2 : g.type == 4 ? 0 : 1;
            if (missing(g).isEmpty())
                score += 10;
            if (score > bestScore) {
                best = g;
                bestScore = score;
            }
        }
        return best;
    }

    static Result evaluate(Probe p) {
        Result r = new Result();
        List<Item> items = r.items;

        boolean arm64 = false;
        for (String abi : p.abis)
            arm64 |= "arm64-v8a".equals(abi);
        if (arm64)
            items.add(new Item(Level.OK, "Processor", "64-bit ARM (arm64-v8a)", null));
        else
            items.add(new Item(Level.FAIL, "Processor", "This app is built for 64-bit ARM phones only; this one reports "
                    + String.join(", ", p.abis) + ".", "Use a phone with a 64-bit ARM processor."));

        // Installs from Android 10 (tools/android_pins.py), Vulkan 1.3 mostly comes with 13: below it the Vulkan checks decide
        boolean old = p.sdk < 33, tooOld = p.sdk < MIN_SDK;
        items.add(new Item(tooOld ? Level.FAIL : old ? Level.INFO : Level.OK, "Android", "Android " + p.release + " (API " + p.sdk + ")"
                + (tooOld ? ": the game needs Android 10 or newer, and Vulkan 1.3 (Android 13 or newer on most phones)."
                : old ? ": older than Android 13, which brought Vulkan 1.3. The game runs only if the Vulkan checks below pass." : ""),
                tooOld ? "Install a system update if your phone has one." : null));

        double gb = p.ramMb / 1024.0;
        if (p.ramMb <= 0)
            items.add(new Item(Level.INFO, "Memory", "unknown", null));
        else if (gb < 3.5)
            items.add(new Item(Level.WARN, "Memory", String.format(Locale.ROOT, "%.1f GB: the game may be closed by Android "
                    + "for lack of memory.", gb), "Close other apps before playing."));
        else
            items.add(new Item(Level.OK, "Memory", String.format(Locale.ROOT, "%.1f GB", gb), null));

        boolean custom = p.customDriver != null;
        if (!p.probeRan) {
            items.add(new Item(Level.WARN, "Graphics driver check",
                    p.probeCrashed ? "The GPU driver crashed or hung while it was being checked: the game may crash the same way."
                            : "The graphics check could not run in this build.",
                    custom ? "Go back to the system driver (Device > GPU driver), or import another custom driver."
                            : "Install a system update; on an Adreno phone a custom GPU driver may help (Device > GPU driver)."));
            finish(p, r);
            return r;
        }
        if (p.probeError != null) {
            items.add(new Item(Level.FAIL, "Vulkan", "Vulkan could not be started: " + p.probeError + ".",
                    custom ? "This custom driver does not work on this phone: go back to the system driver (Device > GPU driver)."
                            : "The game draws with Vulkan 1.3. Install a system update; on an Adreno phone try a custom GPU driver "
                            + "(Device > GPU driver)."));
            finish(p, r);
            return r;
        }

        if (!custom && p.loaderVersion < VK_1_3) // a custom driver's loader may be older: the GPU driver item decides
            items.add(new Item(Level.FAIL, "Vulkan (system)", "This phone's Vulkan is " + version(p.loaderVersion)
                    + "; the game needs Vulkan 1.3.", "Install a system update (Android 13 or newer normally brings Vulkan 1.3)."));
        else if (!custom)
            items.add(new Item(Level.OK, "Vulkan (system)", "Vulkan " + version(p.loaderVersion), null));

        List<String> lackInstance = new ArrayList<>();
        for (String e : INSTANCE_REQUIRED)
            if (!p.instanceExtensions.contains(e))
                lackInstance.add(e);
        if (lackInstance.isEmpty())
            items.add(new Item(Level.OK, "Window support", "VK_KHR_surface, VK_KHR_android_surface", null));
        else
            items.add(new Item(Level.FAIL, "Window support", "Your Vulkan lacks " + String.join(", ", lackInstance)
                    + ": the game can't show its picture.", "Install a system update."));

        Gpu g = choose(p.gpus);
        r.gpu = g;
        if (g == null) {
            items.add(new Item(Level.FAIL, "GPU", "Vulkan lists no GPU.", custom
                    ? "This custom driver does not support your GPU: go back to the system driver (Device > GPU driver)."
                    : "Install a system update; on an Adreno phone try a custom GPU driver (Device > GPU driver)."));
            finish(p, r);
            return r;
        }
        String fam = family(g);
        boolean adreno = isAdreno(g);
        int model = adrenoModel(g);
        items.add(new Item(Level.OK, "GPU", g.name + " (" + vendorName(g.vendorId) + ", " + fam + "), driver "
                + driverText(g), null));

        String upgrade = adreno
                ? (model >= 600 && model < 1000
                ? "Try a custom GPU driver (Mesa Turnip; Device > GPU driver), or install a system update."
                : "Install a system update. Custom drivers (Mesa Turnip) exist for Adreno 6xx and newer; older Adreno GPUs have "
                + "no Vulkan 1.3 driver.")
                : "Install a system update: a newer GPU driver may have it. (Custom drivers exist for Adreno GPUs only.)";

        if (g.apiVersion >= VK_1_3)
            items.add(new Item(Level.OK, "Vulkan 1.3 (GPU driver)", "Vulkan " + version(g.apiVersion), null));
        else
            items.add(new Item(Level.FAIL, "Vulkan 1.3 (GPU driver)", "Your GPU driver offers Vulkan " + version(g.apiVersion)
                    + "; the game needs 1.3 (dynamic rendering, synchronization2).",
                    adreno && model >= 600 && model < 1000 ? upgrade
                    : "This is a limit of this GPU generation, not a setting: a system update will not normally add Vulkan 1.3 to it, "
                    + "so this device can't run the game. (A pending system update is still worth installing, but do not expect "
                    + "it to change this. Custom GPU drivers exist for newer Adreno GPUs only.)"));

        if (g.has(SWAPCHAIN))
            items.add(new Item(Level.OK, SWAPCHAIN, "the picture can be shown", null));
        else
            items.add(new Item(Level.FAIL, SWAPCHAIN, "Your driver lacks " + SWAPCHAIN + ": the game can't show its picture.",
                    upgrade));

        if (g.apiVersion >= VK_1_3) {
            List<String> ok = new ArrayList<>();
            for (String[] f : FEATURES_REQUIRED) {
                if (g.feature(f[0]))
                    ok.add(f[0]);
                else
                    items.add(new Item(Level.FAIL, f[0], "Your driver lacks the feature " + f[0] + " (" + f[1] + ").", upgrade));
            }
            if (ok.size() == FEATURES_REQUIRED.length)
                items.add(new Item(Level.OK, "Required features", String.join(", ", ok), null));
        }
        if (!g.graphicsQueue)
            items.add(new Item(Level.FAIL, "Graphics queue", "The GPU offers no graphics queue.", upgrade));
        if (lacks(g, "depthD32"))
            items.add(new Item(Level.FAIL, "Depth buffer", "Your driver can't draw with a 32-bit float depth buffer (D32F).", upgrade));

        // optional: worked around by the renderer
        if (g.has(PUSH_DESCRIPTOR))
            items.add(new Item(Level.OK, PUSH_DESCRIPTOR, "fast descriptor updates", null));
        else
            items.add(new Item(Level.WARN, PUSH_DESCRIPTOR, "Your driver lacks " + PUSH_DESCRIPTOR + ": the game uses a slower fallback (a descriptor set a draw); one Mali-G52 phone has run the game with it.",
                    adreno ? "Try a custom GPU driver (Mesa Turnip has it; Device > GPU driver), or install a system update."
                            : "Install a system update: a newer GPU driver may have it."));
        if (!g.features.isEmpty() && !g.feature("dualSrcBlend"))
            items.add(new Item(Level.WARN, "dualSrcBlend", "Your driver lacks dual-source blending (as most Arm Mali): the game "
                    + "blends with ordinary factors instead, which differs slightly in stored alpha and has not been tested "
                    + "on a phone yet.", null));
        if (!g.features.isEmpty() && !g.feature("shaderClipDistance"))
            items.add(new Item(Level.WARN, "shaderClipDistance", "Your driver lacks clip distances (as Arm Mali): the game clips pixel by pixel instead (one Mali-G52 phone has run the game this way).", null));
        if (!g.features.isEmpty() && !g.feature("depthClamp"))
            items.add(new Item(Level.WARN, "depthClamp", "Your driver lacks depth clamping: geometry very near or far may be cut "
                    + "off (small differences).", null));
        if (!g.features.isEmpty() && !g.feature("samplerAnisotropy"))
            items.add(new Item(Level.INFO, "samplerAnisotropy", "No anisotropic filtering: the setting has no effect.", null));
        if ("software renderer".equals(fam))
            items.add(new Item(Level.WARN, "Software renderer", g.name + " draws on the processor: the game will be very slow "
                    + "(this is what the Android emulator has).", "Play on a phone with a real GPU driver."));

        finish(p, r);
        return r;
    }

    private static final Pattern EXYNOS_SOC = Pattern.compile("(?i)(?<![a-z0-9])(?:(?:samsung[-_ ]?)?exynos(?:[-_ ]?\\d{1,4})?|s5e99(?:25|45))(?![a-z0-9])");
    private static final Pattern KIRIN_SOC = Pattern.compile("(?i)(?<![a-z0-9])(?:kirin(?:[-_ ]?\\d{3,4}[a-z]?)?|hi36[678]0)(?![a-z0-9])");

    private static String phoneChipFamily(String facts) {
        // Use reported SoC names or hardware aliases, never the phone brand or GPU as a SoC identity.
        if (EXYNOS_SOC.matcher(facts).find()) return "Exynos";
        return KIRIN_SOC.matcher(facts).find() ? "Kirin" : "";
    }

    private static void finish(Probe p, Result r) {
        Gpu g = r.gpu;
        String fam = family(g), chip = phoneChipFamily(p.soc), note = null;
        if (chip.isEmpty()) chip = phoneChipFamily(p.hardware);
        r.unsupportedChip = !chip.isEmpty();
        if (!r.unsupportedChip && fam.startsWith("Adreno")) {
            int m = adrenoModel(g);
            note = m == 840 ? "Adreno 840 (Snapdragon 8 Elite Gen 5): the chip the game is tested on."
                    : m < 600 || m >= 1000 ? fam + ": not expected to work (no Vulkan 1.3 driver for it)." : fam + ": expected to work with a Vulkan "
                    + "1.3 driver (system or Mesa Turnip). Tested on an Adreno 840 only; older and mid-range chips can be slow, show wrong graphics or not start.";
        } else if (r.unsupportedChip || (g != null && !fam.equals("software renderer"))) {
            r.untested = true;
            r.items.add(new Item(Level.WARN, "Chip not tested", "This device reports " + (r.unsupportedChip ? chip : fam)
                    + ". This configuration is untested and may be slow, show wrong graphics or fail to start.", null));
            if (g != null)
                note = fam + (fam.startsWith("Mali") ? ": one Mali-G52 phone has run the game, at about 5 frames per second, and one Mali-G57 tablet "
                        + "(players' reports). " : ". ") + "Custom GPU drivers are for Adreno only.";
        }
        if (note != null)
            r.items.add(new Item(Level.INFO, "GPU family", note, null));
        if (p.customDriver != null)
            r.items.add(new Item(Level.INFO, "GPU driver", "Custom driver in use: " + p.customDriver
                    + ". If the game misbehaves, go back to the system driver.", null));

        Level level = Level.OK;
        int warnings = 0;
        for (Item i : r.items) {
            if (i.level == Level.FAIL)
                level = Level.FAIL;
            else if (i.level == Level.WARN) {
                warnings++;
                if (level != Level.FAIL)
                    level = Level.WARN;
            }
        }
        r.level = level;
        if (level == Level.FAIL)
            r.summary = "Not supported: " + r.firstFailure().title;
        else if (r.untested) r.summary = "Not tested on this chip (" + (r.unsupportedChip ? chip : g.name) + ")";
        else if (level == Level.WARN)
            r.summary = "Should run, " + warnings + (warnings == 1 ? " warning" : " warnings") + (g != null ? " (" + g.name + ")" : "");
        else
            r.summary = "Ready" + (g != null ? ": " + g.name : "");
    }
}
