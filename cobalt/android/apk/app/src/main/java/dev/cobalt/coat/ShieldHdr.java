package dev.cobalt.coat;

import android.content.ContentProviderClient;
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
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/** Optional local video layer. Cobalt retains its timeline, remote, audio, captions and UI. */
public final class ShieldHdr {
    private static final Uri PROVIDER = Uri.parse("content://app.hdrtube.local4k.probe");
    private static final ExecutorService WORKER = Executors.newSingleThreadExecutor();
    private final CobaltActivity host;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private boolean active;
    private int epoch;
    private String video = "";
    private String session = "";
    private String label = "";
    private SurfaceView layer;
    private View source;
    private boolean opened;
    private boolean showing;
    private ContentProviderClient connection; // worker only
    private final Runnable tick = new Runnable() {
        @Override public void run() {
            if (!active) return;
            WebContents page = host.getActiveWebContents();
            final int seq = epoch;
            if (page != null) page.evaluateJavaScript(STATE, value -> {
                if (active && seq == epoch) update(value);
            });
            ui.postDelayed(this, layer == null ? 850 : 300);
        }
    };
    public ShieldHdr(CobaltActivity host) { this.host = host; }
    public void resume() {
        active = true;
        ui.removeCallbacks(tick);
        ui.postDelayed(tick, 700);
    }
    public void pause() {
        active = false;
        ui.removeCallbacks(tick);
        clear();
        video = "";
    }
    public boolean key(KeyEvent event) { return false; }

    private static final String STATE =
        "(()=>{const v=document.querySelector('video'),p=document.querySelector('.html5-video-player');"+
        "const id=(location.href.match(/[?&]v=([a-zA-Z0-9_-]{11})/)||[])[1];"+
        "if(!id||!v||v.ended||p?.classList.contains('ad-showing'))return '';"+
        "return [id,Math.max(0,Math.round(v.currentTime*1000)),+(!v.paused&&v.readyState>=2),"+
        "Math.round(v.playbackRate*1000)].join(':')})()";

    private void update(String value) {
        if (value == null || !value.matches("\"[a-zA-Z0-9_-]{11}:[0-9]{1,12}:[01]:[0-9]{1,5}\"")) {
            if (!video.isEmpty()) { clear(); video = ""; }
            return;
        }
        String[] parts = value.substring(1, value.length()-1).split(":");
        boolean playing = "1".equals(parts[2]);
        if (!video.equals(parts[0])) {
            clear();
            video = "";
            if (!playing || host.getWindowManager().getDefaultDisplay().getHdrCapabilities().getSupportedHdrTypes().length == 0) return;
            video = parts[0];
            session = Long.toHexString(System.nanoTime());
            request("hdr", new Bundle());
        }
        if (!opened) return;
        fit();
        Bundle args = new Bundle();
        args.putLong("sample", SystemClock.elapsedRealtime());
        args.putLong("ms", Long.parseLong(parts[1]));
        args.putBoolean("playing", playing);
        args.putFloat("speed", Integer.parseInt(parts[3]) / 1000f);
        request("sync", args);
    }

