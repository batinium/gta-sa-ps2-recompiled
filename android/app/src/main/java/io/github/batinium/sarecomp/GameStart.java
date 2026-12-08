// [android] The plain-Java rules of starting the game from the launcher (LauncherBridge): which environment switches the
// launcher may hand to the game's process, and when that process counts as running. No Android classes, so a computer's
// JVM checks them (GameStartCheck, python3 tools/android.py device-check).
package io.github.batinium.sarecomp;

final class GameStart {
    private GameStart() {}

    /** How long a game that was started may take to show up among the processes before it counts as ended */
    static final long STARTING_GRACE_MS = 15000;

    /** The launcher's own switches only (SA_NATIVE_WORLD, SA_HOME...): upper-case names starting SA_ or PS2X_ */
    static boolean envAllowed(String name) {
        return name != null && name.matches("(SA|PS2X)_[A-Z0-9_]+");
    }

    /** Whether the game's process is running, as the launcher's polling sees it */
    static final class Presence {
        private long startedAt;
        private boolean seen;

        /** A start was just asked for: the process takes a moment to appear */
        synchronized void started(long nowMs) {
            startedAt = nowMs;
            seen = false;
        }

        /** `found`: the process is in Android's list now. True while the game runs or is still starting. */
        synchronized boolean running(long nowMs, boolean found) {
            if (found) {
                seen = true;
                return true;
            }
            if (!seen && startedAt != 0 && nowMs - startedAt < STARTING_GRACE_MS)
                return true;
            startedAt = 0;
            seen = false;
            return false;
        }
    }
}
