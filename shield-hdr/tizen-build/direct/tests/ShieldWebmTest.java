package dev.cobalt.media;

import android.app.Activity;
import android.os.Handler;
import android.os.Looper;
import android.view.Display;
import java.lang.reflect.Field;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.TimeUnit;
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
        org.chromium.url.GURL url;
        @Override public org.chromium.url.GURL getLastCommittedUrl() { return url; }
        final List<String> scripts = new ArrayList<>();
        String response = "\"\"";
        JavaScriptCallback delayed;
        String switched = "1", resumed = "1";
        @Override public void evaluateJavaScript(String js, JavaScriptCallback cb) {
            scripts.add(js);
            if (js.contains(".request?.(") && response == null) { delayed = cb; return; }
            if (cb != null && js.contains(".handoff?.(") && !js.contains(".switchTrack(")) {
                if (resumed == null) delayed = cb;
                else cb.handleJavaScriptResult(resumed);
                return;
            }
            if (cb != null) cb.handleJavaScriptResult(js.contains(".switchTrack(") ?
                    (js.contains(".handoff?.(") ? switched : "1") :
                    js.contains(".request?.(") ? response : "true");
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

    @Test public void coverEndsAfterFirstPresentationAndCannotReturnOnInput() throws Exception {
        ShieldWebm.Handoff cover = new ShieldWebm.Handoff(activity.get(), new Handler(Looper.getMainLooper()));
        Field view = ShieldWebm.Handoff.class.getDeclaredField("overlay");
        view.setAccessible(true);
        assertNull(view.get(cover));
        cover.show(1800);
        Object overlay = view.get(cover);
        assertNotNull(overlay);
        cover.show(4500);
        assertSame(overlay, view.get(cover));
        cover.pictureQueued(0);
        Shadows.shadowOf(Looper.getMainLooper()).idleFor(51, TimeUnit.MILLISECONDS);
        assertNull(view.get(cover));
        cover.reset();
        cover.show(1800);
        cover.pictureQueued(System.nanoTime() - 60_000_000L);
        assertNull(view.get(cover));
        cover.reset();
        cover.show(1800);
        cover.dismiss();
        cover.show(4500);
        assertNull(view.get(cover));
        cover.reset();
        cover.show(1800);
        assertNotNull(view.get(cover));
        Shadows.shadowOf(Looper.getMainLooper()).idleFor(1801, TimeUnit.MILLISECONDS);
        assertNull(view.get(cover));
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

    private void install() throws Exception {
        plugin.accept(page,true);
        reply(page,epoch(),"asset");
        Shadows.shadowOf(Looper.getMainLooper()).idle();
        assertEquals(2,page.scripts.size());
        page.scripts.clear();
        work.clear();
    }

    @Test public void routeChangeReusesOnlyTheInstalledDocumentAfterSupportCheck() throws Exception {
        install();
        plugin.documentChanged(true);
        plugin.accept(page,true);
        assertEquals(1,work.size());
        assertTrue(page.scripts.isEmpty());
        reply(page,epoch(),"asset");
        Shadows.shadowOf(Looper.getMainLooper()).idleFor(2000,TimeUnit.MILLISECONDS);
        assertEquals(1,page.scripts.size());
        assertTrue(page.scripts.get(0).contains(".request?.("));
        assertTrue(plugin.installed());
        assertNull(member("lease").get(plugin));
        page.scripts.clear();
        plugin.documentChanged(false);
        plugin.accept(page,true);
        reply(page,epoch(),"asset");
        assertEquals("asset",page.scripts.get(0));
    }

    @Test public void missingWarmHookFallsBackOnceToTheNormalInstall() throws Exception {
        install();
        plugin.documentChanged(true);
        plugin.accept(page,true);
        page.response = "false";
        reply(page,epoch(),"asset");
        Shadows.shadowOf(Looper.getMainLooper()).idle();
        assertEquals(3,page.scripts.size());
        assertEquals("asset",page.scripts.get(1));
        assertTrue(page.scripts.get(2).contains(".request?.("));
    }

    @Test public void disabledDisplayRevokesAReusedHookBeforeAnyInspection() throws Exception {
        install();
        plugin.documentChanged(true);
        plugin.accept(page,true);
        reply(page,epoch(),null);
        assertFalse(plugin.installed());
        assertEquals(1,page.scripts.size());
        assertTrue(page.scripts.get(0).contains(".stop()"));
    }

    @Test public void selectedHdrChecksEarlyAndQuietsDownAfterAResponse() throws Exception {
        install();
        page.response = "\"wait\"";
        plugin.playbackStarted();
        // A response at 250ms on the old schedule waited to 400ms.
        Shadows.shadowOf(Looper.getMainLooper()).idleFor(245,TimeUnit.MILLISECONDS);
        int before = page.scripts.size();
        page.response = "\"\"";
        Shadows.shadowOf(Looper.getMainLooper()).idleFor(55,TimeUnit.MILLISECONDS);
        assertEquals(before+1,page.scripts.size());
        Shadows.shadowOf(Looper.getMainLooper()).idleFor(2000,TimeUnit.MILLISECONDS);
        assertEquals(before+1,page.scripts.size());
        assertNull(member("lease").get(plugin));
    }

    @Test public void unresolvedHdrSelectionIsBoundedAndCancelledOnNavigation() throws Exception {
        install();
        page.response = "\"wait\"";
        plugin.playbackStarted();
        Shadows.shadowOf(Looper.getMainLooper()).idleFor(1600,TimeUnit.MILLISECONDS);
        assertEquals(15,page.scripts.size());
        Shadows.shadowOf(Looper.getMainLooper()).idleFor(2000,TimeUnit.MILLISECONDS);
        assertEquals(15,page.scripts.size());
        assertNull(member("lease").get(plugin));
        plugin.documentChanged(false);
        plugin.accept(page,true);
        reply(page,epoch(),"asset");
        Shadows.shadowOf(Looper.getMainLooper()).idle();
        int before = page.scripts.size();
        plugin.documentChanged(true);
        Shadows.shadowOf(Looper.getMainLooper()).idleFor(2000,TimeUnit.MILLISECONDS);
        assertEquals(before,page.scripts.size());
    }

    @Test public void earlyRetryWaitsForAConfirmedPlayerAndStopsOnRelease() throws Exception {
        install();
        plugin.selected();
        Shadows.shadowOf(Looper.getMainLooper()).idleFor(100,TimeUnit.MILLISECONDS);
        assertTrue(page.scripts.isEmpty());
        member("received").setBoolean(plugin,true);
        plugin.selected();
        Shadows.shadowOf(Looper.getMainLooper()).idleFor(51,TimeUnit.MILLISECONDS);
        assertEquals(1,page.scripts.size());
        assertTrue(page.scripts.get(0).contains(".request?.(false,true)"));
        plugin.selected();
        plugin.release();
        Shadows.shadowOf(Looper.getMainLooper()).idleFor(1000,TimeUnit.MILLISECONDS);
        assertEquals(1,page.scripts.size());
    }

    @Test public void lateWaitCannotRestartAnInspectionAfterRelease() throws Exception {
        install();
        page.response = null;
        plugin.playbackStarted();
        plugin.release();
        page.delayed.handleJavaScriptResult("\"wait\"");
        Shadows.shadowOf(Looper.getMainLooper()).idleFor(2000,TimeUnit.MILLISECONDS);
        assertEquals(1,page.scripts.size());
    }

    private Field member(String name) throws Exception {
        Field field = ShieldWebm.class.getDeclaredField(name);
        field.setAccessible(true);
        return field;
    }

    private void deliverTracks() throws Exception {
        Object lease = new Object();
        plugin.accept(page,true);
        page.url = new org.chromium.url.GURL("https://www.youtube.com/tv#/watch?v=abcdefghijk");
        member("lease").set(plugin,lease);
        member("installed").setBoolean(plugin,true);
        member("video").set(plugin,"abcdefghijk");
        android.os.Bundle tracks = new android.os.Bundle();
        tracks.putString("tracks","[]");
        java.lang.reflect.Method reply = ShieldWebm.class.getDeclaredMethod(
                "onTracks", Object.class, String.class, android.os.Bundle.class);
        reply.setAccessible(true);
        reply.invoke(plugin,lease,"abcdefghijk",tracks);
    }

    @Test public void cancelledCueReadRetiresCoverWithoutRollback() throws Exception {
        page.switched = "2"; // The 250ms cue read is still pending.
        page.resumed = "0"; // The page abandoned the read after an identity change.
        deliverTracks();
        Field overlay = ShieldWebm.Handoff.class.getDeclaredField("overlay");
        overlay.setAccessible(true);
        Object cover = member("handoff").get(plugin);
        assertNotNull(overlay.get(cover));
        Shadows.shadowOf(Looper.getMainLooper()).idleFor(350,TimeUnit.MILLISECONDS);
        assertNull(overlay.get(cover));
        assertNull(member("lease").get(plugin));
        assertNull(ShieldDirect.pictureReady.get());
        Shadows.shadowOf(Looper.getMainLooper()).idleFor(4700,TimeUnit.MILLISECONDS);
        assertEquals(2,page.scripts.size());
        assertTrue(page.scripts.get(1).contains(".handoff?.("));
    }

    @Test public void validCueReadCheckedOnceAndImmediatePlayNeverChecked() throws Exception {
        page.switched = "2";
        deliverTracks();
        Shadows.shadowOf(Looper.getMainLooper()).idleFor(1200,TimeUnit.MILLISECONDS);
        assertNotNull(member("lease").get(plugin));
        assertEquals(2,page.scripts.size());
        plugin.release();
        page.switched = "1";
        page.scripts.clear();
        deliverTracks();
        Shadows.shadowOf(Looper.getMainLooper()).idleFor(1200,TimeUnit.MILLISECONDS);
        assertNotNull(member("lease").get(plugin));
        assertEquals(1,page.scripts.size());
    }

    @Test public void abandoningTheOldCueReadKeepsTheNextSelectionCheck() throws Exception {
        page.switched = "2";
        page.resumed = null;
        deliverTracks();
        Shadows.shadowOf(Looper.getMainLooper()).idleFor(350,TimeUnit.MILLISECONDS);
        assertNotNull(page.delayed);
        page.response = "\"wait\"";
        plugin.playbackStarted();
        int count = page.scripts.size();
        page.delayed.handleJavaScriptResult("0");
        assertNull(member("lease").get(plugin));
        page.response = "\"\"";
        Shadows.shadowOf(Looper.getMainLooper()).idleFor(80,TimeUnit.MILLISECONDS);
        assertEquals(count+1,page.scripts.size());
    }

    @Test public void lateCueAnswerCannotCancelNewLookupEvenOnSameVideo() throws Exception {
        page.switched = "2";
        page.resumed = null;
        deliverTracks();
        Shadows.shadowOf(Looper.getMainLooper()).idleFor(350,TimeUnit.MILLISECONDS);
        assertNotNull(page.delayed);
        plugin.release();
        page.switched = "1";
        deliverTracks();
        Object next = member("lease").get(plugin);
        assertNotNull(next);
        page.delayed.handleJavaScriptResult("0");
        assertSame(next,member("lease").get(plugin));
        assertNotNull(ShieldDirect.pictureReady.get());
    }

    @Test public void newDocumentCannotReceiveAnOldLookupForTheSameRecording() throws Exception {
        install();
        Object old = new Object();
        page.url = new org.chromium.url.GURL("https://www.youtube.com/tv#/watch?v=abcdefghijk");
        member("lease").set(plugin,old);
        member("video").set(plugin,"abcdefghijk");
        plugin.documentChanged(false);
        plugin.accept(page,true);
        reply(page,epoch(),"new document");
        android.os.Bundle answer = new android.os.Bundle();
        answer.putString("tracks","[]");
        java.lang.reflect.Method late = ShieldWebm.class.getDeclaredMethod(
                "onTracks", Object.class, String.class, android.os.Bundle.class);
        late.setAccessible(true);
        late.invoke(plugin,old,"abcdefghijk",answer);
        assertFalse(page.scripts.stream().anyMatch(js -> js.contains(".switchTrack(")));
        assertNull(member("lease").get(plugin));
        assertNull(member("video").get(plugin));
    }

    @Test public void aFullReloadDropsThePictureWakeupButAHashChangeRetainsIt() throws Exception {
        deliverTracks();
        Runnable pending = ShieldDirect.pictureReady.get();
        assertNotNull(pending);
        plugin.documentChanged(true);
        assertSame(pending,ShieldDirect.pictureReady.get());
        plugin.documentChanged(false);
        assertNull(ShieldDirect.pictureReady.get());
        assertNull(member("lease").get(plugin));
        assertNull(member("video").get(plugin));
    }

    @Test public void firstPresentationConfirmsWithoutWaitingForThePoll() throws Exception {
        ShieldDirectTest host = new ShieldDirectTest();
        host.before();
        try {
            deliverTracks();
            assertTrue(host.direct.start());
            host.callback(5,2,0,0,0); // old or future generation cannot confirm a picture
            host.idle();
            assertFalse(member("received").getBoolean(plugin));
            Object indexed = member("lease").get(plugin);
            host.callback(5,1,0,0,0);
            plugin.accept(page,true);
            assertSame(indexed,member("lease").get(plugin));
            host.idle();
            assertTrue(member("received").getBoolean(plugin));
            assertNull(ShieldDirect.pictureReady.get());
            plugin.accept(page,true);
            assertSame(indexed,member("lease").get(plugin));
            assertTrue(member("received").getBoolean(plugin));
            host.callback(5,1,0,0,0);
            Shadows.shadowOf(Looper.getMainLooper()).idleFor(300,TimeUnit.MILLISECONDS);
            assertEquals(1,page.scripts.stream().filter(js -> js.contains(".picture?.(")).count());
        } finally { host.after(); }
    }

    @Test public void originalPictureDuringLookupRetiresCoverAndIgnoresLateData() throws Exception {
        ShieldDirectTest host = new ShieldDirectTest();
        host.before();
        try {
            install();
            Object key = new Object();
            page.url = new org.chromium.url.GURL("https://www.youtube.com/tv#/watch?v=abcdefghijk");
            member("lease").set(plugin,key);
            member("video").set(plugin,"abcdefghijk");
            ShieldWebm.Handoff cover = (ShieldWebm.Handoff)member("handoff").get(plugin);
            Field view = ShieldWebm.Handoff.class.getDeclaredField("overlay");
            view.setAccessible(true);
            cover.show(1800);
            assertNotNull(view.get(cover));
            assertTrue(host.direct.start());
            plugin.accept(page,true);
            assertSame(key,member("lease").get(plugin));
            host.callback(5,1,0,0,0);
            host.idle();
            plugin.accept(page,true);
            Shadows.shadowOf(Looper.getMainLooper()).idleFor(51,TimeUnit.MILLISECONDS);
            assertNull(view.get(cover));
            assertNull(member("lease").get(plugin));
            assertNull(member("video").get(plugin));
            host.direct.close();
            android.os.Bundle answer = new android.os.Bundle();
            answer.putString("tracks","[]");
            java.lang.reflect.Method late = ShieldWebm.class.getDeclaredMethod(
                    "onTracks", Object.class, String.class, android.os.Bundle.class);
            late.setAccessible(true);
            late.invoke(plugin,key,"abcdefghijk",answer);
            assertTrue(page.scripts.isEmpty());
        } finally { host.after(); }
    }

    @Test public void nativePqStartedDuringLookupKeepsItsOriginalSource() throws Exception {
        ShieldDirectTest host = new ShieldDirectTest();
        host.before();
        try {
            assertTrue(host.direct.start());
            deliverTracks();
            assertTrue(page.scripts.isEmpty());
            assertNull(member("lease").get(plugin));
        } finally { host.after(); }
    }

    @Test public void nativeCodecWithoutIndexedLeaseRetainsPendingSuccessor() throws Exception {
        ShieldDirectTest host = new ShieldDirectTest();
        host.before();
        try {
            install();
            assertTrue(host.direct.start());
            host.callback(5,1,0,0,0);
            host.idle();
            assertNull(member("video").get(plugin));
            page.response = "\"sxyz-ABC_234\"";
            plugin.playbackStarted();
            assertEquals(1,page.scripts.size());
            assertTrue(member("successor").getBoolean(plugin));
            assertTrue(page.scripts.get(0).contains(".request?.(false,false,true)"));
            assertNull(member("lease").get(plugin));
            plugin.accept(page,true);
            assertEquals(1,page.scripts.size());
            // An intervening switch to an ordinary source wins over the old offer.
            page.response = "\"\"";
            host.direct.close();
            plugin.accept(page,true);
            plugin.accept(page,true);
            assertEquals(2,page.scripts.size());
            assertTrue(page.scripts.get(1).contains(".request?.(false,false)"));
            assertNull(member("lease").get(plugin));
        } finally { host.after(); }
    }

    @Test public void lateHdrTitleChecksSuccessorWithANativeCodec() throws Exception {
        ShieldDirectTest host = new ShieldDirectTest();
        host.before();
        try {
            install();
            assertTrue(host.direct.start());
            host.callback(5,1,0,0,0);
            host.idle();
            page.response = "\"vxyz-ABC_234\"";
            plugin.titleHint(true);
            plugin.titleHint(true);
            Shadows.shadowOf(Looper.getMainLooper()).idle();
            assertEquals(1,page.scripts.size());
            assertTrue(page.scripts.get(0).contains(".request?.(true,false,true)"));
            assertTrue(member("successor").getBoolean(plugin));
            assertNull(member("lease").get(plugin));
            page.response = "\"home\"";
            plugin.playbackStarted();
            host.direct.close();
            plugin.accept(page,true);
            assertEquals(2,page.scripts.size());
            assertFalse(member("successor").getBoolean(plugin));
        } finally { host.after(); }
    }

    @Test public void freshPlaybackOrMetadataCanWaitAfterAnEarlierResponseTimedOut() throws Exception {
        install();
        page.response = "\"wait\"";
        plugin.playbackStarted();
        Shadows.shadowOf(Looper.getMainLooper()).idleFor(2000,TimeUnit.MILLISECONDS);
        assertEquals(15,page.scripts.size());
        // A delayed external PLAYING event gets its own bounded attempt.
        plugin.playbackStarted();
        assertEquals(16,page.scripts.size());
        Shadows.shadowOf(Looper.getMainLooper()).idleFor(2000,TimeUnit.MILLISECONDS);
        assertEquals(30,page.scripts.size());
        // The title can be delivered immediately before the new adaptive formats.
        plugin.titleHint(true);
        Shadows.shadowOf(Looper.getMainLooper()).idle();
        assertEquals(31,page.scripts.size());
        page.response = "\"\"";
        Shadows.shadowOf(Looper.getMainLooper()).idleFor(2000,TimeUnit.MILLISECONDS);
        assertEquals(32,page.scripts.size());
        assertNull(member("lease").get(plugin));
    }

    private void startSuccessor(ShieldDirectTest host) throws Exception {
        deliverTracks();
        assertTrue(host.direct.start());
        host.callback(5,1,0,0,0);
        host.idle();
        page.scripts.clear();
        page.response = "\"sxyz-ABC_234\"";
        plugin.playbackStarted();
        assertEquals(1,page.scripts.size());
        assertTrue(page.scripts.get(0).contains(".request?.(false,false,true)"));
        assertNull(member("lease").get(plugin));
        plugin.accept(page,true);
        assertEquals(1,page.scripts.size());
    }

    @Test public void aSuccessorIsRecheckedOnceWhenTheOldCodecRetires() throws Exception {
        ShieldDirectTest host = new ShieldDirectTest();
        host.before();
        try {
            startSuccessor(host);
            // The page now has a native offer. Never use the cached candidate.
            page.response = "\"\"";
            host.direct.close();
            plugin.accept(page,true);
            plugin.accept(page,true);
            assertEquals(2,page.scripts.size());
            assertTrue(page.scripts.get(1).contains(".request?.(false,false)"));
            assertNull(member("lease").get(plugin));
        } finally { host.after(); }
    }

    @Test public void leavingTheSelectionCancelsThePendingSuccessor() throws Exception {
        ShieldDirectTest host = new ShieldDirectTest();
        host.before();
        try {
            startSuccessor(host);
            plugin.documentChanged(true);
            host.direct.close();
            plugin.accept(page,true);
            assertFalse(member("successor").getBoolean(plugin));
            assertEquals(1,page.scripts.size());
        } finally { host.after(); }
    }

    @Test public void cancelBeforePresentationNeverSignalsTheNextDocument() throws Exception {
        ShieldDirectTest host = new ShieldDirectTest();
        host.before();
        try {
            deliverTracks();
            assertTrue(host.direct.start());
            host.callback(5,1,0,0,0);
            plugin.release();
            assertNull(ShieldDirect.pictureReady.get());
            host.idle();
            Shadows.shadowOf(Looper.getMainLooper()).idleFor(300,TimeUnit.MILLISECONDS);
            assertFalse(member("received").getBoolean(plugin));
            assertFalse(page.scripts.stream().anyMatch(js -> js.contains(".picture?.(")));
        } finally { host.after(); }
    }
}
