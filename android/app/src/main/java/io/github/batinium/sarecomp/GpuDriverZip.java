// [android] Reading a custom GPU driver package (docs/ANDROID.md "Custom GPU driver"): a .zip with meta.json and the driver's
// .so, as the Adreno driver packages for Android emulators are made (Mesa Turnip builds, patched Qualcomm drivers). This is
// the checking half of GpuDrivers' import and has no Android classes, so DeviceCheckTest runs it on the computer's JVM with
// zips built to break every rule:
//
//   * names: plain file names only - no folders (but one top folder shared by every file is dropped), no "..", no "/" or "\",
//     no drive letters, no control characters, nothing hidden, no name twice (also not differing in case)
//   * size: at most 64 files, 128 MB for one file, 256 MB unpacked in all, meta.json at most 64 KB; the disk must have room
//   * meta.json: a name, a libraryName that ends in .so and is in the zip, schemaVersion (when given) not newer than 1, minApi
//     not above this Android; every text of a sane length without control characters
//   * every .so: a 64-bit little-endian ARM64 ELF shared object (e_type ET_DYN, e_machine EM_AARCH64) - a driver for a
//     phone, not for another CPU, not an executable and not some other file renamed
//
// Files are streamed into a temporary folder (never held in memory) and moved into place only when every check passed; a
// package that fails one changes nothing.
package io.github.batinium.sarecomp;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

final class GpuDriverZip {
    private GpuDriverZip() {}

    static final int MAX_FILES = 64;
    static final long MAX_FILE = 128L << 20, MAX_TOTAL = 256L << 20, MAX_META = 64L << 10;
    static final int SCHEMA = 1;

    /** meta.json of a package (the format Switch and PS2 emulators use for Adreno drivers) */
    static final class Meta {
        String name = "", vendor = "", driverVersion = "", description = "", libraryName = "", author = "", packageVersion = "";
        int minApi, schemaVersion;
    }

    /** error: null when the package was imported (then id, meta and dir say where, warnings what to know) */
    static final class Result {
        String error, id;
        Meta meta;
        File dir;
        final List<String> warnings = new ArrayList<>();
    }

    // ---- meta.json ------------------------------------------------------------------------------------------------

    /** The package's description; IllegalArgumentException with a plain-words reason when it is not usable. */
    static Meta parseMeta(String json) {
        Map<String, Object> o;
        try {
            o = FlatJson.parse(json);
        } catch (IllegalArgumentException e) {
            throw new IllegalArgumentException("it is not valid JSON (" + e.getMessage() + ")");
        }
        Meta m = new Meta();
        m.name = text(o, "name", 80);
        m.vendor = text(o, "vendor", 60);
        m.driverVersion = text(o, "driverVersion", 60);
        m.description = text(o, "description", 400);
        m.libraryName = text(o, "libraryName", 120);
        m.author = text(o, "author", 80);
        m.packageVersion = text(o, "packageVersion", 60);
        m.minApi = number(o, "minApi");
        m.schemaVersion = number(o, "schemaVersion");
        if (m.name.isEmpty())
            throw new IllegalArgumentException("meta.json has no name");
        if (!plainName(m.libraryName) || !m.libraryName.endsWith(".so"))
            throw new IllegalArgumentException("meta.json's libraryName is not a .so file name: " + m.libraryName);
        if (m.schemaVersion > SCHEMA)
            throw new IllegalArgumentException("meta.json is a newer format (schemaVersion " + m.schemaVersion + ") than this app reads");
        if (m.minApi < 0 || m.minApi > 1000)
            throw new IllegalArgumentException("meta.json's minApi is not a plausible Android API level: " + m.minApi);
        return m;
    }

    private static String text(Map<String, Object> o, String key, int max) {
        Object v = o.get(key);
        if (v == null)
            return "";
        String s = v instanceof String ? (String) v : String.valueOf(v);
        s = s.trim();
        for (int i = 0; i < s.length(); i++)
            if (s.charAt(i) < 0x20 && s.charAt(i) != '\n' && s.charAt(i) != '\t')
                throw new IllegalArgumentException("meta.json's " + key + " has control characters");
        if (s.length() > max)
            throw new IllegalArgumentException("meta.json's " + key + " is longer than " + max + " characters");
        return s;
    }

    private static int number(Map<String, Object> o, String key) {
        Object v = o.get(key);
        if (v == null)
            return 0;
        if (v instanceof Number)
            return ((Number) v).intValue();
        try {
            return Integer.parseInt(String.valueOf(v).trim());
        } catch (NumberFormatException e) {
            throw new IllegalArgumentException("meta.json's " + key + " is not a number");
        }
    }

