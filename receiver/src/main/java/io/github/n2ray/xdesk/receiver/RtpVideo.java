package io.github.n2ray.xdesk.receiver;

import io.github.rasulnurmamedow.moonlighthost.Moonlight;
import java.nio.ByteBuffer;
import java.util.Arrays;

/** Private RTP payload for one encoded access unit. All callbacks run on the reader thread. */
final class RtpVideo {
    static final int HEADER = 48, CHUNK = 1152, MAX_FRAME = 2 << 20;
    private static final int WINDOW = 5, GROUP = 8, KEY = 2;
    private long waitNs = 20_000_000L;
    private int clean;
    long reorderNs() { return waitNs; }
    private static final int MAX_PARTS = (MAX_FRAME + CHUNK - 1) / CHUNK;

    interface Sink {
        boolean frame(long pts, int flags, byte[] bytes, int size);
        void requestKey();
        default boolean recoverDecoder() { return false; }
    }

    private final long tokenA, tokenB;
    private final Sink sink;
    private final Slot[] slots = new Slot[WINDOW];
    private int next, pulse;
    private boolean allowIdle;
    void allowIdle() { allowIdle = true; }

    boolean idle(ByteBuffer p) {
        if (!allowIdle || needKey || p.remaining() != 24 || p.getLong() != tokenA ||
                p.getLong() != tokenB || p.getInt() != next) return false;
        int n = p.getInt();
        if (n - pulse <= 0) return false;
        pulse = n;
        return true;
    }
    private Moonlight.Receiver moon;
    void enableMoonlight() { moon = new Moonlight.Receiver(); }
    void close() { if (moon != null) moon.close(); }

    // The host starts at frame 1. 'next' counts completed frames, matching idle pulses.
    private void moonPacket(ByteBuffer p) {
        if (p.remaining() != 1200 || p.getLong() != tokenA || p.getLong() != tokenB) return;
        int n = moon.packet(p.array());
        if (n == 0) return;
        fragments++;
        if (n == 1) return;
        recovered = moon.recovered;
        if (moon.frame != next + 1) {
            losses++;
            needKey = true;
        }
        next = moon.frame;
        if (needKey && moon.flags != KEY) {
            skipped++;
            sink.requestKey();
        } else {
            needKey = sink.frame(moon.pts, moon.flags, moon.data, n);
            if (needKey) { rejected++; sink.requestKey(); }
            else delivered++;
        }
    }

    private boolean needKey = true;
    int delivered, recovered, losses, rejected, skipped, fragments;
    boolean recoverDecoder() { return needKey && sink.recoverDecoder(); }
    void refresh() { sink.requestKey(); }

    RtpVideo(long a, long b, Sink sink) {
        tokenA = a;
        tokenB = b;
        this.sink = sink;
        for (int i = 0; i < WINDOW; i++) slots[i] = new Slot();
    }

    // Frame numbers use modulo-2^32 arithmetic. Find by identity, not id % WINDOW across wrap.
    void packet(ByteBuffer p, long now) {
        if (moon != null) { moonPacket(p); return; }
        int length = p.remaining() - HEADER;
        if (length <= 0 || length > CHUNK || (p.get() & 255) != 0x80) return;
        int type = p.get() & 127;
        if (type != 96 && type != 97) return;
        p.getShort();
        p.getInt();
        if (p.getInt() != (int) tokenA || p.getLong() != tokenA || p.getLong() != tokenB) return;
        int id = p.getInt(), size = p.getInt();
        long pts = p.getLong();
        int index = p.getShort() & 65535, flags = p.get() & 255;
        if (p.get() != 0 || (flags != 0 && flags != KEY) || size <= 0 || size > MAX_FRAME) return;
        int count = (size + CHUNK - 1) / CHUNK;
        boolean parity = type == 97;
        if (index >= count || (parity && index % GROUP != 0)) return;
        if (length != (parity ? CHUNK : Math.min(CHUNK, size - index * CHUNK))) return;
        int delta = id - next;
        if (delta < 0) return;
        if (delta >= WINDOW) {
            lose();
            next = id;
            for (Slot slot : slots) slot.used = false;
        }
        Slot s = find(id);
        if (s == null) {
            for (Slot slot : slots) {
                if (!slot.used) {
                    s = slot;
                    s.begin(id, size, count, pts, flags, now);
                    break;
                }
            }
        }
        if (s == null || s.size != size || s.pts != pts || s.flags != flags) return;
        if (parity ? s.parity[index / GROUP] : s.present[index]) return;
        fragments++;
        if (s.add(p, index, parity)) recovered++;
        tick(now);
    }

