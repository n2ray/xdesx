package com.termux.x11;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.Arrays;

public final class LinuxPcmCheck {
    private static void check(boolean ok) {
        if (!ok) throw new AssertionError();
    }
    private static ByteBuffer samples(byte[] b) {
        return ByteBuffer.wrap(b).order(ByteOrder.LITTLE_ENDIAN);
    }
    public static void main(String[] args) throws Exception {
        LinuxPcm q = new LinuxPcm();
        byte[] period = new byte[256 * 4], out = new byte[240 * 4];
        int read = 0, written = 0;
        // Exact 256-to-240 conversion, including stereo order at ring wrap.
        for (int i = 0; i < 1600; i++) {
            while (written - read < 480 && written - read + 256 <= 720) {
                ByteBuffer b = samples(period);
                for (int j = 0; j < 256; j++, written++) {
                    int v = 10 + written % 30000;
                    b.putShort((short)v).putShort((short)-v);
                }
                check(q.put(period, period.length));
            }
            Arrays.fill(out, (byte)0);
            check(q.mix(out, 1_000_000L + i * 5000L, false));
            check(q.startUs == 1_000_000L + i * 5000L);
            ByteBuffer b = samples(out);
            for (int j = 0; j < 240; j++, read++) {
                int v = 10 + read % 30000;
                check(b.getShort() == v && b.getShort() == -v);
            }
            check(q.queuedUs() == (written - read) * 1000 / 48);
        }
        check(q.shortReads == 0);
        q.close();
        check(!q.put(period, period.length) && !q.mix(out, 0, false));
        LinuxPcm mixed = new LinuxPcm();
        byte[] pair = new byte[480 * 4];
        for (int i = 0; i < pair.length; i += 4) samples(pair).putShort(i,(short)30000).putShort(i+2,(short)-30000);
        check(mixed.put(pair, pair.length));
        samples(out).putShort(0, (short)9000).putShort(2, (short)-9000);
        check(mixed.mix(out, 321000, false));
        check(samples(out).getShort(0) == 32767 && samples(out).getShort(2) == -32768);
        byte[] copy = out.clone();
        check(!mixed.mix(out, 326000, true) && Arrays.equals(copy, out));
        check(!mixed.mix(out, 331000, false));
        check(mixed.shortReads == 1);
        check(mixed.put(new byte[pair.length], pair.length));
        check(!mixed.mix(out, 900000, false) && mixed.startUs == 900000);
        check(Arrays.equals(copy, out));
        LinuxPcm wide = new LinuxPcm();
        check(wide.put(new byte[384 * 4], 384 * 4));
        wide.mix(out, 1_000_000L, false);
        check(wide.queuedUs() == 3000);
        LinuxPcm stalled = new LinuxPcm();
        check(stalled.put(pair, pair.length));
        check(!stalled.put(pair, pair.length) && !stalled.closed());
        check(stalled.queuedUs() == 0 && !stalled.put(period, period.length));
        LinuxPcm stopped = new LinuxPcm();
        check(stopped.put(pair, pair.length));
        boolean[] accepted = {true};
        Thread waiting = new Thread(() -> accepted[0] = stopped.put(pair, pair.length));
        waiting.start();
        stopped.close();
        waiting.join(1000);
        check(!waiting.isAlive() && !accepted[0]);
    }
}
