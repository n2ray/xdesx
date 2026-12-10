// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11.screenshare;

import java.io.DataOutputStream;
import java.util.ArrayList;
import java.util.List;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.UUID;
import java.util.zip.DeflaterOutputStream;
import org.json.JSONArray;
import org.json.JSONObject;

/**
 * One 0x1c media stream configuration: the profile asset (tools/screenshare/capabilities.py generates it) encoded as
 * protobuf, deflated, and wrapped in the binary plist the negotiation expects. Everything that differs per connection
 * is assigned here - the SSRC, the call id, the time - and every stream declares the field set the M4 negotiated: one
 * codec bank with its format records and encoder feature list, and the transport modes the Mac may encode for.
 */
final class MediaOffer {
    private final JSONObject profile;
    /** HEVC Main 4:2:0 in its own bank instead of H.264 (ScreenShareSession picks it, with H.264 as the fallback). */
    boolean hevc;

    MediaOffer(byte[] json) throws Exception {
        profile = new JSONObject(new String(json, StandardCharsets.UTF_8));
    }

    private static class Message extends ByteArrayOutputStream {
        void varint(long value) {
            while ((value & ~127L) != 0) {
                write((int)(value & 127) | 128);
                value >>>= 7;
            }
            write((int)value);
        }
        Message number(int field, long value) {
            varint(field << 3);
            varint(value);
            return this;
        }
        Message data(int field, byte[] data) {
            varint(field << 3 | 2);
            varint(data.length);
            write(data, 0, data.length);
            return this;
        }
        Message nested(int field, Message value) {
            return data(field, value.toByteArray());
        }
    }

    /**
     * The picture: one codec bank (payload type, its format records, the encoder's feature list, and the image
     * description 1 for H.264's avcC or 14 for the HEVC parameter sets in band), then the size the Mac has to encode.
     */
    private static Message video(JSONObject video, JSONObject codec, long ssrc, int width, int height) throws Exception {
        Message bank = new Message().number(1, codec.getInt("payload"));
        JSONArray formats = codec.getJSONArray("formats");
        for (int i = 0; i < formats.length(); i++) {
            bank.nested(2, new Message().number(1, 1).number(2, formats.getInt(i))
                    .number(3, codec.getInt("formatField3")).number(4, 0));
        }
        bank.data(3, codec.getString("features").getBytes(StandardCharsets.US_ASCII))
                .number(4, codec.getInt("description"));
        return new Message().number(1, ssrc).number(2, 0).nested(3, bank)
                .number(4, width).number(5, height).number(6, video.getInt("tiles"))
                .number(7, 1).number(8, codec.getInt("field8")).number(9, 1).number(12, 1);
    }

    /** Field 9: the transport modes the Mac may encode for, each (flag, maximum bit rate, minimum bit rate). */
    private static void tiers(Message offer, JSONArray tiers) throws Exception {
        for (int i = 0; i < tiers.length(); i++) {
            JSONArray values = tiers.getJSONArray(i);
            Message tier = new Message();
            for (int field = 0; field < values.length(); field++) tier.number(field + 1, values.getLong(field));
            offer.nested(9, tier);
        }
    }