    private Slot find(int id) {
        for (Slot s : slots) if (s.used && s.id == id) return s;
        return null;
    }

    private void lose() {
        losses++;
        waitNs = 20_000_000L;
        clean = 0;
        needKey = true;
        sink.requestKey();
    }

    void tick(long now) {
        while (true) {
            Slot s = find(next);
            if (s != null && s.received == s.count) {
                if (needKey && s.flags != KEY) {
                    skipped++;
                    sink.requestKey();
                } else {
                    needKey = sink.frame(s.pts, s.flags, s.data, s.size);
                    if (needKey) { rejected++; sink.requestKey(); }
                    else {
                        delivered++;
                        long span = now - s.start;
                        if (span > waitNs) {
                            waitNs = Math.min(20_000_000L, span + 2_000_000L);
                            clean = 0;
                        } else if (++clean >= 60) {
                            waitNs = Math.max(8_000_000L, waitNs - 2_000_000L);
                            clean = 0;
                        }
                    }
                }
                s.used = false;
                next++;
                continue;
            }
            // Do not wait for missing references when a fresh independent frame is ready.
            boolean skip = false;
            for (Slot later : slots) {
                // A JIT/scheduler pause in the middle of a large access unit is
                // not a missing frame. Keep the full budget for partial frames.
                long deadline = later == s ? 20_000_000L : waitNs;
                if (later.used && (now - later.start >= deadline ||
                        (later.flags == KEY && later.received == later.count))) skip = true;
            }
            if (!skip) return;
            if (s != null) s.used = false;
            next++;
            lose();
        }
    }

    private static final class Slot {
        boolean used;
        long pts, start;
        int id, size, count, flags, received;
        byte[] data = new byte[0], repair = new byte[0];
        final boolean[] present = new boolean[MAX_PARTS];
        final boolean[] parity = new boolean[(MAX_PARTS + GROUP - 1) / GROUP];

        void begin(int id, int size, int count, long pts, int flags, long now) {
            used = true;
            this.id = id;
            this.size = size;
            this.count = count;
            this.pts = pts;
            this.flags = flags;
            start = now;
            received = 0;
            if (data.length < size) data = new byte[Math.min(MAX_FRAME, Math.max(65536, size + size / 2))];
            Arrays.fill(present, 0, count, false);
            Arrays.fill(parity, 0, (count + GROUP - 1) / GROUP, false);
        }

        boolean add(ByteBuffer p, int index, boolean fec) {
            int group = index / GROUP, offset = group * CHUNK;
            if (fec) {
                if (parity[group]) return false;
                if (repair.length == 0) repair = new byte[parity.length * CHUNK];
                p.get(repair, offset, CHUNK);
                parity[group] = true;
            } else {
                if (present[index]) return false;
                p.get(data, index * CHUNK, p.remaining());
                present[index] = true;
                received++;
            }
            if (!parity[group]) return false;
            int first = group * GROUP, end = Math.min(count, first + GROUP), missing = -1;
            for (int i = first; i < end; i++) {
                if (present[i]) continue;
                if (missing != -1) return false;
                missing = i;
            }
            if (missing == -1) return false;
            int dest = missing * CHUNK, n = Math.min(CHUNK, size - dest);
            System.arraycopy(repair, offset, data, dest, n);
            for (int i = first; i < end; i++) {
                if (i == missing) continue;
                int src = i * CHUNK, bytes = Math.min(n, size - src);
                for (int j = 0; j < bytes; j++) data[dest + j] ^= data[src + j];
            }
            present[missing] = true;
            received++;
            return true;
        }
    }
}
