// Compile-time signatures of Cobalt's classes. Do not package these stubs.
package dev.cobalt.media;
import android.media.*;
import java.nio.ByteBuffer;

class MediaCodecBridge {
    public MediaCodecBridge(long p, MediaCodec c, String n, int t, boolean events, boolean ignore) { mNativeMediaCodecBridge = p; }
    static class ColorInfo {
        public int colorRange, colorStandard, colorTransfer;
        public ByteBuffer hdrStaticInfo;
    }
    interface Natives { void onMediaCodecError(long ptr, boolean recoverable, boolean transientFailure, String why); }
    final Object mNativeBridgeLock = new Object();
    long mNativeMediaCodecBridge;
    MediaCodec.Callback mCallback;
    MediaCodec.OnFrameRenderedListener mFrameRendererListener;
    ShieldDirect mShieldDirect;
}
class MediaCodecBridgeJni {
    static MediaCodecBridge.Natives callbacks;
    public static MediaCodecBridge.Natives get() { return callbacks; }
}
class MediaCodecOutputTracker {
    static MediaCodecOutputTracker instance;
    public static MediaCodecOutputTracker get() { return instance; }
    public void register(MediaCodecBridge b) {}
    public void unregister(MediaCodecBridge b) {}
}
