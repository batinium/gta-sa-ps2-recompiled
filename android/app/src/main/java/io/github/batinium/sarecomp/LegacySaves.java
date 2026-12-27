// [android] A local picker result may not seek. Give the library's native saves
// importer a private bounded copy and remove it on every exit.
package io.github.batinium.sarecomp;

import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.file.FileAlreadyExistsException;
import java.nio.file.Files;
import java.nio.file.Path;

final class LegacySaves {
    private LegacySaves() {}

    // Loaded by LibraryActivity in this process. Never start another SDL instance.
    private static native String nativeImportSavesOnly(String staged, boolean install);

    static String read(InputStream source, Path files, boolean install, MigrationArchive.Progress progress) throws IOException {
        synchronized (MigrationArchive.class) {
            Path staged = Files.createTempFile(files, ".picked-saves-", ".zip");
            try {
                try (OutputStream out = Files.newOutputStream(staged)) {
                    byte[] buffer = new byte[65536];
                    long total = 0;
                    for (int n; (n = source.read(buffer)) != -1;) {
                        total += n;
                        if (total > (64L << 20)) throw new IOException("Save ZIP is too large");
                        out.write(buffer, 0, n);
                        progress.update(1, total);
                    }
                }
                String result = nativeImportSavesOnly(staged.toString(), install);
                if (result == null) throw new IOException("Invalid save backup");
                if (result.isEmpty()) throw new FileAlreadyExistsException("memory card");
                return result;
            } catch (UnsatisfiedLinkError missing) {
                throw new IOException("Reopen DiscTailor to load its saves importer", missing);
            } finally {
                Files.deleteIfExists(staged);
            }
        }
    }
}
