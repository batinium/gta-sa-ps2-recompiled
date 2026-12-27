// [android] Runtime choices are fixed by private manifest components, never by an external path or library name.
package io.github.batinium.sarecomp;

import android.app.Application;
import android.content.Context;
import android.content.Intent;
import android.system.ErrnoException;
import android.system.Os;

import java.io.File;

final class ProjectRuntime {
    private ProjectRuntime() {}

    private static final String PROCESS = BuildConfig.UNIFIED ? Application.getProcessName() : "";
    static final boolean STORIES = BuildConfig.UNIFIED && (PROCESS.endsWith(":stories")
            || PROCESS.endsWith(":stories_game") || PROCESS.endsWith(":stories_build") || PROCESS.endsWith(":stories_probe"));
    static final String ID = STORIES ? "stories" : BuildConfig.GAME_ID;
    static final String LABEL = STORIES ? "GTA Stories Recompiled" : BuildConfig.GAME_LABEL;
    static final String NAME = STORIES ? LABEL : BuildConfig.GAME_NAME;
    static final String SETTINGS = STORIES ? "vcs.ini" : BuildConfig.GAME_SETTINGS;
    static final String ENV = STORIES ? "VCS" : BuildConfig.GAME_ENV;
    static final boolean MODS = !STORIES && BuildConfig.HAS_MODS;
    static final boolean FEEL = STORIES || BuildConfig.HAS_PHONE_FEEL;
    static final String LAUNCHER = STORIES ? "stories_launcher" : "sa_launcher";
    static final String GAME = STORIES ? "stories_main" : "main";

    static String asset(String path) { return STORIES ? "stories/" + path : path; }

    static String process(String role) {
        return ":" + (BuildConfig.UNIFIED ? ID + "_" : "") + role;
    }

    static Class<? extends SAActivity> gameClass() {
        return STORIES ? StoriesGameActivity.class : SAActivity.class;
    }

    static Intent launcher(Context context) {
        return new Intent(context, STORIES ? StoriesLauncherActivity.class : LauncherActivity.class);
    }

    static Intent build(Context context) {
        return new Intent(context, STORIES ? StoriesBuildService.class : BuildService.class);
    }

    static Intent probe(Context context) {
        return new Intent(context, STORIES ? StoriesProbeService.class : ProbeService.class);
    }

    // The launcher passes the currently active native tab (which can differ from the initial library selection).
    static boolean selectGame(Intent game, String[] env) {
        if (!BuildConfig.UNIFIED)
            return true;
        if (!STORIES) {
            game.putExtra("dt_game", "sa");
            return true;
        }
        for (int k = 0; env != null && k + 1 < env.length; k += 2) {
            if ("SA_TITLE".equals(env[k]) && ("lcs".equals(env[k + 1]) || "vcs".equals(env[k + 1]))) {
                game.putExtra("dt_game", env[k + 1]);
                return true;
            }
        }
        return false;
    }

    static void prepareGame(SAActivity activity) throws ErrnoException {
        File root = activity.getFilesDir();
        String city = STORIES ? city(activity.getIntent()) : null;
        File data = "lcs".equals(city) ? new File(root, "userdata-lcs") : GameFiles.dataDir(activity);
        data.mkdirs();
        Os.setenv("SA_APP_DIR", root.getAbsolutePath(), true);
        Os.setenv("SA_DATA_DIR", data.getAbsolutePath(), true);
        Os.setenv(ENV + "_DATA_DIR", data.getAbsolutePath(), true);
        if (city != null)
            Os.setenv("SA_TITLE", city, true);
        String pack = city == null ? "lib" + ID + "_game.so" : city + "/lib" + city + "_game.so";
        Os.setenv("SA_PACK_PATH", new File(root, "pack/" + pack).getAbsolutePath(), true);
        String[] env = activity.getIntent().getStringArrayExtra(SAActivity.EXTRA_ENV);
        for (int k = 0; env != null && k + 1 < env.length; k += 2) {
            String key = env[k];
            if (!GameStart.envAllowed(key, ENV))
                continue;
            if (BuildConfig.UNIFIED && ("SA_APP_DIR".equals(key) || "SA_DATA_DIR".equals(key) || "SA_TITLE".equals(key)
                    || "SA_PACK_PATH".equals(key) || "SA_HOME".equals(key) || (ENV + "_DATA_DIR").equals(key)))
                continue;
            Os.setenv(key, env[k + 1], true);
        }
    }

    static String city(Intent intent) {
        String title = intent == null ? null : intent.getStringExtra("dt_game");
        return "lcs".equals(title) || "vcs".equals(title) ? title : null;
    }
}
