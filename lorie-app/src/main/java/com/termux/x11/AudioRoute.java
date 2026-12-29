package com.termux.x11;

import android.content.Context;
import android.content.SharedPreferences;
import android.media.AudioAttributes;
import android.media.AudioTrack;
import android.media.AudioDeviceCallback;
import android.os.Build;
import android.util.Log;
import android.media.AudioDeviceInfo;
import android.media.AudioManager;
import android.os.Handler;
import android.os.Looper;
import android.os.RemoteException;
import com.termux.x11.app.R;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * Session-wide media routing, with bounded verification and per-track fallback.
 * Service and UI transitions run on the main thread. Players read a published request.
 */
public final class AudioRoute {
    /** Use the same system route and per-track fallback as the other desktop audio sources. */
    public static AudioRoute forScreenSharing(Context context) {
        AudioRoute route = get(context);
        route.ui.post(() -> AppSession.get(route.context).connectForAudio());
        return route;
    }

    interface Listener {
        void onOutputsChanged();
        void onAudioMessage(String message);
    }

    static final class Output {
        final AudioDeviceInfo device;
        final int type;
        final String address, label, deviceName, shortLabel, key;

        Output(Context c, AudioDeviceInfo d) {
            device = d;
            type = d.getType();
            address = d.getAddress();
            key = type + "|" + address;
            shortLabel = c.getString(shortName(type));
            CharSequence product = d.getProductName();
            boolean named = product != null && product.length() > 0 && type != AudioDeviceInfo.TYPE_BUILTIN_SPEAKER;
            deviceName = named ? product.toString() : shortLabel;
            label = named ? c.getString(R.string.xd_audio_named, longName(c, type), product) : longName(c, type);
        }
    }

    /** 系统默认：不指定任何设备。 */
    static final String KEY_SYSTEM = "";
    private static final String PREFS = "audio_route", PREF_KEY = "device";
    /** 老版本的设置：0 手机，1 外接，2 系统。 */
    private static final int OLD_PHONE = 0, OLD_EXTERNAL = 1;
    private static final long PENDING_TIMEOUT_MS = 15000;

    private static AudioRoute instance;

    static synchronized AudioRoute get(Context c) {
        if (instance == null) instance = new AudioRoute(c.getApplicationContext());
        return instance;
    }

    private final AudioManager audio;
    private final SharedPreferences prefs;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private final ExecutorService worker = Executors.newSingleThreadExecutor();
    private Listener listener;
    private IInjector injector;
    // Publish the current device once rather than enumerating outputs from the audio thread.
    // Identity also invalidates old binder replies, delayed policy probes and track reports.
    private volatile Request request;
    private static final class Request {
        final AudioDeviceInfo target;
        volatile boolean direct;
        // Zero while the binder request is outstanding. A playback report and
        // a delayed policy check must not both consume the same retry.
        volatile int accepted;
        boolean failed;
        Request(AudioDeviceInfo target, boolean direct) { this.target = target; this.direct = direct; }
    }
    // Port enumeration can take hundreds of milliseconds while HDMI negotiates.
    // Share one device snapshot, not translated labels, across every panel and player.
    private volatile AudioDeviceInfo[] sinks;
    private int portChange;
    private final Runnable reconnect = this::refreshOutputs;

    private void refreshOutputs() {
        int change = portChange;
        worker.execute(() -> {
            AudioDeviceInfo[] devices = audio.getDevices(AudioManager.GET_DEVICES_OUTPUTS);
            ui.post(() -> {
                if (change != portChange) return;
                sinks = devices;
                devicesChanged();
            });
        });
    }
    private boolean wasMissing;
    /** 注入服务正在启动。这期间不对音轨指定设备，否则会白试几次再报“系统不听”。 */
    private boolean pending;
    private final Runnable pendingOver = () -> setPending(false);
    /** 用的是车机：声音走系统默认的媒体输出，Android Auto 把它送到车里。存的选择不变，回到外接屏时再按它来。 */
    /** On the car or a wireless display: sound goes where that display is, the chosen output does not apply. */
    private volatile boolean car, wireless;

    private final Context context;

    /** The app's context: what the sound player needs it for (a wake lock while sound plays). */
    Context context() { return context; }

    /** The player's buffer that output needed last (AudioPlayer), in frames; 0 when none was learned. */
    int learnedBuffer(int deviceType) { return prefs.getInt("buffer_" + deviceType, 0); }
    void learnBuffer(int deviceType, int frames) { prefs.edit().putInt("buffer_" + deviceType, frames).apply(); }
    /** The output the player played to last, for a new player's first track before Android says where it goes. */
    int lastPlayerOutput() { return prefs.getInt("player_output", -1); }
    void playerOutput(int deviceType) { prefs.edit().putInt("player_output", deviceType).apply(); }

