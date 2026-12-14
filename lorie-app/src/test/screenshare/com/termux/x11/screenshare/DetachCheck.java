// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11.screenshare;

/**
 * The numbers a DETACH line reports: what each stream got, what SRTP refused of it, and the sentence that says why no
 * picture came. A session the Mac connects to and never feeds is the case this exists for - the owner reads one line
 * instead of a build round - so the counters have to be right when nothing arrives, when everything is refused, and
 * when a new media configuration starts them over.
 */
public final class DetachCheck {
    static void expect(boolean ok, String what) {
        if (!ok) throw new AssertionError(what);
    }

    static void expect(String report, String part) {
        if (!report.contains(part)) throw new AssertionError("the report \"" + report + "\" does not say \"" + part + "\"");
    }

    public static void main(String[] a) throws Exception {
        byte[] key = new byte[46];
        for (int i = 0; i < 46; i++) key[i] = (byte)(i * 13 + 5);
        byte[] payload = new byte[100];
        AvcReceiver.Sink sink = (data, size, ns, flags, due) -> { };

        // Nothing arrived at all: as in beta.43
        AvcReceiver silent = new AvcReceiver(key, new MediaClock());
        expect(silent.received(), "rtp=0");
        expect(silent.received(), "connection gaps=0 reordered=0 queue_drops=0 decoder_drops=0");
        silent.decoderDropped();
        expect(silent.received(), "decoder_drops=1");
        expect(silent.received(), "bytes=0");
        expect(silent.received(), "first=-");
        expect(silent.received(), "frames=0");
        expect(silent.noPicture(), "no video RTP arrived");

        // One packet under another key: it arrived, it did not authenticate
        AvcReceiver refused = new AvcReceiver(key, new MediaClock());
        byte[] packet = SrtpCheck.protect(new byte[46], 0x1234, 7, payload, false);
        refused.packet(packet, packet.length, System.nanoTime(), sink);
        expect(refused.received(), "rtp=1");
        expect(refused.received(), "ok=0");
        expect(refused.received(), "rejected=1");
        expect(refused.received(), "bytes=" + (12 + payload.length + 10));
        expect(!refused.received().contains("first=-"), "no first-packet time: " + refused.received());
        expect(refused.noPicture(), "failed SRTP authentication");

        // The same packet under the key the stream has: it authenticates, and one media configuration later the
        // counters start over
        AvcReceiver opened = new AvcReceiver(key, new MediaClock());
        byte[] mine = SrtpCheck.protect(key, 0x1234, 7, payload, false);
        opened.packet(mine, mine.length, System.nanoTime(), sink);
        expect(opened.received(), "rtp=1");
        expect(opened.received(), "ok=1");
        expect(opened.received(), "rejected=0");
        expect(opened.received(), "frames=0");   // one packet is not a picture
        opened.restart(key, null, false);
        expect(opened.received(), "rtp=0");
        expect(opened.received(), "ok=0");
        expect(opened.received(), "first=-");

        // The sound's line has the same shape
        AudioReceiver sound = new AudioReceiver(null, null, null, new MediaClock(), () -> { });
        expect(sound.received().startsWith("rtp=0 rejected=0 bytes=0 first=-"), sound.received());
    }
}
