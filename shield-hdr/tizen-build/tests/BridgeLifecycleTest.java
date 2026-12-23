package dev.cobalt.coat;

import android.app.Application;
import android.os.Bundle;
import android.os.Looper;
import android.view.KeyEvent;
import android.view.SurfaceView;
import android.view.View;
import java.lang.reflect.Field;
import java.time.Duration;
import org.chromium.content_public.browser.JavaScriptCallback;
import org.chromium.content_public.browser.WebContents;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.Robolectric;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.Shadows;
import org.robolectric.android.controller.ActivityController;
import org.robolectric.annotation.Config;
import org.robolectric.annotation.LooperMode;

import static org.junit.Assert.*;

/** Exercise the actual Java hook without launching YouTube or emulating a TV panel. */
@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34, manifest = Config.NONE, application = Application.class)
@LooperMode(LooperMode.Mode.PAUSED)
public class BridgeLifecycleTest {
    private static final String ID = "abcdefghijk";
    private static class Page implements WebContents {
        JavaScriptCallback callback;
        String last;
        @Override public void evaluateJavaScript(String script, JavaScriptCallback next) {
            if (next != null) { callback = next; last = script; }
        }
    }
    public static class Host extends CobaltActivity {
        Page page = new Page();
        @Override public WebContents getActiveWebContents() { return page; }
    }
    private ActivityController<Host> activity;
    private Host host;
    private ShieldHdr hook;

    private Field field(String name) throws Exception {
        Field f = ShieldHdr.class.getDeclaredField(name);
        f.setAccessible(true);
        return f;
    }

    @Before public void open() {
        activity = Robolectric.buildActivity(Host.class).setup();
        host = activity.get();
        hook = new ShieldHdr(host);
        hook.resume();
    }

    @After public void close() {
        hook.pause();
        activity.pause().stop().destroy();
    }

    private JavaScriptCallback poll() throws Exception {
        ((Runnable) field("tick").get(hook)).run();
        return host.page.callback;
    }

    @Test public void aLateChoiceFromThePreviousPageCannotChangePlayback() throws Exception {
        JavaScriptCallback old = poll();
        host.page = new Page();
        old.handleJavaScriptResult("\"SDR\"");
        assertTrue(field("preferHdr").getBoolean(hook));
        poll().handleJavaScriptResult("\"SDR\"");
        assertFalse(field("preferHdr").getBoolean(hook));
        assertFalse(host.getSharedPreferences("shield-video", 0).getBoolean("prefer-hdr", true));
        ShieldHdr next = new ShieldHdr(host);
        assertFalse(field("preferHdr").getBoolean(next));
        poll().handleJavaScriptResult("\"HDR\"");
        assertTrue(field("preferHdr").getBoolean(hook));
    }

    @Test public void directPlaybackRetiresAProbingFollowerAndWaitsForTheFirstPicture() throws Exception {
        hook.pause();
        java.util.concurrent.atomic.AtomicInteger state = new java.util.concurrent.atomic.AtomicInteger();
        hook = new ShieldHdr(host, state::get);
        hook.resume();
        field("video").set(hook, ID);
        field("pending").set(hook, new Bundle());
        JavaScriptCallback old = poll();
        state.set(1);
        old.handleJavaScriptResult("\"" + ID + ":50:1:1000\"");
        assertEquals("", field("video").get(hook));
        assertNull(field("pending").get(hook));
        poll();
        assertTrue(host.page.last.endsWith(",'','',1,'')"));
        state.set(2);
        JavaScriptCallback current = poll();
        assertTrue(host.page.last.endsWith(",'','',2,'')"));
        current.handleJavaScriptResult("\"SDR\"");
        assertFalse(field("preferHdr").getBoolean(hook));
        assertEquals(2, state.get());
        state.set(0);
        poll();
        assertTrue(host.page.last.endsWith(",'','',0,'')"));
    }

    @Test public void aDirectPollCannotOpenAFollowerAfterTheCodecStops() throws Exception {
        hook.pause();
        java.util.concurrent.atomic.AtomicInteger state = new java.util.concurrent.atomic.AtomicInteger(2);
        hook = new ShieldHdr(host, state::get);
        hook.resume();
        JavaScriptCallback old = poll();
        state.set(0);
        field("video").set(hook, ID);
        Bundle held = new Bundle();
        field("pending").set(hook, held);
        old.handleJavaScriptResult("");
        assertSame(held, field("pending").get(hook));
        poll().handleJavaScriptResult("");
        assertNull(field("pending").get(hook));
    }

