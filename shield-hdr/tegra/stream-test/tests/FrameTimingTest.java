package app.hdrtube.tegra.streamtest;

/** Pure Java assertions using synthetic image timestamps. No Android runtime needed. */
public final class FrameTimingTest {
    private static final long START = 1_000_000_000L, STOP = START + 10_000_000_000L;

    private static void check(boolean value) {
        if (!value) throw new AssertionError();
    }

    private static long[] trace(int tick) {
        return trace(tick, 600);
    }

    private static long[] trace(int tick, int frames) {
        long[] rows = new long[(frames + 2) * 4];
        for (int frame = -1; frame <= frames; frame++) {
            int i = 4 * (frame + 1);
            long arrival = START + frame * 1_000_000_000L * tick / 60000;
            rows[i] = arrival + 12_000_000;
            rows[i + 1] = arrival;
            rows[i + 2] = arrival + 2_000_000;
            rows[i + 3] = arrival + 1_000_000;
        }
        return rows;
    }

    private static void clock() {
        check(PlaybackClock.DEFAULT_SECONDS == 40 && PlaybackClock.MIN_SECONDS == 12);
        check(PlaybackClock.MAX_SECONDS == 600 && PlaybackClock.MAX_HOLD_MS == 4999);
        check(PlaybackClock.fits(40, 12000) && PlaybackClock.fits(160, 12000));
        check(!PlaybackClock.fits(600, 12000) && PlaybackClock.fits(600, 38400));
        check(!PlaybackClock.fits(11, 38400) && !PlaybackClock.fits(601, 38400));
        PlaybackClock normal = new PlaybackClock(45000, 0, 0);
        check(normal.hold(870, 0) == 0 && normal.position(870) == 45870 && normal.playing(870));
        check(!normal.canHold(true));
        PlaybackClock delayed = new PlaybackClock(0, 0, 0);
        check(delayed.canHold(true) && !delayed.canHold(false));
        check(delayed.hold(870, 1200) == 2070);
        check(!delayed.playing(870) && delayed.position(870) == 0);
        check(!delayed.playing(2069) && delayed.position(2069) == 0);
        check(delayed.playing(2070) && delayed.position(2070) == 0);
        check(delayed.playing(2120) && delayed.position(2120) == 50);
        check(delayed.position(600000) == 597930);
        PlaybackClock events = new PlaybackClock(0, 9000, 15000);
        check(!events.canHold(true));
        check(!events.playing(9000) && events.position(10999) == 9000);
        check(events.playing(11000) && events.position(11000) == 9000);
        check(events.position(15000) == 27000);
    }

    private static void tenMinutes(int tick) {
        long stop = START + 600_000_000_000L;
        int count = (600000 * 60 + tick - 1) / tick;
        long[] rows = trace(tick, count);
        FrameTiming full = new FrameTiming(rows, START, stop);
        check(full.count == count && full.spanMs == 600000 && full.strictPass());
        check(Math.abs(full.readyFps - 60000.0 / tick) < 0.001);
        // A bad frame must remain visible beyond the old reader limit and
        // in the first and last seconds. No sliding window or wraparound.
        for (int frame : new int[]{1, 12001, count - 1}) {
            int row = 4 * (frame + 1);
            long original = rows[row + 3];
            rows[row + 3] = rows[row] + 1;
            FrameTiming late = new FrameTiming(rows, START, stop);
            check(late.count == count && !late.strictPass() && late.toString().contains(" late=1 "));
            rows[row + 3] = original;
        }
    }

    public static void main(String[] args) {
        clock();
        for (int tick : new int[]{1000, 1001}) {
            tenMinutes(tick);
            long[] rows = trace(tick);
            rows[3] = rows[rows.length - 1] = STOP + 1_000_000; // Outside the measured window.
            FrameTiming clean = new FrameTiming(rows, START, STOP);
            check(clean.strictPass() && clean.count == 600);
            check(Math.abs(clean.readyFps - 60000.0 / tick) < 0.001);
            rows[7] = -1;
            rows[11] = 0;
            FrameTiming mixed = new FrameTiming(rows, START, STOP);
            check(mixed.strictPass() && mixed.toString().contains("kernel=598 poll=1 no-fence=1"));
            rows[10] = rows[8] + 1;
            FrameTiming late = new FrameTiming(rows, START, STOP);
            check(!late.strictPass() && late.toString().contains(" late=1 "));
            check(late.toString().contains("fence=0 acquired-after-fence=0 unknown=1"));
            rows = trace(tick);
            rows[7] = rows[4] + 5_000;
            rows[6] = rows[7] + 1;
            rows[9] = rows[8] + 3_000_000;
            rows[10] = rows[9];
            FrameTiming stages = new FrameTiming(rows, START, STOP);
            check(!stages.strictPass());
            check(stages.toString().contains("fence=1 acquired-after-fence=1 unknown=0"));
            check(stages.toString().contains("worst frame=2 acquisition=-3000us fence=11000us"));
            rows = trace(tick);
            rows[8] = rows[4];
            check(!new FrameTiming(rows, START, STOP).strictPass());
            rows = trace(tick);
            for (int i = 800; i < rows.length; i++) rows[i] += 2_000_000_000L;
            check(!new FrameTiming(rows, START, STOP).strictPass());
            check(!new FrameTiming(trace(tick), START, STOP + 800_000_000).sustained());
        }
        System.out.println("Timing checks passed for 60 and 60000/1001 Hz");
    }
}
