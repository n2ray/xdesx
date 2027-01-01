package com.termux.x11;

import android.content.*;
import android.net.*;
import android.net.wifi.WifiManager;
import android.media.AudioManager;
import android.os.*;
import android.text.format.DateFormat;
import android.util.Log;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.*;
import java.util.Date;
import java.util.Locale;

/** Android owns the display profile and status. The Bionic panel watches one private file. */
final class XdesxPanelState {
    private final Context context;
    private final ConnectivityManager network;
    private final XdesxPanelNetwork indicators;
    private final AudioManager audio;
    private final android.database.ContentObserver volumeObserver = new android.database.ContentObserver(
            new Handler(Looper.getMainLooper())) {
        @Override public void onChange(boolean selfChange) { schedule(false); }
        @Override public void onChange(boolean selfChange, android.net.Uri uri) {
            // Observe the whole table for per-device volume keys, but skip unrelated auto-brightness updates.
            String key = uri == null ? null : uri.getLastPathSegment();
            if (android.provider.Settings.System.SCREEN_BRIGHTNESS.equals(key)
                    || android.provider.Settings.System.SCREEN_BRIGHTNESS_MODE.equals(key)) return;
            schedule(false);
        }
    };
    private final Handler main = new Handler(Looper.getMainLooper());
    private final SharedPreferences prefs;
    private final File dir;
    private String profile = "";
    private String battery = "电量未知", previous = "";
    int mouseSpeed,padSpeed,limit,opened,returnSequence,bringBackSequence;
    boolean reverse,remember;
    String layoutKey="default";
    int language, appearance;
    int rotation = -1; // Only offered on a wired display with a connected controller.
    int scale = 100, render = 100;
    /** How far the panel's ends stay inside the X screen so its icons clear the phone's rounded corners, in X
     *  pixels: 0 where no corner is over them (XdesxActivity.panelEnds). */
    int endLeft, endRight;
    int fps; // frame rate limit of the current screen, 0 for none
    /** How the X desktop is scaled up to the screen below render 100: 0 smooth, 1 sharp (Catmull-Rom), 2 FSR (EASU),
     *  3 pixel (nearest). Per screen, like render. */
    int filter = DEFAULT_FILTER;
    static final int DEFAULT_FILTER = 1;
    private boolean closed;

    private final Runnable regionChanged;

    private final Runnable keyboardChanged;

