// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11.screenshare;

import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.zip.Inflater;
import org.json.JSONArray;
import org.json.JSONObject;

/**
 * The media offer the generated resources produce, field by field: what the Mac reads out of the 0x1c configuration
 * and builds its answer from.
 *
 * <p>This is the check beta.43 would have failed. Its offer was trimmed by inference - one format record per codec
 * bank instead of two or four, no encoder feature list, one transport mode instead of ten, and the negotiator's name
 * changed - and the Mac accepted the connection and sent no media at all: not one packet on either UDP port. Every
 * number here comes from a session the M4 carried a picture in (docs/mac-share-provenance.md).
 */
public final class MediaOfferCheck {
    static void expect(boolean ok, String what) {
        if (!ok) throw new AssertionError(what);
    }

    static void expectEquals(long got, long want, String what) {
        if (got != want) throw new AssertionError(what + ": got " + got + ", want " + want);
    }

    static void expectEquals(String got, String want, String what) {
        if (!got.equals(want)) throw new AssertionError(what + ": got \"" + got + "\", want \"" + want + "\"");
    }

    /** The asset the app reads, off the class path (run.sh puts assets/ there). */
    static byte[] asset(String name) throws Exception {
        try (InputStream in = MediaOfferCheck.class.getResourceAsStream("/screenshare/" + name)) {
            if (in == null) throw new AssertionError("no asset screenshare/" + name + " on the class path");
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            byte[] buffer = new byte[4096];
            for (int n; (n = in.read(buffer)) > 0; ) out.write(buffer, 0, n);
            return out.toByteArray();
        }
    }

    /**
     * The media blob of one offer: the one data object of the plist whose octets are a zlib stream. Our own writer
     * puts two data objects in it (the endpoint info and the blob); only the blob starts with 0x78.
     */
    static byte[] blob(byte[] plist) throws Exception {
        for (int at = 0; at + 6 < plist.length; at++) {
            if (plist[at] != 0x4f || plist[at + 1] != 0x12) continue;
            int length = ((plist[at + 2] & 255) << 24) | ((plist[at + 3] & 255) << 16)
                    | ((plist[at + 4] & 255) << 8) | (plist[at + 5] & 255);
            if (length < 2 || at + 6 + length > plist.length || plist[at + 6] != 0x78) continue;
            Inflater inflater = new Inflater();
            inflater.setInput(plist, at + 6, length);
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            byte[] buffer = new byte[4096];
            while (!inflater.finished()) {
                int n = inflater.inflate(buffer);
                if (n == 0) break;
                out.write(buffer, 0, n);
            }
            inflater.end();
            return out.toByteArray();
        }
        throw new AssertionError("the offer carries no media blob");
    }

    /** A protobuf message as field number to its values, in the order they were written. */
    static Map<Integer, List<Object>> read(byte[] message) {
        Map<Integer, List<Object>> fields = new LinkedHashMap<>();
        int at = 0;
        while (at < message.length) {
            long key = 0;
            int shift = 0;
            while (at < message.length) {
                int b = message[at++] & 255;
                key |= (long)(b & 127) << shift;
                shift += 7;
                if ((b & 128) == 0) break;
            }
            int field = (int)(key >>> 3), wire = (int)(key & 7);
            if (wire == 2) {
                long length = 0;
                shift = 0;
                while (at < message.length) {
                    int b = message[at++] & 255;
                    length |= (long)(b & 127) << shift;
                    shift += 7;
                    if ((b & 128) == 0) break;
                }
                fields.computeIfAbsent(field, f -> new ArrayList<>())
                        .add(java.util.Arrays.copyOfRange(message, at, at + (int)length));
                at += (int)length;
            } else if (wire == 0) {
                long value = 0;
                shift = 0;
                while (at < message.length) {
                    int b = message[at++] & 255;
                    value |= (long)(b & 127) << shift;
                    shift += 7;
                    if ((b & 128) == 0) break;
                }
                fields.computeIfAbsent(field, f -> new ArrayList<>()).add(value);
            } else {
                throw new AssertionError("wire type " + wire + " at " + at);
            }
        }
        return fields;
    }

