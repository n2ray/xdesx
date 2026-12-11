package com.termux.x11;

import com.termux.x11.app.R;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.net.ConnectivityManager;
import android.net.LinkProperties;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.os.Handler;
import android.os.Looper;
import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;
import android.util.Log;

import java.io.BufferedInputStream;
import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.FileReader;
import java.io.FileWriter;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.net.HttpURLConnection;
import java.net.InetAddress;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.concurrent.CopyOnWriteArrayList;
import java.util.zip.GZIPInputStream;

/**
 * XDesk's built-in Linux: an Ubuntu 26.04 LTS + XFCE image run with Burrow (lib/libburrow.so, a seccomp + SIGSYS
 * container runtime) in the app's own files, without Termux. The app starts its own X server (CmdEntryPoint through
 * app_process, as the xdesk command does in Termux) with its socket in the container's /tmp, then the session.
 *
 * Layout under files/linux: rootfs (the system, replaced by a reset), home (the user xdesk's /home/xdesk, kept by a reset
 * unless everything is removed), cache (the downloaded image, so a reset needs no network), *.log.
 */
final class BuiltinLinux {
    private static final String TAG = "BuiltinLinux";
    static final String IMAGE = "xdesx-ubuntu-apps-arm64.tar.gz";
    private static final String IMAGE_REVISION = "r2";
    /**
     * Where the image comes from when it is not on the phone yet: the versioned xdesx Ubuntu application image.
     * A new installation starts from it; from then on the system follows xdesk-core (xdesk-update), not new images.
     */
    private static final String MIRROR_URL = "https://dl.xdesx.app/ubuntu/" + IMAGE_REVISION + "/" + IMAGE;
    private static final long IMAGE_BYTES = 436854983L;
    private static final String IMAGE_SHA256 = "eff2e8500d8eb9295e7ce4ca01ce3366898fd9a8401466ef48dda436513d4872";
    /** The unpacked image plus xdesk-core's packages: what an install needs free, measured on the test phone (4.1 GB). */
    private static final long IMAGE_UNPACKED_BYTES = 4_100_000_000L;
    private static final long CORE_BYTES = 300_000_000L;
    /** Written next to a checked image, so 437 MB is hashed once and not at every start. */
    private static final String MARK_SHA = ".sha256";
    /** In the rootfs, in the guest's /var/lib/xdesk: an install or update is (or was) writing to dpkg's database. */
    private static final String MARK_INSTALLING = "var/lib/xdesk/installing";
    static final String IMAGE_URL = "https://github.com/n2ray/xdesx/releases/download/xdesx-ubuntu-apps-" + IMAGE_REVISION + "/" + IMAGE;
    private static final String X_NAME = "xdesk-builtin-x";
    private static final String DISPLAY = ":1";
    /** The desktop's session, as the app starts it in the container: what tells a whole desktop from a bare X server. */
    private static final String SESSION = "/usr/local/bin/xdesk-session";
    /** termux-va's MediaCodec service, packaged as a "library" so it is installed executable. */
    private static final String VIDEO_HELPER = "libtermux_va.so";
    private static final String PREFS = "builtin_linux", PREF_GPU = "gpu";
    /** An install was started and is not finished: this process died, or the phone did. Resumed at the next start. */
    private static final String PREF_INSTALL_PENDING = "install_pending";
    /** The user wants a desktop: it comes back by itself after the app was killed (never after a stop or a crash). */
    private static final String PREF_DESKTOP_WANTED = "desktop_wanted";
    /** SSH access (docs/design-ssh-access.md in n2ray/xdesk-linux): on or off, also from the network, the public keys. */
    private static final String PREF_SSH = "ssh", PREF_SSH_LAN = "ssh_lan", PREF_SSH_KEYS = "ssh_keys";
    boolean xdesx() { return "io.github.n2ray.xdesx".equals(c.getPackageName()); }
    int sshPort() { return xdesx() ? 8223 : 8222; }
    private static final int X_WAIT_MS = 20000;
    /** xdesk-update: how long a start waits for the system's XDesk package (it starts the desktop either way) */
    private static final long UPDATE_WAIT_MS = 5 * 60 * 1000;
    /** An install's core step gets longer: five minutes could cut dpkg in the middle of configuring packages. */
    private static final long INSTALL_UPDATE_WAIT_MS = 15 * 60 * 1000;
    /** xdesk-repair: finishing an interrupted dpkg (seconds when there is nothing to do). */
    private static final long REPAIR_WAIT_MS = 3 * 60 * 1000;

    enum State { NOT_INSTALLED, INSTALLING, STOPPED, STARTING, RUNNING, STOPPING }

    interface Listener { void changed(); }

    private static BuiltinLinux instance;

    private final Context c;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final CopyOnWriteArrayList<Listener> listeners = new CopyOnWriteArrayList<>();
    final File base, rootfs, home, cache;
    private volatile State state;
    private volatile String progress, error;
    /**
     * Which of the reasons a check can tell apart: space, network, checksum, core, unpack. The panel shows the words,
     * the log and linux/check/install-check.sh read the code, so "it failed" is never the only thing anybody knows.
     */
    private volatile String errorCode;
    private volatile boolean busy;
    private volatile boolean downloading, downloadCancelled;
    private HttpURLConnection downloadConnection;

    boolean canCancelDownload() { return downloading && !downloadCancelled; }
    boolean downloadCancelled() { return downloadCancelled; }

    void cancelDownload() {
        HttpURLConnection connection;
        synchronized (this) {
            if (!canCancelDownload()) return;
            downloadCancelled = true;
            connection = downloadConnection;
        }
        changed();
        if (connection != null) connection.disconnect();
    }

    private synchronized HttpURLConnection openDownloadConnection(String url) throws IOException {
        if (downloadCancelled) throw new IOException("下载已取消");
        return downloadConnection = (HttpURLConnection) new URL(url).openConnection();
    }

    /** Opens the desktop on the external screen once it runs. */
    static volatile Runnable attachHook;

    static synchronized BuiltinLinux get(Context c) {
        if (instance == null) instance = new BuiltinLinux(c.getApplicationContext());
        return instance;
    }

    private final PhoneStorage removableStorage;

    private BuiltinLinux(Context c) {
        this.c = c;
        // The real path: /data/user/0 is a link to /data/data, and the kernel's getcwd gives the real one, which Burrow
        // must find among its bindings (with the link, every getcwd in the container failed)
        File files = c.getFilesDir();
        try { files = files.getCanonicalFile(); } catch (IOException ignored) { }
        base = new File(files, "linux");
        removableStorage = new PhoneStorage(c, base);
        rootfs = new File(base, "rootfs");
        home = new File(base, "home");
        cache = new File(base, "cache");
        state = installed() ? (running() ? State.RUNNING : State.STOPPED) : State.NOT_INSTALLED;
    }

    static final String DEBUG_ACTION = "io.github.n2ray.xdesk.BUILTIN_LINUX";
    private static boolean debugRegistered;

    /**
     * For testing over adb: am broadcast -a io.github.n2ray.xdesk.BUILTIN_LINUX --es cmd status|install|clear-cache|
     * start|stop|reset|update|repair|kill-x. Only the shell and the system hold the permission the receiver asks for —
     * which is why it is registered in release builds too: the acceptance scripts (linux/check) have no other way in, and
     * the permission guard is the door.
     */
    static synchronized void registerDebug(Context ctx) {
        if (debugRegistered) return;
        debugRegistered = true;
        final BuiltinLinux bl = get(ctx);
        android.content.BroadcastReceiver r = new android.content.BroadcastReceiver() {
            @Override public void onReceive(Context x, Intent i) {
                String cmd = i.getStringExtra("cmd");
                // Everything that reads /proc or the disk belongs off the main thread: a status line is a full pass
                // over the app's processes and the guest's package database.
                if ("status".equals(cmd)) {
                    new Thread(() -> Log.i(TAG, "status " + bl.statusLine()), "builtin-linux-status").start();
                    return;
                }
                if ("install".equals(cmd)) { bl.install(i.getBooleanExtra("start", false)); }
                else if ("clear-cache".equals(cmd)) bl.clearCacheDebug();
                else if ("start".equals(cmd)) bl.start(i.getBooleanExtra("measure", false));
                else if ("stop".equals(cmd)) bl.stop();
                else if ("reset".equals(cmd)) bl.reset(true);
                else if ("repair".equals(cmd)) bl.repairDebug();
                else if ("update".equals(cmd)) bl.updateDebug();
                else if ("kill-x".equals(cmd)) bl.killXDebug();
                Log.i(TAG, "debug " + cmd + ": " + bl.state() + " " + bl.progress() + " " + bl.error());
            }
        };
        try {
            bl.c.registerReceiver(r, new android.content.IntentFilter(DEBUG_ACTION), "android.permission.INTERACT_ACROSS_USERS_FULL",
                    null, Context.RECEIVER_EXPORTED);
        } catch (RuntimeException e) {
            Log.w(TAG, "debug receiver", e);
        }
    }

    void addListener(Listener l) { listeners.add(l); }
    void removeListener(Listener l) { listeners.remove(l); }
    private void changed() { main.post(() -> { for (Listener l : listeners) l.changed(); }); }

    State state() {
        // A desktop that ended by itself (logged out, crashed) or was killed with the app
        if (!busy) {
            State now = installed() ? (running() ? State.RUNNING : State.STOPPED) : State.NOT_INSTALLED;
            if (now != state) state = now;
        }
        return state;
    }
    String progress() { return progress; }
    String error() { return error; }
    /** "space", "network", "checksum", "core", "unpack", or null when the last failure had no name of its own. */
    String errorCode() { return errorCode; }
    boolean installed() { return new File(rootfs, ".xdesk-ok").exists(); }

    boolean gpu() {
        return c.getSharedPreferences(PREFS, 0).getBoolean(PREF_GPU, new File("/dev/kgsl-3d0").exists());
    }
    void setGpu(boolean on) { c.getSharedPreferences(PREFS, 0).edit().putBoolean(PREF_GPU, on).apply(); }

    /** The image already on the phone: a copy put in the app's external files (tests), or the downloaded one. */
    /**
     * The kept image, only if it is this app's revision: its file name carries no revision, and a reset after a
     * new image would otherwise quietly reinstall the old one. The size tells revisions apart at no cost; the
     * SHA-256 is still checked when the image is unpacked from a download.
     */
    private File localImage() {
        File ext = c.getExternalFilesDir(null);
        if (ext != null && current(new File(ext, IMAGE))) return new File(ext, IMAGE);
        File cached = new File(cache, IMAGE);
        return current(cached) ? cached : null;
    }
    private static boolean current(File image) {
        return image.isFile() && image.length() == IMAGE_BYTES;
    }
    private java.util.List<File> imageCacheFiles() {
        java.util.List<File> files = new java.util.ArrayList<>();
        files.add(new File(cache, IMAGE));
        files.add(new File(cache, IMAGE + MARK_SHA));
        File[] partials = cache.listFiles((dir, name) -> name.startsWith(IMAGE + ".") && name.endsWith(".part"));
        if (partials != null) java.util.Collections.addAll(files, partials);
        File external = c.getExternalFilesDir(null);
        if (external != null) {
            files.add(new File(external, IMAGE));
            files.add(new File(external, IMAGE + MARK_SHA));
        }
        return files;
    }

    synchronized long imageCacheBytes() {
        long bytes = 0;
        for (File file : imageCacheFiles()) if (file.isFile()) bytes += file.length();
        return bytes;
    }

    synchronized void clearImageCache() throws IOException {
        if (busy) return;
        try {
            for (File file : imageCacheFiles()) java.nio.file.Files.deleteIfExists(file.toPath());
            downloadCancelled = false;
        } finally {
            changed();
        }
    }

    boolean imageCached() { return localImage() != null; }

    private void set(State s, String p) {
        state = s;
        progress = p;
        Log.i(TAG, s + (p != null ? " " + p : ""));
        changed();
    }

    private boolean begin() {
        synchronized (this) {
            if (busy || sshPhase != SSH_IDLE) return false;
            busy = true;
        }
        error = null;
        downloadCancelled = false;
        return true;
    }

    /**
     * A start or a stop asked while another one runs. One session, and one gate: a command that arrives during an
     * install, a start, a stop or the SSH server's own start is kept here and runs when that one ends (the last word
     * wins), because dropping it silently is how a user's stop ended as a running desktop and a check's start ended as
     * the state it had before (beta.48: five start/stop cycles in 76 s, and the phone left black).
     */
    private static final int ASKED_NONE = 0, ASKED_START = 1, ASKED_STOP = 2;
    private volatile int asked;

    private void ask(int what) {
        asked = what;
        appendLog((what == ASKED_START ? "start" : "stop") + " asked while " + state() + " runs: it runs next");
    }

    /** Nothing runs any more: a command asked while it did runs now. */
    private void idle() {
        int next = asked;
        asked = ASKED_NONE;
        if (next == ASKED_START) start();
        else if (next == ASKED_STOP) stop();
    }

    private void end(State s) {
        busy = false;
        set(s, null);
        idle();
    }

    private void fail(String why, Throwable t) {
        fail(why, null, t);
    }

    /** A failure with one of the codes a check can assert: space, network, checksum, core, unpack. */
    private void fail(String why, String code, Throwable t) {
        Log.e(TAG, why, t);
        errorCode = code;
        error = why + (t != null && t.getMessage() != null ? ": " + t.getMessage() : "");
        appendLog("ERROR " + (code != null ? code + " " : "") + error);
    }

    // ---- Install, reset, remove ----

    void install() { install(false); }

    /**
     * Downloads (or reuses the kept image), unpacks it and installs xdesk's core, under a foreground service and with
     * the CPU held awake: an install that pauses because the user looked at another app is an install that failed.
     *
     * <p>Refused before anything is downloaded, each with its own words: not enough space, no network. A cached image is
     * checked against the pinned SHA-256 before it is unpacked (it used to be trusted by file size alone).
     *
     * @param startAfter a desktop nobody has to tap for once this is done: the shell's debug command asks for it, so a
     *     fresh install can be measured end to end.
     */
    void install(final boolean startAfter) {
        if (!begin()) return;
        errorCode = null;
        set(State.INSTALLING, c.getString(R.string.xd_bl_preparing));
        InstallService.begin(c, c.getString(R.string.xd_bl_install_note));
        // The next app start resumes this if this process dies: a 437 MB download must not need a fresh tap
        c.getSharedPreferences(PREFS, 0).edit().putBoolean(PREF_INSTALL_PENDING, true).apply();
        new Thread(() -> {
            boolean ok = false;
            try {
                if (refuseInstall()) ok = installNow(true) && installCore();
            } catch (Refusal r) {
                fail(r.getMessage(), r.code, null);
            } catch (Throwable t) {
                fail(c.getString(R.string.xd_bl_install_failed), "unpack", t);
            } finally {
                InstallService.end(c);
                // Resumed by the next app start only when the phone, not the user, was in the way: a network that was
                // down. A refusal the user has to act on (space, core, checksum) must not retry at every start.
                if (!"network".equals(errorCode))
                    c.getSharedPreferences(PREFS, 0).edit().putBoolean(PREF_INSTALL_PENDING, false).apply();
            }
            end(ok ? State.STOPPED : State.NOT_INSTALLED);
            appendLog("install: " + (ok ? "done" : "failed") + (errorCode != null ? " (" + errorCode + ")" : ""));
            if (ok && startAfter) start();
        }, "builtin-linux-install").start();
    }

