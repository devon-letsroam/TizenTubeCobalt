package dev.cobalt.media;

import android.content.ContentProviderClient;
import android.content.Context;
import android.content.pm.PackageManager;
import android.content.pm.ProviderInfo;
import android.media.MediaCodec;
import android.media.MediaCrypto;
import android.media.MediaFormat;
import android.net.Uri;
import android.os.Binder;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.Parcel;
import android.os.RemoteException;
import android.os.SharedMemory;
import android.system.OsConstants;
import android.util.Log;
import android.view.Surface;
import java.nio.ByteBuffer;
import java.util.HashSet;
import java.util.concurrent.atomic.AtomicInteger;
import org.chromium.base.ContextUtils;

/** Optional clear-only decoder. All timing, audio and control decisions stay inside Cobalt. */
public final class ShieldDirect extends Binder implements IBinder.DeathRecipient {
    private static final String NAME = "app.hdrtube.vp9.v1";
    private static final String PACKAGE = "app.hdrtube.local4k";
    private static final String HOST = "io.gh.reisxd.tizentube.cobalt.hdr";
    private static final String PROBE = PACKAGE + ".probe";
    private static final String VP9 = "video/x-vnd.on2.vp9";
    private static final String TAG = "ShieldHDR";
    private static final Uri URI = Uri.parse("content://" + PROBE);
    private static final int SLOTS = 8, BYTES = 4 * 1024 * 1024;
    private static final int START = 1, QUEUE = 2, RELEASE = 3, FLUSH = 4, CLOSE = 5;
    private static final int INPUT = 1, FORMAT = 2, OUTPUT = 3, ERROR = 4, PRESENTED = 5;
    private static final int OK = 0, FAILED = 10;
    // The host reads only this snapshot through a standard Java interface.
    // A stock build has no dependency on this optional decoder.
    public static final java.util.function.IntSupplier PICTURE_STATE =
            () -> !isActive() ? 0 : hasPicture() ? 2 : 1;
    // The WebM review build registers this before adding format support.
    // An ordinary direct-only build leaves Cobalt's negotiation untouched.
    static volatile java.util.function.BooleanSupplier pqDisplay;
    static boolean supported(Context ctx) throws RemoteException {
        java.util.function.BooleanSupplier screen = pqDisplay;
        if (screen == null || !screen.getAsBoolean() || verifiedUid(ctx) < 0 ||
                !ctx.getSharedPreferences("shield-video", 0).getBoolean("prefer-hdr", true)) return false;
        Bundle info = call(ctx, "codecInfo", null);
        return info != null && info.getBoolean("singleStream") && info.getBoolean("available");
    }

    private static final AtomicInteger active = new AtomicInteger();
    public static boolean isActive() { return active.get() > 0; }
    private static final AtomicInteger presenting = new AtomicInteger();
    private boolean picture;
    public static boolean hasPicture() { return presenting.get() > 0; }
    private void resetPicture() {
        if (picture) { presenting.decrementAndGet(); picture = false; }
    }
    static boolean named(String name) { return NAME.equals(name); }

    static int verifiedUid(Context ctx) {
        if (ctx == null || Build.VERSION.SDK_INT < 30 || !"NVIDIA".equalsIgnoreCase(Build.MANUFACTURER) ||
                !Build.MODEL.contains("SHIELD") || !HOST.equals(ctx.getPackageName())) return -1;
        PackageManager pm = ctx.getPackageManager();
        ProviderInfo provider = pm.resolveContentProvider(PROBE, 0);
        String permission = PACKAGE + ".PROBE";
        if (provider == null || !PACKAGE.equals(provider.packageName) || provider.applicationInfo == null ||
                !provider.exported || !provider.enabled || !provider.applicationInfo.enabled ||
                !permission.equals(provider.readPermission) || !permission.equals(provider.writePermission) ||
                ctx.checkSelfPermission(permission) != PackageManager.PERMISSION_GRANTED) return -1;
        int uid = provider.applicationInfo.uid;
        return pm.checkSignatures(android.os.Process.myUid(), uid) == PackageManager.SIGNATURE_MATCH ? uid : -1;
    }

    private static Bundle call(Context ctx, String method, Bundle data) throws RemoteException {
        try (ContentProviderClient provider = ctx.getContentResolver().acquireUnstableContentProviderClient(URI)) {
            return provider == null ? null : provider.call(method, "1", data);
        }
    }

