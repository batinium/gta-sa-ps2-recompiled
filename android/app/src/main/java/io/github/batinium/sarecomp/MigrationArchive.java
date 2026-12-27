// [android] Offline data transfer. Independent of Android so both sides use the same
// path policy, streaming digest and file-level checks in the JVM fixtures.
package io.github.batinium.sarecomp;

import java.io.*;
import java.nio.charset.StandardCharsets;
import java.nio.file.*;
import java.nio.file.attribute.BasicFileAttributes;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.text.Normalizer;
import java.util.*;
import java.util.zip.*;

final class MigrationArchive {
    private MigrationArchive() {}
    private static final String HEADER = "DiscTailor/v1/", END = "DiscTailor/SHA256";
    private static final int MAX_FILES = 30000, MAX_INI = 1 << 20;
    private static final long MAX_BYTES = 8L << 30;
    private static final LinkOption SAFE = LinkOption.NOFOLLOW_LINKS;
    interface Progress { void update(int files, long bytes); }
    interface Touch { void restore(String project, Map<String, Object> prefs) throws IOException; }

    static final class Summary {
        final String project;
        int files, mods, cardFiles;
        long bytes;
        String hash;
        Summary(String project) throws IOException {
            require(project.equals("sa") || project.equals("stories"));
            this.project = project;
        }
    }

    private static void require(boolean valid) throws IOException {
        if (!valid) throw new IOException("Invalid, incomplete or unsupported transfer.");
    }

    private static MessageDigest sha() {
        try { return MessageDigest.getInstance("SHA-256"); }
        catch (NoSuchAlgorithmException e) { throw new AssertionError(e); }
    }

    private static String hex(byte[] bytes) {
        StringBuilder out = new StringBuilder();
        for (byte b : bytes) out.append(String.format(Locale.ROOT, "%02x", b & 255));
        return out.toString();
    }

    private static boolean safeName(String name) {
        if (name.length() > 768 || name.matches("(?s).*[\\\\:\\p{Cntrl}].*")) return false;
        String[] parts = name.split("/", -1);
        if (parts.length > 20) return false;
        for (String part : parts)
            if (part.isEmpty() || part.endsWith(".") || part.endsWith(" ") || part.length() > 255) return false;
        return true;
    }

    // Data only. No pack, library, build tree, environment overrides, account files,
    // SAF grants or auto-install inbox. Mods never enter the application's search path.
    private static boolean allowed(String project, String name) {
        if (!safeName(name)) return false;
        boolean sa = project.equals("sa");
        if (name.equals(sa ? "sa.ini" : "vcs.ini") || name.equals("launcher.ini") ||
                name.equals("modkeys.ini") || name.equals("touch.ini") || name.equals("trainer.ini")) return true;
        String root = name.startsWith("userdata/") ? "userdata/" : "userdata-lcs/";
        if (!name.startsWith(root) || (sa && !root.equals("userdata/"))) return false;
        String city = sa ? "sa" : root.equals("userdata/") ? "vcs" : "lcs";
        String path = name.substring(root.length());
        if (path.equals("playtime.json") || path.equals("touch_controls.json") ||
                path.matches("metadata/playtime/" + city + "/(legacy[.]json|sessions/[a-zA-Z0-9_.-]+/time[.]json)"))
            return true;
        if (path.matches("mc[01](_scm[0-9a-fA-F]+)?/.+")) return true;
        return path.startsWith("migrated-mods/") &&
                !path.toLowerCase(Locale.ROOT).matches(".*((token|credential|password|secret|cookie).*|places[.]txt|[.](so|apk|dex|jar|exe|dll|asi|sh|bat|cmd|key|pem|p12))$");
    }

    private static boolean ini(String name) {
        return !name.startsWith("userdata") && name.endsWith(".ini");
    }

    private static Object touch(String key, String value) {
        try {
            if (key.matches("haptics|java_touch") && value.matches("true|false")) return Boolean.valueOf(value);
            if (key.matches("group[0-9]{1,2}_[xy]")) {
                float n = Float.parseFloat(value);
                if (Math.abs(n) <= 10000) return n;
            }
            int n = Integer.parseInt(value);
            if ((key.equals("mode") && n >= 0 && n <= 3) || (key.equals("size") && n >= 70 && n <= 140)
                    || (key.equals("opacity") && n >= 30 && n <= 100)) return n;
        } catch (NumberFormatException ignored) {}
        return null;
    }

    static byte[] touchBytes(Map<String, ?> prefs) {
        StringBuilder lines = new StringBuilder();
        for (String k : new TreeSet<>(prefs.keySet())) {
            Object v = prefs.get(k);
            if (v != null && v.equals(touch(k, String.valueOf(v)))) lines.append(k).append('=').append(v).append('\n');
        }
        return lines.toString().getBytes(StandardCharsets.UTF_8);
    }