    /** A file name with no folder, no "..", nothing hidden, no control characters, no drive letter */
    static boolean plainName(String n) {
        if (n == null || n.isEmpty() || n.length() > 120 || n.startsWith(".") || n.contains("..") || n.contains(":"))
            return false;
        for (int i = 0; i < n.length(); i++) {
            char c = n.charAt(i);
            if (c < 0x20 || c == '/' || c == '\\' || c == 0x7F)
                return false;
        }
        return true;
    }

    /** The folder name a package gets: its name and driver version, lower case, plain characters */
    static String idFor(Meta m) {
        String id = (m.name + "-" + m.driverVersion).toLowerCase(Locale.ROOT).replaceAll("[^a-z0-9._-]+", "-").replaceAll("-{2,}", "-").replaceAll("^[-.]+|-+$", "");
        if (id.length() > 80)
            id = id.substring(0, 80);
        return id.isEmpty() ? "driver" : id;
    }

    /** ELF magic, 64-bit, little-endian, e_type ET_DYN (3), e_machine EM_AARCH64 (183) */
    static boolean arm64SharedObject(byte[] b, int n) {
        return n >= 20 && b[0] == 0x7F && b[1] == 'E' && b[2] == 'L' && b[3] == 'F' && b[4] == 2 && b[5] == 1 && (b[16] & 0xFF) == 3
                && b[17] == 0 && (b[18] & 0xFF) == 183 && b[19] == 0;
    }

    // ---- the import --------------------------------------------------------------------------------------------------

    /**
     * Reads the package in `in` and, when every check passes, puts it in root/<id>/ (an older folder of that id is replaced).
     * `sdk` is the running Android's API level.
     */
    static Result importStream(InputStream in, File root, int sdk) {
        Result r = new Result();
        if (!root.isDirectory() && !root.mkdirs()) {
            r.error = "Could not write to the app's folder.";
            return r;
        }
        File tmp = new File(root, ".import-" + System.nanoTime() + ".part");
        if (!tmp.mkdirs()) {
            r.error = "Could not write to the app's folder.";
            return r;
        }
        try {
            check(in, tmp, root, sdk, r);
            if (r.error == null) {
                File dir = new File(root, r.id), old = new File(root, "." + r.id + ".old");
                deleteTree(old);
                if (dir.exists() && !dir.renameTo(old))
                    r.error = "Could not replace the driver already imported with this name.";
                else if (!tmp.renameTo(dir)) {
                    if (old.exists())
                        old.renameTo(dir);
                    r.error = "Could not write the driver.";
                } else {
                    deleteTree(old);
                    r.dir = dir;
                }
            }
        } catch (IOException e) {
            r.error = r.error != null ? r.error : "Not a readable .zip: " + e.getMessage();
        } finally {
            deleteTree(tmp);
        }
        return r;
    }

