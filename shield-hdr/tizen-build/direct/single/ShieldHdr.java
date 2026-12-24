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
import java.util.regex.Pattern;
import org.chromium.content_public.browser.LoadCommittedDetails;
import org.chromium.content_public.browser.MediaSession;
import org.chromium.content_public.browser.MediaSessionObserver;
import org.chromium.content_public.browser.WebContents;
import org.chromium.content_public.browser.WebContentsObserver;
import org.chromium.services.media_session.MediaMetadata;

/**
 * Cobalt owns the only player. The hook advertises clear WebM PQ support and
 * offers indexed tracks to that player. No other Surface, player or clock.
 */
public final class ShieldHdr {
    private static final ExecutorService WORKER = Executors.newSingleThreadExecutor();
    private static final Pattern HDR = Pattern.compile("\\b(?:HDR(?:10)?|Dolby\\s+Vision)\\b", Pattern.CASE_INSENSITIVE);
    private final Handler main = new Handler(Looper.getMainLooper());
    private final CobaltActivity host;
    private final SharedPreferences prefs;
    private final ShieldWebm webm;
    private final ShieldHdrLayers layers;
    private WebContents page;
    private WebContentsObserver observer;
    private MediaSessionObserver media;
    private int mediaEpoch;
    private boolean active, prefer, menu, fetching, reading;
    private boolean displayedHdr;
    private int surfaceEpoch;
    private int epoch;
    private long retryUntil, readLimit;
    private String script;
    private final Runnable refresh = this::tick;
    private final Runnable picture = () -> main.post(this::pictureChanged);

    public ShieldHdr(CobaltActivity host) {
        this.host = host;
        prefs = host.getSharedPreferences("shield-video", 0);
        prefer = prefs.getBoolean("prefer-hdr", true);
        webm = new ShieldWebm(host, WORKER, () -> schedule(0));
        layers = new ShieldHdrLayers(host);
    }

    private void schedule(long ms) {
        main.removeCallbacks(refresh);
        if (active) main.postDelayed(refresh, ms);
    }

    public void resume() {
        if (active) return;
        active = true;
        ShieldDirect.observePictures(picture, true);
        retryUntil = SystemClock.uptimeMillis() + 4500L;
        schedule(0);
    }

    private void pictureChanged() {
        if (!active) return;
        // Covers a direct PQ stream even if PLAYING preceded the first frame.
        // A seek or surface reuse also invalidates every pending layer check.
        layers.stop();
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
        layers.stop();
        ++surfaceEpoch;
        displayedHdr = false;
        removeMenu();
        detachMedia();
        if (observer != null) observer.observe(null);
        observer = null;
        webm.accept(null, false);
        page = null;
    }

    private void detachMedia() {
        ++mediaEpoch;
        if (media != null) media.stopObserving();
        media = null;
        webm.titleHint(false);
    }

    private void watchMedia() {
        if (!prefer || media != null) return;
        MediaSession session;
        try { session = MediaSession.fromWebContents(page); }
        catch (RuntimeException closed) { return; }
        if (session == null) return;
        // Chromium can synchronously replay metadata inside the constructor.
        // Identity comparison with the not-yet-assigned observer would lose it.
        final int token = ++mediaEpoch;
        media = new MediaSessionObserver(session) {
            @Override public void mediaSessionMetadataChanged(MediaMetadata metadata) {
                if (token != mediaEpoch || !active || !prefer || page != host.getActiveWebContents()) return;
                // A title is only a reason to check for a real PQ track. Never retain it.
                String title = metadata == null ? null : metadata.getTitle();
                webm.titleHint(title != null && HDR.matcher(title).find());
            }
            @Override public void mediaSessionDestroyed() {
                if (token == mediaEpoch) detachMedia();
            }
        };
    }

    public void pause() {
        active = false;
        ShieldDirect.observePictures(picture, false);
        main.removeCallbacks(refresh);
        detach();
    }

    public boolean key(KeyEvent event) {
        if (active && event != null && event.getAction() == KeyEvent.ACTION_DOWN) layers.controls();
        if (active && event != null && event.getAction() == KeyEvent.ACTION_DOWN &&
                event.getRepeatCount() == 0) webm.input();
        if (active && event != null && (event.getKeyCode() == KeyEvent.KEYCODE_DPAD_CENTER ||
                event.getKeyCode() == KeyEvent.KEYCODE_ENTER)) {
            if (event.getAction() == KeyEvent.ACTION_DOWN && event.getRepeatCount() == 0) webm.selected();
            if (event.getAction() == KeyEvent.ACTION_UP) schedule(50);
        }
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
                layers.stop();
                removeMenu();
                webm.titleHint(false);
                webm.documentChanged(details != null && details.isSameDocument());
                retryUntil = SystemClock.uptimeMillis() + 3500L;
                schedule(0);
            }
            @Override public void mediaStartedPlaying() {
                if (this != observer) return;
                ++surfaceEpoch;
                webm.playbackStarted();
                schedule(0);
            }
            @Override public void mediaStoppedPlaying() {
                if (this != observer) return;
                layers.stop();
                schedule(60);
            }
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

    // Android retains the last buffer on Cobalt's reusable SurfaceView.
    // Only recycle that view after leaving the watch page. A pause, seek
    // or the first frames of a successor must keep their existing view.
    private void retireSurface() {
        final int ticket = ++surfaceEpoch;
        final WebContents target = page;
        try {
            target.evaluateJavaScript("window.__shieldWebm?.atMenu?.()", result -> {
                if (!"true".equals(result) || ticket != surfaceEpoch || !active ||
                        page != target || target != host.getActiveWebContents() ||
                        ShieldDirect.isActive() || host.isFinishing() || host.isDestroyed()) return;
                ++surfaceEpoch;
                webm.release();
                host.resetVideoSurface();
                android.util.Log.i("ShieldHDR", "HDR video surface retired on menu");
            });
        } catch (RuntimeException closed) { /* The old view has already been removed. */ }
    }

    private void tick() {
        if (!active) return;
        watch(host.getActiveWebContents());
        if (page == null) { schedule(120); return; }
        webm.accept(page, prefer);
        watchMedia();
        long now = SystemClock.uptimeMillis();
        int state = ShieldDirect.PICTURE_STATE.getAsInt();
        if (state == 2 && prefer && webm.installed()) layers.watch(page);
        else layers.stop();
        if (state == 2 && !displayedHdr) {
            displayedHdr = true;
            ++surfaceEpoch;
        } else if (state == 0 && displayedHdr) {
            displayedHdr = false;
            retireSurface();
        }
        // On stock playback no position polling, network lookup or video layer.
        // An explicit SDR choice keeps just the switch to re-enable HDR available.
        if (state == 0 && prefer) {
            if (menu || reading) removeMenu();
            if (!webm.installed() && now < retryUntil) schedule(125);
            return;
        }
        // Metadata, playback events and remote selections wake us directly.
        // Once a picture is confirmed keep the JS bridge off the normal
        // playback path except for a fallback check for a missed event.
        schedule(state == 1 ? 150 : 2000);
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
                    if (!prefer) { layers.stop(); detachMedia(); }
                    prefs.edit().putBoolean("prefer-hdr", prefer).apply();
                    retryUntil = SystemClock.uptimeMillis() + 3500L;
                    schedule(0);
                }
            });
        } catch (RuntimeException closed) { reading = false; }
    }
}
