package dev.cobalt.coat;

import android.content.ContentProviderClient;
import android.content.SharedPreferences;
import android.graphics.PixelFormat;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.Parcel;
import android.os.ResultReceiver;
import android.os.SystemClock;
import android.util.Log;
import android.view.KeyEvent;
import android.view.SurfaceHolder;
import android.view.SurfaceControl;
import android.view.SurfaceView;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import org.chromium.content_public.browser.WebContents;
import org.chromium.content_public.browser.WebContentsObserver;
import org.chromium.content_public.browser.LoadCommittedDetails;
import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.function.BiConsumer;
import java.util.function.IntSupplier;

/** Optional local video layer. Cobalt retains its timeline, remote, audio, captions and UI. */
public final class ShieldHdr {
    private static final Uri PROVIDER = Uri.parse("content://app.hdrtube.local4k.probe");
    private static final ExecutorService WORKER = Executors.newSingleThreadExecutor();
    private final CobaltActivity host;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private final SharedPreferences range;
    // 0 means stock playback, 1 is a native PQ codec waiting for a picture,
    // 2 means it submitted a picture. The optional class is absent by default.
    private final IntSupplier directState;
    private final BiConsumer<WebContents, Boolean> webm;

    @SuppressWarnings("unchecked")
    private static BiConsumer<WebContents, Boolean> webmExtension(CobaltActivity host) {
        try {
            return (BiConsumer<WebContents, Boolean>) Class.forName("dev.cobalt.media.ShieldWebm")
                    .getConstructor(android.app.Activity.class, java.util.concurrent.Executor.class)
                    .newInstance(host, WORKER);
        } catch (ReflectiveOperationException | ClassCastException | SecurityException | LinkageError absent) {
            return null;
        }
    }

    private static IntSupplier directPlayback() {
        try {
            return (IntSupplier) Class.forName("dev.cobalt.media.ShieldDirect")
                    .getField("PICTURE_STATE").get(null);
        } catch (ReflectiveOperationException | ClassCastException | SecurityException | LinkageError absent) {
            return () -> 0;
        }
    }

    // Only one decoder may own HDR on top of Cobalt's clock. Closing must
    // also invalidate a pending reply from a previously requested follower.
    private boolean useDirect(int state) {
        if (state == 0) return false;
        if (!video.isEmpty() || !session.isEmpty() || layer != null) {
            eligible = "";
            clear();
            video = "";
        }
        return true;
    }

