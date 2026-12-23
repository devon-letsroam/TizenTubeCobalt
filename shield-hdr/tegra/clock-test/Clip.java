package app.hdrtube.tegra.pqtest;

import java.io.BufferedInputStream;
import java.io.DataInputStream;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.ArrayList;

/** Same preflight on the build machine and the Shield. IVF does not signal PQ. */
final class Clip {
    static final int SLOT_BYTES = 4 * 1024 * 1024;
    private static final int MAX_PACKETS = 600;
    final int width, height, tick;
    final byte[][] packets;

    private static void require(boolean ok, String reason) throws IOException {
        if (!ok) throw new IOException(reason);
    }

    private static int dimension(byte[] data, int offset) {
        return 1 + (((data[offset] & 7) << 13) | ((data[offset + 1] & 255) << 5)
                | ((data[offset + 2] & 255) >>> 3));
    }

    private void validatePacket(byte[] data, int index) throws IOException {
        int tag = data[0] & 255;
        require((tag & 0xf0) == 0x90, "Expected VP9 profile 2 at packet " + index);
        if ((tag & 0x0c) != 0) {
            require(index != 0, "Clip must begin with a VP9 keyframe");
            return;
        }
        require(data.length >= 9 && data[1] == 0x49 && (data[2] & 255) == 0x83 && data[3] == 0x42,
                "Invalid VP9 keyframe");
        int color = (data[4] & 255) >>> 3;
        require(color == 10 || color == 0, "Expected 10-bit limited BT.2020 or unspecified matrix");
        require(dimension(data, 4) == width && dimension(data, 6) == height,
                "Keyframe size differs from IVF header");
    }

    Clip(InputStream stream) throws IOException {
        DataInputStream in = new DataInputStream(new BufferedInputStream(stream));
        ByteBuffer h = ByteBuffer.allocate(32).order(ByteOrder.LITTLE_ENDIAN);
        in.readFully(h.array());
        require(h.getInt(0) == 0x46494b44 && h.getShort(4) == 0 && h.getShort(6) == 32
                && h.getInt(8) == 0x30395056, "Expected 32-byte DKIF v0 VP90 header");
        width = h.getShort(12) & 65535;
        height = h.getShort(14) & 65535;
        long rate = Integer.toUnsignedLong(h.getInt(16));
        long scale = Integer.toUnsignedLong(h.getInt(20));
        require(rate > 0 && scale > 0 && width > 0 && height > 0, "Invalid dimensions or timebase");

        // Some muxers write duration, not packet count, at header offset 24.
        ArrayList<byte[]> frames = new ArrayList<>();
        long origin = 0, previous = -1;
        double error60 = 0, error5994 = 0;
        int totalBytes = 0;
        while (true) {
            int first = in.read();
            if (first == -1) break;
            h.put(0, (byte) first);
            in.readFully(h.array(), 1, 11);
            int size = h.getInt(0);
            long timestamp = h.getLong(4);
            int index = frames.size();
            require(index < MAX_PACKETS && size > 0 && size <= SLOT_BYTES, "Packet limit exceeded");
            totalBytes += size;
            require(totalBytes <= 64 * 1024 * 1024, "Use a clip no larger than 64 MiB");
            require(timestamp > previous, "Non-increasing IVF timestamp at packet " + index);
            if (index == 0) origin = timestamp;
            previous = timestamp;
            double ms = (timestamp - origin) * 1000.0 * scale / rate;
            error60 = Math.max(error60, Math.abs(ms - index * 1000.0 / 60));
            error5994 = Math.max(error5994, Math.abs(ms - index * 1001.0 / 60));
            byte[] data = new byte[size];
            in.readFully(data);
            validatePacket(data, index);
            frames.add(data);
        }
        require(frames.size() >= 12, "Use 12 to 600 packets");
        require(Math.min(error60, error5994) <= 1.1, "Expected a continuous 60 or 60000/1001 fps grid");
        tick = error60 <= error5994 ? 1000 : 1001;
        packets = frames.toArray(new byte[frames.size()][]);
    }

    // Round each position independently. Accumulating a rounded interval drifts.
    long ns(int frame) { return (frame * 1_000_000_000L * tick + 30_000) / 60_000; }
    long ptsUs(int frame) { return (frame * 1_000_000L * tick + 30_000) / 60_000; }

    public static void main(String[] files) throws IOException {
        for (String path : files) {
            try (InputStream input = new FileInputStream(path)) {
                Clip clip = new Clip(input);
                System.out.println("IVF " + clip.width + "x" + clip.height + " packets="
                        + clip.packets.length + " fps=60000/" + clip.tick);
            }
        }
    }
}
