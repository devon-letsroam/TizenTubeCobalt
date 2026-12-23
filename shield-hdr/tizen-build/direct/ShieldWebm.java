package dev.cobalt.media;

import android.app.Activity;
import android.content.Context;
import android.hardware.display.DisplayManager;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.view.Display;
import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.Executor;
import java.util.function.BiConsumer;
import org.chromium.content_public.browser.WebContents;

/** Only packaged by the optional clear WebM review build. */
public final class ShieldWebm implements BiConsumer<WebContents, Boolean> {
    private static final String STOP = "window.__shieldWebm?.stop()";
    private static final String COUNTS = "window.__shieldWebm?.counts?.()";
    private final Context context;
    private final Executor worker;
    private final Handler main = new Handler(Looper.getMainLooper());
    private String script; // worker only
    private WebContents owner;
    private boolean installed;
    private boolean pending;
    private int epoch;
    private long next;
    private long startupUntil;

    public ShieldWebm(Activity host, Executor worker) {
        Context app = host.getApplicationContext();
        context = app;
        this.worker = worker;
        ShieldDirect.pqDisplay = () -> supportedDisplay(app);
    }

    static boolean supportedDisplay(Context context) {
        DisplayManager manager = (DisplayManager) context.getSystemService(Context.DISPLAY_SERVICE);
        Display display = manager == null ? null : manager.getDisplay(Display.DEFAULT_DISPLAY);
        if (display == null || !display.isValid() || display.getState() != Display.STATE_ON) return false;
        Display.Mode mode = display.getMode();
        Display.HdrCapabilities caps = display.getHdrCapabilities();
        if (mode == null || caps == null) return false;
        return supportedMode(mode.getPhysicalWidth(), mode.getPhysicalHeight(), mode.getRefreshRate(),
                caps.getSupportedHdrTypes());
    }

    static boolean supportedMode(int width, int height, float hz, int[] types) {
        if (width < 3840 || height < 2160 || !(hz >= 59.9f && hz <= 60.1f) || types == null) return false;
        for (int type : types) if (type == Display.HdrCapabilities.HDR_TYPE_HDR10) return true;
        return false;
    }

    private static void stop(WebContents page) {
        try { page.evaluateJavaScript(STOP, null); }
        catch (RuntimeException ignored) { /* The old page has already closed. */ }
    }

    public boolean installed() { return installed; }

    // One diagnostic when playback starts. Never read the title, URL, credentials or timestamps.
    public void playbackStarted() {
        if (!installed || owner == null) return;
        int ticket = epoch;
        try {
            owner.evaluateJavaScript(COUNTS, value -> {
                if (ticket != epoch || value == null || !value.matches("\"[0-9]{1,8}(,[0-9]{1,8}){3}\"")) return;
                android.util.Log.i("ShieldHDR", "WebM PQ checks,accepted,buffers,other=" + value);
            });
        } catch (RuntimeException closed) { /* The document may have closed. */ }
    }
    public void documentChanged() {
        // Page commits can reuse a WebContents whose previous document was instrumented.
        ++epoch;
        pending = installed = false;
        next = 0;
    }

    @Override public void accept(WebContents page, Boolean enabled) {
        if (owner != page || !Boolean.TRUE.equals(enabled)) {
            ++epoch;
            if (installed && owner != null) stop(owner);
            installed = pending = false;
            owner = Boolean.TRUE.equals(enabled) ? page : null;
            startupUntil = owner == null ? 0 : SystemClock.uptimeMillis() + 2200;
            next = 0;
        }
        if (owner == null || installed || pending || SystemClock.uptimeMillis() < next) return;
        pending = true;
        int ticket = ++epoch;
        worker.execute(() -> {
            String asset = null;
            try {
                if (ShieldDirect.supported(context)) {
                    if (script == null) {
                        try (InputStream in = context.getAssets().open("shield-webm.js")) {
                            ByteArrayOutputStream bytes = new ByteArrayOutputStream();
                            byte[] block = new byte[4096];
                            for (int n; (n = in.read(block)) != -1;) bytes.write(block, 0, n);
                            script = bytes.toString(StandardCharsets.UTF_8.name());
                        }
                    }
                    asset = script;
                }
            } catch (Exception | LinkageError ignored) { /* Keep the default type checks. */ }
            final String result = asset;
            main.post(() -> onProbe(page, ticket, result));
        });
    }

    // The worker never touches WebContents. A late answer cannot re-enable
    // the extension after a page change, app pause or SDR selection.
    private void onProbe(WebContents page, int ticket, String asset) {
        if (ticket != epoch || owner != page) return;
        pending = false;
        // Until warm-up completes, the existing fast activity poll can
        // recheck on its next tick. No extra timers or blocking on the UI.
        long now = SystemClock.uptimeMillis();
        next = now + (asset == null ? (now < startupUntil ? 120 : 2500) : 0);
        if (asset == null) {
            android.util.Log.i("ShieldHDR", "WebM inactive, checking display and local decoder on the next event");
            if (installed) stop(page);
            installed = false;
            return;
        }
        try {
            installed = true;
            page.evaluateJavaScript(asset, ok -> {
                if (ticket == epoch && owner == page && "true".equals(ok))
                    android.util.Log.i("ShieldHDR", "Single-stream WebM negotiation active");
                if (ticket == epoch && owner == page && !"true".equals(ok)) {
                    installed = false;
                    next = SystemClock.uptimeMillis() + 120;
                }
            });
        } catch (RuntimeException ignored) { installed = false; }
    }
}
