package dev.cobalt.media;

import android.media.MediaCodec;
import android.media.MediaCrypto;
import org.robolectric.shadow.api.Shadow;
import android.media.MediaFormat;
import android.os.*;
import java.lang.reflect.Constructor;
import java.lang.reflect.Field;
import java.nio.ByteBuffer;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import org.junit.*;
import static org.junit.Assert.*;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.Shadows;
import org.robolectric.annotation.Config;
import org.robolectric.annotation.LooperMode;

@RunWith(RobolectricTestRunner.class)
@Config(sdk=34, manifest=Config.NONE)
@LooperMode(LooperMode.Mode.PAUSED)
public class ShieldDirectTest {
    static final String NAME = "app.hdrtube.vp9.v1";
    static final String VP9 = "video/x-vnd.on2.vp9", NVIDIA = "OMX.Nvidia.vp9.decode";
    ShieldDirect direct;
    MediaCodecBridge bridge;
    final List<String> received = new ArrayList<>();
    final List<String> sent = new ArrayList<>();
    final Binder remote = new Binder() {
        protected boolean onTransact(int code, Parcel p, Parcel out, int flags) {
            assertEquals(FLAG_ONEWAY, flags);
            p.enforceInterface(NAME);
            int generation = p.readInt();
            String entry = code + ":" + generation;
            if (code == 2) entry += ":" + p.readInt() + ":" + p.readInt() + ":" + p.readInt() + ":" + p.readLong() + ":" + p.readInt();
            if (code == 3) entry += ":" + p.readInt() + ":" + p.readLong();
            assertEquals(0, p.dataAvail());
            sent.add(entry);
            return true;
        }
    };
    static Field field(String name) throws Exception {
        Field f = ShieldDirect.class.getDeclaredField(name);
        f.setAccessible(true);
        return f;
    }
    ShieldDirect build(int uid) throws Exception {
        Constructor<ShieldDirect> ctor = ShieldDirect.class.getDeclaredConstructor(MediaCodecBridge.class, int.class);
        ctor.setAccessible(true);
        ShieldDirect adapter = ctor.newInstance(bridge, uid);
        field("remote").set(adapter, remote);
        ByteBuffer[] slots = (ByteBuffer[])field("slots").get(adapter);
        for (int i=0;i<slots.length;i++) slots[i] = ByteBuffer.allocateDirect(128);
        return adapter;
    }
    @Before public void before() throws Exception {
        bridge = new MediaCodecBridge(1, null, NAME, -1, true, true);
        MediaCodecBridgeJni.callbacks = (ptr, recoverable, temporary, reason) -> {
            assertEquals(1, ptr);
            assertFalse(recoverable || temporary);
            received.add("error");
        };
        bridge.mCallback = new MediaCodec.Callback() {
            public void onInputBufferAvailable(MediaCodec codec,int index) { received.add("i" + index); }
            public void onOutputBufferAvailable(MediaCodec codec,int index,MediaCodec.BufferInfo info) {
                received.add("o" + index + "@" + info.presentationTimeUs + "/" + info.flags + "/" + info.size);
            }
            public void onOutputFormatChanged(MediaCodec codec, MediaFormat f) {
                assertEquals(6, f.getInteger(MediaFormat.KEY_COLOR_TRANSFER));
                received.add("f" + f.getInteger(MediaFormat.KEY_WIDTH) + "x" + f.getInteger(MediaFormat.KEY_HEIGHT));
            }
            public void onError(MediaCodec codec, MediaCodec.CodecException error) { fail(); }
        };
        bridge.mFrameRendererListener=(codec,pts,t)->received.add("p" + pts + "@" + t);
        direct = build(Binder.getCallingUid());
    }
    @After public void after() {
        if (direct != null) direct.close();
        assertFalse(ShieldDirect.hasPicture());
        assertFalse(ShieldDirect.isActive());
        MediaCodecBridgeJni.callbacks = null;
    }
    boolean callback(int code,int gen, int val,long pts,int flags) throws Exception {
        Parcel p = Parcel.obtain();
        try {
            p.writeInterfaceToken(NAME);
            p.writeInt(gen);
            if (code == 4) p.writeString("Decoder stopped");
            else if (code == 5) { p.writeLong(pts); p.writeLong(val); }
            else {
                p.writeInt(val);
                if (code == 3) p.writeLong(pts);
                if (code == 2 || code == 3) p.writeInt(flags);
            }
            p.setDataPosition(0);
            return direct.onTransact(code,p,null,IBinder.FLAG_ONEWAY);
        } finally { p.recycle(); }
    }
    void idle() { Shadows.shadowOf(Looper.getMainLooper()).idle(); }