    private boolean preferHdr;
    private volatile String qualityMenu;
    private boolean active;
    private volatile int epoch;
    private String video = "";
    private String session = "";
    private String label = "";
    private String loginVideo = "";
    private SurfaceView layer;
    private SurfaceView source;
    private Bundle pending;
    private long openAfter;
    private long recentInput;
    private long fastUntil;
    private long transportUntil;
    private long probeAt;
    private long waitingForSurface = -1;
    private void tickSoon(long delay) {
        ui.removeCallbacks(tick);
        if (active) ui.postDelayed(tick, delay);
    }
    private long lastRecovery;
    private String recoveryVideo = "";
    private long lastSurfaceRetry;
    private String surfaceRetryVideo = "";
    private final View.OnLayoutChangeListener layout = (v,l,t,r,b,ol,ot,or,ob) -> fit();
    private final View.OnAttachStateChangeListener attachment = new View.OnAttachStateChangeListener() {
        @Override public void onViewAttachedToWindow(View v) {}
        @Override public void onViewDetachedFromWindow(View v) {
            // Cobalt may replace its video surface while the activity is still active.
            ui.post(() -> { if (source == v) recoverSurface(); });
        }
    };
    private boolean opened;
    private boolean showing;
    private ContentProviderClient connection; // worker only
    // Coalesce polls while Cobalt is busy. Key events still go straight to
    // the app. A lost callback (for instance during navigation) must expire.
    private WebContents waitingPage;
    private int waitingDirect;
    private long readUntil;
    private boolean readAgain;
    private int readTicket;
    private final Runnable checkTimeout = () -> tickSoon(0);
    private void forgetRead() {
        ui.removeCallbacks(checkTimeout);
        ++readTicket;
        waitingPage = null;
        readAgain = false;
    }
    // Cobalt commits same-document TV routes and tells us when media starts.
    // A normal page has no scheduled script, no menu hook and no decoder.
    private WebContents observedPage;
    private WebContents menuPage;
    private WebContentsObserver observer;
    private String route = "";
    private String eligible = "";
    private boolean shortForm;
    private int contentWidth, contentHeight;
    private boolean readingMenu;
    private static final java.util.regex.Pattern WATCH_ID =
            java.util.regex.Pattern.compile("(?:[?&]v=|/shorts/)([a-zA-Z0-9_-]{11})(?=[&#?/]|$)");
    private static final java.util.regex.Pattern SHORT_ROUTE =
            java.util.regex.Pattern.compile("^(?:tv(?:/|[^#]*#/))?shorts[/?]");
    static boolean isShort(String spec) {
        int root = spec == null ? -1 : spec.indexOf('/', 8);
        return root >= 0 && SHORT_ROUTE.matcher(spec).region(root + 1, spec.length()).lookingAt();
    }
    static String watchId(String spec) {
        if (spec == null) return "";
        int path = spec.startsWith("https://www.youtube.com/") ? "https://www.youtube.com/".length()
                : spec.startsWith("https://youtube.com/") ? "https://youtube.com/".length() : -1;
        if (path < 0) return "";
        int fragment = spec.indexOf('#', path);
        int start = fragment >= 0 && (spec.startsWith("tv#", path) || spec.startsWith("tv?", path)
                || spec.startsWith("tv/", path)) ? fragment + 1 : path;
        if (spec.startsWith("/", start)) ++start;
        if (spec.startsWith("tv/", start)) start += 3;
        if (!isShort(spec) && !spec.startsWith("watch?", start) && !spec.startsWith("tv?v=", start)) return "";
        java.util.regex.Matcher id = WATCH_ID.matcher(spec);
        return id.find() ? id.group(1) : "";
    }
    private void removeMenu() {
        WebContents page = menuPage;
        menuPage = null;
        if (page != null) {
            try { page.evaluateJavaScript("window.__shieldRange?.detach()", null); }
            catch (RuntimeException ignored) { /* The document has closed. */ }
        }
    }
    private void leaveRoute() {
        forgetRead();
        removeMenu();
        clear();
        video = route = eligible = "";
        shortForm = false;
        fastUntil = transportUntil = openAfter = 0;
    }
    private void stopObserving() {
        if (observer != null) observer.observe(null);
        observer = null;
        observedPage = null;
    }
    private void observePage(WebContents page) {
        if (observedPage == page) return;
        if (observedPage != null) {
            stopObserving();
            leaveRoute();
        }
        if (page == null) return;
        observedPage = page;
        observer = new WebContentsObserver(page) {
            private void changed() {
                if (active && this == observer) tickSoon(0);
            }
            @Override public void navigationEntryCommitted(LoadCommittedDetails details) { changed(); }
            @Override public void mediaStartedPlaying() { changed(); }
            @Override public void mediaStoppedPlaying() {
                if (opened || !eligible.isEmpty()) changed();
            }
            @Override public void webContentsDestroyed() {
                if (this != observer) return;
                observer = null;
                observedPage = menuPage = null;
                leaveRoute();
                tickSoon(150);
            }
        };
    }
    private void loadMenu() {
        if (qualityMenu != null || readingMenu) return;
        readingMenu = true;
        WORKER.execute(() -> {
            try (InputStream input = host.getAssets().open("shield-range.js")) {
                ByteArrayOutputStream bytes = new ByteArrayOutputStream();
                byte[] block = new byte[4096];
                for (int n; (n = input.read(block)) != -1;) bytes.write(block, 0, n);
                qualityMenu = bytes.toString(StandardCharsets.UTF_8.name());
                ui.post(() -> { if (active && (!eligible.isEmpty() || directState.getAsInt() != 0)) tickSoon(0); });
            } catch (java.io.IOException ignored) {
                // A host built without the optional menu still plays video.
            }
        });
    }
    private final Runnable tick = new Runnable() {
        @Override public void run() {
            if (!active) return;
            WebContents page = host.getActiveWebContents();
            observePage(page);
            if (webm != null) webm.accept(page, preferHdr);
            if (page == null) { tickSoon(250); return; }
            org.chromium.url.GURL url = page.getLastCommittedUrl();
            String spec = url == null ? null : url.getSpec();
            String next = watchId(spec);
            boolean shorts = !next.isEmpty() && isShort(spec);
            if (!route.equals(next) || shortForm != shorts) {
                if (!route.isEmpty()) leaveRoute();
                route = next;
                shortForm = shorts;
            }
            final int direct = directState.getAsInt();
            useDirect(direct);
            final boolean enabled = direct != 0 || !eligible.isEmpty();
            if (enabled) loadMenu();
            // Until this ID has a real HDR track we only inspect a newly
            // committed watch page or a video which just began playing.
            if (!enabled) removeMenu();
            if (!enabled && (route.isEmpty() || (route.equals(video) && pending == null && !opened))) {
                if (webm != null) tickSoon(1000);
                return;
            }
            long now = SystemClock.uptimeMillis();
            boolean starting = !showing && (opened || (pending != null && now - probeAt < 5000));
            boolean followingKey = showing && now < transportUntil;
            if (enabled) tickSoon(starting || followingKey ? 90 : showing ? 300 : now < fastUntil ? 140 : 750);
            final int seq = epoch;
            if (waitingPage == page && waitingDirect == direct && now < readUntil) {
                readAgain = true;
                return;
            }
            final int ticket = ++readTicket;
            waitingPage = page;
            waitingDirect = direct;
            readAgain = false;
            readUntil = now + 900;
            ui.removeCallbacks(checkTimeout);
            ui.postDelayed(checkTimeout, 900);
            try {
                String state = !enabled ? CHECK : STATE + "(" + preferHdr + "," + hasHdrPicture()
                        + "," + (qualityMenu != null) + ",'" + loginVideo + "','" + eligible
                        + "'," + direct + ",'" + label + "')";
                page.evaluateJavaScript(state, value -> {
                    if (ticket != readTicket || waitingPage != page) return;
                    waitingPage = null;
                    ui.removeCallbacks(checkTimeout);
                    if (readAgain) tickSoon(0);
                    if (!active || value == null || page != host.getActiveWebContents()) return;
                    if (seq != epoch) return;
                    if (enabled && "\"install\"".equals(value)) {
                        String script = qualityMenu;
                        if (script != null && page == host.getActiveWebContents()) {
                            menuPage = page;
                            page.evaluateJavaScript(script, null);
                            tickSoon(0);
                        }
                        return;
                    }
                    if (enabled && ("\"HDR\"".equals(value) || "\"SDR\"".equals(value))) {
                        chooseRange("\"HDR\"".equals(value));
                    } else if (direct == 0 && !useDirect(directState.getAsInt())) {
                        update(value);
                    }
                });
            } catch (RuntimeException gone) {
                // The tab can close between getActiveWebContents and evaluation.
                if (ticket == readTicket) forgetRead();
            }
        }
    };
    public ShieldHdr(CobaltActivity host) {
        this(host, directPlayback());
    }

