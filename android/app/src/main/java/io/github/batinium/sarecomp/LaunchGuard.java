// [android] The safe mode after a start that went wrong (docs/ANDROID.md "Custom GPU driver"). files/logs/launch_state
// holds one line, "<state> <driver>": the launcher writes "starting system" or "starting custom:<id>" before Play; the
// game's native side makes it "shown ..." at its first presented frame and "failed ..." when it reports a failure
// (src/android/device_status.cpp); SAActivity makes a "starting" one "closed ..." when it is closed normally. When the
// launcher comes back and the game's process is gone, what is left there says what happened:
//
//   starting + custom driver  the game died before its first frame (a crash, no report): back to the system driver
//   failed   + custom driver  it reported a failure with that driver: back to the system driver as well
//   starting + system driver  it died before its first frame: offer the report
//   shown + Android says crash  it crashed later (ApplicationExitInfo, Android 11+): offer the report
//   anything else             nothing to do
//
// Safe graphics: after a start that ended without a picture or with the GPU lost on the system driver, the next starts
// get the renderer's conservative switches (SAFE_ENV; files/logs/safe_graphics holds the app build they were turned on
// for, so an update tries the normal ones again). A failure with them on turns them off again: they did not help.
//
// Plain Java (java.io only): DeviceCheckTest runs it on the computer's JVM.
package io.github.batinium.sarecomp;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;

final class LaunchGuard {
    private LaunchGuard() {}

    enum Action { NONE, REVERT_DRIVER, REPORT_NO_PICTURE, REPORT_CRASH }

    static final String STATE_FILE = "launch_state";

    /** "system" or "custom:<id>" */
    static String driverTag(String customId) {
        return customId == null ? "system" : "custom:" + customId;
    }

    /** The custom driver's id of a state line, or null (the system driver) */
    static String customId(String stateLine) {
        if (stateLine == null)
            return null;
        String[] parts = stateLine.trim().split(" ", 2);
        return parts.length == 2 && parts[1].startsWith("custom:") ? parts[1].substring(7) : null;
    }

    static Action decide(String stateLine, boolean gameRunning) {
        return decide(stateLine, gameRunning, false);
    }

    /** `crashed`: Android says the game's process crashed (or hung) since the state was written */
    static Action decide(String stateLine, boolean gameRunning, boolean crashed) {
        if (gameRunning || stateLine == null || stateLine.trim().isEmpty())
            return Action.NONE;
        String state = stateLine.trim().split(" ", 2)[0];
        boolean custom = customId(stateLine) != null;
        if (state.equals("starting"))
            return custom ? Action.REVERT_DRIVER : Action.REPORT_NO_PICTURE;
        if (state.equals("failed") && custom)
            return Action.REVERT_DRIVER;
        if (state.equals("shown") && crashed)
            return Action.REPORT_CRASH;
        return Action.NONE;
    }

    // ---- the file (files/logs/launch_state) -------------------------------------------------------------------------

    static File file(File logsDir) {
        return new File(logsDir, STATE_FILE);
    }

    static String read(File logsDir) {
        try {
            return new String(Files.readAllBytes(file(logsDir).toPath()), StandardCharsets.UTF_8).trim();
        } catch (IOException e) {
            return null;
        }
    }

    static void write(File logsDir, String state, String customId) {
        logsDir.mkdirs();
        try (FileOutputStream out = new FileOutputStream(file(logsDir))) {
            out.write((state + " " + driverTag(customId) + "\n").getBytes(StandardCharsets.UTF_8));
        } catch (IOException ignored) {
        }
    }

    /** A start that is "starting" or "shown" becomes "closed": the game was closed normally, so nothing is a crash */
    static void closedNormally(File logsDir) {
        String line = read(logsDir);
        if (line != null && (line.startsWith("starting ") || line.startsWith("shown ")))
            write(logsDir, "closed", customId(line));
    }

    // ---- safe graphics ------------------------------------------------------------------------------------------------

    /** The conservative switches (name, value pairs): whole barriers and copies, one general shader, no early submit or cache */
    static final String[] SAFE_ENV = {"PS2X_RHI_FULL_BARRIERS", "1", "PS2X_RHI_FULL_COPY", "1", "PS2X_HW_SPECIALISE", "0",
            "SA_VK_EARLY_SUBMIT", "0", "SA_VK_PIPELINE_CACHE", "0"};

    private static File safeFile(File logsDir) {
        return new File(logsDir, "safe_graphics");
    }

    static boolean safeGraphics(File logsDir, String build) {
        try {
            return new String(Files.readAllBytes(safeFile(logsDir).toPath()), StandardCharsets.UTF_8).trim().equals(build);
        } catch (IOException e) {
            return false;
        }
    }

    /** On for this build of the app, or off (null) */
    static void setSafeGraphics(File logsDir, String build) {
        if (build == null) {
            //noinspection ResultOfMethodCallIgnored
            safeFile(logsDir).delete();
            return;
        }
        logsDir.mkdirs();
        try (FileOutputStream out = new FileOutputStream(safeFile(logsDir))) {
            out.write((build + "\n").getBytes(StandardCharsets.UTF_8));
        } catch (IOException ignored) {
        }
    }

    /** A start on the system driver that safe graphics may help with: no picture and no reason, or the GPU lost */
    static boolean safeMayHelp(Action action, String failureWhy) {
        return action == Action.REPORT_NO_PICTURE || (failureWhy != null && failureWhy.contains("VK_ERROR_DEVICE_LOST"));
    }

    /** After the launcher has acted on it */
    static void clear(File logsDir) {
        //noinspection ResultOfMethodCallIgnored
        file(logsDir).delete();
    }
}