    @Test public void directFormatPreservesNativePortraitAndSquareDimensions() throws Exception {
        assertTrue(direct.start());
        for (int[] pair : new int[][]{{720,1280},{1080,1920},{1440,2560},{2160,3840},
                {641,355},{1279,719},{777,1283}}) {
            int w = pair[0], h = pair[1];
            assertTrue(callback(2,1,w,0,h));
            assertTrue(callback(2,1,w,0,w));
            idle();
            assertEquals(Arrays.asList("f"+w+"x"+h, "f"+w+"x"+w), received);
            received.clear();
        }
        for (int[] pair : new int[][]{{854,480},{640,360},{426,240},{256,144},{3840,2026},
                {2560,1350},{1920,1012},{1280,676},{1920,800},{1440,1080},{64,64},{3840,64},
                {1920,801},{3839,2026},{65,64},{2159,3839}}) {
            assertTrue(ShieldDirect.supportedSize(pair[0],pair[1]));
            assertTrue(ShieldDirect.supportedSize(pair[1],pair[0]));
        }
        for (int[] pair : new int[][]{{0,720},{-1,1080},{62,2568},{2160,3848},{3840,2162},
                {2162,2162},{2161,2161},{3841,2160},{1920,63},
                {Integer.MAX_VALUE,2160},{3840,3840}}) {
            assertFalse(ShieldDirect.supportedSize(pair[0],pair[1]));
        }
        assertTrue(callback(2,1,2160,0,3848));
        idle();
        assertEquals(Arrays.asList("error"),received);
        assertFalse(ShieldDirect.isActive());
    }

    @Test public void callbackRoundTripAndArbitraryOutputIndices() throws Exception {
        assertTrue(direct.start());
        assertTrue(ShieldDirect.isActive());
        assertNull(direct.input(4));
        callback(1,1,4,0,0);
        callback(2,1,3840,0,2160);
        idle();
        ByteBuffer slot = direct.input(4);
        assertTrue(slot.isDirect());
        slot.put(3,(byte)0x92);
        assertEquals(0, direct.queue(4,3,14,4321000000L,1));
        assertNull(direct.input(4));
        callback(3,1,94736,4321000000L,0);
        idle();
        assertTrue(direct.release(94736,3432194000000L));
        assertFalse(direct.release(94736,true));
        callback(5,1,12345678,4321000000L,0);
        callback(3,1,99123,4322000000L,4);
        idle();
        assertTrue(direct.release(99123,false));
        direct.close();
        direct.close();
        assertFalse(ShieldDirect.isActive());
        assertEquals(Arrays.asList("i4","f3840x2160","o94736@4321000000/0/1","p4321000000@12345678","o99123@4322000000/4/0"),received);
        assertEquals(Arrays.asList("1:1","2:1:4:3:14:4321000000:1","3:1:94736:3432194000000","3:1:99123:-1","5:1"),sent);
    }

    @Test public void callbacksFromBeforeFlushCannotSupplyRestartedDecoder() throws Exception {
        assertTrue(direct.start());
        callback(1,1,1,0,0);
        callback(3,1,74,1000,0);
        direct.flush();
        assertTrue(direct.start());
        callback(1,1,3,0,0);
        callback(1,2,7,0,0);
        callback(3,2,101,3000,0);
        idle();
        assertNull(direct.input(1));
        assertNotNull(direct.input(7));
        assertFalse(direct.release(74,false));
        assertTrue(direct.release(101,true));
        assertEquals(Arrays.asList("i7","o101@3000/0/1"),received);
        assertEquals(Arrays.asList("1:1","4:1","1:2","3:2:101:0"),sent);
        callback(1,2,1,0,0);
        direct.close();
        idle();
        assertEquals(2,received.size());
    }

    @Test public void callbacksRequireTheProviderUid() throws Exception {
        direct.close();
        direct = build(Binder.getCallingUid() + 1);
        assertTrue(direct.start());
        assertFalse(callback(1,1,1,0,0));
        idle();
        assertTrue(received.isEmpty());
    }

    static MediaCodecBridge.ColorInfo pq() {
        MediaCodecBridge.ColorInfo c = new MediaCodecBridge.ColorInfo();
        c.colorTransfer = MediaFormat.COLOR_TRANSFER_ST2084;
        c.colorStandard = MediaFormat.COLOR_STANDARD_BT2020;
        c.colorRange = MediaFormat.COLOR_RANGE_LIMITED;
        return c;
    }

