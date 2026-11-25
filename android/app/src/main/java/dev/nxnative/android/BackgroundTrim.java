package dev.nxnative.android;

import android.app.ActivityManager;
import android.content.Context;
import android.content.pm.ApplicationInfo;
import java.io.BufferedReader;
import java.io.FileReader;
import java.io.IOException;
import java.util.List;

// Closes other apps' background processes before a game starts (ActivityManager.killBackgroundProcesses; KILL_BACKGROUND_PROCESSES and QUERY_ALL_PACKAGES are
// install-time permissions). Why: on an AYN Thor (11 GiB) about 56 app processes run after boot. At Ocarina of Time's first area load lmkd killed 60 processes within a
// minute and then the game; after closing them first (`am kill-all`), the first start entered and lmkd killed nothing during the session. Android kills only processes
// that are cached or in the background through this call: the foreground app, visible ones and bound services stay. The game's own packages are left alone.
final class BackgroundTrim {
    private BackgroundTrim() {}

    // MemAvailable in KiB, or -1
    static long memAvailableKb() {
        try (BufferedReader r = new BufferedReader(new FileReader("/proc/meminfo"))) {
            for (String l; (l = r.readLine()) != null; )
                if (l.startsWith("MemAvailable:")) return Long.parseLong(l.replaceAll("[^0-9]", ""));
        } catch (IOException | NumberFormatException e) { return -1; }
        return -1;
    }

    // The log line: how many packages were asked, MemAvailable before and after a short settle (the kernel frees the killed processes' memory asynchronously)
    static String run(Context c, long settleMs) {
        ActivityManager am = c.getSystemService(ActivityManager.class);
        if (am == null) return "[nxlaunch] background apps: no ActivityManager, none closed";
        long before = memAvailableKb(), t0 = System.nanoTime();
        String self = c.getPackageName();
        int asked = 0, refused = 0;
        List<ApplicationInfo> apps = c.getPackageManager().getInstalledApplications(0);
        for (ApplicationInfo a : apps) {
            if (a.packageName.startsWith(self)) continue;
            try { am.killBackgroundProcesses(a.packageName); asked++; } catch (SecurityException e) { refused++; }
        }
        long askMs = (System.nanoTime() - t0) / 1_000_000;
        if (settleMs > 0) try { Thread.sleep(settleMs); } catch (InterruptedException e) { Thread.currentThread().interrupt(); }
        long after = memAvailableKb();
        return String.format(java.util.Locale.ROOT, "[nxlaunch] background apps: %d packages asked to close their background processes in %d ms (%d refused); MemAvailable %d -> %d MiB after %d ms",
                             asked, askMs, refused, before >> 10, after >> 10, settleMs);
    }
}
