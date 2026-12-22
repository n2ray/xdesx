package com.termux.x11;

import android.media.AudioAttributes;
import android.media.AudioDeviceInfo;
import android.media.AudioDeviceAttributes;
import android.media.AudioManager;
import android.media.AudioSystem;
import android.media.audiopolicy.AudioProductStrategy;
import android.util.Log;
import java.lang.reflect.Method;
import java.util.ArrayList;
import java.util.List;

/**
 * Prefers an output for all media on the system, for apps that xdesx does not play itself. Lives in the shell-user
 * process, which holds MODIFY_AUDIO_ROUTING. This also decides where xdesx's own desktop audio goes: on the test phone
 * AudioTrack.setPreferredDevice could not move a track off HDMI to the speaker, and this could. Do not confirm it with
 * `dumpsys audio`, which did not list the preference even though routing changed: look at the routed device instead.
 * Use the system AudioManager policy API, including on Android 11. Keep the low-level role calls
 * for devices whose audio service cannot select an output. Clear through the same backend that set it.
 */
final class AudioRouter {
    private static final String TAG = "XdesxInjector";
    private static final int DEVICE_ROLE_PREFERRED_FALLBACK = 1;
    private static final int ROLE_OUTPUT = 2;
    private static final int RESULT_OK = 0;

    private List<AudioDeviceAttributes> lastDevices;

    // Strategy numbers are vendor-specific. Never write another strategy just
    // because this device does not expose the attributes lookup.
    private AudioProductStrategy applied;
    private AudioManager manager;

    static AudioProductStrategy mediaStrategy() throws ReflectiveOperationException {
        AudioAttributes media = new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA).build();
        return MediaStrategy.resolve(AudioManager.class, AudioProductStrategy.class, media, AudioManager.STREAM_MUSIC);
    }

    private AudioManager manager() throws ReflectiveOperationException {
        if (manager == null) manager = AppDisplay.shellContext().getSystemService(AudioManager.class);
        return manager;
    }

    private static int preferredRole() {
        try {
            return AudioSystem.DEVICE_ROLE_PREFERRED;
        } catch (NoSuchFieldError absent) {
            return DEVICE_ROLE_PREFERRED_FALLBACK;
        }
    }

    /** An app sees anonymised Bluetooth addresses, so find the real address here, by type and then by address. */
    private AudioDeviceAttributes attributes(int type, String address) {
        AudioDeviceInfo sameType = null;
        try {
            for (AudioDeviceInfo d : manager().getDevices(AudioManager.GET_DEVICES_OUTPUTS)) {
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
        if (sameType != null) {
            try { return new AudioDeviceAttributes(sameType); }
            catch (RuntimeException | LinkageError incompatible) { address = sameType.getAddress(); }
        }
        return new AudioDeviceAttributes(ROLE_OUTPUT, type, address);
    }

    private boolean select(AudioProductStrategy policy, AudioDeviceAttributes output) {
        try {
            // Resolve both operations before making any change. Never leave a selection we can't undo.
            AudioManager.class.getMethod("removePreferredDeviceForStrategy", AudioProductStrategy.class);
            Method set = AudioManager.class.getMethod("setPreferredDeviceForStrategy",
                    AudioProductStrategy.class, AudioDeviceAttributes.class);
            return Boolean.TRUE.equals(set.invoke(manager(), policy, output));
        } catch (ReflectiveOperationException | RuntimeException | LinkageError unsupported) {
            Log.i(TAG, "preferred device unavailable, trying audio role: " + unsupported);
            return false;
        }
    }

    // A vendor may expose clear, an older remove, or per-device removal only.
    static Integer clearRole(int strategy, List<AudioDeviceAttributes> devices) {
        int role = preferredRole();
        try {
            return AudioSystem.clearDevicesRoleForStrategy(strategy, role);
        } catch (NoSuchMethodError absent) {
            try {
                return AudioSystem.removeDevicesRoleForStrategy(strategy, role);
            } catch (NoSuchMethodError noBulkRemove) {
                try {
                    if (devices == null) {
                        devices = new ArrayList<>();
                        AudioSystem.getDevicesForRoleAndStrategy(strategy, role, devices);
                    }
                    return AudioSystem.removeDevicesRoleForStrategy(strategy, role, devices);
                } catch (NoSuchMethodError unsupported) {
                    return null;
                }
            }
        }
    }

    static int setRole(int strategy, List<AudioDeviceAttributes> devices) {
        return AudioSystem.setDevicesRoleForStrategy(strategy, preferredRole(), devices);
    }

    /** Returns null, or what went wrong. */
    synchronized String set(int type, String address) {
        try {
            AudioProductStrategy policy = mediaStrategy();
            AudioDeviceAttributes output = attributes(type, address);
            int strategy = policy.getId();
            Log.i(TAG, "media strategy " + strategy + ", output type " + type);
            if ((applied == null || lastDevices == null) && select(policy, output)) {
                applied = policy;
                return null;
            }
            if (applied != null && lastDevices == null) {
                // A failed change must not leave the system service tracking a different device.
                return ShellText.code(ShellText.AUDIO_UNSUPPORTED, "setPreferredDeviceForStrategy");
            }
            List<AudioDeviceAttributes> devices = new ArrayList<>(1);
            devices.add(output);
            int result = setRole(strategy, devices);
            if (result != RESULT_OK) return ShellText.code(ShellText.AUDIO_RESULT, result);
            applied = policy;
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
        boolean hadOurs = applied != null;
        if (!hadOurs && !force) return null;
        try {
            AudioProductStrategy policy = hadOurs ? applied : mediaStrategy();
            if (lastDevices == null) {
                try {
                    Method remove = AudioManager.class.getMethod("removePreferredDeviceForStrategy", AudioProductStrategy.class);
                    if (Boolean.TRUE.equals(remove.invoke(manager(), policy))) {
                        applied = null;
                        return null;
                    }
                    if (hadOurs) return ShellText.code(ShellText.AUDIO_CLEAR_RESULT, false);
                } catch (ReflectiveOperationException | RuntimeException | LinkageError unsupported) {
                    if (hadOurs) throw unsupported;
                    // A previous process may have used the role fallback.
                }
            }
            Integer result = clearRole(policy.getId(), lastDevices);
            if (result == null) return ShellText.code(ShellText.AUDIO_NO_CLEAR);
            if (result == RESULT_OK) {
                applied = null;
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
