package dev.cobalt.coat;

import android.app.Application;
import android.graphics.Bitmap;
import android.graphics.SurfaceTexture;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.view.KeyEvent;
import android.view.PixelCopy;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import dev.cobalt.media.ShieldDirect;
import dev.cobalt.media.VideoSurfaceView;
import java.time.Duration;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.Executor;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.function.Consumer;
import org.chromium.content_public.browser.JavaScriptCallback;
import org.chromium.content_public.browser.WebContents;
import org.chromium.url.GURL;
import org.junit.*;
import org.junit.runner.RunWith;
import org.robolectric.*;
import org.robolectric.android.controller.ActivityController;
import org.robolectric.annotation.*;
import org.robolectric.shadows.ShadowSurfaceView.FakeSurfaceHolder;
import static org.junit.Assert.*;
import static org.robolectric.util.ReflectionHelpers.*;

@RunWith(RobolectricTestRunner.class)
@Config(sdk=34, manifest=Config.NONE, application=Application.class, shadows=ShieldHdrLayersTest.Copy.class)
@LooperMode(LooperMode.Mode.PAUSED)
public class ShieldHdrLayersTest {
    public static class Host extends CobaltActivity implements WebContents {
        final ArrayDeque<JavaScriptCallback> checks = new ArrayDeque<>();
        final List<Boolean> order = new ArrayList<>();
        @Override public WebContents getActiveWebContents() { return this; }
        @Override public GURL getLastCommittedUrl() { return new GURL("https://www.youtube.com/tv#/watch?v=abcdefghijk"); }
        @Override public void evaluateJavaScript(String js, JavaScriptCallback callback) {
            if (js.contains(".unobstructed")) checks.add(callback);
        }
    }

    // Complete only when requested, including after cancellation or teardown.
    @Implements(PixelCopy.class)
    public static class Copy {
        static Consumer<Boolean> finish;
        static int count;
        @Implementation protected static void request(Window source, Bitmap image,
                PixelCopy.OnPixelCopyFinishedListener callback, Handler handler) {
            assertNull("only one capture can be outstanding", finish);
            ++count;
            finish = blank -> {
                finish = null;
                image.eraseColor(0);
                if (!blank) image.setPixel(image.getWidth() - 1, image.getHeight() - 1, 0xffffffff);
                callback.onPixelCopyFinished(PixelCopy.SUCCESS);
            };
        }
    }

    private ActivityController<Host> activity;
    private Host host;
    private SurfaceTexture texture;
    private Surface buffer;
    private ShieldHdr player;
    private final AtomicInteger active = getStaticField(ShieldDirect.class, "active");
    private final AtomicInteger presenting = getStaticField(ShieldDirect.class, "presenting");