    ShieldHdr(CobaltActivity host, IntSupplier directState) {
        this.host = host;
        this.directState = directState;
        webm = webmExtension(host);
        range = host.getSharedPreferences("shield-video", 0);
        preferHdr = range.getBoolean("prefer-hdr", true);
    }
    private boolean hasHdrPicture() { return showing && !label.isEmpty(); }
    private void chooseRange(boolean hdr) {
        // Selecting HDR again after an earlier fallback retries this video.
        if (hdr == preferHdr && (!hdr || hasHdrPicture() || pending != null || opened || directState.getAsInt() != 0)) return;
        preferHdr = hdr;
        range.edit().putBoolean("prefer-hdr", hdr).apply();
        if (webm != null && !hdr) webm.accept(null, false);
        clear();
        video = hdr ? "" : eligible;
        fastUntil = SystemClock.uptimeMillis() + 3500;
        tickSoon(0);
        Log.i("ShieldHDR", "Preferred range " + (hdr ? "HDR" : "SDR"));
    }
    public void resume() {
        if (active) return; // A translucent settings panel only took focus.
        active = true;
        tickSoon(0);
    }
    public void pause() {
        active = false;
        stopObserving();
        if (webm != null) webm.accept(null, false);
        ui.removeCallbacks(tick);
        leaveRoute();
    }
    // Observe navigation without consuming or replaying any part of the key sequence.
    public boolean key(KeyEvent event) {
        if (!active || (eligible.isEmpty() && directState.getAsInt() == 0)) return false;
        switch (event.getKeyCode()) {
            case KeyEvent.KEYCODE_MEDIA_PLAY:
            case KeyEvent.KEYCODE_MEDIA_PAUSE:
            case KeyEvent.KEYCODE_MEDIA_PLAY_PAUSE:
            case KeyEvent.KEYCODE_MEDIA_FAST_FORWARD:
            case KeyEvent.KEYCODE_MEDIA_REWIND:
                // Cobalt handles the key. Sample its clock promptly once the
                // action has taken effect, then return to the idle interval.
                if (event.getAction() == KeyEvent.ACTION_DOWN && event.getRepeatCount() == 0) {
                    transportUntil = SystemClock.uptimeMillis() + 650;
                    tickSoon(35);
                }
                break;
            case KeyEvent.KEYCODE_DPAD_UP:
            case KeyEvent.KEYCODE_DPAD_DOWN:
            case KeyEvent.KEYCODE_DPAD_LEFT:
            case KeyEvent.KEYCODE_DPAD_RIGHT:
            case KeyEvent.KEYCODE_DPAD_CENTER:
            case KeyEvent.KEYCODE_ENTER:
            case KeyEvent.KEYCODE_MENU:
            case KeyEvent.KEYCODE_BACK:
                recentInput = SystemClock.uptimeMillis();
                boolean select = event.getKeyCode() == KeyEvent.KEYCODE_DPAD_CENTER ||
                        event.getKeyCode() == KeyEvent.KEYCODE_ENTER;
                openAfter = recentInput + (select ? 75 : 350);
                if (select && event.getAction() == KeyEvent.ACTION_UP) {
                    fastUntil = recentInput + 3500;
                    if (showing) transportUntil = recentInput + 650;
                    tickSoon(40);
                }
                break;
        }
        return false;
    }

