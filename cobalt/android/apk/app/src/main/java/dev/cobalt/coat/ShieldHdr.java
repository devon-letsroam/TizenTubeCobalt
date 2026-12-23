package dev.cobalt.coat;

import android.content.ContentProviderClient;
import android.content.SharedPreferences;
import android.graphics.PixelFormat;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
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
import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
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
    private final Runnable refreshBadge = this::quality;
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
    private final Runnable tick = new Runnable() {
        @Override public void run() {
            if (!active) return;
            WebContents page = host.getActiveWebContents();
            final int direct = directState.getAsInt();
            useDirect(direct);
            final int seq = epoch;
            if (page != null) {
                String state = STATE + "(" + preferHdr + "," + hasHdrPicture()
                        + "," + (qualityMenu != null) + ",'" + loginVideo + "','" + video
                        + "'," + direct + ",'" + label + "')";
                page.evaluateJavaScript(state, value -> {
                    if (!active || value == null || page != host.getActiveWebContents()) return;
                    if ("\"install\"".equals(value)) {
                        String script = qualityMenu;
                        if (script != null && page == host.getActiveWebContents()) {
                            page.evaluateJavaScript(script, null);
                            tickSoon(0);
                        }
                        return;
                    }
                    if ("\"HDR\"".equals(value) || "\"SDR\"".equals(value)) {
                        chooseRange("\"HDR\"".equals(value));
                    } else if (seq == epoch && direct == 0 && !useDirect(directState.getAsInt())) {
                        update(value);
                    }
                });
            }
            long now = SystemClock.uptimeMillis();
            boolean starting = !showing && (opened || (pending != null && now - probeAt < 5000));
            boolean followingKey = showing && now < transportUntil;
            ui.postDelayed(this, starting || followingKey ? 90 : showing ? 300 : now < fastUntil ? 140 : 750);
        }
    };
    public ShieldHdr(CobaltActivity host) {
        this(host, directPlayback());
    }

    ShieldHdr(CobaltActivity host, IntSupplier directState) {
        this.host = host;
        this.directState = directState;
        range = host.getSharedPreferences("shield-video", 0);
        preferHdr = range.getBoolean("prefer-hdr", true);
        WORKER.execute(() -> {
            try (InputStream input = host.getAssets().open("shield-range.js")) {
                ByteArrayOutputStream bytes = new ByteArrayOutputStream();
                byte[] block = new byte[4096];
                for (int n; (n = input.read(block)) != -1;) bytes.write(block, 0, n);
                qualityMenu = bytes.toString(StandardCharsets.UTF_8.name());
            } catch (java.io.IOException ignored) {
                // A host built without the optional menu still plays video.
            }
        });
    }
    private boolean hasHdrPicture() { return showing && !label.isEmpty(); }
    private void chooseRange(boolean hdr) {
        // Selecting HDR again after an earlier fallback retries this video.
        if (hdr == preferHdr && (!hdr || hasHdrPicture() || pending != null || opened || directState.getAsInt() != 0)) return;
        preferHdr = hdr;
        range.edit().putBoolean("prefer-hdr", hdr).apply();
        clear();
        video = "";
        fastUntil = SystemClock.uptimeMillis() + 3500;
        tickSoon(0);
        Log.i("ShieldHDR", "Preferred range " + (hdr ? "HDR" : "SDR"));
    }
    public void resume() {
        if (active) return; // A translucent settings panel only took focus.
        active = true;
        fastUntil = SystemClock.uptimeMillis() + 3500;
        tickSoon(150);
        if (!preferHdr) return;
        // Warm the GPU while YouTube loads. The provider does no network
        // work and allocates no pictures until a compatible video is found.
        WORKER.execute(() -> {
            try {
                host.getContentResolver().call(PROVIDER, "warm", null, null);
            } catch (Exception ignored) { /* The companion is optional. */ }
        });
    }
    public void pause() {
        active = false;
        ui.removeCallbacks(tick);
        clear();
        video = "";
    }
    // Observe navigation without consuming or replaying any part of the key sequence.
    public boolean key(KeyEvent event) {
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
                ui.removeCallbacks(refreshBadge);
                if (showing && event.getAction() == KeyEvent.ACTION_UP)
                    ui.postDelayed(refreshBadge, 280);
                break;
        }
        return false;
    }

    private static final java.util.regex.Pattern QUALITY_LABEL = java.util.regex.Pattern.compile("[a-zA-Z0-9 .-]{0,48}");
    private static final java.util.regex.Pattern STATE_REPLY = java.util.regex.Pattern.compile("\"[a-zA-Z0-9_-]{11}:[0-9]{1,12}:[012]:[0-9]{1,5}\"");
    private static final String STATE =
        "((prefer,hdr,install,loginVideo,owner,direct,source)=>{const v=document.querySelector('video'),p=document.querySelector('.html5-video-player');"+
        "const id=(location.href.match(/[?&]v=([a-zA-Z0-9_-]{11})/)||[])[1];"+
        "const valid=id&&v&&!v.ended&&!p?.classList.contains('ad-showing');"+
        "const current=valid&&v.readyState>=2;"+
        "const picture=!current||direct===1?null:direct===2||!!(hdr&&owner===id);"+
        "const blocked=!!(prefer&&valid&&!direct&&!picture&&loginVideo===id);"+
        "let action='';try{action=window.__shieldRange?.sync(prefer,picture,blocked,!!direct,picture&&!direct?source:'')||''}catch(_){}"+
        "if(action==='HDR'||action==='SDR')return action;"+
        "if(install&&!window.__shieldRange&&!window.__shieldRangeTried){"+
        "window.__shieldRangeTried=true;return 'install'}"+
        "if(direct||!prefer||!valid)return '';"+
        "const pos=Math.max(0,Math.round(v.currentTime*1000));"+
        "const loading=pos===0&&v.readyState<2&&(!v.paused||(v.autoplay&&v.readyState===0));"+
        "return [id,pos,loading?2:+(!v.paused&&v.readyState>=2),"+
        "Math.round(v.playbackRate*1000)].join(':')})";

    private void update(String value) {
        if (!preferHdr) return;
        if (value == null || !STATE_REPLY.matcher(value).matches()) {
            if (!video.isEmpty()) { clear(); video = ""; }
            return;
        }
        String[] parts = value.substring(1, value.length()-1).split(":");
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
            request("hdr", playing && SystemClock.uptimeMillis() >= openAfter ? clock(parts) : new Bundle());
        }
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
                (method.equals("hdr") && !reply.getBoolean("hdr"))) {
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
                if (method.equals("hdr") && result.getBoolean("loginRequired")) {
                    loginVideo = id;
                    tickSoon(0);
                    return;
                }
                if (method.equals("hdr") && result.getBoolean("hdr")) {
                    pending = result;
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
                        quality();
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
        if (android.os.Build.VERSION.SDK_INT < 30 || root == null || height <= 0) {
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
        final int bufferH = Math.min(height, host.getWindowManager().getDefaultDisplay().getMode().getPhysicalHeight());
        final int bufferW = width > 0 ? width * bufferH / height : (bufferH*16/9 + 1) & ~1;
        pending.putInt("width", bufferW);
        pending.putInt("height", bufferH);
        // The video is fully opaque. Let SurfaceFlinger cull the SDR surface
        // underneath. The producer still specifies 10-bit RGB on the buffer
        // queue and verifies the HDR dataspace before showing any pictures.
        holder.setFormat(PixelFormat.RGBX_8888);
        holder.setFixedSize(bufferW, bufferH);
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
        if (w > 0 && h > 0 && (p.width != w || p.height != h || p.leftMargin != x || p.topMargin != y)) {
            p.width = w; p.height = h; p.leftMargin = x; p.topMargin = y;
            layer.setLayoutParams(p);
        }
    }

    // Refresh on input idle and label changes only. A pseudo-element keeps the
    // original text, node order and focus targets intact when YouTube recycles rows.
    private void quality() {
        WebContents page = host.getActiveWebContents();
        if (page == null) return;
        page.evaluateJavaScript("(()=>{const a='"+label+"',attr='data-shield-hdr';"+
            "let style=document.getElementById('shield-hdr-style');"+
            "const old=document.querySelector('[data-shield-hdr]');"+
            "if(old&&(!a||old.textContent.trim()!=='Quality'))old.removeAttribute(attr);"+
            "if(!a){style?.remove();return;}"+
            "const menus=document.querySelectorAll('ytlr-side-panel,ytlr-settings-menu,ytlr-menu,"+
            "ytlr-dialog,[role=dialog],[role=menu],[role=menuitem],[role=listbox],.zylon-focus');"+
            "for(const menu of menus){const t=document.createTreeWalker(menu,4);let n;"+
            "while(n=t.nextNode()){if(n.nodeValue.trim()!=='Quality')continue;const e=n.parentElement;"+
            "if(!e||e.closest('[aria-hidden=true]'))continue;"+
            "if(!style){style=document.createElement('style');style.id='shield-hdr-style';"+
            "style.textContent='[data-shield-hdr]::after{content:attr(data-shield-hdr);pointer-events:none}';"+
            "document.head.appendChild(style)}"+
            "if(old&&old!==e)old.removeAttribute(attr);"+
            "if(e.getAttribute(attr)!==' · '+a)e.setAttribute(attr,' · '+a);return;}}})()", null);
    }

    private void clear() {
        epoch++;
        if (!session.isEmpty()) request("close", new Bundle());
        session = "";
        loginVideo = "";
        pending = null;
        waitingForSurface = -1;
        opened = false;
        ui.removeCallbacks(refreshBadge);
        if (showing) swap(false);
        showing = false;
        if (source != null) {
            source.removeOnLayoutChangeListener(layout);
            source.removeOnAttachStateChangeListener(attachment);
            source = null;
        }
        if (!label.isEmpty()) { label = ""; quality(); }
        if (layer != null) {
            SurfaceView old = layer;
            layer = null;
            if (old.getParent() instanceof ViewGroup) ((ViewGroup)old.getParent()).removeView(old);
        }
    }
}