    private static byte[] clean(String name, byte[] raw, Map<String, Object> prefs) {
        StringBuilder lines = new StringBuilder();
        for (String line : new String(raw, StandardCharsets.UTF_8).split("\n")) {
            int at = line.indexOf('=');
            if (at <= 0) continue;
            String key = line.substring(0, at).trim(), value = line.substring(at + 1).trim();
            String lower = key.toLowerCase(Locale.ROOT);
            if (name.equals("touch.ini")) {
                Object v = touch(key, value);
                if (v == null) continue;
                if (prefs != null) prefs.put(key, v);
            } else {
                if (!key.matches("[A-Za-z0-9_.-]{1,150}") || !value.matches("[a-zA-Z0-9 .,_+@%-]{0,512}")) continue;
                if (lower.matches("net[.].*|window[.].*|name|account|email|ip|.*(dir|folder|file)$")) continue;
                if (lower.matches(".*(token|password|secret|credential|login|user|auth|server|host|keyfile|api_key|apikey|address|uri|iso|path|driver|plugin|command|script|env|url|proxy|network|pack|report|auto_start|apk).*")) continue;
                if (name.equals("launcher.ini") &&
                        !lower.matches("after_launch|theme|library_palette|library_motion|ui_size|language|reduce_motion|skip_intro|game|folded_categories")) continue;
            }
            lines.append(key).append('=').append(value).append('\n');
        }
        return lines.toString().getBytes(StandardCharsets.UTF_8);
    }

    private static final class Stream {
        final Summary summary;
        final Progress progress;
        final MessageDigest total = sha();
        final Set<String> seen = new HashSet<>();
        final byte[] buf = new byte[65536];
        Stream(String project, Progress progress) throws IOException {
            this.progress = progress;
            summary = new Summary(project);
            total.update((HEADER + project + "\n").getBytes(StandardCharsets.UTF_8));
        }

        byte[] copy(String name, InputStream in, OutputStream out) throws IOException {
            require(allowed(summary.project, name) && ++summary.files <= MAX_FILES);
            require(seen.add(Normalizer.normalize(name, Normalizer.Form.NFC).toLowerCase(Locale.ROOT)));
            if (name.contains("/migrated-mods/")) summary.mods++;
            MessageDigest file = sha();
            long size = 0;
            for (int n; (n = in.read(buf)) != -1;) {
                size += n;
                summary.bytes += n;
                require(summary.bytes <= MAX_BYTES && (!(ini(name) || name.endsWith(".json")) || size <= MAX_INI));
                if (out != null) out.write(buf, 0, n);
                file.update(buf, 0, n);
                progress.update(summary.files, summary.bytes);
            }
            byte[] hash = file.digest();
            total.update((name + "\n").getBytes(StandardCharsets.UTF_8));
            total.update(hash);
            return hash;
        }

        void checkFile(Path path, byte[] expected) throws IOException {
            require(Files.isRegularFile(path, SAFE));
            MessageDigest file = sha();
            try (InputStream actual = Files.newInputStream(path)) {
                for (int n; (n = actual.read(buf)) != -1;) file.update(buf, 0, n);
            }
            require(MessageDigest.isEqual(expected, file.digest()));
        }
    }

    static Summary write(Path root, String project, Map<String, ?> prefs, OutputStream out, Progress progress) throws IOException {
        Stream s = new Stream(project, progress);
        try (ZipOutputStream zip = new ZipOutputStream(new BufferedOutputStream(out))) {
            zip.setLevel(1);
            zip.putNextEntry(new ZipEntry(HEADER + project));
            zip.closeEntry();
            for (String name : new String[]{"launcher.ini", "modkeys.ini", project.equals("sa") ? "sa.ini" : "vcs.ini",
                    "trainer.ini", "userdata", "userdata-lcs"}) {
                if (project.equals("sa") && name.equals("userdata-lcs")) continue;
                Path start = root.resolve(name);
                if (!Files.exists(start, SAFE)) continue;
                Files.walkFileTree(start, new SimpleFileVisitor<Path>() {
                    @Override public FileVisitResult preVisitDirectory(Path dir, BasicFileAttributes attrs) {
                        String path = root.relativize(dir).toString().replace(File.separatorChar, '/');
                        return path.matches("userdata(-lcs)?/[^/]+") && !path.matches("userdata(-lcs)?/(mods|metadata|mc[01](_scm[0-9a-fA-F]+)?)")
                                ? FileVisitResult.SKIP_SUBTREE : FileVisitResult.CONTINUE;
                    }
                    @Override public FileVisitResult visitFile(Path file, BasicFileAttributes attrs) throws IOException {
                        String path = root.relativize(file).toString().replace(File.separatorChar, '/');
                        if (path.matches("userdata(-lcs)?/mods") && attrs.isSymbolicLink())
                            throw new IOException("Move SD card mods back to the phone before export.");
                        if (path.matches("userdata(-lcs)?/mods/_install/.*")) return FileVisitResult.CONTINUE;
                        path = path.replaceFirst("^(userdata(?:-lcs)?)/mods/", "$1/migrated-mods/");
                        if (!allowed(project, path)) return FileVisitResult.CONTINUE;
                        require(attrs.isRegularFile() && !Files.isSymbolicLink(file));
                        if (ini(path)) require(attrs.size() <= MAX_INI);
                        try (InputStream in = ini(path) ? new ByteArrayInputStream(clean(path, Files.readAllBytes(file), null))
                                : Files.newInputStream(file)) {
                            zip.putNextEntry(new ZipEntry(path));
                            s.copy(path, in, zip);
                            zip.closeEntry();
                        }
                        return FileVisitResult.CONTINUE;
                    }
                });
            }
            byte[] touch = touchBytes(prefs);
            if (touch.length > 0) {
                zip.putNextEntry(new ZipEntry("touch.ini"));
                s.copy("touch.ini", new ByteArrayInputStream(touch), zip);
                zip.closeEntry();
            }
            require(s.summary.files > 0);
            s.summary.hash = hex(s.total.digest());
            zip.putNextEntry(new ZipEntry(END));
            zip.write(s.summary.hash.getBytes(StandardCharsets.US_ASCII));
            zip.closeEntry();
        }
        return s.summary;
    }

