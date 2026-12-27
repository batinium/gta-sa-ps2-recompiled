// [android] Download staging and the system installer for a verified APK. Android enforces the package signature.
package io.github.batinium.sarecomp;

import android.app.Activity;
import android.content.Intent;
import android.content.pm.PackageInfo;
import android.net.Uri;
import android.provider.Settings;
import android.widget.Toast;
import io.github.batinium.recomp.ShareProvider;
import java.io.File;

final class ApkInstaller {
    private ApkInstaller() {}
    /** The updater writes only this private staging file. The C++ caller verifies and renames it before installation. */
    static boolean download(String url, long size, Activity a) {
        return a != null && UpdateFetch.downloadApk(url, size, new File(a.getFilesDir(), "share/phone-update.apk.part"));
    }

    /** Ask Android to install the verified package. Android still checks its signature and version. */
    @SuppressWarnings("deprecation")
    static int install(Activity a) {
        if (a == null)
            return 0;
        File file = new File(a.getFilesDir(), "share/phone-update.apk");
        try {
            PackageInfo apk = a.getPackageManager().getPackageArchiveInfo(file.getAbsolutePath(), 0);
            PackageInfo installed = a.getPackageManager().getPackageInfo(a.getPackageName(), 0);
            if (apk == null || !a.getPackageName().equals(apk.packageName) || apk.getLongVersionCode() <= installed.getLongVersionCode())
                return 0;
            boolean permission = a.getPackageManager().canRequestPackageInstalls();
            Intent intent;
            if (!permission) {
                intent = new Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES, Uri.parse("package:" + a.getPackageName()));
            } else {
                Uri uri = ShareProvider.uriFor(a, file);
                if (uri == null)
                    return 0;
                intent = new Intent(Intent.ACTION_VIEW).setDataAndType(uri, "application/vnd.android.package-archive")
                        .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
            }
            a.runOnUiThread(() -> {
                try {
                    a.startActivity(intent);
                } catch (Exception e) {
                    Toast.makeText(a, "Could not open the Android installer.", Toast.LENGTH_LONG).show();
                }
            });
            return permission ? 1 : 2;
        } catch (Exception ignored) {
            return 0;
        }
    }

}
