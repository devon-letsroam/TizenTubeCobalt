package app.hdrtube.tegra.streamtest;

import android.app.Activity;
import android.app.Instrumentation;
import android.content.ContentProviderClient;
import android.net.Uri;
import android.os.Bundle;
import android.os.Process;
import android.os.SystemClock;
import android.util.Log;
import android.view.Surface;

/** Exercise the signed follower with its real network source and a simulated Cobalt clock. */
public final class Network extends Instrumentation {
    private static final Uri URI = Uri.parse("content://app.hdrtube.local4k.probe");
    private static native void paced(int leadUs);
    private static native Surface reader(int width, int height);
    private static native int completed();
    private static native long[] fences();
    private static native void dispose();

    private final String token = Long.toHexString(System.nanoTime());
    private final StringBuilder report = new StringBuilder();
    private Bundle args;
    private long start, base;
    private int duration, pause, seek, panel;
    private boolean strict;

    private static class Failure extends RuntimeException {
        Failure(String message) { super(message); }
    }

    static void require(boolean ok, String reason) {
        if (!ok) throw new Failure(reason);
    }

    void log(String line) {
        Log.i("ShieldTime", line);
        report.append(line).append('\n');
    }

    @Override public void onCreate(Bundle options) {
        super.onCreate(options);
        args = options == null ? Bundle.EMPTY : options;
        start();
    }

    @Override public void onStart() {
        int result = Activity.RESULT_CANCELED;
        try {
            runTest();
            log("PASS active 4K HDR10 session and RGB10A2 layout"
                    + (strict ? " with strict offscreen timing" : " only"));
            result = Activity.RESULT_OK;
        } catch (Failure e) {
            log("FAIL " + e.getMessage());
        } catch (Throwable e) {
            // Do not include exception messages, media URLs or user input in test output.
            log("FAIL " + e.getClass().getSimpleName());
        }
        Bundle data = new Bundle();
        data.putString("stream", "\n" + report);
        finish(result, data);
    }

    private int option(String key, int fallback, int min, int max) {
        int value = Integer.parseInt(args.getString(key, Integer.toString(fallback)));
        require(value >= min && value <= max, "Invalid " + key);
        return value;
    }

    private long elapsed() { return SystemClock.elapsedRealtime() - start; }

    private Bundle sample() {
        long now = SystemClock.elapsedRealtime(), t = now - start, position = t + base;
        boolean paused = pause > 0 && t >= pause && t < pause + 2000;
        if (pause > 0) position -= Math.max(0, Math.min(2000, t - pause));
        if (seek > 0 && t >= seek) position += 14000;
        Bundle b = new Bundle();
        b.putString("session", token);
        b.putLong("ms", position);
        b.putLong("sample", now);
        b.putBoolean("playing", !paused);
        b.putFloat("speed", 1);
        b.putBoolean("menu", panel > 0 && t >= panel && t < panel + 4500);
        return b;
    }

