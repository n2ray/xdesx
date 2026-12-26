package com.termux.x11;

import android.content.Context;
import android.text.TextUtils;
import android.util.Log;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.UUID;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.function.Consumer;

/** The guest supplies application processes. The X socket, WM and panel belong to xdesx. */
final class XdesxLinux implements AutoCloseable {
    private final Context context;
    private final BuiltinLinux linux;
    private final BuiltinApps apps;
    private final LinuxAppLauncher launcher;
    private final File desktop;
    private final ExecutorService worker = Executors.newSingleThreadExecutor();
    private final Map<String,String> keys = new HashMap<>();
    private final Consumer<String> error;
    private final Consumer<Runnable> confirmSizeRestart;
    private final BuiltinLinux.Listener listener = this::changed;
    private boolean wasInstalling;
    private volatile boolean closed;
    private boolean listed;
    private Map<File,String> listedFiles = new HashMap<>();
    private boolean settingsRequested;
    private boolean checkedSshStartup;
    private Process session, video;
    private String sessionLanguage, sessionZone;
    private final AudioRoute audioRoute;
    private AudioSink audio;
    private LinuxMic mic;
    private final Runnable askMic;
    private LinuxCamera camera;
    private final Runnable askCamera;

    /** askMic, askCamera: ask for that permission, then call microphoneAnswered / cameraAnswered (LinuxMic, LinuxCamera). */
    XdesxLinux(Context context, Consumer<String> error, Consumer<Runnable> confirmSizeRestart, Runnable askMic,
               Runnable askCamera) throws IOException {
        this.context=context.getApplicationContext();
        this.error = error;
        this.confirmSizeRestart=confirmSizeRestart;
        this.askMic = askMic;
        this.askCamera = askCamera;
        audioRoute = AudioRoute.get(context.getApplicationContext());
        desktop = new File(context.getFilesDir(), "xd").getCanonicalFile();
        launcher = new LinuxAppLauncher(new File(desktop, "linux-tmp"));
        linux = BuiltinLinux.get(context);
        apps = new BuiltinApps(linux.rootfs, linux.home);
        linux.addListener(listener);
        changed();
    }

    private interface Work { void run() throws IOException, InterruptedException; }

    private synchronized void submit(Work work) {
        if (closed) return;
        worker.execute(() -> {
            try { work.run(); }
            catch (InterruptedException interrupted) { Thread.currentThread().interrupt(); }
            catch (IOException | RuntimeException e) {
                Log.w("Xdesx", "Ubuntu", e);
                error.accept("Ubuntu · " + e.getMessage());
            }
        });
    }

