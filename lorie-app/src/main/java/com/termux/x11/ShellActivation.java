package com.termux.x11;

import android.Manifest;
import android.content.BroadcastReceiver;
import android.content.ContentResolver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.ServiceConnection;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.net.ConnectivityManager;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.os.Bundle;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.RemoteException;
import android.provider.Settings;
import android.util.Log;
import com.termux.x11.app.R;
import io.github.muntashirakon.adb.AdbPairingRequiredException;
import io.github.muntashirakon.adb.AdbStream;
import io.github.muntashirakon.adb.AdbTlsProbe;
import io.github.muntashirakon.adb.android.AdbMdns;
import java.io.IOException;
import java.net.ConnectException;
import java.net.InetSocketAddress;
import java.net.Socket;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.TimeUnit;
import java.util.function.Consumer;

/**
 * Gets an injector without Shizuku: pairs with this device's own adbd once, then starts ShellServer as the shell user
 * whenever xdesx opens and none is running. adbd is reached over wireless debugging, whose port it announces while it is
 * on; when nothing is announced, the loopback range is scanned for the TLS handshake only adbd makes. Only ever
 * writes adb_wifi_enabled, and turns it off again when it was xdesx that turned it on. It leaves adb_enabled and
 * adb_allowed_connection_time alone: changing those would affect every paired device, and the user did not choose that.
 *
 * Every decision of a start is one line under XdesxShell, so a phone that does not come back says why:
 * "adb logcat -d -s XdesxShell".
 *
 * Whether the key is there decides if a start is attempted, never a remembered "paired": an app update, a reboot or an
 * adbd that restarted says nothing about the key, and only a refused connection does. That is also why a refusal does not
 * throw the key away — the next start simply tries again.
 */
final class ShellActivation {
    private static final String TAG = "XdesxShell";
    private static final String PREFS = "shell_activation", PREF_PORT = "knock_port";
    /** adbd's certificate when it last started the server, and the boot it was in: adbd makes a new key when it starts. */
    private static final String PREF_ADBD = "adbd_cert", PREF_ADBD_BOOT = "adbd_cert_boot";
    /** xdesx turned wireless debugging on and has not turned it off again yet. Kept in case the app dies in between. */
    private static final String PREF_WIRELESS_OURS = "wireless_enabled_by_xdesx";
    private static final String SETTING_WIRELESS = "adb_wifi_enabled";
    private static final String LOOPBACK = "127.0.0.1";
    private static final String STARTED_MARKER = "xdesk_started";
    private static final int KNOCK_TIMEOUT_MS = 300;
    private static final int PROBE_TIMEOUT_MS = 2000;
    /** How long a running server gets to answer a knock. */
    private static final long ANSWER_WAIT_MS = 1500;
    /** app_process loading this APK without compiled code takes a while. */
    private static final long SERVER_START_WAIT_MS = 30000, KNOCK_EVERY_MS = 1000;
    /** After an update the old server starts the new one, see ShellServer.handOver. It notices the update within 5 s. */
    private static final long JUST_UPDATED_MS = 60000, HAND_OVER_WAIT_MS = 10000;
    private static final long SHELL_COMMAND_WAIT_MS = 8000, SHELL_POLL_MS = 50;
    private static final long SETTING_SETTLE_MS = 1500, FIND_PORT_MS = 4000, FIND_PORT_AFTER_ENABLE_MS = 8000;
    private static final int SCAN_FIRST_PORT = 30000, SCAN_LAST_PORT = 60999, SCAN_THREADS = 16, SCAN_TIMEOUT_MS = 100, SCAN_MAX_TRIES = 4;
    private static final long SCAN_WAIT_S = 20;

    private static ShellActivation instance;

    static synchronized ShellActivation get(Context c) {
        if (instance == null) instance = new ShellActivation(c.getApplicationContext());
        return instance;
    }

