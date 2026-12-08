// [android] Where the app keeps what the game needs: the game's data (memory card, caches, sa.ini) in the app's private
// folder, and the development copy of the disc pushed with adb. The player's disc is a document they picked in the launcher,
// read in place through a persisted permission (LauncherBridge): nothing is copied, and the launcher's C++ checks it (disc
// image, SLUS_209.46); the game checks the executable's checksum again at start (src/disc/sa_disc_id.h).
package io.github.batinium.sarecomp;

import android.content.Context;

import java.io.File;

final class GameFiles {
    private GameFiles() {}

    /** The memory card, caches and the game's own files: files/userdata */
    static File dataDir(Context c) {
        return new File(c.getFilesDir(), "userdata");
    }

    /** A development copy pushed with adb: Android/data/<app>/files/disc.iso */
    static File pushedDisc(Context c) {
        File dir = c.getExternalFilesDir(null);
        File f = dir != null ? new File(dir, "disc.iso") : null;
        return f != null && f.isFile() ? f : null;
    }
}