    private void request(String method, Bundle data) {
        final String id = video;
        final int seq = epoch;
        data.putString("session", session);
        WORKER.execute(() -> {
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
                if (seq != epoch || !active) return;
                if (result == null) { clear(); return; }
                if (result.getBoolean("failed")) { clear(); return; }
                if (method.equals("hdr") && result.getBoolean("hdr")) {
                    createLayer(result.getInt("height"), result.getInt("fps"));
                } else if (method.equals("sync")) {
                    String next = result.getString("label", "");
                    if (!next.equals(label)) {
                        if (!next.isEmpty() && !showing) swap(true);
                        if (next.isEmpty() && showing) { clear(); return; }
                        label = next;
                        quality();
                    }
                }
            });
        });
    }

    // Change both video layers in one compositor transaction. The original
    // layer keeps its decoder and can resume immediately on plugin failure.
    private void swap(boolean hdr) {
        if (layer == null || !(source instanceof SurfaceView)) return;
        SurfaceControl original = ((SurfaceView)source).getSurfaceControl();
        SurfaceControl replacement = layer.getSurfaceControl();
        try (SurfaceControl.Transaction tx = new SurfaceControl.Transaction()) {
            if (original != null && original.isValid()) tx.setAlpha(original, hdr ? 0f : 1f);
            if (replacement != null && replacement.isValid()) tx.setAlpha(replacement, hdr ? 1f : 0f);
            tx.apply();
            if (hdr && !showing) host.getWindow().setColorMode(android.content.pm.ActivityInfo.COLOR_MODE_HDR);
            if (!hdr && showing) host.getWindow().setColorMode(android.content.pm.ActivityInfo.COLOR_MODE_DEFAULT);
            showing = hdr;
        }
    }

    private void createLayer(int height, int fps) {
        if (android.os.Build.VERSION.SDK_INT < 30) return;
        FrameLayout root = host.findViewById(android.R.id.content);
        if (root == null || height <= 0) return;
        for (int i=0; i<root.getChildCount(); i++) {
            View child = root.getChildAt(i);
            if (child instanceof SurfaceView) { source = child; break; }
        }
        if (source == null) { Log.i("ShieldHDR", "No video layer"); return; }
        final SurfaceView output = new SurfaceView(host);
        layer = output;
        output.setZOrderMediaOverlay(true);
        output.setFocusable(false);
        output.setClickable(false);
        SurfaceHolder holder = output.getHolder();
        int h = Math.min(height, host.getWindowManager().getDefaultDisplay().getMode().getPhysicalHeight());
        final int bufferH = h;
        final int bufferW = (h*16/9 + 1) & ~1;
        holder.setFormat(PixelFormat.RGBA_1010102);
        holder.setFixedSize(bufferW, bufferH);
        holder.addCallback(new SurfaceHolder.Callback() {
            @Override public void surfaceCreated(SurfaceHolder holder) {
                if (layer != output) return;
                swap(false);
                Bundle data = new Bundle();
                data.putParcelable("surface", holder.getSurface());
                data.putInt("width", bufferW);
                data.putInt("height", bufferH);
                request("open", data);
                opened = true;
            }
            @Override public void surfaceChanged(SurfaceHolder h,int fmt,int w,int height) {}
            @Override public void surfaceDestroyed(SurfaceHolder h) {
                if (layer == output) ui.post(() -> { if (layer == output) clear(); });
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

    private void quality() {
        WebContents page = host.getActiveWebContents();
        if (page == null || !label.matches("[0-9a-zA-Z .-]*")) return;
        page.evaluateJavaScript("(()=>{window.__shieldLabel='"+label+"';"+
            "if(window.__shieldHook)return;"+
            "window.__shieldHook=setInterval(()=>{let a=window.__shieldLabel;"+
            "document.querySelectorAll('[data-shield-hdr]').forEach(e=>{if(!a)e.remove();else if(e.textContent!=' · '+a)e.textContent=' · '+a});"+
            "if(!a){clearInterval(window.__shieldHook);window.__shieldHook=0;return;}const t=document.createTreeWalker(document.body,4);let n;while(n=t.nextNode()){if(n.nodeValue.trim()!='Quality')continue;let e=n.parentElement;"+
            "if(!e||e.querySelector('[data-shield-hdr]')||!e.offsetWidth)continue;"+
            "let s=document.createElement('span');s.dataset.shieldHdr='';s.textContent=' · '+a;e.appendChild(s);"+
            "}},650)})()", null);
    }

    private void clear() {
        epoch++;
        if (!session.isEmpty()) request("close", new Bundle());
        session = "";
        opened = false;
        if (showing) swap(false);
        source = null;
        if (!label.isEmpty()) { label = ""; quality(); }
        if (layer != null) {
            SurfaceView old = layer;
            layer = null;
            if (old.getParent() instanceof ViewGroup) ((ViewGroup)old.getParent()).removeView(old);
        }
    }
}