    static long number(Map<Integer, List<Object>> fields, int field) {
        List<Object> values = fields.get(field);
        expect(values != null && values.size() == 1 && values.get(0) instanceof Long, "field " + field + " is not one number");
        return (Long)values.get(0);
    }

    static List<Object> repeated(Map<Integer, List<Object>> fields, int field) {
        List<Object> values = fields.get(field);
        expect(values != null, "field " + field + " is missing");
        return values;
    }

    static byte[] bytes(Map<Integer, List<Object>> fields, int field) {
        List<Object> values = repeated(fields, field);
        expect(values.size() == 1 && values.get(0) instanceof byte[], "field " + field + " is not one byte string");
        return (byte[])values.get(0);
    }

    static String string(Map<Integer, List<Object>> fields, int field) {
        return new String(bytes(fields, field), StandardCharsets.US_ASCII);
    }

    /** One tier: (flag, maximum bit rate, minimum bit rate), the fields it declares in order. */
    static long[] tier(Map<Integer, List<Object>> fields, int at) {
        Map<Integer, List<Object>> tier = read((byte[])repeated(fields, 9).get(at));
        long[] values = new long[tier.size()];
        for (int i = 0; i < values.length; i++) values[i] = number(tier, i + 1);
        expectEquals(tier.size(), values.length, "a tier's field count");
        return values;
    }

    /**
     * The ten transport modes, as the generator's profile lists them - and the two facts that make them usable: there
     * are ten of them (a Mac offered one mode sent no media at all), and the 60 Mbit/s wired-screen mode it encodes at
     * is among them.
     */
    static void expectTiers(Map<Integer, List<Object>> fields, JSONArray tiers, String direction) throws Exception {
        expectEquals(tiers.length(), 10, "the " + direction + " transport modes in the profile");
        expectEquals(repeated(fields, 9).size(), 10, "the " + direction + " transport modes the offer declares");
        boolean wiredScreen = false;
        for (int i = 0; i < tiers.length(); i++) {
            JSONArray values = tiers.getJSONArray(i);
            long[] tier = tier(fields, i);
            expectEquals(tier.length, values.length(), "tier " + i + "'s fields");
            for (int f = 0; f < tier.length; f++) {
                expectEquals(tier[f], values.getLong(f), "tier " + i + " field " + (f + 1));
            }
            if (tier.length == 3 && tier[0] == 0 && tier[1] == 60000000 && tier[2] == 262144) wiredScreen = true;
        }
        expect(wiredScreen, "the " + direction + " offer declares no 60 Mbit/s wired-screen mode");
    }