    @Test public void onlyOrdinaryClearVp9WithExplicitPq() {
        MediaCodecBridge.ColorInfo color = pq();
        assertTrue(ShieldDirect.eligible(VP9,NVIDIA,60,-1,null,color,4194304));
        assertTrue(ShieldDirect.eligible(VP9,"OMX.google.vp9.decoder",0,-1,null,color,-1));
        for (String name : new String[]{null, NAME, NVIDIA+".secure", "unknown"}) {
            assertFalse(ShieldDirect.eligible(VP9,name,60,-1,null,color,0));
        }
        assertFalse(ShieldDirect.eligible(VP9,NVIDIA,60,0,null,color,0));
        assertFalse(ShieldDirect.eligible(VP9,NVIDIA,60,-1,Shadow.newInstanceOf(MediaCrypto.class),color,0));
        assertFalse(ShieldDirect.eligible("video/av01",NVIDIA,60,-1,null,color,0));
        assertFalse(ShieldDirect.eligible(VP9,NVIDIA,60,-1,null,null,0));
        assertFalse(ShieldDirect.eligible(VP9,NVIDIA,61,-1,null,color,0));
        assertFalse(ShieldDirect.eligible(VP9,NVIDIA,-1,-1,null,color,0));
        assertFalse(ShieldDirect.eligible(VP9,NVIDIA,0,-1,null,color,4194305));
        color.colorRange = 1;
        assertFalse(ShieldDirect.eligible(VP9,NVIDIA,0,-1,null,color,0));
        color.colorRange = 0;
        assertTrue(ShieldDirect.eligible(VP9,NVIDIA,0,-1,null,color,0));
        color.colorStandard = MediaFormat.COLOR_STANDARD_BT709;
        assertFalse(ShieldDirect.eligible(VP9,NVIDIA,0,-1,null,color,0));
        color.colorStandard = MediaFormat.COLOR_STANDARD_BT2020;
        for (int transfer : new int[]{0, MediaFormat.COLOR_TRANSFER_SDR_VIDEO, MediaFormat.COLOR_TRANSFER_HLG}) {
            color.colorTransfer = transfer;
            assertFalse(ShieldDirect.eligible(VP9,NVIDIA,0,-1,null,color,0));
        }
    }

    @Test public void onlyBoundedProfile2PacketsConfigOrEmptyEnd() {
        ByteBuffer b = ByteBuffer.wrap(new byte[]{(byte)0x82,(byte)0x92,(byte)0xb2});
        assertFalse(ShieldDirect.profile2(b,0,1,0));
        assertTrue(ShieldDirect.profile2(b,1,1,0));
        assertFalse(ShieldDirect.profile2(b,2,1,0));
        assertFalse(ShieldDirect.profile2(b,3,1,0));
        assertFalse(ShieldDirect.profile2(b,Integer.MAX_VALUE,Integer.MAX_VALUE,0));
        assertFalse(ShieldDirect.profile2(b,-1,0,0));
        assertFalse(ShieldDirect.profile2(b,0,-1,0));
        assertFalse(ShieldDirect.profile2(b,1,1,MediaCodec.BUFFER_FLAG_PARTIAL_FRAME));
        assertTrue(ShieldDirect.profile2(b,0,0,MediaCodec.BUFFER_FLAG_END_OF_STREAM));
        assertFalse(ShieldDirect.profile2(b,0,1,MediaCodec.BUFFER_FLAG_END_OF_STREAM));
        assertTrue(ShieldDirect.profile2(b,0,1,MediaCodec.BUFFER_FLAG_CODEC_CONFIG));
        b.limit(1);
        assertFalse(ShieldDirect.profile2(b,1,1,0));
        assertFalse(ShieldDirect.profile2(null,1,1,0));
    }

    @Test public void notifyCurrentHostOnceWhenTheFirstPictureArrivesAndWhenItLeaves() throws Exception {
        List<Boolean> changes = new ArrayList<>();
        Runnable old = () -> fail("stale activity");
        Runnable current = () -> changes.add(ShieldDirect.hasPicture());
        ShieldDirect.observePictures(old, true);
        ShieldDirect.observePictures(current, true);
        ShieldDirect.observePictures(old, false);
        try {
            assertTrue(direct.start());
            callback(2,1,3840,0,2160);
            callback(3,1,53,0,0);
            idle();
            assertTrue(changes.isEmpty());
            assertTrue(direct.release(53,true));
            callback(5,1,8,0,0);
            callback(5,1,9,0,0);
            idle();
            assertEquals(Arrays.asList(true),changes);
            direct.flush();
            assertEquals(Arrays.asList(true,false),changes);
            assertTrue(direct.start());
            callback(5,1,10,0,0);
            callback(5,2,11,0,0);
            idle();
            assertEquals(Arrays.asList(true,false,true),changes);
            ShieldDirect.observePictures(current,false);
            direct.close();
            idle();
            assertFalse(ShieldDirect.hasPicture());
            assertEquals(3,changes.size());
        } finally { ShieldDirect.observePictures(current, false); }
    }

