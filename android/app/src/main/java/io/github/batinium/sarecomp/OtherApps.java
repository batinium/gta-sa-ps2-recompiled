// [android] Return to the shared library, or locate a standalone app named in the manifest.
package io.github.batinium.sarecomp;

import android.app.Activity;
import android.content.Intent;
import android.util.Log;

final class OtherApps {
    private OtherApps() {}

    static void library(LauncherActivity owner, String page) {
        if (!BuildConfig.UNIFIED || owner == null || owner.isFinishing()) return;
        owner.runOnUiThread(() -> {
            android.os.Bundle returning = new android.os.Bundle();
            returning.putBinder("dt_previous", new android.os.Binder());
            owner.startActivity(new Intent().setClassName(owner, "io.github.batinium.sarecomp.LibraryActivity")
                    .addFlags(Intent.FLAG_ACTIVITY_CLEAR_TOP | Intent.FLAG_ACTIVITY_SINGLE_TOP)
                    .putExtras(returning)
                    .putExtra("dt_account", "account".equals(page)).putExtra("dt_settings", "settings".equals(page)));
            owner.finish();
        });
    }

    /** A null selection only checks whether this package has a launcher. */
    static boolean start(Activity a, String id, String selection) {
        Intent i = a == null ? null : a.getPackageManager().getLaunchIntentForPackage(id);
        if (i == null)
            return false;
        if (selection != null) {
            i.putExtra("dt_open_launcher", true);
            if ("lcs".equals(selection) || "vcs".equals(selection))
                i.putExtra("dt_game", selection);
            a.runOnUiThread(() -> {
                try {
                    a.startActivity(i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
                } catch (RuntimeException e) {
                    Log.w("sa", "can't open " + id + ": " + e);
                }
            });
        }
        return true;
    }
}
