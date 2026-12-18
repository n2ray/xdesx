package com.termux.x11;

import java.net.InetAddress;
import java.util.Arrays;

/** Which addresses the web display answers on, who may ask it, and the picture it sends. */
public final class WebAddressCheck {
    private static void expect(Object actual, Object wanted) {
        if (!wanted.equals(actual)) throw new AssertionError("got " + actual + ", not " + wanted);
    }

    private static int kind(String name, String ip) throws Exception {
        WebAddress a = WebAddress.of(name, InetAddress.getByName(ip));
        return a == null ? -1 : a.kind;
    }

    public static void main(String[] args) throws Exception {
        expect(kind("wlan0", "192.168.1.5"), WebAddress.WIFI);
        expect(kind("swlan0", "10.0.0.1"), WebAddress.HOTSPOT);
        expect(kind("ncm0", "192.168.42.1"), WebAddress.USB);
        expect(kind("tun0", "100.64.0.1"), WebAddress.TAILSCALE);
        expect(kind("tun0", "100.127.255.254"), WebAddress.TAILSCALE);
        for (String other : new String[] {"100.63.0.1", "100.128.0.1", "10.8.0.2"}) expect(kind("tun0", other), -1);
        // Mobile networks hand out the same range
        expect(kind("rmnet_data0", "100.64.0.1"), -1);
        expect(kind("wlan0", "169.254.1.1"), -1);
        expect(kind("wlan0", "fe80::1"), -1);
        expect(kind("lo", "127.0.0.1"), -1);

        InetAddress phone = InetAddress.getByName("192.168.1.5");
        String own = "192.168.1.5:47150";
        expect(WebAddress.asks(own, "http://" + own, phone), true);
        expect(WebAddress.asks(own, null, phone), true);
        expect(WebAddress.asks(own, "http://evil.example", phone), false);
        expect(WebAddress.asks(own, "null", phone), false);
        // A stranger's name pointed at the phone: origin and host agree, but it is not the phone's address
        expect(WebAddress.asks("evil.example:47150", "http://evil.example:47150", phone), false);
        expect(WebAddress.asks(null, null, phone), false);

        expect(Arrays.toString(WebAddress.fit(2388, 1668, true)), "[2290, 1600]");
        expect(Arrays.toString(WebAddress.fit(2388, 1668, false)), "[1558, 1088]");
        expect(Arrays.toString(WebAddress.fit(1280, 720, true)), "[1280, 720]");

        // An iPad's page below its toolbars, pixel for pixel, either way up
        expect(Arrays.toString(WebAddress.fitPage(2360, 1492)), "[2360, 1492]");
        expect(Arrays.toString(WebAddress.fitPage(1640, 2212)), "[1640, 2212]");
        expect(Arrays.toString(WebAddress.fitPage(2880, 1600)), "[2560, 1422]");
        expect(Arrays.toString(WebAddress.fitPage(3000, 3000)), "[2560, 2560]");
        expect(Arrays.toString(WebAddress.fitPage(500, 900)), "[720, 1296]");
        expect(WebAddress.fitPage(0, 0)[0] >= 320, true);
        System.out.println("WebAddressCheck ok");
    }
}
