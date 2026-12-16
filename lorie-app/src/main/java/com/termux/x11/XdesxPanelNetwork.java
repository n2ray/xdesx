package com.termux.x11;

import android.content.Context;
import android.net.ConnectivityManager;
import android.net.LinkAddress;
import android.net.LinkProperties;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.net.wifi.WifiInfo;
import android.net.wifi.WifiManager;

/** Only read Android's network services when connectivity or the tooltip language changes. */
final class XdesxPanelNetwork {
    private final ConnectivityManager network;
    private final WifiManager wifi;
    private int language;
    String connection, tooltip;
    int bars;

    XdesxPanelNetwork(Context context, ConnectivityManager network) {
        this.network = network;
        wifi = context.getApplicationContext().getSystemService(WifiManager.class);
    }

    private String connection(NetworkCapabilities n) {
        if (n == null) return "离线";
        String name = n.hasTransport(NetworkCapabilities.TRANSPORT_WIFI) ? "Wi-Fi" :
            n.hasTransport(NetworkCapabilities.TRANSPORT_ETHERNET) ? "以太网" :
            n.hasTransport(NetworkCapabilities.TRANSPORT_CELLULAR) ? "移动网络" :
            n.hasTransport(NetworkCapabilities.TRANSPORT_VPN) ? "VPN" : "网络";
        return n.hasCapability(NetworkCapabilities.NET_CAPABILITY_VALIDATED) ? name : name+" · 未验证";
    }

    void refresh(int effectiveLanguage, boolean changed) {
        if (!changed && language == effectiveLanguage && connection != null) return;
        language = effectiveLanguage;
        Network active = network.getActiveNetwork();
        NetworkCapabilities caps = network.getNetworkCapabilities(active);
        Network addressNetwork = active;
        if (caps != null && caps.hasTransport(NetworkCapabilities.TRANSPORT_WIFI)
                && caps.hasTransport(NetworkCapabilities.TRANSPORT_VPN)) {
            addressNetwork = null;
            for (Network candidate : network.getAllNetworks()) {
                NetworkCapabilities physical = network.getNetworkCapabilities(candidate);
                if (physical != null && physical.hasTransport(NetworkCapabilities.TRANSPORT_WIFI)
                        && !physical.hasTransport(NetworkCapabilities.TRANSPORT_VPN)) {
                    addressNetwork = candidate;
                    break;
                }
            }
        }
        connection = connection(caps);
        bars = -1;
        String ssid = "";
        if (wifi != null && caps != null && caps.hasTransport(NetworkCapabilities.TRANSPORT_WIFI)) {
            WifiInfo info = wifi.getConnectionInfo();
            if (info != null) {
                if (info.getRssi() > -127) bars = WifiManager.calculateSignalLevel(info.getRssi(), 4);
                String name = info.getSSID();
                if (name != null && !WifiManager.UNKNOWN_SSID.equals(name))
                    ssid = name.replaceAll("^\"|\"$", "").replaceAll("[\\p{Cntrl}]", " ");
            }
        }
        boolean wireless = caps != null && caps.hasTransport(NetworkCapabilities.TRANSPORT_WIFI);
        tooltip = wireless ? ssid : connection;
        if (!wireless && effectiveLanguage==1) tooltip=tooltip.replace("移动网络","Mobile network").replace("以太网","Ethernet").replace("网络","Network").replace("离线","Offline").replace("未验证","Unverified");
        if (!wireless && effectiveLanguage==3) tooltip=tooltip.replace("移动网络","行動網路").replace("以太网","乙太網路").replace("网络","網路").replace("离线","離線").replace("未验证","未驗證");
        LinkProperties links = addressNetwork == null ? null : network.getLinkProperties(addressNetwork);
        String ip = "";
        if (links != null) for (LinkAddress link : links.getLinkAddresses()) {
            java.net.InetAddress address = link.getAddress();
            if (address.isLoopbackAddress() || address.isLinkLocalAddress()) continue;
            if (address instanceof java.net.Inet4Address) { ip = address.getHostAddress(); break; }
            if (ip.isEmpty()) ip = address.getHostAddress();
        }
        if (!ip.isEmpty()) tooltip = tooltip.isEmpty() ? ip : tooltip + " · " + ip;
    }
}
