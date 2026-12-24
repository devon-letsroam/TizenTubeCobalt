package dev.cobalt.coat;

import android.app.Application;
import android.os.Looper;
import android.view.KeyEvent;
import java.lang.reflect.Field;
import java.time.Duration;
import java.util.ArrayList;
import java.util.List;
import org.chromium.content_public.browser.*;
import org.chromium.services.media_session.MediaMetadata;
import org.chromium.url.GURL;
import org.junit.*;
import org.junit.runner.RunWith;
import org.robolectric.*;
import org.robolectric.android.controller.ActivityController;
import org.robolectric.annotation.*;
import static org.junit.Assert.*;

@RunWith(RobolectricTestRunner.class)
@Config(sdk=34, manifest=Config.NONE, application=Application.class)
@LooperMode(LooperMode.Mode.PAUSED)
public class SinglePlayerTest {
    public static class Host extends CobaltActivity {
        final Page page = new Page();
        int resets;
        @Override public WebContents getActiveWebContents() { return page; }
        @Override public void resetVideoSurface() { ++resets; }
    }
    static class Page implements WebContents {
        final List<String> writes = new ArrayList<>();
        JavaScriptCallback callback;
        public GURL getLastCommittedUrl() { return new GURL("https://www.youtube.com/tv#/watch?v=abcdefghijk"); }
        public void evaluateJavaScript(String text, JavaScriptCallback cb) {
            writes.add(text);
            if (cb != null) callback = cb;
        }
    }
    private ActivityController<Host> activity;
    private Host host;
    private ShieldHdr player;
    @Before public void open() {
        activity = Robolectric.buildActivity(Host.class).setup();
        host = activity.get();
    }
    @After public void close() {
        if (player != null) player.pause();
        activity.pause().stop().destroy();
    }

    private Object field(String name) throws Exception {
        Field f = ShieldHdr.class.getDeclaredField(name);
        f.setAccessible(true);
        return f.get(player);
    }

    private boolean hinted() throws Exception {
        Object webm = field("webm");
        Field hint = webm.getClass().getDeclaredField("titleHasHdr");
        hint.setAccessible(true);
        return hint.getBoolean(webm);
    }

    @Test public void onlyARetiredHdrViewOnAnIdleMenuIsReset() throws Exception {
        player = new ShieldHdr(host);
        player.resume();
        Shadows.shadowOf(Looper.getMainLooper()).idle();
        Field seen = ShieldHdr.class.getDeclaredField("displayedHdr");
        seen.setAccessible(true);
        WebContentsObserver events = (WebContentsObserver)field("observer");
        for (int i = 0; i < 3; i++) {
            seen.setBoolean(player, true);
            events.mediaStoppedPlaying();
            Shadows.shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(61));
            assertTrue(host.page.writes.stream().anyMatch(js -> js.contains(".atMenu")));
            JavaScriptCallback result = host.page.callback;
            if (i == 1) events.mediaStartedPlaying();
            result.handleJavaScriptResult(i == 0 ? "false" : "true");
            result.handleJavaScriptResult(i == 0 ? "false" : "true");
            assertEquals(i == 2 ? 1 : 0, host.resets);
        }
    }

    @Test public void sessionHintsAreLocalToCurrentPlayback() throws Exception {
        host.getSharedPreferences("shield-video",0).edit().putBoolean("prefer-hdr",true).commit();
        player = new ShieldHdr(host);
        player.resume();
        Shadows.shadowOf(Looper.getMainLooper()).idle();
        MediaSessionObserver session = (MediaSessionObserver) field("media");
        for (String marker : new String[]{"HDR","hdr10","HDR10+","Dolby Vision"}) {
            session.mediaSessionMetadataChanged(new MediaMetadata("Demo ["+marker+"]", "", ""));
            assertTrue(hinted());
            session.mediaSessionMetadataChanged(new MediaMetadata("SDR", "HDR", "HDR10"));
            assertFalse(hinted());
        }
        for (String other : new String[]{null, "", "SHDR", "HDR100", "HDRish"}) {
            session.mediaSessionMetadataChanged(new MediaMetadata(other, "", ""));
            assertFalse(hinted());
        }
        MediaMetadata hdr = new MediaMetadata("4K HDR", "", "");
        session.mediaSessionMetadataChanged(hdr);
        session.mediaSessionMetadataChanged(null);
        assertFalse(hinted());
        session.mediaSessionMetadataChanged(hdr);
        ((WebContentsObserver)field("observer")).navigationEntryCommitted(null);
        assertFalse(hinted());
        session.mediaSessionMetadataChanged(hdr);
        session.mediaSessionDestroyed();
        assertNull(session.getMediaSession());
        assertFalse(hinted());
        Shadows.shadowOf(Looper.getMainLooper()).idle();
        MediaSessionObserver next = (MediaSessionObserver) field("media");
        assertNotSame(session, next);
        session.mediaSessionMetadataChanged(hdr);
        assertFalse(hinted());
        next.mediaSessionMetadataChanged(hdr);
        assertTrue(hinted());
        player.pause();
        assertNull(next.getMediaSession());
        next.mediaSessionMetadataChanged(hdr);
        assertFalse(hinted());
    }

    @Test public void ordinaryVideoHasNoSecondPlayerOrRemoteInterception() throws Exception {
        player = new ShieldHdr(host);
        player.resume();
        Shadows.shadowOf(Looper.getMainLooper()).idle();
        for (int code : new int[]{KeyEvent.KEYCODE_BACK,KeyEvent.KEYCODE_DPAD_CENTER,
                KeyEvent.KEYCODE_DPAD_DOWN,KeyEvent.KEYCODE_MEDIA_PLAY_PAUSE}) {
            assertFalse(player.key(new KeyEvent(KeyEvent.ACTION_UP, code)));
        }
        Shadows.shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(150));
        assertTrue(host.page.writes.isEmpty());
        for (Field f : ShieldHdr.class.getDeclaredFields()) {
            assertFalse(android.view.SurfaceView.class.isAssignableFrom(f.getType()));
            assertFalse(android.content.ContentProviderClient.class.isAssignableFrom(f.getType()));
        }
    }

    @Test public void stalePageCannotChangeTheNextVideoPreference() throws Exception {
        host.getSharedPreferences("shield-video",0).edit().putBoolean("prefer-hdr",false).commit();
        player = new ShieldHdr(host);
        Field menu = ShieldHdr.class.getDeclaredField("script");
        menu.setAccessible(true);
        menu.set(player, "test-only");
        player.resume();
        Shadows.shadowOf(Looper.getMainLooper()).idle();
        assertEquals(1, host.page.writes.size());
        assertFalse(host.page.writes.get(0).contains("currentTime"));
        JavaScriptCallback delayed = host.page.callback;
        player.pause();
        delayed.handleJavaScriptResult("\"HDR\"");
        assertFalse(host.getSharedPreferences("shield-video",0).getBoolean("prefer-hdr",true));
    }
}
