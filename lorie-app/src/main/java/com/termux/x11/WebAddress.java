// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import java.net.Inet4Address;
import java.net.InetAddress;
import java.util.Locale;

/** Where a browser can reach the web display: which of the phone's addresses, and how they are written. */
final class WebAddress {
    static final int PORT = 47150;
    static final int WIFI = 0, HOTSPOT = 1, USB = 2, ETHERNET = 3, TAILSCALE = 4, OTHER = 5;
    final int kind;
    final String host;

    private WebAddress(int kind, String host) {
        this.kind = kind;
        this.host = host;
    }

    String url() {
        return "http://" + host + ":" + PORT;
    }

    /** The address a on the network interface name, or null for one that is not offered. */
    static WebAddress of(String name, InetAddress a) {
        if (!(a instanceof Inet4Address) || a.isLoopbackAddress() || a.isLinkLocalAddress()) return null;
        String n = name.toLowerCase(Locale.ROOT);
        byte[] ip = a.getAddress();
        // A VPN only when it is the user's own network of devices: Tailscale's addresses are 100.64.0.0/10. Mobile
        // networks use the same ones, so the interface counts too
        if (starts(n, "tun", "tailscale")) {
            boolean tailscale = ip[0] == 100 && (ip[1] & 0xc0) == 0x40;
            return tailscale ? new WebAddress(TAILSCALE, a.getHostAddress()) : null;
        }
        // Mobile data and other VPNs: nobody of the user's on them can reach the phone, and strangers could
        if (starts(n, "rmnet", "ccmni", "pdp", "wwan", "clat", "v4-", "tap", "wg", "pan", "ppp", "ipsec", "l2tp",
                "dummy", "p2p", "ip6", "sit")) return null;
        int kind = starts(n, "wlan") ? WIFI : starts(n, "ap", "swlan", "softap") ? HOTSPOT
            : starts(n, "rndis", "ncm", "usb") ? USB : starts(n, "eth") ? ETHERNET : OTHER;
        return new WebAddress(kind, a.getHostAddress());
    }

    private static boolean starts(String name, String... prefixes) {
        for (String p : prefixes) if (name.startsWith(p)) return true;
        return false;
    }

    /**
     * Whether a request for host, from a page of origin (null: not a page's), is for the address it arrived at. There
     * is no pairing, so this is what keeps other web pages in the user's browser out: neither their own origin nor a
     * name of theirs that they point at the phone gets through.
     */
    static boolean asks(String host, String origin, InetAddress local) {
        String own = local.getHostAddress() + ":" + PORT;
        return own.equals(host) && (origin == null || origin.equals("http://" + own));
    }

    /**
     * The picture for a receiver's screen of w×h: at most 1920×1088, aspect kept, even.
     * @param big over a cable: up to 2560×1600
     */
    static int[] fit(int w, int h, boolean big) {
        float scale = Math.min(1f, Math.min((big ? 2560f : 1920f) / Math.max(w, h), (big ? 1600f : 1088f) / Math.min(w, h)));
        int sw = Math.round(w * scale) & ~1, sh = Math.round(h * scale) & ~1;
        return new int[]{Math.max(320, sw), Math.max(240, sh)};
    }

    /**
     * The desktop for a page of w×h device pixels: the page's own shape, pixel for pixel up to 2560 on the longer side.
     * The page scales what is beyond that, and a window too small to work in, under 720 on the shorter side.
     */
    static int[] fitPage(int w, int h) {
        w = Math.max(1, w);
        h = Math.max(1, h);
        float scale = Math.min(2560f / Math.max(w, h), Math.max(1f, 720f / Math.min(w, h)));
        return new int[]{Math.max(320, Math.round(w * scale) & ~1), Math.max(240, Math.round(h * scale) & ~1)};
    }
}
