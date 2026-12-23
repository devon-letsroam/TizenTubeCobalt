package dev.cobalt.media;

import android.content.*;
import android.content.pm.*;
import android.database.Cursor;
import android.graphics.SurfaceTexture;
import android.net.Uri;
import android.os.*;
import android.view.Surface;
import java.nio.ByteBuffer;
import java.util.*;
import org.chromium.base.ContextUtils;
import org.junit.*;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.RuntimeEnvironment;
import org.robolectric.annotation.Config;
import org.robolectric.shadows.ShadowBuild;
import org.robolectric.shadows.ShadowContentResolver;
import static org.junit.Assert.*;
import static org.mockito.Mockito.*;
import static dev.cobalt.media.ShieldDirectTest.*;

@RunWith(RobolectricTestRunner.class)
@Config(sdk=34, manifest=Config.NONE)
public class DirectFactoryTest {
    static final String PROVIDER = "app.hdrtube.local4k", AUTHORITY = PROVIDER+".probe";
    static final String PERMISSION = PROVIDER+".PROBE";
    final List<String> events = new ArrayList<>();
    final ProviderInfo provider = new ProviderInfo();
    final Context ctx = mock(Context.class);
    final PackageManager pm = mock(PackageManager.class);
    final MediaCodecBridge.ColorInfo color = pq();
    boolean available = true, prepared = true, accept = true, start = true;
    SharedPreferences prefs;
    SurfaceTexture texture;
    Surface surface;
    MediaCodecBridge owner;
    final Binder worker = new Binder(){
        protected boolean onTransact(int code, Parcel p, Parcel out, int flags) {
            p.enforceInterface(NAME);
            assertEquals(IBinder.FLAG_ONEWAY,flags);
            assertEquals(1,p.readInt());
            events.add("binder"+code);
            return code != 1 || start;
        }
    };
    final ContentProvider fake = new ContentProvider() {
        public Bundle call(String method, String arg, Bundle data) {
            assertEquals("1",arg);
            events.add(method);
            Bundle result = new Bundle();
            if (method.equals("codecInfo")) {
                assertNull(data);
                result.putBoolean("available", available);
                result.putBoolean("singleStream", true);
            } else if (method.equals("codecSupport")) {
                assertNull(data);
                result.putBoolean("available",available);
                result.putBoolean("prepared",prepared);
            } else {
                assertEquals("codec",method);
                assertSame(surface,data.getParcelable("surface"));
                assertEquals(8*4194304,((SharedMemory)data.getParcelable("memory")).getSize());
                assertNotNull(data.getBinder("callback"));
                assertTrue(data.getBoolean("frameEvents"));
                assertEquals(6,data.getInt("colorTransfer"));
                assertEquals(6,data.getInt("colorStandard"));
                assertEquals(2,data.getInt("colorRange"));
                assertEquals(60,data.getInt("fps"));
                assertArrayEquals(new byte[25], data.getByteArray("hdrStaticInfo"));
                if (accept) result.putBinder("codec",worker);
            }
            return result;
        }
        public boolean onCreate() { return true; }
        public String getType(Uri uri) { throw new AssertionError(); }
        public Cursor query(Uri u,String[] a,String s,String[] b,String t) { throw new AssertionError(); }
        public int delete(Uri u,String s,String[] b) { throw new AssertionError(); }
        public Uri insert(Uri u,ContentValues v) { throw new AssertionError(); }
        public int update(Uri u,ContentValues v,String s,String[] b) { throw new AssertionError(); }
    };

