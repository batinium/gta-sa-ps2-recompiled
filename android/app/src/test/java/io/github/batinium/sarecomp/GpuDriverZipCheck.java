// [android] A plain-JVM check of the custom GPU driver package import (GpuDriverZip), no Android or JUnit:
//
//   python3 tools/android.py device-check
//
// A good package is imported (also with its top folder, also replacing an older copy); every way a package can be wrong is
// refused and leaves nothing behind: folders and "..", absolute and backslash names, a name twice (also in another case),
// too many files, one file or the whole package too big, no meta.json or one that is not JSON / has no name / names a missing
// or non-.so library / is a newer format / needs a newer Android, a .so that is not a 64-bit ARM shared object (x86-64, 32-bit
// ARM, an executable, a text file renamed), control characters in a name.
package io.github.batinium.sarecomp;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.LinkedHashMap;
import java.util.Map;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

public final class GpuDriverZipCheck {
    private static int failures, checks;

    private static void check(boolean ok, String what) {
        checks++;
        if (!ok) {
            failures++;
            System.out.println("FAIL " + what);
        }
    }

    private static byte[] elf(int cls, int type, int machine, int size) {
        byte[] b = new byte[size];
        b[0] = 0x7F; b[1] = 'E'; b[2] = 'L'; b[3] = 'F';
        b[4] = (byte) cls; // 2: 64-bit
        b[5] = 1;          // little-endian
        b[16] = (byte) type;
        b[18] = (byte) machine;
        b[19] = (byte) (machine >> 8);
        return b;
    }

    private static byte[] goodSo() {
        return elf(2, 3, 183, 5000);
    }

    private static String meta(String extra) {
        return "{\"schemaVersion\":1,\"name\":\"Mesa Turnip\",\"description\":\"A test\",\"author\":\"x\",\"packageVersion\":\"1\","
                + "\"vendor\":\"Mesa\",\"driverVersion\":\"v24.3.0\",\"minApi\":29,\"libraryName\":\"libvulkan_freedreno.so\"" + extra + "}";
    }

    private static byte[] zip(Object... pairs) throws IOException {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        try (ZipOutputStream z = new ZipOutputStream(out)) {
            for (int i = 0; i < pairs.length; i += 2) {
                z.putNextEntry(new ZipEntry((String) pairs[i]));
                Object v = pairs[i + 1];
                z.write(v instanceof String ? ((String) v).getBytes(StandardCharsets.UTF_8) : (byte[]) v);
                z.closeEntry();
            }
        }
        return out.toByteArray();
    }

    private static GpuDriverZip.Result run(byte[] zip, File root, int sdk) {
        return GpuDriverZip.importStream(new ByteArrayInputStream(zip), root, sdk);
    }

    private static void refused(String what, byte[] zip, File root, String mustSay) {
        File before = new File(root, "snapshot");
        String[] names = root.list();
        GpuDriverZip.Result r = run(zip, root, 34);
        check(r.error != null, what + ": refused");
        check(r.error == null || r.error.toLowerCase().contains(mustSay.toLowerCase()), what + ": says \"" + mustSay + "\" (said: " + r.error + ")");
        String[] after = root.list();
        check(java.util.Arrays.equals(names, after), what + ": changes nothing in the folder (" + java.util.Arrays.toString(after) + ")");
        if (before.exists())
            before.delete();
    }

