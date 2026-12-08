// [android] A plain-JVM check of GameStart (no Android, no JUnit): python3 tools/android.py device-check.
package io.github.batinium.sarecomp;

public final class GameStartCheck {
    private static int failures, checks;

    private static void check(boolean ok, String what) {
        checks++;
        if (!ok) {
            failures++;
            System.out.println("FAIL " + what);
        }
    }

    public static void main(String[] args) {
        check(GameStart.envAllowed("SA_NATIVE_WORLD") && GameStart.envAllowed("PS2X_HIDDEN") && GameStart.envAllowed("SA_HOME"), "the launcher's switches");
        check(!GameStart.envAllowed("LD_PRELOAD") && !GameStart.envAllowed("PATH") && !GameStart.envAllowed("sa_lower") && !GameStart.envAllowed("SA_"),
                "other names are refused");
        check(!GameStart.envAllowed(null) && !GameStart.envAllowed("SA_X Y") && !GameStart.envAllowed("SA_X=1"), "junk names are refused");

        GameStart.Presence p = new GameStart.Presence();
        check(!p.running(1000, false), "nothing started: not running");
        p.started(1000);
        check(p.running(2000, false), "just started, not in the list yet: still starting");
        check(p.running(3000, true), "found: running");
        check(!p.running(4000, false), "found once, gone now: ended (no grace after it was seen)");
        p.started(10000);
        check(!p.running(10000 + GameStart.STARTING_GRACE_MS + 1, false), "never showed up: ended after the grace");
        p.started(20000);
        check(p.running(20000 + GameStart.STARTING_GRACE_MS - 1, false), "inside the grace");
        System.out.println("GameStartCheck: " + (checks - failures) + " passed, " + failures + " failed");
        System.exit(failures == 0 ? 0 : 1);
    }
}
