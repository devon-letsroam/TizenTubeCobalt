package dev.cobalt.media;

import android.app.Activity;
import android.content.Context;
import android.graphics.Color;
import android.graphics.drawable.ColorDrawable;
import android.hardware.display.DisplayManager;
import android.os.Bundle;
import android.os.Handler;
import android.util.Log;
import android.os.Looper;
import android.os.SystemClock;
import android.view.Display;
import android.view.View;
import android.view.ViewOverlay;
import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.Executor;
import java.util.concurrent.Executors;
import java.util.function.BiConsumer;
import org.chromium.content_public.browser.WebContents;

/** Only packaged by the optional clear WebM review build. */
public final class ShieldWebm implements BiConsumer<WebContents, Boolean> {
    private static final String STOP = "window.__shieldWebm?.stop()";
    private static final String TV_PAGE =
            "location.origin==='https://www.youtube.com' && /^[/]tv[/]?$/.test(location.pathname) && ";
    private static final String TAG = "ShieldHDR";
    private static final Executor TRACKS = Executors.newSingleThreadExecutor();
    private final Runnable changed;
    private Object lease;
    private String video;
    private long deadline;
    private boolean started;
    private boolean received;
    private long retrySelectionUntil;
    private boolean signInRequired;
    private boolean titleHasHdr;
    private final Runnable check = this::checkPicture;
    private Runnable wake;
    private final Runnable inspect = () -> inspectPage(null);
    private final Context context;
    private final Executor worker;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final Handoff handoff;
    private String script; // worker only
    private WebContents owner;
    private boolean installed;
    private boolean sameDocument;
    private boolean pending;
    private int epoch;
    private long next;
    private long startupUntil;
    private int selectionChecks;
    private int selectionEpoch;
    private boolean successor;

    public ShieldWebm(Activity host, Executor worker) {
        this(host, worker, () -> {});
    }

    public ShieldWebm(Activity host, Executor worker, Runnable changed) {
        this.changed = changed;
        handoff = new Handoff(host, main);
        Context app = host.getApplicationContext();
        context = app;
        this.worker = worker;
        ShieldDirect.pqDisplay = () -> supportedDisplay(app);
    }

    // One drawable above Cobalt's video and controls. It takes no input or
    // focus, and leaves the video surface attached while HDMI switches.
    static final class Handoff {
        private final Activity host;
        private final Handler main;
        private final Runnable timeout = this::dismiss;
        private final ColorDrawable black = new ColorDrawable(Color.BLACK);
        private ViewOverlay overlay;
        private boolean dismissed;

        Handoff(Activity host, Handler main) {
            this.host = host;
            this.main = main;
        }

        void reset() {
            dismiss();
            dismissed = false;
        }

        void show(long limitMs) {
            if (dismissed || host.isFinishing() || host.isDestroyed()) return;
            if (overlay == null) {
                View decor = host.getWindow().getDecorView();
                if (!decor.isAttachedToWindow() || decor.getWidth() <= 0 || decor.getHeight() <= 0) return;
                black.setBounds(0, 0, decor.getWidth(), decor.getHeight());
                overlay = decor.getOverlay();
                overlay.add(black);
            }
            main.removeCallbacks(timeout);
            main.postDelayed(timeout, limitMs);
        }

        void pictureQueued(long queuedNs) {
            if (overlay == null) return;
            // The decoder stamps the successful queue using System.nanoTime().
            // Only wait out the remaining scanout lead after the main thread wakes.
            long elapsed = queuedNs > 0 ? Math.max(0, (System.nanoTime() - queuedNs) / 1_000_000) : 0;
            if (elapsed >= 50) dismiss();
            else show(50 - elapsed);
        }

        void dismiss() {
            dismissed = true;
            if (overlay == null) return;
            main.removeCallbacks(timeout);
            overlay.remove(black);
            overlay = null;
        }
    }

