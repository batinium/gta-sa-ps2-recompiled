// [android] Android's share sheet for files (src/platform/share.h, implemented natively in src/android/share.cpp, which calls
// SAActivity.shareFiles): ACTION_SEND for one file, ACTION_SEND_MULTIPLE for several, with a read grant on content:// links
// that ShareProvider serves. Nothing is uploaded by the app; the player picks where the files go. No layout, no logic of the
// game: the thin shim of docs/PLATFORM_RULES.md.
package io.github.batinium.sarecomp;

import android.app.Activity;
import android.content.ClipData;
import android.content.Intent;
import android.net.Uri;
import android.util.Log;

import java.io.File;
import java.util.ArrayList;

final class ShareHelper {
    private ShareHelper() {}

    /**
     * Opens the share sheet for `paths` (files under files/share or files/captures). Any thread. Returns the files that were
     * offered: 0 when none could be (not shareable, no activity yet), the sheet is then not shown.
     */
    static int share(Activity a, String[] paths, String mime, String title) {
        ArrayList<Uri> uris = new ArrayList<>();
        for (String p : paths) {
            Uri u = ShareProvider.uriFor(a, new File(p));
            if (u != null)
                uris.add(u);
            else
                Log.w("sa", "share: " + p + " is not in a folder that can be shared");
        }
        if (uris.isEmpty())
            return 0;
        String label = title == null || title.isEmpty() ? "GTA San Andreas Recompiled: debug files" : title;
        Intent send = new Intent(uris.size() == 1 ? Intent.ACTION_SEND : Intent.ACTION_SEND_MULTIPLE).setType(mime == null || mime.isEmpty() ? "*/*" : mime)
                .putExtra(Intent.EXTRA_SUBJECT, label)
                .putExtra(Intent.EXTRA_TEXT, "Debug files from GTA San Andreas Recompiled (no personal data: docs/PRIVACY.md).")
                .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        if (uris.size() == 1)
            send.putExtra(Intent.EXTRA_STREAM, uris.get(0));
        else
            send.putParcelableArrayListExtra(Intent.EXTRA_STREAM, uris);
        // the grant reaches the app the player picks through the clip, which the chooser reads (Android 10 and newer)
        ClipData clip = ClipData.newRawUri(label, uris.get(0));
        for (int i = 1; i < uris.size(); i++)
            clip.addItem(new ClipData.Item(uris.get(i)));
        send.setClipData(clip);
        final Intent chooser = Intent.createChooser(send, label).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        final int n = uris.size();
        a.runOnUiThread(() -> {
            try {
                a.startActivity(chooser);
            } catch (RuntimeException e) {
                Log.w("sa", "share: " + e);
            }
        });
        return n;
    }
}