    /** Tied to the APK's install time, so an update never talks to an old injector. */
    static int installVersion(Context c) {
        try {
            return ShellServer.installVersion(c.getPackageManager().getPackageInfo(c.getPackageName(), 0));
        } catch (PackageManager.NameNotFoundException e) {
            return 1;
        }
    }

    private final Context context;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private final SharedPreferences prefs;
    private final int version;
    /** Starting and pairing, one at a time. Binder calls that must not wait for them have their own threads. */
    private final ExecutorService worker = Executors.newSingleThreadExecutor();
    private final Object serverChanged = new Object();
    private volatile IShellServer server;
    private volatile boolean starting, pairing, pairingLost;
    /** A server from before an update answered and is being replaced by its own successor. */
    private volatile boolean handingOver;
    /** The user stopped the server in the settings: only a request of theirs starts it again, see startByUser. */
    private volatile boolean stoppedByUser;
    private volatile ActivationProblem problem;
    private volatile boolean discoveryBlocked;

    static boolean networkAllowed(Context context) {
        return android.os.Build.VERSION.SDK_INT < 37 || context.getApplicationInfo().targetSdkVersion < 37
                || context.checkSelfPermission(android.Manifest.permission.ACCESS_LOCAL_NETWORK)
                    == android.content.pm.PackageManager.PERMISSION_GRANTED;
    }

    boolean discoveryBlocked() { return discoveryBlocked; }
    private volatile int pairingPort;
    private Runnable listener;
    private ShellAdb adb;
    /** Told when the server dies. Main thread. */
    private ServiceConnection sessionUser;

    /**
     * Exported, because a broadcast from another uid does not reach a receiver that is not. The permission is what keeps
     * everybody but the shell user out, see ShellServer.
     */
    private final BroadcastReceiver binderReceiver = new BroadcastReceiver() {
        @Override public void onReceive(Context c, Intent intent) {
            Bundle bundle = intent.getBundleExtra(ShellServer.EXTRA_BINDER);
            final IBinder binder = bundle != null ? bundle.getBinder(ShellServer.EXTRA_BINDER) : null;
            final int port = intent.getIntExtra(ShellServer.EXTRA_PORT, 0);
            if (binder != null) new Thread(() -> adopt(binder, port), "xdesk-shell-adopt").start();
        }
    };

    private ShellActivation(Context c) {
        context = c;
        prefs = c.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
        version = installVersion(c);
        c.registerReceiver(binderReceiver, new IntentFilter(ShellServer.ACTION_BINDER), ShellServer.BINDER_PERMISSION, null,
                android.os.Build.VERSION.SDK_INT >= 33 ? Context.RECEIVER_EXPORTED : 0);
    }

    void setListener(Runnable l) {
        listener = l;
    }

    boolean hasKey() { return ShellAdb.hasKey(context); }
    /** Not any more once the user stopped it, even before it is gone. */
    boolean isRunning() { return server != null && !stoppedByUser; }
    boolean isStarting() { return starting; }
    boolean isPairing() { return pairing; }
    /** adbd refused the key, so only a pairing can help. Cleared again by the next start that works. */
    boolean pairingLost() { return pairingLost; }
    /** What the user has to do before it can start, or null. */
    ActivationProblem problem() { return problem; }
    /** From the pairing service's search, 0 when nothing is found. */
    int pairingPort() { return pairingPort; }

    void setPairingPort(int port) {
        pairingPort = port;
        changed();
    }

    /** Main thread. Starts the server when the key is there and none is running. Says what happened through the listener. */
    void start() {
        if (stoppedByUser) { Log.i(TAG, "start: the user stopped the server, only they start it again"); return; }
        if (!hasKey()) { Log.i(TAG, "start: no key yet, pairing comes first"); return; }
        if (isRunning()) { Log.i(TAG, "start: the server is already running"); return; }
        if (starting) { Log.i(TAG, "start: a start is already under way"); return; }
        if (pairing) { Log.i(TAG, "start: pairing right now"); return; }
        starting = true;
        problem = null;
        worker.execute(this::runStart);
    }