    XdesxPanelState(Context context, Runnable regionChanged,Runnable keyboardChanged) {
        this.keyboardChanged=keyboardChanged;
        this.regionChanged = regionChanged;
        this.context = context;
        dir = new File(context.getFilesDir(), "xd/run");
        dir.mkdirs();
        prefs = context.getSharedPreferences("xdesx-panel", Context.MODE_PRIVATE);
        language=prefs.getInt("language",0);
        appearance=prefs.getInt("appearance",0);
        mouseSpeed=prefs.getInt("mouse",100);
        padSpeed=prefs.getInt("pad",100);
        limit=prefs.getInt("limit",3);
        reverse=prefs.getBoolean("reverse",false);
        remember=prefs.getBoolean("remember",true);
        audio = context.getSystemService(AudioManager.class);
        network = context.getSystemService(ConnectivityManager.class);
        indicators = new XdesxPanelNetwork(context, network);
        IntentFilter events = new IntentFilter(Intent.ACTION_BATTERY_CHANGED);
        events.addAction(Intent.ACTION_TIME_TICK);
        events.addAction(Intent.ACTION_TIME_CHANGED);
        events.addAction(Intent.ACTION_TIMEZONE_CHANGED);
        events.addAction(Intent.ACTION_LOCALE_CHANGED);
        events.addAction(Intent.ACTION_CONFIGURATION_CHANGED);
        events.addAction(WifiManager.RSSI_CHANGED_ACTION);
        context.registerReceiver(receiver, events);
        context.getContentResolver().registerContentObserver(android.provider.Settings.System.CONTENT_URI,
                true, volumeObserver);
        network.registerDefaultNetworkCallback(callback, main);
        context.getContentResolver().registerContentObserver(android.provider.Settings.Secure.getUriFor(
                android.provider.Settings.Secure.DEFAULT_INPUT_METHOD), false, imeObserver);
        context.getContentResolver().registerContentObserver(android.provider.Settings.Secure.getUriFor(
                android.provider.Settings.Secure.ENABLED_INPUT_METHODS), false, imeObserver);
        context.getContentResolver().registerContentObserver(android.provider.Settings.Secure.getUriFor(
                "selected_input_method_subtype"), false, imeObserver);
        refreshIme();
    }
    private String imeName = "";
    private final android.database.ContentObserver imeObserver = new android.database.ContentObserver(main) {
        @Override public void onChange(boolean selfChange) { refreshIme(); schedule(false); keyboardChanged.run(); }
    };
    private void refreshIme() {
        String id = android.provider.Settings.Secure.getString(context.getContentResolver(),
                android.provider.Settings.Secure.DEFAULT_INPUT_METHOD);
        imeName = "";
        android.view.inputmethod.InputMethodManager manager =
                context.getSystemService(android.view.inputmethod.InputMethodManager.class);
        StringBuilder rows = new StringBuilder();
        for (android.view.inputmethod.InputMethodInfo info : manager.getEnabledInputMethodList()) {
            String label = info.loadLabel(context.getPackageManager()).toString().replaceAll("[\\t\\r\\n]", " ");
            String key = imeKey(info.getId());
            boolean selected = info.getId().equals(id);
            if (selected) imeName = label;
            rows.append(key).append('\t').append(selected ? "1" : "0").append('\t').append(label).append('\n');
        }
        try {
            Path tmp = new File(dir,"ime-list.tmp").toPath();
            Files.write(tmp,rows.toString().getBytes(StandardCharsets.UTF_8));
            Files.move(tmp,new File(dir,"ime-list").toPath(),StandardCopyOption.ATOMIC_MOVE,StandardCopyOption.REPLACE_EXISTING);
        } catch (IOException e) { Log.w("XDesX","input method list",e); }
    }

    static String imeKey(String id) {
        return java.util.UUID.nameUUIDFromBytes(id.getBytes(StandardCharsets.UTF_8)).toString().replace("-", "");
    }
    /** The phone desktop is two screens, one per orientation, and the car one more; an external screen is
     *  ScreenProfiles.wiredKey. Before, the phone and the car shared PHONE. */
    static final String PHONE = "phone-desktop", PHONE_PORTRAIT = "phone-portrait", PHONE_LANDSCAPE = "phone-landscape",
            CAR = "car";

    /**
     * UI size (X DPI 96 x scale) and render % (X pixels = screen x render). The UI sizes are the ones Chrome and
     * Electron draw best (1.25, 1.5, 1.75, 2); render 67 is 1.5x (cleaner than 75's 1.33x), 50 an exact 2x drawn with
     * nearest sampling (XdesxActivity.applyDisplay). Every fullscreen (Android app, Mac, X) follows the same pair.
     */
    static final int[] SCALES = {100, 125, 150, 175, 200, 250, 300}, RENDERS = {100, 67, 50};
    static final int DEFAULT_SCALE = 100;
    /** The phone's own screens: 2.5x at 50% (owner, 7 December: 2x read small next to Android's ~3.25x). */
    static final int PHONE_SCALE = 125;
    static int defaultScale(String key) {
        return key.equals(PHONE_PORTRAIT) || key.equals(PHONE_LANDSCAPE) || key.equals(PHONE) ? PHONE_SCALE : DEFAULT_SCALE;
    }
    /** The phone's own screens 2x at 50% (sharp at 520 ppi, a quarter of the pixels); others their native pixels. */
    static int defaultRender(String key) {
        return key.equals(PHONE_PORTRAIT) || key.equals(PHONE_LANDSCAPE) || key.equals(PHONE) ? 50 : 100;
    }
    static boolean valid(int[] values, int v) {
        for (int x : values) if (x == v) return true;
        return false;
    }

