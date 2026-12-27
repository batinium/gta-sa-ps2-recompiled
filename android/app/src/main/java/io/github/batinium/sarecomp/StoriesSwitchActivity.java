// [android] SDL takes argv once. Wait in the hub process for the previous launcher to exit before starting another city.
package io.github.batinium.sarecomp;

import android.app.Activity;
import android.content.Intent;
import android.os.Binder;
import android.os.Bundle;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.SystemClock;
import android.widget.Toast;

public final class StoriesSwitchActivity extends Activity {
    private final Handler handler = new Handler(Looper.getMainLooper());
    private final long deadline = SystemClock.elapsedRealtime() + 4000;

    static void restart(Activity launcher, String city) {
        Bundle extras = new Bundle();
        extras.putBinder("previous", new Binder());
        extras.putString("dt_game", city);
        launcher.startActivity(new Intent(launcher, StoriesSwitchActivity.class).putExtras(extras));
    }

    @Override
    protected void onResume() {
        super.onResume();
        check();
    }

    @Override
    protected void onPause() {
        handler.removeCallbacksAndMessages(null);
        super.onPause();
    }

    private void check() {
        String city = ProjectRuntime.city(getIntent());
        if (BuildConfig.UNIFIED && city != null) {
            IBinder previous = getIntent().getExtras().getBinder("previous");
            if (previous != null && !previous.isBinderAlive()) {
                startActivity(new Intent(this, StoriesLauncherActivity.class).putExtra("dt_game", city));
            } else if (previous != null && SystemClock.elapsedRealtime() < deadline) {
                handler.postDelayed(this::check, 75);
                return;
            } else {
                Toast.makeText(this, "Stories is still closing. Choose the game again.", Toast.LENGTH_SHORT).show();
            }
        }
        finish();
    }
}