    private AudioRoute(Context c) {
        context = c;
        audio = c.getSystemService(AudioManager.class);
        prefs = c.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
        audio.registerAudioDeviceCallback(new AudioDeviceCallback() {
            @Override public void onAudioDevicesAdded(AudioDeviceInfo[] added) { changed(added); }
            private void changed(AudioDeviceInfo[] devices) {
                for (AudioDeviceInfo d : devices) if (d.isSink() && usable(d.getType())) {
                    // HDMI and USB may report several ports before the platform finishes routing.
                    ++portChange;
                    ui.removeCallbacks(reconnect);
                    ui.postDelayed(reconnect, 300);
                    break;
                }
            }
            @Override public void onAudioDevicesRemoved(AudioDeviceInfo[] removed) { changed(removed); }
        }, ui);
        syncSystem();
    }

    void setListener(Listener l) {
        listener = l;
    }

    /** 老版本明确选过的，算作这个设置的值。 */
    void migrateOldChoice(int old) {
        if (prefs.contains(PREF_KEY)) return;
        String key = old == OLD_PHONE ? AudioDeviceInfo.TYPE_BUILTIN_SPEAKER + "|" : old == OLD_EXTERNAL ? AudioDeviceInfo.TYPE_HDMI + "|" : KEY_SYSTEM;
        prefs.edit().putString(PREF_KEY, key).apply();
        syncSystem();
    }

    void setPending(boolean p) {
        pending = p;
        ui.removeCallbacks(pendingOver);
        if (p) ui.postDelayed(pendingOver, PENDING_TIMEOUT_MS);
        if (injector == null) syncSystem();
    }

    private void devicesChanged() {
        WirelessDisplay.get(context).updateSound();
        boolean missing = isMissing();
        if (missing && !wasMissing && listener != null) listener.onAudioMessage(context.getString(R.string.xd_audio_missing));
        wasMissing = missing;
        // A speaker stays present across HDMI insertion. Reapply the explicit choice
        // even if its key is unchanged, without forcing a default on every device event.
        if (!isRemote() && !selectedKey().isEmpty()) syncSystem();
        if (listener != null) listener.onOutputsChanged();
    }

    private static boolean usable(int type) {
        switch (type) {
            case AudioDeviceInfo.TYPE_BUILTIN_EARPIECE:
            case AudioDeviceInfo.TYPE_TELEPHONY:
            case AudioDeviceInfo.TYPE_BLUETOOTH_SCO:
            case AudioDeviceInfo.TYPE_REMOTE_SUBMIX:
            case AudioDeviceInfo.TYPE_FM:
            case AudioDeviceInfo.TYPE_IP:
            case AudioDeviceInfo.TYPE_BUS:
            case AudioDeviceInfo.TYPE_BLE_BROADCAST:
            case AudioDeviceInfo.TYPE_BUILTIN_SPEAKER_SAFE:
                return false;
            default:
                return true;
        }
    }

    private static int shortName(int type) {
        switch (type) {
            case AudioDeviceInfo.TYPE_BUILTIN_SPEAKER: return R.string.xd_audio_short_phone;
            case AudioDeviceInfo.TYPE_HDMI:
            case AudioDeviceInfo.TYPE_HDMI_ARC:
            case AudioDeviceInfo.TYPE_HDMI_EARC: return R.string.xd_audio_short_hdmi;
            case AudioDeviceInfo.TYPE_BLUETOOTH_A2DP:
            case AudioDeviceInfo.TYPE_BLE_HEADSET:
            case AudioDeviceInfo.TYPE_BLE_SPEAKER:
            case AudioDeviceInfo.TYPE_HEARING_AID: return R.string.xd_audio_short_bluetooth;
            case AudioDeviceInfo.TYPE_USB_DEVICE:
            case AudioDeviceInfo.TYPE_USB_ACCESSORY:
            case AudioDeviceInfo.TYPE_USB_HEADSET: return R.string.xd_audio_short_usb;
            case AudioDeviceInfo.TYPE_WIRED_HEADSET:
            case AudioDeviceInfo.TYPE_WIRED_HEADPHONES: return R.string.xd_audio_short_wired;
            default: return R.string.xd_audio_short_other;
        }
    }