    public void input() {
        if (lease != null && !received) handoff.dismiss();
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

    // YouTube's Try again action can start a new SDR player on the old
    // watch URL. Only allow a user selection after the PQ codec stopped
    // to reopen that confirmed session. Never loop on a failed handoff.
    public void selected() {
        if (received && !ShieldDirect.isActive()) {
            retrySelectionUntil = SystemClock.uptimeMillis() + 6000L;
            // Let the key reach YouTube, then ask its existing player once.
            // Only an actual retry still awaiting a response can extend this.
            selectionChecks = 0;
            main.removeCallbacks(inspect);
            main.postDelayed(inspect, 50);
        }
    }

    public void titleHint(boolean hdr) {
        if (titleHasHdr == hdr) return;
        titleHasHdr = hdr;
        if (hdr && installed && owner != null) {
            selectionChecks = 0;
            main.removeCallbacks(inspect);
            main.post(inspect);
        }
    }

    // Watch only actual playback starts and document changes. No continuous
    // polling on ordinary streams. Never log the ID, response, URL or title.
    public void playbackStarted() {
        // A real play event may follow a slow initial response. Only external
        // events restart the local budget, never a scheduled retry.
        selectionChecks = 0;
        inspectPage(null);
    }

    // A Short or autoplay successor can start before the old PQ codec closes.
    // Re-read the current page once on retirement, never replay a cached result.
    private void inspectSuccessor() {
        if (successor && !ShieldDirect.isActive()) playbackStarted();
    }

    private void inspectPage(String fallback) {
        main.removeCallbacks(inspect);
        if (!installed || owner == null || signInRequired) return;
        int ticket = epoch, selection = selectionEpoch;
        final Object prior = lease;
        // A browser-selected PQ stream has no indexed lookup ID. Keep a
        // successor's one-use hint until that codec also leaves the surface.
        boolean busy = ShieldDirect.isActive();
        if (!busy) successor = false;
        boolean reselected = received && retrySelectionUntil > SystemClock.uptimeMillis() && !busy;
        try {
            String js = "window.__shieldWebm?.request?.(" + titleHasHdr + "," + reselected +
                    (busy ? ",true)" : ")");
            if (fallback != null)
                js = TV_PAGE +
                        "window.__shieldWebm?.active===true && " + js;
            owner.evaluateJavaScript(js, value -> {
                if (ticket != epoch || selection != selectionEpoch) return;
                // A successful request always returns a string, including empty for SDR.
                // Restore the normal installation path if the hook disappeared.
                if (fallback != null && (value == null || !value.startsWith("\""))) {
                    installed = false;
                    onProbe(owner, ticket, fallback);
                    return;
                }
                if (value == null) return;
                if ("\"wait\"".equals(value)) {
                    // Wait locally for the current watch response. No network
                    // work until the document confirms an eligible source.
                    // Sample the first 400ms evenly, then back off.
                    // The overall delay budget remains 1.6s before callbacks.
                    if (++selectionChecks <= 14) {
                        main.removeCallbacks(inspect);
                        main.postDelayed(inspect, selectionChecks <= 8 ? 50L : 200L);
                    }
                    return;
                }
                selectionChecks = 0;
                successor = false;
                if ("\"stock\"".equals(value)) {
                    if (prior == lease) release();
                    return;
                }
                if (!value.matches("\"[svSV=][A-Za-z0-9_-]{11}\"")) {
                    if ("\"home\"".equals(value)) release();
                    return;
                }
                String id = value.substring(2, 13);
                if (id.equals(video) && (!reselected || prior != lease || value.charAt(1) == '=' ||
                        ShieldDirect.isActive())) return;
                release();
                if (value.charAt(1) == '=') return;
                if (busy) {
                    successor = true;
                    inspectSuccessor(); // The codec may have closed during JS evaluation.
                    return;
                }
                if (ShieldDirect.isActive()) return;
                final Object key = new Object();
                lease = key;
                video = id;
                final char kind = value.charAt(1);
                final boolean pagePq = kind == 'S' || kind == 'V';
                if (pagePq) handoff.show(1800);
                Log.i(TAG, "Checking indexed HDR tracks");
                TRACKS.execute(() -> {
                    Bundle answer = ShieldDirect.tracks(context, id, kind == 's' || kind == 'S', pagePq);
                    main.post(() -> onTracks(key, id, answer));
                });
            });
        } catch (RuntimeException closed) {
            if (ticket == epoch && fallback != null) installed = false;
        }
    }

    private void stopChecking() {
        main.removeCallbacks(check);
        if (wake != null) ShieldDirect.pictureReady.compareAndSet(wake, null);
        wake = null;
    }

    // A reply about an old load must not cancel a newer selection's probe.
    private void retireHandoff() {
        stopChecking();
        handoff.reset();
        lease = null;
        video = null;
        received = false;
        retrySelectionUntil = 0;
    }

    public void release() {
        ++selectionEpoch;
        selectionChecks = 0;
        successor = false;
        main.removeCallbacks(inspect);
        retireHandoff();
    }

    private void onTracks(Object key, String id, Bundle answer) {
        if (lease != key) return;
        // A native PQ codec may have started during the asynchronous lookup.
        if (!installed || owner == null || ShieldDirect.isActive()) { release(); return; }
        String data = answer == null ? null : answer.getString("tracks");
        if (data == null || data.length() > 24576) {
            handoff.dismiss();
            signInRequired = answer != null && answer.getBoolean("loginRequired");
            Log.i(TAG, signInRequired ? "Sign in required for indexed HDR" : "No eligible indexed HDR pair");
            lease = null; // No source was created. Don't retry on pause/resume of this video.
            return;
        }
        try {
            // Recheck the committed origin before passing ephemeral media addresses.
            org.chromium.url.GURL url = owner.getLastCommittedUrl();
            if (url == null || !url.getSpec().matches("https://www\\.youtube\\.com/tv/?([?#].*)?")) {
                release();
                return;
            }
            String js = TV_PAGE + "window.__shieldWebm?.switchTrack('" + id +
                    "',JSON.parse(" + org.json.JSONObject.quote(data) + "))===1 && " +
                    "(window.__shieldWebm?.handoff?.('" + id + "') ?? 1)";
            started = false;
            deadline = SystemClock.uptimeMillis() + 4500;
            handoff.show(4500);
            wake = () -> main.post(() -> {
                if (lease == key && !received && ShieldDirect.hasPicture()) checkPicture();
            });
            ShieldDirect.pictureReady.set(wake);
            main.postDelayed(check, 150);
            owner.evaluateJavaScript(js, result -> {
                if (lease != key) return;
                if ("2".equals(result)) {
                    // A 250ms resume read can be abandoned after replying.
                    // Ask only once after its deadline, never on ordinary loads.
                    main.postDelayed(() -> checkResume(key, id), 300);
                    return;
                }
                boolean ok = "1".equals(result);
                Log.i(TAG, ok ? "Indexed HDR handed to Cobalt" : "Indexed HDR skipped by page");
                if (!ok) retireHandoff();
            });
        } catch (RuntimeException closed) { release(); }
    }

    private void checkResume(Object key, String id) {
        if (lease != key || received || !installed || owner == null) return;
        try {
            owner.evaluateJavaScript(TV_PAGE + "window.__shieldWebm?.handoff?.('" + id + "')", result -> {
                if (lease == key && !received && "0".equals(result)) retireHandoff();
            });
        } catch (RuntimeException closed) { /* The normal timeout remains armed. */ }
    }

    private void checkPicture() {
        if (lease == null || owner == null || received) return;
        if (ShieldDirect.hasPicture()) {
            stopChecking();
            received = true;
            handoff.pictureQueued(ShieldDirect.firstQueueNs);
            Log.i(TAG, "Indexed HDR picture received");
            try { owner.evaluateJavaScript("window.__shieldWebm?.picture?.('" + video + "')", null); }
            catch (RuntimeException closed) { /* The old document was replaced. */ }
            changed.run();
            return;
        }
        // A resumed WebM can need up to one full cluster of decode-only
        // pictures before its first visible timestamp. Bound that wait too.
        if (!started && ShieldDirect.isActive()) {
            started = true;
            deadline = Math.max(deadline, SystemClock.uptimeMillis() + 6800);
        }
        if (SystemClock.uptimeMillis() < deadline) { main.postDelayed(check, 120); return; }
        Log.i(TAG, "Indexed HDR timed out, restoring regular playback");
        try { owner.evaluateJavaScript("window.__shieldWebm?.rollback('" + video + "')", null); }
        catch (RuntimeException closed) { /* The original page was closed. */ }
        release();
    }

    public void documentChanged(boolean retained) {
        // A hash or History API navigation keeps the document and its installed hook.
        sameDocument = retained && (installed || sameDocument);
        ++epoch;
        // A full navigation creates a fresh player even if the URL and
        // WebContents are unchanged. Never deliver the old source or wakeup.
        if (retained) handoff.dismiss();
        else release();
        successor = false;
        selectionChecks = 0;
        main.removeCallbacks(inspect);
        pending = installed = false;
        next = 0;
    }

    @Override public void accept(WebContents page, Boolean enabled) {
        if (owner != page || !Boolean.TRUE.equals(enabled)) {
            ++epoch;
            titleHasHdr = false;
            main.removeCallbacks(inspect);
            release();
            if ((installed || sameDocument) && owner != null) stop(owner);
            installed = sameDocument = pending = false;
            owner = Boolean.TRUE.equals(enabled) ? page : null;
            startupUntil = owner == null ? 0 : SystemClock.uptimeMillis() + 2200;
            next = 0;
        }
        if (installed) {
            // A browser-selected PQ picture can arrive before the optional
            // indexed lookup. Retire only that lookup, leaving newer page
            // inspections and handed-off sessions (wake/received) intact.
            if (lease != null && wake == null && !received && ShieldDirect.hasPicture()) {
                lease = null;
                video = null;
                handoff.pictureQueued(ShieldDirect.firstQueueNs);
            }
            inspectSuccessor();
            return;
        }
        if (owner == null || pending || SystemClock.uptimeMillis() < next) return;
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
            if (installed || sameDocument) stop(page);
            installed = sameDocument = false;
            return;
        }
        // We still verify the display, preference and local decoder on the
        // worker. On a route change, ask the existing hook in a single call.
        boolean reuse = sameDocument && !signInRequired;
        sameDocument = false;
        if (reuse) {
            installed = true;
            inspectPage(asset);
            return;
        }
        try {
            installed = true;
            page.evaluateJavaScript(asset, ok -> {
                if (ticket == epoch && owner == page && "true".equals(ok)) {
                    Log.i(TAG, "Single-stream WebM negotiation active");
                    main.removeCallbacks(inspect);
                    main.post(inspect);
                }
                if (ticket == epoch && owner == page && !"true".equals(ok)) {
                    installed = false;
                    next = SystemClock.uptimeMillis() + 120;
                }
            });
        } catch (RuntimeException ignored) { installed = false; }
    }
}
