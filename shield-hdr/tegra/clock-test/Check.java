package app.hdrtube.tegra.pqtest;

import android.app.Activity;
import android.app.Instrumentation;
import android.media.MediaCodec;
import android.media.MediaFormat;
import android.net.Uri;
import android.os.Binder;
import android.os.Bundle;
import android.os.IBinder;
import android.os.Parcel;
import android.os.Process;
import android.os.RemoteException;
import android.os.SharedMemory;
import android.system.OsConstants;
import android.util.Log;
import android.view.Surface;

import java.io.InputStream;
import java.nio.ByteBuffer;
import java.util.ArrayDeque;
import java.util.Arrays;
import java.util.Locale;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.locks.LockSupport;

/** An offline direct-codec client running inside the 32-bit Cobalt target. */
public final class Check extends Instrumentation {
    static { System.loadLibrary("fcheck"); }
    private static native Surface reader(int width, int height);
    private static native int completed();
    private static native long[] fences();
    private static native void dispose();

    private static final String TAG = "ShieldTime";
    private static final String TOKEN = "app.hdrtube.vp9.v1";
    private static final Uri URI = Uri.parse("content://app.hdrtube.local4k.probe");
    private static final int START = 1, QUEUE = 2, RELEASE = 3, FLUSH = 4, CLOSE = 5;
    private static final int INPUT = 1, FORMAT = 2, OUTPUT = 3, ERROR = 4, SUBMITTED = 5;
    private static final int EOS = MediaCodec.BUFFER_FLAG_END_OF_STREAM;
    private static final int SLOTS = 8, WARMUP = 10;
    private static final long MS = 1_000_000L;

    private final StringBuilder report = new StringBuilder();
    private final LinkedBlockingQueue<Event> events = new LinkedBlockingQueue<>();
    private final ArrayDeque<Event> held = new ArrayDeque<>();
    private Bundle args;
    private IBinder remote;
    private volatile int generation = 1;
    private Clip clip;
    private int count, expected, lag, pace, pauseMs;
    private boolean scrub, strict, timed, eos, format;
    private int sent, decoded, released, scheduled, submitted;
    private long begin, clock, paused;
    private long[] decodedAt, releaseAt, submitAt, callbackAt, deadlines, expectedPts;

    private static void require(boolean ok, String message) {
        if (!ok) throw new IllegalStateException(message);
    }

    private void log(String text) {
        Log.i(TAG, text);
        report.append(text).append('\n');
    }

    @Override public void onCreate(Bundle options) {
        super.onCreate(options);
        args = options == null ? Bundle.EMPTY : options;
        start();
    }

    @Override public void onStart() {
        int result = Activity.RESULT_OK;
        try {
            configure();
            runTest();
        } catch (Throwable failure) {
            Log.e(TAG, "Clock test failed", failure);
            log("FAIL " + failure);
            result = Activity.RESULT_CANCELED;
        }
        Bundle data = new Bundle();
        data.putString("stream", "\n" + report);
        finish(result, data);
    }

    private int option(String key, int fallback, int min, int max) {
        int value = Integer.parseInt(args.getString(key, Integer.toString(fallback)));
        require(value >= min && value <= max, "Invalid -" + key);
        return value;
    }

