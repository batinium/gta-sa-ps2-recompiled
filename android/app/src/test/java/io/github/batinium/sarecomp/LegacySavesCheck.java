// Synthetic ZIP fixtures following launcher/model/saves_native.cpp and tools/saves_native_check.py.
// No disc, private save, or Android process is needed.
package io.github.batinium.sarecomp;

import java.io.*;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.nio.file.*;
import java.util.*;
import java.util.zip.*;

public final class LegacySavesCheck {
    private static final String SA = "BASLUS-20946GTA50000/", LCS = "BASLUS-21423GTA30001/", VCS = "BASLUS-21590GTA40001/";
    private static final String SLOT = "1  Into the Country.b", LIBERTY = "1%3A In the beginning%2E%2E%2E", VICE = "1 Soldier";
    private static int checks;

    private static byte[] text(String s) { return s.getBytes(StandardCharsets.UTF_8); }

    private static byte[] save(String id, boolean quick) {
        int size = id.equals("sa") ? 202752 : id.equals("lcs") ? 102400 : 98304;
        byte[] trailer = quick ? text("\n" + id.toUpperCase(Locale.ROOT) + "-QUICKSAVE 1\nkind=auto\ntime=100\n") : new byte[0];
        ByteBuffer b = ByteBuffer.allocate(size + trailer.length).order(ByteOrder.LITTLE_ENDIAN);
        if (id.equals("sa")) b.put(text("BLOCK")).putInt(0x641DDC4C);
        else b.put(text("SIMP"));
        int sum = 0;
        for (int i = 0; i < size - 4; ++i) sum += b.get(i) & 255;
        b.position(size - 4);
        b.putInt(sum).put(trailer);
        return b.array();
    }

    private static byte[] zip(Object... pairs) throws IOException {
        ByteArrayOutputStream bytes = new ByteArrayOutputStream();
        try (ZipOutputStream zip = new ZipOutputStream(bytes)) {
            for (int i = 0; i < pairs.length; i += 2) {
                ZipEntry entry = new ZipEntry((String) pairs[i]);
                byte[] data = (byte[]) pairs[i + 1];
                if (data.length <= 64) { // native exports store small items uncompressed
                    CRC32 crc = new CRC32();
                    crc.update(data);
                    entry.setMethod(ZipEntry.STORED);
                    entry.setSize(data.length);
                    entry.setCrc(crc.getValue());
                }
                zip.putNextEntry(entry);
                zip.write(data);
                zip.closeEntry();
            }
        }
        return bytes.toByteArray();
    }

    private static void check(boolean condition) {
        if (!condition) throw new AssertionError("check " + (checks + 1));
        ++checks;
    }

    private static String transfer(Path base, byte[] zip, boolean install) throws IOException {
        return LegacySaves.read(new ByteArrayInputStream(zip), base, install, (n, b) -> {});
    }

    private static void refuse(Path base, byte[] zip) throws IOException {
        try { transfer(base, zip, true); }
        catch (IOException expected) { ++checks; return; }
        throw new AssertionError("unexpected success " + checks);
    }

