// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11.screenshare;

import android.content.Context;
import android.content.SharedPreferences;
import android.net.ConnectivityManager;
import android.net.LinkAddress;
import android.net.LinkProperties;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.net.nsd.NsdManager;
import android.net.nsd.NsdServiceInfo;
import android.util.Log;

import java.io.DataInputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.net.Inet4Address;
import java.net.InetAddress;
import java.net.InetSocketAddress;
import java.net.Socket;
import java.security.MessageDigest;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.List;

/**
 * A Mac saved by another address (its Tailscale one) used straight over the local network when the phone is on the
 * Mac's (owner, 8 December: through Tailscale the stream lost packets in bursts, direct it did not). The Mac proves who
 * it is by the RSA key its screen sharing sends before any password (AppleLogin), the same at every connection: its
 * fingerprint is kept from a connection that logged in, and a Mac found over Bonjour (_rfb._tcp) at home is taken as
 * this one only when its key matches. At each connection the known LAN address is tried first (its key checked again,
 * half a second at most), else the saved address.
 */
final class MacLan {
    private static final String TAG = "XdesxScreenShare";
    private static final int PROBE_MS = 600;

    private MacLan() {}

    private static SharedPreferences prefs(Context c) {
        return c.getSharedPreferences("mac-lan", Context.MODE_PRIVATE);
    }

    static String key(Context c, String id) { return prefs(c).getString("key." + id, null); }
    static String lan(Context c, String id) { return prefs(c).getString("lan." + id, null); }

    /** After a login: the Mac's key, from the connection that proved the password. */
    static void rememberKey(Context c, String id, String fingerprint) {
        if (fingerprint == null || fingerprint.equals(key(c, id))) return;
        // Another key at the saved address: whatever LAN address was learnt belonged to the one before
        prefs(c).edit().putString("key." + id, fingerprint).remove("lan." + id).apply();
    }

    /** The address to connect to: the LAN one when the phone is on its network and the key there is this Mac's. */
    static String pick(Context c, ScreenShareStore.Host host) {
        String lan = lan(c, host.id), want = key(c, host.id);
        if (lan == null || want == null || lan.equals(host.host)) return host.host;
        try {
            InetAddress a = InetAddress.getByName(lan);
            if (!onLocalNetwork(c, a)) return host.host;
            String got = probeKey(a);
            if (want.equals(got)) {
                Log.i(TAG, "LAN " + lan + " for " + host.label() + " (key matches)");
                return lan;
            }
            Log.i(TAG, "LAN " + lan + " is not " + host.label() + " now; " + host.host);
        } catch (Exception e) {
            Log.i(TAG, "LAN " + lan + " not reachable (" + e.getMessage() + "); " + host.host);
        }
        return host.host;
    }

    /** The Mac's key at a, without logging in: the RFB banner, then the RSA1 hello AppleLogin sends first. */
    static String probeKey(InetAddress a) throws Exception {
        try (Socket s = new Socket()) {
            s.connect(new InetSocketAddress(a, 5900), PROBE_MS);
            // A Mac whose sharing service slept answers its banner late (DirectSession wakes it first for the
            // same reason): reachable within PROBE_MS, then up to 4 s for the key
            s.setSoTimeout(4000);
            DataInputStream in = new DataInputStream(s.getInputStream());
            OutputStream out = s.getOutputStream();
            byte[] version = new byte[12];
            in.readFully(version);
            if (!new String(version, java.nio.charset.StandardCharsets.US_ASCII).startsWith("RFB ")) throw new IOException("not RFB");
            out.write(DirectSession.str("RFB 003.889\n"));
            int n = in.readUnsignedByte();
            byte[] types = new byte[n];
            in.readFully(types);
            boolean rsa = false;
            for (byte t : types) rsa |= t == 33;
            if (!rsa) throw new IOException("no RSA1");
            return fingerprint(AppleLogin.requestKey(in, out));
        }
    }

    static String fingerprint(java.security.PublicKey k) throws Exception {
        StringBuilder hex = new StringBuilder();
        for (byte b : MessageDigest.getInstance("SHA-256").digest(k.getEncoded())) hex.append(String.format("%02x", b));
        return hex.toString();
    }

