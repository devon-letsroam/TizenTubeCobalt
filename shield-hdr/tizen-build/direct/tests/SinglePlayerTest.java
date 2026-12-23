package dev.cobalt.coat;

import android.app.Application;
import android.os.Looper;
import android.view.KeyEvent;
import java.lang.reflect.Field;
import java.time.Duration;
import java.util.ArrayList;
import java.util.List;
import org.chromium.content_public.browser.*;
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
        @Override public WebContents getActiveWebContents() { return page; }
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
