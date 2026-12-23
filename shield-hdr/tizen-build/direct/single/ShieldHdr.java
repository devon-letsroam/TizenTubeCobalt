package dev.cobalt.coat;

import android.content.SharedPreferences;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.view.KeyEvent;
import dev.cobalt.media.ShieldDirect;
import dev.cobalt.media.ShieldWebm;
import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import org.chromium.content_public.browser.LoadCommittedDetails;
import org.chromium.content_public.browser.WebContents;
import org.chromium.content_public.browser.WebContentsObserver;

/**
 * Cobalt owns the only player. The hook advertises clear WebM PQ support and
 * shows its state. It never requests another URL, Surface, audio or clock.
 */
public final class ShieldHdr {
    private static final ExecutorService WORKER = Executors.newSingleThreadExecutor();
    private final Handler main = new Handler(Looper.getMainLooper());
    private final CobaltActivity host;
    private final SharedPreferences prefs;
    private final ShieldWebm webm;
    private WebContents page;
    private WebContentsObserver observer;
    private boolean active, prefer, menu, fetching, reading;
    private int epoch;
    private long retryUntil, readLimit;
    private String script;
    private final Runnable refresh = this::tick;

    public ShieldHdr(CobaltActivity host) {
        this.host = host;
        prefs = host.getSharedPreferences("shield-video", 0);
        prefer = prefs.getBoolean("prefer-hdr", true);
        webm = new ShieldWebm(host, WORKER);
    }

    private void schedule(long ms) {
        main.removeCallbacks(refresh);
        if (active) main.postDelayed(refresh, ms);
    }

    public void resume() {
        if (active) return;
        active = true;
        retryUntil = SystemClock.uptimeMillis() + 4500L;
        schedule(0);
    }

    private void removeMenu() {
        ++epoch;
        reading = false;
        if (menu && page != null) {
            try { page.evaluateJavaScript("window.__shieldRange?.detach()", null); }
            catch (RuntimeException closed) { /* The page has already gone away. */ }
        }
        menu = false;
    }

    private void detach() {
        removeMenu();
        if (observer != null) observer.observe(null);
        observer = null;
        webm.accept(null, false);
        page = null;
    }

    public void pause() {
        active = false;
        main.removeCallbacks(refresh);
        detach();
    }

    public boolean key(KeyEvent event) {
        if (active && event != null && event.getAction() == KeyEvent.ACTION_UP &&
                (event.getKeyCode() == KeyEvent.KEYCODE_DPAD_CENTER ||
                 event.getKeyCode() == KeyEvent.KEYCODE_ENTER)) schedule(50);
        return false;
    }

    private void watch(WebContents next) {
        if (page == next) return;
        detach();
        page = next;
        if (next == null) return;
        retryUntil = SystemClock.uptimeMillis() + 4500L;
        observer = new WebContentsObserver(next) {
            @Override public void navigationEntryCommitted(LoadCommittedDetails details) {
                if (this != observer) return;
                removeMenu();
                webm.documentChanged();
                retryUntil = SystemClock.uptimeMillis() + 3500L;
                schedule(0);
            }
            @Override public void mediaStartedPlaying() {
                if (this != observer) return;
                webm.playbackStarted();
                schedule(0);
            }
            @Override public void mediaStoppedPlaying() { if (this == observer) schedule(60); }
            @Override public void webContentsDestroyed() {
                if (this != observer) return;
                page = null;
                observer = null;
                detach();
                schedule(120);
            }
        };
    }

    private void loadMenu() {
        if (fetching) return;
        fetching = true;
        WORKER.execute(() -> {
            try (InputStream in = host.getAssets().open("shield-range.js")) {
                ByteArrayOutputStream buf = new ByteArrayOutputStream();
                byte[] block = new byte[4096];
                for (int n; (n = in.read(block)) > 0;) buf.write(block, 0, n);
                String text = buf.toString(StandardCharsets.UTF_8.name());
                main.post(() -> { script = text; fetching = false; schedule(0); });
            } catch (Exception unavailable) {
                main.post(() -> fetching = false);
            }
        });
    }

    private void tick() {
        if (!active) return;
        watch(host.getActiveWebContents());
        if (page == null) { schedule(120); return; }
        webm.accept(page, prefer);
        long now = SystemClock.uptimeMillis();
        int state = ShieldDirect.PICTURE_STATE.getAsInt();
        // On stock playback no position polling, network lookup or video layer.
        // An explicit SDR choice keeps just the switch to re-enable HDR available.
        if (state == 0 && prefer) {
            if (menu || reading) removeMenu();
            if (!webm.installed() && now < retryUntil) schedule(125);
            return;
        }
        schedule(state == 1 ? 150 : 500);
        if (script == null) { loadMenu(); return; }
        if (reading && now < readLimit) return;
        final int token = ++epoch;
        final WebContents target = page;
        reading = true;
        readLimit = now + 1000;
        String status = state == 1 ? "null" : state == 2 ? "true" : "false";
        String js = "(()=>{const id=(location.href.match(/(?:[?&]v=|[/]shorts[/])([a-zA-Z0-9_-]{11})(?=[&#?/]|$)/)||[])[1];"+
                "if(!id||document.querySelector('.html5-video-player')?.classList.contains('ad-showing')){"+
                "window.__shieldRange?.detach();return ''}"+
                "if(!window.__shieldRange)return 'install';"+
                "return window.__shieldRange.sync("+prefer+","+status+",false,true,'',id)})()";
        try {
            target.evaluateJavaScript(js, value -> {
                if (token != epoch || !active || target != page || target != host.getActiveWebContents()) return;
                reading = false;
                if ("\"install\"".equals(value)) {
                    if (state == 0 && prefer) return;
                    try {
                        target.evaluateJavaScript(script, null);
                        menu = true;
                    } catch (RuntimeException closed) { return; }
                    schedule(70);
                } else if ("\"SDR\"".equals(value) || "\"HDR\"".equals(value)) {
                    prefer = "\"HDR\"".equals(value);
                    prefs.edit().putBoolean("prefer-hdr", prefer).apply();
                    retryUntil = SystemClock.uptimeMillis() + 3500L;
                    schedule(0);
                }
            });
        } catch (RuntimeException closed) { reading = false; }
    }
}