    static boolean eligible(String mime, String name, int fps, int tunnel, MediaCrypto crypto,
                            MediaCodecBridge.ColorInfo info, int maxInput) {
        return VP9.equals(mime) && ("OMX.Nvidia.vp9.decode".equals(name) || "OMX.google.vp9.decoder".equals(name)) &&
            crypto == null && tunnel == -1 && fps >= 0 && fps <= 60 && maxInput >= -1 && maxInput <= BYTES &&
            info != null && info.colorTransfer == MediaFormat.COLOR_TRANSFER_ST2084 &&
            info.colorStandard == MediaFormat.COLOR_STANDARD_BT2020 &&
            (info.colorRange == 0 || info.colorRange == MediaFormat.COLOR_RANGE_LIMITED);
    }

    // These are Cobalt's existing factory inputs. Do not modify the caller's result on failure.
    static MediaCodecBridge create(long nativePtr, String mime, String name, int hintW, int hintH,
            int fps, int maxW, int maxH, Surface surface, MediaCrypto crypto,
            MediaCodecBridge.ColorInfo color, int tunnel, int maxInput, boolean events,
            boolean skipHighRate, boolean ignoreFlushing) {
        if (nativePtr == 0 || !eligible(mime, name, fps, tunnel, crypto, color, maxInput) ||
                surface == null || !surface.isValid()) return null;
        ShieldDirect direct = null;
        boolean registered = false, started = false;
        try {
            Context ctx = ContextUtils.getApplicationContext();
            if (ctx == null || !ctx.getSharedPreferences("shield-video", 0).getBoolean("prefer-hdr", true))
                return null;
            int uid = verifiedUid(ctx);
            if (uid < 0) return null;
            Bundle support = call(ctx, "codecSupport", null);
            if (support == null || !support.getBoolean("available")) return null;
            java.util.function.BooleanSupplier screen = pqDisplay;
            // Only this verified clear PQ codec is allowed to start shader compilation.
            // The decoder thread joins preparation before it consumes the first keyframe.
            if (screen != null && !screen.getAsBoolean()) return null;
            MediaCodecBridge bridge = new MediaCodecBridge(nativePtr, null, NAME, -1, events, true);
            direct = new ShieldDirect(bridge, uid);
            bridge.mShieldDirect = direct;
            direct.connect(ctx, surface, color, fps);
            MediaCodecOutputTracker.get().register(bridge);
            registered = true;
            started = direct.start();
            if (started) Log.i(TAG, "Cobalt single-stream VP9 PQ codec started");
            return started ? bridge : null;
        } catch (Exception | LinkageError e) {
            Log.w(TAG, "Direct setup unavailable, continuing with Cobalt", e);
            return null;
        } finally {
            if (direct != null && !started) {
                direct.close();
                if (registered) MediaCodecOutputTracker.get().unregister(direct.owner);
            }
        }
    }

    private final MediaCodecBridge owner;
    private final int uid;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private final ByteBuffer[] slots = new ByteBuffer[SLOTS];
    private final HashSet<Integer> outputs = new HashSet<>();
    private final Object state = new Object();
    private SharedMemory memory;
    private ByteBuffer mapping;
    private IBinder remote;
    private int generation;
    private int available;
    private boolean running, failed, closed, counted;

    private ShieldDirect(MediaCodecBridge owner, int uid) {
        this.owner = owner;
        this.uid = uid;
    }

    private void connect(Context ctx, Surface surface, MediaCodecBridge.ColorInfo color,
                         int fps) throws Exception {
        memory = SharedMemory.create("CobaltVP9", SLOTS * BYTES);
        mapping = memory.mapReadWrite();
        if (!memory.setProtect(OsConstants.PROT_READ)) throw new IllegalStateException("Shared memory protection");
        for (int i = 0; i < SLOTS; i++) {
            ByteBuffer slot = mapping.duplicate();
            slot.position(i * BYTES);
            slot.limit((i + 1) * BYTES);
            slots[i] = slot.slice();
        }
        Bundle args = new Bundle();
        args.putBinder("callback", this);
        args.putParcelable("memory", memory);
        args.putParcelable("surface", surface);
        args.putInt("fps", fps);
        // Observe a real successful queue to the surface before the host can display an HDR badge.
        args.putBoolean("frameEvents", true);
        args.putInt("colorTransfer", color.colorTransfer);
        args.putInt("colorStandard", color.colorStandard);
        args.putInt("colorRange", color.colorRange);
        if (color.hdrStaticInfo != null && color.hdrStaticInfo.remaining() == 25) {
            byte[] metadata = new byte[25];
            color.hdrStaticInfo.duplicate().get(metadata);
            args.putByteArray("hdrStaticInfo", metadata);
        }
        Bundle reply = call(ctx, "codec", args);
        remote = reply == null ? null : reply.getBinder("codec");
        if (remote == null) throw new IllegalStateException("Companion declined");
        remote.linkToDeath(this, 0);
    }

