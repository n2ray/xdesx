// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11.screenshare;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/**
 * The exact Annex B access units AvcReceiver hands the decoder (xdesx's Sink: whole units, parameter sets before an
 * IDR), for H.264 and for HEVC, and a missing fragment dropping the unit. After android-lite's FrameAssemblyCheck
 * (n2ray/xdesk-mac-screen-sharing de55ac3).
 */
public final class FrameAssemblyCheck {
    public static void main(String[] args) throws Exception {
        avc();
        hevc();
        brokenAvc();
        decoderDrop();
        adjacentGaps();
        refreshOnQuietStream();
        relayRefresh();
    }

    private static void relayRefresh() throws Exception {
        AvcReceiver r = new AvcReceiver(new byte[46], new MediaClock());
        r.haveSsrc = true;
        r.frames = 1;
        r.feedback = ignored -> {};
        r.requestRelayRefresh();
        long t = System.nanoTime();
        r.refreshIfIdle(t);
        for (int i = 1; i < 7; i++) {
            r.requestRelayRefresh();
            r.refreshIfIdle(t + i * 100_000_000L);
        }
        if (r.firs != 1) throw new AssertionError("downstream FIR burst");
        r.refreshIfIdle(t + 700_000_000L);
        if (r.firs != 2) throw new AssertionError("lost last quiet refresh");
        r.requestRelayRefresh();
        r.wantKeyframe = true;
        r.refreshIfIdle(t + 951_000_000L);
        if (r.firs != 3) throw new AssertionError("real loss incorrectly throttled");
    }

    private static void refreshOnQuietStream() throws Exception {
        AvcReceiver r = new AvcReceiver(new byte[46], new MediaClock());
        List<Integer> asks = new ArrayList<>();
        r.feedback = asks::add;
        r.haveSsrc = true;
        r.frames = 1;
        r.requestRefresh();
        long t = System.nanoTime();
        r.refreshIfIdle(t);
        r.refreshIfIdle(t + 300_000_000L);
        if (asks.size() != 1 || r.wantKeyframe) throw new AssertionError("refresh loop or dropped references");
        r.requestRefresh();
        r.refreshIfIdle(t + 240_000_000L);
        if (asks.size() != 1) throw new AssertionError("FIR throttle");
        r.refreshIfIdle(t + 250_000_000L);
        if (asks.size() != 2) throw new AssertionError("lost deferred FIR");
        r.suspended = true;
        r.requestRefresh();
        r.refreshIfIdle(System.nanoTime() + 300_000_000L);
        if (asks.size() != 2) throw new AssertionError("suspended stream");

        AvcReceiver active = new AvcReceiver(new byte[46], new MediaClock());
        active.haveSsrc = true;
        active.frames = 1;
        active.feedback = ignored -> active.requestRefresh();
        active.requestRefresh();
        long first = System.nanoTime();
        active.refreshIfIdle(first);
        active.refreshIfIdle(first + 251_000_000L);
        if (active.firs != 2) throw new AssertionError("refresh during feedback was lost");
    }

    private static void avc() throws Exception {
        AvcReceiver receiver = new AvcReceiver(new byte[46], new MediaClock());
        receiver.hevc = new HevcPicture();
        receiver.parts.put(99L, new byte[]{32,1,1});
        receiver.restart(new byte[46], null, false);
        if (receiver.hevc != null || !receiver.parts.isEmpty() || !receiver.wantKeyframe)
            throw new AssertionError("HEVC state leaked across AVC restart");
        byte[][] expected = {
            {0,0,0,1,103,11,0,0,0,1,104,22,0,0,0,1,101,7,8,9},
            {0,0,0,1,65,4}
        };
        List<byte[]> out = new ArrayList<>();
        AvcReceiver.Sink sink = (data, size, ns, flags, due) -> out.add(Arrays.copyOf(data, size));
        receiver.parts.put(2L, new byte[]{124,69,9});
        receiver.parts.put(0L, new byte[]{24,0,2,103,11,0,2,104,22});
        receiver.parts.put(1L, new byte[]{124,(byte)133,7,8});
        receiver.flush(sink);
        receiver.parts.put(3L, new byte[]{65,4});
        receiver.flush(sink);
        receiver.parts.put(4L, new byte[]{124,(byte)129,1});
        receiver.parts.put(6L, new byte[]{124,65,3});
        receiver.flush(sink);
        if (out.size() != 2 || receiver.lost != 1) throw new AssertionError("H.264 missing-fragment handling");
        for (int i = 0; i < 2; i++)
            if (!Arrays.equals(expected[i], out.get(i))) throw new AssertionError("H.264 Annex B " + i);
    }

