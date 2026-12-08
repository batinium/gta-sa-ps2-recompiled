// [android] UNTESTED (written without a device or an Android build here). "Choose mods folder...": the player picks any folder
// (Downloads, a SAMods folder the file manager and browser downloads reach) with the Storage Access Framework
// (ACTION_OPEN_DOCUMENT_TREE); the grant is kept (takePersistableUriPermission) and the tree URI stored. sync() lists the tree
// and COPIES new archives (.zip .7z .rar) and folders into the game's own inbox, <data>/mods/_install; the shared C++ inbox
// (src/game/sa_mod_install.h: found, announced, "Install all", hash list) takes it from there on real paths. The originals stay
// (an optional "delete after copying" switch, off by default). A thin shim: no mod logic here (docs/PLATFORM_RULES.md).
package io.github.batinium.sarecomp;

import android.app.Activity;
import android.content.ContentResolver;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.database.Cursor;
import android.net.Uri;
import android.provider.DocumentsContract;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Set;

final class ModsFolder {
    static final int PICK_TREE = 41;
    private static final String PREFS = "mods_folder", KEY_TREE = "tree", KEY_SEEN = "seen", KEY_DELETE = "delete";
    private static final int MAX_FILES = 5000;           // one folder copied as a mod
    private static final long MAX_BYTES = 2048L << 20;   // everything one sync copies
    private static boolean syncing;

    private ModsFolder() {}

    static File inbox(Context c) {
        return new File(new File(GameFiles.dataDir(c), "mods"), "_install");
    }

    /**
     * The folder a file manager / USB cable / adb push can reach: Android/data/<app id>/files/mods (the app's external files
     * dir; the game's own data folder is private). Archives and mod folders put there are moved into the inbox by sync().
     */
    static File dropFolder(Context c) {
        File base = c.getExternalFilesDir(null);
        return base != null ? new File(base, "mods") : null;
    }

    /** creates the mods folder, its inbox and the drop folder, so they exist (and show in a file manager) before a first install */
    static void ensureFolders(Context c) {
        //noinspection ResultOfMethodCallIgnored
        inbox(c).mkdirs();
        File drop = dropFolder(c);
        if (drop != null)
            //noinspection ResultOfMethodCallIgnored
            drop.mkdirs();
    }

    /** archives (and folders) waiting in the inbox, for the Mods rows */
    static int waiting(Context c) {
        File[] kids = inbox(c).listFiles();
        int n = 0;
        if (kids != null)
            for (File k : kids)
                if (!k.getName().startsWith("."))
                    n++;
        return n;
    }

    /** moves new archives / folders of the drop folder into the inbox (copy, then delete: another file system) */
    private static void runDrop(Context c) {
        File drop = dropFolder(c);
        File[] kids = drop != null ? drop.listFiles() : null;
        if (kids == null)
            return;
        File inbox = inbox(c);
        //noinspection ResultOfMethodCallIgnored
        inbox.mkdirs();
        for (File k : kids) {
            String n = k.getName();
            String ext = n.toLowerCase(Locale.ROOT);
            boolean archive = ext.endsWith(".zip") || ext.endsWith(".7z") || ext.endsWith(".rar");
            if (n.startsWith(".") || (!k.isDirectory() && !archive))
                continue;
            if (System.currentTimeMillis() - newest(k) < 3000) // still being copied: next time
                continue;
            File target = new File(inbox, n);
            if (target.exists())
                target = new File(inbox, System.currentTimeMillis() + "-" + n);
            File part = new File(inbox, "." + target.getName() + ".part");
            if (copyLocal(k, part, new int[] {0}, new long[] {MAX_BYTES}) && part.renameTo(target))
                deleteAll(k);
            else
                deleteAll(part);
        }
    }

    private static long newest(File f) {
        long t = f.lastModified();
        File[] kids = f.listFiles();
        if (kids != null)
            for (File k : kids)
                t = Math.max(t, newest(k));
        return t;
    }