    private static void advance(long ms) {
        Shadows.shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(ms));
    }

    @Before public void open() {
        Copy.count = 0;
        activity = Robolectric.buildActivity(Host.class).setup().windowFocusChanged(true);
        host = activity.get();
        ViewGroup root = (ViewGroup)host.getWindow().getDecorView();
        texture = new SurfaceTexture(0);
        buffer = new Surface(texture);
        SurfaceHolder holder = new FakeSurfaceHolder() {
            @Override public Surface getSurface() { return buffer; }
        };
        VideoSurfaceView video = new VideoSurfaceView(host) {
            @Override public SurfaceHolder getHolder() { return holder; }
            @Override public void shieldSetZOrder(boolean front) { host.order.add(front); }
        };
        root.addView(video);
        // Robolectric's fake window manager leaves the decor marked GONE.
        setField(getField(root, "mAttachInfo"), "mWindowVisibility", View.VISIBLE);
        video.layout(0, 0, root.getWidth(), root.getHeight());
        player = new ShieldHdr(host);
        // Skip asset reads and run the initial capability check inline.
        setField(player, "script", "test");
        Object webm = getField(player, "webm");
        setField(webm, "worker", (Executor) Runnable::run);
        player.resume();
        advance(0);
        setField(webm, "installed", true);
        assertTrue(host.hasWindowFocus());
        assertTrue(video.getHolder().getSurface().isValid());
        assertEquals(View.VISIBLE, root.getWindowVisibility());
    }

    @After public void close() {
        player.pause();
        if (Copy.finish != null) Copy.finish.accept(true);
        advance(0);
        active.set(0);
        presenting.set(0);
        activity.pause().stop().destroy();
        buffer.release();
        texture.release();
    }

    private void picture(boolean visible) {
        active.set(visible ? 1 : 0);
        presenting.set(visible ? 1 : 0);
        callStaticMethod(ShieldDirect.class, "notifyPictureChange");
        // The offline suite has an API 34 runtime. Exercise the Shield's R gate
        // only while delivering the codec event, then restore that runtime.
        int api = Build.VERSION.SDK_INT;
        setStaticField(Build.VERSION.class, "SDK_INT", 30);
        try { advance(0); }
        finally { setStaticField(Build.VERSION.class, "SDK_INT", api); }
        if (visible) {
            ShieldHdrUiAlpha alpha = new ShieldHdrUiAlpha();
            // Use the test clock for work scheduling as well as callbacks.
            setField(alpha, "worker", new Handler(Looper.getMainLooper()));
            setField(getField(player, "layers"), "alpha", alpha);
        }
    }

    private void idleOverlay() {
        assertEquals(1, host.checks.size());
        host.checks.remove().handleJavaScriptResult("true");
        advance(0);
    }

    private void finishCopy(boolean blank) {
        assertNotNull(Copy.finish);
        Copy.finish.accept(blank);
        advance(0);
    }

    private void foreground() {
        picture(true);
        idleOverlay();
        finishCopy(true);
        assertTrue(host.order.isEmpty());
        idleOverlay();
        assertEquals(List.of(true), host.order);
    }

    @Test public void ordinaryPlaybackAndOtherAndroidVersionsDoNotStartLayerChecks() {
        picture(false);
        advance(1000);
        assertTrue(host.checks.isEmpty());
        active.set(1);
        presenting.set(1);
        callStaticMethod(ShieldDirect.class, "notifyPictureChange");
        advance(1000);
        assertTrue(host.checks.isEmpty());
        assertEquals(0, Copy.count);
        assertTrue(host.order.isEmpty());
    }

    @Test public void aVisiblePixelOrAChangedMenuBetweenChecksPreventsPromotion() {
        picture(true);
        idleOverlay();
        finishCopy(false);
        assertTrue(host.order.isEmpty());
        assertTrue(host.checks.isEmpty());
        advance(220);
        idleOverlay();
        finishCopy(true);
        host.checks.remove().handleJavaScriptResult("false");
        assertTrue(host.order.isEmpty());
    }

    @Test public void aMissingJavaScriptReplyRestoresControlsAndALateReplyCannotHideThem() {
        foreground();
        advance(280); // Next idle poll.
        advance(500); // Missing reply deadline.
        assertEquals(List.of(true, false), host.order);
        idleOverlay();
        assertEquals(List.of(true, false), host.order);
        assertEquals(1, Copy.count);
    }

    @Test public void remoteRestoresControlsBeforeReturningTheOriginalKey() {
        foreground();
        advance(280);
        idleOverlay();
        assertEquals("no continuous capture", 1, Copy.count);
        assertFalse(player.key(new KeyEvent(KeyEvent.ACTION_DOWN, KeyEvent.KEYCODE_DPAD_LEFT)));
        assertEquals(List.of(true, false), host.order);
        advance(600);
        assertTrue(host.checks.isEmpty());
    }

    @Test public void controlsCancelAnInFlightCopyAndAnOldPageReply() {
        picture(true);
        idleOverlay();
        assertFalse(player.key(new KeyEvent(KeyEvent.ACTION_DOWN, KeyEvent.KEYCODE_DPAD_DOWN)));
        finishCopy(true);
        assertTrue(host.checks.isEmpty());
        advance(650);
        idleOverlay();
        finishCopy(true);
        assertFalse(player.key(new KeyEvent(KeyEvent.ACTION_DOWN, KeyEvent.KEYCODE_BACK)));
        idleOverlay();
        assertTrue(host.order.isEmpty());
    }

    @Test public void pauseRestoresControlsAndInvalidatesPendingChecks() {
        foreground();
        advance(280);
        player.pause();
        assertEquals(List.of(true, false), host.order);
        idleOverlay();
        advance(2000);
        assertTrue(host.checks.isEmpty());
        assertEquals(List.of(true, false), host.order);
    }

    @Test public void pausingWhileCopyingDiscardsThePendingWindowImage() {
        picture(true);
        idleOverlay();
        player.pause();
        finishCopy(true);
        advance(2000);
        assertTrue(host.checks.isEmpty());
        assertTrue(host.order.isEmpty());
    }

    @Test public void losingTheHdrPictureReleasesTheSurfaceWithoutWaitingForTheNextPoll() {
        foreground();
        picture(false);
        assertEquals(List.of(true, false), host.order);
        advance(1000);
        assertTrue(host.checks.isEmpty());
    }
}