    private void runTest() throws Exception {
        require(!Process.is64Bit(), "Expected 32-bit Cobalt");
        String id = args.getString("id", "");
        require(id.matches("[a-zA-Z0-9_-]{11}"), "Supply a public video ID");
        duration = option("seconds", 40, 12, 160) * 1000;
        base = option("begin", 0, 0, 86400000);
        int liveDelay = option("live", 0, 0, 120000);
        int latch = option("latch", 3000, -1, 15000);
        pause = option("pause", 0, 0, duration - 6000);
        seek = option("seek", 0, 0, duration - 6000);
        panel = option("panel", 0, 0, duration - 5000);
        strict = option("strict", 0, 0, 1) == 1;
        boolean dual = option("dual", 0, 0, 1) == 1;
        require(!strict || (pause == 0 && seek == 0), "Strict checks exclude deliberate interruptions");
        System.loadLibrary("streamcheck");
        paced(latch);
        log("Offscreen latchUs=" + latch + " dual=" + dual + " panelMs=" + panel
                + " pauseMs=" + pause + " seekMs=" + seek);
        try (BackgroundCodec under = dual ? new BackgroundCodec(this) : null;
             ContentProviderClient provider = getTargetContext().getContentResolver()
                    .acquireUnstableContentProviderClient(URI)) {
            require(provider != null && provider.call("warm", null, null) != null,
                    "Check matching signed host and companion");
            if (under != null) under.begin();
            start = SystemClock.elapsedRealtime();
            Bundle video = provider.call("hdr", id, new Bundle());
            require(video != null, "Source unavailable");
            int w = video.getInt("width"), h = video.getInt("height"), fps = video.getInt("fps");
            log("Track " + w + "x" + h + " " + fps + " fps at " + elapsed() + "ms");
            require(video.getBoolean("hdr") && w == 3840 && h == 2160 && fps >= 59 && fps <= 60,
                    "Expected a 4K60 HDR source");
            long head = video.getLong("liveEdgeMs", -1);
            if (liveDelay > 0) require(head > 0, "Missing numbered live window");
            if (head > 0) {
                require(base == 0 && seek == 0, "Numbered live streams use live delay only");
                if (liveDelay == 0) liveDelay = 17900;
                require(head > liveDelay, "Live broadcast too short for delay");
                base = head - liveDelay - elapsed();
                log("Live delay " + liveDelay + "ms from reported edge");
            }
            if (video.getBoolean("prime")) provider.call("prime", id, sample());
            stream(provider, id, under, w, h);
        }
    }

    private void stream(ContentProviderClient provider, String id, BackgroundCodec under,
            int width, int height) throws Exception {
        Surface surface = null;
        boolean first = true, failed = false;
        long qualified = 0, nextLog = 0, stop;
        long[] rows;
        try {
            surface = reader(width, height);
            require(surface != null, "Cannot create image reader");
            Bundle open = sample();
            open.putInt("width", width);
            open.putInt("height", height);
            open.putParcelable("surface", surface);
            require(provider.call("open", id, open) != null, "Cannot open follower");
            while (elapsed() < duration) {
                if (under != null) under.check();
                Bundle status = provider.call("sync", id, sample());
                int count = completed();
                require(count >= 0, "Image reader failure " + count);
                if (count > 0 && first) {
                    log("Received first buffer by " + elapsed() + "ms");
                    first = false;
                }
                if (status == null || status.getBoolean("failed")) { failed = true; break; }
                String label = status.getString("label", "");
                if (count > 0 && !label.isEmpty()) {
                    require(label.matches("2160p(59|60)? HDR10( test)?"), "Expected 2160p PQ output");
                    if (qualified == 0) {
                        qualified = System.nanoTime();
                        log("Qualified " + label + " at " + elapsed() + "ms (#" + count + ")");
                    }
                } else if (qualified != 0) {
                    failed = true;
                    break;
                }
                if (elapsed() >= nextLog) {
                    log("Clock " + elapsed() + "ms count=" + count + " active=" + (qualified != 0));
                    nextLog = elapsed() + 3000;
                }
                long wait = Math.min(qualified == 0 ? 90 : 300, duration - elapsed());
                if (wait > 0) Thread.sleep(wait);
            }
        } finally {
            stop = System.nanoTime();
            try {
                Bundle end = provider.call("close", id, sample());
                failed |= end == null || end.getBoolean("failed");
                // Close is asynchronous. The analysis excludes arrivals at or after stop.
                Thread.sleep(250);
                int count = completed();
                require(count >= 0, "Image reader failure " + count);
                rows = fences();
            } finally {
                if (surface != null) surface.release();
                dispose();
            }
        }
        require(qualified > 0 && rows != null, "No qualified frames");
        FrameTiming timing = new FrameTiming(rows, qualified, stop);
        log(timing.toString());
        log("Offscreen timing criteria " + (timing.strictPass() ? "met" : "missed"));
        require(!failed, "Follower failed or lost qualification");
        require(timing.sustained(), "Short or stalled sample");
        require(!strict || timing.strictPass(), "Strict offscreen timing");
    }
}