    public static void main(String[] args) throws IOException {
        Path base = Files.createTempDirectory(Path.of(args[0]), "legacy-");
        if (args.length < 2 || !"--jni".equals(args[1])) {
            // No SDL or library loaded. A missing importer must fail closed and
            // the picker copy must disappear even if the document read fails.
            refuse(base, new byte[]{1, 2, 3});
            try {
                LegacySaves.read(new InputStream() {
                    @Override public int read() throws IOException { throw new IOException("picker closed"); }
                }, base, false, (n, b) -> {});
                throw new AssertionError("accepted interrupted picker");
            } catch (IOException expected) { checks++; }
            try (var leftovers = Files.list(base)) { check(leftovers.count() == 0); }
            System.out.println("Picker cleanup checks passed: " + checks);
            return;
        }
        // Optional host JNI fixture links the Android entry point with saves_native.cpp.
        System.loadLibrary("legacy_saves_check");
        Path projects = base.resolve("projects");
        Path sa = projects.resolve("sa/userdata/mc0"), lcs = projects.resolve("stories/userdata-lcs/mc0"),
                vcs = projects.resolve("stories/userdata/mc0");
        byte[] slot = save("sa", false), first = save("lcs", false), second = save("vcs", false);
        byte[] quick = save("sa", true);
        byte[] saZip = zip(SA + "icon.sys", text("PS2D"), SA + SLOT, slot,
                SA + ".ps2x-order", text("icon.sys\n" + SLOT + "\n"), "quicksaves/auto-20261226-090000.sav", quick,
                "playtime.json", text("{\"seconds\":100}"));
        byte[] both = zip("lcs/mc0/" + LCS + LIBERTY, first, "lcs/mc0/" + LCS + ".ps2x-order", text(LIBERTY + "\n"),
                "vcs/mc0/" + VCS + VICE, second, "vcs/mc0/quicksaves/q1.sav", save("vcs", true), "README.txt", text("Backup"));
        check(transfer(base, saZip, false).contains("San Andreas"));
        check(transfer(base, both, false).contains("Vice City Stories"));
        check(!Files.exists(projects));

        byte[] corrupt = first.clone();
        corrupt[300] ^= 1;
        refuse(base, zip(LCS + LIBERTY, corrupt));
        byte[] pc = slot.clone();
        ByteBuffer.wrap(pc).order(ByteOrder.LITTLE_ENDIAN).putInt(5, 0x35DA8175);
        refuse(base, zip(SA + SLOT, pc));
        check(transfer(base, zip(SA + ".ps2x-order", text(""), "quicksaves/q.sav", quick), false).contains("San Andreas"));
        check(transfer(base, zip("mc0/" + SA + SLOT, slot, "backup.json", text("{}")), false).contains("San Andreas"));
        check(transfer(base, zip(VCS + VICE, second, VCS + "vcsicon.ico", text("ICO")), false).contains("Vice City Stories"));
        refuse(base, zip("lcs/mc0/" + VCS + VICE, second));
        refuse(base, zip(LCS + LIBERTY, second));
        refuse(base, zip(SA + SLOT, slot, "quicksaves/q.sav", save("vcs", true)));
        refuse(base, zip(SA + SLOT, slot, "../unsafe", text("x")));
        refuse(base, zip(SA + SLOT, slot, "sa.ini", text("x")));
        refuse(base, zip(SA + SLOT, slot, SA + "1  Other.b", slot));
        refuse(base, zip(SA + SLOT, slot, SA + ".ps2x-order", text("../sa.ini")));
        refuse(base, zip(SA + SLOT, slot, SA + "loader.so", text("x")));
        refuse(base, zip("playtime.json", text("{}")));
        refuse(base, Arrays.copyOf(both, both.length - 30));
        check(!Files.exists(projects));

        Files.createDirectories(sa);
        Files.writeString(projects.resolve("sa/sa.ini"), "keep=1");
        Files.writeString(sa.resolveSibling("playtime.json"), "keep");
        Files.write(base.resolve("original.zip"), saZip);
        check(transfer(base, saZip, true).contains("San Andreas"));
        check(Arrays.equals(slot, Files.readAllBytes(sa.resolve(SA + SLOT))));
        check(Arrays.equals(quick, Files.readAllBytes(sa.resolve("quicksaves/auto-20261226-090000.sav"))));
        check(Files.readString(sa.resolve(SA + ".ps2x-order")).equals("icon.sys\n" + SLOT + "\n"));
        check(Files.readString(projects.resolve("sa/sa.ini")).equals("keep=1"));
        check(Files.readString(sa.resolveSibling("playtime.json")).equals("keep"));
        check(Arrays.equals(saZip, Files.readAllBytes(base.resolve("original.zip"))));
        refuse(base, saZip);

        Files.createDirectories(vcs);
        Files.writeString(vcs.resolve("existing"), "old slot");
        refuse(base, both);
        check(!Files.exists(lcs));
        check(Files.readString(vcs.resolve("existing")).equals("old slot"));
        check(transfer(base, zip(LCS + LIBERTY, first), true).contains("Liberty City"));
        check(Arrays.equals(first, Files.readAllBytes(lcs.resolve(LCS + LIBERTY))));
        check(Files.readString(vcs.resolve("existing")).equals("old slot"));

        Path fresh = Files.createDirectory(base.resolve("fresh"));
        String result = transfer(fresh, both, true);
        check(result.contains("Liberty City Stories") && result.contains("Vice City Stories"));
        check(Arrays.equals(first, Files.readAllBytes(fresh.resolve(base.relativize(lcs)).resolve(LCS + LIBERTY))));
        check(Arrays.equals(second, Files.readAllBytes(fresh.resolve(base.relativize(vcs)).resolve(VCS + VICE))));
        Path old = Files.createDirectory(base.resolve("old"));
        check(transfer(old, zip("vcs/mc0/" + VCS + VICE, second, "README.txt", text("Backup of the memory cards")), true)
                .contains("Vice City Stories"));
        check(!Files.exists(old.resolve(base.relativize(lcs))));
        Path linked = Files.createDirectory(base.resolve("linked"));
        Files.createSymbolicLink(linked.resolve("projects"), fresh.resolve("projects"));
        refuse(linked, saZip);
        check(!Files.exists(fresh.resolve("projects/sa")));
        System.out.println("Legacy saves checks passed: " + checks);
    }
}
