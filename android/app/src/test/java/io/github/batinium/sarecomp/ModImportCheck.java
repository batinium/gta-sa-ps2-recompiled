// [android] A plain-JVM check of the Java half of picking a mod (ModImport), no Android or JUnit:
//
//   python3 tools/android.py mods-check
//
// The capped copy stops and deletes a file over the cap; a picked name loses its folders.
package io.github.batinium.sarecomp;

import java.io.ByteArrayInputStream;
import java.io.File;
import java.nio.file.Files;

public final class ModImportCheck {
    private static int failures, checks;

    private static void check(boolean ok, String what) {
        checks++;
        if (!ok) {
            failures++;
            System.out.println("FAIL " + what);
        }
    }

    public static void main(String[] args) throws Exception {
        File dir = Files.createTempDirectory("modimport").toFile();
        File out = new File(dir, "a.bin");
        byte[] data = new byte[300000];
        data[12345] = 7;
        check(ModImport.copyCapped(new ByteArrayInputStream(data), out, 1 << 20) == null, "copy under the cap");
        check(out.length() == data.length && Files.readAllBytes(out.toPath())[12345] == 7, "copied byte for byte");
        String err = ModImport.copyCapped(new ByteArrayInputStream(data), out, 1000);
        check(err != null && err.contains("larger than"), "over the cap: " + err);
        check(!out.exists(), "the partial copy is deleted");
        check(ModImport.copyCapped(new ByteArrayInputStream(new byte[0]), out, 10) == null && out.length() == 0, "an empty file");

        check(ModImport.displayName("cars/Cool Car.zip", 1).equals("Cool Car.zip"), "folders dropped");
        check(ModImport.displayName("..", 2).equals("mod-2") && ModImport.displayName(null, 3).equals("mod-3"), "unusable names");
        check(ModImport.displayName("a\\b\\c.cs", 1).equals("c.cs"), "backslashes");

        //noinspection ResultOfMethodCallIgnored
        out.delete();
        //noinspection ResultOfMethodCallIgnored
        dir.delete();
        System.out.println("ModImportCheck: " + (checks - failures) + " passed, " + failures + " failed");
        System.exit(failures == 0 ? 0 : 1);
    }
}