    /**
     * The two refusals that used to surface as "Could not install" after a 437 MB download or halfway through unpacking.
     * @return false when there is nothing to do, the error and its code already set.
     */
    private boolean refuseInstall() {
        File image = localImage();
        long need = (image == null ? IMAGE_BYTES : 0) + IMAGE_UNPACKED_BYTES + CORE_BYTES;
        long have = -1;
        try {
            have = new android.os.StatFs(base.getPath()).getAvailableBytes();
        } catch (RuntimeException e) {
            Log.w(TAG, "free space", e);
        }
        appendLog("install: needs " + mb(need) + " MB" + (image == null ? " (image + system)" : " (system only)")
                + ", " + mb(have) + " MB free");
        if (have > 0 && have < need) {
            fail(c.getString(R.string.xd_bl_no_space, need / (1024 * 1024), have / (1024 * 1024)), "space", null);
            return false;
        }
        if (image == null && !online()) {
            fail(c.getString(R.string.xd_bl_no_network), "network", null);
            return false;
        }
        return true;
    }

    /** The phone is on a network that can reach the internet (not merely associated with an access point). */
    private boolean online() {
        ConnectivityManager cm = c.getSystemService(ConnectivityManager.class);
        Network n = cm != null ? cm.getActiveNetwork() : null;
        NetworkCapabilities caps = n != null ? cm.getNetworkCapabilities(n) : null;
        return caps != null && caps.hasCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET);
    }

    private boolean installNow(boolean keepHome) throws IOException {
        File image = localImage();
        if (image != null && !imageIntact(image)) {
            appendLog("the kept image is not the pinned one, downloading it again");
            java.nio.file.Files.deleteIfExists(image.toPath());
            // The marker goes with it: it is what made the file trusted without hashing it
            java.nio.file.Files.deleteIfExists(new File(image.getPath() + MARK_SHA).toPath());
            image = null;
        }
        if (image == null) image = download();
        if (image == null) return false;
        File tmp = new File(base, "rootfs.new");
        rm(tmp);
        if (!tmp.mkdirs()) throw new IOException("mkdir " + tmp);
        extract(image, tmp);
        prepare(tmp);
        rm(rootfs);
        // Burrow's path-cache generation word lives beside the rootfs: a new rootfs starts from no cached paths
        new File(rootfs.getPath() + ".burrow-paths").delete();
        if (!tmp.renameTo(rootfs)) throw new IOException("rename " + tmp);
        if (!keepHome) rm(home);
        if (!home.isDirectory()) {
            home.mkdirs();
            // The system's /etc/skel (.bashrc, .profile) is where the user xdesk's new home starts from
            File skel = new File(rootfs, "etc/skel");
            run(null, "/system/bin/cp", "-a", (skel.isDirectory() ? skel : new File(rootfs, "root")).getPath() + "/.", home.getPath());
        }
        return true;
    }

    /**
     * The kept image against the pinned SHA-256, at most once per file: the answer is written next to it. A reset after a
     * damaged download used to unpack the damage and fail three minutes later with a generic message.
     */
    private boolean imageIntact(File image) throws IOException {
        File mark = new File(image.getPath() + MARK_SHA);
        if (mark.isFile()) {
            try {
                if (IMAGE_SHA256.equals(new String(java.nio.file.Files.readAllBytes(mark.toPath()), StandardCharsets.US_ASCII).trim()))
                    return true;
            } catch (IOException ignored) { }
        }
        set(State.INSTALLING, c.getString(R.string.xd_bl_checking));
        if (!IMAGE_SHA256.equals(sha256(image))) return false;
        writeText(mark, IMAGE_SHA256 + "\n");
        return true;
    }

    private static void writeText(File f, String text) throws IOException {
        File tmp = new File(f.getPath() + ".tmp");
        try (java.io.FileOutputStream out = new java.io.FileOutputStream(tmp)) {
            out.write(text.getBytes(StandardCharsets.US_ASCII));
        }
        java.nio.file.Files.move(tmp.toPath(), f.toPath(),
                java.nio.file.StandardCopyOption.ATOMIC_MOVE, java.nio.file.StandardCopyOption.REPLACE_EXISTING);
    }

    private File download() throws IOException {
        cache.mkdirs();
        // A range request must never append bytes from r2 to an incomplete r1 archive.
        File part = new File(cache, IMAGE + "." + IMAGE_REVISION + ".part"), done = new File(cache, IMAGE);
        File legacyPart = new File(cache, IMAGE + ".part");
        if (legacyPart.exists() && !legacyPart.delete()) Log.w(TAG, "Could not remove partial r1 download");
        synchronized (this) {
            downloadCancelled = false;
            downloading = true;
        }
        // The download survives the screen going off: 437 MB at a phone's speed is minutes of a sleeping CPU otherwise
        XdeskWake.on(c, XdeskWake.Reason.TRANSFER);
        changed();
        try {
            try {
                return downloadFrom(MIRROR_URL, part, done);
            } catch (IOException primary) {
                if (downloadCancelled) return null;
                Log.w(TAG, "Ubuntu mirror unavailable, resuming from GitHub", primary);
                return downloadFrom(IMAGE_URL, part, done);
            }
        } catch (IOException e) {
            if (downloadCancelled) return null;
            throw e;
        } finally {
            XdeskWake.off(c, XdeskWake.Reason.TRANSFER);
            synchronized (this) {
                downloading = false;
                downloadConnection = null;
                changed();
            }
        }
    }

    /** A failure that carries one of the codes a check asserts, through the download and unpack paths. */
    static final class Refusal extends IOException {
        final String code;
        Refusal(String message, String code) { super(message); this.code = code; }
    }

    private File downloadFrom(String url, File part, File done) throws IOException {
        boolean resumed = part.length() > 0;
        for (;;) {
            if (part.length() > IMAGE_BYTES) java.nio.file.Files.delete(part.toPath());
            if (part.length() != IMAGE_BYTES) transferImage(url, part);
            if (downloadCancelled) return null;
            if (part.length() != IMAGE_BYTES) throw new Refusal(c.getString(R.string.xd_bl_incomplete), "network");
            set(State.INSTALLING, c.getString(R.string.xd_bl_checking));
            if (IMAGE_SHA256.equals(sha256(part))) break;
            java.nio.file.Files.delete(part.toPath());
            if (!resumed || !url.equals(IMAGE_URL))
                throw new Refusal(c.getString(R.string.xd_bl_bad_checksum), "checksum");
            resumed = false; // The prefix from the other mirror may have been corrupt.
        }
        if (downloadCancelled) return null;
        if (!part.renameTo(done)) throw new IOException("rename " + part);
        // Checked once, then trusted by this marker: a reset does not hash 437 MB again
        writeText(new File(done.getPath() + MARK_SHA), IMAGE_SHA256 + "\n");
        return done;
    }

    private void transferImage(String url, File part) throws IOException {
        long have = part.length();
        appendLog("download: " + (have > 0 ? "resuming at " + mb(have) + " MB" : "starting") + " from " + url);
        HttpURLConnection conn = openDownloadConnection(url);
        for (int redirects = 0; ; redirects++) {
            conn.setInstanceFollowRedirects(false);
            conn.setRequestProperty("Accept-Encoding", "identity");
            conn.setConnectTimeout(10000);
            conn.setReadTimeout(30000);
            if (have > 0) conn.setRequestProperty("Range", "bytes=" + have + "-");
            try {
                int status = conn.getResponseCode();
                if (status < 300 || status >= 400) break;
                String location = conn.getHeaderField("Location");
                if (redirects >= 5 || location == null) throw new IOException("Invalid download redirect");
                URL next = new URL(conn.getURL(), location);
                if (!"https".equals(next.getProtocol())) throw new IOException("HTTPS required");
                conn.disconnect();
                conn = openDownloadConnection(next.toString());
            } catch (IOException e) { conn.disconnect(); throw e; }
        }
        try {
            int code = conn.getResponseCode();
            if (code == 206 && !("bytes " + have + "-" + (IMAGE_BYTES - 1) + "/" + IMAGE_BYTES)
                    .equals(conn.getHeaderField("Content-Range"))) throw new IOException("Invalid download range");
            if (downloadCancelled) return;
            if (code != 200 && code != 206) throw new IOException("HTTP " + code);
            if (code == 200) have = 0;
            long total = conn.getContentLengthLong();
            if (total > 0) total += have;
            try (InputStream in = conn.getInputStream(); RandomAccessFile out = new RandomAccessFile(part, "rw")) {
                out.setLength(have);
                out.seek(have);
                byte[] buf = new byte[1 << 16];
                long got = have, last = 0;
                for (int n; (n = in.read(buf)) > 0; ) {
                    if (downloadCancelled) return;
                    if (got + n > IMAGE_BYTES) throw new IOException("Oversized Ubuntu image");
                    out.write(buf, 0, n);
                    got += n;
                    long now = System.currentTimeMillis();
                    if (now - last > 500) {
                        last = now;
                        set(State.INSTALLING, total > 0
                            ? c.getString(R.string.xd_bl_downloading_pct, got * 100 / total, mb(got), mb(total))
                            : c.getString(R.string.xd_bl_downloading, mb(got)));
                    }
                }
            }
        } finally { conn.disconnect(); }
    }

    private static String sha256(File f) throws IOException {
        try (InputStream in = new FileInputStream(f)) {
            MessageDigest md = MessageDigest.getInstance("SHA-256");
            byte[] buf = new byte[1 << 16];
            for (int n; (n = in.read(buf)) > 0; ) md.update(buf, 0, n);
            StringBuilder sb = new StringBuilder();
            for (byte b : md.digest()) sb.append(String.format(Locale.ROOT, "%02x", b));
            return sb.toString();
        } catch (java.security.NoSuchAlgorithmException e) {
            throw new IOException(e);
        }
    }

    private static String mb(long bytes) { return String.valueOf(bytes / (1024 * 1024)); }

    /** What a new system gets before its first start. */
    private void prepare(File root) throws IOException {
        new File(root, "tmp").mkdirs();
        Os_chmod(new File(root, "tmp"), 01777);
        if (xdesx()) writeRegionFlags(root, FOLLOW_LANGUAGE | FOLLOW_ZONE);
    }

    /** Resets the system to the image (no download when the image is kept); the home stays unless {@code keepHome} is false. */
    void reset(final boolean keepHome) {
        userStopAt = android.os.SystemClock.elapsedRealtime();
        if (!begin()) return;
        errorCode = null;
        setWanted(false);
        set(State.INSTALLING, c.getString(R.string.xd_bl_resetting));
        // A reset unpacks 3.5 GB: the same foreground service and wakelock an install has, for the same reasons
        InstallService.begin(c, c.getString(R.string.xd_bl_resetting));
        new Thread(() -> {
            boolean ok = false;
            try {
                stopNow();
                disableSshForMaintenance();
                ok = installNow(keepHome) && installCore();
            } catch (Refusal r) {
                fail(r.getMessage(), r.code, null);
            } catch (Throwable t) {
                fail(c.getString(R.string.xd_bl_install_failed), "unpack", t);
            } finally {
                InstallService.end(c);
            }
            end(ok || installed() ? State.STOPPED : State.NOT_INSTALLED);
            appendLog("reset: " + (ok ? "done" : "failed") + (errorCode != null ? " (" + errorCode + ")" : ""));
        }, "builtin-linux-reset").start();
    }

    /** Removes everything: system, home, the kept image. */
    void removeAll() {
        userStopAt = android.os.SystemClock.elapsedRealtime();
        if (!begin()) return;
        setWanted(false);
        setFlag(PREF_INSTALL_PENDING, false);
        set(State.STOPPING, c.getString(R.string.xd_bl_removing));
        new Thread(() -> {
            try {
                stopNow();
                disableSshForMaintenance();
                // The home goes with the rest: copied out first, to the one place an uninstall cannot take with it.
                File backup = backupHome();
                if (backup != null) appendLog("home copied to " + backup + " before removing");
                rm(base);
                rm(new File(c.getFilesDir(), "xd/linux-tmp")); // the guest's /tmp lives with the desktop
                File ext = c.getExternalFilesDir(null);
                if (ext != null) new File(ext, IMAGE).delete();
            } catch (Throwable t) {
                fail(c.getString(R.string.xd_bl_remove_failed), t);
            }
            end(State.NOT_INSTALLED);
        }, "builtin-linux-remove").start();
    }

    /** Space used under files/linux, in MB, or -1 (a du over the whole tree: call off the main thread). */
    long usageMb() {
        String out = runOut("/system/bin/du", "-sk", base.getPath());
        try {
            return Long.parseLong(out.trim().split("\\s+")[0]) / 1024;
        } catch (RuntimeException e) {
            return -1;
        }
    }

    // ---- Surviving the phone: what comes back by itself, and what is allowed to end ----

    private boolean flag(String key, boolean fallback) { return c.getSharedPreferences(PREFS, 0).getBoolean(key, fallback); }

    private void setFlag(String key, boolean value) { c.getSharedPreferences(PREFS, 0).edit().putBoolean(key, value).apply(); }

    /** A desktop the user started and did not stop: the app may bring it back after it was killed. */
    private void setWanted(boolean wanted) { setFlag(PREF_DESKTOP_WANTED, wanted); }

    boolean wanted() { return flag(PREF_DESKTOP_WANTED, false); }

    boolean installPending() { return flag(PREF_INSTALL_PENDING, false); }

    /**
     * Called when the app starts: a desktop that was running when Android killed the app comes back by itself, and an
     * install that was cut off continues from the byte it reached. Both only when the user asked for them — a stop and a
     * failed start clear the flag — so nothing is ever restarted behind the user's back (the rule that X dying
     * mid-session is never restarted stays as it is: this is the app's own start, not a crash).
     */
    void resumeAfterKill() {
        if (installPending() && !installed()) {
            appendLog("resuming the install that was interrupted");
            install(false);
            return;
        }
        if (!installed() || !wanted() || state() != State.STOPPED) return;
        if (stoppedByUserRecently()) { setWanted(false); return; }
        appendLog("the desktop was running when xdesx ended, starting it again");
        start();
    }

    /**
     * One line the acceptance scripts assert on (adb logcat -s BuiltinLinux, or xdesk.log): the state, what the phone
     * allows, what it costs, and the guest's own bookkeeping — only the fields an item of linux/check reads, so every
     * field has a must-have behind it.
     */
    String statusLine() {
        long[] load = Background.load(c);
        StringBuilder sb = new StringBuilder();
        sb.append("state=").append(state());
        sb.append(" installed=").append(installed() ? 1 : 0);
        sb.append(" error=").append(errorCode == null ? "-" : errorCode);
        sb.append(" wanted=").append(wanted() ? 1 : 0);
        sb.append(" desktop=").append(wholeDesktop() ? 1 : 0);
        // How many sessions of the system run now: the desktop and the app session, one at most (survey 8.2)
        sb.append(" sessions=").append(sessions());
        sb.append(" procs=").append(load[0]).append(" rss_mb=").append(load[1]);
        sb.append(" wake=").append(XdeskWake.names().isEmpty() ? "-" : XdeskWake.names());
        // The limit is only readable as the shell user, and phantom= is read from it: filled in here, off the main thread
        if (Background.phantomLimit() < 0) Background.readPhantomLimit(c);
        sb.append(" phantom=").append(Background.childProcesses(c));
        // The battery exemption is a setting the owner grants on the device page (性能与电源): the app reads it, so a
        // check can assert that it says OFF when the phone has the app optimised (must-have 8b: asks and says)
        sb.append(" battery=").append(Background.batteryExempt(c) ? "ON" : "OFF");
        // SSH access is kept by a stop while its switch is on (device page › 远程登录 (SSH)): these pids are the app's
        // own answer to "which of the stop's leftovers are the SSH server", not a name adb would have to guess
        sb.append(" ssh=").append(sshEnabled() ? "on" : "off");
        StringBuilder sshPids = new StringBuilder();
        List<SessionProcesses.P> table = processes();
        for (int p : ours(table)) if (SessionProcesses.ssh(table, p)) { if (sshPids.length() > 0) sshPids.append(','); sshPids.append(p); }
        sb.append(" sshpids=").append(sshPids.length() == 0 ? "-" : sshPids);
        sb.append(" cpu=").append(Background.cpuCaps().replace(' ', ':'));
        SystemHealth health = SystemHealth.of(rootfs);
        sb.append(" pkgs=").append(health.packages).append(" core=").append(health.core.isEmpty() ? "-" : health.core);
        sb.append(" dpkg_bad=").append(health.broken).append(" dpkg_journal=").append(health.journal);
        sb.append(" mesa=").append(health.mesaPinned ? "pinned" : "-");
        sb.append(" gpu=").append(health.gpu.isEmpty() ? "-" : health.gpuTag());
        sb.append(" home=").append(homeEntries());
        return sb.toString();
    }

    /** Entries in the guest's home: a reset keeps them (the page's own promise), so a check compares before and after. */
    private int homeEntries() {
        String[] names = home.list();
        return names == null ? -1 : names.length;
    }

    // ---- The shell's test commands (registerDebug): each one logs, so a script reads the answer from logcat ----

    void repairDebug() {
        new Thread(() -> {
            appendLog("repair: asked over adb");
            repairSystem();
            Log.i(TAG, "repair " + SystemHealth.of(rootfs).line());
        }, "builtin-linux-repair").start();
    }

    void updateDebug() {
        new Thread(() -> {
            try {
                int exit = updateSystem(true, false);
                Log.i(TAG, "update exit=" + exit + " found=" + coreFound + " need=" + coreNeed
                        + " " + SystemHealth.of(rootfs).line());
            } catch (IOException | InterruptedException e) {
                Log.w(TAG, "update", e);
            }
        }, "builtin-linux-update").start();
    }

    /** Kills only the X server: the session's death must be seen and must not be restarted (must-have 8e). */
    void killXDebug() {
        for (int p : ours()) if (isX(p)) kill(p, OsConstants.SIGKILL);
        appendLog("killed the X server (adb)");
    }

    /** Empties the kept image (the resume test starts from nothing). */
    void clearCacheDebug() {
        try {
            clearImageCache();
            Log.i(TAG, "cache cleared, image cached=" + (imageCached() ? 1 : 0));
        } catch (IOException e) {
            Log.w(TAG, "clear cache", e);
        }
    }

    /** Free bytes of the volume @where is on, or -1 (statfs answers the truth even under Burrow). */
    long freeBytes(File where) {
        try {
            return new android.os.StatFs(where.getAbsolutePath()).getAvailableBytes();
        } catch (RuntimeException e) {
            return -1;
        }
    }

    /** Where a copy of the home goes: the phone's own storage, which an uninstall leaves; else the shared folder. */
    private File backupRoot() {
        List<File> roots = new ArrayList<>();
        roots.add(new File("/storage/emulated/0"));
        File shared = XdesxFiles.sharedRoot(c);
        if (shared != null) roots.add(shared);
        for (File dir : roots) {
            if (dir == null || !dir.isDirectory()) continue;
            File probe = new File(dir, ".xdesk-write-test");
            try {
                if (probe.createNewFile()) {
                    probe.delete();
                    return dir;
                }
            } catch (IOException ignored) {
                // not this one
            }
        }
        return null;
    }

    /**
     * Copies /home/xdesk out of the app's storage: a reset keeps it, but a removal or an uninstall of the app takes
     * it (Android/data and the shared folder go with the app). One tap in the panel, and "Remove everything" runs
     * it first. Where it went, or null.
     */
    File backupHome() {
        File root = backupRoot();
        if (root == null || !home.isDirectory()) return null;
        String stamp = new java.text.SimpleDateFormat("yyyyMMdd-HHmm", Locale.ROOT).format(new java.util.Date());
        File dest = new File(root, "xdesk-backup-" + stamp);
        if (!dest.isDirectory() && !dest.mkdirs()) return null;
        run(null, "/system/bin/cp", "-a", home.getPath() + "/.", dest.getPath());
        appendLog("home copied to " + dest);
        return dest;
    }

    /** @bytes as the panel shows it: GB with one decimal, MB below. */
    static String size(long bytes) {
        if (bytes < 0) return "?";
        if (bytes >= 1000000000L) return String.format(Locale.ROOT, "%.1f GB", bytes / 1e9);
        return String.format(Locale.ROOT, "%d MB", bytes / 1000000);
    }

    // ---- Start and stop ----

    /** The desktop: XFCE, its panel and the window manager. One system, one session (see stopNow). */
    void start() { start(false); }

    private void start(boolean measurePresent) {
        if (!installed()) return;
        if (!begin()) { ask(ASKED_START); return; }
        desktopCheckedAt = 0;
        // From here on a killed app brings the desktop back at its next start (stop() takes this away again)
        setWanted(true);
        set(State.STARTING, c.getString(R.string.xd_bl_starting_x));
        final boolean gpu = gpu();
        new Thread(() -> {
            boolean ok = false;
            try {
                ok = startNow(gpu, measurePresent);
            } catch (Throwable t) {
                fail(c.getString(R.string.xd_bl_start_failed), t);
            }
            if (!ok) {
                stopNow();
                setWanted(false);
                end(State.STOPPED);
                return;
            }
            end(State.RUNNING);
            desktopCheckedAt = 0;
            // The phone's governor, read at every start and said once in the log: a desktop at 70% of its clocks is the
            // user's answer to "why is it slow", and only the app can see it (survey 8.2, gap 5)
            appendLog("cpu: " + Background.cpuCaps());
            // The guest's network files follow the phone's from now on, not only at this start (survey 6.2, risk 1)
            watchGuestNetwork();
            // SSH access on: it comes with the desktop (kept if it was already running alone)
            startSsh();
            // The child-process limit, again after the start: the shell server that writes it is up by now
            Background.ensureExemptions(c);
            Runnable attach = attachHook;
            if (attach != null) main.post(attach);
        }, "builtin-linux-start").start();
    }

    private boolean startNow(boolean gpu, boolean measurePresent) throws IOException, InterruptedException {
        try {
            LinuxService.start(c, false);
        } catch (RuntimeException e) {
            Log.w(TAG, "no foreground service", e);
        }
        stopNow(true);
        File tmp = new File(rootfs, "tmp");
        tmp.mkdirs();
        File socket = new File(tmp, ".X11-unix/X1");
        socket.delete();
        new File(tmp, ".X1-lock").delete();
        // The last session's launch pipe: xdesk-launch waits for this session's own (xdesk-session)
        new File(tmp, "xdesk-launch/req").delete();
        writeGuestNetwork();
        updateSystem();
        // Android's /dev has no shm: Chromium (and glibc's shm_open) need one, emptied at each start
        File shm = shm();
        rm(shm);
        shm.mkdirs();
        Os_chmod(shm, 01777);

        ApplicationInfo ai = c.getApplicationInfo();
        ProcessBuilder x = new ProcessBuilder("/system/bin/app_process", "-Xnoimage-dex2oat", "/",
                "--nice-name=" + X_NAME, "com.termux.x11.CmdEntryPoint", DISPLAY, "-ac", "-nolisten", "tcp",
                "-nolisten", "local");
        x.environment().remove("LD_PRELOAD");
        x.environment().put("CLASSPATH", ai.sourceDir);
        x.environment().put("TMPDIR", tmp.getPath());
        x.environment().put("XKB_CONFIG_ROOT", new File(rootfs, "usr/share/X11/xkb").getPath());
        // Its programs for XDesk's launcher (XWindows, BuiltinApps): read from the system's files, opened in it
        writeAsset("xdesk-launch");
        x.environment().put("XDESK_BUILTIN_ROOT", rootfs.getPath());
        x.environment().put("XDESK_BUILTIN_HOME", home.getPath());
        x.environment().put("XDESK_BUILTIN_LAUNCH", android.text.TextUtils.join("\n", containerCmd("/usr/local/bin/xdesk-launch")));
        x.redirectErrorStream(true).redirectOutput(ProcessBuilder.Redirect.appendTo(new File(logDir(), "x.log")));
        appendLog("starting X");
        if (measurePresent) x.environment().put("TERMUX_X11_MISURA", "1");
        Process xp = x.start();
        desktopX = xp;
        long deadline = System.currentTimeMillis() + X_WAIT_MS;
        while (!socket.exists()) {
            if (!xp.isAlive()) {
                fail(c.getString(R.string.xd_bl_x_failed, xp.exitValue()), null);
                return false;
            }
            if (System.currentTimeMillis() > deadline) {
                fail(c.getString(R.string.xd_bl_x_timeout), null);
                return false;
            }
            Thread.sleep(200);
        }

        startVideoHelper(tmp);
        set(State.STARTING, c.getString(R.string.xd_bl_starting_desktop));
        writeAsset("xdesk-session");
        // The desktop runs as xdesk (xdesk-asuser says how; sudo comes with xdesk-core)
        writeAsset("xdesk-asuser");
        ProcessBuilder s = new ProcessBuilder(containerCmd("/usr/local/bin/xdesk-session"));
        s.environment().remove("LD_PRELOAD");
        s.redirectErrorStream(true).redirectOutput(ProcessBuilder.Redirect.appendTo(new File(logDir(), "session.log")));
        appendLog("starting the session (gpu " + gpu + ")");
        Process sp = s.start();
        desktopSession = sp;
        watchDesktop(xp, sp);
        Thread.sleep(1500);
        if (!sp.isAlive()) {
            fail(c.getString(R.string.xd_bl_session_failed, sp.exitValue()), null);
            return false;
        }
        if (!xp.isAlive()) {
            fail(c.getString(R.string.xd_bl_x_failed, xp.exitValue()), null);
            return false;
        }
        return true;
    }

    /**
     * Hardware video decoding for the container: termux-va's MediaCodec service (built from lfdevs/termux-va into
     * lib/libtermux_va.so), run as the app so it may use the phone's decoders. It listens on the socket Mesa's
     * termuxva VA-API driver looks for by default, /tmp/termux-va/termux-va.sock; stopNow ends it with the rest.
     */
    Process startVideoHelper(File tmp) {
        File helper = new File(c.getApplicationInfo().nativeLibraryDir, VIDEO_HELPER);
        if (!helper.canExecute()) return null;
        File dir = new File(tmp, "termux-va");
        dir.mkdirs();
        new File(dir, "termux-va.sock").delete();
        try {
            ProcessBuilder b = new ProcessBuilder(helper.getPath(), "--sock", dir.getPath(), "-t");
            b.environment().remove("LD_PRELOAD");
            b.redirectErrorStream(true).redirectOutput(ProcessBuilder.Redirect.appendTo(new File(logDir(), "video.log")));
            Process service = b.start();
            appendLog("video decoding service started");
            return service;
        } catch (IOException e) {
            Log.w(TAG, "video helper", e);
            return null;
        }
    }

    /** The command line that runs a shell script inside the container, with the session's environment. */
    private List<String> containerCmd(String script, String... env) {
        return containerCmd(null, script, env);
    }

    private static final String VENDOR_PROBE = "/usr/local/bin/xdesx-probe-vulkan";
    private String gpuBundleId;

    private synchronized String gpuBundleId() throws IOException {
        if (gpuBundleId == null) {
            try (BufferedReader in = new BufferedReader(new java.io.InputStreamReader(
                    c.getAssets().open("linux/xdesx-gpu.id"), StandardCharsets.US_ASCII))) {
                String id = in.readLine();
                if (id == null || !id.matches("[0-9a-f]{64}")) throw new IOException("Invalid GPU bundle ID");
                gpuBundleId = id;
            }
        }
        return gpuBundleId;
    }

    boolean canProbeVendorDriver() {
        return installed() && gpu() && android.os.Build.VERSION.SDK_INT >= android.os.Build.VERSION_CODES.R
                && new File("/dev/kgsl-3d0").exists() && new File("/vendor/lib64/hw/vulkan.adreno.so").canRead();
    }

    boolean supportsVendorDriver() {
        if (!canProbeVendorDriver()) return false;
        String fingerprint = android.os.Build.FINGERPRINT;
        String saved = c.getSharedPreferences(PREFS, 0).getString("vendor-probe", "");
        if (saved.isEmpty()) return false;
        // Earlier releases recorded fingerprint/bundle-sha256. The probe still counts
        // after an APK upgrade on the same Android build, even if the bundle changed.
        if (!fingerprint.equals(saved) && !(saved.startsWith(fingerprint + "/")
                && saved.substring(fingerprint.length() + 1).matches("[0-9a-f]{64}"))) return false;
        try {
            gpuBundleId();
            return true;
        } catch (IOException e) {
            return false;
        }
    }

    boolean vendorDriverSelected() {
        return c.getSharedPreferences(PREFS, 0).getBoolean("vendor-vulkan", false) && supportsVendorDriver();
    }

    void probeVendorDriver(File desktop) throws IOException, InterruptedException {
        if (!canProbeVendorDriver()) throw new IOException("Qualcomm Vulkan is unavailable");
        prepareGpuBundle();
        writeAsset("xdesk-asuser");
        writeAsset("xdesx-probe-vulkan");
        ProcessBuilder builder = new ProcessBuilder(containerCmd(desktop, VENDOR_PROBE));
        builder.environment().remove("LD_PRELOAD");
        builder.redirectErrorStream(true).redirectOutput(new File(logDir(), "vendor-probe.log"));
        Process process = builder.start();
        try {
            if (!process.waitFor(90, java.util.concurrent.TimeUnit.SECONDS))
                throw new IOException("Qualcomm Vulkan test timed out");
            if (process.exitValue() != 0) throw new IOException("Qualcomm Vulkan test failed (vendor-probe.log)");
        } finally {
            if (process.isAlive()) process.destroyForcibly();
        }
        if (!c.getSharedPreferences(PREFS, 0).edit().putString("vendor-probe", android.os.Build.FINGERPRINT).commit())
            throw new IOException("Could not save Vulkan test result");
    }

    void selectVendorDriver(boolean vendor) throws IOException {
        if (vendor && !supportsVendorDriver()) throw new IOException("Test the Qualcomm Vulkan driver first");
        if (!c.getSharedPreferences(PREFS, 0).edit().putBoolean("vendor-vulkan", vendor).commit())
            throw new IOException("Could not save the Vulkan driver selection");
    }

    List<String> xdesxCommand(File desktop, String script) {
        return containerCmd(desktop, "/usr/local/bin/" + script, "XDESX_SHARED_X=1");
    }

    void prepareXdesx(File desktop) throws IOException, InterruptedException {
        if (!installed()) throw new IOException("请先安装 Ubuntu 核心");
        File tmp = new File(desktop, "linux-tmp");
        // /tmp and /dev/shm outlive the processes that wrote them (4.3 GB of Steam/FEX shm and 1.4 GB of /tmp seen on
        // the test phone). No session is running here - the app session's start ended whatever was (endForAppSession),
        // and SSH on its own needs neither - so nothing of an ended session may be left for this one to find: the X
        // socket and the video helper's are this session's own bindings, everything else goes.
        discard(tmp, ".X11-unix", "termux-va");
        discard(shm());
        clearSystemTmp();
        // 0.3.x's sound was a FIFO here, written by PipeWire's pipe-tunnel and read by the app; the device is
        // xdesk-audiod's socket now (linux/audio, AudioSink). The FIFO would outlive the update forever: it goes
        // every time.
        new File(tmp, "xdesk-audio").delete();
        new File(tmp, ".X11-unix").mkdirs();
        Os_chmod(tmp, 01777);
        shm().mkdirs();
        Os_chmod(shm(), 01777);
        writeGuestNetwork();
        syncRegionAtStartup();
        updateSystem(false);
        UiFont.linkIntoUbuntu(c);  // the downloaded small-text font into this system (a reset has none)
        writeAsset("xdesk-asuser");
        writeAsset("xdesk-session");
        writeAsset("xdesx-gpu-run");
        writeAsset("xdesx-run");
        writeAsset("xdesx-size-launch");
        writeAsset("xdesx_deps.py");
        File legacyProfiles = new File(rootfs, "usr/local/share/xdesx/legacy-profiles");
        legacyProfiles.mkdirs();
        for (String name : c.getAssets().list("linux/legacy-profiles")) {
            try (InputStream profile = c.getAssets().open("linux/legacy-profiles/" + name)) {
                java.nio.file.Files.copy(profile, new File(legacyProfiles, name).toPath(),
                        java.nio.file.StandardCopyOption.REPLACE_EXISTING);
            }
        }
        writeAsset("xdesx-profiles");
        File profileEntry = new File(rootfs, "usr/local/share/applications/xdesx-profiles.desktop");
        profileEntry.getParentFile().mkdirs();
        try (InputStream entry = c.getAssets().open("linux/xdesx-profiles.desktop")) {
            java.nio.file.Files.copy(entry, profileEntry.toPath(), java.nio.file.StandardCopyOption.REPLACE_EXISTING);
        }
        // The bundle the app ships is the vendor Vulkan runtime of the APK (its ICD, libhybris, the WSI layer), unpacked
        // by xdesx-gpu-env at the start of a vendor-enabled session. Mesa is not in it: GL, GLES, Turnip and the VA-API
        // driver are the system's, one build installed by xdesk-gpu (linux/hwvideo/build-mesa.sh).
        prepareGpuBundle();
        writeAsset("xdesk-launch");
        writeAsset("xdesx-immodules.cache");
        writeAsset("xdesx-accessible-caret");
        // The phone's cameras, as V4L2 devices of the guest (linux/camera, LinuxCamera): compiled by CI (release.yml),
        // not in the tree
        try {
            writeAsset("xdesk-camera");
        } catch (java.io.FileNotFoundException e) {
            Log.i(TAG, "this build has no xdesk-camera: no phone cameras in Linux");
        }
        // The sound device (linux/audio, AudioSink, LinuxMic): also compiled by CI; without it the guest has no sink
        try {
            writeAsset("xdesk-audiod");
        } catch (java.io.FileNotFoundException e) {
            Log.i(TAG, "this build has no xdesk-audiod: no sound in Linux");
        }
        writeAsset("xdesx-sdl2.so");
        writeAsset("xdesx-sdl2-standard.so");
        writeAsset("xdesx-sdl2-extended.so");
        writeAsset("xdesx-sdl2-probe");
        File module=new File(rootfs,"usr/local/lib/xdesx/im-vte-anchor.so");
        module.getParentFile().mkdirs();
        java.nio.file.Files.copy(new File(desktop,"guest/im-vte-anchor.so").toPath(),module.toPath(),
                java.nio.file.StandardCopyOption.REPLACE_EXISTING);
    }

    private static final String SYSTEM_REGION = "system";
    private static final String REGION_FLAGS = ".xdesx-region-follow";
    private static final int FOLLOW_LANGUAGE = 1, FOLLOW_ZONE = 2;
    private final Object regionLock = new Object();

    // Kept in the installation, not the app preferences. A guest predating this feature
    // has no marker: its own language and time zone remain authoritative independently.
    private int regionFlags() {
        try (java.io.InputStream in = new FileInputStream(new File(rootfs, REGION_FLAGS))) {
            int bits = in.read() - '0';
            return bits >= 0 && bits <= 3 ? bits : 0;
        } catch (IOException ignored) { return 0; }
    }

    private static void writeRegionFlags(File root, int flags) throws IOException {
        File tmp = File.createTempFile(".region-", ".tmp", root);
        try {
            java.nio.file.Files.write(tmp.toPath(), new byte[]{(byte)('0' + flags), '\n'});
            java.nio.file.Files.move(tmp.toPath(), new File(root, REGION_FLAGS).toPath(),
                    java.nio.file.StandardCopyOption.ATOMIC_MOVE, java.nio.file.StandardCopyOption.REPLACE_EXISTING);
        } finally { java.nio.file.Files.deleteIfExists(tmp.toPath()); }
    }

    String ubuntuLanguageChoice() {
        return (regionFlags() & FOLLOW_LANGUAGE) != 0 ? SYSTEM_REGION : ubuntuLanguage();
    }

    String ubuntuTimeZoneChoice() {
        return (regionFlags() & FOLLOW_ZONE) != 0 ? SYSTEM_REGION : ubuntuTimeZone();
    }

    String systemUbuntuLanguage() {
        int selection = c.getSharedPreferences("xdesx-panel", 0).getInt("language", 0);
        Locale locale = XdesxPanelState.languageLocale(selection);
        List<String> supported = ubuntuLanguages();
        String lang = locale.getLanguage();
        android.icu.util.ULocale likely = android.icu.util.ULocale.addLikelySubtags(
                android.icu.util.ULocale.forLocale(locale));
        String modifier = locale.getVariant().toLowerCase(Locale.ROOT);
        if (modifier.isEmpty()) {
            switch (locale.getScript()) {
                case "Latn": modifier = "latin"; break;
                case "Cyrl": modifier = "cyrillic"; break;
                case "Deva": modifier = "devanagari"; break;
            }
        }
        for (String country : new String[]{locale.getCountry(), likely.getCountry()}) {
            String id = lang + (country.isEmpty() ? "" : "_" + country) + ".UTF-8";
            if (!modifier.isEmpty() && supported.contains(id + "@" + modifier)) return id + "@" + modifier;
            if (supported.contains(id)) return id;
        }
        for (String id : supported) if (id.startsWith(lang + "_") || id.equals(lang + ".UTF-8")) return id;
        return supported.contains("en_US.UTF-8") ? "en_US.UTF-8" : "C.UTF-8";
    }

    String systemUbuntuTimeZone() { return java.util.TimeZone.getDefault().getID(); }

    // Read the installed guest, including settings changed from its terminal.
    String ubuntuLanguage() {
        for (String file : new String[]{"etc/default/locale", "etc/locale.conf"}) {
            try {
                for (String line : java.nio.file.Files.readAllLines(new File(rootfs, file).toPath())) {
                    java.util.regex.Matcher m = java.util.regex.Pattern.compile(
                        "^\\s*(?:export\\s+)?LANG\\s*=\\s*[\"']?([A-Za-z0-9_.@-]+)[\"']?\\s*(?:#.*)?$").matcher(line);
                    if (m.matches()) return m.group(1);
                }
            } catch (IOException ignored) { }
        }
        return "en_US.UTF-8";
    }

    String ubuntuTimeZone() {
        try {
            String link = java.nio.file.Files.readSymbolicLink(new File(rootfs, "etc/localtime").toPath()).toString();
            int start = link.indexOf("zoneinfo/");
            if (start >= 0) {
                String id = link.substring(start + "zoneinfo/".length());
                if (id.matches("[A-Za-z0-9_+-]+(?:/[A-Za-z0-9_+-]+)*")) return id;
            }
        } catch (IOException ignored) { }
        try {
            String id = new String(java.nio.file.Files.readAllBytes(new File(rootfs, "etc/timezone").toPath()),
                    StandardCharsets.US_ASCII).trim();
            if (id.matches("[A-Za-z0-9_+-]+(?:/[A-Za-z0-9_+-]+)*")) return id;
        } catch (IOException ignored) { }
        return "UTC";
    }

    List<String> ubuntuLanguages() {
        java.util.SortedSet<String> names = new java.util.TreeSet<>();
        names.add(ubuntuLanguage());
        names.add("C.UTF-8");
        try {
            for (String line : java.nio.file.Files.readAllLines(new File(rootfs, "usr/share/i18n/SUPPORTED").toPath())) {
                String[] fields = line.trim().split("\\s+");
                if (fields.length != 2 || !fields[1].equals("UTF-8")) continue;
                // Many UTF-8-only locales (e.g. hi_IN or vi_VN) omit the encoding in SUPPORTED.
                String source = fields[0].replace(".UTF-8", "");
                if (!source.matches("[a-z]{2,3}(?:_(?:[A-Z]{2}|[0-9]{3}))?(?:@[a-z]+)?")) continue;
                int modifier = source.indexOf('@');
                names.add(modifier < 0 ? source + ".UTF-8" : source.substring(0, modifier) + ".UTF-8" + source.substring(modifier));
            }
        } catch (IOException ignored) { }
        return new ArrayList<>(names);
    }

    // R1 ships glibc locale sources but no tzdata package. Android's IANA database
    // provides the same TZif files offline; a guest with tzdata already uses its own.
    private static File androidZoneDatabase() {
        String apex = System.getenv("ANDROID_TZDATA_ROOT");
        if (apex != null) {
            File db = new File(apex, "etc/tz/tzdata");
            if (db.canRead()) return db;
        }
        return new File("/system/usr/share/zoneinfo/tzdata");
    }

    List<String> ubuntuTimeZones() {
        java.util.SortedSet<String> names = new java.util.TreeSet<>();
        names.add(ubuntuTimeZone());
        names.add("UTC");
        try {
            for (String line : java.nio.file.Files.readAllLines(new File(rootfs, "usr/share/zoneinfo/zone.tab").toPath())) {
                String[] fields = line.split("\\t");
                if (!line.startsWith("#") && fields.length >= 3) names.add(fields[2]);
            }
        } catch (IOException ignored) { }
        if (androidZoneDatabase().canRead()) java.util.Collections.addAll(names, java.util.TimeZone.getAvailableIDs());
        return new ArrayList<>(names);
    }

    boolean applyUbuntuRegion(String languageChoice, String zoneChoice) throws IOException, InterruptedException {
        synchronized (regionLock) {
            int flags = (SYSTEM_REGION.equals(languageChoice) ? FOLLOW_LANGUAGE : 0)
                    | (SYSTEM_REGION.equals(zoneChoice) ? FOLLOW_ZONE : 0);
            String language = (flags & FOLLOW_LANGUAGE) != 0 ? systemUbuntuLanguage() : languageChoice;
            String zone = (flags & FOLLOW_ZONE) != 0 ? systemUbuntuTimeZone() : zoneChoice;
            boolean changed = applyResolvedRegion(language, zone);
            if (regionFlags() != flags) writeRegionFlags(rootfs, flags);
            return changed;
        }
    }

    // Runs only on a natural guest/service start or explicit Save. The phone changing
    // language or time zone never takes down an active Linux application or SSH session.
    boolean syncUbuntuRegion() throws IOException, InterruptedException {
        synchronized (regionLock) {
            int flags = regionFlags();
            if (flags == 0) return false;
            return applyResolvedRegion((flags & FOLLOW_LANGUAGE) != 0 ? systemUbuntuLanguage() : ubuntuLanguage(),
                    (flags & FOLLOW_ZONE) != 0 ? systemUbuntuTimeZone() : ubuntuTimeZone());
        }
    }

    private void syncRegionAtStartup() throws InterruptedException {
        try {
            syncUbuntuRegion();
        } catch (IOException e) {
            // A missing zone or failed locale generation must leave the guest usable.
            // Follow stays enabled; the next startup or a manual Save retries the update.
            Log.w(TAG, "Ubuntu region pending", e);
        }
    }

    private boolean applyResolvedRegion(String language, String zone) throws IOException, InterruptedException {
        if (!installed()) throw new IOException("Ubuntu is not installed");
        boolean setLanguage = !language.equals(ubuntuLanguage());
        if (!setLanguage && zone.equals(ubuntuTimeZone())) return false;
        if (!ubuntuLanguages().contains(language) || !ubuntuTimeZones().contains(zone))
            throw new IOException("Unknown Ubuntu language or time zone");
        shm().mkdirs();
        Os_chmod(shm(), 01777);
        writeAsset("xdesx-region");
        ProcessBuilder b = new ProcessBuilder(containerCmd("/usr/local/bin/xdesx-region",
                "XDESX_LANG=" + language, "XDESX_ZONE=" + zone, "XDESX_SET_LANG=" + setLanguage));
        b.environment().remove("LD_PRELOAD");
        File tzdata = androidZoneDatabase();
        if (tzdata.canRead()) b.redirectInput(tzdata);
        b.redirectErrorStream(true).redirectOutput(ProcessBuilder.Redirect.appendTo(new File(logDir(), "region.log")));
        Process process = b.start();
        try {
            process.getOutputStream().close();
            if (process.waitFor() != 0)
                throw new IOException("Ubuntu region: " + tail(new File(logDir(), "region.log"), 2).trim());
        } finally {
            if (process.isAlive()) process.destroy();
        }
        if (setLanguage && sshEnabled()) writeSshKeys();
        return true;
    }

    private List<String> containerCmd(File desktop, String script, String... env) {
        List<String> cmd = new ArrayList<>();
        cmd.add(burrow());
        cmd.add("-r"); cmd.add(rootfs.getPath());
        cmd.add("-b"); cmd.add("/dev");
        cmd.add("-b"); cmd.add(shm().getPath() + ":/dev/shm");
        cmd.add("-b"); cmd.add("/proc");
        cmd.add("-b"); cmd.add("/sys");
        // The home XDesk keeps (a reset leaves it) is the user xdesk's; root's own /root is the system's
        new File(rootfs, "home/xdesk").mkdirs();  // the binding's place, in a system from before too
        // -B: symlinks in the home are guest paths. Left to the kernel (-b), an absolute one resolved on Android's
        // tree: ~/xdesx -> /mnt/xdesx was dead, and so was every Wine prefix there (its DLLs and z: -> /).
        cmd.add("-B"); cmd.add(home.getPath() + ":/home/xdesk");
        // GUI apps inherit the session's binds. The separate launch client only writes to its request pipe.
        boolean usesVendorPreference = (desktop != null && "/usr/local/bin/xdesk-session".equals(script))
                || (xdesx() && "/usr/local/bin/xdesk-sshd".equals(script));
        boolean vendorSession = (desktop != null && VENDOR_PROBE.equals(script))
                || (usesVendorPreference && vendorDriverSelected());
        if (vendorSession) {
            // -k: Qualcomm's driver loads from these and from its bundle, also inside a sandbox that pivots into a
            // root of its own (bwrap: the Steam Runtime, Flatpak), which shares neither /usr/local nor /linkerconfig.
            for (String path : new String[]{"/system", "/system_ext", "/product", "/vendor", "/apex", "/linkerconfig"}) {
                cmd.add("-b");
                cmd.add(path);
                cmd.add("-k");
                cmd.add(path);
            }
            cmd.add("-k");
            cmd.add("/usr/local/lib/xdesx-gpu");
        }
        boolean userSession = "/usr/local/bin/xdesk-session".equals(script)
                || "/usr/local/bin/xdesk-sshd".equals(script);
        // Exit supervision recovers a dead thread's robust futexes; it cannot be had without trapping mmap,
        // munmap and mremap in every program of the session, so it is opt-in: the marker file asks for it.
        if (desktop != null && "/usr/local/bin/xdesk-session".equals(script)
                && new File(home, ".config/burrow/robust-desktop").isFile()) {
            cmd.add("--robust");
        }
        // Opt-in syscall statistics, to profile Burrow on real workloads: the session and everything it starts
        // count into one file per session (~/.cache/burrow/session-<time>.stats, read with Burrow's tools/stats.py).
        if (desktop != null && "/usr/local/bin/xdesk-session".equals(script)
                && new File(home, ".config/burrow/stats").isFile()) {
            File dir = new File(home, ".cache/burrow");
            dir.mkdirs();
            cmd.add("-s");
            cmd.add(new File(dir, "session-" + System.currentTimeMillis() / 1000 + ".stats").getPath());
        }
        boolean phoneStorage = userSession && PhoneStorage.bind(cmd, rootfs);
        boolean removable = userSession && removableStorage.bindRemovable(cmd, rootfs);
        // A launcher client only hands a request to the session FIFO. Resolving Android's
        // external files directory here can wait on removable media before the app even starts.
        boolean launchClient = "/usr/local/bin/xdesk-launch".equals(script);
        File shared = launchClient ? null : XdesxFiles.sharedRoot(c);
        // The character devices this session presents, by the number a program that holds one stats: the GPU's node
        // (DriBindings) and the cameras (VideoTree) each name theirs in the session's own directory, and it is bound
        // whole, because a binding's guest path cannot hold the ':' /sys/dev/char's names have. In the session's /tmp,
        // which the guest has at once: a camera plugged in while the desktop runs is named there as it appears.
        CharTree chars = new CharTree(desktop != null ? new File(desktop, "linux-tmp") : new File(rootfs, "tmp"));
        // The phone's GPU where a Linux program looks for one: /dev/dri/renderD128 and the sysfs tree that makes it a
        // PCI display device (DriBindings), whichever Vulkan driver the session draws with: finding the GPU is not
        // drawing with it, and libpci (xdesk-core's Depends) makes Chrome's GPU process exit when /sys/bus/pci cannot be
        // read. The vendor driver's probe and a launch client (which only writes to the session's FIFO) need no node.
        boolean vendorProbe = desktop != null && VENDOR_PROBE.equals(script);
        if (!launchClient && !vendorProbe) {
            cmd.add("-B"); cmd.add(chars.directory().getPath() + ":/sys/dev/char");
        }
        if (!launchClient && !vendorProbe && DriBindings.phoneGpu()) {
            try (InputStream dri = c.getAssets().open("linux/prepare-dri.sh")) {
                DriBindings.add(cmd, base, home, dri, chars);
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
                throw new IllegalStateException("GPU node preparation interrupted", e);
            } catch (IOException e) {
                // The session runs without it, as before: /dev/kgsl-3d0 is still there for --hardware-video-device-path.
                Log.w(TAG, "No discoverable GPU node", e);
            }
        }
        if (shared != null) {
            new File(rootfs, "mnt/xdesx").mkdirs();
            cmd.add("-b"); cmd.add(shared.getPath() + ":/mnt/xdesx");
            try {
                android.system.Os.symlink("/mnt/xdesx", new File(home, "xdesx").getPath());
            } catch (android.system.ErrnoException e) {
                if (e.errno != android.system.OsConstants.EEXIST) Log.w(TAG, "Home shortcut", e);
            }
        }
        if (desktop != null) {
            // APT stages absolute links to guest archives here before calling dpkg --recursive.
            cmd.add("-B"); cmd.add(new File(desktop, "linux-tmp").getPath() + ":/tmp");
            cmd.add("-b"); cmd.add(new File(desktop, "tmp/.X11-unix").getPath() + ":/tmp/.X11-unix");
            // The phone's cameras in /sys, as the kernel has them: LinuxCamera writes an entry per camera (the name,
            // the device number, the uevent), and Burrow makes the nodes themselves - /dev/video0 and up. -B: the
            // links in the entries are guest paths.
            File video = new File(desktop, "linux-tmp/" + VideoTree.DIRECTORY);
            video.mkdirs();
            cmd.add("-B"); cmd.add(video.getPath() + ":/sys/class/video4linux");
        }
        cmd.add("-w"); cmd.add("/root");
        cmd.add("--");
        cmd.add("/usr/bin/env"); cmd.add("-i");
        cmd.add("PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin");
        cmd.add("HOME=/root"); cmd.add("USER=root"); cmd.add("LOGNAME=root"); cmd.add("SHELL=/bin/bash");
        cmd.add("TERM=xterm-256color");
        if (vendorSession) {
            cmd.add("XDESX_VENDOR_VULKAN=1");
            cmd.add("HYBRIS_ANDROID_SDK_VERSION=" + android.os.Build.VERSION.SDK_INT);
        }
        if (phoneStorage) cmd.add("XDESK_PHONE_STORAGE=1");
        if (removable) cmd.add("XDESX_REMOVABLE_STORAGE=1");
        // English; the system's own locale (update-locale, /etc/default/locale) wins in xdesk-session
        cmd.add("LANG=en_US.UTF-8");
        cmd.add("DISPLAY=" + (desktop == null ? DISPLAY : ":19"));
        cmd.add("XDESK_GPU=" + (gpu() ? "1" : "0"));
        for (String e : env) cmd.add(e);
        cmd.add("/bin/sh"); cmd.add(script);
        return cmd;
    }

    /**
     * XDesk's side of the system (the package xdesk-core) at the version this app needs: xdesk-update checks, and
     * installs from XDesk's repository when it is older. Quick when nothing is to do; while it installs, the status
     * says so. Whatever happens the desktop starts (a system without the package runs as before).
     */
    private void updateSystem() throws IOException, InterruptedException {
        updateSystem(true);
    }

    /**
     * The install's third step, after unpacking: xdesx's core (xdesk-core: the user, PipeWire, python3 for the app
     * launcher, the GPU drivers) and the file chooser, so the first desktop start finds a complete system instead of
     * installing them while the user waits on a program. Ubuntu counts as installed (.xdesk-ok) only after it: a
     * failure is a failed install, retried from the kept image.
     */
    private boolean installCore() throws IOException, InterruptedException {
        set(State.INSTALLING, c.getString(R.string.xd_bl_installing_core));
        int exit;
        try {
            writeGuestNetwork();
            // A dpkg the last attempt left half-configured (or the user's own apt, interrupted) is finished first
            repairSystem();
            exit = updateSystem(false, true);
        } catch (IOException e) {
            Log.w(TAG, "xdesk-update", e);
            exit = -1;
        }
        if (exit != 0) {
            errorCode = "core";
            error = c.getString(exit == 4 ? R.string.xd_bl_core_unavailable : R.string.xd_bl_core_failed);
            appendLog("ERROR core " + error + " (xdesk-update exit " + exit + ")");
            return false;
        }
        new FileOutputStream(new File(rootfs, ".xdesk-ok")).close();
        appendLog("install: xdesk-core " + coreFound + " (needed " + coreNeed + ")");
        return true;
    }

    /** @param shows whether the state says it is updating (a desktop's start); SSH alone changes no state */
    private void updateSystem(boolean shows) throws IOException, InterruptedException {
        updateSystem(shows, false);
    }

    /**
     * Runs xdesk-update in the container. It is killed at a deadline rather than left to hang, but nothing it wrote may
     * be left half-done: the marker in the system says an install was in progress, and the next start — and the next
     * install — runs {@link #repairSystem()} first. An install gets longer than a start's five minutes, because that
     * deadline could cut dpkg in the middle of configuring packages.
     *
     * @return xdesk-update's exit status, -1 when it was stopped at the deadline. 4: the repository has no xdesk-core
     *     as new as this app needs (the app is ahead of what was published).
     */
    private int updateSystem(boolean shows, boolean install) throws IOException, InterruptedException {
        writeAsset("xdesk-update");
        File marker = new File(rootfs, "tmp/xdesk-updating");
        marker.delete();
        File installing = new File(rootfs, MARK_INSTALLING);
        try {
            File dir = installing.getParentFile();
            if (dir != null && !dir.isDirectory()) dir.mkdirs();
            installing.createNewFile();
        } catch (IOException e) {
            Log.w(TAG, "install marker", e);
        }
        ProcessBuilder u = new ProcessBuilder(containerCmd("/usr/local/bin/xdesk-update",
                "XDESX_APPS_ONLY=" + (xdesx() ? "1" : "0")));
        u.environment().remove("LD_PRELOAD");
        u.redirectErrorStream(true).redirectOutput(ProcessBuilder.Redirect.appendTo(new File(logDir(), "update.log")));
        Process p = u.start();
        long deadline = System.currentTimeMillis() + (install ? INSTALL_UPDATE_WAIT_MS : UPDATE_WAIT_MS);
        boolean shown = false;
        try {
            while (!p.waitFor(200, java.util.concurrent.TimeUnit.MILLISECONDS)) {
                if (shows && !shown && marker.exists()) {
                    shown = true;
                    set(State.STARTING, c.getString(R.string.xd_bl_updating));
                }
                if (System.currentTimeMillis() > deadline) {
                    appendLog("xdesk-update: still running after " + (install ? INSTALL_UPDATE_WAIT_MS : UPDATE_WAIT_MS) / 1000
                            + " s, starting without it (the next start finishes it)");
                    // Its own child writes the package database: a TERM first, so dpkg stops at a package boundary
                    p.destroy();
                    if (!p.waitFor(10, java.util.concurrent.TimeUnit.SECONDS)) p.destroyForcibly();
                    break;
                }
            }
        } catch (InterruptedException interrupted) {
            p.destroy();
            throw interrupted;
        } finally {
            marker.delete();
        }
        if (shown) set(State.STARTING, c.getString(R.string.xd_bl_starting_x));
        int exit = p.isAlive() ? -1 : p.exitValue();
        readUpdateResult();
        if (exit != 0) appendLog("xdesk-update: exit " + exit);
        if (exit == 0) new File(rootfs, MARK_INSTALLING).delete();
        return exit;
    }

    /**
     * xdesk-update's last word about the core: which version it found and the version this app needs. Read from
     * update.log's tail, where the guest writes it ("xdesk-update: result=up-to-date found=26 need=26"): a silent
     * version skew was how a desktop kept running an older core with nothing saying so.
     */
    private String coreFound = "?", coreNeed = "?";

    private void readUpdateResult() {
        String log = tail(new File(logDir(), "update.log"), 40);
        for (String line : log.split("\n")) {
            int at = line.indexOf("xdesk-update: result=");
            if (at < 0) continue;
            for (String field : line.substring(at).split(" ")) {
                if (field.startsWith("found=")) coreFound = field.substring(6);
                else if (field.startsWith("need=")) coreNeed = field.substring(5);
            }
        }
        Log.i(TAG, "xdesk-update: core " + coreFound + ", this app needs " + coreNeed);
    }

    /**
     * Finishes whatever dpkg was doing when the app was killed: xdesk-repair inside the container (a no-op that returns
     * in a fraction of a second when the database is coherent). Cheap enough for every start, and the reason a killed
     * update no longer means a system that never installs anything again.
     */
    void repairSystem() {
        try {
            // containerCmd binds /dev/shm: it has to exist even for a script that never touches it (a fresh install's
            // first repair runs before any session made it)
            shm().mkdirs();
            Os_chmod(shm(), 01777);
            writeAsset("xdesk-repair");
            ProcessBuilder b = new ProcessBuilder(containerCmd("/usr/local/bin/xdesk-repair"));
            b.environment().remove("LD_PRELOAD");
            b.redirectErrorStream(true).redirectOutput(ProcessBuilder.Redirect.appendTo(new File(logDir(), "update.log")));
            Process p = b.start();
            if (!p.waitFor(REPAIR_WAIT_MS, java.util.concurrent.TimeUnit.MILLISECONDS)) {
                appendLog("xdesk-repair: still running, the next start finishes it");
                p.destroyForcibly();
            } else if (p.exitValue() != 0) {
                appendLog("xdesk-repair: exit " + p.exitValue());
            }
            new File(rootfs, MARK_INSTALLING).delete();
        } catch (IOException | InterruptedException e) {
            appendLog("xdesk-repair: " + e);
        }
    }

    private synchronized void prepareGpuBundle() throws IOException {
        String id = gpuBundleId();
        File dir = new File(rootfs, "usr/local/lib/xdesx-gpu");
        if (!dir.isDirectory() && !dir.mkdirs()) throw new IOException("Cannot create GPU runtime directory");
        File archive = new File(dir, id + ".tgz");
        if (!new File(dir, id + "/.ready").isFile() && !archive.isFile()) {
            File tmp = File.createTempFile("gpu-", ".part", dir);
            try {
                try (InputStream in = c.getAssets().open("linux/xdesx-gpu.tgz")) {
                    java.nio.file.Files.copy(in, tmp.toPath(), java.nio.file.StandardCopyOption.REPLACE_EXISTING);
                }
                java.nio.file.Files.move(tmp.toPath(), archive.toPath(), java.nio.file.StandardCopyOption.ATOMIC_MOVE);
            } finally { tmp.delete(); }
        }
        writeAsset("xdesx-gpu-env");
        writeAsset("xdesx-wine-vulkan");
        writeAsset("xdesx-gpu.id");
    }

    /** Scripts come with the app (assets/linux), so changing them needs no new image. */
    private void writeAsset(String name) throws IOException {
        File f = new File(rootfs, "usr/local/bin/" + name);
        f.getParentFile().mkdirs();
        f.delete();
        try (InputStream in = c.getAssets().open("linux/" + name); OutputStream out = new FileOutputStream(f)) {
            byte[] buf = new byte[8192];
            for (int n; (n = in.read(buf)) > 0; ) out.write(buf, 0, n);
        }
        Os_chmod(f, 0755);
    }

    private File shm() { return new File(base, "shm"); }

    private String burrow() { return c.getApplicationInfo().nativeLibraryDir + "/libburrow.so"; }

    // ---- The guest's view of the phone's network ------------------------------------------------------------
    //
    // The guest has no network namespace: it is the phone's stack, interfaces and routes. What it cannot have by
    // itself is Android's *policy* - nameservers, search domains, an HTTP proxy, whether IPv6 is routable - and that
    // changes while a session runs (Wi-Fi to mobile to a VPN), which used to leave a stale /etc/resolv.conf behind
    // (survey 6.2, risk 1). Written here, at every start and again on every default-network change.

    /** Registered while a session runs: the default network changed, so the guest's network files are stale. */
    private ConnectivityManager.NetworkCallback guestNetwork;

    /** Starts following the default network; called when a session (desktop or SSH) comes up. */
    private void watchGuestNetwork() {
        if (guestNetwork != null) return;
        ConnectivityManager cm = c.getSystemService(ConnectivityManager.class);
        if (cm == null) return;
        ConnectivityManager.NetworkCallback callback = new ConnectivityManager.NetworkCallback() {
            @Override public void onAvailable(Network network) { writeGuestNetwork(); }
            @Override public void onLinkPropertiesChanged(Network network, LinkProperties links) { writeGuestNetwork(); }
            @Override public void onLost(Network network) { main.post(() -> writeGuestNetwork()); }
        };
        try {
            cm.registerDefaultNetworkCallback(callback, main);
            guestNetwork = callback;
        } catch (RuntimeException e) {
            Log.w(TAG, "network callback", e);
        }
    }

    /** Stops following it: no session is left to tell. */
    private void unwatchGuestNetwork() {
        ConnectivityManager.NetworkCallback callback = guestNetwork;
        if (callback == null) return;
        guestNetwork = null;
        try { c.getSystemService(ConnectivityManager.class).unregisterNetworkCallback(callback); }
        catch (RuntimeException e) { Log.w(TAG, "network callback", e); }
    }

    /**
     * The phone's DNS servers, search domains, proxy and IPv6 policy for the container (Android has no resolv.conf
     * of its own). A VPN's LinkProperties are what getDnsServers() answers while the tunnel is the default network,
     * so split DNS arrives here too; a name that is not in the search list is still tried as-is (ndots:2 keeps the
     * common `host.example.com` from being tried as `host.example.com.<search>` first).
     */
    private void writeGuestNetwork() {
        ConnectivityManager cm = c.getSystemService(ConnectivityManager.class);
        Network n = cm == null ? null : cm.getActiveNetwork();
        LinkProperties lp = n == null ? null : cm.getLinkProperties(n);
        StringBuilder sb = new StringBuilder();
        StringBuilder search = new StringBuilder();
        boolean ipv6Route = false;
        try {
            if (lp != null) {
                for (InetAddress a : lp.getDnsServers()) sb.append("nameserver ").append(a.getHostAddress()).append('\n');
                String domains = lp.getDomains();
                if (domains != null && !domains.trim().isEmpty()) search.append(domains.trim().replace(',', ' '));
                for (android.net.RouteInfo route : lp.getRoutes())
                    if (route.isDefaultRoute() && route.getDestination().getAddress() instanceof java.net.Inet6Address)
                        ipv6Route = true;
            }
        } catch (RuntimeException e) {
            Log.w(TAG, "dns", e);
        }
        if (sb.length() == 0) sb.append("nameserver 1.1.1.1\nnameserver 8.8.8.8\n");
        sb.append(search.length() > 0 ? "search " + search + "\n" : "");
        sb.append("options edns0 ndots:2\n");
        writeGuestFile("etc/resolv.conf", sb.toString(), 0644);
        writeGuestHosts();
        // IPv6 end to end, or not at all: without a v6 default route every AAAA answer is a stall (a client tries it,
        // waits, then falls back). gai.conf's precedence makes IPv4 the first address a name resolves to; with a v6
        // route the file is the system's again.
        if (ipv6Route) {
            new File(rootfs, "etc/gai.conf").delete();
        } else {
            writeGuestFile("etc/gai.conf",
                "# Written by XDesk: this phone has no IPv6 default route, so a name's IPv4 address is preferred and\n"
                + "# an AAAA answer never costs a wait. XDesk removes this file when IPv6 is routable.\n"
                + "precedence ::ffff:0:0/96  100\n", 0644);
        }
        writeGuestProxy(lp == null ? null : lp.getHttpProxy());
    }

    /** /etc/hosts: the guest's own name, so `getent hosts <name>` and InetAddress.getLocalHost() work (survey 6.2). */
    private void writeGuestHosts() {
        File file = new File(rootfs, "etc/hosts");
        String name = "xdesk";
        try {
            String host = new String(java.nio.file.Files.readAllBytes(new File(rootfs, "etc/hostname").toPath()),
                StandardCharsets.UTF_8).trim();
            if (!host.isEmpty()) name = host.split("\\s+")[0];
        } catch (IOException | RuntimeException ignored) {
            // the image's default name, as uname() reports it
        }
        StringBuilder sb = new StringBuilder();
        try {
            if (file.isFile()) {
                boolean ours = false;
                for (String line : java.nio.file.Files.readAllLines(file.toPath(), StandardCharsets.UTF_8)) {
                    if (line.startsWith(HOSTS_BEGIN)) { ours = true; continue; }
                    if (line.startsWith(HOSTS_END)) { ours = false; continue; }
                    if (!ours) sb.append(line).append('\n');
                }
            }
        } catch (IOException e) {
            Log.w(TAG, "hosts", e);
        }
        if (sb.length() == 0 || sb.indexOf("localhost") < 0)
            sb.insert(0, "127.0.0.1 localhost\n::1 localhost ip6-localhost ip6-loopback\n");
        sb.append(HOSTS_BEGIN).append('\n');
        sb.append("127.0.1.1 ").append(name).append('\n');
        sb.append(HOSTS_END).append('\n');
        writeGuestFile("etc/hosts", sb.toString(), 0644);
    }

    /**
     * Android's HTTP proxy, when it has one: the environment a desktop program and apt read. A PAC file cannot be
     * turned into a fixed proxy; the environment says where it is and apt stays direct (a NOTE, MANUAL.md).
     */
    private void writeGuestProxy(android.net.ProxyInfo proxy) {
        File apt = new File(rootfs, "etc/apt/apt.conf.d/50-xdesk-proxy");
        File env = new File(rootfs, "etc/xdesk/proxy.env");
        File profile = new File(rootfs, "etc/profile.d/xdesk-proxy.sh");
        if (proxy == null) {
            env.delete();
            apt.delete();
            profile.delete();
            return;
        }
        String host = proxy.getHost();
        int port = proxy.getPort();
        String pac = proxy.getPacFileUrl() == null ? "" : proxy.getPacFileUrl().toString();
        StringBuilder sb = new StringBuilder();
        sb.append("# Written by XDesk from Android's network settings; read by xdesk-session.\n");
        if (host != null && !host.isEmpty()) {
            String url = "http://" + host + ":" + port;
            sb.append("export http_proxy=").append(url).append('\n');
            sb.append("export https_proxy=").append(url).append('\n');
            sb.append("export HTTP_PROXY=$http_proxy HTTPS_PROXY=$https_proxy\n");
            sb.append("export no_proxy=localhost,127.0.0.1,::1\n").append("export NO_PROXY=$no_proxy\n");
            writeGuestFile("etc/apt/apt.conf.d/50-xdesk-proxy",
                "// Written by XDesk from Android's network settings: the proxy apt uses.\n"
                + "Acquire::http::Proxy \"" + url + "\";\nAcquire::https::Proxy \"" + url + "\";\n", 0644);
            // A login shell over SSH, and the desktop's terminal, read /etc/profile.d: the same values without sshd's
            // SetEnv (OpenSSH keeps only its first SetEnv line, which the GPU variables already use).
            writeGuestFile("etc/profile.d/xdesk-proxy.sh", sb.toString(), 0644);
        } else {
            if (!pac.isEmpty()) sb.append("export XDESK_PROXY_PAC=").append(pac).append('\n');
            apt.delete();
            profile.delete();
        }
        writeGuestFile("etc/xdesk/proxy.env", sb.toString(), 0644);
    }

    private static final String HOSTS_BEGIN = "# >>> XDesk";
    private static final String HOSTS_END = "# <<< XDesk";

    /** Writes a file of the guest's system, atomically, with its mode. */
    private void writeGuestFile(String path, String text, int mode) {
        File file = new File(rootfs, path);
        File dir = file.getParentFile();
        if (dir != null) dir.mkdirs();
        File tmp = new File(dir, file.getName() + ".xdesk-tmp");
        try {
            try (FileWriter w = new FileWriter(tmp)) {
                w.write(text);
            }
            Os_chmod(tmp, mode);
            try {
                java.nio.file.Files.move(tmp.toPath(), file.toPath(),
                    java.nio.file.StandardCopyOption.ATOMIC_MOVE, java.nio.file.StandardCopyOption.REPLACE_EXISTING);
            } catch (java.nio.file.AtomicMoveNotSupportedException e) {
                java.nio.file.Files.move(tmp.toPath(), file.toPath(),
                    java.nio.file.StandardCopyOption.REPLACE_EXISTING);
            }
        } catch (IOException e) {
            Log.w(TAG, "write " + path, e);
        } finally {
            tmp.delete();
        }
    }

    /**
     * When the user last stopped, reset or removed the system: its X then ends on purpose. XDesk heard only Termux's
     * "xdesk stop" (DesktopSession), so every stop of the built-in Linux read as a crash (24 November).
     */
    private volatile long userStopAt;

    /** The built-in Linux's X ending now is the user's doing: they stopped, reset or removed it a moment ago. */
    boolean stoppedByUserRecently() {
        return userStopAt != 0 && android.os.SystemClock.elapsedRealtime() - userStopAt < 20000;
    }

    void stop() {
        userStopAt = android.os.SystemClock.elapsedRealtime();
        // The user's own end: nothing brings it back by itself, whether this runs now or after the start in flight
        setWanted(false);
        if (!begin()) { ask(ASKED_STOP); return; }
        set(State.STOPPING, null);
        new Thread(() -> {
            // With SSH access on, stopping the desktop leaves SSH running: the way in without a screen (owner,
            // 23 November). Its own switch stops it; reset and remove stop everything
            boolean keepSsh = sshEnabled() && sshRunning();
            stopNow(keepSsh);
            if (!keepSsh) LinuxService.stopIfIdle(c);
            end(installed() ? State.STOPPED : State.NOT_INSTALLED);
        }, "builtin-linux-stop").start();
    }

    /**
     * The desktop's two processes as this start made them: its X server and its session. Watched, because either one
     * ending alone is a desktop that nothing draws on and nothing ends - the X stays after the session exits (the black
     * screen of beta.48: an X server with a pointer, and the app saying RUNNING), and the session stays after the X
     * dies. Neither is a restart (docs/LIFECYCLE.md): the rest of the session is ended and the state says STOPPED, so
     * the phone, the panel's page and the next start see the desktop as it is.
     */
    private volatile Process desktopX, desktopSession;

    private void watchDesktop(final Process x, final Process session) {
        watchEnd(x, "the X server");
        watchEnd(session, "the session");
    }

    private void watchEnd(final Process process, final String what) {
        new Thread(() -> {
            int exit;
            try { exit = process.waitFor(); }
            catch (InterruptedException e) { Thread.currentThread().interrupt(); return; }
            desktopEnded(process, what, exit);
        }, "builtin-linux-desktop").start();
    }

    private void desktopEnded(Process process, String what, int exit) {
        if (process != desktopX && process != desktopSession) return;   // an earlier start's, counted by its own stop
        if (busy) return;                                               // a start or a stop owns the state
        appendLog(what + " ended (exit " + exit + "): ending the rest of the session");
        new Thread(() -> {
            if (!begin()) return;
            set(State.STOPPING, null);
            stopNow(sshEnabled() && sshRunning());
            end(State.STOPPED);
        }, "builtin-linux-desktop-end").start();
    }

    /**
     * Ends the session and the X server: every process of ours running Burrow or named as the X server. One system
     * has one session, so this is also what ends the *other* one: whichever started last wins (BuiltinLinux owns the
     * rootfs, the home and /dev/shm for both).
     */
    private void stopNow() {
        stopNow(false);
    }

    /**
     * The app session (XdesxLinux) is starting: everything of the session that is still there ends first - the desktop,
     * or what an ended session left behind (a sound server, a camera daemon, a browser). Both would be one system's
     * session — one rootfs, one /dev/shm, one home, one dpkg, one sound server — and nothing stopped two of them
     * running at once (survey 8.2), nor a new one starting next to the leftovers of an old one (a desktop with no
     * microphone, beta.32). The other direction needs nothing here: the desktop's start ends everything of ours already
     * (stopNow), so every session ends through this class, whichever product started it.
     *
     * <p>Synchronous, for the caller that is about to start: SSH stays if it runs on its own, as after a user stop.
     *
     * @return true when something of a session ran and was ended
     */
    synchronized boolean endForAppSession() {
        if (ours(true).isEmpty()) return false;
        boolean keepSsh = sshEnabled() && sshRunning();
        appendLog("the app session starts: ending the session that runs (one session per system)"
                + (keepSsh ? ", SSH kept" : ""));
        // A deliberate end like the user's own: nothing brings the desktop back, and X dying is not an incident here
        userStopAt = android.os.SystemClock.elapsedRealtime();
        setWanted(false);
        stopNow(keepSsh);
        LinuxService.stopIfIdle(c);
        changed();
        return true;
    }

    /** How long the session's processes get between SIGTERM and SIGKILL. */
    private static final int STOP_GRACE_MS = 2000;

    /**
     * As stopNow(); keepSsh leaves the SSH server and its sessions running (the desktop restarting, not the system
     * stopping).
     *
     * <p>SIGTERM first: a Burrow loader ends its whole tree on it (main.c kill_tree, and every orphan of the container
     * is its child by subreaper), so the tree of each session goes with one signal. What is left after
     * {@link #STOP_GRACE_MS} gets SIGKILL - and anything that outlives that is said in the log, because the next
     * session would find it in its /tmp: a sound server of an ended session is a desktop with no microphone.
     */
    private void stopNow(boolean keepSsh) {
        List<Integer> pids = ours(keepSsh);
        if (pids.isEmpty()) return;
        appendLog("stopping " + pids.size() + " processes" + (keepSsh ? " (SSH kept)" : "") + ": " + pids);
        for (int p : pids) kill(p, OsConstants.SIGTERM);
        long deadline = android.os.SystemClock.uptimeMillis() + STOP_GRACE_MS;
        while (true) {
            pids = ours(keepSsh);
            if (pids.isEmpty() || android.os.SystemClock.uptimeMillis() >= deadline) break;
            try { Thread.sleep(100); } catch (InterruptedException e) { break; }
        }
        for (int p : pids) kill(p, OsConstants.SIGKILL);
        for (int i = 0; i < 20 && !(pids = ours(keepSsh)).isEmpty(); i++) {
            try { Thread.sleep(100); } catch (InterruptedException e) { break; }
        }
        if (!pids.isEmpty()) appendLog("still running after SIGKILL: " + pids);
        if (!keepSsh) unwatchGuestNetwork();
    }

    private List<Integer> ours(boolean keepSsh) {
        List<SessionProcesses.P> table = processes();
        List<Integer> out = ours(table);
        if (keepSsh) out.removeIf(p -> SessionProcesses.ssh(table, p));
        return out;
    }

    // ---- SSH access (the one way in to manage the system; n2ray/xdesk-linux docs/design-ssh-access.md) ----

    boolean sshEnabled() { return c.getSharedPreferences(PREFS, 0).getBoolean(PREF_SSH, false); }
    boolean sshLan() { return c.getSharedPreferences(PREFS, 0).getBoolean(PREF_SSH_LAN, false); }

    private void disableSshForMaintenance() {
        c.getSharedPreferences(PREFS, 0).edit().putBoolean(PREF_SSH, false).apply();
        c.stopService(new Intent(c, LinuxService.class));
    }

    /** On: the server starts now (alone, or next to the desktop). Off: it stops, with its sessions. */
    synchronized void setSsh(boolean on) {
        if (busy || sshPhase != SSH_IDLE) return;
        if (on) {
            if (!installed() || (xdesx() && sshKeys().isEmpty())) return;
            c.getSharedPreferences(PREFS, 0).edit().putBoolean(PREF_SSH, true).apply();
            startSsh();
        } else {
            // Off once its processes are gone, not before (owner, 24 November): the page says it is stopping meanwhile
            stopSsh(() -> c.getSharedPreferences(PREFS, 0).edit().putBoolean(PREF_SSH, false).apply());
        }
    }

    /** SSH between states: starting (until sshd runs) or stopping (until its processes are gone); else IDLE. */
    static final int SSH_IDLE = 0, SSH_STARTING = 1, SSH_STOPPING = 2;
    private volatile int sshPhase = SSH_IDLE;

    int sshPhase() { return sshPhase; }

    private void setSshPhase(int p) {
        sshPhase = p;
        changed();
        if (p == SSH_IDLE) idle();
    }

    /** sshd itself is up (not only Burrow's process that starts it). */
    boolean sshdUp() {
        try (BufferedReader reader = new BufferedReader(new FileReader(new File(rootfs, "run/sshd.pid")))) {
            int pid = Integer.parseInt(reader.readLine());
            List<SessionProcesses.P> table = processes();
            return pid > 1 && ours(table).contains(pid) && SessionProcesses.ssh(table, pid);
        } catch (IOException | NumberFormatException e) { return false; }
    }

    /** Also from the local network and Tailscale (else 127.0.0.1 only): a running server restarts with it. */
    synchronized void setSshLan(boolean on) {
        if (busy || sshPhase != SSH_IDLE || sshLan() == on) return;
        c.getSharedPreferences(PREFS, 0).edit().putBoolean(PREF_SSH_LAN, on).apply();
        if (sshRunning()) restartSsh();
    }

    /** The public keys allowed in, one per line as in authorized_keys. */
    List<String> sshKeys() {
        List<String> out = new ArrayList<>();
        for (String k : c.getSharedPreferences(PREFS, 0).getString(PREF_SSH_KEYS, "").split("\n"))
            if (!k.trim().isEmpty()) out.add(k.trim());
        return out;
    }

    /** Adds one OpenSSH public key. Options and additional lines are not accepted. */
    synchronized boolean addSshKey(String key) {
        if (key == null || busy || !installed()) return false;
        String k = key.trim();
        if (k.length() > 16384 || k.indexOf('\n') >= 0 || k.indexOf('\r') >= 0 || k.indexOf('\0') >= 0) return false;
        String[] parts = k.split("[ \\t]+", 3);
        if (parts.length < 2 || !parts[0].matches("ssh-ed25519|ssh-rsa|ecdsa-sha2-nistp(256|384|521)|sk-ssh-ed25519@openssh\\.com|sk-ecdsa-sha2-nistp256@openssh\\.com"))
            return false;
        try {
            byte[] blob = java.util.Base64.getDecoder().decode(parts[1]);
            int size = parts[0].length();
            if (blob.length <= 8 + size || java.nio.ByteBuffer.wrap(blob).getInt() != size ||
                !new String(blob, 4, size, StandardCharsets.US_ASCII).equals(parts[0])) return false;
        } catch (IllegalArgumentException badEncoding) { return false; }
        List<String> keys = sshKeys();
        for (String existing : keys) {
            String[] fields = existing.split("[ \\t]+", 3);
            if (fields.length >= 2 && fields[1].equals(parts[1])) return true;
        }
        keys.add(String.join(" ", parts));
        return saveSshKeys(keys);
    }

    synchronized boolean removeSshKey(String key) {
        if (busy || !installed()) return false;
        List<String> keys = sshKeys();
        keys.remove(key);
        return saveSshKeys(keys);
    }

    private boolean saveSshKeys(List<String> keys) {
        try {
            writeSshKeys(keys);
            if (!c.getSharedPreferences(PREFS, 0).edit().putString(PREF_SSH_KEYS, String.join("\n", keys)).commit())
                throw new IOException("Could not persist SSH key list");
            changed();
            return true;
        } catch (IOException e) {
            fail(c.getString(R.string.xd_bl_ssh_failed), e);
            changed();
            return false;
        }
    }

    private synchronized void writeSshKeys() throws IOException { writeSshKeys(sshKeys()); }

    private void writeSshKeys(List<String> keys) throws IOException {
        File dir = new File(rootfs, "etc/xdesk/ssh");
        java.nio.file.Files.createDirectories(dir.toPath());
        File file = File.createTempFile("keys-", ".tmp", dir);
        try {
            try (FileWriter writer = new FileWriter(file)) {
                // sshd reads key options for each login. Refreshing LANG therefore
                // reaches fresh shells and commands without dropping established sessions.
                String prefix = xdesx() ? "environment=\"LANG=" + ubuntuLanguage() + "\" " : "";
                for (String key : keys) writer.write(prefix + key + "\n");
            }
            Os_chmod(file, 0600);
            java.nio.file.Files.move(file.toPath(), new File(dir, "authorized_keys").toPath(),
                    java.nio.file.StandardCopyOption.ATOMIC_MOVE, java.nio.file.StandardCopyOption.REPLACE_EXISTING);
        } finally { java.nio.file.Files.deleteIfExists(file.toPath()); }
    }

    boolean sshRunning() {
        List<SessionProcesses.P> table = processes();
        for (int p : ours(table)) if (SessionProcesses.ssh(table, p)) return true;
        return false;
    }

    /** Starts the SSH server if it is on and not running: with the desktop, or alone (the system in the background). */
    synchronized void startSsh() {
        if (busy || !installed() || !sshEnabled() || sshRunning() || sshPhase != SSH_IDLE) return;
        setSshPhase(SSH_STARTING);
        new Thread(() -> {
            try {
                try { LinuxService.start(c, false); }
                catch (RuntimeException e) { throw new IOException("Could not start SSH foreground service", e); }
                clearSystemTmp();
                // A dpkg left half-done by a kill is finished before anything else touches the package database
                repairSystem();
                shm().mkdirs();
                Os_chmod(shm(), 01777);
                writeGuestNetwork();
                // Without a desktop (no screen, SSH alone) the system is kept current all the same: xdesk-core at the
                // version this app needs (quick when it is; after a desktop start it already is)
                if (xdesx()) {
                    syncRegionAtStartup();
                } else {
                    try { updateSystem(false); }
                    catch (IOException e) { Log.w(TAG, "update before SSH", e); }
                }
                writeSshKeys();
                // Same for a session that only has SSH: a vendor-enabled one unpacks the bundle for its Vulkan runtime.
                if (xdesx()) prepareGpuBundle();
                writeAsset("xdesk-sshd");
                ProcessBuilder b = new ProcessBuilder(containerCmd("/usr/local/bin/xdesk-sshd",
                    "XDESK_SSH_PORT=" + sshPort(), "XDESX_MANAGED_SSH=" + (xdesx() ? "1" : "0"), "XDESK_SSH_LAN=" + (sshLan() ? "1" : "0")));
                b.environment().remove("LD_PRELOAD");
                b.redirectErrorStream(true).redirectOutput(ProcessBuilder.Redirect.appendTo(new File(logDir(), "ssh.log")));
                Process sshd = b.start();
                // Starting until sshd itself runs (or its script gave up: no openssh-server, a bad configuration)
                for (int i = 0; i < 100 && !sshdUp() && sshd.isAlive(); i++) Thread.sleep(100);
                if (!sshdUp()) {
                    endSsh();
                    throw new IOException(tail(new File(logDir(), "ssh.log"), 2).trim());
                }
                appendLog("SSH started (port " + sshPort() + (sshLan() ? ", network" : ", this phone only") + ")");
                watchGuestNetwork();
                watchSshExit(sshd);
            } catch (IOException | InterruptedException e) {
                fail(c.getString(R.string.xd_bl_ssh_failed), e);
                LinuxService.stopIfIdle(c);
            } finally {
                setSshPhase(SSH_IDLE);
            }
        }, "builtin-linux-ssh").start();
    }

    private void watchSshExit(Process process) {
        new Thread(() -> {
            try { process.waitFor(); }
            catch (InterruptedException e) { Thread.currentThread().interrupt(); return; }
            synchronized (this) {
                if (sshPhase == SSH_IDLE && !sessionRunning()) {
                    LinuxService.stopIfIdle(c);
                    unwatchGuestNetwork();
                }
            }
            changed();
        }, "builtin-linux-ssh-exit").start();
    }

    /** Stops the SSH server and its sessions; the desktop stays. Without a desktop the app stops keeping it alive. */
    void stopSsh() {
        stopSsh(null);
    }

    /**
     * Stopping until every SSH process is gone: TERM, up to 5 s, then KILL and up to 2 s more. @param then runs once
     * they are (on this thread), before the page is told.
     */
    private synchronized void stopSsh(final Runnable then) {
        if (busy || sshPhase != SSH_IDLE) return;
        setSshPhase(SSH_STOPPING);
        new Thread(() -> {
            try {
                boolean any = endSsh();
                if (any) appendLog("SSH stopped");
                LinuxService.stopIfIdle(c);
                if (then != null) then.run();
            } finally {
                setSshPhase(SSH_IDLE);
            }
        }, "builtin-linux-ssh-stop").start();
    }

    /** Ends the SSH server and its sessions, waiting for them; true when there were any. */
    private boolean endSsh() {
        List<Integer> pids = new ArrayList<>();
        List<SessionProcesses.P> table = processes();
        for (int p : ours(table)) if (SessionProcesses.ssh(table, p)) pids.add(p);
        if (pids.isEmpty()) return false;
        for (int p : pids) kill(p, OsConstants.SIGTERM);
        for (int i = 0; i < 50 && sshRunning(); i++) {
            try { Thread.sleep(100); } catch (InterruptedException e) { break; }
        }
        table = processes();
        for (int p : ours(table)) if (SessionProcesses.ssh(table, p)) kill(p, OsConstants.SIGKILL);
        for (int i = 0; i < 20 && sshRunning(); i++) {
            try { Thread.sleep(100); } catch (InterruptedException e) { break; }
        }
        return true;
    }

    /** Running SSH again with the keys and settings of now (the page's Restart, the network switch). */
    synchronized void restartSsh() {
        if (busy || sshPhase != SSH_IDLE) return;
        setSshPhase(SSH_STOPPING);
        new Thread(() -> {
            endSsh();
            appendLog("SSH restarting");
            synchronized (this) {
                sshPhase = SSH_IDLE;
                startSsh();
            }
            changed();
            idle();
        }, "builtin-linux-ssh-restart").start();
    }

    /**
     * The whole command line. Burrow's own process carries its binds first and the guest's program last: SSH's was
     * 603 bytes with "xdesk-sshd" at 592, so the first 512 never named it, and every desktop start or stop took the
     * SSH server down with "SSH kept" in the log (owner, 24 November).
     */
    private static String cmdline(int pid) {
        try (FileInputStream in = new FileInputStream("/proc/" + pid + "/cmdline")) {
            java.io.ByteArrayOutputStream out = new java.io.ByteArrayOutputStream(1024);
            byte[] b = new byte[4096];
            for (int n; (n = in.read(b)) > 0 && out.size() < 65536; ) out.write(b, 0, n);
            return new String(out.toByteArray(), StandardCharsets.UTF_8).replace('\0', ' ').trim();
        } catch (IOException e) {
            return "";
        }
    }

    /**
     * The desktop runs: its X server and its guest session both (SessionProcesses.desktopRunning). An X server alone is
     * a screen with nothing on it - black but for the pointer - and beta.48 called that RUNNING while the session of the
     * desktop was gone: the app never noticed, nothing ended the X, and the only way back was a force-stop.
     */
    boolean running() {
        return SessionProcesses.desktopRunning(processes(), X_NAME, "DISPLAY=" + DISPLAY, SESSION);
    }

    /**
     * The sessions of the system that run: the desktop (X at :1) and the app session (XdesxLinux's guest). One at most
     * (endForAppSession); count > 1 is the state survey 8.2 found and nothing noticed.
     */
    int sessions() { return (running() ? 1 : 0) + (LinuxService.appsRunning() ? 1 : 0); }

    /**
     * True while anything of the system runs or is coming up — a session, SSH on its own, a desktop that is starting:
     * what LinuxService keeps the app alive for.
     */
    boolean sessionRunning() { return sessions() > 0 || sshRunning() || state() == State.STARTING; }

    private static void kill(int pid, int sig) {
        try { Os.kill(pid, sig); } catch (ErrnoException ignored) { }
    }

    /** What xdesx's desktop and Ubuntu's base session run; anything else of this app's uid is a program the user opened. */
    // ponytail: a name list, so an unknown helper counts as a program; the cost is a notice instead of a restart
    private static final java.util.Set<String> BASE_PROCESSES = new java.util.HashSet<>(java.util.Arrays.asList(
            "sh", "bash", "sleep", "stdbuf", "xprop", "pactl", "dbus-daemon", "dbus-run-sessio", "xfconfd", "xfwm4",
            "xfce4-panel", "xdesx-x11", "xdesx-window", "xdesx-accessibl", "xdesk-camera", "libburrow.so",
            "libtermux_va.so", "pipewire", "wireplumber", "pipewire-pulse", "at-spi-bus-laun", "at-spi2-registr",
            "xdg-permission-", "xdg-desktop-por", "xdg-document-po", "gvfsd", "gvfsd-fuse", "dconf-service",
            "sshd", "sshd-session"));

    boolean guestProgramsRunning() {
        int me = android.os.Process.myPid(), uid = android.os.Process.myUid();
        File[] procs = new File("/proc").listFiles();
        if (procs == null) return true;
        for (File p : procs) {
            int pid;
            try { pid = Integer.parseInt(p.getName()); } catch (NumberFormatException e) { continue; }
            if (pid == me) continue;
            try {
                if (Os.stat(p.getPath()).st_uid != uid) continue;
                String comm = new String(java.nio.file.Files.readAllBytes(new File(p, "comm").toPath()),
                        StandardCharsets.UTF_8).trim();
                if (!BASE_PROCESSES.contains(comm)) return true;
            } catch (ErrnoException | IOException gone) { /* ended meanwhile */ }
        }
        return false;
    }

    /**
     * The session's processes (SessionProcesses.of has the rule): the trees of what this app started for the system -
     * the Burrow loaders, the desktop's X server, the video helper - and nothing else of the app's uid.
     *
     * <p>Its table is the app's own processes, read from /proc: a guest program's own entry tells nothing (its command
     * line is the guest's - "pipewire", "sh", names the app's own shell uses too - and /proc/&lt;pid&gt;/exe of another
     * process cannot be read: app processes are not dumpable, and Android answers "no" for most of them). The command
     * line and the stat of a process of its uid are readable, which is why the loaders are found by the command line the
     * app gave them.
     *
     * <p>The app's own shell - XdesxRuntime's ":19" desktop, its window manager, its windows - is not in here: that is
     * the app, not the session, and nothing would start it again.
     */
    private List<Integer> ours() {
        return ours(processes());
    }

    private List<Integer> ours(List<SessionProcesses.P> table) {
        return SessionProcesses.of(table, burrow(), new File(c.getApplicationInfo().nativeLibraryDir, VIDEO_HELPER).getPath(),
                X_NAME);
    }

    /** Every process of this app's uid, as the accounting reads it: its pid, its parent, its whole command line. */
    private List<SessionProcesses.P> processes() {
        List<SessionProcesses.P> out = new ArrayList<>();
        File[] procs = new File("/proc").listFiles();
        if (procs == null) return out;
        int me = android.os.Process.myPid(), uid = android.os.Process.myUid();
        for (File p : procs) {
            int pid;
            try { pid = Integer.parseInt(p.getName()); } catch (NumberFormatException e) { continue; }
            if (pid == me) continue;
            try {
                if (Os.stat(p.getPath()).st_uid != uid) continue;
            } catch (ErrnoException gone) { continue; }
            int ppid = parentOf(pid);   // -1 for a zombie, and for one that ended meanwhile
            if (ppid < 0) continue;
            out.add(new SessionProcesses.P(pid, ppid, cmdline(pid)));
        }
        return out;
    }

    /**
     * A process's parent, or -1 when it is gone or a zombie. /proc/&lt;pid&gt;/stat is "pid (comm) state ppid ...", and
     * comm may hold both ")" and spaces, so the last ")" is where the state and the parent begin.
     */
    private static int parentOf(int pid) {
        try (FileInputStream in = new FileInputStream("/proc/" + pid + "/stat")) {
            byte[] b = new byte[512];
            int n = in.read(b);
            if (n <= 0) return -1;
            int end = n - 1;
            while (end > 0 && b[end] != ')') end--;
            if (end + 3 >= n || b[end + 2] == 'Z') return -1;
            int i = end + 3, v = 0;
            while (i < n && b[i] == ' ') i++;
            while (i < n && b[i] >= '0' && b[i] <= '9') v = v * 10 + (b[i++] - '0');
            return v > 1 ? v : -1;
        } catch (IOException e) {
            return -1;
        }
    }

    private volatile long desktopCheckedAt;
    private volatile boolean desktopSeen;

    /** The panel is up: the whole desktop runs, not a bare X with programs on it. Looked up at most every 2 s (the lists ask often). */
    boolean wholeDesktop() {
        long now = android.os.SystemClock.uptimeMillis();
        if (now - desktopCheckedAt < 2000) return desktopSeen;
        boolean seen = false;
        if (state() == State.RUNNING) for (int p : ours()) if (cmdline(p).contains("xfce4-panel")) { seen = true; break; }
        desktopSeen = seen;
        desktopCheckedAt = now;
        return seen;
    }

    private static boolean isX(int pid) {
        try (FileInputStream in = new FileInputStream("/proc/" + pid + "/cmdline")) {
            byte[] b = new byte[64];
            int n = in.read(b);
            return n > 0 && new String(b, 0, n, StandardCharsets.UTF_8).startsWith(X_NAME);
        } catch (IOException e) {
            return false;
        }
    }

    // ---- Logs ----

    /** The logs, in the app's external files (Android/data/.../files/logs) so they can be read and shared. */
    File logDir() {
        File d = c.getExternalFilesDir("logs");
        if (d == null) d = base;
        d.mkdirs();
        // Logs are appended to for good: past 1 MB one becomes name.1 (the one before goes), at most 2 MB each
        File[] logs = d.listFiles((dir, name) -> name.endsWith(".log"));
        if (logs != null) for (File f : logs)
            if (f.length() > (1 << 20)) f.renameTo(new File(d, f.getName() + ".1"));
        return d;
    }

    private void appendLog(String line) {
        try (FileWriter w = new FileWriter(new File(logDir(), "xdesk.log"), true)) {
            w.write(new java.text.SimpleDateFormat("HH:mm:ss", Locale.ROOT).format(new java.util.Date()) + " " + line + "\n");
        } catch (IOException ignored) { }
    }

    /** The last lines of the app's, the X server's and the session's logs, for the log page. */
    String logTail() {
        StringBuilder sb = new StringBuilder();
        for (String name : new String[]{"xdesk.log", "x.log", "session.log"}) {
            sb.append("== ").append(name).append('\n');
            sb.append(tail(new File(logDir(), name), 60)).append('\n');
        }
        return sb.toString();
    }

    private static String tail(File f, int lines) {
        ArrayList<String> all = new ArrayList<>();
        try (BufferedReader r = new BufferedReader(new FileReader(f))) {
            for (String l; (l = r.readLine()) != null; ) {
                all.add(l);
                if (all.size() > lines) all.remove(0);
            }
        } catch (IOException e) {
            return "";
        }
        return String.join("\n", all);
    }

    // ---- Files ----

    /** Removes a tree without following its symlinks (the container's are full of absolute ones). */
    private void rm(File f) {
        if (!f.exists() && !isLink(f)) return;
        // Read-only directories (a package may leave some) would stop rm: open them first
        run(null, "/system/bin/chmod", "-R", "u+rwX", f.getPath());
        run(null, "/system/bin/rm", "-rf", f.getPath());
    }

    private static final String TRASH = ".trash-";

    /**
     * Empties dir at once, keeping the names given (sockets the app owns): dir is renamed aside (atomic, same
     * directory), a new one takes its place, the kept names are renamed back, and the old tree is deleted in the
     * background. Deleting entry by entry before the session took minutes for 2797 leftovers. Any failed rename
     * puts everything back and skips this time. Trash an earlier run left (the app killed mid-delete) goes too.
     */
    private void discard(File dir, String... keep) {
        File parent = dir.getParentFile();
        String prefix = "." + dir.getName() + TRASH;
        String[] siblings = parent.list();
        if (siblings != null) for (String name : siblings)
            if (name.startsWith(prefix)) deleteInBackground(new File(parent, name));
        String[] names = dir.list();
        java.util.Set<String> kept = new java.util.HashSet<>(java.util.Arrays.asList(keep));
        int n = 0;
        if (names != null) for (String name : names) if (!kept.contains(name)) n++;
        if (n == 0) return;
        File trash = new File(parent, prefix + System.currentTimeMillis());
        if (!dir.renameTo(trash)) { appendLog("could not clear " + dir.getName()); return; }
        boolean ok = dir.mkdir();
        for (String name : keep) {
            File from = new File(trash, name);
            if ((from.exists() || isLink(from)) && ok) ok = from.renameTo(new File(dir, name));
        }
        if (!ok) { // put the old directory back as it was: the kept names first, then the directory
            for (String name : keep) {
                File back = new File(dir, name);
                if (back.exists() || isLink(back)) back.renameTo(new File(trash, name));
            }
            rm(dir);
            if (!trash.renameTo(dir)) appendLog("could not restore " + dir.getName());
            appendLog("could not clear " + dir.getName());
            return;
        }
        appendLog("cleared " + n + " leftovers in " + dir.getName());
        deleteInBackground(trash);
    }

    /**
     * The image's own /tmp (rootfs/tmp): what runs without the desktop (SSH and its sessions, updates, region) uses
     * it, 536 MB of leftovers on the test phone. Cleared only when nothing of the guest runs, SSH included.
     */
    private void clearSystemTmp() {
        if (!ours(false).isEmpty()) return;
        File tmp = new File(rootfs, "tmp");
        discard(tmp);
        Os_chmod(tmp, 01777);
    }

    private void deleteInBackground(File trash) {
        new Thread(() -> rm(trash), "builtin-linux-trash").start();
    }

    private static boolean isLink(File f) {
        try {
            return OsConstants.S_ISLNK(Os.lstat(f.getPath()).st_mode);
        } catch (ErrnoException e) {
            return false;
        }
    }

    private static int run(File dir, String... cmd) {
        try {
            Process p = new ProcessBuilder(cmd).directory(dir).redirectErrorStream(true).start();
            drain(p.getInputStream());
            return p.waitFor();
        } catch (IOException | InterruptedException e) {
            return -1;
        }
    }

    private static String runOut(String... cmd) {
        try {
            Process p = new ProcessBuilder(cmd).redirectErrorStream(true).start();
            String out = new String(readAll(p.getInputStream()), StandardCharsets.UTF_8);
            p.waitFor();
            return out;
        } catch (IOException | InterruptedException e) {
            return "";
        }
    }

    private static void drain(InputStream in) throws IOException {
        byte[] buf = new byte[4096];
        while (in.read(buf) > 0) { }
    }

    private static byte[] readAll(InputStream in) throws IOException {
        java.io.ByteArrayOutputStream out = new java.io.ByteArrayOutputStream();
        byte[] buf = new byte[4096];
        for (int n; (n = in.read(buf)) > 0; ) out.write(buf, 0, n);
        return out.toByteArray();
    }

    private static void Os_chmod(File f, int mode) {
        try { Os.chmod(f.getPath(), mode); } catch (ErrnoException ignored) { }
    }

    /**
     * Unpacks a .tar.gz (ustar, GNU long names, pax paths) into {@code dest}: directories, files and symlinks with
     * their permission bits. Owners are not kept (all files are the app's; Burrow shows them as root's), hard links
     * become copies, devices and fifos are skipped (the container binds the real /dev).
     */
    private void extract(File image, File dest) throws IOException {
        long size = image.length();
        final long[] read = {0};
        InputStream raw = new BufferedInputStream(new FileInputStream(image), 1 << 16) {
            @Override public synchronized int read(byte[] b, int off, int len) throws IOException {
                int n = super.read(b, off, len);
                if (n > 0) read[0] += n;
                return n;
            }
        };
        String destPath = dest.getAbsolutePath();
        List<String[]> dirModes = new ArrayList<>();
        try (InputStream in = new BufferedInputStream(new GZIPInputStream(raw, 1 << 16), 1 << 16)) {
            byte[] h = new byte[512];
            String longName = null, longLink = null, paxPath = null, paxLink = null;
            long entries = 0, lastShown = 0;
            while (true) {
                if (!readFully(in, h)) break;
                if (allZero(h)) break;
                String name = str(h, 0, 100);
                int mode = (int) octal(h, 100, 8);
                long len = octal(h, 124, 12);
                char type = (char) h[156];
                String link = str(h, 157, 100);
                String prefix = str(h, 345, 155);
                if (!prefix.isEmpty() && "ustar".equals(str(h, 257, 5))) name = prefix + "/" + name;
                if (type == 'L' || type == 'K' || type == 'x' || type == 'g') {
                    byte[] data = new byte[(int) len];
                    if (!readFully(in, data)) throw new IOException("truncated");
                    skip(in, pad(len));
                    if (type == 'L') longName = str(data, 0, data.length);
                    else if (type == 'K') longLink = str(data, 0, data.length);
                    else if (type == 'x') {
                        String[] pl = pax(data);
                        if (pl[0] != null) paxPath = pl[0];
                        if (pl[1] != null) paxLink = pl[1];
                    }
                    continue;
                }
                if (longName != null) name = longName;
                if (paxPath != null) name = paxPath;
                if (longLink != null) link = longLink;
                if (paxLink != null) link = paxLink;
                longName = longLink = paxPath = paxLink = null;

                while (name.startsWith("./")) name = name.substring(2);
                while (name.startsWith("/")) name = name.substring(1);
                while (name.endsWith("/")) name = name.substring(0, name.length() - 1);
                if (name.isEmpty() || name.equals(".")) { skip(in, len + pad(len)); continue; }
                File out = new File(dest, name);
                String outPath = out.getPath();
                if (!outPath.startsWith(destPath + "/") || ("/" + name + "/").contains("/../"))
                    throw new IOException("bad path " + name);
                File parent = out.getParentFile();
                if (parent != null && !parent.isDirectory()) parent.mkdirs();

                switch (type) {
                    case '5':
                        out.mkdirs();
                        dirModes.add(new String[]{outPath, Integer.toString(mode)});
                        skip(in, len + pad(len));
                        break;
                    case '2':
                        out.delete();
                        try { Os.symlink(link, outPath); } catch (ErrnoException e) { throw new IOException("symlink " + name, e); }
                        skip(in, len + pad(len));
                        break;
                    case '1': {
                        File target = new File(dest, link.startsWith("./") ? link.substring(2) : link);
                        out.delete();
                        copy(target, out);
                        Os_chmod(out, mode & 0777);
                        skip(in, len + pad(len));
                        break;
                    }
                    case '0': case '\0': case '7': {
                        out.delete();
                        try (OutputStream o = new FileOutputStream(out)) {
                            byte[] buf = new byte[1 << 16];
                            long left = len;
                            while (left > 0) {
                                int n = in.read(buf, 0, (int) Math.min(buf.length, left));
                                if (n < 0) throw new IOException("truncated " + name);
                                o.write(buf, 0, n);
                                left -= n;
                            }
                        }
                        Os_chmod(out, (mode & 0777) | 0600);
                        skip(in, pad(len));
                        break;
                    }
                    default:
                        // Character and block devices, fifos: the container binds the real /dev
                        skip(in, len + pad(len));
                }
                entries++;
                long now = System.currentTimeMillis();
                if (now - lastShown > 300) {
                    lastShown = now;
                    set(State.INSTALLING, c.getString(R.string.xd_bl_unpacking, size > 0 ? read[0] * 100 / size : 0, entries));
                }
            }
        }
        // Directories last: a read-only one would have stopped its own files. The owner can always write and enter
        for (int i = dirModes.size() - 1; i >= 0; i--)
            try { Os.chmod(dirModes.get(i)[0], (Integer.parseInt(dirModes.get(i)[1]) & 07777) | 0700); } catch (ErrnoException ignored) { }
    }

    private static void copy(File from, File to) throws IOException {
        try (InputStream i = new FileInputStream(from); OutputStream o = new FileOutputStream(to)) {
            byte[] buf = new byte[1 << 16];
            for (int n; (n = i.read(buf)) > 0; ) o.write(buf, 0, n);
        }
    }

    private static String[] pax(byte[] data) {
        String[] out = new String[2];
        int i = 0;
        while (i < data.length) {
            int sp = i;
            while (sp < data.length && data[sp] != ' ') sp++;
            if (sp >= data.length) break;
            int len;
            try { len = Integer.parseInt(new String(data, i, sp - i, StandardCharsets.US_ASCII)); } catch (NumberFormatException e) { break; }
            if (len <= 0 || i + len > data.length) break;
            String rec = new String(data, sp + 1, i + len - sp - 2, StandardCharsets.UTF_8);
            int eq = rec.indexOf('=');
            if (eq > 0) {
                String k = rec.substring(0, eq), v = rec.substring(eq + 1);
                if (k.equals("path")) out[0] = v;
                else if (k.equals("linkpath")) out[1] = v;
            }
            i += len;
        }
        return out;
    }

    private static boolean readFully(InputStream in, byte[] b) throws IOException {
        int off = 0;
        while (off < b.length) {
            int n = in.read(b, off, b.length - off);
            if (n < 0) {
                if (off == 0) return false;
                throw new IOException("truncated");
            }
            off += n;
        }
        return true;
    }

    private static void skip(InputStream in, long n) throws IOException {
        byte[] buf = new byte[8192];
        while (n > 0) {
            int r = in.read(buf, 0, (int) Math.min(buf.length, n));
            if (r < 0) throw new IOException("truncated");
            n -= r;
        }
    }

    private static long pad(long len) { return (512 - (len % 512)) % 512; }

    private static boolean allZero(byte[] b) {
        for (byte x : b) if (x != 0) return false;
        return true;
    }

    private static String str(byte[] b, int off, int len) {
        int end = off;
        while (end < off + len && end < b.length && b[end] != 0) end++;
        return new String(b, off, end - off, StandardCharsets.UTF_8);
    }

    private static long octal(byte[] b, int off, int len) {
        // GNU base-256 for big numbers
        if ((b[off] & 0x80) != 0) {
            long v = 0;
            for (int i = off + 1; i < off + len; i++) v = (v << 8) | (b[i] & 0xff);
            return v;
        }
        long v = 0;
        int i = off, end = off + len;
        while (i < end && b[i] == ' ') i++;
        for (; i < end && b[i] >= '0' && b[i] <= '7'; i++) v = v * 8 + (b[i] - '0');
        return v;
    }
}