    private static final java.util.regex.Pattern QUALITY_LABEL = java.util.regex.Pattern.compile("[a-zA-Z0-9 .-]{0,48}");
    private static final java.util.regex.Pattern STATE_REPLY = java.util.regex.Pattern.compile("\"[a-zA-Z0-9_-]{11}:[0-9]{1,12}:[012]:[0-9]{1,5}\"");
    // This read has no side effects and runs once per new watch ID. A
    // navigation can precede creation of the video element. In that case
    // mediaStartedPlaying provides the next opportunity without a timer.
    private static final String CHECK =
        "(()=>{const id=(location.href.match(/(?:[?&]v=|[/]shorts[/])([a-zA-Z0-9_-]{11})(?=[&#?/]|$)/)||[])[1];"+
        "if(!id)return '';const v=location.href.includes('/shorts')?(()=>{const all=document.querySelectorAll('video');if(all.length===1)return all[0];const live=Array.from(all).filter(x=>!x.paused&&!x.ended);return live.length===1?live[0]:null})():document.querySelector('video');"+
        "if(!v||v.ended||document.querySelector('.html5-video-player')?.classList.contains('ad-showing'))return '';"+
        "return [id,Math.max(0,Math.round(v.currentTime*1000)),+(!v.paused&&v.readyState>=2),"+
        "Math.round(v.playbackRate*1000)].join(':')})()";
    private static final String STATE =
        "((prefer,hdr,install,loginVideo,owner,direct,source)=>{const v=location.href.includes('/shorts')?(()=>{const all=document.querySelectorAll('video');if(all.length===1)return all[0];const live=Array.from(all).filter(x=>!x.paused&&!x.ended);return live.length===1?live[0]:null})():document.querySelector('video'),p=document.querySelector('.html5-video-player');"+
        "const id=(location.href.match(/(?:[?&]v=|[/]shorts[/])([a-zA-Z0-9_-]{11})(?=[&#?/]|$)/)||[])[1];"+
        "const valid=id&&v&&!v.ended&&!p?.classList.contains('ad-showing');"+
        "const current=valid&&v.readyState>=2;"+
        "const picture=!current||direct===1?null:direct===2||!!(hdr&&owner===id);"+
        "const blocked=!!(prefer&&valid&&!direct&&!picture&&loginVideo===id);"+
        "if(!valid||(!direct&&owner!==id)){window.__shieldRange?.detach?.();return ''}"+
        "let action='';try{action=window.__shieldRange?.sync(prefer,picture,blocked,!!direct,picture&&!direct?source:'',id)||''}catch(_){}"+
        "if(action==='HDR'||action==='SDR')return action;"+
        // A discarded page callback must not suppress installation forever.
        "if(install&&!window.__shieldRange&&performance.now()>=(window.__shieldRangeNext||0)){"+
        "window.__shieldRangeNext=performance.now()+1500;return 'install'}"+
        "if(direct||!prefer)return '';"+
        "const pos=Math.max(0,Math.round(v.currentTime*1000));"+
        "const loading=pos===0&&v.readyState<2&&(!v.paused||(v.autoplay&&v.readyState===0));"+
        "return [id,pos,loading?2:+(!v.paused&&v.readyState>=2),"+
        "Math.round(v.playbackRate*1000)].join(':')})";