    /** Main thread. A fresh attempt: the user may have fixed what the last one complained about. */
    void retry() {
        problem = null;
        start();
    }

    /** Main thread. The user asked for it: also after they stopped the server. */
    void startByUser() {
        stoppedByUser = false;
        retry();
    }

    boolean isStoppedByUser() { return stoppedByUser; }

    /**
     * Main thread. Ends the server, and xdesx does not start it again by itself until the user asks, see startByUser. The
     * server ends its session first, so nothing stays grabbed or routed. Its death comes through lost() as any other.
     */
    void stopServer() {
        stoppedByUser = true;
        problem = null;
        final IShellServer s = server;
        if (s != null) new Thread(() -> {
            try {
                s.exit();
            } catch (RemoteException expected) {
                // exit() never answers
            }
        }, "xdesk-shell-exit").start();
        changed();
    }

    /**
     * Main thread.
     *
     * @param done gets null, or why pairing failed, on the main thread after the start attempt.
     *             A successful pairing can still have a separate activation problem.
     */
    void pair(final int port, final String code, final Consumer<String> done) {
        if (pairing) return;
        pairing = true;
        stoppedByUser = false;
        changed();
        worker.execute(() -> {
            final String error = runPair(port, code);
            if (error == null) {
                pairingLost = false;
                problem = null;
                if (!isRunning()) {
                    starting = true;
                    runStart();
                }
            }
            ui.post(() -> {
                pairing = false;
                done.accept(error);
                if (error == null) context.stopService(new Intent(context, PairingService.class));
                changed();
            });
        });
    }

    /** Main thread. A new session on the running server, answered on c. Without a server c hears nothing. */
    void openSession(final ServiceConnection c) {
        sessionUser = c;
        open(c, false);
    }

    /**
     * One command as the shell user, through the running built-in server: the only route to the settings only the shell
     * may write (device_config). Blocking — call it off the main thread. Null when no server is running (Shizuku users,
     * or a phone whose adb pairing is off): the caller then offers the system screen instead.
     */
    String execAsShell(String command) {
        final IShellServer s = server;
        if (s == null) return null;
        try {
            return s.run(command);
        } catch (android.os.RemoteException | RuntimeException e) {
            // An older server (another APK): the method is there since this build only
            Log.w(TAG, "shell command", e);
            return null;
        }
    }

    android.os.ParcelFileDescriptor openInterface() throws RemoteException {
        IShellServer current = server;
        return current != null && !stoppedByUser ? current.openInterface() : null;
    }

    /** The wireless display's session, next to the app session: its end and the server's death are its owner's business. */
    void openWirelessSession(final ServiceConnection c) {
        open(c, true);
    }

    /**
     * The split-stage prototype's session (SplitStageActivity), next to the app and wireless ones. Like the wireless
     * session it does not take sessionUser: its end and the server's death are its owner's business.
     */
    void openSplitSession(final ServiceConnection c) {
        final IShellServer s = server;
        if (s == null) { ui.post(() -> c.onServiceDisconnected(null)); return; }
        new Thread(() -> {
            try {
                final IBinder injector = s.newSplitSession().asBinder();
                ui.post(() -> c.onServiceConnected(null, injector));
            } catch (RemoteException | RuntimeException e) {
                Log.w(TAG, "split session", e);
                ui.post(() -> c.onServiceDisconnected(null));
            }
        }, "xdesk-shell-split").start();
    }

    private void open(final ServiceConnection c, final boolean wireless) {
        final IShellServer s = server;
        if (s == null) return;
        new Thread(() -> {
            try {
                final IBinder injector = (wireless ? s.newWirelessSession() : s.newSession()).asBinder();
                ui.post(() -> c.onServiceConnected(null, injector));
            } catch (RemoteException | RuntimeException e) {
                Log.w(TAG, "new session", e);
            }
        }, "xdesk-shell-session").start();
    }