    /** True when a is in one of the phone's Wi-Fi or Ethernet networks (same prefix). */
    static boolean onLocalNetwork(Context c, InetAddress a) {
        if (!(a instanceof Inet4Address)) return false;
        ConnectivityManager cm = c.getSystemService(ConnectivityManager.class);
        for (Network n : cm.getAllNetworks()) {
            NetworkCapabilities caps = cm.getNetworkCapabilities(n);
            if (caps == null || !(caps.hasTransport(NetworkCapabilities.TRANSPORT_WIFI) || caps.hasTransport(NetworkCapabilities.TRANSPORT_ETHERNET))
                    || caps.hasTransport(NetworkCapabilities.TRANSPORT_VPN)) continue;
            LinkProperties lp = cm.getLinkProperties(n);
            if (lp == null) continue;
            for (LinkAddress la : lp.getLinkAddresses())
                if (la.getAddress() instanceof Inet4Address && samePrefix(la.getAddress(), a, la.getPrefixLength())) return true;
        }
        return false;
    }

    private static boolean samePrefix(InetAddress x, InetAddress y, int bits) {
        byte[] p = x.getAddress(), q = y.getAddress();
        for (int i = 0; i < bits; i++) {
            int mask = 0x80 >> (i % 8);
            if ((p[i / 8] & mask) != (q[i / 8] & mask)) return false;
        }
        return true;
    }

    /**
     * Looks for this Mac at home for a few seconds (Bonjour, the Macs' screen sharing) and keeps the address whose key
     * matches. Background; nothing when its key is not known yet or the phone is on no local network.
     */
    static void learn(Context context, ScreenShareStore.Host host) {
        Context c = context.getApplicationContext();
        String want = key(c, host.id);
        if (want == null) return;
        NsdManager nsd = c.getSystemService(NsdManager.class);
        ArrayDeque<NsdServiceInfo> found = new ArrayDeque<>();
        List<String> tried = new ArrayList<>();
        NsdManager.DiscoveryListener[] listener = new NsdManager.DiscoveryListener[1];
        listener[0] = new NsdManager.DiscoveryListener() {
            @Override public void onServiceFound(NsdServiceInfo s) { synchronized (found) { found.add(s); found.notifyAll(); } }
            @Override public void onServiceLost(NsdServiceInfo s) {}
            @Override public void onDiscoveryStarted(String t) {}
            @Override public void onDiscoveryStopped(String t) {}
            @Override public void onStartDiscoveryFailed(String t, int e) { Log.i(TAG, "Bonjour: no discovery (" + e + ")"); }
            @Override public void onStopDiscoveryFailed(String t, int e) {}
        };
        new Thread(() -> {
            try {
                nsd.discoverServices("_rfb._tcp", NsdManager.PROTOCOL_DNS_SD, listener[0]);
            } catch (RuntimeException e) {
                return;
            }
            long end = System.currentTimeMillis() + 6000;
            try {
                while (System.currentTimeMillis() < end) {
                    NsdServiceInfo s;
                    synchronized (found) {
                        if (found.isEmpty()) { found.wait(Math.max(1, end - System.currentTimeMillis())); continue; }
                        s = found.poll();
                    }
                    InetAddress a = resolve(nsd, s);
                    if (a == null || tried.contains(a.getHostAddress()) || !onLocalNetwork(c, a)) continue;
                    tried.add(a.getHostAddress());
                    try {
                        if (want.equals(probeKey(a))) {
                            prefs(c).edit().putString("lan." + host.id, a.getHostAddress()).apply();
                            Log.i(TAG, "LAN address of " + host.label() + ": " + a.getHostAddress() + " (" + s.getServiceName() + ")");
                            return;
                        }
                    } catch (Exception ignored) { }
                }
            } catch (InterruptedException ignored) {
            } finally {
                try { nsd.stopServiceDiscovery(listener[0]); } catch (RuntimeException ignored) { }
            }
        }, "xdesx-mac-lan").start();
    }

    /** One service's IPv4 address, waiting at most 2 s (NsdManager resolves one at a time). */
    @SuppressWarnings("deprecation")
    private static InetAddress resolve(NsdManager nsd, NsdServiceInfo s) throws InterruptedException {
        InetAddress[] out = new InetAddress[1];
        Object done = new Object();
        boolean[] finished = {false};
        try {
            nsd.resolveService(s, new NsdManager.ResolveListener() {
                @Override public void onResolveFailed(NsdServiceInfo i, int e) { synchronized (done) { finished[0] = true; done.notifyAll(); } }
                @Override public void onServiceResolved(NsdServiceInfo i) {
                    synchronized (done) { out[0] = i.getHost(); finished[0] = true; done.notifyAll(); }
                }
            });
        } catch (RuntimeException e) {
            return null;
        }
        synchronized (done) {
            long end = System.currentTimeMillis() + 2000;
            while (!finished[0] && System.currentTimeMillis() < end) done.wait(Math.max(1, end - System.currentTimeMillis()));
        }
        return out[0];
    }
}