    private boolean send(int code, int index, int off, int size, long time, int flags) {
        if (remote == null) return false;
        Parcel p = Parcel.obtain();
        try {
            p.writeInterfaceToken(NAME);
            p.writeInt(generation);
            if (code == QUEUE) {
                p.writeInt(index); p.writeInt(off); p.writeInt(size); p.writeLong(time); p.writeInt(flags);
            } else if (code == RELEASE) {
                p.writeInt(index); p.writeLong(time);
            }
            return remote.transact(code, p, null, IBinder.FLAG_ONEWAY);
        } catch (RemoteException | RuntimeException ex) {
            return false;
        } finally { p.recycle(); }
    }

    boolean start() {
        synchronized (state) {
            if (running || closed || failed) return false;
            generation++;
            running = send(START, 0, 0, 0, 0, 0);
            if (!running && counted) error("Companion restart failed");
            if (running && !counted) { active.incrementAndGet(); counted = true; }
            return running;
        }
    }

    void flush() {
        synchronized (state) {
            if (closed || failed || !running) throw new IllegalStateException("Inactive direct decoder");
            running = false;
            resetPicture();
            available = 0;
            outputs.clear();
            if (!send(FLUSH, 0, 0, 0, 0, 0)) {
                error("Companion flush failed");
                throw new IllegalStateException("Companion flush failed");
            }
        }
    }

    void close() {
        synchronized (state) {
            if (closed) return;
            closed = true;
            running = false;
            resetPicture();
            if (counted) { active.decrementAndGet(); counted = false; }
            available = 0;
            outputs.clear();
            if (remote != null) {
                send(CLOSE, 0, 0, 0, 0, 0);
                try { remote.unlinkToDeath(this, 0); } catch (RuntimeException ignored) {}
                remote = null;
            }
            for (int i = 0; i < slots.length; i++) slots[i] = null;
            if (mapping != null) SharedMemory.unmap(mapping);
            if (memory != null) memory.close();
            mapping = null;
            memory = null;
        }
    }

    private boolean owned(int index) {
        return running && index >= 0 && index < SLOTS && (available & (1 << index)) != 0;
    }

    ByteBuffer input(int index) {
        synchronized (state) {
            if (!owned(index)) return null;
            ByteBuffer slot = slots[index];
            slot.clear();
            return slot;
        }
    }

    static boolean profile2(ByteBuffer b, int offset, int size, int flags) {
        if (b == null || offset < 0 || size < 0 || size > b.limit() - offset) return false;
        if (flags == MediaCodec.BUFFER_FLAG_END_OF_STREAM) return size == 0;
        if (flags == MediaCodec.BUFFER_FLAG_CODEC_CONFIG) return true;
        if (flags != 0 && flags != MediaCodec.BUFFER_FLAG_KEY_FRAME) return false;
        if (size == 0) return false;
        // VP9 frame marker 10, profile low bit 0, high bit 1.
        return (b.get(offset) & 0xf0) == 0x90;
    }

    int queue(int index, int offset, int size, long ptsUs, int flags) {
        synchronized (state) {
            if (!owned(index) || !profile2(slots[index], offset, size, flags)) {
                return FAILED;
            }
            available &= ~(1 << index);
            if (send(QUEUE, index, offset, size, ptsUs, flags)) return OK;
            error("Input transaction failed");
            return FAILED;
        }
    }

    boolean release(int index, boolean render) { return release(index, render ? 0L : -1L); }
    boolean release(int index, long presentNs) {
        synchronized (state) {
            if (!running || !outputs.remove(index)) return false;
            if (send(RELEASE, index, 0, 0, presentNs, 0)) return true;
            error("Output transaction failed");
            return false;
        }
    }