    /** Main thread. The session is over, so the death of the server is nothing to report. */
    void closeSession() {
        sessionUser = null;
    }

    private void changed() {
        ui.post(() -> {
            if (listener != null) listener.run();
        });
    }

    /**
     * Any thread. Takes the server's Binder, or ends a server from an earlier install.
     *
     * @param port where the server answers knocks, 0 when it did not say. It picks the port itself, so no app can take it first
     */
    private void adopt(final IBinder binder, int port) {
        IShellServer current = server;
        if (current != null && current.asBinder() == binder) return;
        final IShellServer s = IShellServer.Stub.asInterface(binder);
        try {
            if (s.version() != version) {
                Log.i(TAG, "ending a server of another install");
                handingOver = true;
                s.exit();
                return;
            }
            binder.linkToDeath(() -> lost(s), 0);
        } catch (RemoteException e) {
            return;  // an exit() always ends up here too
        }
        if (port > 0) prefs.edit().putInt(PREF_PORT, port).apply();
        server = s;
        problem = null;
        synchronized (serverChanged) {
            serverChanged.notifyAll();
        }
        changed();
    }

    private void lost(IShellServer s) {
        Log.i(TAG, "server died");
        ui.post(() -> {
            if (server != s) return;
            server = null;
            ServiceConnection c = sessionUser;
            sessionUser = null;
            if (c != null) c.onServiceDisconnected(null);
            changed();
        });
    }

    // --- Worker thread ---

    private void runStart() {
        ActivationProblem result;
        try {
            result = tryStart();
        } catch (InterruptedException e) {
            result = failure(R.string.xd_shell_interrupted);
        } finally {
            restoreWireless();
        }
        if (!isRunning() && !stoppedByUser) {
            problem = result;
            Log.i(TAG, "start: no server" + (result == null ? ", the key was refused" : ": " + result.message));
        }
        // Observers must see the completed attempt's result before they can retry.
        starting = false;
        changed();
    }

    private ActivationProblem failure(int message) {
        return new ActivationProblem(context.getString(message));
    }