    @Before public void setup() {
        ShadowBuild.setManufacturer("NVIDIA");
        ShadowBuild.setModel("SHIELD Android TV");
        Context app = RuntimeEnvironment.getApplication();
        prefs = app.getSharedPreferences("shield-video",0);
        texture = new SurfaceTexture(0);
        surface = new Surface(texture);
        assertTrue(surface.isValid());
        color.hdrStaticInfo = ByteBuffer.allocate(25);
        ContextUtils.context = ctx;
        when(ctx.getPackageName()).thenReturn("io.gh.reisxd.tizentube.cobalt.hdr");
        when(ctx.getSharedPreferences("shield-video",0)).thenReturn(prefs);
        when(ctx.getPackageManager()).thenReturn(pm);
        when(ctx.getContentResolver()).thenReturn(app.getContentResolver());
        when(ctx.checkSelfPermission(PERMISSION)).thenReturn(PackageManager.PERMISSION_GRANTED);
        provider.exported = provider.enabled = true;
        provider.applicationInfo = new ApplicationInfo();
        provider.applicationInfo.uid = 45678;
        provider.applicationInfo.enabled = true;
        provider.packageName = PROVIDER;
        provider.readPermission = provider.writePermission = PERMISSION;
        when(pm.resolveContentProvider(AUTHORITY,0)).thenReturn(provider);
        when(pm.checkSignatures(android.os.Process.myUid(),45678)).thenReturn(PackageManager.SIGNATURE_MATCH);
        ShadowContentResolver.registerProviderInternal(AUTHORITY, fake);
        MediaCodecOutputTracker.instance = new MediaCodecOutputTracker(){
            public void register(MediaCodecBridge b) { events.add("registered"); }
            public void unregister(MediaCodecBridge b) { events.add("unregistered"); }
        };
    }
    @After public void cleanup() {
        if (owner != null) owner.mShieldDirect.close();
        assertFalse(ShieldDirect.isActive());
        if (surface != null) surface.release();
        if (texture != null) texture.release();
        ContextUtils.context = null;
        ShieldDirect.pqDisplay = null;
        MediaCodecOutputTracker.instance = null;
    }
    MediaCodecBridge create() {
        return owner = ShieldDirect.create(124,VP9,NVIDIA,1920,1080,60,3840,2160,surface,null,
            color,-1,4194304,false,false,false);
    }

    @Test public void rejectWrongPackageSignerOrPermissionWithoutContactingProvider() {
        provider.packageName = "other";
        assertNull(create());
        provider.packageName = PROVIDER;
        provider.readPermission = null;
        assertNull(create());
        provider.readPermission = PERMISSION;
        provider.exported = false;
        assertNull(create());
        provider.exported = true;
        when(pm.checkSignatures(android.os.Process.myUid(),45678)).thenReturn(PackageManager.SIGNATURE_NO_MATCH);
        assertNull(create());
        assertTrue(events.isEmpty());
    }

    @Test public void checkLightweightCapabilityThenStartOnlyOnRealPqCodec() throws Exception {
        assertFalse(ShieldDirect.supported(ctx));
        ShieldDirect.pqDisplay = () -> false;
        assertFalse(ShieldDirect.supported(ctx));
        assertTrue(events.isEmpty());
        ShieldDirect.pqDisplay = () -> true;
        prepared = false;
        available = false;
        assertFalse(ShieldDirect.supported(ctx));
        available = true;
        assertTrue(ShieldDirect.supported(ctx));
        assertEquals(Arrays.asList("codecInfo", "codecInfo"),events);
        ShieldDirect.pqDisplay = () -> false;
        assertNull(create());
        assertFalse(events.contains("codec"));
        ShieldDirect.pqDisplay = () -> true;
        assertNotNull(create());
        assertTrue(events.contains("codec"));
    }

    @Test public void webmPreferenceAndSignerBothRequiredBeforeProbing() throws Exception {
        ShieldDirect.pqDisplay = () -> true;
        prefs.edit().putBoolean("prefer-hdr",false).commit();
        assertFalse(ShieldDirect.supported(ctx));
        prefs.edit().putBoolean("prefer-hdr",true).commit();
        when(pm.checkSignatures(android.os.Process.myUid(),45678)).thenReturn(PackageManager.SIGNATURE_NO_MATCH);
        assertFalse(ShieldDirect.supported(ctx));
        assertTrue(events.isEmpty());
    }

    @Test public void offAndUnavailableLeaveCobaltInControl() {
        prefs.edit().putBoolean("prefer-hdr",false).commit();
        assertNull(create());
        assertTrue(events.isEmpty());
        prefs.edit().putBoolean("prefer-hdr",true).commit();
        available = false;
        assertNull(create());
        assertEquals(Arrays.asList("codecSupport"),events);
    }

    @Test public void rejectedSetupAndFailedStartReleaseWithoutPublication() {
        accept = false;
        assertNull(create());
        assertEquals(Arrays.asList("codecSupport","codec"),events);
        events.clear();
        accept = true;
        start = false;
        assertNull(create());
        assertEquals(Arrays.asList("codecSupport","codec","registered","binder1","binder5","unregistered"),events);
        assertFalse(ShieldDirect.isActive());
    }

    @Test public void firstPictureDoesNotFollowFromSetupAlone() {
        assertNotNull(create());
        assertTrue(ShieldDirect.isActive());
        assertFalse(ShieldDirect.hasPicture());
        assertEquals(0,color.hdrStaticInfo.position());
        assertEquals(Arrays.asList("codecSupport","codec","registered","binder1"),events);
        owner.mShieldDirect.close();
        assertEquals("binder5",events.get(4));
        assertTrue(surface.isValid());
    }
}