    byte[] create(boolean picture, long ssrc, int width, int height) throws Exception {
        Message description;
        int mode;
        if (picture) {
            JSONObject video = profile.getJSONObject("video");
            JSONObject codec = video.getJSONObject(hevc ? "hevc" : "h264");
            mode = codec.getInt("mode");
            description = video(video, codec, ssrc, width, height);
        } else {
            JSONObject audio = profile.getJSONObject("audio");
            mode = audio.getInt("mode");
            description = new Message().number(1, ssrc).number(2, 0).number(3, 0)
                    .number(4, audio.getInt("field4")).number(5, 0).number(6, 0);
        }
        Message offer = new Message().number(1, 1).number(2, 1).nested(picture ? 5 : 3, description)
                .data(6, profile.getString("negotiator").getBytes(StandardCharsets.UTF_8))
                .number(8, 0);
        tiers(offer, profile.getJSONObject("tiers").getJSONArray(picture ? "video" : "audio"));
        offer.number(13, System.currentTimeMillis()*1000000L).number(14, 2).number(16, 0);
        ByteArrayOutputStream compressed = new ByteArrayOutputStream();
        try (DeflaterOutputStream z = new DeflaterOutputStream(compressed)) { offer.writeTo(z); }
        Message endpoint = new Message().number(1, 0).number(2, 1)
                .data(3, "Android-arm64".getBytes(StandardCharsets.US_ASCII))
                .data(4, "1.0.0".getBytes(StandardCharsets.US_ASCII)).data(5, new byte[]{48});
        OfferDictionary dict = new OfferDictionary();
        dict.number("avcMediaStreamNegotiatorMode", mode);
        dict.text("avcMediaStreamOptionCallID", UUID.randomUUID().toString().toUpperCase(java.util.Locale.ROOT));
        dict.bytes("avcMediaStreamOptionRemoteEndpointInfo", endpoint.toByteArray());
        dict.bytes("avcMediaStreamNegotiatorMediaBlob", compressed.toByteArray());
        return dict.serialize();
    }

    /** What this offer declares, for the one log line per media configuration: the check script asserts on it. */
    String summary(int width, int height) throws Exception {
        JSONObject video = profile.getJSONObject("video");
        JSONObject codec = video.getJSONObject(hevc ? "hevc" : "h264");
        return (hevc ? "hevc" : "h264") + " payload=" + codec.getInt("payload")
                + " mode=" + codec.getInt("mode") + " tiles=" + video.getInt("tiles")
                + " tiers=" + profile.getJSONObject("tiers").getJSONArray("video").length()
                + " bitrate=" + profile.getLong("bitrate") + " " + width + "x" + height
                + " audio=mode " + profile.getJSONObject("audio").getInt("mode");
    }

    /** Binary plist with one root dictionary and ASCII, data or integer values. */
    private static final class OfferDictionary {
        final List<byte[]> objects = new ArrayList<>();
        private static byte[] scalar(int kind, byte[] value) throws IOException {
            ByteArrayOutputStream body = new ByteArrayOutputStream();
            DataOutputStream out = new DataOutputStream(body);
            out.writeByte(kind | Math.min(value.length, 15));
            if (value.length >= 15) {
                out.writeByte(0x12);
                out.writeInt(value.length);
            }
            out.write(value);
            return body.toByteArray();
        }
        void entry(String key, byte[] value) throws IOException {
            objects.add(scalar(0x50, key.getBytes(StandardCharsets.US_ASCII)));
            objects.add(value);
        }
        void number(String key, int value) throws IOException { entry(key, new byte[]{0x10, (byte)value}); }
        void bytes(String key, byte[] value) throws IOException { entry(key, scalar(0x40, value)); }
        void text(String key, String value) throws IOException {
            entry(key, scalar(0x50, value.getBytes(StandardCharsets.US_ASCII)));
        }
        byte[] serialize() throws IOException {
            ByteArrayOutputStream buffer = new ByteArrayOutputStream();
            DataOutputStream out = new DataOutputStream(buffer);
            out.writeBytes("bplist00");
            int[] offsets = new int[objects.size()+1];
            offsets[0] = buffer.size();
            out.writeByte(0xd0 | objects.size()/2);
            for (int ref = 1; ref <= objects.size(); ref += 2) out.writeByte(ref);
            for (int ref = 2; ref <= objects.size(); ref += 2) out.writeByte(ref);
            for (int i=0; i<objects.size(); i++) {
                offsets[i+1] = buffer.size();
                out.write(objects.get(i));
            }
            int table = buffer.size();
            for (int offset : offsets) out.writeInt(offset);
            out.write(new byte[6]);
            out.writeByte(4);
            out.writeByte(1);
            out.writeLong(offsets.length);
            out.writeLong(0);
            out.writeLong(table);
            return buffer.toByteArray();
        }
    }
}