    @Test public void pictureOnlyAfterSuccessfulDisplayAndClearedOnFlushOrFailure() throws Exception {
        bridge.mFrameRendererListener = null;
        assertTrue(direct.start());
        assertFalse(direct.start());
        callback(2,1,3840,0,2160);
        callback(3,1,53,0,0);
        idle();
        assertFalse(ShieldDirect.hasPicture());
        assertTrue(direct.release(53,true));
        callback(5,1,5678,0,0);
        idle();
        assertTrue(ShieldDirect.hasPicture());
        assertEquals(2, ShieldDirect.PICTURE_STATE.getAsInt());
        direct.flush();
        assertFalse(ShieldDirect.hasPicture());
        assertEquals(1, ShieldDirect.PICTURE_STATE.getAsInt());
        assertTrue(direct.start());
        callback(5,1,5679,0,0);
        idle();
        assertFalse(ShieldDirect.hasPicture());
        callback(5,2,5680,0,0);
        idle();
        assertTrue(ShieldDirect.hasPicture());
        direct.binderDied();
        direct.binderDied();
        idle();
        assertEquals(Arrays.asList("f3840x2160","o53@0/0/1","error"),received);
        assertFalse(ShieldDirect.hasPicture());
        assertFalse(ShieldDirect.isActive());
        assertEquals(0, ShieldDirect.PICTURE_STATE.getAsInt());
        assertFalse(direct.start());
        direct.close();
        direct.binderDied();
        idle();
        assertEquals(3, received.size());
    }

    @Test public void staleNativePointerDropsCallbacksAndTeardownIsIdempotent() throws Exception {
        assertTrue(direct.start());
        callback(1,1,0,0,0);
        callback(5,1,99,0,0);
        bridge.mNativeMediaCodecBridge = 0;
        idle();
        assertTrue(received.isEmpty());
        assertFalse(ShieldDirect.hasPicture());
        assertNull(direct.input(0));
        direct.close();
        direct.close();
        assertEquals(Arrays.asList("1:1","5:1"),sent);
        assertFalse(direct.start());
        assertEquals(10, direct.queue(0,0,1,0,0));
        assertFalse(direct.release(0,false));
    }

    @Test public void badSlotsAndMalformedCallbacksNeverReachOwner() throws Exception {
        assertTrue(direct.start());
        Parcel p = Parcel.obtain();
        try {
            p.writeInterfaceToken(NAME);
            p.writeInt(1);
            p.writeInt(0);
            p.writeInt(99);
            p.setDataPosition(0);
            assertFalse(direct.onTransact(1,p,null,IBinder.FLAG_ONEWAY));
            p.setDataPosition(0);
            assertFalse(direct.onTransact(1,p,null,0));
            p.setDataPosition(0);
            assertFalse(direct.onTransact(3,p,null,IBinder.FLAG_ONEWAY));
        } finally { p.recycle(); }
        assertEquals(10,direct.queue(-1,0,10,1,0));
        assertEquals(10,direct.queue(8,0,10,1,0));
        callback(1,1,8,0,0);
        idle();
        assertEquals(Arrays.asList("error"),received);
        assertFalse(ShieldDirect.isActive());
    }

    @Test public void terminalErrorDuringSeekCannotLeaveADeadEndpointActive() throws Exception {
        assertTrue(direct.start());
        callback(4,1,0,0,0);
        direct.flush();
        assertTrue(direct.start());
        callback(1,2,0,0,0);
        idle();
        assertEquals(Arrays.asList("error"),received);
        assertFalse(ShieldDirect.isActive());
        assertNull(direct.input(0));
    }

    @Test public void thirteenthOutstandingOutputReportsOneError() throws Exception {
        assertTrue(direct.start());
        for (int i=0;i<14;i++) callback(3,1,i,0,0);
        idle();
        assertEquals(13,received.size());
        assertEquals("error",received.get(12));
        assertFalse(direct.release(0,true));
    }
}
