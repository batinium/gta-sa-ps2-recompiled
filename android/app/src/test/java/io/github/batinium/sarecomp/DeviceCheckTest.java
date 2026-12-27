// [android] A plain-JVM check of the launcher's Device check verdicts (DeviceCheck) and the start's safe mode
// (LaunchGuard), no Android or JUnit:
//
//   python3 tools/android.py device-check
//
// Fake phones: an Adreno 7xx with a full Vulkan 1.3 driver is green; a Mali without VK_KHR_push_descriptor is yellow
// (the renderer's fallback) with the extension named and a fix; Vulkan 1.1 drivers, a missing required feature, no
// Vulkan library, a non-ARM processor are red and block Play; a probe that crashed is yellow; the report holds no
// file names or e-mail addresses; a custom driver that died before the first frame is reverted.
package io.github.batinium.sarecomp;

import java.io.File;
import java.nio.file.Files;

public final class DeviceCheckTest {
    private static int failures, checks;

    private static void check(boolean ok, String what) {
        checks++;
        if (!ok && failures++ < 40)
            System.out.println("FAIL " + what);
    }

    private static DeviceCheck.Probe phone(String gpu, int vendor, int major, int minor, String... extensions) {
        DeviceCheck.Probe p = new DeviceCheck.Probe();
        p.sdk = 34;
        p.release = "14";
        p.manufacturer = "Maker";
        p.model = "Phone";
        p.abis = new String[] {"arm64-v8a"};
        p.ramMb = 8192;
        p.appVersion = "test";
        p.probeRan = true;
        p.loaderVersion = DeviceCheck.makeVersion(1, 3, 0);
        p.instanceExtensions.add("VK_KHR_surface");
        p.instanceExtensions.add("VK_KHR_android_surface");
        p.customDriverSupport = true;
        DeviceCheck.Gpu g = new DeviceCheck.Gpu();
        g.name = gpu;
        g.vendorId = vendor;
        g.apiVersion = DeviceCheck.makeVersion(major, minor, 250);
        g.driverVersion = DeviceCheck.makeVersion(512, 744, 0);
        g.driverName = "driver";
        g.driverInfo = "v1";
        for (String e : extensions)
            g.extensions.add(e);
        for (String[] f : DeviceCheck.FEATURES_REQUIRED)
            g.features.put(f[0], major > 1 || minor >= 3);
        g.features.put("depthClamp", true);
        g.features.put("shaderClipDistance", true);
        g.features.put("dualSrcBlend", true);
        g.features.put("samplerAnisotropy", true);
        p.gpus.add(g);
        return p;
    }

    private static DeviceCheck.Item item(DeviceCheck.Result r, String title) {
        for (DeviceCheck.Item i : r.items)
            if (i.title.equals(title))
                return i;
        return null;
    }

    private static String all(DeviceCheck.Result r) {
        StringBuilder b = new StringBuilder();
        for (DeviceCheck.Item i : r.items)
            b.append(i.level).append(' ').append(i.title).append(": ").append(i.detail).append(" | ").append(i.fix).append('\n');
        return b.toString();
    }