    /** Loads the render and UI size of screen key, saved by save(). False if it already was the screen. */
    boolean screen(String key) {
        if (key.equals(profile)) return false;
        profile = key;
        // Not a wired key: one of the phone's screens. Their values start from the single phone value of before.
        boolean phone = key.equals(PHONE_PORTRAIT) || key.equals(PHONE_LANDSCAPE) || key.equals(CAR);
        String shared = phone ? PHONE : key; // an external screen's key is "w:" (uniqueId) or "r:" (name and size)
        // Every screen remembers its own window frames (panel-layout.h); a change of this key is the switch. An
        // external screen's stays what it was; the phone's screens start empty (before, they shared PHONE's).
        layoutKey=java.util.UUID.nameUUIDFromBytes(key.getBytes(StandardCharsets.UTF_8)).toString();
        scale = prefs.getInt(key + "/scale", prefs.getInt(shared + "/scale", defaultScale(key)));
        render = prefs.getInt(key + "/render", prefs.getInt(shared + "/render", defaultRender(key)));
        // Values of an earlier set (133, 167, 75): the defaults again (owner, 7 December: no carrying over)
        if (!valid(SCALES, scale)) scale = defaultScale(key);
        if (!valid(RENDERS, render)) render = defaultRender(key);
        filter = prefs.getInt(key + "/filter", DEFAULT_FILTER);
        if (filter < 0 || filter > 3) filter = DEFAULT_FILTER;
        // The phone's own screens default to 60 (the panel may drop to 60 Hz), the car to what it always had, an
        // external screen to none: it shows the display's own rate.
        fps = prefs.getInt(key + "/fps", key.equals(CAR) ? (int) AppSession.CAR_REFRESH_HZ : phone ? 60 : 0);
        publish();
        return true;
    }
    void saveOptions() {
        prefs.edit().putInt("language",language).putInt("appearance",appearance).putInt("mouse",mouseSpeed).putInt("pad",padSpeed).putInt("limit",limit)
            .putBoolean("reverse",reverse).putBoolean("remember",remember).apply();
        publish();
    }
    void save() {
        prefs.edit().putInt(profile + "/scale", scale).putInt(profile + "/render", render).putInt(profile + "/fps", fps).putInt(profile + "/filter", filter).apply();
        publish();
    }
    private final BroadcastReceiver receiver = new BroadcastReceiver() {
        @Override public void onReceive(Context c, Intent i) {
            if (Intent.ACTION_BATTERY_CHANGED.equals(i.getAction())) {
                int level = i.getIntExtra(BatteryManager.EXTRA_LEVEL,-1);
                int max = i.getIntExtra(BatteryManager.EXTRA_SCALE,100);
                boolean charging = i.getIntExtra(BatteryManager.EXTRA_PLUGGED,0) != 0;
                String next = level < 0 || max <= 0 ? "电量未知" :
                    (charging ? "充电 " : "电量 ") + Math.round(100f*level/max) + "%";
                // Temperature and current can change repeatedly within one displayed percent.
                if (battery.equals(next) && !previous.isEmpty()) return;
                battery = next;
            }
            if (Intent.ACTION_TIMEZONE_CHANGED.equals(i.getAction()) || Intent.ACTION_LOCALE_CHANGED.equals(i.getAction())) {
                dateLocale = null;
                regionChanged.run();
            }
            // The minute tick also refreshes routes behind a VPN whose default network stayed put.
            schedule(!Intent.ACTION_BATTERY_CHANGED.equals(i.getAction()));
        }
    };
    private final ConnectivityManager.NetworkCallback callback = new ConnectivityManager.NetworkCallback() {
        @Override public void onCapabilitiesChanged(Network n, NetworkCapabilities c) { schedule(true); }
        @Override public void onLinkPropertiesChanged(Network n, LinkProperties links) { schedule(true); }
        @Override public void onLost(Network n) { schedule(true); }
    };
    boolean onWifi() {
        NetworkCapabilities caps = network.getNetworkCapabilities(network.getActiveNetwork());
        return caps != null && caps.hasTransport(NetworkCapabilities.TRANSPORT_WIFI);
    }