    static void picture(JSONObject profile, boolean hevc) throws Exception {
        MediaOffer offer = new MediaOffer(asset("media-profile.json"));
        offer.hevc = hevc;
        String codec = hevc ? "hevc" : "h264";
        JSONObject bank = profile.getJSONObject("video").getJSONObject(codec);
        byte[] blob = blob(offer.create(true, 0x51ab3c4dL, 1576, 1600));
        Map<Integer, List<Object>> top = read(blob);

        // Field 6 is the negotiator a viewer reports; the M4's sessions carry exactly this name
        expectEquals(string(top, 6), "Viceroy 1.7.0", "the negotiator's name");
        expectEquals(number(top, 14), 2, "field 14");
        expectEquals(number(top, 16), 0, "field 16");

        Map<Integer, List<Object>> video = read(bytes(top, 5));
        expectEquals(number(video, 1), 0x51ab3c4dL, "the viewer's SSRC");
        expectEquals(number(video, 2), 0, "the video description's field 2");
        expectEquals(number(video, 4), 1576, "the width the Mac has to encode");
        expectEquals(number(video, 5), 1600, "the height the Mac has to encode");
        expectEquals(number(video, 6), profile.getJSONObject("video").getInt("tiles"), "the tile count");
        expectEquals(number(video, 7), 1, "the video description's field 7");
        expectEquals(number(video, 8), bank.getInt("field8"), "the video description's field 8");
        expectEquals(number(video, 9), 1, "the video description's field 9");
        expectEquals(number(video, 12), 1, "the video description's field 12");

        // The codec bank: the payload type, one format record per entry of the profile's list, the encoder's feature
        // list, and the image description (1: an avcC with the access units, 14: the HEVC parameter sets in band)
        Map<Integer, List<Object>> codecBank = read(bytes(video, 3));
        expectEquals(number(codecBank, 1), hevc ? 100 : 123, "the payload type the Mac must encode with");
        expectEquals(bank.getInt("payload"), hevc ? 100 : 123, "the payload type in the profile");
        List<Object> records = repeated(codecBank, 2);
        expectEquals(records.size(), hevc ? 2 : 4, "the format records the " + codec + " bank declares");
        JSONArray formats = bank.getJSONArray("formats");
        expectEquals(formats.length(), records.size(), "the format records in the profile");
        for (int i = 0; i < records.size(); i++) {
            Map<Integer, List<Object>> record = read((byte[])records.get(i));
            int format = formats.getInt(i);
            expect(format == 1 || format == 2, "format record " + i + " names neither 4:2:0 nor its 4:4:4 sibling");
            expectEquals(number(record, 1), 1, "format record " + i + " field 1");
            expectEquals(number(record, 2), format, "format record " + i + " field 2");
            expectEquals(number(record, 3), 50115, "format record " + i + " field 3");
            expectEquals(number(record, 4), 0, "format record " + i + " field 4");
        }
        expect(bank.getString("features").length() > 0, "the profile's encoder feature list is empty");
        expectEquals(string(codecBank, 3), bank.getString("features"), "the encoder's feature list");
        expectEquals(number(codecBank, 4), hevc ? 14 : 1, "the image description");
        expectEquals(bank.getInt("description"), number(codecBank, 4), "the image description in the profile");
        expectTiers(top, profile.getJSONObject("tiers").getJSONArray("video"), "video");
    }

    static void sound(JSONObject profile) throws Exception {
        MediaOffer offer = new MediaOffer(asset("media-profile.json"));
        Map<Integer, List<Object>> top = read(blob(offer.create(false, 0x2468ace0L, 1576, 1600)));
        Map<Integer, List<Object>> audio = read(bytes(top, 3));
        expectEquals(number(audio, 1), 0x2468ace0L, "the sound stream's SSRC");
        expectEquals(number(audio, 4), profile.getJSONObject("audio").getInt("field4"), "the audio description's field 4");
        expectEquals(number(audio, 5), 0, "the audio description's field 5");
        expectEquals(number(audio, 6), 0, "the audio description's field 6");
        expectTiers(top, profile.getJSONObject("tiers").getJSONArray("audio"), "audio");
    }

    public static void main(String[] a) throws Exception {
        JSONObject profile = new JSONObject(new String(asset("media-profile.json"), StandardCharsets.UTF_8));
        expectEquals(profile.getJSONObject("video").getInt("tiles"), 1, "the tile count in the profile");
        expect(profile.getLong("bitrate") == 60000000, "the rate the Mac derives is not in the profile");
        picture(profile, true);
        picture(profile, false);
        sound(profile);
        // The OFFER line is what macshare-check and the owner read; it names the field set above, so it is pinned here
        // too - a trimmed offer that still says tiles=1 and bitrate=60000000 has to be visible in the log it prints.
        MediaOffer offer = new MediaOffer(asset("media-profile.json"));
        offer.hevc = true;
        expectEquals(offer.summary(1576, 1600),
                "hevc payload=100 mode=7 tiles=1 tiers=10 bitrate=60000000 1576x1600 audio=mode 8",
                "the OFFER line");
        System.out.println("the offer carries the field set the M4 negotiated: negotiator, 2 or 4 format records, the"
                + " encoder's feature list, and ten transport modes per direction");
    }
}