    private void configure() throws Exception {
        require(!Process.is64Bit(), "Expected the 32-bit Cobalt process");
        int repeat = option("repeat", 3, 1, 100);
        lag = option("lag", 7, 0, SLOTS - 1);
        pace = option("pace", 58, 0, 100);
        require(pace <= 2 || pace >= 10, "Use pace 0, 1, 2 or 10..100");
        timed = pace != 0 && pace != 2;
        pauseMs = option("pauseMs", 0, 0, 10000);
        scrub = option("scrub", 0, 0, 1) == 1;
        strict = option("strict", 0, 0, 1) == 1;
        require(!strict || timed, "Strict mode needs timestamped releases");
        require(!scrub || lag >= 5, "Scrub needs at least five preroll outputs");

        String name = args.getString("clip");
        if (name == null) {
            String[] files = getContext().getAssets().list("clips");
            require(files != null && files.length == 1, "Specify -e clip NAME for multiple clips");
            name = files[0];
        }
        if (!name.endsWith(".ivf")) name += ".ivf";
        require(name.matches("[A-Za-z0-9._-]+\\.ivf"), "Invalid clip name");
        try (InputStream input = getContext().getAssets().open("clips/" + name)) {
            clip = new Clip(input);
        }
        count = clip.packets.length * repeat;
        expected = scrub ? count - (count + 18) / 19 : count;
        require(count <= 12000 && expected >= WARMUP + 2, "Adjust repeat for 12..12000 samples");
        decodedAt = new long[count];
        releaseAt = new long[expected];
        submitAt = new long[expected];
        callbackAt = new long[expected];
        deadlines = new long[expected];
        expectedPts = new long[expected];
        log("Cobalt 32-bit " + clip.width + "x" + clip.height + " packets=" + count
                + " fps=60000/" + clip.tick + " lag=" + lag + " pace=" + pace
                + " pauseMs=" + pauseMs + " scrub=" + scrub + " strict=" + strict);
    }

    private static final class Event {
        final long received = System.nanoTime();
        int code, epoch, index, value;
        long pts, at;
        String error;
    }

    // Only the decoder gets this callback binder. Never wait for a clock or GPU here.
    private final Binder callback = new Binder() {
        @Override protected boolean onTransact(int code, Parcel data, Parcel reply, int flags)
                throws RemoteException {
            if (code < INPUT || code > SUBMITTED) return super.onTransact(code, data, reply, flags);
            if ((flags & IBinder.FLAG_ONEWAY) == 0) return false;
            data.enforceInterface(TOKEN);
            int epoch = data.readInt();
            if (epoch != generation) return true;
            Event e = new Event();
            e.code = code;
            e.epoch = epoch;
            switch (code) {
                case INPUT: e.index = data.readInt(); break;
                case FORMAT: e.index = data.readInt(); e.value = data.readInt(); break;
                case OUTPUT:
                    e.index = data.readInt();
                    e.pts = data.readLong();
                    e.value = data.readInt();
                    break;
                case ERROR: e.error = data.readString(); break;
                case SUBMITTED: e.pts = data.readLong(); e.at = data.readLong(); break;
            }
            events.add(e);
            return true;
        }
    };

    private void send(int code, int index, int size, long time, int flags) throws RemoteException {
        Parcel data = Parcel.obtain();
        try {
            data.writeInterfaceToken(TOKEN);
            data.writeInt(generation);
            if (code == QUEUE) {
                data.writeInt(index);
                data.writeInt(0); // Within-slot offset.
                data.writeInt(size);
                data.writeLong(time);
                data.writeInt(flags);
            } else if (code == RELEASE) {
                data.writeInt(index);
                data.writeLong(time); // -1 discard, 0 ASAP, otherwise CLOCK_MONOTONIC ns.
            }
            require(remote.transact(code, data, null, IBinder.FLAG_ONEWAY), "Binder command " + code);
        } finally {
            data.recycle();
        }
    }

    private void signal(int code) throws RemoteException {
        send(code, 0, 0, 0, 0);
    }

    private void runTest() throws Exception {
        Surface surface = reader(clip.width, clip.height);
        try (SharedMemory memory = SharedMemory.create("CobaltClock", SLOTS * Clip.SLOT_BYTES)) {
            require(surface != null, "Could not create the native consumer");
            ByteBuffer input = memory.mapReadWrite();
            try {
                require(memory.setProtect(OsConstants.PROT_READ), "Could not protect decoder mapping");
                Bundle request = new Bundle();
                request.putBinder("callback", callback);
                request.putParcelable("surface", surface);
                request.putParcelable("memory", memory);
                request.putInt("fps", 60);
                request.putBoolean("frameEvents", true);
                request.putInt("colorStandard", MediaFormat.COLOR_STANDARD_BT2020);
                request.putInt("colorTransfer", MediaFormat.COLOR_TRANSFER_ST2084);
                request.putInt("colorRange", MediaFormat.COLOR_RANGE_LIMITED);
                begin = System.nanoTime();
                Bundle result = getTargetContext().getContentResolver().call(URI, "codec", "1", request);
                remote = result == null ? null : result.getBinder("codec");
                require(remote != null, "Direct decoder unavailable");
                signal(START);
                process(input);
                summarize();
            } finally {
                try {
                    if (remote != null) signal(CLOSE);
                } finally {
                    SharedMemory.unmap(input);
                }
            }
        } finally {
            if (surface != null) surface.release();
            dispose();
        }
    }

