// [android] Native phone_build uses fixed filenames. Keep one set of names per project without copying executables.
package io.github.batinium.sarecomp;

import android.content.Context;

import java.io.File;
import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;

final class BuildPrograms implements AutoCloseable {
    private static final String[] NAMES = {"ps2recomp", "ps2analyzer", "main", "sa_buildmalloc"};
    private final Path aliases;
    final String directory;

    static boolean toolsCarried(Context a) {
        if (a == null)
            return false;
        try {
            a.getAssets().open(ProjectRuntime.asset("phonebuild/tools.txt")).close();
            return true;
        } catch (IOException e) {
            return false;
        }
    }

    static boolean available(Context context) {
        String dir = context.getApplicationInfo().nativeLibraryDir;
        if (!ProjectRuntime.STORIES)
            return new File(dir, "libps2recomp.so").isFile();
        for (String name : NAMES)
            if (!new File(dir, "libstories_" + name + ".so").isFile())
                return false;
        try (java.io.InputStream kit = context.getAssets().open(ProjectRuntime.asset("phonebuild/kit.tar"))) {
            return kit.read() >= 0;
        } catch (IOException e) {
            return false;
        }
    }

    BuildPrograms(Context context) throws IOException {
        String dir = context.getApplicationInfo().nativeLibraryDir;
        if (!ProjectRuntime.STORIES) {
            aliases = null;
            directory = dir;
            return;
        }
        if (!available(context))
            throw new IOException("No Stories build tools");
        aliases = Files.createTempDirectory(context.getCacheDir().toPath(), "build-tools-");
        directory = aliases.toString();
        try {
            for (String name : NAMES)
                Files.createSymbolicLink(aliases.resolve("lib" + name + ".so"), new File(dir, "libstories_" + name + ".so").toPath());
        } catch (IOException | RuntimeException e) {
            close();
            throw e;
        }
    }

    @Override
    public void close() throws IOException {
        if (aliases != null) {
            for (String name : NAMES)
                Files.deleteIfExists(aliases.resolve("lib" + name + ".so"));
            Files.deleteIfExists(aliases);
        }
    }
}