    /** Returns what the user should know when there is still no server, or null. */
    private ActivationProblem tryStart() throws InterruptedException {
        discoveryBlocked = false;
        Log.i(TAG, "start: looking for adbd — wireless debugging " + (wirelessOn() ? "on" : "off")
            + ", Wi-Fi " + (wifiConnected() ? "connected" : "not connected"));
        int oldPort = prefs.getInt(PREF_PORT, 0);
        if (oldPort > 0) {
            Log.i(TAG, "start: knocking at " + oldPort);
            if (knock(oldPort) && awaitServer(oldPort, ANSWER_WAIT_MS)) return null;
            if (handingOver || Math.abs(System.currentTimeMillis() / 1000 - version) < JUST_UPDATED_MS / 1000) {
                Log.i(TAG, "start: xdesx was updated, waiting for its new server");
                if (awaitServer(oldPort, HAND_OVER_WAIT_MS)) return null;
                handingOver = false;
            }
            Log.i(TAG, "start: nothing answers at " + oldPort + " any more");
            // No server of ours there: it ended, or something else has the port now
            prefs.edit().remove(PREF_PORT).apply();
        }

        // adbd takes the key xdesx has, and a refusal from it is about the key. Wireless debugging announces its port
        // only while it is on, so a start on a phone with it off has to wake it first.
        // The loopback server above may already be alive. Only discovery needs LAN permission.
        if (!networkAllowed(context)) {
            discoveryBlocked = true;
            return failure(R.string.xu_local_network_required);
        }
        List<Integer> ports = adbdPorts(FIND_PORT_MS);
        if (ports.isEmpty() && !wirelessOn()) {
            Log.i(TAG, "start: wireless debugging is off, turning it on");
            String why = turnWirelessOn();
            if (why != null) {
                Log.i(TAG, "start: wireless debugging cannot be turned on: " + why);
                return new ActivationProblem(why);
            }
            ports = adbdPorts(FIND_PORT_AFTER_ENABLE_MS);
        }
        final boolean found = !ports.isEmpty();
        if (!found) {
            ports = openLoopbackPorts();
            Log.i(TAG, "start: nothing announced itself, " + ports.size() + " loopback ports answer");
        }
        ports.remove(Integer.valueOf(oldPort));
        Log.i(TAG, "start: trying " + ports);
        boolean reachedTls = false;
        String failure = null;
        for (int candidate : ports.subList(0, Math.min(ports.size(), SCAN_MAX_TRIES))) {
            // Verify continuity across the probe and the authenticated connection.
            AdbTlsProbe.Peer peer;
            try {
                peer = AdbTlsProbe.probe(candidate, ShellAdb.API, PROBE_TIMEOUT_MS);
                reachedTls = true;
            } catch (IOException e) {
                Log.i(TAG, "port " + candidate + " is not adbd over TLS: " + e.getMessage());
                failure = context.getString(R.string.xd_shell_cannot_connect);
                continue;
            }
            try {
                ShellAdb a = adb();
                if (a.connect(candidate, peer)) {
                    Log.i(TAG, "start: adbd on " + candidate + " took the key, starting the server");
                    launchServer(a);
                    if (!awaitServer(0, SERVER_START_WAIT_MS)) {
                        Log.i(TAG, "start: the server did not reach xdesx in " + SERVER_START_WAIT_MS / 1000 + " s");
                        return failure(R.string.xd_shell_no_answer);
                    }
                    // Only adbd can start a server that reaches xdesx, see ShellServer
                    rememberAdbd(peer.identity);
                    pairingLost = false;
                    Log.i(TAG, "start: the server is up");
                    return null;
                }
                Log.i(TAG, "start: adbd on " + candidate + " did not take the connection");
                failure = context.getString(R.string.xd_shell_cannot_connect);
            } catch (AdbPairingRequiredException e) {
                if (!found) {
                    Log.i(TAG, "port " + candidate + " refused us, trying the next", e);
                    failure = context.getString(R.string.xd_shell_cannot_connect);
                    continue;
                }
                if (!isKnownAdbd(peer.identity)) {
                    // adbd started again with a new key, or this is not adbd at all: not enough to forget the pairing
                    Log.w(TAG, "refused by a port that is not the adbd xdesx knows from this boot", e);
                    failure = context.getString(R.string.xd_shell_refused);
                    continue;
                }
                Log.w(TAG, "adbd no longer knows this key", e);
                // The key stays: adbd may know it again at the next start, and only a new pairing can bring it back
                pairingLost = true;
                return null;  // the pairing page says what a refusal means, see xd_act_pairing_lost
            } catch (java.security.GeneralSecurityException | IOException | RuntimeException e) {
                Log.w(TAG, "connect to port " + candidate, e);
                failure = context.getString(R.string.xd_shell_cannot_connect_detail, e.getMessage());
            } finally {
                disconnectQuietly();
            }
        }
        return ActivationProblem.afterDiscovery(found, reachedTls, failure, context.getString(R.string.xd_shell_no_port));
    }

    /**
     * The port where this phone's adbd announces itself while wireless debugging is on — the only route xdesx has to
     * adbd: on port 5555 adbd speaks the legacy RSA AUTH instead of TLS, which libadb here does not, so that route never
     * reaches a server. Wireless debugging announces its port only while it is on.
     */
    private List<Integer> adbdPorts(long mdnsTimeoutMs) throws InterruptedException {
        List<Integer> ports = new ArrayList<>();
        if (!wirelessOn()) return ports;
        int announced = ShellAdb.findPort(context, AdbMdns.SERVICE_TYPE_TLS_CONNECT, mdnsTimeoutMs);
        if (announced > 0) ports.add(announced);
        else Log.i(TAG, "start: wireless debugging is on but announces no port");
        return ports;
    }