    private void update(String value) {
        if (value == null || !STATE_REPLY.matcher(value).matches()) {
            if (opened || showing) {
                clear();
                video = "";
            }
            return;
        }
        String[] parts = value.substring(1, value.length()-1).split(":");
        if (!route.equals(parts[0])) return;
        boolean playing = "1".equals(parts[2]);
        if (!video.equals(parts[0])) {
            clear();
            video = "";
            if (android.os.Build.VERSION.SDK_INT < 30) return;
            android.view.Display.HdrCapabilities caps =
                    host.getWindowManager().getDefaultDisplay().getHdrCapabilities();
            if (caps == null || caps.getSupportedHdrTypes().length == 0) return;
            video = parts[0];
            session = Long.toHexString(System.nanoTime());
            probeAt = SystemClock.uptimeMillis();
            Bundle info = preferHdr && playing && SystemClock.uptimeMillis() >= openAfter ? clock(parts) : new Bundle();
            if (shortForm) info.putBoolean("short", true);
            if (!preferHdr) info.putBoolean("infoOnly", true);
            request("hdr", info);
        }
        if (!preferHdr) return;
        // Only a new decoder waits for the remote to settle. An active one keeps
        // following the player's clock through menu navigation, pauses and seeks.
        if (!opened) {
            long now = SystemClock.uptimeMillis();
            // The browser can be fetching its first frame while the
            // companion prepares frame zero. Never advance Cobalt's clock.
            boolean loading = "2".equals(parts[2]) && "0".equals(parts[1]) &&
                    "1000".equals(parts[3]) && pending != null && pending.getBoolean("preroll");
            if ((!playing && !loading) || pending == null || now < openAfter) {
                waitingForSurface = -1;
                return;
            }
            if (waitingForSurface < 0) waitingForSurface = now;
            if (now - waitingForSurface >= 5000) { recoverSurface(); return; }
            if (layer == null) {
                createLayer(pending.getInt("width"), pending.getInt("height"));
                // A missing Cobalt view can span multiple polls. Prime at
                // most one live segment once the replacement actually exists.
                if (layer != null && pending != null && pending.getBoolean("prime"))
                    request("prime", clock(parts));
                return;
            }
            SurfaceHolder holder = layer.getHolder();
            if (!holder.getSurface().isValid()) return;
            Bundle data = new Bundle();
            data.putParcelable("surface", holder.getSurface());
            data.putParcelable("onReady", new ReadySignal(this).forProvider());
            if (shortForm) data.putBoolean("short", true);
            data.putInt("width", pending.getInt("width"));
            data.putInt("height", pending.getInt("height"));
            request("open", data);
            pending = null;
            opened = true;
        }
        Bundle args = clock(parts);
        args.putBoolean("menu", !host.hasWindowFocus() || SystemClock.uptimeMillis() - recentInput < 6500);
        request("sync", args);
    }

    // A provider sync posts work to the decoder's main thread. When that
    // work qualifies the first picture, sample the page again immediately.
    // A signal alone must never reveal a surface or set the quality label.
    static final class ReadySignal extends ResultReceiver {
        private final java.lang.ref.WeakReference<ShieldHdr> owner;
        private final int generation;
        ReadySignal(ShieldHdr hook) {
            super(hook.ui);
            owner = new java.lang.ref.WeakReference<>(hook);
            generation = hook.epoch;
        }
        // Only the boot class is present in both APKs. A Bundle written
        // with the local subclass name cannot be read by the provider.
        ResultReceiver forProvider() {
            Parcel parcel = Parcel.obtain();
            try {
                writeToParcel(parcel, 0);
                parcel.setDataPosition(0);
                return ResultReceiver.CREATOR.createFromParcel(parcel);
            } finally {
                parcel.recycle();
            }
        }
        @Override protected void onReceiveResult(int code, Bundle data) {
            ShieldHdr hook = owner.get();
            if (code == 1 && hook != null && hook.active && hook.opened && !hook.showing
                    && hook.epoch == generation && hook.directState.getAsInt() == 0) {
                owner.clear();
                hook.tickSoon(0);
            }
        }
    }

