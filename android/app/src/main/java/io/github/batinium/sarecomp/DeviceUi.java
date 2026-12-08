// [android] The launcher's Device section (docs/ANDROID.md "Device support"): the device check and its report, the custom GPU
// driver, and what the last start left behind (LaunchGuard). The shared launcher's Settings > Device shows the one-line
// verdicts and presses the buttons (LauncherBridge); everything that opens from them is a system dialog made here.
package io.github.batinium.sarecomp;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Intent;
import android.content.SharedPreferences;
import android.net.Uri;
import android.os.Handler;
import android.os.Looper;
import android.text.SpannableStringBuilder;
import android.text.Spanned;
import android.text.style.ForegroundColorSpan;
import android.text.style.StyleSpan;
import android.widget.Toast;

import java.io.File;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;

final class DeviceUi {
    static final int PICK_DRIVER = 3;
    private final Activity a;
    private boolean checking; // the device check is running (DeviceInfo)
    private final List<Runnable> waiting = new ArrayList<>(); // asked while a check was running

    DeviceUi(Activity activity) {
        this.a = activity;
    }

    boolean isChecking() {
        return checking;
    }

    /** Runs the check (the probe in its own process); `then` (may be null) runs when its result is there. Main thread. */
    void runCheck(Runnable then) {
        if (then != null)
            waiting.add(then);
        if (checking)
            return;
        checking = true;
        DeviceInfo.run(a, GpuDrivers.selected(a), (p, r) -> {
            checking = false;
            List<Runnable> run = new ArrayList<>(waiting);
            waiting.clear();
            for (Runnable w : run)
                w.run();
        });
    }

    String checkLine() {
        if (checking)
            return "Checking...";
        DeviceCheck.Result r = DeviceInfo.lastResult;
        return r == null ? "Not checked yet" : r.summary;
    }

    private static int levelColor(DeviceCheck.Level l) {
        return 0xFF000000 | (l == DeviceCheck.Level.FAIL ? Palette.BAD : l == DeviceCheck.Level.WARN ? Palette.GOLD
                : l == DeviceCheck.Level.OK ? Palette.GREEN : Palette.DIM);
    }

