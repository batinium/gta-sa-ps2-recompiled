// [android] Each project has its own SDL processes. The library and transfer screens keep the unscoped app context.
package io.github.batinium.sarecomp;

import android.app.Application;
import android.content.Context;
import android.content.ContextWrapper;
import android.content.SharedPreferences;

import java.io.File;

public final class ProjectApplication extends Application {
    @Override
    protected void attachBaseContext(Context base) {
        super.attachBaseContext(scoped(base));
        if (BuildConfig.UNIFIED) {
            // All launcher and game processes see the same private, non-backed-up library.
            // A title still gets its own data, settings and save folders via ProjectContext.
            try {
                File library = new File(base.getNoBackupFilesDir(), "DiscTailor");
                android.system.Os.setenv("DT_SHARED_ROOT", library.getAbsolutePath(), true);
                if (BuildConfig.APPLICATION_ID.endsWith(".preview") || !getProcessName().endsWith(":library"))
                    android.system.Os.setenv("SA_UPDATE_CHECK", "0", true);
            } catch (android.system.ErrnoException error) {
                throw new IllegalStateException("Cannot open the DiscTailor library", error);
            }
        }
    }

    // SDL obtains these directories from the activity. Background workers also use the application context.
    static Context scoped(Context base) {
        if (!BuildConfig.UNIFIED || base instanceof ProjectContext)
            return base;
        String process = getProcessName();
        String suffix = process.substring(process.lastIndexOf(':') + 1);
        switch (suffix) {
            case "sa": case "sa_game": case "sa_build": case "sa_probe":
                return new ProjectContext(base, "sa");
            case "stories": case "stories_game": case "stories_build": case "stories_probe":
                return new ProjectContext(base, "stories");
            default:
                return base;
        }
    }

    private static final class ProjectContext extends ContextWrapper {
        private final String project;

        ProjectContext(Context base, String project) {
            super(base);
            this.project = project;
        }

        private File directory(File base) {
            if (base == null)
                return null;
            File dir = new File(base, "projects/" + project);
            if (!dir.isDirectory() && !dir.mkdirs() && !dir.isDirectory())
                throw new IllegalStateException("Cannot open the project's folder");
            return dir;
        }

        @Override public File getFilesDir() { return directory(super.getFilesDir()); }
        @Override public File getCacheDir() { return directory(super.getCacheDir()); }
        private File external(File dir) {
            try {
                return directory(dir);
            } catch (IllegalStateException ignored) {
                return null; // removable or read-only storage unavailable
            }
        }

        @Override public File getExternalFilesDir(String type) { return external(super.getExternalFilesDir(type)); }

        @Override
        public File[] getExternalFilesDirs(String type) {
            File[] dirs = super.getExternalFilesDirs(type).clone();
            for (int i = 0; i < dirs.length; ++i)
                dirs[i] = external(dirs[i]);
            return dirs;
        }

        @Override
        public SharedPreferences getSharedPreferences(String name, int mode) {
            return super.getSharedPreferences(project + "_" + name, mode);
        }
    }
}
