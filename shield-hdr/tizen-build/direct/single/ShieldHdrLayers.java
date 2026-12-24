package dev.cobalt.coat;

import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.view.View;
import android.view.ViewGroup;
import dev.cobalt.media.ShieldDirect;
import dev.cobalt.media.VideoSurfaceView;
import org.chromium.content_public.browser.WebContents;

/**
 * Shield R composites a transparent 1080p window into every 4K HDR picture.
 * An opaque, full-screen video can occlude that window while it is empty.
 * Keep the original Surface and Cobalt input path throughout the transition.
 */
final class ShieldHdrLayers {
    private final CobaltActivity host;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final Runnable poll = () -> check(false);
    private final Runnable expired = () -> reveal(650);
    private WebContents owner;
    private ShieldHdrUiAlpha alpha;
    private VideoSurfaceView upper;
    private int epoch;
    private boolean firstCheck;

    ShieldHdrLayers(CobaltActivity host) { this.host = host; }

    void watch(WebContents page) {
        if (page == owner || Build.VERSION.SDK_INT != 30) return;
        stop();
        if (page == null || !ShieldDirect.hasPicture()) return;
        owner = page;
        firstCheck = true;
        main.post(poll);
    }

    // Called synchronously before dispatching the original event to Cobalt.
    // Invalidate both the JS response and any outstanding transparency check.
    void controls() {
        if (owner != null) reveal(650);
    }

    void stop() {
        if (owner == null) return;
        owner = null;
        reveal(0);
        if (alpha != null) alpha.close();
        alpha = null;
    }

    private void reveal(long delay) {
        ++epoch;
        main.removeCallbacks(expired);
        main.removeCallbacks(poll);
        if (alpha != null) alpha.cancel();
        if (upper != null) {
            upper.shieldSetZOrder(false);
            upper = null;
        }
        if (owner != null) main.postDelayed(poll, delay);
    }

    private static VideoSurfaceView video(View view) {
        if (view instanceof VideoSurfaceView) return (VideoSurfaceView) view;
        if (view instanceof ViewGroup) {
            ViewGroup group = (ViewGroup) view;
            for (int i = 0; i < group.getChildCount(); i++) {
                VideoSurfaceView child = video(group.getChildAt(i));
                if (child != null) return child;
            }
        }
        return null;
    }

    private boolean fullScreen(VideoSurfaceView surface) {
        View root = host.getWindow().peekDecorView();
        if (surface == null || root == null || surface.getRootView() != root ||
                !surface.isShown() || !surface.isAttachedToWindow() ||
                !surface.getHolder().getSurface().isValid() ||
                surface.getWidth() != root.getWidth() || surface.getHeight() != root.getHeight())
            return false;
        int[] xy = new int[2];
        surface.getLocationInWindow(xy);
        return xy[0] == 0 && xy[1] == 0;
    }

    private boolean playing() {
        return owner != null && owner == host.getActiveWebContents() &&
                !host.isFinishing() && !host.isDestroyed() && ShieldDirect.hasPicture();
    }

    private void check(boolean verifiedEmpty) {
        if (!playing()) { stop(); return; }
        if (!host.hasWindowFocus()) { reveal(650); return; }
        int ticket = ++epoch;
        main.postDelayed(expired, 500);
        try {
            owner.evaluateJavaScript("window.__shieldWebm?.unobstructed?.()===true", value -> {
                if (ticket != epoch) return;
                main.removeCallbacks(expired);
                if (!playing()) { stop(); return; }
                if (!"true".equals(value) || !host.hasWindowFocus()) { reveal(350); return; }
                if (upper == null) {
                    VideoSurfaceView surface = video(host.getWindow().getDecorView());
                    if (!fullScreen(surface)) { reveal(1000); return; }
                    if (!verifiedEmpty) {
                        // Only inspect our own translucent window on entry. A remote
                        // press, a stale check or a busy renderer always wins.
                        if (alpha == null) alpha = new ShieldHdrUiAlpha();
                        alpha.check(host.getWindow(), blank -> {
                            if (ticket != epoch) return;
                            // The first check can race the final loading paint.
                            // Retry that transition once, then use the usual delay.
                            long retry = firstCheck ? 220 : 750;
                            firstCheck = false;
                            if (blank && fullScreen(surface)) check(true);
                            else reveal(retry);
                        });
                        return;
                    }
                    surface.shieldSetZOrder(true);
                    upper = surface;
                } else if (!fullScreen(upper)) { reveal(350); return; }
                main.postDelayed(poll, 280);
            });
        } catch (RuntimeException closed) { stop(); }
    }

}