    private Bundle clock(String[] parts) {
        Bundle args = new Bundle();
        args.putLong("sample", SystemClock.elapsedRealtime());
        args.putLong("ms", Long.parseLong(parts[1]));
        args.putBoolean("playing", "1".equals(parts[2]));
        args.putFloat("speed", Integer.parseInt(parts[3]) / 1000f);
        return args;
    }

    private void request(String method, Bundle data) {
        final String id = video;
        final int seq = epoch;
        data.putString("session", session);
        WORKER.execute(() -> {
            // A fast video change can queue work behind an earlier probe.
            // Always close the original token, but never start stale playback.
            if (seq != epoch && !method.equals("close")) return;
            Bundle reply = null;
            try {
                if (connection == null && method.equals("hdr"))
                    connection = host.getContentResolver().acquireUnstableContentProviderClient(PROVIDER);
                if (connection != null) reply = connection.call(method, id, data);
            } catch (Exception ignored) {
                // The optional decoder can be stopped or updated during playback.
            }
            if (method.equals("close") || reply == null ||
                (method.equals("hdr") && (!reply.getBoolean("hdr") || data.getBoolean("infoOnly")))) {
                if (connection != null) connection.close();
                connection = null;
            }
            final Bundle result = reply;
            if (!method.equals("close")) ui.post(() -> {
                if (seq != epoch || !active || useDirect(directState.getAsInt())) return;
                if (result == null) { clear(); return; }
                if (result.getBoolean("failed")) {
                    clear();
                    // A live stall can outlast the follower's buffer. Let the
                    // original picture play continuously while reconnecting.
                    // A second failure in the next minute stays on Cobalt.
                    long now = SystemClock.uptimeMillis();
                    if (result.getBoolean("recoverLive") &&
                            (!id.equals(recoveryVideo) || now - lastRecovery > 60000)) {
                        recoveryVideo = id;
                        lastRecovery = now;
                        video = "";
                        Log.i("ShieldHDR", "Recovering the live video layer");
                    }
                    return;
                }
                // Only the ID from the validated current page enters STATE.
                if (method.equals("hdr") && !result.getBoolean("hdr")) {
                    session = "";
                    if (!eligible.equals(id) || !result.getBoolean("loginRequired")) return;
                    loginVideo = id;
                    tickSoon(0);
                    return;
                }
                if (method.equals("hdr") && result.getBoolean("hdr")) {
                    eligible = id;
                    pending = preferHdr ? result : null;
                    if (!preferHdr) session = "";
                    Log.i("ShieldHDR", "HDR stream found in " + (SystemClock.uptimeMillis() - probeAt) + "ms");
                    tickSoon(0);
                } else if (method.equals("sync")) {
                    String next = result.getString("label", "");
                    if (!next.equals(label)) {
                        // Validate the new label before sending it back into JavaScript.
                        if (!QUALITY_LABEL.matcher(next).matches()) { clear(); return; }
                        if (!next.isEmpty() && !showing && !swap(true)) { recoverSurface(); return; }
                        if (next.isEmpty() && showing) { recoverSurface(); return; }
                        if (!showing || label.isEmpty())
                            Log.i("ShieldHDR", "HDR layer visible " + (SystemClock.uptimeMillis() - probeAt) + "ms after detection");
                        label = next;
                        tickSoon(0);
                    }
                }
            });
        });
    }

    // Keep Cobalt's video visible underneath the opaque HDR frames. The web UI
    // owns the window surface and stays in its original color mode throughout.
    private boolean swap(boolean hdr) {
        if (layer == null || (hdr && (source == null || !source.isAttachedToWindow()
                || !source.getHolder().getSurface().isValid()))) return false;
        SurfaceControl replacement = layer.getSurfaceControl();
        if (replacement == null || !replacement.isValid()) return false;
        try (SurfaceControl.Transaction tx = new SurfaceControl.Transaction()) {
            tx.setAlpha(replacement, hdr ? 1f : 0f).apply();
            showing = hdr;
            return true;
        } catch (IllegalArgumentException | IllegalStateException unavailable) {
            Log.w("ShieldHDR", "Video layer unavailable");
            return false;
        }
    }