    private void process(ByteBuffer input) throws Exception {
        while (!eos || submitted < expected) {
            Event e = events.poll(12, TimeUnit.SECONDS);
            if (e == null) throw new IllegalStateException("Timeout sent=" + sent
                    + " decoded=" + decoded + " submitted=" + submitted + " images=" + completed());
            if (e.epoch != generation) continue;
            switch (e.code) {
                case INPUT:
                    require(e.index >= 0 && e.index < SLOTS, "Bad slot index");
                    if (sent == count) {
                        send(QUEUE, e.index, 0, 0, EOS);
                        sent++;
                    } else if (sent < count) {
                        byte[] bytes = clip.packets[sent % clip.packets.length];
                        input.position(e.index * Clip.SLOT_BYTES);
                        input.put(bytes);
                        send(QUEUE, e.index, bytes.length, clip.ptsUs(sent), 0);
                        sent++;
                    }
                    break;
                case FORMAT:
                    require(e.index == clip.width && e.value == clip.height, "Wrong decoder dimensions");
                    format = true;
                    break;
                case OUTPUT:
                    output(e);
                    break;
                case ERROR:
                    throw new IllegalStateException("Decoder: " + e.error);
                case SUBMITTED:
                    require(submitted < scheduled && e.pts == expectedPts[submitted],
                            "Out-of-order submit at " + submitted);
                    require(e.at >= releaseAt[submitted] && e.at <= e.received, "Bad submission time");
                    submitAt[submitted] = e.at;
                    callbackAt[submitted++] = e.received;
                    break;
            }
        }
        awaitImages(expected);
        require(sent == count + 1 && decoded == count && released == count
                && scheduled == expected && submitted == expected && held.isEmpty(), "Incomplete run");
    }

    private void output(Event e) throws Exception {
        require(format && !eos && e.index >= 0, "Invalid output state");
        if ((e.value & EOS) != 0) {
            require(decoded == count, "Early end of stream");
            eos = true;
            send(RELEASE, e.index, 0, -1, 0);
        } else {
            require(decoded < count && e.pts == clip.ptsUs(decoded), "Out-of-order decode at " + decoded);
            decodedAt[decoded++] = e.received;
            held.addLast(e);
        }
        if (scrub && generation == 1 && decoded == 5) {
            // Seek to zero before any preroll release. Old callbacks may already be queued.
            signal(FLUSH);
            generation++;
            sent = decoded = 0;
            format = false;
            held.clear();
            signal(START);
            return;
        }
        while (!held.isEmpty() && (eos || held.size() > lag || (pace != 0 && released != 0))) {
            release(held.removeFirst());
        }
    }

    private void awaitImages(int wanted) throws InterruptedException {
        long end = System.nanoTime() + 2000 * MS;
        int n;
        while ((n = completed()) >= 0 && n < wanted && System.nanoTime() < end) Thread.sleep(2);
        require(n == wanted, "Native image count/status " + n + ", expected " + wanted);
    }

    private void release(Event picture) throws Exception {
        int frame = released++;
        require(picture.pts == clip.ptsUs(frame), "Wrong release order");
        long lead = (pace >= 10 ? pace : 48) * MS;
        if (frame == 0) clock = System.nanoTime() + lead;
        if (pauseMs > 0 && frame == count / 2) {
            long start = System.nanoTime();
            awaitImages(scheduled);
            Thread.sleep(pauseMs);
            require(completed() == scheduled, "Image leaked while paused");
            paused = System.nanoTime() - start;
            clock += paused;
        }
        long target = clock + clip.ns(frame);
        if (pace != 0) {
            long wait;
            while ((wait = target - lead - System.nanoTime()) > 0) {
                LockSupport.parkNanos(wait);
                if (Thread.interrupted()) throw new InterruptedException();
            }
        }
        if (scrub && frame % 19 == 0) {
            send(RELEASE, picture.index, 0, -1, 0);
            return;
        }
        expectedPts[scheduled] = picture.pts;
        deadlines[scheduled] = target;
        releaseAt[scheduled++] = System.nanoTime();
        send(RELEASE, picture.index, 0, timed ? target : 0, 0);
    }