    private static boolean copyLocal(File from, File to, int[] files, long[] budget) {
        if (from.isDirectory()) {
            if (!to.mkdirs() && !to.isDirectory())
                return false;
            File[] kids = from.listFiles();
            if (kids == null)
                return false;
            for (File k : kids)
                if (++files[0] > MAX_FILES || !copyLocal(k, new File(to, k.getName()), files, budget))
                    return false;
            return true;
        }
        try (InputStream in = new java.io.FileInputStream(from); OutputStream out = new FileOutputStream(to)) {
            byte[] buf = new byte[1 << 16];
            int n;
            while ((n = in.read(buf)) > 0) {
                budget[0] -= n;
                if (budget[0] < 0)
                    return false;
                out.write(buf, 0, n);
            }
            return true;
        } catch (Exception e) {
            return false;
        }
    }

    /** the Mods row's value: the chosen folder's name, or what to do */
    static String describe(Context c) {
        String t = c.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getString(KEY_TREE, null);
        if (t == null)
            return "Not set: pick Downloads or a SAMods folder; its .zip / .7z / .rar are copied in";
        String name = Uri.parse(t).getLastPathSegment();
        return name == null ? "Chosen" : name;
    }

    static boolean deleteAfter(Context c) {
        return c.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getBoolean(KEY_DELETE, false);
    }

    static void setDeleteAfter(Context c, boolean on) {
        c.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putBoolean(KEY_DELETE, on).apply();
    }

