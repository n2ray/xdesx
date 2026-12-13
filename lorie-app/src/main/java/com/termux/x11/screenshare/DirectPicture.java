package com.termux.x11.screenshare;

import java.util.Arrays;

/** AvcReceiver prepends one Annex B parameter set sequence to each independent picture. */
final class DirectPicture {
    static byte[] config(byte[] bytes, int size, boolean hevc) {
        if (size > bytes.length || size < 10) return null;
        int at = 0;
        for (int type : hevc ? new int[]{32,33,34} : new int[]{7,8}) {
            if (!start(bytes, at, size) || type(bytes[at+4], hevc) != type) return null;
            at += 5;
            while (at < size && !start(bytes, at, size)) at++;
        }
        if (!start(bytes, at, size) || at > 65536) return null;
        int slice = type(bytes[at+4], hevc);
        if (!hevc) {
            // AVC may include SEI or an access unit delimiter before its IDR.
            int next = at;
            while (slice == 6 || slice == 9) {
                next += 5;
                while (next < size && !start(bytes, next, size)) next++;
                if (next == size) return null;
                slice = type(bytes[next+4], false);
            }
        }
        if (hevc ? slice < 16 || slice > 21 : slice != 5) return null;
        return Arrays.copyOf(bytes, at);
    }

    private static int type(byte b, boolean hevc) { return hevc ? (b >> 1) & 63 : b & 31; }
    private static boolean start(byte[] b, int i, int n) {
        return i <= n-5 && b[i] == 0 && b[i+1] == 0 && b[i+2] == 0 && b[i+3] == 1;
    }
}
