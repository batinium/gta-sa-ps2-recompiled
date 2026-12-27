// [android] Download staging and the system installer for a verified APK. Android enforces the package signature.
package io.github.batinium.sarecomp;

import android.app.Activity;
import android.content.Intent;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.pm.Signature;
import android.net.Uri;
import android.provider.Settings;
import android.widget.Toast;
import io.github.batinium.recomp.ShareProvider;
import java.io.File;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.HashSet;
import java.util.Set;

final class ApkInstaller {
    private ApkInstaller() {}
    /** The updater writes only this private staging file. The C++ caller verifies and renames it before installation. */
    static boolean download(String url, long size, Activity a) {
        return a != null && UpdateFetch.downloadApk(url, size, new File(a.getFilesDir(), "share/phone-update.apk.part"));
    }

    /** The whole APK, or (a patch hash given) only the changes. */
    static boolean fetch(String url, long size, String patchHash, String apkHash, long apkSize, Activity a) {
        return patchHash.isEmpty() ? download(url, size, a) : downloadChanges(url, size, patchHash, apkHash, apkSize, a);
    }

    /**
     * Download a DTD1 patch and rebuild the next APK from the installed base APK (ApkDelta, shared with DiscTailor). Only the
     * private staging file is written. Any failure removes every temporary file and returns false, so the caller offers the full
     * APK. The caller still checks the rebuilt file's SHA-256 against the release; install() re-checks package and version and
     * Android enforces the signature at installation.
     */
    @SuppressWarnings("deprecation")
    static boolean downloadChanges(String url, long size, String patchHash, String apkHash, long apkSize, Activity a) {
        if (a == null || size <= 0 || apkSize <= 0 || patchHash.length() != 64 || apkHash.length() != 64)
            return false;
        Path delta = null, part = null;
        boolean ok = false;
        try {
            Path share = a.getFilesDir().toPath().resolve("share");
            Files.createDirectories(share);
            part = share.resolve("phone-update.apk.part");
            Files.deleteIfExists(part);
            delta = Files.createTempFile(share, "update-", ".dtd");
            if (!UpdateFetch.downloadApk(url, size, delta.toFile()))
                return false;
            ApkDelta.apply(Paths.get(a.getApplicationInfo().sourceDir), delta, part, patchHash, apkHash, apkSize);
            // The rebuilt file must be this app, strictly newer, and signed by the installed signer(s).
            Path candidate = Files.createTempFile(share, "candidate-", ".apk"); // the parser needs an .apk name
            try {
                Files.copy(part, candidate, java.nio.file.StandardCopyOption.REPLACE_EXISTING);
                PackageManager pm = a.getPackageManager();
                int flags = PackageManager.GET_SIGNING_CERTIFICATES;
                PackageInfo next = pm.getPackageArchiveInfo(candidate.toString(), flags);
                PackageInfo installed = pm.getPackageInfo(a.getPackageName(), flags);
                ok = next != null && a.getPackageName().equals(next.packageName)
                        && next.getLongVersionCode() > installed.getLongVersionCode()
                        && signers(next).equals(signers(installed)) && !signers(next).isEmpty();
            } finally {
                Files.deleteIfExists(candidate);
            }
            return ok;
        } catch (Throwable e) {
            return false;
        } finally {
            try { if (delta != null) Files.deleteIfExists(delta); } catch (Exception ignored) {}
            if (!ok) try { if (part != null) Files.deleteIfExists(part); } catch (Exception ignored) {}
        }
    }

    @SuppressWarnings("deprecation")
    private static Set<String> signers(PackageInfo info) {
        Set<String> out = new HashSet<>();
        if (info.signingInfo != null)
            for (Signature s : info.signingInfo.getApkContentsSigners())
                out.add(android.util.Base64.encodeToString(s.toByteArray(), android.util.Base64.NO_WRAP));
        return out;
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