    private static String rate(long[] times) {
        long elapsed = times[times.length - 1] - times[WARMUP];
        return elapsed <= 0 ? "n/a" : String.format(Locale.US, "%.2f",
                (times.length - 1 - WARMUP) * 1e9 / elapsed);
    }

    private void distribution(String name, long[] times) {
        long[] sorted = Arrays.copyOfRange(times, WARMUP, times.length);
        Arrays.sort(sorted);
        int last = sorted.length - 1;
        log(name + " p50/p90/p99 us " + sorted[last / 2] / 1000 + " "
                + sorted[last * 90 / 100] / 1000 + " " + sorted[last * 99 / 100] / 1000);
    }

    private void summarize() {
        long[] info = fences();
        require(info != null && info.length == expected * 4, "Incomplete native fence records");
        long[] acquired = new long[expected], work = new long[expected], interval = new long[expected];
        long[] submit = new long[expected], callback = new long[expected];
        int fds = 0, signals = 0, exact = 0, late = 0, lateWarm = 0, lateAcquire = 0;
        int lateRelease = 0, lateWake = 0, lateSubmit = 0, worst = 0;
        long minMargin = Long.MAX_VALUE;
        for (int i = 0; i < expected; i++) {
            long stamp = info[4*i], wake = info[4*i+2], kernel = info[4*i+3];
            acquired[i] = info[4*i+1];
            if (kernel >= 0) fds++;
            if (kernel > 0) signals++;
            long ready = kernel > 0 ? Math.max(kernel, acquired[i]) : wake;
            work[i] = ready - acquired[i];
            if (i > 0) interval[i] = acquired[i] - acquired[i-1];
            submit[i] = submitAt[i] - releaseAt[i];
            callback[i] = callbackAt[i] - submitAt[i];
            long due = deadlines[i];
            if (stamp == due) exact++;
            if (releaseAt[i] > due) lateRelease++;
            if (submitAt[i] > due) lateSubmit++;
            if (acquired[i] > due) lateAcquire++;
            if (wake > due) lateWake++;
            if (ready > due) {
                late++;
                if (i >= WARMUP) lateWarm++;
            }
            if (due - ready < minMargin) {
                minMargin = due - ready;
                worst = i;
            }
        }
        log("PASS sequence/layout only: ordered decode and submit PTS, "
                + expected + " RGB10A2 buffers at " + clip.width + "x" + clip.height);
        log("First acquired in " + (acquired[0] - begin) / MS + " ms, seek=" + scrub
                + ", discarded=" + (count - expected) + ", pause including drain=" + paused / MS + " ms");
        log("Acquire fences=" + fds + " usable kernel signal times=" + signals);
        if (pace != 0) {
            log("All targets: release late=" + lateRelease + ", submit late=" + lateSubmit
                    + ", acquired late=" + lateAcquire + ", consumer wake late=" + lateWake);
            log("Ready late=" + late + "/" + expected + " after warmup=" + lateWarm
                    + "/" + (expected - WARMUP) + " minimum margin ns=" + minMargin
                    + " at buffer " + (worst + 1));
            if (timed) log("Exact buffer timestamps=" + exact + "/" + expected);
        }
        log("Observed fps after 10 warmup (including pause/discards): decoded=" + rate(decodedAt)
                + " submitted=" + rate(submitAt) + " acquired=" + rate(acquired));
        distribution("Release to submit", submit);
        distribution("Submit to callback", callback);
        distribution("Acquire interval", interval);
        distribution("Post-acquire fence wait", work);
        if (strict) {
            require(late == 0 && exact == expected, "Strict deadline or timestamp violation");
            log("All requested readiness deadlines and timestamps met, including startup");
        } else {
            log("Timing is observational. No display scanout or color correctness measured.");
        }
    }
}
