package dev.cobalt.media;

import android.app.Activity;
import android.os.Looper;
import android.view.Display;
import java.lang.reflect.Field;
import java.util.ArrayList;
import java.util.List;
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

@RunWith(RobolectricTestRunner.class)
@Config(sdk=34, manifest=Config.NONE)
@LooperMode(LooperMode.Mode.PAUSED)
public class ShieldWebmTest {
    private static class Page implements WebContents {
        @Override public org.chromium.url.GURL getLastCommittedUrl() { return null; }
        final List<String> scripts = new ArrayList<>();
        @Override public void evaluateJavaScript(String js, JavaScriptCallback cb) {
            scripts.add(js);
            if (cb != null) cb.handleJavaScriptResult("true");
        }
    }

    private final List<Runnable> work = new ArrayList<>();
    private final Page page = new Page();
    private ActivityController<Activity> activity;
    private ShieldWebm plugin;

    @Before public void setup() {
        activity = Robolectric.buildActivity(Activity.class).setup();
        plugin = new ShieldWebm(activity.get(), work::add);
    }

    @After public void cleanup() {
        plugin.accept(null, false);
        ShieldDirect.pqDisplay = null;
        activity.pause().stop().destroy();
    }

    @Test public void requireActive4k60AndHdr10() {
        int[] pq = {Display.HdrCapabilities.HDR_TYPE_HDR10};
        assertTrue(ShieldWebm.supportedMode(3840,2160,59.94f,pq));
        assertTrue(ShieldWebm.supportedMode(3840,2160,60f,pq));
        assertFalse(ShieldWebm.supportedMode(1920,1080,60f,pq));
        assertFalse(ShieldWebm.supportedMode(3840,2160,30f,pq));
        assertFalse(ShieldWebm.supportedMode(3840,2160,Float.NaN,pq));
        assertFalse(ShieldWebm.supportedMode(3840,2160,60f,null));
        assertFalse(ShieldWebm.supportedMode(3840,2160,60f,
                new int[]{Display.HdrCapabilities.HDR_TYPE_DOLBY_VISION,Display.HdrCapabilities.HDR_TYPE_HLG}));
        assertFalse(ShieldWebm.supportedDisplay(activity.get()));
    }

    @Test public void neverProbeWhenDisabledAndNoDuplicateProbeWhileWaiting() {
        plugin.accept(page,false);
        assertTrue(work.isEmpty());
        plugin.accept(page,true);
        plugin.accept(page,true);
        assertEquals(1,work.size());
        work.remove(0).run();
        Shadows.shadowOf(Looper.getMainLooper()).idle();
        plugin.accept(page,true);
        assertTrue(work.isEmpty());
        assertTrue(page.scripts.isEmpty());
    }

    private int epoch() throws Exception {
        Field f = ShieldWebm.class.getDeclaredField("epoch");
        f.setAccessible(true);
        return f.getInt(plugin);
    }
    private void reply(Page target, int ticket, String script) throws Exception {
        java.lang.reflect.Method method = ShieldWebm.class.getDeclaredMethod(
                "onProbe", WebContents.class, int.class, String.class);
        method.setAccessible(true);
        method.invoke(plugin,target,ticket,script);
    }

    @Test public void revokeOnStopAndIgnoreLateAnswersAcrossNavigation() throws Exception {
        plugin.accept(page,true);
        int old = epoch();
        Page next = new Page();
        plugin.accept(next,true);
        reply(page,old,"stale");
        assertTrue(page.scripts.isEmpty());
        int current = epoch();
        reply(next,current,"current");
        assertEquals("current",next.scripts.get(0));
        plugin.accept(null,false);
        assertTrue(next.scripts.get(1).contains(".stop()"));
        reply(next,current,"late");
        assertEquals(2,next.scripts.size());
    }
}
