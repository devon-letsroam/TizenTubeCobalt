package app.hdrtube.tegra.streamtest;

import android.graphics.ImageFormat;
import android.hardware.HardwareBuffer;
import android.media.Image;
import android.media.ImageReader;
import android.media.MediaCodec;
import android.media.MediaFormat;
import android.os.Handler;
import android.os.HandlerThread;
import java.io.IOException;
import java.io.InputStream;
import java.nio.ByteBuffer;
import java.util.Locale;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.locks.LockSupport;

/** Optional concurrent hardware workload. It never replaces or supplies the measured picture. */
final class BackgroundCodec extends Thread implements AutoCloseable {
    private final Network report;
    private final byte[][] packets;
    private final CountDownLatch ready = new CountDownLatch(1);
    private volatile boolean finished, failed;
    private volatile int received;
    private volatile long first, last;
    private int sent;

    BackgroundCodec(Network probe) throws IOException {
        report = probe;
        try (InputStream stream = probe.getContext().getAssets().open("second.ivf")) {
            packets = SdrClip.read(stream);
        }
    }

    void begin() throws InterruptedException {
        start();
        Network.require(ready.await(12, TimeUnit.SECONDS), "SDR decoder timeout");
        check();
    }

    void check() {
        Network.require(!failed && (last == 0 || System.nanoTime() - last < 1000000000L),
                "SDR decoder failed or stalled");
    }

    @Override public void close() throws InterruptedException {
        finished = true;
        join(3000);
        double fps = received > 1 && last > first ? (received - 1) * 1e9 / (last - first) : 0;
        report.log(String.format(Locale.ROOT, "Underlying SDR received=%d submitted=%d rate=%.2f fps",
                received, sent, fps));
        Network.require(!failed && !isAlive() && fps >= 59 && fps <= 61, "Incomplete SDR workload");
    }

    @Override public void run() {
        HandlerThread drain = new HandlerThread("BackgroundFrames");
        drain.start();
        try (ImageReader reader = ImageReader.newInstance(3840, 2160, ImageFormat.PRIVATE, 4,
                HardwareBuffer.USAGE_GPU_SAMPLED_IMAGE)) {
            reader.setOnImageAvailableListener(r -> {
                try (Image image = r.acquireNextImage()) {
                    if (image == null) return;
                    last = System.nanoTime();
                    if (received++ == 0) { first = last; ready.countDown(); }
                } catch (IllegalStateException e) { if (!finished) failed = true; }
            }, new Handler(drain.getLooper()));
            MediaCodec codec = MediaCodec.createByCodecName("OMX.Nvidia.vp9.decode");
            try {
                MediaFormat fmt = MediaFormat.createVideoFormat(MediaFormat.MIMETYPE_VIDEO_VP9, 3840, 2160);
                fmt.setInteger(MediaFormat.KEY_FRAME_RATE, 60);
                fmt.setInteger(MediaFormat.KEY_COLOR_STANDARD, MediaFormat.COLOR_STANDARD_BT709);
                fmt.setInteger(MediaFormat.KEY_COLOR_RANGE, MediaFormat.COLOR_RANGE_LIMITED);
                fmt.setInteger(MediaFormat.KEY_COLOR_TRANSFER, MediaFormat.COLOR_TRANSFER_SDR_VIDEO);
                codec.configure(fmt, reader.getSurface(), null, 0);
                codec.start();
                int queued = 0;
                long origin = 0;
                MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
                while (!finished) {
                    int index;
                    while (queued - sent < 10 && (index = codec.dequeueInputBuffer(0)) >= 0) {
                        ByteBuffer buf = codec.getInputBuffer(index);
                        byte[] data = packets[queued % packets.length];
                        buf.clear();
                        buf.put(data);
                        int flags = (data[0] & 4) == 0 ? MediaCodec.BUFFER_FLAG_KEY_FRAME : 0;
                        codec.queueInputBuffer(index, 0, data.length, queued * 1000000L / 60, flags);
                        queued++;
                    }
                    index = codec.dequeueOutputBuffer(info, 6000);
                    if (index < 0) continue;
                    if (sent == 0) origin = System.nanoTime() + 42000000L;
                    long due = origin + info.presentationTimeUs * 1000L, wait;
                    while ((wait = due - System.nanoTime() - 42000000L) > 0 && !finished)
                        LockSupport.parkNanos(wait);
                    codec.releaseOutputBuffer(index, due);
                    sent++;
                }
                codec.stop();
            } finally { codec.release(); }
        } catch (Exception e) { failed = true; ready.countDown(); }
        finally { drain.quitSafely(); }
    }
}