    /** The check's items: a coloured mark, the title, what it means and, for a problem, what to do */
    private static CharSequence itemsText(DeviceCheck.Result r) {
        SpannableStringBuilder b = new SpannableStringBuilder();
        for (DeviceCheck.Item i : r.items) {
            int start = b.length();
            b.append(i.level == DeviceCheck.Level.OK ? "● " : i.level == DeviceCheck.Level.WARN ? "▲ "
                    : i.level == DeviceCheck.Level.FAIL ? "✖ " : "ℹ ");
            b.setSpan(new ForegroundColorSpan(levelColor(i.level)), start, b.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
            start = b.length();
            b.append(i.title);
            b.setSpan(new StyleSpan(android.graphics.Typeface.BOLD), start, b.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
            b.append(": ").append(i.detail);
            if (i.fix != null && i.level != DeviceCheck.Level.OK)
                b.append("\n    What to do: ").append(i.fix);
            b.append("\n");
        }
        return b;
    }

    void showCheck() {
        DeviceCheck.Result r = DeviceInfo.lastResult;
        if (r == null) {
            runCheck(this::showCheck);
            return;
        }
        String head = r.level == DeviceCheck.Level.FAIL ? "Not supported" : r.level == DeviceCheck.Level.WARN ? "Should run (warnings)"
                : "Ready";
        boolean safe = LaunchGuard.safeGraphics(DeviceInfo.logsDir(a), BuildConfig.SA_BUILD_TAG);
        CharSequence items = safe ? new SpannableStringBuilder(itemsText(r)).append("\nSafe graphics is on since a start that "
                + "failed: the picture is the same, the game may be slower.") : itemsText(r);
        new AlertDialog.Builder(a, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                .setTitle("Device check: " + head)
                .setMessage(items)
                .setPositiveButton("Share report", (d, w) -> shareReport(null))
                .setNeutralButton("Copy report", (d, w) -> copy(DeviceInfo.report(a, null)))
                .setNegativeButton(safe ? "Safe graphics off" : "Check again", (d, w) -> {
                    if (safe)
                        LaunchGuard.setSafeGraphics(DeviceInfo.logsDir(a), null);
                    runCheck(this::showCheck);
                })
                .show();
    }

    private void copy(String text) {
        ClipboardManager cm = a.getSystemService(ClipboardManager.class);
        if (cm != null)
            cm.setPrimaryClip(ClipData.newPlainText("GTA SA Recompiled device report", text));
        Toast.makeText(a, "Report copied (no personal data in it)", Toast.LENGTH_SHORT).show();
    }

    /** The report through Android's share sheet (after a check, so it has the GPU's facts) */
    private void shareReport(String failure) {
        if (DeviceInfo.lastResult == null) {
            runCheck(() -> shareReport(failure));
            return;
        }
        Intent send = new Intent(Intent.ACTION_SEND).setType("text/plain")
                .putExtra(Intent.EXTRA_SUBJECT, "GTA San Andreas Recompiled: device report")
                .putExtra(Intent.EXTRA_TEXT, DeviceInfo.report(a, failure));
        a.startActivity(Intent.createChooser(send, "Share the device report"));
    }

    // the GPU driver: the system's or a custom one (Adreno only)

    String driverLine() {
        DeviceCheck.Gpu gpu = DeviceInfo.lastResult != null ? DeviceInfo.lastResult.gpu : null;
        if (!BuildConfig.SA_ADRENOTOOLS)
            return "System driver (a build has no custom driver support)";
        if (!GpuDrivers.isAdrenoPhone(gpu))
            return "System driver · custom drivers: Adreno only";
        GpuDrivers.Driver d = GpuDrivers.selected(a);
        int n = GpuDrivers.list(a).size();
        return d != null ? "Custom: " + d.label() : "System driver (default)" + (n > 0 ? " · " + n + " imported" : "");
    }

    void driverMenu() {
        DeviceCheck.Gpu gpu = DeviceInfo.lastResult != null ? DeviceInfo.lastResult.gpu : null;
        if (!GpuDrivers.usable(a, gpu)) {
            String why = !BuildConfig.SA_ADRENOTOOLS
                    ? "This build of the app was made without libadrenotools, so it can only use the system's GPU driver."
                    : "Custom GPU drivers (such as Mesa Turnip) replace Qualcomm's Adreno driver, and only that one. This phone's "
                    + "GPU is " + (gpu != null ? gpu.name + " (" + DeviceCheck.family(gpu) + ")" : "not an Adreno")
                    + ": the game uses the system driver. Device > Device check says what a phone's driver can do; "
                    + "a system update is the way to a newer driver.";
            new AlertDialog.Builder(a, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                    .setTitle("GPU driver").setMessage(why).setPositiveButton("OK", null).show();
            return;
        }
        List<GpuDrivers.Driver> list = GpuDrivers.list(a);
        GpuDrivers.Driver sel = GpuDrivers.selected(a);
        String[] names = new String[list.size() + 1];
        names[0] = "System driver (default)";
        int checked = 0;
        for (int k = 0; k < list.size(); k++) {
            names[k + 1] = list.get(k).label() + (list.get(k).vendor.isEmpty() ? "" : " (" + list.get(k).vendor + ")")
                    + (GpuDrivers.badReason(a, list.get(k).id) != null ? " - failed last time" : "");
            if (sel != null && sel.id.equals(list.get(k).id))
                checked = k + 1;
        }
        AlertDialog.Builder b = new AlertDialog.Builder(a, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                .setTitle("GPU driver")
                .setSingleChoiceItems(names, checked, (d, which) -> {
                    d.dismiss();
                    String bad = which == 0 ? null : GpuDrivers.badReason(a, list.get(which - 1).id);
                    if (bad != null) { // it took the game down before: ask again
                        new AlertDialog.Builder(a, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                                .setTitle("This driver failed last time")
                                .setMessage(names[which] + ": " + bad + ".\n\nUse it again anyway? The launcher goes back to the "
                                        + "system driver by itself if the game fails to start.")
                                .setPositiveButton("Use it", (dd, w) -> chooseDriver(which == 0 ? null : list.get(which - 1).id, names[which]))
                                .setNegativeButton("Keep the system driver", null)
                                .show();
                        return;
                    }
                    chooseDriver(which == 0 ? null : list.get(which - 1).id, names[which]);
                })
                .setNeutralButton("Import .zip", (d, w) -> importDriver())
                .setNegativeButton("Close", null);
        if (!list.isEmpty())
            b.setPositiveButton("Delete...", (d, w) -> deleteDriver(list));
        b.show();
    }

    private void chooseDriver(String id, String shown) {
        GpuDrivers.select(a, id);
        Toast.makeText(a, "GPU driver: " + shown + ". Checking it...", Toast.LENGTH_SHORT).show();
        runCheck(this::showCheck);
    }

    private void importDriver() {
        SharedPreferences p = a.getSharedPreferences("gpu_driver", Activity.MODE_PRIVATE);
        if (p.getBoolean("warned", false)) {
            Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*")
                    .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
            a.startActivityForResult(i, PICK_DRIVER);
            return;
        }
        new AlertDialog.Builder(a, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                .setTitle("Custom GPU driver")
                .setMessage("A driver package (.zip with meta.json and the driver's .so, as made for Android emulators: Mesa "
                        + "Turnip for Adreno 6xx and newer) replaces Qualcomm's driver for a game only. This app ships no "
                        + "driver and downloads none: use a package you got from a source you trust - it runs inside the game. It "
                        + "needs an Adreno 6xx or newer on Android's own GPU driver interface (KGSL), which Qualcomm phones have.\n\n"
                        + "If the game fails to start with it, the launcher goes back to the system driver by itself.")
                .setPositiveButton("Choose .zip", (d, w) -> {
                    p.edit().putBoolean("warned", true).apply();
                    importDriver();
                })
                .setNegativeButton("Cancel", null)
                .show();
    }

    private void deleteDriver(List<GpuDrivers.Driver> list) {
        String[] names = new String[list.size()];
        for (int k = 0; k < list.size(); k++)
            names[k] = list.get(k).label();
        new AlertDialog.Builder(a, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                .setTitle("Delete which driver?")
                .setItems(names, (d, which) -> {
                    GpuDrivers.delete(a, list.get(which).id);
                    Toast.makeText(a, "Deleted " + names[which], Toast.LENGTH_SHORT).show();
                })
                .setNegativeButton("Cancel", null)
                .show();
    }

    // what the last start left (LaunchGuard): the safe mode, the failure's report

    private File shownFailure() {
        return new File(DeviceInfo.logsDir(a), "last_failure.shown.txt");
    }

    void afterGame() {
        afterGame(4);
    }

    // the game's process may still be ending when the launcher is back: look again a few times
    private void afterGame(int tries) {
        if (DeviceInfo.gameRunning(a)) {
            if (tries > 0)
                new Handler(Looper.getMainLooper()).postDelayed(() -> afterGame(tries - 1), 700);
            return;
        }
        File logs = DeviceInfo.logsDir(a);
        String state = LaunchGuard.read(logs);
        boolean crashed = state != null && DeviceInfo.crashedSince(a, LaunchGuard.file(logs).lastModified());
        LaunchGuard.Action action = LaunchGuard.decide(state, false, crashed);
        File failFile = new File(logs, "last_failure.txt"), fallbackFile = new File(logs, "driver_fallback.txt");
        String failure = DeviceInfo.readText(failFile), fallback = DeviceInfo.readText(fallbackFile);
        if (state == null && failure == null && fallback == null)
            return;
        LaunchGuard.clear(logs);
        //noinspection ResultOfMethodCallIgnored
        fallbackFile.delete();
        if (failure != null) {
            //noinspection ResultOfMethodCallIgnored
            shownFailure().delete();
            //noinspection ResultOfMethodCallIgnored
            failFile.renameTo(shownFailure());
        }
        StringBuilder notice = new StringBuilder();
        String customId = LaunchGuard.customId(state);
        if (fallback != null || action == LaunchGuard.Action.REVERT_DRIVER) {
            GpuDrivers.Driver d = GpuDrivers.find(a, customId);
            GpuDrivers.select(a, null);
            GpuDrivers.markBad(a, customId, fallback != null ? "it could not be loaded (" + fallback.trim() + ")"
                    : action == LaunchGuard.Action.REVERT_DRIVER && "failed".equals(state.trim().split(" ", 2)[0])
                    ? "the game reported a graphics failure with it" : "the game stopped before it showed a picture");
            notice.append(fallback != null ? "The custom GPU driver could not be loaded (" + fallback.trim() + "); the system "
                    + "driver was used." : "The game stopped before it showed a picture with the custom GPU driver"
                    + (d != null ? " " + d.label() : "") + ".")
                    .append(" The system driver is selected again (Device > GPU driver to choose another).");
            runCheck(null);
        }
        String why = failure != null ? DeviceReport.parseFailure(failure).get("why") : null;
        if (customId == null && fallback == null && LaunchGuard.safeMayHelp(action, why)) {
            boolean was = LaunchGuard.safeGraphics(logs, BuildConfig.SA_BUILD_TAG);
            LaunchGuard.setSafeGraphics(logs, was ? null : BuildConfig.SA_BUILD_TAG);
            notice.append(was ? "Safe graphics did not help and is off again."
                    : "The next start uses safe graphics (Device > Device check turns it off).");
        }
        if (failure != null) {
            Map<String, String> f = DeviceReport.parseFailure(failure);
            if ("yes".equals(f.get("share"))) {
                if (notice.length() > 0)
                    Toast.makeText(a, notice, Toast.LENGTH_LONG).show();
                shareReport(failure);
                return;
            }
            problemDialog(f.getOrDefault("what", "The game stopped"), f.getOrDefault("why", "") + (notice.length() > 0
                    ? "\n\n" + notice : ""), failure);
        } else if (action == LaunchGuard.Action.REPORT_NO_PICTURE) {
            problemDialog("The game closed before it showed a picture", "It ended without a message (a crash, or Android "
                    + "closed it)." + (notice.length() > 0 ? "\n\n" + notice : ""), "what: the game closed before its first "
                    + "frame\nwhy: no report (a crash, or Android closed it)\n");
        } else if (action == LaunchGuard.Action.REPORT_CRASH) {
            problemDialog("The game crashed", "It stopped while it was running.", "what: the "
                    + "game crashed\nwhy: Android reports a crash of the game's process\n");
        } else if (notice.length() > 0) {
            problemDialog("GPU driver", notice.toString(), null);
        }
    }

    private void problemDialog(String title, String message, String failure) {
        new AlertDialog.Builder(a, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                .setTitle(title)
                .setMessage(message + "\n\nShare report sends the device check, a problem and the log's last lines - no "
                        + "personal data (no serial, IMEI, account or file names).")
                .setPositiveButton("Share report", (d, w) -> shareReport(failure))
                .setNeutralButton("Copy report", (d, w) -> copy(DeviceInfo.report(a, failure)))
                .setNegativeButton("Close", null)
                .show();
    }

    String problemLine() {
        String f = DeviceInfo.readText(shownFailure());
        if (f == null)
            return "None";
        return DeviceReport.parseFailure(f).getOrDefault("what", "a problem") + ": tap to share it";
    }

    void showProblem() {
        String f = DeviceInfo.readText(shownFailure());
        if (f == null) {
            showCheck();
            return;
        }
        Map<String, String> m = DeviceReport.parseFailure(f);
        problemDialog(m.getOrDefault("what", "The last problem"), m.getOrDefault("why", "") + "\n\nLast step: "
                + m.getOrDefault("step", "?") + "\nGPU: " + m.getOrDefault("gpu", "?"), f);
    }

    /** From the activity's onActivityResult; true when it was the driver chooser's */
    boolean onResult(int request, int result, Intent data) {
        if (request != PICK_DRIVER)
            return false;
        if (result == Activity.RESULT_OK && data != null && data.getData() != null)
            onDriverPicked(data.getData());
        return true;
    }

    /** The chosen driver .zip: import it on a worker thread, then offer to use it */
    void onDriverPicked(Uri uri) {
        Toast.makeText(a, "Importing the driver...", Toast.LENGTH_SHORT).show();
        new Thread(() -> {
            String r = GpuDrivers.importZip(a, uri);
            a.runOnUiThread(() -> {
                if (r.startsWith("ok:")) {
                    GpuDrivers.Driver d = GpuDrivers.find(a, r.substring(3));
                    new AlertDialog.Builder(a, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                            .setTitle("Driver imported")
                            .setMessage((d != null ? d.label() + (d.description.isEmpty() ? "" : "\n" + d.description) : "")
                                    + (GpuDrivers.lastWarnings.isEmpty() ? "" : "\n\n" + String.join("\n", GpuDrivers.lastWarnings))
                                    + "\n\nUse it now? The device check runs with it first.")
                            .setPositiveButton("Use it", (dd, w) -> {
                                GpuDrivers.select(a, r.substring(3));
                                runCheck(this::showCheck);
                            })
                            .setNegativeButton("Not now", null)
                            .show();
                } else
                    new AlertDialog.Builder(a, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                            .setTitle("The driver was not imported").setMessage(r).setPositiveButton("OK", null).show();
            });
        }).start();
    }
}
