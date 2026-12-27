// [android] The copy of a mod chosen in the launcher (LauncherBridge.onResult): a document has no path, and the installers want names
// and folders, so it is copied into the app's cache first. Progress with Cancel, and the reason when it could not be done. The
// installer deletes the copy once it is installed (launcher/model/mods_native.cpp); choosing another one does too.
package io.github.batinium.sarecomp;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ContentResolver;
import android.database.Cursor;
import android.net.Uri;
import android.os.Handler;
import android.os.Looper;
import android.provider.DocumentsContract;
import android.provider.OpenableColumns;
import android.util.Log;
import android.view.WindowManager;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;

final class PickedCopy {
    private PickedCopy() {}

    // Library files are covers. Bound the copy before native decoding, and
    // keep the one temporary image separate from a game's mod staging folder.
    private static String cover(Activity activity, Uri uri) {
        if (!"content".equals(uri.getScheme()))
            return null;
        File image = new File(activity.getCacheDir(), "library-cover.tmp");
        try (InputStream input = activity.getContentResolver().openInputStream(uri);
             java.io.OutputStream output = new java.io.FileOutputStream(image)) {
            if (input == null) throw new IOException();
            byte[] buffer = new byte[32768];
            int total = 0;
            for (int n; (n = input.read(buffer)) != -1;) {
                total += n;
                if (total > (8 << 20)) throw new IOException();
                output.write(buffer, 0, n);
            }
            return image.getAbsolutePath();
        } catch (IOException | RuntimeException failure) {
            image.delete();
            // The regular native error message explains the accepted file types and size.
            return image.getAbsolutePath();
        }
    }

    /** A copy of the chosen file (kind 0) or folder (kind 1) in the app's cache, by name; its path, or null (the player is told why) */
    static String stage(Activity a, int kind, Uri uri) {
        if (kind == 0 && a instanceof LauncherActivity && ((LauncherActivity)a).libraryHost())
            return cover(a, uri);
        File dir = new File(a.getCacheDir(), "picked");
        GpuDrivers.deleteTree(dir);
        if (!dir.mkdirs())
            return null;
        ContentResolver cr = a.getContentResolver();
        String id = kind == 1 ? DocumentsContract.getTreeDocumentId(uri) : null;
        String name = ModImport.displayName(id != null ? id.substring(Math.max(id.lastIndexOf('/'), id.lastIndexOf(':')) + 1) : LauncherBridge.documentName(uri.toString()), 1);
        File to = new File(dir, name);
        ModImport.Copy copy = ModImport.Copy.to(dir);
        long size = kind == 0 ? documentSize(cr, uri) : 0;
        String why = null;
        if (size > copy.room()) {
            why = noRoom(name, size, copy);
        } else {
            CopyDialog dialog = new CopyDialog(a, name, size, copy);
            try {
                if (kind == 1) {
                    if (!ModsFolder.copyTreeTo(cr, uri, to, copy))
                        why = copy.full() ? noRoom(name, 0, copy) : "The folder can't be read.";
                } else {
                    try (InputStream in = cr.openInputStream(uri)) {
                        String failed = in == null ? "the file can't be opened" : ModImport.copyFile(in, to, copy);
                        if (failed != null)
                            why = copy.full() ? noRoom(name, 0, copy) : "The file can't be copied: " + failed;
                    }
                }
            } catch (IOException | RuntimeException e) {
                why = "The file can't be copied: " + e.getMessage();
            } finally {
                dialog.close();
            }
        }
        if (why == null)
            return to.getAbsolutePath();
        GpuDrivers.deleteTree(dir); // gigabytes, maybe
        if (!copy.cancelled()) {
            Log.w("sa", "mod not copied: " + why);
            final String text = why;
            a.runOnUiThread(() -> {
                if (!a.isFinishing())
                    new AlertDialog.Builder(a, android.R.style.Theme_DeviceDefault_Dialog_Alert).setMessage(text).setPositiveButton(android.R.string.ok, null).show();
            });
        }
        return null;
    }

    private static String noRoom(String name, long size, ModImport.Copy copy) {
        return "Not enough free space for " + name + (size > 0 ? " (" + ModImport.sizeText(size) + ")" : "") + ". The app copies it first and can use "
                + ModImport.sizeText(copy.room()) + " now. Free some space and choose it again.";
    }

    /** The document's size; 0: the provider does not say */
    private static long documentSize(ContentResolver cr, Uri uri) {
        try (Cursor c = cr.query(uri, new String[] {OpenableColumns.SIZE}, null, null, null)) {
            return c != null && c.moveToFirst() && !c.isNull(0) ? c.getLong(0) : 0;
        } catch (RuntimeException e) {
            return 0;
        }
    }

    /** How far a copy is, with Cancel; shown only for one that takes longer than a moment, and the screen stays on meanwhile */
    private static final class CopyDialog {
        private final Activity a;
        private final ModImport.Copy copy;
        private final String name;
        private final long size;
        private final Handler main = new Handler(Looper.getMainLooper());
        private AlertDialog dialog;

        CopyDialog(Activity a, String name, long size, ModImport.Copy copy) {
            this.a = a;
            this.name = name;
            this.size = size;
            this.copy = copy;
            main.postDelayed(this::tick, 700);
        }

        private String text() {
            String done = ModImport.sizeText(copy.done());
            return name + "\n\n" + (size > 0 ? Math.min(100, copy.done() * 100 / size) + "%   " + done + " / " + ModImport.sizeText(size) : done);
        }

        private void tick() {
            if (a.isFinishing())
                return;
            if (dialog == null) {
                dialog = new AlertDialog.Builder(a, android.R.style.Theme_DeviceDefault_Dialog_Alert).setTitle("Copying into the app").setMessage(text())
                        .setNegativeButton(android.R.string.cancel, (d, w) -> copy.cancel()).setCancelable(false).create();
                if (dialog.getWindow() != null)
                    dialog.getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
                dialog.show();
            } else {
                dialog.setMessage(text());
            }
            main.postDelayed(this::tick, 500);
        }

        void close() {
            main.post(() -> {
                main.removeCallbacksAndMessages(null);
                if (dialog != null && !a.isFinishing())
                    dialog.dismiss();
            });
        }
    }
}