    private void publish(String file, String contents) throws IOException {
        File run = new File(desktop, "run");
        run.mkdirs();
        File tmp = new File(run, file + ".tmp");
        Files.write(tmp.toPath(), contents.getBytes(StandardCharsets.UTF_8));
        Files.move(tmp.toPath(), new File(run, file).toPath(),
            StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
    }

    private void changed() {
        submit(() -> {
            boolean installed = linux.installed();
            BuiltinLinux.State state = linux.state();
            boolean installing = state == BuiltinLinux.State.INSTALLING || state == BuiltinLinux.State.STOPPING;
            // The panel translates stable states when it renders them, including after a language change.
            String detail = installing ? linux.progress() : installed ? null : linux.error();
            boolean cancelled = linux.downloadCancelled();
            if (cancelled && installing) detail = context.getString(com.termux.x11.app.R.string.xu_canceling_download);
            String phase = linux.canCancelDownload() ? "busy-download" : installing ? "busy"
                    : installed ? "ready" : cancelled ? "paused" : detail != null ? "error" : "available";
            publish("ubuntu-state", phase + "\n@" + linux.imageCacheBytes() + "\n" + (detail == null ? "" : detail));
            if (installed && !installing && !checkedSshStartup) {
                checkedSshStartup = true;
                if (linux.sshEnabled() && !linux.sshKeys().isEmpty()) linux.startSsh();
            }
            if (settingsRequested && !installing) {
                publishDriver();
                if (installed && !listed) publishRegion();
                publishSsh(installed);
                publishBattery();
            }
            if (installed && !installing && !listed) refreshApps();
            // An install or reset just ended: the base session comes up now (the panel's warm does the same at a start)
            if (wasInstalling && installed && !installing) {
                // A reset that failed leaves the old system: the status line says "installed", so say why here
                if (linux.error() != null) error.accept(linux.error());
                startSession();
            }
            wasInstalling = state == BuiltinLinux.State.INSTALLING;
            if (!installed) {
                keys.clear();
                listed = false;
                publish("ubuntu-apps", "");
            }
        });
    }

    /** Opens a file with its default program on the desktop. */
    void open(String path) {
        submit(() -> {
            startSession();
            // With the time: a slow program's window opens behind when the user is typing by then
            String startupId = "xdesx-" + UUID.randomUUID() + "_TIME" + android.os.SystemClock.uptimeMillis();
            String result = launcher.launch(java.util.Arrays.asList(startupId, "0", "",
                    "xdg-open '" + path.replace("'", "'\\''") + "'", "", "", "", ""));
            if (result.startsWith("!")) throw new IOException(result.substring(1));
        });
    }

    /** Starts an installed app, by the name of its desktop file, as a click in the start menu now would. */
    void openApp(String desktopFile, int desktopScale) {
        action("catalog"); // it may have been installed a moment ago
        action("at-" + android.os.SystemClock.uptimeMillis() + "-"
                + appId(BuiltinApps.SCOPE + "/" + desktopFile.substring(0, desktopFile.length() - ".desktop".length())), desktopScale);
    }

    private static String appId(String key) {
        return UUID.nameUUIDFromBytes(key.getBytes(StandardCharsets.UTF_8)).toString().replace("-", "");
    }

    private Boolean storageGranted;

    void storageStatus() {
        submit(() -> {
            boolean now = android.os.Environment.isExternalStorageManager();
            publish("ubuntu-storage", now ? "1" : "0");
            Boolean was = storageGranted;
            storageGranted = now;
            if (was != null && !was && now) phoneStorageGranted();
        });
    }

    /** Burrow maps the phone's storage when the session starts: one already running gets it by a restart, done here
     * while no program of the user's runs, else left to the user. (Revoking needs nothing: Android ends the app.) */
    private void phoneStorageGranted() throws IOException, InterruptedException {
        synchronized (this) { if (session == null || !session.isAlive()) return; }
        if (linux.guestProgramsRunning()) {
            error.accept(context.getString(com.termux.x11.app.R.string.xu_storage_after_restart));
            return;
        }
        stopGuestForMaintenance();
        startSession();
    }

    private void refreshApps() throws IOException { refreshApps(false); }

    private void refreshApps(boolean onlyChanges) throws IOException {
        Map<String,File> entries = apps.files();
        Map<File,String> stamp = new HashMap<>();
        for (File file : entries.values()) stamp.put(file, file.length() + ":" + file.lastModified());
        if (onlyChanges && listed && listedFiles.equals(stamp)) return;
        String locale = apps.locale();
        String theme = apps.iconTheme();
        List<String> rows = new ArrayList<>();
        keys.clear();
        for (Map.Entry<String,File> file : entries.entrySet()) {
            BuiltinApps.Entry e = BuiltinApps.read(file.getKey(), file.getValue());
            if (e == null || !apps.shown(e)) continue;
            String key = BuiltinApps.SCOPE + "/" + e.id;
            String id = appId(key);
            keys.put(id, key);
            File icon = null;
            try { icon = panelIcon(apps.menuIcon(e.get("Icon"), theme)); }
            catch (IOException | com.caverock.androidsvg.SVGParseException ex) { Log.w("Xdesx","Linux icon: "+e.id,ex); }
            rows.add(BuiltinApps.name(e, locale).replaceAll("[\\t\\r\\n]", " ") + "\t" + id + "\t"
                    + (icon == null ? "" : icon.getPath()) + (e.canOpenWindow() ? "\tnew" : "") + "\n");
        }
        java.util.Collections.sort(rows);
        publish("ubuntu-apps", TextUtils.join("", rows));
        listedFiles = stamp;
        listed = true;
    }

    private File panelIcon(File icon) throws IOException, com.caverock.androidsvg.SVGParseException {
        if (icon == null || !icon.getName().endsWith(".svg")) return icon;
        byte[] svg = Files.readAllBytes(icon.toPath());
        File dir = new File(context.getCacheDir(), "linux-menu-icons");
        Files.createDirectories(dir.toPath());
        File png = new File(dir, UUID.nameUUIDFromBytes(svg) + ".png");
        if (png.isFile()) return png;
        com.caverock.androidsvg.SVG doc = com.caverock.androidsvg.SVG.getFromInputStream(
                new java.io.ByteArrayInputStream(svg));
        doc.setDocumentWidth("100%");
        doc.setDocumentHeight("100%");
        android.graphics.Bitmap bitmap = android.graphics.Bitmap.createBitmap(128,128,android.graphics.Bitmap.Config.ARGB_8888);
        File tmp = File.createTempFile("icon-", ".png", dir);
        try {
            doc.renderToCanvas(new android.graphics.Canvas(bitmap));
            try (java.io.OutputStream out = Files.newOutputStream(tmp.toPath())) {
                if (!bitmap.compress(android.graphics.Bitmap.CompressFormat.PNG,100,out)) throw new IOException("PNG encoding failed");
            }
            Files.move(tmp.toPath(),png.toPath(),StandardCopyOption.ATOMIC_MOVE,StandardCopyOption.REPLACE_EXISTING);
            return png;
        } finally {
            bitmap.recycle();
            Files.deleteIfExists(tmp.toPath());
        }
    }

    void regionSourceChanged() {
        submit(() -> {
            if (settingsRequested && linux.installed() && linux.state() != BuiltinLinux.State.INSTALLING
                    && linux.state() != BuiltinLinux.State.STOPPING) publishRegion();
        });
    }

    private synchronized boolean sessionNeedsRegion(String language, String zone) {
        return session != null && session.isAlive()
                && (!language.equals(sessionLanguage) || !zone.equals(sessionZone));
    }

    private boolean pendingRegion(String language, String zone, String systemLanguage, String systemZone) {
        String targetLanguage = "system".equals(language) ? systemLanguage : language;
        String targetZone = "system".equals(zone) ? systemZone : zone;
        return !targetLanguage.equals(linux.ubuntuLanguage()) || !targetZone.equals(linux.ubuntuTimeZone())
                || sessionNeedsRegion(targetLanguage, targetZone);
    }

    private void publishDriver() throws IOException {
        publish("ubuntu-driver", linux.supportsVendorDriver()
                ? (linux.vendorDriverSelected() ? "vendor" : "turnip") : (linux.canProbeVendorDriver() ? "untested" : "unavailable"));
    }

    /**
     * The battery exemption (Doze and app standby leave the app alone) as the app reads it. It is a setting the owner
     * grants — 性能与电源 offers the one dialog — so the page has to say "未开启" when it is not in force.
     */
    private void publishBattery() throws IOException {
        publish("ubuntu-battery", Background.batteryExempt(context) ? "1" : "0");
    }

    private void publishRegion() throws IOException {
        String language = linux.ubuntuLanguageChoice(), zone = linux.ubuntuTimeZoneChoice();
        String systemLanguage = linux.systemUbuntuLanguage(), systemZone = linux.systemUbuntuTimeZone();
        StringBuilder state = new StringBuilder().append(language).append('\n').append(zone).append('\n')
                .append("P ").append(pendingRegion(language, zone, systemLanguage, systemZone) ? 1 : 0).append('\n')
                .append("E ").append(systemLanguage).append('\t').append(systemZone).append('\n')
                .append("L system\nZ system\n");
        for (String id : linux.ubuntuLanguages()) {
            state.append("L ").append(id);
            if (!id.startsWith("C.")) {
                java.util.Locale locale = java.util.Locale.forLanguageTag(id.split("\\.",2)[0].replace('_','-'));
                if (!locale.getLanguage().isEmpty()) state.append('\t').append(locale.getDisplayName(locale));
            }
            state.append('\n');
        }
        for (String id : linux.ubuntuTimeZones()) state.append("Z ").append(id).append('\n');
        publish("ubuntu-region", state.toString());
    }

    private void publishSsh(boolean installed) throws IOException {
        boolean enabled = installed && linux.sshEnabled();
        boolean lan = linux.sshLan();
        StringBuilder state = new StringBuilder().append(enabled ? 1 : 0).append('\t')
                .append(lan ? 1 : 0).append('\t').append(linux.sshPhase()).append('\t')
                .append(enabled && linux.sshdUp() ? 1 : 0).append('\t').append(linux.sshPort()).append('\n')
                .append("A 127.0.0.1\n");
        if (lan && installed) {
            try {
                java.util.Enumeration<java.net.NetworkInterface> interfaces = java.net.NetworkInterface.getNetworkInterfaces();
                while (interfaces != null && interfaces.hasMoreElements()) {
                    java.net.NetworkInterface network = interfaces.nextElement();
                    if (!network.isUp() || network.isLoopback()) continue;
                    for (java.net.InetAddress ip : java.util.Collections.list(network.getInetAddresses())) {
                        if (!ip.isLinkLocalAddress() && !ip.isLoopbackAddress())
                            state.append("A ").append(ip.getHostAddress()).append('\n');
                    }
                }
            } catch (java.net.SocketException e) { Log.w("Xdesx","SSH addresses",e); }
        }
        if (installed) for (String key : linux.sshKeys()) state.append("K ").append(key).append('\n');
        publish("ubuntu-ssh", state.toString());
    }

    private static String decodeSetting(String payload) {
        return new String(java.util.Base64.getDecoder().decode(payload), StandardCharsets.UTF_8);
    }

    private void applyRegion(String payload) throws IOException, InterruptedException {
        String[] ids = decodeSetting(payload).split("\n",-1);
        if (ids.length != 2) throw new IOException("Invalid Ubuntu region");
        if (ids[0].equals(linux.ubuntuLanguageChoice()) && ids[1].equals(linux.ubuntuTimeZoneChoice())
                && !pendingRegion(ids[0], ids[1], linux.systemUbuntuLanguage(), linux.systemUbuntuTimeZone())) return;
        publish("ubuntu-state","busy\n" + context.getString(com.termux.x11.app.R.string.xu_region_applying));
        try {
            linux.applyUbuntuRegion(ids[0], ids[1]);
            if (sessionNeedsRegion(linux.ubuntuLanguage(), linux.ubuntuTimeZone())) {
                stopGuestForMaintenance();
                startSession();
            }
            refreshApps();
        } finally {
            try { publishRegion(); } finally { changed(); }
        }
    }

    boolean needsLocalNetwork(String verb) {
        return verb.equals("ssh-lan-on") ||
                ((verb.equals("ssh-on") || verb.equals("ssh-retry")) && linux.sshLan());
    }

    private void sshAction(String command) throws IOException {
        if (linux.sshPhase() != BuiltinLinux.SSH_IDLE) return;
        if (command.equals("on") || command.equals("retry")) {
            if (linux.sshKeys().isEmpty()) throw new IOException(context.getString(com.termux.x11.app.R.string.xu_ssh_key_first));
            linux.setSsh(true);
        } else if (command.equals("off")) linux.setSsh(false);
        else if (command.startsWith("lan-")) linux.setSshLan(command.equals("lan-on"));
        else if (command.startsWith("add-")) {
            String key = decodeSetting(command.substring(4));
            if (key.contains("\n") || key.contains("\r") || !linux.addSshKey(key))
                throw new IOException(context.getString(com.termux.x11.app.R.string.xd_bl_ssh_bad_key));
        } else if (command.startsWith("del-") && !linux.removeSshKey(decodeSetting(command.substring(4)))) {
            throw new IOException(context.getString(com.termux.x11.app.R.string.xd_bl_ssh_failed));
        }
        publishSsh(true);
    }

    void action(String verb){action(verb,100);}
    void action(String verb,int desktopScale) {action(verb,desktopScale,null);}
    private void action(String request,int desktopScale,String approvedSetting) {
        // at-TIME-APP: the X server time of the click, so a slow start does not take the focus from later input
        boolean timed = request.matches("at-[0-9]{1,10}-.+");
        String clicked = timed ? request.substring(3, request.indexOf('-', 3)) : "";
        String verb = timed ? request.substring(4 + clicked.length()) : request;
        submit(() -> {
            if (verb.equals("clear-cache")) { linux.clearImageCache(); return; }
            // The panel is up, so is X: start the base session (sound, microphone, camera, portals) now, not with the
            // first program, which raced it (Chrome opened its microphone before the session's watcher listened). It is
            // the system's only session, and the app's desktop is not one of them, so warming never ends what runs: the
            // panel asks at every desktop start, and startSession() is a no-op while a session of its own is up.
            if (verb.equals("warm")) {
                if (linux.installed()) startSession();
                return;
            }
            if (verb.equals("cancel")) { linux.cancelDownload(); return; }
            if (verb.equals("install")) {
                if (!linux.installed()) linux.install();
                return;
            }
            if (verb.equals("catalog")) {
                if (linux.installed() && linux.state() != BuiltinLinux.State.INSTALLING
                        && linux.state() != BuiltinLinux.State.STOPPING) refreshApps(true);
                return;
            }
            if (verb.equals("status")) {
                publishDriver();
                storageStatus();
                publishBattery();
                settingsRequested = true;
                if (linux.installed() && linux.state() != BuiltinLinux.State.INSTALLING && linux.state() != BuiltinLinux.State.STOPPING) {
                    publishRegion();
                    publishSsh(true);
                }
                return;
            }
            // The driver is a saved choice the next start reads: kept whatever the system is doing now. Below the
            // INSTALLING/STOPPING return it was dropped without a word, so a switch made while Ubuntu was stopping or
            // starting did not stick (owner, 8 December: Turnip chosen, the next session was the vendor's again).
            if (verb.equals("driver-vendor") || verb.equals("driver-turnip")) {
                linux.selectVendorDriver(verb.equals("driver-vendor"));
                publishDriver();
                return;
            }
            if (!linux.installed()) throw new IOException(context.getString(com.termux.x11.app.R.string.xu_install_ubuntu_in_settings_first));
            if (linux.state() == BuiltinLinux.State.INSTALLING || linux.state() == BuiltinLinux.State.STOPPING) return;
            if (verb.equals("driver-test")) {
                if (linux.supportsVendorDriver()) { publishDriver(); return; }
                publish("ubuntu-driver", "testing");
                try {
                    linux.probeVendorDriver(desktop);
                } finally {
                    publishDriver();
                }
                return;
            }
            if (verb.startsWith("region-")) { applyRegion(verb.substring(7)); return; }
            if (verb.startsWith("ssh-")) { sshAction(verb.substring(4)); return; }
            if (verb.equals("reset") || verb.equals("remove")) {
                if (linux.sshPhase() != BuiltinLinux.SSH_IDLE)
                    throw new IOException(context.getString(com.termux.x11.app.R.string.xu_guest_busy));
                // Asked before the programs end: no space or no network leaves everything running
                if (verb.equals("reset") && !linux.refuseInstall()) throw new IOException(linux.error());
                stopGuestForMaintenance();
                keys.clear();
                publish("ubuntu-apps","");
                listed=false;
                // A reset is a clean Ubuntu: a kept home held configuration of programs that were gone (owner, 6 December)
                if (verb.equals("reset")) linux.reset(false); else linux.removeAll();
                return;
            }
            if (verb.equals("restart")) {
                try {
                    publish("ubuntu-state","busy\nUbuntu…");
                    stopGuestForMaintenance();
                    startSession();
                    refreshApps();
                } finally { changed(); }
                return;
            }
            if (verb.equals("refresh")) { refreshApps(); return; }
            boolean fullscreen = verb.startsWith("full-");
            boolean editProfile = verb.startsWith("profile-");
            boolean newWindow=verb.startsWith("new-");
            String appId=editProfile ? verb.substring(8) : fullscreen ? verb.substring(5) : newWindow ? verb.substring(4) : verb;
            String key = keys.get(appId);
            if (key == null) throw new IOException(context.getString(com.termux.x11.app.R.string.xu_refresh_the_linux_application_list));
            long start=android.os.SystemClock.elapsedRealtime();
            boolean cold=startSession();
            long ready=android.os.SystemClock.elapsedRealtime();
            String startupId = fullscreen || timed ? "xdesx-"+UUID.randomUUID()+(timed ? "_TIME"+clicked : "") : "";
            String size="";
            File setting=new File(desktop,"config/android-dpi/linux-"+appId);
            if(!editProfile && setting.isFile()){
                String saved=new String(Files.readAllBytes(setting.toPath()),StandardCharsets.US_ASCII).trim();
                if(!saved.matches("[0-9]{1,3} [0-9]{2,3} [0-9a-f-]{36}")) throw new IOException("Invalid size adjustment");
                size=saved+" "+Math.round(96*desktopScale/100f)+(saved.equals(approvedSetting)?" confirm":"");
            }
            String result = launcher.launch(apps.launchArguments(key, startupId, editProfile, size, newWindow));
            Log.i("Xdesx","Linux app launch guest="+(cold?"cold":"warm")+" prepareMs="+(ready-start)
                    +" launchToPidMs="+(android.os.SystemClock.elapsedRealtime()-ready));
            if(result.equals("!SIZE_WINDOW_OPEN")){
                String snapshot=size.substring(0,size.lastIndexOf(' '));
                confirmSizeRestart.accept(()->action(verb,desktopScale,snapshot));
                return;
            }
            if (result.startsWith("!")) throw new IOException(result.substring(1));
            ((XdesxApp)context).windowOpened();
            if (fullscreen) {
                BuiltinApps.Entry entry=apps.entry(key);
                String wmClass=entry==null?"":entry.get("StartupWMClass");
                if (wmClass.isEmpty() && entry!=null) wmClass=entry.id.replaceFirst("\\.desktop$","");
                ProcessBuilder helper=new ProcessBuilder(new File(desktop,"bin/xdesx-window").getPath(),
                        "--linux-fullscreen",startupId,result,wmClass).directory(desktop);
                helper.environment().put("DISPLAY",":19");
                helper.environment().put("TMPDIR",new File(desktop,"tmp").getPath());
                helper.environment().put("LD_LIBRARY_PATH",new File(desktop,"lib").getPath());
                helper.environment().remove("LD_PRELOAD");
                Process matcher=helper.start();
                new Thread(() -> {
                    try {
                        if (matcher.waitFor()!=0 && !closed)
                            error.accept(context.getString(com.termux.x11.app.R.string.xu_linux_fullscreen_no_window));
                    } catch (InterruptedException e) { Thread.currentThread().interrupt(); }
                },"xdesx-linux-fullscreen").start();
            }
        });
    }

    private boolean startSession() throws IOException, InterruptedException {
        synchronized (this) {
            if (closed) throw new InterruptedException();
            if (session != null && session.isAlive()) return false;
        }
        // An install or a reset still has .xdesk-ok of the system it is about to delete: its end starts the session
        BuiltinLinux.State now = linux.state();
        if (now == BuiltinLinux.State.INSTALLING || now == BuiltinLinux.State.STOPPING) return false;
        String oldLanguage = linux.ubuntuLanguage();
        // One system, one session: whatever an ended one left behind ends here, as this session takes the system over
        linux.endForAppSession();
        linux.prepareXdesx(desktop);
        launchSession();
        if (!oldLanguage.equals(linux.ubuntuLanguage())) refreshApps();
        if (settingsRequested) publishRegion();
        return true;
    }

    private synchronized void launchSession() throws IOException {
        if (closed) throw new IOException(context.getString(com.termux.x11.app.R.string.xu_the_desktop_session_has_ended));
        if (session != null && session.isAlive()) return;
        if (video != null) video.destroy();
        File tmp = new File(desktop, "linux-tmp");
        launcher.prepare();
        video = linux.startVideoHelper(tmp);
        try {
            ProcessBuilder b = new ProcessBuilder(linux.xdesxCommand(desktop, "xdesk-session"));
            b.environment().remove("LD_PRELOAD");
            b.redirectErrorStream(true).redirectOutput(ProcessBuilder.Redirect.appendTo(new File(linux.logDir(), "xdesx-apps.log")));
            sessionLanguage = linux.ubuntuLanguage();
            sessionZone = linux.ubuntuTimeZone();
            session = b.start();
            LinuxService.appsStarted(context, session);
            // The phone's governor, said once at every session start: a session at 70% of its clocks is the user's
            // answer to "why is it slow", and only the app can see it (survey 8.2, gap 5)
            linux.appendLog("cpu: " + Background.cpuCaps());
            stopAudio();
            /* The sound device is xdesk-audiod's (linux/audio): it owns the socket, this end is the DAC's side */
            mic = new LinuxMic(context, tmp, askMic);
            audio = new AudioSink(new File(tmp, "xdesk-audio.sock"), audioRoute, mic::setWanted);
            camera = new LinuxCamera(context, tmp, askCamera);
        } catch (IOException e) {
            if (video != null) video.destroy();
            throw e;
        }
    }

    private synchronized void stopGuestForMaintenance() throws IOException, InterruptedException {
        if(session!=null && session.isAlive()){
            session.getOutputStream().close();
            if(!session.waitFor(5,java.util.concurrent.TimeUnit.SECONDS))
                throw new IOException(context.getString(com.termux.x11.app.R.string.xu_guest_busy));
        }
        session=null;
        stopAudio();
        if(video!=null){video.destroy();video=null;}
    }

    private synchronized void stopAudio() {
        if (audio != null) {
            audio.close();
            audio = null;
        }
        if (mic != null) {
            mic.close();
            mic = null;
        }
        if (camera != null) {
            camera.close();
            camera = null;
        }
    }

    synchronized void microphoneAnswered() {
        if (mic != null) mic.update();
    }

    synchronized void cameraAnswered() {
        if (camera != null) camera.update();
    }

    @Override public synchronized void close() {
        stopAudio();
        closed = true;
        linux.removeListener(listener);
        worker.shutdownNow();
        if (session != null) try { session.getOutputStream().close(); }
        catch (IOException ignored) { session.destroy(); }
        if (video != null) video.destroy();
    }
}