    /**
     * adbd makes a new key each time it starts, at the latest on every boot, so its certificate is only known within one
     * boot. Not known yet in this boot counts as known: the pairing would otherwise never be found lost.
     */
    private boolean isKnownAdbd(String identity) {
        if (prefs.getInt(PREF_ADBD_BOOT, -1) != bootCount()) return true;
        return identity.equals(prefs.getString(PREF_ADBD, identity));
    }

    private void rememberAdbd(String identity) {
        prefs.edit().putString(PREF_ADBD, identity).putInt(PREF_ADBD_BOOT, bootCount()).apply();
    }

    private int bootCount() {
        return Settings.Global.getInt(context.getContentResolver(), Settings.Global.BOOT_COUNT, -1);
    }

    private ShellAdb adb() throws java.security.GeneralSecurityException, IOException {
        if (adb == null) adb = new ShellAdb(context);
        return adb;
    }

    private void disconnectQuietly() {
        try {
            if (adb != null) adb.disconnect();
        } catch (IOException e) {
            Log.i(TAG, "disconnect", e);
        }
    }

    private String runPair(int port, String code) {
        try {
            adb().pair(LOOPBACK, port, code);
            return null;
        } catch (ConnectException e) {
            Log.w(TAG, "pair", e);
            return context.getString(R.string.xd_shell_pair_port_gone);
        } catch (Exception | LinkageError e) {
            Log.w(TAG, "pair", e);
            return context.getString(R.string.xd_shell_pair_failed, e.getMessage());
        } finally {
            disconnectQuietly();
        }
    }

    private boolean wirelessOn() {
        try {
            return Settings.Global.getInt(context.getContentResolver(), SETTING_WIRELESS, 0) == 1;
        } catch (RuntimeException e) {
            Log.i(TAG, "wireless debugging state unknown", e);
            return true;  // looking for the port will tell
        }
    }

    /**
     * Wireless debugging lets every computer paired with this phone in over the network, so it goes off again once the
     * server runs, or the start failed, when xdesx was the one that turned it on. The server does not need it any more.
     */
    private void restoreWireless() {
        if (!prefs.getBoolean(PREF_WIRELESS_OURS, false)) return;
        try {
            Settings.Global.putInt(context.getContentResolver(), SETTING_WIRELESS, 0);
            prefs.edit().remove(PREF_WIRELESS_OURS).apply();
        } catch (RuntimeException e) {
            Log.w(TAG, "cannot turn wireless debugging off again", e);
        }
    }

    /** Returns null when it is on now, otherwise what the user has to do. */
    private String turnWirelessOn() throws InterruptedException {
        if (context.checkSelfPermission(Manifest.permission.WRITE_SECURE_SETTINGS) != PackageManager.PERMISSION_GRANTED) {
            return context.getString(R.string.xd_shell_wireless_off);
        }
        if (!wifiConnected()) {
            return context.getString(R.string.xd_shell_need_wifi);
        }
        ContentResolver cr = context.getContentResolver();
        try {
            Settings.Global.putInt(cr, SETTING_WIRELESS, 1);
            prefs.edit().putBoolean(PREF_WIRELESS_OURS, true).apply();
        } catch (RuntimeException e) {
            Log.w(TAG, "cannot write the setting", e);
            return context.getString(R.string.xd_shell_wireless_off);
        }
        // The system puts it back to 0 when there is no Wi-Fi network, and until the user allows a new network
        Thread.sleep(SETTING_SETTLE_MS);
        if (!wirelessOn()) {
            return context.getString(R.string.xd_shell_wireless_refused);
        }
        return null;
    }

