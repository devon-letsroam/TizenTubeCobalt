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
    private static native int paced(int leadUs);
    private static native Surface reader(int width, int height);
    private static native int completed();
    private static native long[] fences();
    private static native void dispose();

    private final String token = Long.toHexString(System.nanoTime());
    private final StringBuilder report = new StringBuilder();
    private Bundle args;
    private long start;
    private int duration, panel, playAfter;
    private PlaybackClock clock;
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
        long now = SystemClock.elapsedRealtime(), t = now - start;
        Bundle b = new Bundle();
        b.putString("session", token);
        b.putLong("ms", clock.position(t));
        b.putLong("sample", now);
        b.putBoolean("playing", clock.playing(t));
        b.putFloat("speed", 1);
        b.putBoolean("menu", panel > 0 && t >= panel && t < panel + 4500);
        return b;
    }

    private void runTest() throws Exception {
        require(!Process.is64Bit(), "Expected 32-bit Cobalt");
        String id = args.getString("id", "");
        require(id.matches("[a-zA-Z0-9_-]{11}"), "Supply a public video ID");
        int seconds = option("seconds", PlaybackClock.DEFAULT_SECONDS,
                PlaybackClock.MIN_SECONDS, PlaybackClock.MAX_SECONDS);
        duration = seconds * 1000;
        playAfter = option("playAfter", 0, 0, PlaybackClock.MAX_HOLD_MS);
        long base = option("begin", 0, 0, 86400000);
        int liveDelay = option("live", 0, 0, 120000);
        int latch = option("latch", 3000, -1, 15000);
        int pause = option("pause", 0, 0, duration - 6000);
        int seek = option("seek", 0, 0, duration - 6000);
        panel = option("panel", 0, 0, duration - 5000);
        strict = option("strict", 0, 0, 1) == 1;
        boolean dual = option("dual", 0, 0, 1) == 1;
        require(!strict || (pause == 0 && seek == 0), "Strict checks exclude deliberate interruptions");
        System.loadLibrary("streamcheck");
        require(PlaybackClock.fits(seconds, paced(latch)), "Native frame trace too small");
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
            require(!video.getBoolean("loginRequired"), "YouTube requires sign-in for the HDR source");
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
            clock = new PlaybackClock(base, pause, seek);
            require(playAfter == 0 || (head <= 0 && clock.canHold(video.getBoolean("preroll"))),
                    "playAfter needs a preroll recording at zero without pause or seek");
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
            long playAt = clock.hold(elapsed(), playAfter);
            if (playAfter > 0) {
                require(playAt + 5000 < duration, "Not enough time after startup");
                log("Simulated browser play at " + playAt + "ms after holding zero for " + playAfter + "ms");
            }
            Bundle open = sample();
            open.putInt("width", width);
            open.putInt("height", height);
            open.putParcelable("surface", surface);
            require(provider.call("open", id, open) != null, "Cannot open follower");
            boolean held = false;
            while (elapsed() < duration) {
                if (under != null) under.check();
                Bundle request = sample();
                if (playAfter > 0 && !held) {
                    require(!request.getBoolean("playing") && request.getLong("ms") == 0,
                            "Missed paused startup sample, increase playAfter");
                    held = true;
                }
                Bundle status = provider.call("sync", id, request);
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
                        require(playAfter == 0 || request.getBoolean("playing"), "Qualified before browser play");
                        qualified = System.nanoTime();
                        log("Qualified " + label + " at " + elapsed() + "ms (#" + count + ")");
                        if (playAfter > 0) log("Handoff " + (elapsed() - playAt) + "ms after browser play");
                    }
                } else if (qualified != 0) {
                    failed = true;
                    break;
                }
                if (elapsed() >= nextLog) {
                    log("Clock " + elapsed() + "ms count=" + count + " active=" + (qualified != 0));
                    nextLog = elapsed() + 3000;
                }
                long t = elapsed();
                long wait = Math.min(qualified == 0 ? 90 : 300, duration - t);
                if (t < playAt) wait = Math.min(wait, playAt - t);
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