    enum Mode { VERIFY, COMPARE, IMPORT, COMPARE_CARDS }

    private static void remove(Path root) throws IOException {
        Files.walkFileTree(root, new SimpleFileVisitor<Path>() {
            @Override public FileVisitResult visitFile(Path file, BasicFileAttributes attrs) throws IOException {
                Files.delete(file);
                return FileVisitResult.CONTINUE;
            }
            @Override public FileVisitResult postVisitDirectory(Path dir, IOException error) throws IOException {
                if (error != null) throw error;
                Files.delete(dir);
                return FileVisitResult.CONTINUE;
            }
        });
    }

    static synchronized Summary read(InputStream input, Path projects, String expected, Mode mode,
                                     Progress progress, Touch touch) throws IOException {
        Path stage = null;
        try (ZipInputStream zip = new ZipInputStream(new BufferedInputStream(input))) {
            ZipEntry header = zip.getNextEntry();
            require(header != null && header.getName().startsWith(HEADER) && zip.read() == -1);
            String project = header.getName().substring(HEADER.length());
            Stream s = new Stream(project, progress);
            require(expected == null || project.equals(expected));
            Path dest = projects.resolve(project);
            if (mode != Mode.VERIFY) {
                require(!Files.isSymbolicLink(projects) && !Files.isSymbolicLink(dest));
                if (mode == Mode.IMPORT) {
                    if (Files.exists(dest, SAFE)) throw new FileAlreadyExistsException(project);
                    Files.createDirectories(projects);
                    stage = Files.createTempDirectory(projects, ".transfer-");
                }
            }
            Map<String, Object> prefs = new HashMap<>();
            while (true) {
                ZipEntry entry = zip.getNextEntry();
                require(entry != null);
                String name = entry.getName();
                if (END.equals(name)) break;
                require(allowed(project, name));
                Path file = (stage != null ? stage : dest).resolve(name);
                ByteArrayOutputStream text = ini(name) ? new ByteArrayOutputStream() : null;
                if (stage != null) Files.createDirectories(file.getParent());
                if (mode == Mode.COMPARE || mode == Mode.COMPARE_CARDS) {
                    for (Path p = file; !p.equals(dest); p = p.getParent()) require(!Files.isSymbolicLink(p));
                }
                byte[] hash;
                try (OutputStream out = text != null ? text : stage == null ? null :
                        new BufferedOutputStream(Files.newOutputStream(file, StandardOpenOption.CREATE_NEW))) {
                    hash = s.copy(name, zip, out);
                }
                if (text != null) {
                    byte[] bytes = text.toByteArray();
                    require(Arrays.equals(bytes, clean(name, bytes, prefs)));
                    if (stage != null) Files.write(file, bytes, StandardOpenOption.CREATE_NEW);
                }
                boolean card = name.matches("userdata(-lcs)?/mc[01](_scm[0-9a-fA-F]+)?/.+");
                if (card) s.summary.cardFiles++;
                if (mode == Mode.COMPARE_CARDS ? card : mode != Mode.VERIFY) s.checkFile(file, hash);
            }
            byte[] sum = new byte[64];
            new DataInputStream(zip).readFully(sum);
            s.summary.hash = hex(s.total.digest());
            require(s.summary.files > 0 && s.summary.hash.equals(new String(sum, StandardCharsets.US_ASCII))
                    && zip.read() == -1 && zip.getNextEntry() == null);
            if (stage != null) {
                zip.close(); // fail on a provider read/close error before publishing anything
                Files.move(stage, dest);
                stage = null;
                try {
                    if (!prefs.isEmpty()) touch.restore(project, prefs);
                } catch (IOException | RuntimeException failure) {
                    remove(dest);
                    throw failure;
                }
            }
            return s.summary;
        } finally {
            if (stage != null) remove(stage);
        }
    }
}
