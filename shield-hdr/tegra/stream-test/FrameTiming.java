package app.hdrtube.tegra.streamtest;

import java.util.Arrays;
import java.util.Locale;

/** Monotonic nanoseconds. Input rows are timestamp, acquisition, poll return and fence signal. */
final class FrameTiming {
    private static final long MS = 1_000_000L;
    final int count;
    final long spanMs, firstUs, tailUs;
    final double windowFps, acquiredFps, readyFps, scheduledFps;
    private final long[] margins, cadence, intervals;
    private int future, late, overFrame, backwards, stampGaps, readyGaps, kernel, polled;

    private int lateFence, lateAcquisition, worstFrame;
    private long worstMargin = Long.MAX_VALUE, acquisitionLead, fenceLead;
    private boolean hasFence;

    // Include the whole qualified window, including stalls and deliberate pause/seek gaps.
    FrameTiming(long[] rows, long start, long stop) {
        int i = 0, end = rows.length;
        while (i < end && rows[i + 1] < start) i += 4;
        while (end > i && rows[end - 3] >= stop) end -= 4;
        count = (end - i) / 4;
        if (count < 2 || start >= stop) throw new IllegalArgumentException("Too few frames");
        margins = new long[count];
        cadence = new long[count - 1];
        intervals = new long[count - 1];
        spanMs = (stop - start) / MS;
        firstUs = (rows[i + 1] - start) / 1000;
        tailUs = (stop - rows[end - 3]) / 1000;
        windowFps = count * 1e9 / (stop - start);
        acquiredFps = fps(rows[end - 3] - rows[i + 1]);
        scheduledFps = fps(rows[end - 4] - rows[i]);
        long firstReady = 0, priorReady = 0;
        for (int j = 0; i < end; i += 4, j++) {
            long stamp = rows[i], acquired = rows[i + 1], signal = rows[i + 3];
            long ready = signal > 0 ? Math.max(acquired, signal) : rows[i + 2];
            if (signal > 0) kernel++;
            else if (signal == 0) polled++;
            if (acquired < stamp) future++;
            long margin = stamp - ready;
            margins[j] = margin;
            if (margin < 0) {
                late++;
                // Acquisition and the producer fence are independent. The
                // collector can wake late on an already complete picture.
                if (signal > 0) {
                    if (signal > stamp) lateFence++;
                    else lateAcquisition++;
                }
            }
            if (margin < worstMargin) {
                worstMargin = margin;
                worstFrame = j + 1;
                acquisitionLead = stamp - acquired;
                hasFence = signal > 0;
                if (hasFence) fenceLead = stamp - signal;
            }
            if (margin < -16_684_000L) overFrame++;
            if (j == 0) firstReady = ready;
            else {
                long step = stamp - rows[i - 4];
                cadence[j - 1] = step;
                intervals[j - 1] = ready - priorReady;
                if (step <= 0) backwards++;
                if (step > 25 * MS) stampGaps++;
                if (ready - priorReady > 25 * MS) readyGaps++;
            }
            priorReady = ready;
        }
        readyFps = fps(priorReady - firstReady);
        Arrays.sort(margins);
        Arrays.sort(cadence);
        Arrays.sort(intervals);
    }

    private double fps(long ns) { return ns <= 0 ? 0 : (count - 1) * 1e9 / ns; }

    boolean sustained() { return spanMs >= 5000 && count >= 60 && tailUs < 500000; }

    boolean strictPass() {
        return sustained() && future == count && late == 0 && backwards == 0 && stampGaps == 0
                && firstUs <= 50000 && tailUs <= 50000 && scheduledFps >= 59 && scheduledFps <= 61
                && windowFps >= 59 && windowFps <= 61;
    }

    private static long us(long[] ns, int percentile) {
        return Math.floorDiv(ns[(ns.length - 1) * percentile / 100], 1000L);
    }

    @Override public String toString() {
        return String.format(Locale.ROOT,
                "Window %dms frames=%d rate=%.2f fps first/tail us %d %d%n"
                + "After qualification received=%.2f fps ready=%.2f fps scheduled=%.2f fps%n"
                + "Timing %d future=%d late=%d late>16.684ms=%d margin min/p01/p50 us %d %d %d%n"
                + "Readiness kernel=%d poll=%d no-fence=%d%n"
                + "Late fence=%d acquired-after-fence=%d unknown=%d, worst frame=%d acquisition=%dus fence=%s%n"
                + "Android timestamp interval p50/p95/p99 us %d %d %d >25ms=%d non-increasing=%d%n"
                + "Ready interval p50/p95/p99/max us %d %d %d %d >25ms=%d",
                spanMs, count, windowFps, firstUs, tailUs, acquiredFps, readyFps, scheduledFps,
                count, future, late, overFrame, us(margins, 0), us(margins, 1), us(margins, 50),
                kernel, polled, count - kernel - polled,
                lateFence, lateAcquisition, late - lateFence - lateAcquisition, worstFrame,
                Math.floorDiv(acquisitionLead, 1000L), hasFence ? Math.floorDiv(fenceLead, 1000L) + "us" : "n/a",
                us(cadence, 50), us(cadence, 95), us(cadence, 99), stampGaps, backwards,
                us(intervals, 50), us(intervals, 95), us(intervals, 99), us(intervals, 100), readyGaps);
    }
}