    // When Cobalt replaces its SurfaceView the video ID can stay the same.
    // Discard the dead layer and re-read the current page before opening a
    // new surface. Intentional SDR fallback still waits for a new selection.
    private void recoverSurface() {
        clear();
        if (!active || !preferHdr || video.isEmpty()) return;
        long now = SystemClock.uptimeMillis();
        if (video.equals(surfaceRetryVideo) && now - lastSurfaceRetry < 15000) return;
        surfaceRetryVideo = video;
        lastSurfaceRetry = now;
        video = "";
        fastUntil = now + 3500;
        tickSoon(125);
        Log.i("ShieldHDR", "Checking the replacement video surface");
    }

    private void createLayer(int width, int height) {
        FrameLayout root = host.findViewById(android.R.id.content);
        if (android.os.Build.VERSION.SDK_INT < 30 || root == null || width <= 0 || height <= 0) {
            clear();
            return;
        }
        for (int i=0; i<root.getChildCount(); i++) {
            View child = root.getChildAt(i);
            if (child instanceof SurfaceView) { source = (SurfaceView)child; break; }
        }
        if (source == null) return;
        final SurfaceView output = new SurfaceView(host);
        layer = output;
        source.addOnLayoutChangeListener(layout);
        source.addOnAttachStateChangeListener(attachment);
        output.setZOrderMediaOverlay(true);
        output.setFocusable(false);
        output.setClickable(false);
        SurfaceHolder holder = output.getHolder();
        output.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
        // Decode the full track even when a portrait buffer is taller than
        // the TV. Only the destination rectangle is scaled to fit Cobalt.
        contentWidth = width;
        contentHeight = height;
        // The video is fully opaque. Let SurfaceFlinger cull the SDR surface
        // underneath. The producer still specifies 10-bit RGB on the buffer
        // queue and verifies the HDR dataspace before showing any pictures.
        holder.setFormat(PixelFormat.RGBX_8888);
        holder.setFixedSize(width, height);
        holder.addCallback(new SurfaceHolder.Callback() {
            @Override public void surfaceCreated(SurfaceHolder holder) {
                if (layer != output) return;
                if (!swap(false)) ui.post(() -> { if (layer == output) recoverSurface(); });
                else tickSoon(0);
            }
            @Override public void surfaceChanged(SurfaceHolder h,int fmt,int w,int height) {}
            @Override public void surfaceDestroyed(SurfaceHolder h) {
                if (layer == output) ui.post(() -> { if (layer == output) recoverSurface(); });
            }
        });
        root.addView(output, new FrameLayout.LayoutParams(-1,-1));
        fit();
    }

    private void fit() {
        if (source == null || layer == null) return;
        FrameLayout.LayoutParams p = (FrameLayout.LayoutParams) layer.getLayoutParams();
        int w = source.getWidth(), h = source.getHeight();
        int x = source.getLeft(), y = source.getTop();
        if (shortForm && w > 0 && h > 0 && contentWidth > 0 && contentHeight > 0) {
            int fitW = Math.min(w, (int) Math.round((double) h * contentWidth / contentHeight));
            int fitH = Math.min(h, (int) Math.round((double) w * contentHeight / contentWidth));
            x += (w - fitW) / 2;
            y += (h - fitH) / 2;
            w = fitW;
            h = fitH;
        }
        if (w > 0 && h > 0 && (p.width != w || p.height != h || p.leftMargin != x || p.topMargin != y)) {
            p.width = w; p.height = h; p.leftMargin = x; p.topMargin = y;
            layer.setLayoutParams(p);
        }
    }

    private void clear() {
        epoch++;
        if (!session.isEmpty()) request("close", new Bundle());
        session = "";
        loginVideo = "";
        pending = null;
        waitingForSurface = -1;
        opened = false;
        if (showing) swap(false);
        showing = false;
        if (source != null) {
            source.removeOnLayoutChangeListener(layout);
            source.removeOnAttachStateChangeListener(attachment);
            source = null;
        }
        label = "";
        if (layer != null) {
            SurfaceView old = layer;
            layer = null;
            if (old.getParent() instanceof ViewGroup) ((ViewGroup)old.getParent()).removeView(old);
        }
    }
}
