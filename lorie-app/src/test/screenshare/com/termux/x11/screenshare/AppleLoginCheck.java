package com.termux.x11.screenshare;

import java.io.IOException;
import java.nio.ByteBuffer;

/** Only the Mac's short refusal may cost the kept password its turn; a damaged packet may not. */
public final class AppleLoginCheck {
    private static boolean refused(byte[] packet) {
        try { AppleLogin.section(packet); }
        catch (AppleLogin.Refused e) { return true; }
        catch (IOException e) { return false; }
        throw new AssertionError("accepted");
    }
    public static void main(String[] args) throws Exception {
        if (!refused(new byte[0]) || !refused(new byte[4])) throw new AssertionError("refusal missed");
        byte[] wrong = ByteBuffer.allocate(12).putInt(0).putShort((short) 9).putInt(2).array();
        if (refused(wrong)) throw new AssertionError("a damaged packet is not a refusal");
        byte[] good = ByteBuffer.allocate(12).putInt(0).putShort((short) 6).putInt(2).put((byte) 7).put((byte) 8).array();
        ByteBuffer inner = AppleLogin.section(good);
        if (inner.remaining() != 2 || inner.get() != 7) throw new AssertionError("section");
    }
}