    /** Any Wi-Fi network, not the active one: with a VPN running the active network is the VPN. */
    private boolean wifiConnected() {
        ConnectivityManager cm = context.getSystemService(ConnectivityManager.class);
        for (Network n : cm.getAllNetworks()) {
            NetworkCapabilities caps = cm.getNetworkCapabilities(n);
            if (caps != null && caps.hasTransport(NetworkCapabilities.TRANSPORT_WIFI)) return true;
        }
        return false;
    }

    /** When service discovery finds nothing. adbd takes a port from the kernel's automatic range. */
    private List<Integer> openLoopbackPorts() throws InterruptedException {
        final List<Integer> open = new ArrayList<>();
        ExecutorService pool = Executors.newFixedThreadPool(SCAN_THREADS);
        for (int p = SCAN_FIRST_PORT; p <= SCAN_LAST_PORT; p++) {
            final int port = p;
            pool.execute(() -> {
                try (Socket s = new Socket()) {
                    s.connect(new InetSocketAddress(LOOPBACK, port), SCAN_TIMEOUT_MS);
                    synchronized (open) {
                        open.add(port);
                    }
                } catch (IOException ignored) { }
            });
        }
        pool.shutdown();
        if (!pool.awaitTermination(SCAN_WAIT_S, TimeUnit.SECONDS)) pool.shutdownNow();
        synchronized (open) {
            return new ArrayList<>(open);
        }
    }

    /**
     * Started so that it outlives this connection, see ShellServer.launchCommand: adbd only ends the shell it started.
     * The marker comes only once the server runs: the stream closes
     * right after it, and with it the shell's session, which used to end a server that had not reached setsid yet. Toybox
     * has setsid and pkill. pkill without -f compares process names, so it does not hit this shell.
     */
    private void launchServer(ShellAdb a) throws IOException, InterruptedException {
        String command = "pkill " + ShellServer.NICE_NAME + "; "
            + ShellServer.launchCommand(context.getApplicationInfo().sourceDir, context.getApplicationInfo().uid, version, 0)
            + "; sleep 1; pidof " + ShellServer.NICE_NAME + " >/dev/null && echo " + STARTED_MARKER;
        AdbStream stream = a.openStream("shell:" + command);
        StringBuilder out = new StringBuilder();
        byte[] buffer = new byte[256];
        long deadline = System.currentTimeMillis() + SHELL_COMMAND_WAIT_MS;
        // Polled, because a read only returns on data or when the stream closes. Closing the stream too early would end the shell
        try {
            while (System.currentTimeMillis() < deadline && !stream.isClosed() && out.indexOf(STARTED_MARKER) < 0) {
                if (stream.available() > 0) {
                    int n = stream.read(buffer, 0, buffer.length);
                    if (n > 0) out.append(new String(buffer, 0, n, StandardCharsets.UTF_8));
                } else {
                    Thread.sleep(SHELL_POLL_MS);
                }
            }
        } catch (IOException e) {
            Log.i(TAG, "shell stream ended", e);
        }
        if (out.indexOf(STARTED_MARKER) < 0) Log.w(TAG, "shell said: " + out);
    }

    /** True when the port takes a connection. A server answers that with its broadcast. */
    private boolean knock(int port) {
        try (Socket s = new Socket()) {
            s.connect(new InetSocketAddress(LOOPBACK, port), KNOCK_TIMEOUT_MS);
            return true;
        } catch (IOException e) {
            return false;
        }
    }

    /** Knocks again now and then in case a broadcast went missing. @param port 0 for a new server, which picks its own */
    private boolean awaitServer(int port, long timeoutMs) throws InterruptedException {
        long deadline = System.currentTimeMillis() + timeoutMs;
        while (!isRunning()) {
            long left = deadline - System.currentTimeMillis();
            if (left <= 0) return false;
            synchronized (serverChanged) {
                if (!isRunning()) serverChanged.wait(Math.min(left, KNOCK_EVERY_MS));
            }
            if (!isRunning() && port > 0) knock(port);
        }
        return true;
    }
}
