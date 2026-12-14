// SPDX-License-Identifier: GPL-3.0-only
// Adapted 2026-12-14 from moonlight-android MediaCodecHelper.java.
// Only apply vendor options to the matching component. Video retries without
// them before switching decoders or dropping the standard low-latency keys.
package io.github.n2ray.xdesk.receiver;

import android.media.MediaFormat;
import java.util.Locale;

final class MoonlightCodec {
    private MoonlightCodec() {}

    static boolean projector(String name) {
        return "OMX.MS.AVC.Decoder".equalsIgnoreCase(name);
    }

    static void configure(MediaFormat format, String component) {
        if (projector(component)) {
            // Reserve headroom for bursts without changing the stream frame rate.
            // Video retries at the ordinary 60 Hz operating point on configure failure.
            if (android.os.Build.VERSION.SDK_INT >= 23)
                format.setInteger(MediaFormat.KEY_OPERATING_RATE, 120);
            return;
        }
        if (android.os.Build.VERSION.SDK_INT < 26) return;
        String name = component.toLowerCase(Locale.ROOT);
        if (name.startsWith("omx.qcom.") || name.startsWith("c2.qti.")) {
            format.setInteger("vendor.qti-ext-dec-picture-order.enable", 1);
            format.setInteger("vendor.qti-ext-dec-low-latency.enable", 1);
        } else if (name.startsWith("omx.hisi.") || name.startsWith("c2.hisi.")) {
            format.setInteger("vendor.hisi-ext-low-latency-video-dec.video-scene-for-low-latency-req", 1);
            format.setInteger("vendor.hisi-ext-low-latency-video-dec.video-scene-for-low-latency-rdy", -1);
        } else if (name.startsWith("omx.exynos.") || name.startsWith("c2.exynos.")) {
            format.setInteger("vendor.rtc-ext-dec-low-latency.enable", 1);
        } else if (name.startsWith("omx.amlogic.") || name.startsWith("c2.amlogic.")) {
            format.setInteger("vendor.low-latency.enable", 1);
        }
    }
}
