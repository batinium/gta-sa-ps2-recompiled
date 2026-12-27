// [android] The content provider behind the share sheet (src/platform/share.h, ShareHelper): it hands the files of a debug
// capture (the app's files/share/ and files/captures/ folders, nothing else) to the app the player picks, read only, for
// as long as that app is given the grant. The same job androidx's FileProvider does, without the library: this app has no
// androidx and the provider is the one thing that needs it. Not exported: only a grant the app itself gives works.
package io.github.batinium.recomp;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.Context;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;

import java.io.File;
import java.io.FileNotFoundException;
import java.io.IOException;
import java.util.Locale;

public final class ShareProvider extends ContentProvider {
    /** The folders (under files/) whose files may be shared */
    static final String[] ROOTS = {"share", "captures", "reports", "userdata/recordings", "userdata/captures", "userdata-lcs/recordings", "userdata-lcs/captures"}; // reports: the launcher's problem report; recordings:
            // shared by themselves; the captures of a game that keeps them in its data folder

    static String authority(Context c) {
        return c.getPackageName() + ".share";
    }

    /** content://<authority>/<path of the file under files/>, or null when the file is not in a shareable folder */
    public static Uri uriFor(Context c, File f) {
        String rel = relative(c, f);
        return rel == null ? null : new Uri.Builder().scheme("content").authority(authority(c)).path(rel).build();
    }

    /** The file's path under files/ ("share/debug-1.zip"), or null when it is outside the shareable folders */
    static String relative(Context c, File f) {
        try {
            File base = c.getFilesDir().getCanonicalFile();
            // A project activity sees files/projects/<id>. The provider lives in the library process and sees files.
            String path = f.getCanonicalPath();
            if (!f.isFile() || !path.startsWith(base.getPath() + File.separator))
                return null;
            File parent = base.getParentFile();
            if (parent != null && "projects".equals(parent.getName()) && ("sa".equals(base.getName()) || "stories".equals(base.getName())))
                base = parent.getParentFile();
            String rel = path.substring(base.getPath().length() + 1).replace(File.separatorChar, '/');
            String local = rel;
            if (rel.startsWith("projects/sa/") || rel.startsWith("projects/stories/"))
                local = rel.substring(rel.indexOf('/', "projects/".length()) + 1);
            for (String root : ROOTS)
                if (local.startsWith(root + "/"))
                    return rel;
        } catch (IOException ignored) {
        }
        return null;
    }

    private File resolve(Uri uri) throws FileNotFoundException {
        Context c = getContext();
        String rel = uri.getPath();
        if (c == null || rel == null || rel.length() < 2 || rel.contains("\0"))
            throw new FileNotFoundException("no such file");
        File f = new File(c.getFilesDir(), rel.substring(1));
        String checked = relative(c, f);
        if (checked == null || !checked.equals(rel.substring(1)))
            throw new FileNotFoundException("not a file that can be shared");
        return f;
    }

    @Override
    public boolean onCreate() {
        return true;
    }

    @Override
    public ParcelFileDescriptor openFile(Uri uri, String mode) throws FileNotFoundException {
        if (!"r".equals(mode))
            throw new FileNotFoundException("read only");
        return ParcelFileDescriptor.open(resolve(uri), ParcelFileDescriptor.MODE_READ_ONLY);
    }

    @Override
    public Cursor query(Uri uri, String[] projection, String selection, String[] selectionArgs, String sortOrder) {
        File f;
        try {
            f = resolve(uri);
        } catch (FileNotFoundException e) {
            return null;
        }
        String[] cols = projection != null ? projection : new String[] {OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE};
        MatrixCursor cursor = new MatrixCursor(cols, 1);
        MatrixCursor.RowBuilder row = cursor.newRow();
        for (String col : cols)
            row.add(OpenableColumns.DISPLAY_NAME.equals(col) ? f.getName() : OpenableColumns.SIZE.equals(col) ? (Object) f.length() : null);
        return cursor;
    }

    @Override
    public String getType(Uri uri) {
        String n = uri.getLastPathSegment() == null ? "" : uri.getLastPathSegment().toLowerCase(Locale.ROOT);
        if (n.endsWith(".apk"))
            return "application/vnd.android.package-archive";
        if (n.endsWith(".zip"))
            return "application/zip";
        if (n.endsWith(".png"))
            return "image/png";
        if (n.endsWith(".json"))
            return "application/json";
        return n.endsWith(".txt") || n.endsWith(".log") ? "text/plain" : "application/octet-stream";
    }

    @Override
    public Uri insert(Uri uri, ContentValues values) {
        throw new UnsupportedOperationException("read only");
    }

    @Override
    public int delete(Uri uri, String selection, String[] selectionArgs) {
        throw new UnsupportedOperationException("read only");
    }

    @Override
    public int update(Uri uri, ContentValues values, String selection, String[] selectionArgs) {
        throw new UnsupportedOperationException("read only");
    }
}
