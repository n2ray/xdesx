// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import java.util.Map;
import java.util.Set;

public final class DeviceRoutesCheck {
    public static void main(String[] args) {
        String prefix = "virtual:com.android.shell,2000,";
        String old = prefix + "Xdesx Window test.app/.Editor@999,59";
        String live = prefix + "Xdesx Window test.app/.Editor@999,62";
        String phone = prefix + "xdesx phone desktop,58";
        Map<String,String> entries = DeviceRoutes.parse("  descriptor: a  uniqueId: " + old + "  \r\n"
                + "\tdescriptor: b\tuniqueId: " + phone + "\n"
                + "descriptor: c uniqueId: local:123\nport: d uniqueId: local:44\n"
                + "descriptor: e uniqueId:  \ndescriptor: f uniqueId: " + live);
        if (!entries.equals(Map.of("a",old,"b",phone,"c","local:123","f",live)))
            throw new AssertionError("descriptor routes must retain the entire ID");
        Set<String> displays = Set.of(live);
        if (!DeviceRoutes.stale(old,displays) || !DeviceRoutes.stale(phone,displays))
            throw new AssertionError("expired xdesx mapping");
        for (String id : new String[]{live, "local:123", prefix+"xdesx phone desktop,58,x",
                prefix+"Other app,59", prefix+"Xdesx Window unrelated,59", old.replace("2000","3000")})
            if (DeviceRoutes.stale(id,displays)) throw new AssertionError("foreign or live mapping");
        DeviceRoutes devices = new DeviceRoutes();
        devices.connected(28,"keyboard");
        devices.connected(29,"keyboard");
        devices.connected(30,"other");
        if (devices.disconnected(28)!=null || devices.disconnected(31)!=null ||
                !"keyboard".equals(devices.disconnected(29)) || !devices.connected("other"))
            throw new AssertionError("only restore the last interface");
        devices.connected(32,"keyboard");
        if (!devices.connected("keyboard")) throw new AssertionError("reconnected before cleanup");
    }
}
