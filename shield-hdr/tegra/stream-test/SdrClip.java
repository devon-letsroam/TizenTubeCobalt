package app.hdrtube.tegra.streamtest;

import java.io.BufferedInputStream;
import java.io.DataInputStream;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;

/** Bounded preflight of the optional synthetic 60 Hz SDR workload, on host and device. */
final class SdrClip {
    private static void check(boolean ok) throws IOException {
        if (!ok) throw new IOException("Expected a short 3840x2160p60 limited BT.709 VP9 profile 0 IVF");
    }

    private static int size(byte[] data, int i) {
        return 1 + (((data[i] & 15) << 12) | ((data[i + 1] & 255) << 4) | ((data[i + 2] & 255) >>> 4));
    }

    static byte[][] read(InputStream source) throws IOException {
        DataInputStream input = new DataInputStream(new BufferedInputStream(source));
        ByteBuffer h = ByteBuffer.allocate(32).order(ByteOrder.LITTLE_ENDIAN);
        input.readFully(h.array());
        check(h.getInt(0) == 0x46494b44 && h.getShort(4) == 0 && h.getShort(6) == 32
                && h.getInt(8) == 0x30395056 && h.getShort(12) == 3840 && h.getShort(14) == 2160
                && h.getInt(16) == 60 && h.getInt(20) == 1);
        int count = h.getInt(24), bytes = 0;
        check(count >= 12 && count <= 240);
        byte[][] packets = new byte[count][];
        for (int i = 0; i < count; i++) {
            input.readFully(h.array(), 0, 12);
            int n = h.getInt(0);
            check(n > 0 && n <= 4 * 1024 * 1024 && h.getLong(4) == i);
            bytes += n;
            check(bytes <= 32 * 1024 * 1024);
            byte[] data = packets[i] = new byte[n];
            input.readFully(data);
            check((data[0] & 0xfa) == 0x82 && (i > 0 || (data[0] & 4) == 0));
            if ((data[0] & 4) == 0)
                check(n >= 9 && data[1] == 0x49 && (data[2] & 255) == 0x83 && data[3] == 0x42
                        && (data[4] & 0xf0) == 0x40 && size(data, 4) == 3840 && size(data, 6) == 2160);
        }
        check(input.read() == -1);
        return packets;
    }

    public static void main(String[] files) throws IOException {
        try (FileInputStream in = new FileInputStream(files[0])) {
            System.out.println("Verified SDR test input, " + read(in).length + " packets");
        }
    }
}
