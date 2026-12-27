// [android] The update check's one HTTPS GET (docs/ANDROID.md "Update check"; launcher/model/phone_hooks.h UpdateHooks). Only the
// bytes: which URL, how often and what the answer means are the shared C++ code's (src/util/update_check.h). Sends nothing
// personal: the URL, the generic User-Agent and an Accept header. No cookies, no account, no installed version. Never on the
// UI thread. No redirect is followed to another host (GitHub answers api.github.com directly), and only https.
package io.github.batinium.sarecomp;

import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;

final class UpdateFetch {
    private UpdateFetch() {}

    private static final int TIMEOUT_MS = 4000;     // connect and read, as the desktop's 4 seconds
    private static final int MAX_BYTES = 512 * 1024; // a release list is a few KB; more is not the release JSON
    private static final int MAX_REDIRECTS = 2;

    /** "status\nbody"; "" for no answer (offline, a timeout, a body over the cap, a URL that is not https). */
    static String get(String address, String userAgent, String accept) {
        try {
            URL url = new URL(address);
            final String host = url.getHost();
            for (int hop = 0; hop <= MAX_REDIRECTS; hop++) {
                if (!"https".equals(url.getProtocol()) || !host.equals(url.getHost()))
                    return "";
                HttpURLConnection c = (HttpURLConnection) url.openConnection();
                try {
                    c.setInstanceFollowRedirects(false);
                    c.setConnectTimeout(TIMEOUT_MS);
                    c.setReadTimeout(TIMEOUT_MS);
                    c.setUseCaches(false);
                    c.setRequestMethod("GET");
                    c.setRequestProperty("User-Agent", userAgent);
                    c.setRequestProperty("Accept", accept);
                    final int status = c.getResponseCode();
                    if (status >= 300 && status < 400) {
                        String next = c.getHeaderField("Location");
                        if (next == null)
                            return "";
                        url = new URL(url, next);
                        continue;
                    }
                    InputStream in = status >= 400 ? c.getErrorStream() : c.getInputStream();
                    return status + "\n" + (in == null ? "" : read(in));
                } finally {
                    c.disconnect();
                }
            }
        } catch (Exception | OutOfMemoryError e) {
            // offline, timed out, a bad answer: the same to the caller
        }
        return "";
    }

    // Stream only a player-requested APK. The caller pins the initial URL to the game's repository and verifies SHA-256
    // before the file can be installed. GitHub redirects release assets to its own HTTPS storage.
    static boolean downloadApk(String address, long size, File part) {
        if (size <= 0 || size > (512L << 20))
            return false;
        boolean ok = false;
        try {
            URL url = new URL(address);
            for (int hop = 0; hop <= MAX_REDIRECTS; ++hop) {
                String host = url.getHost().toLowerCase(java.util.Locale.ROOT);
                if (!"https".equals(url.getProtocol()) || url.getPort() != -1 || url.getUserInfo() != null ||
                    !(host.equals("github.com") || host.endsWith(".githubusercontent.com")))
                    return false;
                HttpURLConnection c = (HttpURLConnection) url.openConnection();
                try {
                    c.setInstanceFollowRedirects(false);
                    c.setConnectTimeout(15000);
                    c.setReadTimeout(30000);
                    c.setUseCaches(false);
                    c.setRequestProperty("User-Agent", "Recompiled-update-check");
                    c.setRequestProperty("Accept-Encoding", "identity");
                    int status = c.getResponseCode();
                    if (status >= 300 && status < 400) {
                        String next = c.getHeaderField("Location");
                        if (next == null)
                            return false;
                        url = new URL(url, next);
                        continue;
                    }
                    if (status != 200 || (c.getContentLengthLong() >= 0 && c.getContentLengthLong() != size))
                        return false;
                    if (!part.getParentFile().isDirectory() && !part.getParentFile().mkdirs())
                        return false;
                    try (InputStream in = c.getInputStream(); FileOutputStream out = new FileOutputStream(part)) {
                        byte[] buf = new byte[65536];
                        long total = 0;
                        for (int n; (n = in.read(buf)) != -1; ) {
                            total += n;
                            if (total > size)
                                throw new IOException("too large");
                            out.write(buf, 0, n);
                        }
                        if (total != size)
                            throw new IOException("incomplete");
                        out.getFD().sync();
                    }
                    ok = true;
                    return true;
                } finally {
                    c.disconnect();
                }
            }
        } catch (Exception ignored) {
        } finally {
            if (!ok)
                part.delete();
        }
        return false;
    }

    private static String read(InputStream in) throws java.io.IOException {
        try (InputStream s = in) {
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            byte[] buf = new byte[8192];
            for (int n; (n = s.read(buf)) > 0; ) {
                out.write(buf, 0, n);
                if (out.size() > MAX_BYTES)
                    throw new java.io.IOException("too large");
            }
            return new String(out.toByteArray(), StandardCharsets.UTF_8);
        }
    }
}