    void mediaVolume(int index) {
        if (index < 0 || index > audio.getStreamMaxVolume(AudioManager.STREAM_MUSIC) || audio.isVolumeFixed()) return;
        audio.setStreamVolume(AudioManager.STREAM_MUSIC, index, 0);
        schedule(false);
    }
    Locale locale() { return languageLocale(language); }
    static Locale languageLocale(int language) { return language==1 ? Locale.ENGLISH : language==2 ? Locale.SIMPLIFIED_CHINESE : language==3 ? Locale.TRADITIONAL_CHINESE : android.content.res.Resources.getSystem().getConfiguration().getLocales().get(0); }
    boolean isDark() { return Style.usesDark(context, appearance); }

    /** The room the panel's two ends need to clear the phone's rounded corners (X pixels, 0 for none). */
    void panelEnds(int left,int right) {
        if (left==endLeft && right==endRight) return;
        Log.i("XDesX","panel ends "+left+"/"+right+" X px: rounded corners");
        endLeft=left; endRight=right;
        writeState();
    }

    // Callbacks share the main looper. Collapse a burst into one sample, without deferring
    // explicit profile changes: the desktop reads panel-state during startup.
    private boolean networkChanged = true, pending;
    private Locale dateLocale;
    private java.text.DateFormat day;
    private final Runnable flush = this::writeState;

    private void schedule(boolean refreshNetwork) {
        if (closed) return;
        networkChanged |= refreshNetwork;
        if (!pending) pending = main.post(flush);
    }

    void publish() {
        networkChanged = true;
        writeState();
    }

    private String outputInfo = "";
    void outputDetached() {
        if (outputInfo.isEmpty()) return;
        outputInfo="";
        publish();
    }
    void output(String name,int width,int height,int hz) {
        String title = name == null ? "" : name.replaceAll("[\r\n\t]", " ").trim();
        String next = title + "\t" + width + " × " + height + (hz > 0 ? " · " + hz + " Hz" : "");
        if (!outputInfo.equals(next)) {
            outputInfo = next;
            schedule(false);
        }
    }

    // Audio labels and short-lived indices only. Do not enumerate on volume ticks.
    private String routeLabels = "";
    private int routeGeneration;
    private final java.util.List<String> routeKeys = new java.util.ArrayList<>();

    void outputsChanged() {
        if (!closed && !routeLabels.isEmpty()) audioAction("audio-list");
    }

    void audioAction(String action) {
        if (closed) return;
        AudioRoute route = AudioRoute.get(context);
        if (!"audio-list".equals(action)) {
            String[] parts = action.split("-");
            if (parts.length != 3) return;
            int index;
            try {
                index = Integer.parseInt(parts[2]);
                if (Integer.parseInt(parts[1]) != routeGeneration) index = -1;
            } catch (NumberFormatException ignored) { return; }
            if (index >= 0 && index < routeKeys.size()) {
                String key = routeKeys.get(index);
                if (key.isEmpty() || route.outputs().stream().anyMatch(o -> key.equals(o.key))) {
                    route.select(key); // onOutputsChanged publishes the new selection
                    return;
                }
            }
        }
        java.util.List<String> previousKeys = new java.util.ArrayList<>(routeKeys);
        routeKeys.clear();
        routeKeys.add(AudioRoute.KEY_SYSTEM);
        java.util.List<AudioRoute.Output> devices = route.outputs();
        AudioRoute.Output selected = route.selectedOutput(devices);
        int active = route.selectedKey().isEmpty() ? 0 : -1;
        StringBuilder labels = new StringBuilder();
        for (AudioRoute.Output output : devices) {
            if (selected != null && selected.key.equals(output.key)) active = routeKeys.size();
            routeKeys.add(output.key);
            labels.append('\t').append(output.label.replaceAll("[\\r\\n\\t]", " "));
        }
        if (route.failed()) active = -2; // No checked row, allow retrying the same device.
        String snapshot = active + "\t" + route.shortLabel(selected).replaceAll("[\\r\\n\\t]", " ") + labels;
        if (!previousKeys.equals(routeKeys) || !snapshot.equals(routeLabels) || !"audio-list".equals(action)) {
            routeLabels = snapshot;
            routeGeneration = routeGeneration == Integer.MAX_VALUE ? 1 : routeGeneration + 1;
            schedule(false);
        }
    }

