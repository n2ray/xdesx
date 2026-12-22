package android.media;

import java.util.List;

/** Shell-only fallback signatures. Some OS versions expose only a subset. */
public final class AudioSystem {
    public static final int DEVICE_ROLE_PREFERRED = platformRole();
    private static int platformRole() { throw new UnsupportedOperationException(); }

    public static int setDevicesRoleForStrategy(int strategy, int role, List<AudioDeviceAttributes> devices) {
        throw new UnsupportedOperationException();
    }

    public static int clearDevicesRoleForStrategy(int strategy, int role) { throw new UnsupportedOperationException(); }
    public static int removeDevicesRoleForStrategy(int strategy, int role) { throw new UnsupportedOperationException(); }

    public static int getDevicesForRoleAndStrategy(int strategy, int role, List<AudioDeviceAttributes> devices) {
        throw new UnsupportedOperationException();
    }

    public static int removeDevicesRoleForStrategy(int strategy, int role, List<AudioDeviceAttributes> devices) {
        throw new UnsupportedOperationException();
    }
}
