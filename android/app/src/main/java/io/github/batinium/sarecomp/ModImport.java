// [android] The plain-Java half of picking a mod in the launcher (LauncherBridge.stage): copying a picked document into the
// app's cache with a size cap, and a name that is safe to show and to use for the copy. No Android classes, so it is checked
// on a computer's JVM (ModImportCheck, python3 tools/android.py mods-check). What is safe to install, where it goes and the
// mod list are decided by the shared C++ installer (src/game/sa_mod_install.h, the launcher's Mods page), not here.
package io.github.batinium.sarecomp;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;

final class ModImport {
    private ModImport() {}

    /** The biggest document copied for an install: the installer's own limit for everything a mod unpacks to */
    static final long MAX_BYTES = 2048L << 20;

    /** Copies `in` to `out`, at most `cap` bytes. null when done, else why not (the partial copy is deleted). */
    static String copyCapped(InputStream in, File out, long cap) {
        long total = 0;
        byte[] buf = new byte[1 << 16];
        try (OutputStream os = new FileOutputStream(out)) {
            for (int n; (n = in.read(buf)) > 0; ) {
                total += n;
                if (total > cap) {
                    os.close();
                    //noinspection ResultOfMethodCallIgnored
                    out.delete();
                    return "the file is larger than " + (cap >> 20) + " MB";
                }
                os.write(buf, 0, n);
            }
        } catch (IOException e) {
            //noinspection ResultOfMethodCallIgnored
            out.delete();
            return "could not copy the file (" + e.getMessage() + ")";
        }
        return null;
    }

    /** A picked document's name, safe to show and to pass on (no folders, not empty) */
    static String displayName(String name, int index) {
        if (name == null || name.trim().isEmpty())
            return "mod-" + index;
        String n = name.replace('\\', '/');
        n = n.substring(n.lastIndexOf('/') + 1).trim();
        return n.isEmpty() || n.equals(".") || n.equals("..") ? "mod-" + index : n;
    }
}
