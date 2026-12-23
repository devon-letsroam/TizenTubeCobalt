package app.hdrtube.tegra.streamtest;

/** Pure Java assertions using synthetic image timestamps. No Android runtime needed. */
public final class FrameTimingTest {
    private static final long START = 1_000_000_000L, STOP = START + 10_000_000_000L;

    private static void check(boolean value) {
        if (!value) throw new AssertionError();
    }

    private static long[] trace(int tick) {
        long[] rows = new long[602 * 4];
        for (int frame = -1; frame <= 600; frame++) {
            int i = 4 * (frame + 1);
            long arrival = START + frame * 1_000_000_000L * tick / 60000;
            rows[i] = arrival + 12_000_000;
            rows[i + 1] = arrival;
            rows[i + 2] = arrival + 2_000_000;
            rows[i + 3] = arrival + 1_000_000;
        }
        return rows;
    }

    public static void main(String[] args) {
        for (int tick : new int[]{1000, 1001}) {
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