    public static void main(String[] args) throws Exception {
        File root = Files.createTempDirectory("gpudrivers").toFile();
        root = new File(root, "gpu_drivers");

        // ---- good packages
        GpuDriverZip.Result r = run(zip("meta.json", meta(""), "libvulkan_freedreno.so", goodSo(), "readme.txt", "hello"), root, 34);
        check(r.error == null && "mesa-turnip-v24.3.0".equals(r.id), "a good package imports, id " + r.id + " (" + r.error + ")");
        check(r.dir != null && new File(r.dir, "libvulkan_freedreno.so").isFile() && new File(r.dir, "meta.json").isFile(), "its library and meta.json are in the folder");
        check(r.dir != null && !new File(r.dir, "readme.txt").exists(), "other files are not kept");
        check(r.meta != null && r.meta.minApi == 29 && r.meta.author.equals("x"), "meta.json read");
        r = run(zip("Turnip/meta.json", meta(""), "Turnip/libvulkan_freedreno.so", goodSo()), root, 34);
        check(r.error == null && r.dir != null && new File(r.dir, "meta.json").isFile(), "a package zipped with its folder: the folder is dropped (" + r.error + ")");
        File[] kids = root.listFiles();
        check(kids != null && kids.length == 1, "the second import replaced the first (" + (kids == null ? 0 : kids.length) + " folders)");
        r = run(zip("meta.json", meta(",\"vendor\":\"Nvidia\""), "libvulkan_freedreno.so", goodSo()), root, 34);
        check(r.error == null && !r.warnings.isEmpty(), "a vendor that is not Qualcomm / Mesa is a warning, not a refusal");

        File good = new File(root, "mesa-turnip-v24.3.0");
        long stamp = new File(good, "meta.json").length();

        // ---- names
        refused("a path with ..", zip("meta.json", meta(""), "../evil.so", goodSo()), root, "leaves its folder");
        refused("a path with .. inside", zip("meta.json", meta(""), "a/../../evil.so", goodSo()), root, "leaves its folder");
        refused("an absolute path", zip("meta.json", meta(""), "/data/evil.so", goodSo()), root, "from the root");
        refused("a backslash path", zip("meta.json", meta(""), "a\\evil.so", goodSo()), root, "unusual");
        refused("a drive letter", zip("meta.json", meta(""), "C:evil.so", goodSo()), root, "unusual");
        refused("folders inside folders", zip("meta.json", meta(""), "a/b/c.so", goodSo()), root, "folders inside");
        refused("a name twice in another case", zip("meta.json", meta(""), "libvulkan_freedreno.so", goodSo(), "LIBVULKAN_FREEDRENO.SO", goodSo()), root, "twice");
        refused("a control character in a name", zip("meta.json", meta(""), "a\u0001.so", goodSo()), root, "unusual");

        // ---- meta.json
        refused("no meta.json", zip("libvulkan_freedreno.so", goodSo()), root, "no meta.json");
        refused("meta.json that is not JSON", zip("meta.json", "name: Turnip", "libvulkan_freedreno.so", goodSo()), root, "meta.json");
        refused("meta.json with no name", zip("meta.json", "{\"libraryName\":\"libvulkan_freedreno.so\"}", "libvulkan_freedreno.so", goodSo()), root, "no name");
        refused("a library that is not in the zip", zip("meta.json", meta(""), "other.so", goodSo()), root, "no libvulkan_freedreno.so");
        refused("a library that is not .so", zip("meta.json", meta("").replace("libvulkan_freedreno.so", "driver.bin"), "driver.bin", goodSo()), root, "not a .so");
        refused("a library name with a folder", zip("meta.json", meta("").replace("libvulkan_freedreno.so", "../x.so"), "x.so", goodSo()), root, "not a .so");
        refused("a newer meta.json format", zip("meta.json", meta("").replace("\"schemaVersion\":1", "\"schemaVersion\":2"), "libvulkan_freedreno.so", goodSo()), root, "newer format");
        refused("a driver for a newer Android", zip("meta.json", meta("").replace("\"minApi\":29", "\"minApi\":99"), "libvulkan_freedreno.so", goodSo()), root, "API 99");
        refused("a text with control characters", zip("meta.json", meta("").replace("A test", "A\\u0001test"), "libvulkan_freedreno.so", goodSo()), root, "control");
        StringBuilder longName = new StringBuilder();
        for (int i = 0; i < 200; i++)
            longName.append('x');
        refused("a name that is too long", zip("meta.json", meta("").replace("Mesa Turnip", longName), "libvulkan_freedreno.so", goodSo()), root, "longer than");

        // ---- the library
        refused("an x86-64 library", zip("meta.json", meta(""), "libvulkan_freedreno.so", elf(2, 3, 62, 5000)), root, "ARM64");
        refused("a 32-bit ARM library", zip("meta.json", meta(""), "libvulkan_freedreno.so", elf(1, 3, 40, 5000)), root, "ARM64");
        refused("an executable (ET_EXEC)", zip("meta.json", meta(""), "libvulkan_freedreno.so", elf(2, 2, 183, 5000)), root, "ARM64");
        refused("a text file named .so", zip("meta.json", meta(""), "libvulkan_freedreno.so", "this is not a library at all, just text"), root, "ARM64");
        refused("an empty library", zip("meta.json", meta(""), "libvulkan_freedreno.so", new byte[0]), root, "ARM64");

        // ---- sizes
        Object[] many = new Object[2 * 70];
        for (int i = 0; i < 70; i++) {
            many[2 * i] = "f" + i + ".txt";
            many[2 * i + 1] = "x";
        }
        refused("more than 64 files", zip(many), root, "64 files");
        byte[] zeros = new byte[1 << 20];
        ByteArrayOutputStream big = new ByteArrayOutputStream();
        try (ZipOutputStream z = new ZipOutputStream(big)) {
            z.putNextEntry(new ZipEntry("meta.json"));
            z.write(meta("").getBytes(StandardCharsets.UTF_8));
            z.closeEntry();
            z.putNextEntry(new ZipEntry("huge.bin"));
            for (int i = 0; i < 130; i++)
                z.write(zeros);
            z.closeEntry();
        }
        refused("one file over 128 MB", big.toByteArray(), root, "128 MB");
        big.reset();
        try (ZipOutputStream z = new ZipOutputStream(big)) {
            for (int k = 0; k < 3; k++) {
                z.putNextEntry(new ZipEntry("part" + k + ".bin"));
                for (int i = 0; i < 100; i++)
                    z.write(zeros);
                z.closeEntry();
            }
        }
        refused("more than 256 MB in all", big.toByteArray(), root, "256 MB");
        StringBuilder hugeMeta = new StringBuilder("{\"name\":\"x\",\"libraryName\":\"a.so\",\"description\":\"");
        for (int i = 0; i < 70000; i++)
            hugeMeta.append('y');
        hugeMeta.append("\"}");
        refused("a meta.json over 64 KB", zip("meta.json", hugeMeta.toString(), "a.so", goodSo()), root, "64 KB");
        refused("not a zip at all", "this is not a zip".getBytes(StandardCharsets.UTF_8), root, "no meta.json");

        check(new File(good, "meta.json").length() == stamp, "the imported driver is untouched by every refused import");
        String[] left = root.list();
        boolean clean = left != null;
        if (left != null)
            for (String n : left)
                clean &= !n.endsWith(".part") && !n.endsWith(".old");
        check(clean, "no temporary folder is left behind: " + java.util.Arrays.toString(left));

        // ---- FlatJson, GpuDriverZip helpers
        Map<String, Object> o = FlatJson.parse("﻿{\"a\": 1, \"b\": \"x\\u0041\\n\", \"c\": [1,{\"d\":2}], \"e\": {\"f\": true}, \"g\": null, \"h\": -2.5e1}");
        check(Long.valueOf(1).equals(o.get("a")) && "xA\n".equals(o.get("b")) && o.get("c") == null && Double.valueOf(-25.0).equals(o.get("h")) || Long.valueOf(-25).equals(o.get("h")), "FlatJson reads numbers, strings with escapes, skips nested values");
        for (String bad : new String[] {"", "[]", "{", "{\"a\":}", "{\"a\" 1}", "{\"a\":1,}", "{\"a\":1} x", "{\"a\":\"x}"}) {
            boolean threw = false;
            try {
                FlatJson.parse(bad);
            } catch (IllegalArgumentException e) {
                threw = true;
            }
            check(threw, "FlatJson refuses " + bad);
        }
        Map<String, String> ids = new LinkedHashMap<>();
        GpuDriverZip.Meta m = new GpuDriverZip.Meta();
        m.name = "Mesa Turnip / Adreno 8xx!";
        m.driverVersion = "v25.1";
        ids.put("mesa-turnip-adreno-8xx-v25.1", GpuDriverZip.idFor(m));
        m.name = "..";
        m.driverVersion = "";
        ids.put("driver", GpuDriverZip.idFor(m));
        for (Map.Entry<String, String> e : ids.entrySet())
            check(e.getKey().equals(e.getValue()), "folder name " + e.getKey() + " (got " + e.getValue() + ")");

        System.out.println(checks + " checks, " + failures + " failed");
        if (failures > 0)
            System.exit(1);
    }
}
