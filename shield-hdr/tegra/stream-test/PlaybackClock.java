package app.hdrtube.tegra.streamtest;

/** Milliseconds from source discovery, including optional browser startup at zero. */
final class PlaybackClock {
    static final int DEFAULT_SECONDS = 40, MIN_SECONDS = 12, MAX_SECONDS = 600;
    static final int MAX_HOLD_MS = 4999;
    private final long base;
    private final int pause, seek;
    private long playAt;

    PlaybackClock(long base, int pause, int seek) {
        this.base = base;
        this.pause = pause;
        this.seek = seek;
    }

    static boolean fits(int seconds, int capacity) {
        // Keep space above 61 fps for startup bursts and asynchronous close.
        return seconds >= MIN_SECONDS && seconds <= MAX_SECONDS && capacity >= seconds * 61 + 256;
    }

    boolean canHold(boolean preroll) {
        return preroll && base == 0 && pause == 0 && seek == 0;
    }

    long hold(long elapsed, int delay) {
        if (delay < 0 || delay > MAX_HOLD_MS) throw new IllegalArgumentException();
        playAt = delay == 0 ? 0 : elapsed + delay;
        return playAt;
    }

    boolean playing(long t) {
        return t >= playAt && !(pause > 0 && t >= pause && t < pause + 2000);
    }

    long position(long t) {
        long position = base + Math.max(0, t - playAt);
        if (pause > 0) position -= Math.max(0, Math.min(2000, t - pause));
        if (seek > 0 && t >= seek) position += 14000;
        return position;
    }
}
