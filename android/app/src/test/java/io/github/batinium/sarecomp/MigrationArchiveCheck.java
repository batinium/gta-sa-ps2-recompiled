// [android] JVM-only checks. The input folder is a new temporary directory.
package io.github.batinium.sarecomp;

import java.io.*;
import java.nio.file.*;
import java.util.*;
import java.util.zip.*;

public final class MigrationArchiveCheck {
    private static int checks;
    private static void check(boolean value) {
        if (!value) throw new AssertionError("check " + (checks + 1));
        checks++;
    }

    private static void add(Path base, String name, String content) throws IOException {
        Path f = base.resolve(name);
        Files.createDirectories(f.getParent());
        Files.writeString(f, content);
    }

    private static byte[] fixture(Path source, String project) throws IOException {
        ByteArrayOutputStream bytes = new ByteArrayOutputStream();
        MigrationArchive.write(source, project, Map.of("size", 120, "haptics", true, "account", "skip"),
                bytes, (n, b) -> {});
        return bytes.toByteArray();
    }

    private static MigrationArchive.Summary read(Path out, byte[] bytes, String id, MigrationArchive.Mode mode) throws IOException {
        return MigrationArchive.read(new ByteArrayInputStream(bytes), out, id, mode, (n, b) -> {},
                (project, prefs) -> check(prefs.equals(Map.of("size", 120, "haptics", true))));
    }

    private interface Operation { void run() throws IOException; }
    private static void reject(Operation op) throws IOException {
        try { op.run(); } catch (IOException expected) { checks++; return; }
        throw new AssertionError("accepted invalid data");
    }

    private static byte[] replace(byte[] bytes, String target) throws IOException {
        ByteArrayOutputStream result = new ByteArrayOutputStream();
        try (ZipInputStream src = new ZipInputStream(new ByteArrayInputStream(bytes));
                ZipOutputStream zip = new ZipOutputStream(result)) {
            for (ZipEntry e; (e = src.getNextEntry()) != null;) {
                boolean change = e.getName().equals("userdata/mc0/slot");
                zip.putNextEntry(new ZipEntry(change ? target : e.getName()));
                if (change) zip.write('X'); else src.transferTo(zip);
                zip.closeEntry();
            }
        }
        return result.toByteArray();
    }

    public static void main(String[] args) throws IOException {
        Path dir = Files.createTempDirectory(Path.of(args[0]), "mobile-");
        Path source = dir.resolve("old"), out = dir.resolve("projects");
        String raw = "iso=content://provider/file\niso.lcs=stale\nnet.id=old\napi_token=hidden\nsize=123\n";
        for (String p : List.of("sa.ini", "vcs.ini")) add(source, p, raw);
        add(source, "userdata/mc0/slot", "VCS");
        add(source, "userdata/mc0/.ps2x-order", "slot");
        add(source, "userdata-lcs/mc0/slot", "LCS");
        add(source, "userdata-lcs/metadata/playtime/lcs/sessions/session-1/time.json", "{\"seconds\":15}");
        add(source, "userdata/playtime.json", "{\"seconds\":100}");
        add(source, "userdata/touch_controls.json", "{}");
        add(source, "userdata/mods/vehicle/blue.dff", "blue");
        add(source, "userdata/mods/vehicle/bad.so", "bad");
        add(source, "userdata/mods/_install/install.zip", "never");
        add(source, "pack/lcs/libgame.so", "never");
        add(source, "userdata/credentials", "never");
        add(source, "env.txt", "never");
        byte[] stories = fixture(source, "stories"), sa = fixture(source, "sa");
        MigrationArchive.Mode load = MigrationArchive.Mode.IMPORT;
        MigrationArchive.Summary verified = read(out, stories, null, MigrationArchive.Mode.VERIFY);
        check(!Files.exists(out));
        reject(() -> read(out, stories, "sa", load));
        for (String path : List.of("userdata/mc0/slot", "userdata/mc0/../slot", "../unsafe", "env.txt",
                "pack/lcs/libgame.so", "userdata/mods/active.txt", "userdata/mc0/SLOT/..", "/outside"))
            reject(() -> read(out, replace(stories, path), null, load));
        reject(() -> read(out, Arrays.copyOf(stories, stories.length / 2), null, load));
        check(!Files.exists(out.resolve("stories")));
        reject(() -> MigrationArchive.read(new ByteArrayInputStream(stories), out, null, load, (n, b) -> {},
                (project, prefs) -> { throw new IOException("preferences failed"); }));
        try (var files = Files.list(out)) { check(files.count() == 0); }
        check(read(out, stories, "stories", load).hash.equals(verified.hash));
        check(read(out, stories, null, MigrationArchive.Mode.COMPARE).hash.equals(verified.hash));
        check(read(out, sa, "sa", load).mods == 1);
        Path dest = out.resolve("stories");
        for (String p : List.of("userdata/mc0/slot", "userdata/mc0/.ps2x-order", "userdata-lcs/mc0/slot",
                "userdata-lcs/metadata/playtime/lcs/sessions/session-1/time.json", "userdata/playtime.json",
                "userdata/touch_controls.json"))
            check(Files.readString(dest.resolve(p)).equals(Files.readString(source.resolve(p))));
        for (String p : List.of("userdata/mods", "userdata/credentials", "pack", "env.txt", "sa.ini"))
            check(!Files.exists(dest.resolve(p)));
        check(!Files.exists(out.resolve("sa/userdata-lcs")));
        check(Files.readString(dest.resolve("userdata/migrated-mods/vehicle/blue.dff")).equals("blue"));
        check(!Files.exists(dest.resolve("userdata/migrated-mods/vehicle/bad.so")));
        check(Files.readString(dest.resolve("vcs.ini")).equals("size=123\n"));
        check(Files.readString(source.resolve("vcs.ini")).equals(raw));
        add(dest, "vcs.ini", "size=321");
        check(read(out, stories, null, MigrationArchive.Mode.COMPARE_CARDS).cardFiles == 3);
        add(dest, "userdata/mc0/slot", "changed");
        reject(() -> read(out, stories, null, MigrationArchive.Mode.COMPARE_CARDS));
        reject(() -> read(out, stories, null, load));
        reject(() -> read(out, stories, null, MigrationArchive.Mode.COMPARE));
        check(Files.readString(dest.resolve("userdata/mc0/slot")).equals("changed"));
        check(Files.readString(source.resolve("userdata/mc0/slot")).equals("VCS"));
        Files.createSymbolicLink(source.resolve("userdata/mc0/link"), source.resolve("env.txt"));
        reject(() -> fixture(source, "sa"));
        System.out.println("Migration archive checks passed: " + checks);
    }
}
