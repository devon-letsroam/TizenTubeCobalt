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
import org.robolectric.shadow.api.Shadow;
import org.robolectric.util.ReflectionHelpers.ClassParameter;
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
        String address = "https://www.youtube.com/tv#/watch?v=" + ID;
        int writes;
        @Override public org.chromium.url.GURL getLastCommittedUrl() {
            return new org.chromium.url.GURL(address);
        }
        int reads;
        @Override public void evaluateJavaScript(String script, JavaScriptCallback next) {
            if (next == null) ++writes;
            if (next != null) { ++reads; callback = next; last = script; }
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

    @Before public void open() throws Exception {
        activity = Robolectric.buildActivity(Host.class).setup();
        host = activity.get();
        hook = new ShieldHdr(host);
        hook.resume();
        field("eligible").set(hook, ID); // playback tests start with a confirmed HDR ID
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
        poll().handleJavaScriptResult("\"\""); // the replacement starts in discovery
        field("eligible").set(hook, ID);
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
        assertEquals(field("CHECK").get(null), host.page.last);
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
        // The end of a direct session cannot own the pending surface.
        host.page.address = "https://www.youtube.com/tv#/browse";
        poll();
        assertNull(field("pending").get(hook));
    }

    @Test public void aBusyBrowserKeepsOneReadAndFollowsUpOnceWhenItAnswers() throws Exception {
        JavaScriptCallback first = poll();
        for (int i = 0; i < 12; ++i) {
            assertFalse(hook.key(new KeyEvent(KeyEvent.ACTION_UP, KeyEvent.KEYCODE_ENTER)));
            Shadows.shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(45));
        }
        assertEquals(1, host.page.reads);
        first.handleJavaScriptResult("\"\"");
        Shadows.shadowOf(Looper.getMainLooper()).idle();
        assertEquals(2, host.page.reads);
        host.page.callback.handleJavaScriptResult("\"SDR\"");
        assertFalse(field("preferHdr").getBoolean(hook));
    }

    @Test public void aLostReadExpiresAndCannotReplaceANewerChoice() throws Exception {
        JavaScriptCallback old = poll();
        Shadows.shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(1120));
        assertEquals(2, host.page.reads);
        JavaScriptCallback current = host.page.callback;
        assertNotSame(old, current);
        current.handleJavaScriptResult("\"SDR\"");
        old.handleJavaScriptResult("\"HDR\"");
        assertFalse(field("preferHdr").getBoolean(hook));
    }

    @Test public void returningToTheSamePageInvalidatesRequestsFromBeforePause() throws Exception {
        JavaScriptCallback old = poll();
        hook.pause();
        hook.resume();
        old.handleJavaScriptResult("\"SDR\"");
        assertTrue(field("preferHdr").getBoolean(hook));
        assertNotSame(old, poll());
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

    private org.chromium.content_public.browser.WebContentsObserver observer() throws Exception {
        return (org.chromium.content_public.browser.WebContentsObserver) field("observer").get(hook);
    }

    private void sendRemote(android.os.ResultReceiver signal, int code) {
        // Robolectric's shadow calls onReceiveResult on the parcel copy.
        // Exercise Android's send implementation through its actual binder.
        Shadow.directlyOn(signal, android.os.ResultReceiver.class, "send",
                ClassParameter.from(int.class, code), ClassParameter.from(Bundle.class, null));
    }

    @Test public void readySignalOnlyRechecksTheCurrentClockAndNeverUncoversVideo() throws Exception {
        field("readingMenu").set(hook, true);
        poll().handleJavaScriptResult(null);
        field("opened").set(hook, true);
        android.os.ResultReceiver signal = new ShieldHdr.ReadySignal(hook).forProvider();
        assertEquals(android.os.ResultReceiver.class, signal.getClass());
        int before = host.page.reads;
        sendRemote(signal, 0);
        Shadows.shadowOf(Looper.getMainLooper()).idle();
        assertEquals(before, host.page.reads);
        sendRemote(signal, 1);
        Shadows.shadowOf(Looper.getMainLooper()).idle();
        assertEquals(before + 1, host.page.reads);
        assertFalse(field("showing").getBoolean(hook));
        assertEquals("", field("label").get(hook));
        host.page.callback.handleJavaScriptResult(null);
        sendRemote(signal, 1);
        Shadows.shadowOf(Looper.getMainLooper()).idle();
        assertEquals(before + 1, host.page.reads);
    }

    @Test public void staleReadySignalDoesNotWakeAReplacementVideo() throws Exception {
        field("readingMenu").set(hook, true);
        poll().handleJavaScriptResult(null);
        field("opened").set(hook, true);
        ShieldHdr.ReadySignal previous = new ShieldHdr.ReadySignal(hook);
        field("epoch").setInt(hook, field("epoch").getInt(hook) + 1);
        int before = host.page.reads;
        sendRemote(previous.forProvider(), 1);
        Shadows.shadowOf(Looper.getMainLooper()).idle();
        assertEquals(before, host.page.reads);
        ShieldHdr.ReadySignal current = new ShieldHdr.ReadySignal(hook);
        hook.pause();
        sendRemote(current.forProvider(), 1);
        Shadows.shadowOf(Looper.getMainLooper()).idle();
        assertEquals(before, host.page.reads);
    }

    private void keysAndIdle() {
        for (int i = 0; i < 40; ++i) {
            for (int key : new int[] {KeyEvent.KEYCODE_DPAD_LEFT, KeyEvent.KEYCODE_DPAD_CENTER,
                    KeyEvent.KEYCODE_MEDIA_PLAY_PAUSE, KeyEvent.KEYCODE_BACK}) {
                assertFalse(hook.key(new KeyEvent(KeyEvent.ACTION_DOWN, key)));
                assertFalse(hook.key(new KeyEvent(KeyEvent.ACTION_UP, key)));
            }
        }
        Shadows.shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMinutes(2));
    }

    @Test public void browsingAndSdrNeverPollOrInstallAnythingWhileUsingTheRemote() throws Exception {
        field("eligible").set(hook, "");
        host.page.address = "https://www.youtube.com/tv#/browse";
        keysAndIdle();
        assertEquals(0, host.page.reads);
        assertEquals(0, host.page.writes);
        assertNull(field("qualityMenu").get(hook));
        assertNull(field("connection").get(hook));
        host.page.address = "https://www.youtube.com/tv#/watch?v=" + ID;
        observer().navigationEntryCommitted(null);
        Shadows.shadowOf(Looper.getMainLooper()).idle();
        assertEquals(1, host.page.reads);
        assertEquals(field("CHECK").get(null), host.page.last);
        // Once this ID is known to use stock playback, no timer, user key
        // or pause/resume of the same media starts another lookup.
        field("video").set(hook, ID);
        host.page.callback.handleJavaScriptResult("\""+ID+":0:1:1000\"");
        observer().mediaStoppedPlaying();
        observer().mediaStartedPlaying();
        keysAndIdle();
        assertEquals(1, host.page.reads);
        assertEquals(0, host.page.writes);
        assertNull(field("qualityMenu").get(hook));
        assertEquals("", field("session").get(hook));
        assertNull(field("layer").get(hook));
        assertNull(field("connection").get(hook));
        assertEquals(0, field("recentInput").getLong(hook));
    }

    @Test public void playbackStartingAfterNavigationWakesOnlyTheNewVideo() throws Exception {
        field("eligible").set(hook, "");
        Shadows.shadowOf(Looper.getMainLooper()).idle();
        host.page.callback.handleJavaScriptResult("\"\"");
        keysAndIdle();
        assertEquals(1, host.page.reads);
        observer().mediaStartedPlaying();
        Shadows.shadowOf(Looper.getMainLooper()).idle();
        assertEquals(2, host.page.reads);
        JavaScriptCallback old = host.page.callback;
        host.page.address = "https://www.youtube.com/tv#/watch?v=12345678901";
        observer().navigationEntryCommitted(null);
        Shadows.shadowOf(Looper.getMainLooper()).idle();
        assertEquals(3, host.page.reads);
        old.handleJavaScriptResult("\""+ID+":0:1:1000\"");
        assertEquals("", field("video").get(hook));
        assertEquals("", field("eligible").get(hook));
        host.page.callback.handleJavaScriptResult("\"SDR\"");
        assertTrue(field("preferHdr").getBoolean(hook));
    }

    @Test public void aWatchChangeRemovesThePickerAndReturnsToIdleAfterOneRead() throws Exception {
        JavaScriptCallback old = poll();
        field("menuPage").set(hook, host.page);
        field("video").set(hook, ID);
        field("pending").set(hook, new Bundle());
        host.page.address = "https://www.youtube.com/tv#/watch?v=12345678901";
        observer().navigationEntryCommitted(null);
        Shadows.shadowOf(Looper.getMainLooper()).idle();
        old.handleJavaScriptResult("\"SDR\"");
        assertTrue(field("preferHdr").getBoolean(hook));
        assertEquals(1, host.page.writes);
        assertNull(field("pending").get(hook));
        assertNull(field("menuPage").get(hook));
        assertEquals("", field("eligible").get(hook));
        assertEquals(field("CHECK").get(null), host.page.last);
        host.page.callback.handleJavaScriptResult("\"\"");
        keysAndIdle();
        assertEquals(2, host.page.reads);
        assertEquals(1, host.page.writes);
    }

    @Test public void shortRoutesCannotLeakIntoRecordingsOrBrowse() throws Exception {
        for (String prefix : new String[] {"https://www.youtube.com/shorts/",
                "https://www.youtube.com/tv#/shorts/", "https://www.youtube.com/tv#/shorts?v=",
                "https://www.youtube.com/tv?app=desktop#/shorts/"}) {
            String spec = prefix + ID + "?feature=share";
            assertTrue(ShieldHdr.isShort(spec));
            assertEquals(ID, ShieldHdr.watchId(spec));
        }
        assertEquals("", ShieldHdr.watchId("https://www.youtube.com/tv#/browse?v=" + ID));
        poll();
        host.page.address = "https://www.youtube.com/tv#/shorts/" + ID;
        observer().navigationEntryCommitted(null);
        Shadows.shadowOf(Looper.getMainLooper()).idle();
        assertTrue(field("shortForm").getBoolean(hook));
        assertEquals("", field("eligible").get(hook));
        host.page.address = "https://www.youtube.com/tv#/watch?v=" + ID;
        observer().navigationEntryCommitted(null);
        Shadows.shadowOf(Looper.getMainLooper()).idle();
        assertFalse(field("shortForm").getBoolean(hook));
        assertEquals(field("CHECK").get(null), host.page.last);
    }

    @Test public void verticalPictureFitsWithoutMovingTheStockSurfaceOrFocus() throws Exception {
        SurfaceView original = new SurfaceView(host);
        original.layout(20, 25, 1940, 1105);
        SurfaceView hdr = new SurfaceView(host);
        android.widget.FrameLayout.LayoutParams layout =
                new android.widget.FrameLayout.LayoutParams(-1,-1);
        hdr.setLayoutParams(layout);
        field("shortForm").setBoolean(hook,true);
        field("contentWidth").setInt(hook,2160);
        field("contentHeight").setInt(hook,3840);
        field("layer").set(hook,hdr);
        field("source").set(hook,original);
        java.lang.reflect.Method fit = ShieldHdr.class.getDeclaredMethod("fit");
        fit.setAccessible(true);
        fit.invoke(hook);
        assertEquals(608,layout.width);
        assertEquals(1080,layout.height);
        assertEquals(676,layout.leftMargin);
        assertEquals(25,layout.topMargin);
        assertEquals(1920,original.getWidth());
        assertEquals(1080,original.getHeight());
        assertFalse(hdr.hasFocus());
    }

    @Test public void onlyOfficialWatchRoutesAreCandidates() {
        for (String prefix : new String[] {"https://www.youtube.com/tv#/watch?v=",
                "https://youtube.com/tv/watch?list=abc&v=", "https://www.youtube.com/watch?v="}) {
            assertEquals(ID, ShieldHdr.watchId(prefix + ID + "&t=10"));
            assertEquals("", ShieldHdr.watchId(prefix + ID + "x"));
        }
        for (String url : new String[] {null, "", "about:blank", "https://www.youtube.com/tv",
                "https://example.org/tv#/watch?v=" + ID, "https://www.youtube.com.evil/tv?v=" + ID,
                "https://www.youtube.com/results?v=" + ID, "https://www.youtube.com/tv#/search?q=weather"})
            assertEquals("", ShieldHdr.watchId(url));
    }
}
