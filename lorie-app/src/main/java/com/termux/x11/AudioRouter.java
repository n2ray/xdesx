package com.termux.x11;

import android.media.AudioAttributes;
import android.media.AudioDeviceInfo;
import android.util.Log;
import java.lang.reflect.Method;
import java.util.ArrayList;
import java.util.List;

/**
 * Prefers an output for all media on the system, for apps that xdesx does not play itself. Lives in the shell-user
 * process, which holds MODIFY_AUDIO_ROUTING. This also decides where xdesx's own desktop audio goes: on the test phone
 * AudioTrack.setPreferredDevice could not move a track off HDMI to the speaker, and this could. Do not confirm it with
 * `dumpsys audio`, which did not list the preference even though routing changed: look at the routed device instead.
 * Everything is hidden API with names that changed between Android versions,
 * so each is looked up at run time and a mismatch comes back as an error message, not a crash. The preference probably
 * does not survive a reboot, and it is cleared when xdesx's session ends.
 */
final class AudioRouter {
    private static final String TAG = "XdesxInjector";
    private static final int DEVICE_ROLE_PREFERRED_FALLBACK = 1;
    private static final int ROLE_OUTPUT = 2;
    private static final int RESULT_OK = 0;

    private List<Object> lastDevices;

    // Strategy numbers are vendor-specific. Never write another strategy just
    // because this device does not expose the attributes lookup.
    private int appliedStrategy = -1;
    private static int mediaStrategy() throws ReflectiveOperationException {
        Class<?> c = Class.forName("android.media.audiopolicy.AudioProductStrategy");
        List<?> all = (List<?>) c.getMethod("getAudioProductStrategies").invoke(null);
        Method id = c.getMethod("getId");
        try {
            AudioAttributes media = new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA).build();
            Method supports = c.getMethod("supportsAudioAttributes", AudioAttributes.class);
            for (Object s : all) if ((Boolean) supports.invoke(s, media)) return (Integer) id.invoke(s);
        } catch (ReflectiveOperationException | RuntimeException e) {
            Log.i(TAG, "checking music stream strategy: " + e);
        }
        Method music = c.getMethod("getAudioAttributesForLegacyStreamType", int.class);
        for (Object s : all) if (music.invoke(s, android.media.AudioManager.STREAM_MUSIC) != null)
            return (Integer) id.invoke(s);
        throw new IllegalStateException("Media strategy unavailable");
    }

    private static int preferredRole(Class<?> audioSystem) {
        try {
            return audioSystem.getField("DEVICE_ROLE_PREFERRED").getInt(null);
        } catch (ReflectiveOperationException e) {
            return DEVICE_ROLE_PREFERRED_FALLBACK;
        }
    }

    /** An app sees anonymised Bluetooth addresses, so find the real address here, by type and then by address. */
    private static Object attributes(int type, String address) throws ReflectiveOperationException {
        Class<?> c = Class.forName("android.media.AudioDeviceAttributes");
        AudioDeviceInfo sameType = null;
        try {
            Method m = android.media.AudioManager.class.getMethod("getDevicesStatic", int.class);
            AudioDeviceInfo[] devices = (AudioDeviceInfo[]) m.invoke(null, android.media.AudioManager.GET_DEVICES_OUTPUTS);
            for (AudioDeviceInfo d : devices) {
                if (d.getType() != type) continue;
                if (d.getAddress().equals(address)) {
                    sameType = d;
                    break;
                }
                if (sameType == null) sameType = d;
            }
        } catch (ReflectiveOperationException | RuntimeException e) {
            Log.i(TAG, "no device list: " + e);
        }
        String real = sameType != null ? sameType.getAddress() : address;
        return c.getConstructor(int.class, int.class, String.class).newInstance(ROLE_OUTPUT, type, real);
    }

    /** Newer form of the clearing call: it wants the list of devices to remove. */
    private Integer removeWithList(Class<?> system, int strategy, int role) throws ReflectiveOperationException {
        List<Object> devices = lastDevices;
        if (devices == null) {
            devices = new ArrayList<>();
            try {
                system.getMethod("getDevicesForRoleAndStrategy", int.class, int.class, List.class).invoke(null, strategy, role, devices);
            } catch (NoSuchMethodException e) {
                return null;
            }
        }
        try {
            return (Integer) system.getMethod("removeDevicesRoleForStrategy", int.class, int.class, List.class).invoke(null, strategy, role, devices);
        } catch (NoSuchMethodException e) {
            return null;
        }
    }

    /** Returns null, or what went wrong. */
    synchronized String set(int type, String address) {
        try {
            Class<?> system = Class.forName("android.media.AudioSystem");
            List<Object> devices = new ArrayList<>();
            devices.add(attributes(type, address));
            Method m = system.getMethod("setDevicesRoleForStrategy", int.class, int.class, List.class);
            int strategy = mediaStrategy();
            Log.i(TAG, "media strategy " + strategy + ", output type " + type);
            int result = (Integer) m.invoke(null, strategy, preferredRole(system), devices);
            if (result != RESULT_OK) return ShellText.code(ShellText.AUDIO_RESULT, result);
            appliedStrategy = strategy;
            lastDevices = devices;
            return null;
        } catch (ReflectiveOperationException | RuntimeException | LinkageError e) {
            Log.w(TAG, "audio route", e);
            return ShellText.code(ShellText.AUDIO_UNSUPPORTED, e);
        }
    }

    /**
     * Returns null, or what went wrong.
     *
     * @param force also when this process set nothing: the preference outlives a process, so an earlier one that was
     *              killed may have left it. Without force, only what this process set is cleared.
     */
    synchronized String clear(boolean force) {
        boolean hadOurs = appliedStrategy >= 0;
        if (!hadOurs && !force) return null;
        try {
            Class<?> system = Class.forName("android.media.AudioSystem");
            int strategy = hadOurs ? appliedStrategy : mediaStrategy(), role = preferredRole(system);
            Integer result = null;
            // The clearing call has had different names and arguments, take what this version has
            for (String name : new String[]{"clearDevicesRoleForStrategy", "removeDevicesRoleForStrategy"}) {
                try {
                    result = (Integer) system.getMethod(name, int.class, int.class).invoke(null, strategy, role);
                    break;
                } catch (NoSuchMethodException ignored) { }
            }
            if (result == null) result = removeWithList(system, strategy, role);
            if (result == null) return ShellText.code(ShellText.AUDIO_NO_CLEAR);
            if (result == RESULT_OK) {
                appliedStrategy = -1;
                lastDevices = null;
            }
            // With nothing set, the system may answer with an error. That is what we wanted anyway.
            return result == RESULT_OK || !hadOurs ? null : ShellText.code(ShellText.AUDIO_CLEAR_RESULT, result);
        } catch (ReflectiveOperationException | RuntimeException | LinkageError e) {
            Log.w(TAG, "audio route clear", e);
            return String.valueOf(e);
        }
    }
}