    private static void brokenAvc() throws Exception {
        AvcReceiver r = new AvcReceiver(new byte[46], new MediaClock());
        List<Integer> flags = new ArrayList<>();
        AvcReceiver.Sink sink = (data, size, ns, f, due) -> flags.add(f);
        // An IDR without the parameter sets cannot start a decoder.
        r.wantKeyframe = true;
        r.parts.put(0L, new byte[]{101,1});
        r.flush(sink);
        if (!r.wantKeyframe || r.idrs != 0) throw new AssertionError("IDR without SPS/PPS");
        r.sps = new byte[]{103,11};
        r.pps = new byte[]{104,22};
        r.parts.put(1L, new byte[]{124,(byte)133,1});
        r.parts.put(2L, new byte[]{(byte)128,0,0,0,0,0,0,0,97,118,99,49});
        r.parts.put(3L, new byte[]{124,69,2});
        r.flush(sink);
        if (!flags.equals(Arrays.asList(1)) || r.meta!=1) throw new AssertionError("AVC metadata between fragments");
        for (byte[] broken : new byte[][] {
                {124,(byte)133,1},  // first fragment, no end before timestamp changes
                {124,69,2},        // last fragment, no start
                {24,0,2,101,1,0,4,65} // aggregation cut inside the second unit
        }) {
            r.parts.put(1L, new byte[]{101,1});
            r.flush(sink);
            if (r.wantKeyframe) throw new AssertionError("valid IDR");
            flags.clear();
            r.parts.put(2L, new byte[]{101,2});
            r.parts.put(3L, broken);
            r.flush(sink);
            r.parts.put(4L, new byte[]{65,3});
            r.flush(sink);
            if (!r.wantKeyframe || !flags.isEmpty()) throw new AssertionError("partial AVC picture");
        }
    }

    private static void adjacentGaps() throws Exception {
        byte[] key = new byte[46];
        AvcReceiver r = new AvcReceiver(key, new MediaClock());
        AvcReceiver.Sink sink = (data, size, ns, f, due) -> { };
        // 11 is 10 ms late relative to 12, 13 only 5 ms late relative to 14.
        // Neither gap exceeded the 12 ms window even though the entire burst did.
        for (int[] event : new int[][]{{10,0},{12,1},{14,10},{11,11},{15,14},{13,15}}) {
            byte[] p = SrtpCheck.protect(key, 123, event[0], new byte[]{65,1}, false);
            r.packet(p, p.length, event[1]*1000000L, sink);
        }
        if (r.gaps!=0 || r.accepted!=6 || r.wantKeyframe) throw new AssertionError("false loss after reorder");
        for (int[] event : new int[][]{{17,16},{18,29}}) {
            byte[] p = SrtpCheck.protect(key, 123, event[0], new byte[]{65,1}, false);
            r.packet(p, p.length, event[1]*1000000L, sink);
        }
        if (r.gaps!=1 || !r.wantKeyframe) throw new AssertionError("real loss not detected");
    }

    private static void decoderDrop() throws Exception {
        AvcReceiver r = new AvcReceiver(new byte[46], new MediaClock());
        r.hevc = new HevcPicture();
        List<Integer> flags = new ArrayList<>();
        AvcReceiver.Sink sink = (data, size, ns, f, due) -> {
            flags.add(f);
            if (flags.size()==2) r.decoderDropped();
        };
        r.parts.put(0L, new byte[]{96,1,0,3,64,1,9,0,5,66,1,1,1,8,0,3,68,1,7});
        r.parts.put(1L, new byte[]{40,1,7});
        r.flush(sink);
        for (long i=2;i<=3;i++) {
            r.parts.put(i, new byte[]{2,1,0,3});
            r.flush(sink);
        }
        if (!r.wantKeyframe || r.decoderDrops!=1) throw new AssertionError("decoder drop unreported");
        r.parts.put(4L, new byte[]{40,1,8});
        r.flush(sink);
        if (r.wantKeyframe || !flags.equals(Arrays.asList(1,0,1)))
            throw new AssertionError("dependent picture after decoder drop");
    }

    private static void hevc() throws Exception {
        AvcReceiver receiver = new AvcReceiver(new byte[46], new MediaClock());
        receiver.hevc = new HevcPicture();
        List<byte[]> out = new ArrayList<>();
        List<Integer> flags = new ArrayList<>();
        AvcReceiver.Sink sink = (data, size, ns, f, due) -> {
            if (data != receiver.hevc.bytes()) throw new AssertionError("HEVC copied before submission");
            out.add(Arrays.copyOf(data, size));
            flags.add(f);
        };
        // A P slice before any keyframe: not sent (the decoder starts at an IDR)
        receiver.wantKeyframe = true;
        receiver.parts.put(0L, new byte[]{2,1,0,3});
        receiver.flush(sink);
        // AP (VPS, SPS, PPS) and a fragmented IDR, packets out of order
        receiver.parts.put(3L, new byte[]{98,1,84,7,6});
        receiver.parts.put(1L, new byte[]{96,1,0,3,64,1,9,0,5,66,1,1,1,8,0,3,68,1,7});
        receiver.parts.put(2L, new byte[]{98,1,(byte)148,9,8});
        receiver.flush(sink);
        receiver.parts.put(4L, new byte[]{2,1,0,3});
        receiver.flush(sink);
        // A fragment lost: the unit goes, a keyframe is wanted
        receiver.parts.put(5L, new byte[]{98,1,(byte)129,1});
        receiver.parts.put(7L, new byte[]{98,1,65,3});
        receiver.flush(sink);
        byte[] idr = {0,0,0,1,64,1,9,0,0,0,1,66,1,1,1,8,0,0,0,1,68,1,7,0,0,0,1,40,1,9,8,7,6};
        if (out.size() != 2) throw new AssertionError("HEVC units sent: " + out.size());
        if (!Arrays.equals(idr, out.get(0)) || flags.get(0) != 1) throw new AssertionError("HEVC IDR with VPS/SPS/PPS");
        if (!Arrays.equals(new byte[]{0,0,0,1,2,1,0,3}, out.get(1)) || flags.get(1) != 0) throw new AssertionError("HEVC P slice");
        if (receiver.lost != 1 || !receiver.wantKeyframe) throw new AssertionError("HEVC missing-fragment handling");
    }
}