    void clockFormat(int mode) {
        if(mode<0 || mode>2)return;
        prefs.edit().putInt("clock-format",mode).apply();
        schedule(false);
    }
    private void writeState() {
        if (closed) return;
        if (pending) {
            main.removeCallbacks(flush);
            pending = false;
        }
        Date now = new Date();
        Locale locale = locale();
        boolean traditional = locale.getScript().equals("Hant") || java.util.Arrays.asList("TW","HK","MO").contains(locale.getCountry());
        int effectiveLanguage = locale.getLanguage().equals("zh") ? (traditional?3:2) : 1;
        boolean dark = isDark();
        if (!locale.equals(dateLocale)) {
            dateLocale = locale;
            day = new java.text.SimpleDateFormat(DateFormat.getBestDateTimePattern(locale,"MMMdEEE"),locale);
        }
        String date = day.format(now);
        indicators.refresh(effectiveLanguage, networkChanged);
        networkChanged = false;
        int max = audio.getStreamMaxVolume(AudioManager.STREAM_MUSIC);
        int volume = audio.getStreamVolume(AudioManager.STREAM_MUSIC);
        String power = battery;
        if (effectiveLanguage==1) power=power.replace("充电","Charging").replace("电量未知","Battery unavailable").replace("电量","Battery");
        if (effectiveLanguage==3) power=power.replace("电","電");
        int clockFormat=prefs.getInt("clock-format",0);
        java.text.DateFormat clock=clockFormat==0 ? DateFormat.getTimeFormat(context) :
            new java.text.SimpleDateFormat(clockFormat==1?"HH:mm":"h:mm a",locale);
        // Keep the retired tracking slot at 1 so rotation and subsequent fields stay aligned.
        String state = scale+"\n"+render+"\n"+indicators.connection+"     "+battery+"     "+date+"\t"+
            clock.format(now)+"\n"+mouseSpeed+" "+padSpeed+" "+limit+" "+(reverse?1:0)+" "+(remember?1:0)+" "+opened+" "+returnSequence+" "+language+" "+effectiveLanguage+" "+appearance+" "+(dark?1:0)+" 1 "+rotation+" "+fps+" "+filter+" "+clockFormat+" "+bringBackSequence+"\n"+layoutKey+"\n"+indicators.tooltip+"\n"+imeName.replaceAll("[\r\n]"," ")+"\n"+Style.desktopPalette+"\n"+indicators.bars+" "+volume+" "+max+" "+(audio.isVolumeFixed()?1:0)+"\n"+power;
        // Insets keep their 1.1.2 position. Optional output labels follow.
        java.util.Calendar local = day.getCalendar();
        state += "\n" + endLeft + " " + endRight + " " + local.get(java.util.Calendar.YEAR)
                + " " + (local.get(java.util.Calendar.MONTH)+1) + " " + local.get(java.util.Calendar.DAY_OF_MONTH) + "\t" + outputInfo;
        if (!routeLabels.isEmpty()) state += "\n" + routeGeneration + "\t" + routeLabels;
        if (state.equals(previous)) return;
        Path tmp = new File(dir,"panel-state.tmp").toPath();
        try {
            Files.write(tmp,state.getBytes(StandardCharsets.UTF_8));
            Files.move(tmp,new File(dir,"panel-state").toPath(),StandardCopyOption.ATOMIC_MOVE,StandardCopyOption.REPLACE_EXISTING);
            previous = state;
        } catch(IOException e) { Log.w("XDesX","panel status",e); }
    }
    void close() {
        closed = true;
        main.removeCallbacks(flush);
        context.getContentResolver().unregisterContentObserver(imeObserver);
        context.getContentResolver().unregisterContentObserver(volumeObserver);
        context.unregisterReceiver(receiver);
        network.unregisterNetworkCallback(callback);
    }
}
