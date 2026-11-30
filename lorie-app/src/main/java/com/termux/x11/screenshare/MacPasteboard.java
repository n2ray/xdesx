package com.termux.x11.screenshare;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.nio.BufferUnderflowException;
import java.nio.ByteBuffer;
import java.nio.charset.CharacterCodingException;
import java.nio.charset.StandardCharsets;
import java.util.zip.DataFormatException;
import java.util.zip.Deflater;
import java.util.zip.Inflater;

/** Text flavor of the macOS sharing agent's compressed pasteboard archive. */
final class MacPasteboard {
    private static final byte[] UTF8 = "public.utf8-plain-text".getBytes(StandardCharsets.US_ASCII);
    private static final int MAX_ARCHIVE = 4 << 20;

    static byte[] encode(String text) {
        byte[] value = text.getBytes(StandardCharsets.UTF_8);
        ByteBuffer archive = ByteBuffer.allocate(20 + UTF8.length + value.length);
        archive.putInt(1).putInt(UTF8.length).put(UTF8).putInt(0).putInt(0).putInt(value.length).put(value);
        Deflater codec = new Deflater();
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        try {
            codec.setInput(archive.array());
            byte[] buf = new byte[8192];
            int n;
            do {
                n = codec.deflate(buf, 0, buf.length, Deflater.SYNC_FLUSH);
                out.write(buf, 0, n);
            } while (n == buf.length);
        } finally { codec.end(); }
        return ByteBuffer.allocate(16 + out.size()).putInt(0x1f000000).putInt(0)
                .putInt(archive.capacity()).putInt(out.size()).put(out.toByteArray()).array();
    }

    static String receive(ByteBuffer first, ControlReader records) throws IOException {
        if (first.remaining() < 16) throw new IOException("Short pasteboard header");
        int plain = first.getInt(8);
        long size = Integer.toUnsignedLong(first.getInt(12));
        byte[] compressed = first.get(2) == 0 && plain > 0 && plain <= MAX_ARCHIVE && size <= MAX_ARCHIVE
                ? new byte[(int)size] : null;
        first.position(16);
        ByteBuffer part = first;
        long offset = 0;
        while (offset < size) {
            if (!part.hasRemaining()) part = records.next();
            int count = (int)Math.min(size - offset, part.remaining());
            if (compressed != null) part.get(compressed, (int)offset, count);
            else part.position(part.position() + count);
            offset += count;
        }
        if (compressed == null) return null;
        Inflater codec = new Inflater();
        try {
            codec.setInput(compressed);
            byte[] out = new byte[plain + 1];
            int used = 0;
            while (used < out.length) {
                int n = codec.inflate(out, used, out.length - used);
                if (n == 0) break;
                used += n;
            }
            if (used != plain) return null;
            return text(ByteBuffer.wrap(out, 0, plain));
        } catch (DataFormatException | BufferUnderflowException | CharacterCodingException ignored) {
            return null;
        } finally { codec.end(); }
    }

    private static ByteBuffer field(ByteBuffer b) {
        int length = b.getInt();
        if (length < 0 || length > b.remaining()) throw new BufferUnderflowException();
        ByteBuffer data = b.slice();
        data.limit(length);
        b.position(b.position() + length);
        return data;
    }

    private static String text(ByteBuffer b) throws CharacterCodingException {
        int count = b.getInt();
        if (count < 0 || count > 4096) return null;
        String fallback = null;
        for (int i = 0; i < count; i++) {
            ByteBuffer type = field(b);
            b.getInt();
            int aliases = b.getInt();
            if (aliases < 0 || aliases > 1024) return null;
            for (int j = 0; j < aliases; j++) { field(b); field(b); }
            ByteBuffer value = field(b);
            if (type.equals(ByteBuffer.wrap(UTF8)))
                return StandardCharsets.UTF_8.newDecoder().decode(value).toString();
            if (type.equals(StandardCharsets.US_ASCII.encode("public.utf16-plain-text")))
                fallback = StandardCharsets.UTF_16.newDecoder().decode(value).toString();
        }
        return fallback;
    }
}