    public static void main(String[] args) throws Exception {
        final String push = DeviceCheck.PUSH_DESCRIPTOR, swap = DeviceCheck.SWAPCHAIN;

        // Adreno 740, Vulkan 1.3 with everything: green, nothing blocks
        DeviceCheck.Result r = DeviceCheck.evaluate(phone("Adreno (TM) 740", DeviceCheck.VENDOR_QUALCOMM, 1, 3, swap, push));
        check(r.level == DeviceCheck.Level.OK, "Adreno 740: green, got " + r.level + "\n" + all(r));
        check(!r.blocksPlay(), "Adreno 740: plays");
        check(r.summary.startsWith("Ready"), "Adreno 740: summary " + r.summary);
        check("Adreno 7xx".equals(DeviceCheck.family(r.gpu)), "Adreno 740: family " + DeviceCheck.family(r.gpu));
        check(all(r).contains("Tested on an Adreno 840 only") && !r.untested, "Adreno 740: honest note");
        r = DeviceCheck.evaluate(phone("Adreno (TM) 840", DeviceCheck.VENDOR_QUALCOMM, 1, 3, swap, push));
        check(r.summary.startsWith("Ready") && all(r).contains("the chip the game is tested on"), "Adreno 840: the tested chip\n" + all(r));

        // every other family: yellow with everything there, never "Ready", Play allowed
        for (String[] g : new String[][] {{"Mali-G720-Immortalis MC12", "" + DeviceCheck.VENDOR_ARM}, {"Xclipse 940", "" + DeviceCheck.VENDOR_SAMSUNG},
                {"PowerVR DXT-48-1536", "" + DeviceCheck.VENDOR_IMG}}) {
            r = DeviceCheck.evaluate(phone(g[0], Integer.parseInt(g[1]), 1, 3, swap, push));
            check(r.untested && r.level == DeviceCheck.Level.WARN && !r.blocksPlay() && item(r, "Chip not tested") != null
                    && r.summary.startsWith("Not tested on this chip"), g[0] + ": yellow, not tested\n" + r.summary + "\n" + all(r));
        }

        // Explicit SoC identity is independent of Vulkan GPU naming and never blocks Play.
        DeviceCheck.Probe known = phone("Graphics Adapter", 0, 1, 3, swap, push);
        known.soc = "Samsung Exynos 2400";
        r = DeviceCheck.evaluate(known);
        check(r.unsupportedChip && r.untested && r.level == DeviceCheck.Level.WARN && !r.blocksPlay()
                && r.summary.contains("Exynos") && item(r, "Chip not tested") != null, "Exynos with an unknown GPU: warning");
        known.soc = "Samsung s5e9945";
        check(DeviceCheck.evaluate(known).unsupportedChip, "An exact Exynos model alias is recognized");
        known.soc = "HiSilicon Kirin 9000S";
        known.hardware = "samsungexynos9810";
        known.probeRan = false;
        known.gpus.clear();
        r = DeviceCheck.evaluate(known);
        check(r.unsupportedChip && r.untested && r.level == DeviceCheck.Level.WARN && !r.blocksPlay()
                && r.summary.contains("Kirin"), "Reported Kirin SoC wins over hardware alias even without a GPU probe");

        known = phone("Adreno (TM) 740", DeviceCheck.VENDOR_QUALCOMM, 1, 3, swap, push);
        known.sdk = 30;
        known.hardware = "hi3670";
        r = DeviceCheck.evaluate(known);
        check(r.unsupportedChip && r.untested && !r.blocksPlay() && r.summary.contains("Kirin"),
                "Older Android hardware alias wins over an Adreno-looking probe name");
        known.hardware = "samsungexynos9810";
        known.gpus.get(0).features.put("shaderDemoteToHelperInvocation", false);
        r = DeviceCheck.evaluate(known);
        check(r.unsupportedChip && r.blocksPlay() && r.firstFailure().title.equals("shaderDemoteToHelperInvocation"),
                "Known Exynos preserves the actual Vulkan failure and repair advice");

        known = phone("Adreno (TM) 740", DeviceCheck.VENDOR_QUALCOMM, 1, 3, swap, push);
        known.manufacturer = "Samsung";
        known.hardware = "notexynos9810";
        known.soc = "Qualcomm SM8550";
        r = DeviceCheck.evaluate(known);
        check(!r.unsupportedChip && !r.untested && r.level == DeviceCheck.Level.OK,
                "Vendor and embedded words do not misidentify a Snapdragon phone");
        known = phone("Mali-G78", DeviceCheck.VENDOR_ARM, 1, 3, swap, push);
        known.manufacturer = "HUAWEI";
        r = DeviceCheck.evaluate(known);
        check(!r.unsupportedChip && r.untested && !r.blocksPlay() && !r.summary.contains("Kirin"),
                "Generic Mali remains a GPU fallback, not a Kirin classification");

        // Mali without push descriptors: yellow (the fallback), the extension named, a fix, Play allowed
        r = DeviceCheck.evaluate(phone("Mali-G78", DeviceCheck.VENDOR_ARM, 1, 3, swap));
        DeviceCheck.Item pd = item(r, push);
        check(r.level == DeviceCheck.Level.WARN, "Mali no push: yellow, got " + r.level + "\n" + all(r));
        check(pd != null && pd.level == DeviceCheck.Level.WARN && pd.detail.contains(push) && pd.fix != null,
                "Mali no push: the item names " + push + " and a fix");
        check(pd != null && pd.fix != null && pd.fix.contains("system update") && !pd.fix.contains("Turnip"),
                "Mali no push: no custom driver advice for a Mali");
        check(!r.blocksPlay(), "Mali no push: plays");
        check(all(r).contains("Custom GPU drivers are for Adreno only"), "Mali: Adreno-only note");
        check(all(r).contains("one Mali-G52 phone has run the game, at about 5 frames per second")
                        && !all(r).contains("not yet tested on a real phone"),
                "Mali: the note says one G52 ran it, not 'untested'\n" + all(r));
        check(pd != null && pd.detail.contains("one Mali-G52 phone has run the game with it") && !pd.detail.contains("not been tested"),
                "Mali no push: the fallback has run once");

        // Adreno without push descriptors: the custom driver is suggested
        r = DeviceCheck.evaluate(phone("Adreno (TM) 650", DeviceCheck.VENDOR_QUALCOMM, 1, 3, swap));
        pd = item(r, push);
        check(pd != null && pd.fix.contains("custom GPU driver"), "Adreno 650 no push: suggests a custom driver");

        // Vulkan 1.1 drivers: red, blocked, Vulkan 1.3 named
        r = DeviceCheck.evaluate(phone("Mali-G52", DeviceCheck.VENDOR_ARM, 1, 1, swap, push));
        check(r.level == DeviceCheck.Level.FAIL && r.blocksPlay(), "Vulkan 1.1 Mali: red and blocked\n" + all(r));
        check(r.firstFailure() != null && r.firstFailure().detail.contains("1.3"), "Vulkan 1.1: says 1.3 is needed");
        check(r.summary.startsWith("Not supported"), "Vulkan 1.1: summary " + r.summary);
        r = DeviceCheck.evaluate(phone("Adreno (TM) 618", DeviceCheck.VENDOR_QUALCOMM, 1, 1, swap, push));
        check(r.blocksPlay() && r.firstFailure().fix.contains("custom GPU driver"), "Vulkan 1.1 Adreno 618: custom driver fix");
        r = DeviceCheck.evaluate(phone("Adreno (TM) 530", DeviceCheck.VENDOR_QUALCOMM, 1, 1, swap, push));
        check(r.blocksPlay() && !r.firstFailure().fix.startsWith("Try a custom"), "Adreno 530: no false hope from custom drivers");

        // a missing required feature: red, named
        DeviceCheck.Probe p = phone("PowerVR B-Series", DeviceCheck.VENDOR_IMG, 1, 3, swap, push);
        p.gpus.get(0).features.put("shaderDemoteToHelperInvocation", false);
        r = DeviceCheck.evaluate(p);
        check(r.blocksPlay() && item(r, "shaderDemoteToHelperInvocation") != null
                && item(r, "shaderDemoteToHelperInvocation").level == DeviceCheck.Level.FAIL,
                "PowerVR without demote: red, the feature named\n" + all(r));

        // no D32F depth buffer: red; a probe that did not ask is not a no
        p = phone("PowerVR B-Series", DeviceCheck.VENDOR_IMG, 1, 3, swap, push);
        p.gpus.get(0).features.put("depthD32", false);
        r = DeviceCheck.evaluate(p);
        check(r.blocksPlay() && item(r, "Depth buffer") != null, "no D32F: red\n" + all(r));

        // Mali without clip distances or dual-source blend: yellow, the fallbacks
        p = phone("Mali-G720", DeviceCheck.VENDOR_ARM, 1, 3, swap, push);
        p.gpus.get(0).features.put("shaderClipDistance", false);
        r = DeviceCheck.evaluate(p);
        check(r.level == DeviceCheck.Level.WARN && !r.blocksPlay() && item(r, "shaderClipDistance") != null,
                "Mali without clip distances: yellow\n" + all(r));
        p.gpus.get(0).features.put("dualSrcBlend", false);
        r = DeviceCheck.evaluate(p);
        check(r.level == DeviceCheck.Level.WARN && !r.blocksPlay() && item(r, "dualSrcBlend") != null,
                "Mali without dualSrcBlend: yellow\n" + all(r));

        // no swapchain: red
        r = DeviceCheck.evaluate(phone("Xclipse 940", DeviceCheck.VENDOR_SAMSUNG, 1, 3, push));
        check(r.blocksPlay() && item(r, swap) != null, "no swapchain: red");

        // depth clamp missing: yellow only
        p = phone("Mali-G710", DeviceCheck.VENDOR_ARM, 1, 3, swap, push);
        p.gpus.get(0).features.put("depthClamp", false);
        r = DeviceCheck.evaluate(p);
        check(r.level == DeviceCheck.Level.WARN && !r.blocksPlay(), "no depth clamp: yellow");

        // no Vulkan library at all: red
        p = phone("x", 0, 1, 3);
        p.gpus.clear();
        p.probeError = "no Vulkan library (libvulkan.so) on this phone";
        r = DeviceCheck.evaluate(p);
        check(r.blocksPlay() && r.firstFailure().detail.contains("libvulkan"), "no Vulkan: red with the reason");

        // the loader older than 1.3: red
        p = phone("Adreno (TM) 740", DeviceCheck.VENDOR_QUALCOMM, 1, 3, swap, push);
        p.loaderVersion = DeviceCheck.makeVersion(1, 1, 0);
        check(DeviceCheck.evaluate(p).blocksPlay(), "Vulkan loader 1.1: red");

        // a custom driver: the loader may be 1.1 (Android 11) while the driver is 1.3; the driver decides
        p = phone("Adreno (TM) 740", DeviceCheck.VENDOR_QUALCOMM, 1, 3, swap, push);
        p.loaderVersion = DeviceCheck.makeVersion(1, 1, 0);
        p.customDriver = "Mesa Turnip 26.0.0 (1.3.335)";
        r = DeviceCheck.evaluate(p);
        check(!r.blocksPlay() && item(r, "Vulkan 1.3 (GPU driver)") != null
                && item(r, "Vulkan 1.3 (GPU driver)").level == DeviceCheck.Level.OK
                && item(r, "Vulkan (system)") == null,
                "custom driver on a Vulkan 1.1 loader: judged by the driver\n" + all(r));
        // a custom driver that is still 1.1 itself: red, through the GPU driver line
        p = phone("Adreno (TM) 740", DeviceCheck.VENDOR_QUALCOMM, 1, 1, swap, push);
        p.loaderVersion = DeviceCheck.makeVersion(1, 1, 0);
        p.customDriver = "old driver";
        check(DeviceCheck.evaluate(p).blocksPlay(), "custom driver with Vulkan 1.1: red");

        // not 64-bit ARM: red
        p = phone("Adreno (TM) 740", DeviceCheck.VENDOR_QUALCOMM, 1, 3, swap, push);
        p.abis = new String[] {"x86_64"};
        check(DeviceCheck.evaluate(p).blocksPlay(), "x86_64: red");

        // Older Android versions: the app installs from API 29, and the device check refuses cleanly instead of crashing
        p = phone("Mali-G710", DeviceCheck.VENDOR_ARM, 1, 1, swap);
        p.sdk = 31;
        p.release = "12";
        p.loaderVersion = DeviceCheck.makeVersion(1, 1, 0);
        r = DeviceCheck.evaluate(p);
        check(r.blocksPlay() && r.firstFailure() != null && r.firstFailure().detail.contains("1.3"),
                "Android 12 with a Vulkan 1.1 loader: refused, says Vulkan 1.3\n" + all(r));
        check(item(r, "Android") != null && item(r, "Android").level == DeviceCheck.Level.INFO, "Android 12: noted, not the reason");
        p = phone("Adreno (TM) 740", DeviceCheck.VENDOR_QUALCOMM, 1, 3, swap, push);
        p.sdk = 30;
        p.release = "11";
        r = DeviceCheck.evaluate(p);
        check(!r.blocksPlay(), "Android 11 with a full Vulkan 1.3 driver: not refused for its Android version\n" + all(r));
        p.sdk = 28;
        p.release = "9";
        r = DeviceCheck.evaluate(p);
        check(r.blocksPlay() && item(r, "Android") != null && item(r, "Android").level == DeviceCheck.Level.FAIL
                && item(r, "Android").detail.contains("Android 10"), "Android 9: refused, below the app's minimum");

        // the probe crashed: yellow, not blocked; with a custom driver the fix says to go back
        p = phone("x", 0, 1, 3);
        p.gpus.clear();
        p.probeRan = false;
        p.probeCrashed = true;
        p.customDriver = "Turnip 24.3";
        r = DeviceCheck.evaluate(p);
        check(r.level == DeviceCheck.Level.WARN && !r.blocksPlay(), "probe crashed: yellow, plays\n" + all(r));
        check(all(r).contains("system driver"), "probe crashed with a custom driver: go back to the system driver");

        // little memory: yellow
        p = phone("Adreno (TM) 740", DeviceCheck.VENDOR_QUALCOMM, 1, 3, swap, push);
        p.ramMb = 3000;
        check(DeviceCheck.evaluate(p).level == DeviceCheck.Level.WARN, "3 GB: yellow");

        // SwiftShader (the emulator): software renderer, yellow (it plays, very slowly)
        p = phone("SwiftShader Device (Subzero)", DeviceCheck.VENDOR_GOOGLE, 1, 3, swap);
        p.gpus.get(0).type = 4;
        r = DeviceCheck.evaluate(p);
        check(r.level == DeviceCheck.Level.WARN && item(r, "Software renderer") != null, "SwiftShader: yellow, software");

        // two GPUs: the usable one is chosen
        p = phone("Old", DeviceCheck.VENDOR_ARM, 1, 1, swap, push);
        DeviceCheck.Probe q = phone("Adreno (TM) 750", DeviceCheck.VENDOR_QUALCOMM, 1, 3, swap, push);
        p.gpus.add(q.gpus.get(0));
        r = DeviceCheck.evaluate(p);
        check(r.gpu != null && r.gpu.name.contains("750") && !r.blocksPlay(), "two GPUs: the usable one");

        // versions
        check("1.3.250".equals(DeviceCheck.version(DeviceCheck.makeVersion(1, 3, 250))), "version text");

        // the report: no personal data from the log, the verdict and the GPU in it
        p = phone("Adreno (TM) 740", DeviceCheck.VENDOR_QUALCOMM, 1, 3, swap);
        r = DeviceCheck.evaluate(p);
        String log = "[android] game start, 1 argument(s): /proc/self/fd/57\n"
                + "[x] disc /storage/emulated/0/Download/my games/sa.iso\n"
                + "[x] content://com.android.providers.downloads.documents/document/42\n"
                + "[x] files at /data/user/0/io.github.batinium.sarecomp/files/pack\n"
                + "[x] mail someone@example.com\n";
        String rep = DeviceReport.report("GTA San Andreas Recompiled", p, r, "what: The graphics could not start\nwhy: vkCreateDevice failed", log);
        check(rep.contains("Adreno (TM) 740") && rep.contains(push) && rep.contains("Verdict: WARN"), "report: GPU and verdict");
        check(!rep.contains("Download") && !rep.contains("my games") && !rep.contains("document/42")
                && !rep.contains("someone@") && !rep.contains("io.github.batinium.sarecomp/files"), "report: scrubbed\n" + rep);
        check(rep.contains("vkCreateDevice failed"), "report: the failure");
        check(DeviceReport.parseFailure("what: A\nwhy: B: c\nshare: yes\n").get("why").equals("B: c"), "failure parse");

        // the safe mode
        check(LaunchGuard.decide("starting custom:turnip-24", false) == LaunchGuard.Action.REVERT_DRIVER,
                "custom driver, died before a frame: revert");
        check(LaunchGuard.decide("failed custom:turnip-24", false) == LaunchGuard.Action.REVERT_DRIVER,
                "custom driver, reported failure: revert");
        check(LaunchGuard.decide("starting custom:turnip-24", true) == LaunchGuard.Action.NONE, "game still running: wait");
        check(LaunchGuard.decide("shown custom:turnip-24", false) == LaunchGuard.Action.NONE, "custom driver showed frames: keep");
        check(LaunchGuard.decide("starting system", false) == LaunchGuard.Action.REPORT_NO_PICTURE, "system: report");
        check(LaunchGuard.decide("closed custom:x", false) == LaunchGuard.Action.NONE, "closed normally: nothing");
        check(LaunchGuard.decide(null, false) == LaunchGuard.Action.NONE, "no state: nothing");
        check("turnip-24".equals(LaunchGuard.customId("shown custom:turnip-24")), "custom id");
        File dir = Files.createTempDirectory("launchguard").toFile();
        LaunchGuard.write(dir, "starting", "abc");
        check("starting custom:abc".equals(LaunchGuard.read(dir)), "state file written");
        LaunchGuard.closedNormally(dir);
        check("closed custom:abc".equals(LaunchGuard.read(dir)), "closed normally");
        LaunchGuard.write(dir, "shown", null);
        LaunchGuard.closedNormally(dir);
        check("closed system".equals(LaunchGuard.read(dir)), "closed after frames: not a crash");
        LaunchGuard.clear(dir);
        check(LaunchGuard.read(dir) == null, "cleared");

        // a crash after the first frame, and safe graphics
        check(LaunchGuard.decide("shown system", false, true) == LaunchGuard.Action.REPORT_CRASH, "crash after frames: report");
        check(LaunchGuard.decide("closed system", false, true) == LaunchGuard.Action.NONE, "closed, then a crash on the way out: nothing");
        check(LaunchGuard.safeMayHelp(LaunchGuard.Action.REPORT_NO_PICTURE, null), "no picture: safe graphics");
        check(LaunchGuard.safeMayHelp(LaunchGuard.Action.NONE, "vkQueueSubmit returned VK_ERROR_DEVICE_LOST"), "device lost: safe graphics");
        check(!LaunchGuard.safeMayHelp(LaunchGuard.Action.NONE, "the pack is for another version"), "a bad pack: not graphics");
        check(!LaunchGuard.safeGraphics(dir, "b1"), "safe graphics off by default");
        LaunchGuard.setSafeGraphics(dir, "b1");
        check(LaunchGuard.safeGraphics(dir, "b1") && !LaunchGuard.safeGraphics(dir, "b2"), "safe graphics for this build only");
        LaunchGuard.setSafeGraphics(dir, null);
        check(!LaunchGuard.safeGraphics(dir, "b1"), "safe graphics off");
        for (int k = 0; k < LaunchGuard.SAFE_ENV.length; k += 2)
            check(LaunchGuard.SAFE_ENV[k].matches("(SA|PS2X)_[A-Z0-9_]+"), "safe switch passes Play's filter");
        dir.delete();

        System.out.println(failures == 0 ? "device-check: " + checks + " checks passed"
                : "device-check: " + failures + " of " + checks + " checks FAILED");
        System.exit(failures == 0 ? 0 : 1);
    }
}
