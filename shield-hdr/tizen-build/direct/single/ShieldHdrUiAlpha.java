package dev.cobalt.coat;

// Only the translucent Chromium UI belongs to the Activity's window. The
// direct HDR video has its own SurfaceView. Check once after a trusted idle
// event, at the UI's full resolution, without retaining or exporting pixels.
final class ShieldHdrUiAlpha {
    private final android.os.Handler main =
            new android.os.Handler(android.os.Looper.getMainLooper());
    private android.os.HandlerThread thread;
    private android.os.Handler worker;
    private android.graphics.Bitmap image, clear;
    private volatile int serial;
    private boolean busy, closed;
    private Runnable timeout;

    private static boolean eligible(android.view.Window window, android.view.View root) {
        return root != null && root.isAttachedToWindow() && root.hasWindowFocus()
                && root.getWindowVisibility() == android.view.View.VISIBLE
                && (window.getAttributes().flags
                    & android.view.WindowManager.LayoutParams.FLAG_SECURE) == 0;
    }

    // Call check/cancel/close on the UI thread. A cancelled request never
    // calls its consumer. On any uncertainty leave Cobalt's controls on top.
    void check(android.view.Window window, java.util.function.Consumer<Boolean> result) {
        cancel();
        android.view.View root = window == null ? null : window.peekDecorView();
        if (closed || busy || !eligible(window, root)) {
            result.accept(false);
            return;
        }
        int w = root.getWidth(), h = root.getHeight();
        // The Shield UI is 1080p, independently of the HDMI video size.
        if (w <= 0 || h <= 0 || (long) w * h > 1920L * 1080L) {
            result.accept(false);
            return;
        }
        if (worker == null) {
            thread = new android.os.HandlerThread("HDR UI check",
                    android.os.Process.THREAD_PRIORITY_BACKGROUND);
            thread.start();
            worker = new android.os.Handler(thread.getLooper());
        }
        busy = true;
        int id = serial;
        long start = android.os.SystemClock.uptimeMillis();
        timeout = () -> {
            if (id != serial) return;
            ++serial;
            timeout = null;
            result.accept(false);
        };
        main.postDelayed(timeout, 250);
        worker.post(() -> copy(window, id, w, h, empty -> {
            busy = false;
            if (closed) dispose();
            if (id != serial) return;
            cancel();
            result.accept(empty && android.os.SystemClock.uptimeMillis() - start < 250
                    && window.peekDecorView() == root && eligible(window, root)
                    && root.getWidth() == w && root.getHeight() == h);
        }));
    }

    private void copy(android.view.Window window, int id, int w, int h,
                      java.util.function.Consumer<Boolean> done) {
        try {
            if (id == serial) {
                if (image == null || clear == null || image.getWidth() != w || image.getHeight() != h) {
                    recycle();
                    android.graphics.Bitmap.Config format = android.graphics.Bitmap.Config.ARGB_8888;
                    image = android.graphics.Bitmap.createBitmap(w, h, format);
                    clear = android.graphics.Bitmap.createBitmap(w, h, format);
                    image.eraseColor(0xff000000);
                }
                android.view.PixelCopy.request(window, image, status -> {
                    boolean empty = false;
                    try {
                        empty = status == android.view.PixelCopy.SUCCESS && id == serial
                                && image.hasAlpha() && image.sameAs(clear);
                        // Scrub this window's contents. Leave an opaque sentinel
                        // so partial copies cannot pass the next blank check.
                        image.eraseColor(0xff000000);
                    } catch (RuntimeException | OutOfMemoryError e) {
                        recycle();
                        empty = false;
                    }
                    boolean answer = empty;
                    main.post(() -> done.accept(answer));
                }, worker);
                return;
            }
        } catch (RuntimeException | OutOfMemoryError e) {
            recycle();
        }
        main.post(() -> done.accept(false));
    }

    void cancel() {
        ++serial;
        if (timeout != null) main.removeCallbacks(timeout);
        timeout = null;
    }

    private void recycle() {
        if (image != null) image.recycle();
        if (clear != null) clear.recycle();
        image = clear = null;
    }

    private void dispose() {
        recycle();
        if (thread != null) thread.quitSafely();
        worker = null;
        thread = null;
    }

    void close() {
        cancel();
        closed = true;
        // PixelCopy owns the destination until its completion callback.
        if (!busy) dispose();
    }
}