    @Override public void binderDied() { error("VP9 companion disconnected"); }
    private void error(String message) {
        handler.post(() -> report(message));
    }
    private void report(String message) {
        synchronized (owner.mNativeBridgeLock) {
            synchronized (state) {
                if (failed || closed || !counted) return;
                running = false;
                resetPicture();
                if (counted) { active.decrementAndGet(); counted = false; }
                failed = true;
            }
            Log.w(TAG, "Direct endpoint reported a decoder failure");
            if (owner.mNativeMediaCodecBridge != 0)
                MediaCodecBridgeJni.get().onMediaCodecError(owner.mNativeMediaCodecBridge,
                        false, false, message == null ? "Direct decoder failed" : message);
        }
    }

    @Override protected boolean onTransact(int code, Parcel p, Parcel reply, int flags) throws RemoteException {
        if (code < INPUT || code > PRESENTED) return super.onTransact(code, p, reply, flags);
        if (Binder.getCallingUid() != uid || (flags & IBinder.FLAG_ONEWAY) == 0) return false;
        p.enforceInterface(NAME);
        if (p.dataAvail() < 4) return false;
        int epoch = p.readInt();
        int length = p.dataAvail();
        if (code == INPUT && length != 4 || code == FORMAT && length != 8 ||
                (code == OUTPUT || code == PRESENTED) && length != 16 ||
                code == ERROR && (length < 4 || length > 4096)) return false;
        int index = 0, value = 0;
        long pts = 0, when = 0;
        String reason = null;
        switch (code) {
            case INPUT: index = p.readInt(); break;
            case FORMAT: index = p.readInt(); value = p.readInt(); break;
            case OUTPUT: index = p.readInt(); pts = p.readLong(); value = p.readInt(); break;
            case ERROR: reason = p.readString(); break;
            case PRESENTED: pts = p.readLong(); when = p.readLong(); break;
            default: return false;
        }
        return p.dataAvail() == 0 && post(code, epoch, index, value, pts, when, reason);
    }

    private boolean post(int code, int epoch, int index, int value, long pts, long when, String reason) {
        return handler.post(() -> dispatch(code, epoch, index, value, pts, when, reason));
    }

    private void dispatch(int code, int epoch, int index, int value, long pts, long when, String reason) {
        synchronized (owner.mNativeBridgeLock) {
            if (owner.mNativeMediaCodecBridge == 0) return;
            // DirectVp9 retires the entire endpoint after every ERROR. A seek can
            // supersede the last event's epoch, but cannot revive a dead endpoint.
            if (code == ERROR) { report(reason); return; }
            boolean invalid = false;
            synchronized (state) {
                if (closed || !running || epoch != generation) return;
                if (code == PRESENTED && !picture) {
                    picture = true;
                    presenting.incrementAndGet();
                }
                if (code == INPUT) {
                    invalid = index < 0 || index >= SLOTS || owned(index);
                    if (!invalid) available |= 1 << index;
                } else if (code == OUTPUT) {
                    invalid = index < 0 || outputs.size() >= SLOTS ||
                            (value != 0 && value != MediaCodec.BUFFER_FLAG_END_OF_STREAM) || !outputs.add(index);
                }
            }
            if (invalid) { report("Invalid direct buffer event"); return; }
            switch (code) {
                case INPUT:
                    owner.mCallback.onInputBufferAvailable(null, index);
                    break;
                case FORMAT:
                    if (index <= 0 || value <= 0 || index > 3840 || value > 2160) {
                        report("Invalid direct dimensions"); return;
                    }
                    MediaFormat f = MediaFormat.createVideoFormat(VP9, index, value);
                    f.setInteger(MediaFormat.KEY_COLOR_STANDARD, MediaFormat.COLOR_STANDARD_BT2020);
                    f.setInteger(MediaFormat.KEY_COLOR_TRANSFER, MediaFormat.COLOR_TRANSFER_ST2084);
                    f.setInteger(MediaFormat.KEY_COLOR_RANGE, MediaFormat.COLOR_RANGE_LIMITED);
                    owner.mCallback.onOutputFormatChanged(null, f);
                    break;
                case OUTPUT:
                    MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
                    info.set(0, (value & MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0 ? 0 : 1, pts, value);
                    owner.mCallback.onOutputBufferAvailable(null, index, info);
                    break;
                case PRESENTED:
                    if (owner.mFrameRendererListener != null)
                        owner.mFrameRendererListener.onFrameRendered(null, pts, when);
                    break;
            }
        }
    }
}
