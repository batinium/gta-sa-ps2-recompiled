// [android] What the launcher's long jobs ask about the phone (launcher/model/phone_hooks.h DeviceHooks.background / battery):
// whether the launcher is out of sight (LauncherActivity's onStart / onStop) and the battery. No permission: the battery is the
// system's sticky broadcast.
package io.github.batinium.sarecomp;

import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.os.BatteryManager;

final class PowerState {
    private PowerState() {}

    static volatile boolean background;

    /** percent, +1000 while charging; -1 unknown */
    static int battery(Context c) {
        if (c == null)
            return -1;
        Intent i = c.registerReceiver(null, new IntentFilter(Intent.ACTION_BATTERY_CHANGED));
        if (i == null)
            return -1;
        int level = i.getIntExtra(BatteryManager.EXTRA_LEVEL, -1), scale = i.getIntExtra(BatteryManager.EXTRA_SCALE, -1);
        if (level < 0 || scale <= 0)
            return -1;
        int status = i.getIntExtra(BatteryManager.EXTRA_STATUS, -1);
        boolean charging = status == BatteryManager.BATTERY_STATUS_CHARGING || status == BatteryManager.BATTERY_STATUS_FULL;
        return level * 100 / scale + (charging ? 1000 : 0);
    }
}