    private static void check(InputStream in, File tmp, File root, int sdk, Result r) throws IOException {
        Map<String, Long> kept = new LinkedHashMap<>();
        Set<String> seen = new HashSet<>();
        byte[] metaBytes = null;
        long total = 0;
        int files = 0;
        // a top folder shared by every file is dropped: find it first from the names as they come (see strip())
        String top = null;
        boolean topDecided = false;
        List<String> pending = new ArrayList<>();
        try (ZipInputStream zip = new ZipInputStream(in)) {
            ZipEntry e;
            // pass 1 writes every file under its zip name's last path part after the prefix is known; entries are in the zip
            // in any order, so a file goes to a temporary name first and is renamed when the prefix is settled
            Map<String, File> staged = new LinkedHashMap<>();
            while ((e = zip.getNextEntry()) != null) {
                String name = e.getName();
                if (e.isDirectory())
                    continue;
                if (++files > MAX_FILES) {
                    r.error = "Not a driver package: more than " + MAX_FILES + " files.";
                    return;
                }
                String bad = unsafe(name);
                if (bad != null) {
                    r.error = "Not a driver package: " + bad + " (" + shown(name) + ").";
                    return;
                }
                String t = name.indexOf('/') > 0 ? name.substring(0, name.indexOf('/') + 1) : "";
                top = !topDecided ? t : top.equals(t) ? top : "";
                topDecided = true;
                String rel = name;
                boolean wantMeta = lastPart(name).equals("meta.json");
                boolean wantSo = lastPart(name).endsWith(".so");
                File out = null;
                OutputStream os = null;
                ByteArrayOutputStream metaBuf = null;
                if (wantMeta)
                    metaBuf = new ByteArrayOutputStream();
                else if (wantSo) {
                    out = new File(tmp, "f" + staged.size());
                    os = new FileOutputStream(out);
                }
                byte[] buf = new byte[1 << 16];
                long size = 0;
                byte[] head = new byte[20];
                int headLen = 0, n;
                try {
                    while ((n = zip.read(buf)) > 0) {
                        size += n;
                        total += n;
                        if (size > MAX_FILE || total > MAX_TOTAL) {
                            r.error = "Not a driver package: larger than " + (size > MAX_FILE ? "128 MB for one file" : "256 MB unpacked") + ".";
                            return;
                        }
                        if (metaBuf != null) {
                            if (size > MAX_META) {
                                r.error = "Not a driver package: meta.json is larger than 64 KB.";
                                return;
                            }
                            metaBuf.write(buf, 0, n);
                        } else if (os != null) {
                            if (headLen < head.length) {
                                int c = Math.min(head.length - headLen, n);
                                System.arraycopy(buf, 0, head, headLen, c);
                                headLen += c;
                            }
                            os.write(buf, 0, n);
                        }
                    }
                } finally {
                    if (os != null)
                        os.close();
                }
                if (!seen.add(rel.toLowerCase(Locale.ROOT))) {
                    r.error = "Not a driver package: " + shown(name) + " twice.";
                    return;
                }
                if (wantMeta)
                    metaBytes = metaBuf.toByteArray();
                else if (wantSo) {
                    if (!arm64SharedObject(head, headLen)) {
                        r.error = shown(lastPart(name)) + " is not an ARM64 (64-bit) shared library, so it is not a driver for this phone.";
                        return;
                    }
                    staged.put(name, out);
                    kept.put(name, size);
                }
                pending.add(name);
            }
            if (total > 0 && root.getUsableSpace() > 0 && root.getUsableSpace() < total * 2) {
                r.error = "Not enough free space for the driver (" + (total >> 20) + " MB unpacked).";
                return;
            }
            if (metaBytes == null) {
                r.error = "Not a driver package: no meta.json. (Packages for Android emulators - Mesa Turnip for Adreno - have one.)";
                return;
            }
            Meta m;
            try {
                m = parseMeta(new String(metaBytes, StandardCharsets.UTF_8));
            } catch (IllegalArgumentException ex) {
                r.error = "meta.json can't be read: " + ex.getMessage();
                return;
            }
            String prefix = top == null ? "" : top;
            // meta.json beside the libraries: the files, with the shared top folder removed
            File lib = null;
            for (Map.Entry<String, File> s : staged.entrySet()) {
                String flat = s.getKey().substring(prefix.length());
                if (!plainName(flat)) {
                    r.error = "Not a driver package: it has folders or unusual names (" + shown(s.getKey()) + ").";
                    return;
                }
                File target = new File(tmp, flat);
                if (!s.getValue().renameTo(target)) {
                    r.error = "Could not write the driver.";
                    return;
                }
                if (flat.equals(m.libraryName))
                    lib = target;
            }
            if (lib == null) {
                r.error = "The package has no " + m.libraryName + " (meta.json's libraryName).";
                return;
            }
            String flatMeta = "meta.json";
            for (String p : pending)
                if (lastPart(p).equals("meta.json") && !p.substring(prefix.length()).equals(flatMeta)) {
                    r.error = "Not a driver package: meta.json is in a folder.";
                    return;
                }
            if (m.minApi > sdk) {
                r.error = "This driver needs Android API " + m.minApi + "; this phone has " + sdk + ".";
                return;
            }
            try (FileOutputStream os = new FileOutputStream(new File(tmp, flatMeta))) {
                os.write(metaBytes);
            }
            if (!m.vendor.isEmpty() && !m.vendor.toLowerCase(Locale.ROOT).matches(".*(qualcomm|adreno|mesa|turnip|freedreno|qti).*"))
                r.warnings.add("meta.json names vendor \"" + m.vendor + "\": this driver is for Qualcomm Adreno GPUs only.");
            r.meta = m;
            r.id = idFor(m);
        }
    }

    /** null when the entry name is fine to read, else what is wrong with it */
    private static String unsafe(String name) {
        if (name.startsWith("/") || name.startsWith("\\"))
            return "a path from the root";
        if (name.contains("\\") || name.contains(":") || name.indexOf('\0') >= 0)
            return "an unusual file name";
        for (String part : name.split("/", -1)) {
            if (part.equals("..") || part.equals("."))
                return "a path that leaves its folder";
            for (int i = 0; i < part.length(); i++)
                if (part.charAt(i) < 0x20)
                    return "an unusual file name";
        }
        if (name.split("/", -1).length > 2)
            return "folders inside folders";
        return null;
    }

    private static String lastPart(String name) {
        return name.substring(name.lastIndexOf('/') + 1);
    }

    private static String shown(String name) {
        StringBuilder b = new StringBuilder();
        for (int i = 0; i < name.length() && b.length() < 60; i++)
            b.append(name.charAt(i) < 0x20 ? '?' : name.charAt(i));
        return b.toString();
    }

    static void deleteTree(File f) {
        if (f == null || !f.exists())
            return;
        File[] kids = f.listFiles();
        if (kids != null)
            for (File k : kids)
                deleteTree(k);
        //noinspection ResultOfMethodCallIgnored
        f.delete();
    }
}
