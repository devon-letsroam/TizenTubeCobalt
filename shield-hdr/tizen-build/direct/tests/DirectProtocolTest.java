package dev.cobalt.media;

import android.graphics.SurfaceTexture;
import android.media.MediaCodec;
import android.os.*;
import android.view.Surface;
import app.hdrtube.decoder.DirectVp9;
import java.lang.reflect.Field;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;
import org.robolectric.annotation.LooperMode;
import static org.junit.Assert.*;

@RunWith(RobolectricTestRunner.class)
@Config(sdk=34, manifest=Config.NONE)
@LooperMode(LooperMode.Mode.PAUSED)
public class DirectProtocolTest {
    // Drain only already submitted commands, without sleeping or polling.
    static void drain(IBinder endpoint, String name) throws Exception {
        Field field = endpoint.getClass().getDeclaredField(name);
        field.setAccessible(true);
        CountDownLatch done = new CountDownLatch(1);
        assertTrue(((Handler)field.get(endpoint)).post(done::countDown));
        assertTrue(done.await(2,TimeUnit.SECONDS));
    }

    @Test public void realWorkerAcceptsHostCommandsWithoutAFrameOrGpu() throws Exception {
        ShieldDirectTest host = new ShieldDirectTest();
        host.before();
        SurfaceTexture texture = new SurfaceTexture(0);
        Surface surface = new Surface(texture);
        try (SharedMemory memory = SharedMemory.create("HostTest",8*4194304)) {
            Bundle args = new Bundle();
            args.putParcelable("surface",surface);
            args.putParcelable("memory",memory);
            args.putBinder("callback",host.direct);
            args.putInt("colorStandard",6);
            args.putInt("colorTransfer",6);
            args.putInt("colorRange",2);
            args.putBoolean("frameEvents",true);
            IBinder endpoint = DirectVp9.Companion.open(args);
            assertNotNull(endpoint);
            ShieldDirectTest.field("remote").set(host.direct, endpoint);
            assertTrue(host.direct.start());
            drain(endpoint,"decoder");
            host.idle();
            for (int i=0;i<8;i++) assertEquals("i"+i,host.received.get(i));
            assertEquals(0,host.direct.queue(0,0,0,0,MediaCodec.BUFFER_FLAG_CODEC_CONFIG));
            drain(endpoint,"decoder");
            host.idle();
            assertEquals("i0",host.received.get(8));
            host.direct.flush();
            assertTrue(host.direct.start());
            drain(endpoint,"decoder");
            host.idle();
            assertEquals(17,host.received.size());
            assertEquals(0,host.direct.queue(2,0,0,0,MediaCodec.BUFFER_FLAG_END_OF_STREAM));
            drain(endpoint,"decoder");
            drain(endpoint,"display");
            host.idle();
            assertEquals("o0@0/4/0",host.received.get(17));
            assertTrue(host.direct.release(0,false));
            drain(endpoint,"display");
            assertFalse(ShieldDirect.hasPicture());
            host.direct.close();
        } finally {
            host.after();
            surface.release();
            texture.release();
        }
    }
}