    /** opens the system folder chooser; the answer goes to onResult from the activity's onActivityResult */
    static void choose(Activity a) {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION
                | Intent.FLAG_GRANT_WRITE_URI_PERMISSION | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION
                | Intent.FLAG_GRANT_PREFIX_URI_PERMISSION);
        a.startActivityForResult(i, PICK_TREE);
    }

    /** true when the result was the folder chooser's; stores the grant and starts a sync */
    static boolean onResult(Activity a, int request, int result, Intent data) {
        if (request != PICK_TREE)
            return false;
        if (result != Activity.RESULT_OK || data == null || data.getData() == null)
            return true;
        Uri tree = data.getData();
        try {
            a.getContentResolver().takePersistableUriPermission(tree,
                    Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION);
        } catch (SecurityException e) {
            try { // a read-only provider: keep at least read access
                a.getContentResolver().takePersistableUriPermission(tree, Intent.FLAG_GRANT_READ_URI_PERMISSION);
            } catch (SecurityException e2) {
                return true;
            }
        }
        a.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putString(KEY_TREE, tree.toString()).remove(KEY_SEEN).apply();
        sync(a);
        return true;
    }

    /** copies new items of the chosen tree into the inbox on a background thread; safe to call often (launcher / game resume) */
    static void sync(Context c) {
        final Context app = c.getApplicationContext();
        final SharedPreferences p = app.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
        final String t = p.getString(KEY_TREE, null);
        synchronized (ModsFolder.class) {
            if (syncing)
                return;
            syncing = true;
        }
        new Thread(() -> {
            try {
                runDrop(app);
                if (t != null)
                    run(app, p, Uri.parse(t));
            } catch (Exception ignored) {
                // a revoked grant or a missing folder: nothing is copied; choosing the folder again fixes it
            } finally {
                synchronized (ModsFolder.class) {
                    syncing = false;
                }
            }
        }, "mods-folder-sync").start();
    }

    private static final class Doc {
        String id, name, mime;
        long size, modified;

        boolean dir() {
            return DocumentsContract.Document.MIME_TYPE_DIR.equals(mime);
        }
    }

    private static List<Doc> children(ContentResolver cr, Uri tree, String parentId) {
        List<Doc> out = new ArrayList<>();
        Uri kids = DocumentsContract.buildChildDocumentsUriUsingTree(tree, parentId);
        String[] cols = {DocumentsContract.Document.COLUMN_DOCUMENT_ID, DocumentsContract.Document.COLUMN_DISPLAY_NAME,
                DocumentsContract.Document.COLUMN_MIME_TYPE, DocumentsContract.Document.COLUMN_SIZE,
                DocumentsContract.Document.COLUMN_LAST_MODIFIED};
        try (Cursor q = cr.query(kids, cols, null, null, null)) {
            while (q != null && q.moveToNext()) {
                Doc d = new Doc();
                d.id = q.getString(0);
                d.name = q.getString(1);
                d.mime = q.getString(2);
                d.size = q.isNull(3) ? -1 : q.getLong(3);
                d.modified = q.isNull(4) ? 0 : q.getLong(4);
                out.add(d);
            }
        }
        return out;
    }

    private static void run(Context c, SharedPreferences p, Uri tree) {
        ContentResolver cr = c.getContentResolver();
        File inbox = inbox(c);
        inbox.mkdirs();
        Set<String> seen = new HashSet<>(p.getStringSet(KEY_SEEN, new HashSet<>()));
        boolean del = p.getBoolean(KEY_DELETE, false);
        long[] budget = {MAX_BYTES};
        String rootId = DocumentsContract.getTreeDocumentId(tree);
        for (Doc d : children(cr, tree, rootId)) {
            if (d.name == null || d.name.startsWith("."))
                continue;
            String ext = d.name.toLowerCase(Locale.ROOT);
            boolean archive = ext.endsWith(".zip") || ext.endsWith(".7z") || ext.endsWith(".rar");
            if (!d.dir() && !archive)
                continue;
            String key = d.id + "|" + d.size + "|" + d.modified;
            if (seen.contains(key))
                continue;
            File target = new File(inbox, d.name);
            if (target.exists())
                target = new File(inbox, System.currentTimeMillis() + "-" + d.name);
            File part = new File(inbox, "." + target.getName() + ".part"); // dot names are not inbox items until renamed
            boolean ok = d.dir() ? copyDir(cr, tree, d.id, part, new int[] {0}, budget) : copyFile(cr, tree, d.id, part, budget);
            if (!ok || !part.renameTo(target)) {
                deleteAll(part);
                continue;
            }
            seen.add(key);
            p.edit().putStringSet(KEY_SEEN, seen).apply();
            if (del) {
                try {
                    DocumentsContract.deleteDocument(cr, DocumentsContract.buildDocumentUriUsingTree(tree, d.id));
                } catch (Exception ignored) {
                    // a read-only provider: the original stays
                }
            }
        }
    }

    private static boolean copyFile(ContentResolver cr, Uri tree, String id, File to, long[] budget) {
        try (InputStream in = cr.openInputStream(DocumentsContract.buildDocumentUriUsingTree(tree, id));
             OutputStream out = new FileOutputStream(to)) {
            if (in == null)
                return false;
            byte[] buf = new byte[1 << 16];
            int n;
            while ((n = in.read(buf)) > 0) {
                budget[0] -= n;
                if (budget[0] < 0)
                    return false;
                out.write(buf, 0, n);
            }
            return true;
        } catch (Exception e) {
            return false;
        }
    }

    private static boolean copyDir(ContentResolver cr, Uri tree, String id, File to, int[] files, long[] budget) {
        if (!to.mkdirs() && !to.isDirectory())
            return false;
        for (Doc d : children(cr, tree, id)) {
            if (d.name == null || d.name.contains("/") || d.name.equals("..") || ++files[0] > MAX_FILES)
                return false;
            File f = new File(to, d.name);
            if (!(d.dir() ? copyDir(cr, tree, d.id, f, files, budget) : copyFile(cr, tree, d.id, f, budget)))
                return false;
        }
        return true;
    }

    /** a copy of a whole chosen tree for one install (the launcher's "choose its folder"); false when too big or unreadable */
    static boolean copyTreeTo(ContentResolver cr, Uri tree, File to) {
        try {
            return copyDir(cr, tree, DocumentsContract.getTreeDocumentId(tree), to, new int[] {0}, new long[] {MAX_BYTES});
        } catch (RuntimeException e) {
            return false;
        }
    }

    private static void deleteAll(File f) {
        File[] kids = f.listFiles();
        if (kids != null)
            for (File k : kids)
                deleteAll(k);
        f.delete();
    }
}
