// SPDX-License-Identifier: LGPL-2.1-or-later
// Android shell smoke test for the same JNI methods invoked by Media3.
package app.hdrtube.decoder;

import android.graphics.ImageFormat;
import android.hardware.HardwareBuffer;
import android.media.Image;
import android.media.ImageReader;
import android.view.Surface;
import java.io.RandomAccessFile;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.ArrayList;
import java.util.concurrent.ArrayBlockingQueue;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicReference;

public class TegraVp9 {
    static native void nPrepare();
    static native long nOpen(int w,int h,int threads);
    static native int nSend(long ctx,ByteBuffer b,int offset,int size,long pts);
    static native int nDrain(long ctx);
    static native int nReceiveHeld(long ctx,int[] meta,long[] pts,long[] out);
    static native void nReleaseHeld(long frame);
    static native int nPresent(long frame,Surface surface,float fps,float[] metadata);
    static native void nFlush(long ctx);
    static native void nClose(long ctx);
    static native String nLastError(long ctx);

    static void require(boolean condition,String reason) {
        if (!condition) throw new IllegalStateException(reason);
    }

    static int w,h;
    static int delivered;
    static long started,steady;
    static final AtomicReference<Throwable> failure=new AtomicReference<>();
    static void consume(ImageReader reader,int count) {
        try {
            while(delivered<count){
                long end=System.nanoTime()+2_000_000_000L;
                Image next;
                while((next=reader.acquireNextImage())==null) {
                    require(System.nanoTime()<end,"waiting for consumer image");
                    Thread.sleep(1);
                }
                try(Image image=next; HardwareBuffer b=image.getHardwareBuffer()) {
                    require(b!=null && b.getWidth()==w && b.getHeight()==h &&
                        b.getFormat()==HardwareBuffer.RGBA_1010102,"10-bit output");
                }
                if(++delivered==10) steady=System.nanoTime();
            }
        } catch(Throwable e) {failure.set(e);}
    }

    static long decode(long ctx,ByteBuffer pkt,int i) {
        long[] pts=new long[1],frame=new long[1];
        int[] meta=new int[21];
        int result=nSend(ctx,pkt,0,pkt.remaining(),i*16683L);
        if(result==0) result=nReceiveHeld(ctx,meta,pts,frame);
        if(result!=0) throw new IllegalStateException("frame "+i+" status "+result+" "+nLastError(ctx));
        require(frame[0]!=0 && pts[0]==i*16683L && meta[0]==w && meta[1]==h &&
                meta[2]==10 && meta[6]==0,"layout, range or timestamps");
        return frame[0];
    }

    public static void main(String[] args) throws Exception {
        System.load(args[0]);
        ArrayList<ByteBuffer> pkts=new ArrayList<>();
        try(RandomAccessFile f=new RandomAccessFile(args[1],"r")){
            byte[] raw=new byte[32];
            f.readFully(raw);
            ByteBuffer header=ByteBuffer.wrap(raw).order(ByteOrder.LITTLE_ENDIAN);
            require(header.getInt(0)==0x46494b44 && header.getInt(8)==0x30395056,"IVF VP9");
            w=header.getShort(12); h=header.getShort(14);
            int frames=header.getInt(24);
            require(frames>10 && frames<=600 && f.length()<=64*1024*1024,"sample size");
            for(int i=0;i<frames;i++) {
                f.readFully(raw,0,12);
                int len=header.getInt(0);
                require(len>0 && len<=16*1024*1024,"packet length");
                byte[] packet=new byte[len];
                f.readFully(packet);
                ByteBuffer b=ByteBuffer.allocateDirect(len);
                b.put(packet).flip();
                pkts.add(b);
            }
        }
        long base=System.nanoTime();
        nPrepare();
        long ready=System.nanoTime();
        final long ctx=nOpen(w,h,4);
        System.out.printf("GPU preparation %.1f ms, open %.1f ms%n",
            (ready-base)*1e-6,(System.nanoTime()-ready)*1e-6);
        require(ctx!=0,"open");
        long beforeSeek=decode(ctx,pkts.get(0),0);
        nFlush(ctx);
        nReleaseHeld(beforeSeek);
        try(ImageReader reader=ImageReader.newInstance(w,h,ImageFormat.PRIVATE,3,
                HardwareBuffer.USAGE_GPU_SAMPLED_IMAGE)) {
            Surface target=reader.getSurface();
            ArrayBlockingQueue<Long> queue=new ArrayBlockingQueue<>(3);
            Thread consumer=new Thread(()->consume(reader,pkts.size()));
            Thread render=new Thread(()->{
                try {
                    for(int i=0;i<pkts.size();i++){
                        Long held=queue.poll(3,TimeUnit.SECONDS);
                        require(held!=null,"missing frame");
                        try {require(nPresent(held,target,59.94f,null)==1,"presentation");}
                        finally {nReleaseHeld(held);}
                    }
                }catch(Throwable e){failure.set(e);}
            });
            started=System.nanoTime();
            consumer.start(); render.start();
            for(int i=0;i<pkts.size();i++) {
                if(failure.get()!=null) throw new Exception(failure.get());
                long held=decode(ctx,pkts.get(i),i);
                if(!queue.offer(held,2,TimeUnit.SECONDS))
                    throw new Exception("queue timeout",failure.get());
            }
            require(nDrain(ctx)==0,"drain");
            require(nReceiveHeld(ctx,new int[21],new long[1],new long[1])==2,"end of input");
            render.join(); consumer.join();
            if(failure.get()!=null) throw new Exception(failure.get());
            long end=System.nanoTime();
            require(delivered==pkts.size(),"missing images");
            System.out.printf("Android PQ output %dx%d %d buffers, %.2f fps, %.2f after 10 warmup%n",
                w,h,delivered,delivered*1e9/(end-started),(delivered-10)*1e9/(end-steady));
            nFlush(ctx);
            long held=decode(ctx,pkts.get(0),0);
            nClose(ctx);
            nReleaseHeld(held);
        }
        long next=nOpen(w,h,4);
        require(next!=0,"reopen");
        nReleaseHeld(decode(next,pkts.get(0),0));
        nClose(next);
        System.out.println("PASS reopen, flush, timestamps, concurrent presentation, EOS, release after close");
    }
}