    @Test public void remoteKeysAlwaysContinueToCobalt() {
        for (int key : new int[] { KeyEvent.KEYCODE_DPAD_CENTER, KeyEvent.KEYCODE_DPAD_LEFT,
                KeyEvent.KEYCODE_DPAD_DOWN, KeyEvent.KEYCODE_BACK, KeyEvent.KEYCODE_MEDIA_PAUSE }) {
            assertFalse(hook.key(new KeyEvent(KeyEvent.ACTION_DOWN, key)));
            assertFalse(hook.key(new KeyEvent(KeyEvent.ACTION_UP, key)));
        }
    }

    private void detach(String id) throws Exception {
        SurfaceView view = new SurfaceView(host);
        field("source").set(hook, view);
        field("video").set(hook, id);
        View.OnAttachStateChangeListener handler =
                (View.OnAttachStateChangeListener) field("attachment").get(hook);
        handler.onViewDetachedFromWindow(view);
        Shadows.shadowOf(Looper.getMainLooper()).idle();
    }

    @Test public void replacedSurfaceRechecksTheSameVideoOnceAndDoesNotLoop() throws Exception {
        detach(ID);
        assertNull(field("source").get(hook));
        assertEquals("", field("video").get(hook));
        detach(ID);
        assertEquals(ID, field("video").get(hook));
        detach("abcdefghijL");
        assertEquals("", field("video").get(hook));
        Shadows.shadowOf(Looper.getMainLooper()).idleFor(Duration.ofSeconds(16));
        detach("abcdefghijL");
        assertEquals("", field("video").get(hook));
    }

    @Test public void onlyAnEligibleRecordingCanPrepareBeforeTheFirstFrame() throws Exception {
        field("video").set(hook, ID);
        Bundle pending = new Bundle();
        pending.putInt("height", 2160);
        pending.putInt("width", 3840);
        field("pending").set(hook, pending);
        String waiting = "\"" + ID + ":0:2:1000\"";
        poll().handleJavaScriptResult(waiting);
        assertEquals(-1L, field("waitingForSurface").getLong(hook));
        pending.putBoolean("preroll", true);
        for (String value : new String[] {":0:0:1000", ":43:2:1000", ":0:2:2000"}) {
            poll().handleJavaScriptResult("\"" + ID + value + "\"");
            assertEquals(-1L, field("waitingForSurface").getLong(hook));
        }
        poll().handleJavaScriptResult(waiting);
        assertTrue(field("waitingForSurface").getLong(hook) >= 0L);
        assertFalse(field("showing").getBoolean(hook));
        poll().handleJavaScriptResult("\"" + ID + ":0:0:1000\"");
        assertEquals(-1L, field("waitingForSurface").getLong(hook));
    }

    @Test public void aMissingSurfaceIsBoundedAndPausingDoesNotConsumeTheWait() throws Exception {
        field("video").set(hook, ID);
        Bundle pending = new Bundle();
        pending.putInt("height", 2160);
        pending.putInt("width", 3840);
        pending.putBoolean("prime", true);
        field("pending").set(hook, pending);
        String playing = "\"" + ID + ":3000:1:1000\"";
        poll().handleJavaScriptResult(playing);
        assertSame(pending, field("pending").get(hook));
        assertNull(field("layer").get(hook));
        poll().handleJavaScriptResult("\"" + ID + ":3000:0:1000\"");
        Shadows.shadowOf(Looper.getMainLooper()).idleFor(Duration.ofSeconds(6));
        poll().handleJavaScriptResult(playing);
        assertSame(pending, field("pending").get(hook));
        Shadows.shadowOf(Looper.getMainLooper()).idleFor(Duration.ofSeconds(5));
        poll().handleJavaScriptResult(playing);
        assertNull(field("pending").get(hook));
        assertEquals("", field("video").get(hook));
    }

    @Test public void queuedDetachCannotResetANewSourceOrOverrideSdr() throws Exception {
        SurfaceView current = new SurfaceView(host);
        field("source").set(hook, current);
        View.OnAttachStateChangeListener handler =
                (View.OnAttachStateChangeListener) field("attachment").get(hook);
        handler.onViewDetachedFromWindow(new SurfaceView(host));
        Shadows.shadowOf(Looper.getMainLooper()).idle();
        assertSame(current, field("source").get(hook));
        poll().handleJavaScriptResult("\"SDR\"");
        detach(ID);
        assertEquals(ID, field("video").get(hook));
        assertFalse(field("preferHdr").getBoolean(hook));
    }
}