    private static String longName(Context c, int type) {
        switch (type) {
            case AudioDeviceInfo.TYPE_BUILTIN_SPEAKER: return c.getString(R.string.xd_audio_phone);
            case AudioDeviceInfo.TYPE_HDMI:
            case AudioDeviceInfo.TYPE_HDMI_ARC:
            case AudioDeviceInfo.TYPE_HDMI_EARC: return c.getString(R.string.xd_audio_hdmi);
            case AudioDeviceInfo.TYPE_BLUETOOTH_A2DP:
            case AudioDeviceInfo.TYPE_BLE_HEADSET:
            case AudioDeviceInfo.TYPE_BLE_SPEAKER:
            case AudioDeviceInfo.TYPE_HEARING_AID: return c.getString(R.string.xd_audio_bluetooth);
            case AudioDeviceInfo.TYPE_USB_DEVICE:
            case AudioDeviceInfo.TYPE_USB_ACCESSORY:
            case AudioDeviceInfo.TYPE_USB_HEADSET: return c.getString(R.string.xd_audio_usb);
            case AudioDeviceInfo.TYPE_WIRED_HEADSET:
            case AudioDeviceInfo.TYPE_WIRED_HEADPHONES: return c.getString(R.string.xd_audio_wired);
            default: return c.getString(R.string.xd_audio_other, type);
        }
    }

    /** 现在能选的设备，同一个设备只出现一次。 */
    List<Output> outputs() {
        ArrayList<Output> out = new ArrayList<>();
        AudioDeviceInfo[] devices = sinks;
        if (devices == null) devices = audio.getDevices(AudioManager.GET_DEVICES_OUTPUTS);
        for (AudioDeviceInfo d : devices) {
            if (!d.isSink() || !usable(d.getType())) continue;
            Output o = new Output(context, d);
            boolean seen = false;
            for (Output e : out) seen |= e.key.equals(o.key);
            if (!seen) out.add(o);
        }
        return out;
    }

    /**
     * 有线外接屏、无线显示、网页显示都用这一个设置：系统默认就是跟着屏幕（有线时系统一般给外接屏，无线和网页时是接收端），
     * 选了手机上在的设备（耳机、扬声器……）声音就留在那里。
     */
    boolean choosesPresentOutput() {
        return !selectedKey().isEmpty() && selectedOutput() != null;
    }

    /** 所有模式共用这一个设置。没选过就是系统默认。 */
    String selectedKey() {
        return prefs.getString(PREF_KEY, KEY_SYSTEM);
    }

    private static int typeOf(String key) {
        return Integer.parseInt(key.substring(0, key.indexOf('|')));
    }

    /** 选的设备，地址变了就按类型找；不在了返回 null。 */
    private <T> T match(String key, List<T> items, Matcher<T> m) {
        T sameType = null;
        for (T d : items) {
            if (m.key(d).equals(key)) return d;
            if (sameType == null && m.type(d) == typeOf(key)) sameType = d;
        }
        return sameType;
    }

    private interface Matcher<T> {
        String key(T item);
        int type(T item);
    }

    private static final Matcher<Output> OUTPUTS = new Matcher<Output>() {
        @Override public String key(Output o) { return o.key; }
        @Override public int type(Output o) { return o.type; }
    };

    Output selectedOutput() {
        return selectedKey().isEmpty() ? null : selectedOutput(outputs());
    }

    Output selectedOutput(List<Output> devices) {
        String k = selectedKey();
        return k.isEmpty() ? null : match(k, devices, OUTPUTS);
    }

    /** 在车机或无线显示上不按选择来，用系统默认。 */
    private Output activeOutput() {
        return isRemote() ? null : selectedOutput();
    }

    void setCar(boolean c) {
        setRemote(c, wireless);
    }

    /** The wireless display takes the whole system output, see WirelessDisplay. */
    void setWireless(boolean w) {
        setRemote(car, w);
    }

    private void setRemote(boolean c, boolean w) {
        if (c == car && w == wireless) return;
        car = c;
        wireless = w;
        wasMissing = isMissing();
        syncSystem();
        if (listener != null) listener.onOutputsChanged();
    }

    boolean isRemote() {
        return car || wireless;
    }

    boolean isCar() {
        return car;
    }

    boolean isWireless() {
        return wireless;
    }

    /** 选了设备但它现在不在。 */
    boolean isMissing() {
        return !isRemote() && !selectedKey().isEmpty() && selectedOutput() == null;
    }

    String shortLabel() {
        return shortLabel(wireless || car ? null : selectedOutput());
    }

    String shortLabel(Output o) {
        if (wireless) return context.getString(R.string.xd_audio_short_wireless);
        if (car) return context.getString(R.string.xd_audio_short_car);
        if (failed()) return context.getString(R.string.xd_audio_failed);
        return o != null ? o.shortLabel : context.getString(R.string.xd_audio_short_system);
    }

    String actualLabel(AudioDeviceInfo device) {
        return isRemote() ? shortLabel() : context.getString(shortName(device.getType()));
    }

    boolean failed() { return request != null && request.failed; }

    /** The device's own mixer buffer in frames (AudioManager's OUTPUT_FRAMES_PER_BUFFER), 0 when the system does not
     *  say: the audio track must hold one of those under the period in flight (AudioBuffer). */
    int nativeFrames() {
        try {
            return Integer.parseInt(audio.getProperty(AudioManager.PROPERTY_OUTPUT_FRAMES_PER_BUFFER));
        } catch (NullPointerException | NumberFormatException e) {
            return 0;
        }
    }

    void select(String key) {
        prefs.edit().putString(PREF_KEY, key).apply();
        wasMissing = isMissing();
        syncSystem();
        WirelessDisplay.get(context).updateSound();
        if (listener != null) listener.onOutputsChanged();
    }

    /** 注入服务可用了，能设系统路由。 */
    void attachInjector(IInjector i) {
        injector = i;
        setPending(false);
        syncSystem();
    }

    void detachInjector() {
        injector = null;
        setPending(false);
    }

    private void syncSystem() {
        Output choice = activeOutput();
        Request previous = request;
        Request next = new Request(choice == null ? null : choice.device, injector == null && !pending);
        request = next;
        if (previous != null && previous.failed && listener != null) listener.onOutputsChanged();
        if (injector != null) apply(next, injector, 1);
    }

    private void apply(Request r, IInjector service, int attempt) {
        r.accepted = 0;
        worker.execute(() -> {
            if (request != r) return;
            AudioDeviceInfo target = r.target;
            String error;
            try {
                error = service.setAudioOutput(target == null ? -1 : target.getType(),
                        target == null ? "" : target.getAddress());
            } catch (RemoteException | RuntimeException e) {
                error = context.getString(R.string.xd_injector_gone);
            }
            final String result = error;
            ui.post(() -> {
                if (request != r) return;
                if (result != null) {
                    fail(r, context.getString(R.string.xd_audio_cannot_switch, ShellText.localize(context, result)));
                } else if (target != null) {
                    r.accepted = attempt;
                    // Android reports the default media path, not an individual third-party track.
                    if (Build.VERSION.SDK_INT >= 33) ui.postDelayed(() -> verifyPolicy(r, attempt), 650);
                }
            });
        });
    }

    @androidx.annotation.RequiresApi(33)
    private void verifyPolicy(Request r, int attempt) {
        if (request != r || r.direct || r.accepted != attempt) return;
        worker.execute(() -> {
            if (request != r) return;
            try {
                AudioAttributes media = new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA).build();
                List<AudioDeviceInfo> devices = audio.getAudioDevicesForAttributes(media);
                if (devices.isEmpty()) return;
                for (AudioDeviceInfo d : devices) if (d.getId() == r.target.getId()) return;
                Log.w("xdesx", "media policy output " + devices.get(0).getType() + ", wanted " + r.target.getType());
                ui.post(() -> mismatch(r, attempt));
            } catch (RuntimeException e) {
                Log.w("xdesx", "media policy unavailable", e);
            }
        });
    }

    // Main thread. At most one extra system request per explicit choice or device change.
    private void mismatch(Request r, int attempt) {
        if (request != r || r.direct || injector == null || attempt != r.accepted) return;
        if (attempt == 1) {
            apply(r, injector, 2);
        } else {
            fail(r, context.getString(R.string.xd_audio_not_honoured));
        }
    }

    private void fail(Request r, String message) {
        if (request != r || r.failed) return;
        r.failed = true;
        r.direct = true;
        if (listener != null) {
            listener.onOutputsChanged();
            listener.onAudioMessage(message);
        }
    }

    /** One per playing track. Called only at the existing route checks, never per PCM buffer. */
    public final class Playback {
        private Request seen;
        private boolean direct;
        private int misses, observedAttempt;

        public void check(AudioTrack track, AudioDeviceInfo actual) {
            Request r = request;
            boolean local = r.direct;
            AudioDeviceInfo target = r.target;
            int attempt = r.accepted;
            if (r != seen || local != direct) {
                observedAttempt = attempt;
                seen = r;
                direct = local;
                misses = 0;
                AudioDeviceInfo wanted = local ? target : null;
                if (wanted != null || track.getPreferredDevice() != null) track.setPreferredDevice(wanted);
                return;
            }
            if (attempt != observedAttempt) {
                observedAttempt = attempt;
                misses = 0;
            }
            if ((!local && attempt == 0) || target == null || actual == null || actual.getId() == target.getId()) {
                misses = 0;
                return;
            }
            if (misses >= (local ? 6 : 3) || ++misses % 3 != 0) return;
            Log.w("xdesx", "track output " + actual.getType() + ", wanted " + target.getType());
            if (!local) {
                ui.post(() -> mismatch(r, attempt));
            } else if (misses == 3) {
                track.setPreferredDevice(null);
                track.setPreferredDevice(target);
            } else {
                ui.post(() -> fail(r, context.getString(R.string.xd_audio_not_honoured)));
            }
        }
    }

    public boolean usesSystemOutput() {
        Request current=request;
        return current==null || current.target==null;
    }

    public Playback playback(AudioTrack track) {
        Playback playback = new Playback();
        playback.check(track, null);
        return playback;
    }
}
