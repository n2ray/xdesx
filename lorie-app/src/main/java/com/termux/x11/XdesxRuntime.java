package com.termux.x11;

import android.content.Context;
import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.pm.ResolveInfo;
import android.net.LocalServerSocket;
import android.net.LocalSocket;
import android.os.Process;
import android.system.Os;
import android.text.TextUtils;
import java.io.*;
import java.nio.file.*;
import java.util.*;
import java.util.zip.*;
import org.json.JSONObject;

/**
 * The one owner of the app's desktop. There is one of it in the process ({@link #get}): an activity that is opened again
 * - onNewIntent, or a controller that was recreated - reaches the desktop that is already there, and takes its callbacks
 * over, instead of getting a second session. A start while one is starting or running is not a start
 * ({@link DesktopState}, beta.50's two desktops).
 *
 * <p>The packaged ELF files execute from nativeLibraryDir. Only resources and symlinks live in files/.
 */
final class XdesxRuntime {
    interface Menu { void selected(String key,String component); }
    /** The name session.sh gives the desktop's X server on :19. */
    static final String X_SERVER="xdesx-x11";
    final Context context;
    final File prefix;
    /** The desktop's shell, the file run() runs: BuiltinLinux reads the same path out of the process table, so the name of the desktop's session is said once. */
    static File script(Context c) { return new File(new File(c.getFilesDir(),"xd"),"session.sh"); }
    private static XdesxRuntime owner;
    /** The one owner of the desktop in this process. {@code fail} is where a start that cannot begin is said, on the screen. */
    static synchronized XdesxRuntime get(Context c, java.util.function.Consumer<String> fail) {
        if (owner==null) owner=new XdesxRuntime(c);
        owner.fail=fail;
        return owner;
    }
    private volatile String socketName;
    private final Object startup=new Object();
    private volatile List<String> apps=Collections.emptyList();
    /** The start whose ids are in {@link #apps}, and what the panel was given: startup guards both. */
    private int catalogToken=-1;
    private String catalogMenu;
    private volatile LocalServerSocket socket;
    private volatile java.lang.Process session;
    private Thread watcher;
    /** What this start says with the state machine; see DesktopState. */
    private final DesktopState state=new DesktopState();
    private final SurfaceProbe surfaceProbe=new SurfaceProbe();
    private int layerSession=-1;

    synchronized boolean hasWindowLayers() { return layerSession>=0; }

    /** The controller of the desktop that is up, the last one to ask for it (its callbacks, its notifications). */
    private volatile Menu menu;
    private volatile DesktopWidgets widgets;
    private volatile ResizeGate gate;
    private volatile XdesxNotifications notifications;
    private volatile java.util.function.Consumer<String> fail;
    private final android.os.Handler ui=new android.os.Handler(android.os.Looper.getMainLooper());
    /** An app installed, updated or removed while the desktop runs: one update sends several of these. */
    private final Runnable packagesChanged=() -> { int token=state.token(); if (token>=0) startCatalog(token,android.os.SystemClock.uptimeMillis()); };
    private XdesxRuntime(Context c) {
        context=c.getApplicationContext(); prefix=new File(c.getFilesDir(),"xd");
        context.getSystemService(android.content.pm.LauncherApps.class).registerCallback(new android.content.pm.LauncherApps.Callback() {
            private void changed() { ui.removeCallbacks(packagesChanged); ui.postDelayed(packagesChanged,1000); }
            @Override public void onPackageRemoved(String pkg,android.os.UserHandle user) { changed(); }
            @Override public void onPackageAdded(String pkg,android.os.UserHandle user) { changed(); }
            @Override public void onPackageChanged(String pkg,android.os.UserHandle user) { changed(); }
            @Override public void onPackagesAvailable(String[] pkgs,android.os.UserHandle user,boolean replacing) { changed(); }
            @Override public void onPackagesUnavailable(String[] pkgs,android.os.UserHandle user,boolean replacing) { changed(); }
        },ui);
    }
    private File path(String name) { return new File(prefix,name); }
    private void text(String name,String value) throws IOException {
        File f=path(name); f.getParentFile().mkdirs();
        Files.write(f.toPath(),value.getBytes("UTF-8"));
    }
    private void unpack() throws Exception {
        prefix.mkdirs();
        long stamp=context.getPackageManager().getPackageInfo(context.getPackageName(),0).lastUpdateTime;
        File done=path("installed-"+stamp);
        if (done.exists()) return;
        // Pre-1.2 desktops had an implicit gray background and no widgets.
        // Preserve that footprint across upgrades, including a retry after an
        // interrupted unpack. Fresh installations get Refraction and the clock.
        if (path("session.sh").isFile() && !path("share/xdesx/fold-light.webp").exists()) {
            if (!path("wallpaper-mode").exists()) text("wallpaper-mode","default");
            if (!path("desktop-options").exists()) text("desktop-options","1 6 9100 800\n");
        }
        try (ZipInputStream z=new ZipInputStream(context.getAssets().open("xdesx/runtime.zip"))) {
            ZipEntry e;
            while ((e=z.getNextEntry())!=null) {
                File dst=path(e.getName());
                if (!dst.getCanonicalPath().startsWith(prefix.getCanonicalPath()+"/")) throw new IOException("invalid desktop resource");
                dst.getParentFile().mkdirs();
                Files.copy(z,dst.toPath(),StandardCopyOption.REPLACE_EXISTING);
            }
        }
        JSONObject links=new JSONObject(new String(Files.readAllBytes(path("links.json").toPath()),"UTF-8"));
        for (Iterator<String> it=links.keys();it.hasNext();) {
            String name=it.next();
            File dst=path(name);
            dst.getParentFile().mkdirs();
            Files.deleteIfExists(dst.toPath());
            File elf=new File(context.getApplicationInfo().nativeLibraryDir,links.getString(name));
            if (!elf.isFile()) throw new IOException("missing native desktop binary "+elf);
            Os.symlink(elf.getPath(),dst.getPath());
        }
        try (InputStream in=context.getAssets().open("xdesx/session.sh")) {
            Files.copy(in,path("session.sh").toPath(),StandardCopyOption.REPLACE_EXISTING);
        }
        // Programs and libraries an earlier version linked and this one does not
        // (the Xfce panel, xfwm4, xfconf) point into an APK that is gone. A live
        // link was renewed above. The user's settings stay.
        for (String dir:new String[]{"bin","lib","libexec"}) if (path(dir).isDirectory())
            try (java.util.stream.Stream<java.nio.file.Path> all=Files.walk(path(dir).toPath())) {
                for (java.nio.file.Path entry:(Iterable<java.nio.file.Path>)all::iterator)
                    if (Files.isSymbolicLink(entry) && Files.notExists(entry)) Files.delete(entry);
            }
        // xfwm4's data: nothing else used these directories
        for (String dir:new String[]{"share/xfwm4","share/themes"}) if (path(dir).isDirectory())
            try (java.util.stream.Stream<java.nio.file.Path> all=Files.walk(path(dir).toPath())) {
                for (java.nio.file.Path entry:(Iterable<java.nio.file.Path>)all.sorted(java.util.Comparator.reverseOrder())::iterator)
                    Files.delete(entry);
            }
        Files.deleteIfExists(path("share/xfce4/panel/plugins/xdesx.desktop").toPath());
        Files.deleteIfExists(path("share/xfce4/panel/plugins/applicationsmenu.desktop").toPath());
        // The UI font is the phone's own (fonts.conf below); the Source Han Sans copy of before goes
        Files.deleteIfExists(path("share/fonts/SourceHanSansCN-Regular.otf").toPath());
        // One marker: the earlier installs' are stale (they piled up, one per update)
        File[] old=prefix.listFiles((dir,name)->name.startsWith("installed-"));
        if (old!=null) for (File f:old) f.delete();
        done.createNewFile();
    }
    /**
     * One native desktop: a start while one is starting or running is not a start - the desktop is one, and the
     * controller that asks again (a second onNewIntent, a controller that was recreated) gets the desktop that is there,
     * with its own callbacks. beta.50 ran two: "is a desktop there" was asked on the thread that was still unpacking, so
     * both starts passed the question and both spawned a shell - two shells, two X servers on :19, the window manager on
     * one and the panel on the other (DesktopState).
     *
     * @return true when this call is the start (its thread runs it), false when a desktop was already starting or running
     */
    boolean start(boolean primary,XdesxNotifications notifications, DesktopWidgets widgets, Menu menu, ResizeGate gate) {
        this.widgets=widgets;
        this.notifications=notifications; this.menu=menu; this.gate=gate;
        int token=state.start();
        if (token<0) {
            // A reopen of a running desktop is the normal way to call this; a start that arrives while the desktop is
            // still coming up is the race this class exists to end, and it is worth a line in the log.
            if (state.starting()) {
                BuiltinLinux.get(context).appendLog("a start came while the desktop was still starting: one desktop");
                android.util.Log.i("XDesX","a start came while the desktop was still starting: one desktop");
            }
            return false;
        }
        new Thread(() -> run(token,primary),"xdesx-start").start();
        return true;
    }

    /**
     * Ends the shell of an earlier start, with its X server (its own trap ends the window manager and the panel too). A
     * second one could not draw anyway - :19 belongs to one X server - so a desktop of an earlier start that is not ended
     * here is a desktop the app does not control (beta.48), or two X servers fighting over :19 (beta.50).
     *
     * @return false when the earlier desktop would not end: then this start does not begin either (one desktop, or none)
     */
    private boolean endEarlier() throws InterruptedException {
        String script=script(context).getPath();
        List<SessionProcesses.P> table=ProcessTable.read();
        int shell=SessionProcesses.shell(table,script), x=SessionProcesses.program(table,X_SERVER);
        if (shell<0 && x<0) return true;
        for (int pid:new int[]{shell,x}) if (pid>0)
            try { Os.kill(pid,android.system.OsConstants.SIGTERM); }
            catch (android.system.ErrnoException gone) { }
        for (int i=0;i<20;i++) {
            table=ProcessTable.read();
            if (SessionProcesses.shell(table,script)<0 && SessionProcesses.program(table,X_SERVER)<0) return true;
            Thread.sleep(100);
        }
        return false;
    }

    /**
     * The desktop's two halves, watched: its shell and the X server that shell started. Either one ending alone is a
     * desktop that nothing draws on and nothing ends - an X server with a pointer and no session (the black screen of
     * beta.48), or a shell whose X is gone - so the rest of it is ended here, reported, and not restarted
     * (docs/LIFECYCLE.md). Starting it again is the user's: the next open of the app.
     */
    private synchronized void watch(int token) {
        if (!state.current(token)) return;
        java.lang.Process owner=session;
        watcher=new Thread(() -> {
            String script=script(context).getPath();
            int shell=-1, x=-1;
            while (state.current(token)) {
                if (!ProcessTable.desktopAlive(shell,x,script,X_SERVER)) {
                    // Discover on startup and rescan before declaring either half gone.
                    List<SessionProcesses.P> table=ProcessTable.read();
                    shell=SessionProcesses.shell(table,script);
                    x=shell<0?-1:SessionProcesses.child(table,shell,X_SERVER);
                    if (x>=0) state.up(token);
                    else if (state.running()) { ended(token,shell<0?"session":"X server"); return; }
                }
                android.os.IBinder server = x > 0 ? XServers.builtin(x) : null;
                if (server != null && DesktopWatch.await(owner, wake -> {
                    android.os.IBinder.DeathRecipient died = wake::run;
                    try { server.linkToDeath(died, 0); }
                    catch (android.os.RemoteException | RuntimeException unavailable) { return null; }
                    if (DesktopExperiment.trace()) android.util.Log.i("XDesX", "desktop trace: token="+token+" event_watch=1");
                    return () -> {
                        try { server.unlinkToDeath(died, 0); }
                        catch (RuntimeException alreadyGone) { }
                    };
                })) continue;
                // Discover quickly. Until a verified Binder is available, retain the old 1 Hz check.
                try { Thread.sleep(state.starting()?100:1000); }
                catch (InterruptedException stop) { Thread.currentThread().interrupt(); return; }
            }
        },"xdesx-desktop");
        watcher.start();
    }

    /** r94: a session that ends ends the desktop - the rest of it goes with the half that ended, and nothing restarts it. */
    private void ended(int token,String what) {
        if (!close(token)) return;
        BuiltinLinux linux=BuiltinLinux.get(context);
        linux.appendLog("the desktop's "+what+" ended: ending the rest of it");
        android.util.Log.i("XDesX","the desktop's "+what+" ended");
        java.util.function.Consumer<String> tell=fail;
        if (tell!=null) tell.accept(context.getString(com.termux.x11.app.R.string.xd_desktop_ended));
        // The system's session draws on that desktop: with it gone, nothing of the session is of use any more (SSH, the
        // way in without a screen, stays if its switch is on - BuiltinLinux.stop)
        linux.stop();
    }

    private String launcherIcon(AppCatalog catalog, AppCatalog.App entry, Map<String,String> currentIcons) throws IOException {
        android.content.pm.PackageManager pm=context.getPackageManager();
        String pkg=entry.packageName;
        try {
            long version;
            try { version=pm.getPackageInfo(pkg,0).lastUpdateTime; }
            catch (android.content.pm.PackageManager.NameNotFoundException missingHere) {
                if (!entry.inOtherProfile()) throw missingHere;
                version=0;
            }
            String name=UUID.nameUUIDFromBytes(entry.component().getBytes("UTF-8")).toString();
            File target=path("cache/icons/"+name+"-"+version+".png");
            if (!target.isFile()) {
                target.getParentFile().mkdirs();
                android.graphics.drawable.Drawable icon=catalog.launcherDrawable(entry);
                if (icon==null) return "applications-other";
                android.graphics.Bitmap bitmap=android.graphics.Bitmap.createBitmap(64,64,android.graphics.Bitmap.Config.ARGB_8888);
                icon.setBounds(0,0,64,64);
                icon.draw(new android.graphics.Canvas(bitmap));
                File tmp=File.createTempFile("icon",".png",target.getParentFile());
                try {
                    try (OutputStream out=new FileOutputStream(tmp)) {
                        if (!bitmap.compress(android.graphics.Bitmap.CompressFormat.PNG,100,out)) return "applications-other";
                    }
                    Files.move(tmp.toPath(),target.toPath(),StandardCopyOption.REPLACE_EXISTING);
                } finally { bitmap.recycle(); tmp.delete(); }
            }
            currentIcons.put(name,target.getName());
            return target.getAbsolutePath();
        } catch (android.content.pm.PackageManager.NameNotFoundException | IOException | RuntimeException e) {
            return "applications-other";
        }
    }
    private void windowIcon(int index,String icon) throws IOException {
        if (icon.startsWith("/")) {
            File raw=new File(icon+".argb");
            if (!raw.isFile()) {
                android.graphics.Bitmap image=android.graphics.BitmapFactory.decodeFile(icon);
                if (image!=null) {
                    int[] pixels=new int[64*64];
                    image.getPixels(pixels,0,64,0,0,64,64);
                    image.recycle();
                    try (DataOutputStream out=new DataOutputStream(new BufferedOutputStream(new FileOutputStream(raw)))) {
                        for (int pixel:pixels) out.writeInt(pixel);
                    }
                }
            }
            text("titles/"+index+".icon",raw.getPath());
        } else path("titles/"+index+".icon").delete();
    }
    // Resolve the role on Android, then launch its regular catalog window on X11.
    private void writeShortcut(String name, Intent intent, List<AppCatalog.App> entries, List<String> apps, Map<String,String> icons) throws IOException {
        PackageManager pm=context.getPackageManager();
        Set<String> handlers=new HashSet<>();
        for (ResolveInfo hit:pm.queryIntentActivities(intent,0)) handlers.add(hit.activityInfo.packageName);
        ResolveInfo preferred=pm.resolveActivity(intent,PackageManager.MATCH_DEFAULT_ONLY);
        StringBuilder choices=new StringBuilder();
        for (AppCatalog.App app:entries) {
            if (app.inOtherProfile() || !handlers.remove(app.packageName)) continue;
            String row=apps.indexOf(app.component())+"\t"+app.label.replaceAll("[\t\r\n]"," ")+"\t"+icons.getOrDefault(app.packageInUser(),"applications-other")+"\n";
            if (preferred!=null && app.packageName.equals(preferred.activityInfo.packageName)) {
                choices.setLength(0);
                choices.append(row);
                break;
            }
            choices.append(row);
        }
        text("run/"+name+".new",choices.toString());
    }
    private void configure() throws Exception {
        for(String dir:new String[]{"tmp","run","data/applications","cache","config"}) path(dir).mkdirs();
        if (SessionProcesses.program(ProcessTable.read(),X_SERVER)<0) {
            // A killed app leaves the X lock and socket of :19 (a reused pid makes Xorg think it still runs) and the
            // window clients' sockets (one per window ever opened) behind - and the desktop's one-shell lock, which a
            // killed shell could not take back with it: with it, session.sh would refuse to start a desktop at all
            new File(path("tmp"),".X19-lock").delete();
            new File(path("tmp"),".X11-unix/X19").delete();
            new File(path("run"),"desktop").delete();
            String[] names=path("tmp").list();
            if (names!=null) for (String n:names) if (n.startsWith("xdesx-")) new File(path("tmp"),n).delete();
        }
        String dir=prefix.getPath();
        // A launcher opened during a cold start must never use the previous
        // session's numeric ids. Only publish a complete catalog for this start.
        for (String stale:new String[]{"apps.tsv","run/apps.tsv","run/calendar-apps","run/clock-apps"})
            Files.deleteIfExists(path(stale).toPath());
        // The phone's own UI font (owner, 7 December: near-native, and MiSans and the like are made for screens): the
        // vendors' first, then Android's Noto Sans CJK, which every phone has; no font in the APK. Rendering for a
        // desktop that is scaled up: grey anti-aliasing (subpixel colour would smear when scaled), light hinting (the
        // auto-hinter forced on bent Chinese strokes at small sizes).
        // Latin in the vendor's UI font, Chinese in Noto Sans CJK (Source Han's design): at the desktop's small sizes
        // MiSans' Chinese came out thinner and greyer than Noto's (owner and a side-by-side, 7 December)
        // Sarasa UI SC first when the user downloaded it (UiFont, Settings, Appearance): hinted for small screen text
        final String UI_FONTS="<family>Sarasa UI SC</family><family>MiSans Latin VF</family><family>Noto Sans CJK SC</family><family>MiSans VF</family>"
            +"<family>HarmonyOS Sans SC</family><family>OPlusSans 3.0</family><family>Roboto</family>";
        text("run/xdesx-model",android.os.Build.MODEL.replaceAll("[\\r\\n\\t]"," "));
        text("run/xdesx-version",com.termux.x11.BuildConfig.VERSION_NAME);  // the About page shows it
        text("fonts.conf","<fontconfig><dir>"+dir+"/share/fonts</dir><dir>/system/fonts</dir><dir>/product/fonts</dir>"
            +"<alias binding=\"strong\"><family>sans-serif</family><prefer>"+UI_FONTS+"</prefer></alias>"
            // GTK asks for "Sans", which only Ubuntu's conf.d makes sans-serif; there is none here
            +"<alias binding=\"strong\"><family>Sans</family><prefer>"+UI_FONTS+"</prefer></alias>"
            +"<match target=\"font\"><edit name=\"antialias\" mode=\"assign\"><bool>true</bool></edit><edit name=\"hinting\" mode=\"assign\"><bool>true</bool></edit>"
            +"<edit name=\"hintstyle\" mode=\"assign\"><const>hintslight</const></edit><edit name=\"rgba\" mode=\"assign\"><const>none</const></edit>"
            +"<edit name=\"lcdfilter\" mode=\"assign\"><const>lcdnone</const></edit></match>"
            // Sarasa's own hints are made for full hinting: its strokes on whole pixels, the point of it
            +"<match target=\"font\"><test name=\"family\" compare=\"contains\"><string>Sarasa</string></test>"
            +"<edit name=\"hintstyle\" mode=\"assign\"><const>hintfull</const></edit><edit name=\"autohint\" mode=\"assign\"><bool>false</bool></edit></match>"
            +"<cachedir>"+dir+"/cache/fonts</cachedir></fontconfig>");
        text("dbus.conf","<busconfig><type>session</type><listen>unix:path="+dir+"/run/bus</listen><auth>EXTERNAL</auth>"+
            "<policy context=\"default\"><allow send_destination=\"*\"/><allow receive_sender=\"*\"/><allow own=\"*\"/></policy></busconfig>");
    }
    // App labels, package metadata and PNGs can take longer than the entire X
    // startup. Only this worker and the next session's setup touch these files.
    private void startCatalog(int token,long start) {
        new Thread(() -> {
            synchronized (startup) {
                if (!state.current(token)) return;
                try {
                    writeCatalog(token);
                    if (state.current(token)) android.util.Log.i("XDesX","desktop catalog ready after "+
                            (android.os.SystemClock.uptimeMillis()-start)+" ms");
                } catch (Exception e) {
                    android.util.Log.w("XDesX","desktop application catalog",e);
                    java.util.function.Consumer<String> tell=fail;
                    if (state.current(token) && tell!=null) tell.accept(e.toString());
                } finally {
                    state.catalogFinished(token);
                }
            }
        },"xdesx-catalog").start();
    }

    private void writeCatalog(int token) throws Exception {
        // Windows, shortcuts and the launcher hold an app's number: it stays the same for as long as this desktop runs
        boolean refresh=catalogToken==token;
        List<String> apps=refresh?new ArrayList<>(this.apps):new ArrayList<>();
        StringBuilder menu=new StringBuilder();
        AppCatalog catalog=AppCatalog.get(context);
        List<AppCatalog.App> entries=catalog.scan();
        Map<String,String> notificationIcons=new HashMap<>();
        Map<String,String> currentIcons=new HashMap<>();
        for (AppCatalog.App app:entries) {
            if (!state.current(token)) return;
            int i=number(apps,app.component());
            String label=app.label.replaceAll("[\\t\\r\\n]", " ");
            String icon=launcherIcon(catalog,app,currentIcons);
            if(icon.startsWith("/")) notificationIcons.putIfAbsent(app.packageInUser(),icon);
            text("titles/"+i,label);
            // Preserve existing layout keys for originals. Each profile owns its X selection.
            text("titles/"+i+".class",app.inOtherProfile()?app.packageInUser():app.packageName);
            windowIcon(i,icon);
            menu.append(i).append('\t').append(label).append('\t').append(icon).append("\tandroid\t").append(app.component()).append('\n');
        }
        // A single directory scan per catalog refresh. Only prune versions we successfully replaced.
        File iconDir=path("cache/icons");
        String[] cached=iconDir.list();
        if (cached!=null) for (String file:cached) {
            if (!file.endsWith(".png") && !file.endsWith(".png.argb")) continue;
            int split=file.lastIndexOf('-');
            if (split<0) continue;
            String current=currentIcons.get(file.substring(0,split));
            if (current!=null && !file.equals(current) && !file.equals(current+".argb"))
                new File(iconDir,file).delete();
        }
        if (!state.current(token)) return;
        int mac=number(apps,new ComponentName(context,XdesxMacActivity.class).flattenToString());
        text("titles/"+mac,context.getString(com.termux.x11.app.R.string.xu_mac_screen_sharing));
        text("titles/"+mac+".class","xdesx.mac");
        File iconFile=path("cache/imac-v1.png");
        if(!iconFile.isFile()) {
            android.graphics.drawable.Drawable icon=context.getDrawable(com.termux.x11.app.R.drawable.xdesx_mac_display);
            android.graphics.Bitmap bitmap=android.graphics.Bitmap.createBitmap(64,64,android.graphics.Bitmap.Config.ARGB_8888);
            try(OutputStream out=new FileOutputStream(iconFile)){
                icon.setBounds(0,0,64,64);
                icon.draw(new android.graphics.Canvas(bitmap));
                if(!bitmap.compress(android.graphics.Bitmap.CompressFormat.PNG,100,out))throw new IOException("Mac icon");
            } finally {bitmap.recycle();}
        }
        windowIcon(mac,iconFile.getAbsolutePath());
        menu.append(mac).append("\t连接 Mac\t").append(iconFile.getAbsolutePath()).append("\tmac\n");
        if (refresh && menu.toString().equals(catalogMenu)) return;
        text("run/apps.tsv.new",menu.toString());
        writeShortcut("calendar-apps",new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_APP_CALENDAR),entries,apps,notificationIcons);
        writeShortcut("clock-apps",new Intent(android.provider.AlarmClock.ACTION_SHOW_ALARMS),entries,apps,notificationIcons);
        if (!state.current(token)) return;
        // The socket may receive a click immediately after a rename. Publish
        // the launcher last so all its associated resources already exist.
        this.apps=apps;
        catalogToken=token;
        catalogMenu=menu.toString();
        for (String file:new String[]{"calendar-apps","clock-apps","apps.tsv"})
            Files.move(path("run/"+file+".new").toPath(),path("run/"+file).toPath(),
                    StandardCopyOption.ATOMIC_MOVE,StandardCopyOption.REPLACE_EXISTING);
        notifications.setIcons(notificationIcons);
    }

    private static int number(List<String> apps,String component) {
        int i=apps.indexOf(component);
        if (i<0) { i=apps.size(); apps.add(component); }
        return i;
    }

    boolean catalogPending() {
        return state.catalogPending();
    }

    /** Use the launcher's X client so the same selection also restores a minimized window. */
    boolean requestAppWindow(String pkg, int user) { return requestAppWindow(pkg, user, null, false); }
    /** @param size WxH for a window that takes over a running app, null for an ordinary one
     *  @param quiet the window opens without the keyboard, behind the one in use */
    boolean requestAppWindow(String pkg, int user, String size, boolean quiet) {
        if (!state.running() || socket == null) return false;
        List<String> apps=this.apps;
        String suffix=user==android.os.Process.myUserHandle().hashCode() ? "" : "@"+user;
        for (int i=0;i<apps.size();i++) {
            String component=apps.get(i);
            int at=component.lastIndexOf('@');
            if (!component.startsWith(pkg+"/") || !(at<0?"":component.substring(at)).equals(suffix)) continue;
            ProcessBuilder client=new ProcessBuilder(path("bin/xdesx-window").getPath(),
                    Integer.toString(i),path("titles/"+i).getPath()).directory(prefix);
            Map<String,String> env=client.environment();
            env.remove("LD_PRELOAD");
            env.put("DISPLAY",":19");
            env.put("TMPDIR",path("tmp").getPath());
            env.put("XDESK_MENU",socketName);
            env.put("LD_LIBRARY_PATH",path("lib").getPath());
            if (size!=null) env.put("XDESX_SIZE",size);
            if (quiet) env.put("XDESX_QUIET","1");
            client.redirectErrorStream(true).redirectOutput(new File("/dev/null"));
            try { client.start(); return true; }
            catch (IOException | RuntimeException e) { android.util.Log.w("XDesX","activate notification window",e); return false; }
        }
        return false;
    }

    interface ResizeGate { void prepare(String key,String component, java.util.function.IntConsumer reply); }

    /**
     * This start, from an empty :19 to a session that is up: the claim is {@link #start}'s, and nothing here runs while
     * another start could (the state machine has one start at a time), so the earlier desktop ends and this one begins as
     * one. Everything that spawns is under this class's lock with {@link #close}, so a close either comes first - and
     * then nothing is spawned - or it ends the desktop that was spawned, never neither of the two (beta.50: run() reset
     * the flag its close had set, and a start that was meant to be cancelled started a second shell).
     */
    private void run(int token,boolean primary) {
        long start=android.os.SystemClock.uptimeMillis();
        try {
            // close() may cancel a start while it is unpacking. Only the background starters
            // serialize here: a cancelled one must never clean up the next one's X server.
            synchronized (startup) {
                if (!state.current(token)) return;
                unpack();
                if (!state.current(token)) return;
                if (!endEarlier())
                    throw new IOException("the earlier desktop did not end: not starting a second one");
                if (!state.current(token)) return;
                apps=Collections.emptyList();
                configure();
                spawn(token,start,primary);
            }
            if (!state.current(token)) return;
            android.util.Log.i("XDesX","desktop shell spawned after "+(android.os.SystemClock.uptimeMillis()-start)+" ms");
            watch(token);
            startCatalog(token,start);
            for (int i=0;i<200 && state.current(token) && !state.running();i++) Thread.sleep(100);
            if (!state.current(token)) return;
            if (!state.running()) throw new IOException(context.getString(com.termux.x11.app.R.string.xd_bl_start_failed));
            if (DesktopExperiment.trace()) android.util.Log.i("XDesX","desktop trace: token="+token+
                    " server_observed_ms="+android.os.SystemClock.uptimeMillis());
            serve(token);
        } catch (Exception e) {
            java.util.function.Consumer<String> tell=fail;
            if (!close(token)) return;
            android.util.Log.w("XDesX","the desktop did not start",e);
            if (tell!=null) tell.accept(e.toString());
        }
    }

    /** The desktop's shell, with the environment it draws in; the socket it opens windows through is this start's own. */
    static final String SKIP_STARTUP="skip-next-startup";

    private void spawn(int token,long start,boolean primary) throws IOException {
        String dir=prefix.getPath();
        socketName="xdesx-menu-"+UUID.randomUUID();
        ProcessBuilder b=new ProcessBuilder("/system/bin/sh",script(context).getPath()).directory(prefix);
        Map<String,String> env=b.environment();
        env.put("PATH",dir+"/bin:/system/bin"); env.put("HOME",dir); env.put("TMPDIR",dir+"/tmp");
        env.put("LD_LIBRARY_PATH",dir+"/lib"); env.put("XDG_CONFIG_HOME",dir+"/config"); env.put("XDG_CONFIG_DIRS",dir+"/etc/xdg");
        env.put("XDG_DATA_HOME",dir+"/data"); env.put("XDG_DATA_DIRS",dir+"/share"); env.put("XDG_RUNTIME_DIR",dir+"/run");
        env.put("XDG_CACHE_HOME",dir+"/cache"); env.put("FONTCONFIG_FILE",dir+"/fonts.conf");
        env.put("XKB_CONFIG_ROOT",dir+"/share/xkeyboard-config-2"); env.put("DBUS_SESSION_BUS_ADDRESS","unix:path="+dir+"/run/bus");
        env.put("XCURSOR_THEME","Xdesx"); env.put("XCURSOR_PATH",dir+"/share/icons");
        env.put("DISPLAY",":19"); env.put("GIO_USE_VFS","local"); env.put("GDK_BACKEND","x11"); env.put("NO_AT_BRIDGE","1");
        env.put("GSETTINGS_SCHEMA_DIR",dir+"/share/glib-2.0/schemas"); env.put("CLASSPATH",context.getApplicationInfo().sourceDir);
        env.put("TERMUX_X11_GLAMOR","1"); env.put("XDESK_MENU",socketName);
        File logs=context.getExternalFilesDir(null);
        b.redirectErrorStream(true).redirectOutput(logs==null?path("session.log"):new File(logs,"xdesx-session.log"));
        synchronized(this) {
            if (!state.current(token)) return;
            android.content.SharedPreferences graphics=context.getSharedPreferences(
                    DesktopExperiment.GRAPHICS,Context.MODE_PRIVATE);
            DesktopExperiment trial=DesktopExperiment.begin(prefix,env,
                    primary && graphics.getBoolean(DesktopExperiment.FAST,true),
                    graphics.getBoolean(DesktopExperiment.COPY,true),
                    graphics.getBoolean(DesktopExperiment.IDLE,true),
                    graphics.getBoolean(DesktopExperiment.SPARSE,true));
            env.put("XDESX_GPU_BUILD",android.os.Build.FINGERPRINT);
            env.put("XDESX_GPU_CACHE",graphics.getBoolean(DesktopExperiment.CACHE,true) ? "1" : "0");
            SurfaceProbe.keyRate="1".equals(env.get("XDESX_WM_ADAPT")) &&
                    graphics.getBoolean(DesktopExperiment.RESPONSE,DesktopExperiment.graphicsDefault(DesktopExperiment.RESPONSE));
            boolean layers=trial.mode.isEmpty() || trial.mode.equals("layers");
            if (trial.trace) {
                env.put("XDESX_START_MS",String.valueOf(start));
                android.util.Log.i("XDesX","desktop trace: token="+token+" start_ms="+start+
                        " configured_ms="+android.os.SystemClock.uptimeMillis());
            }
            layerSession=layers ? token : -1;
            socket=new LocalServerSocket(socketName);
            android.content.SharedPreferences phone=context.getSharedPreferences("xdesx-phone",Context.MODE_PRIVATE);
            boolean skip=phone.getBoolean(SKIP_STARTUP,false);
            if (skip) env.put("XDESX_SKIP_STARTUP","1");
            session=b.start();
            if (skip) phone.edit().remove(SKIP_STARTUP).apply();
        }
        // The session's service: the app must stay alive in the background, the desktop is its (LinuxService's types and
        // notification name whose session runs; an app session that is already up keeps its own)
        try { LinuxService.start(context,LinuxService.appsRunning()); }
        catch (RuntimeException e) { android.util.Log.w("XDesX","no foreground service",e); }
    }

    /**
     * The desktop is up: the windows it asks for are opened, and its notifications listed, for the controller that asked
     * for it last - a reopen while the desktop runs takes its callbacks over ({@link #start}), so this loop reads them
     * from the fields on every message.
     */
    private void serve(int token) throws Exception {
        LocalServerSocket listener=socket;
        while (state.current(token)) {
            LocalSocket client=listener.accept();
            try(LocalSocket peer=client) {
                android.net.Credentials credentials=peer.getPeerCredentials();
                if(credentials.getUid()!=Process.myUid()) continue;
                peer.setSoTimeout(2000);
                String line=menuLine(peer.getInputStream());
                if (!state.current(token)) return;
                List<String> apps=this.apps;
                boolean live="wm-live-v2".equals(line) || "wm-live-v3".equals(line);
                boolean rendered="wm-rendered-v1".equals(line);
                if (live || rendered || "wm-surface-v1".equals(line)) {
                    synchronized(this) {
                        if (layerSession==token && state.current(token)) {
                            if (rendered) surfaceProbe.rendered(credentials.getPid());
                            else surfaceProbe.start(peer,live,credentials.getPid());
                        }
                    }
                    continue;
                }
                if(line!=null && line.matches("resize-open [0-9]{1,6} [0-9a-f]{32}")){
                    int index=Integer.parseInt(line.substring(12,line.lastIndexOf(' ')));
                    if(index>=apps.size()) continue;
                    android.os.ParcelFileDescriptor fd=android.os.ParcelFileDescriptor.dup(peer.getFileDescriptor());
                    gate.prepare(line.substring(line.lastIndexOf(' ')+1),apps.get(index), result -> {
                        try (OutputStream out=new android.os.ParcelFileDescriptor.AutoCloseOutputStream(fd)){
                            out.write('0'+result);
                        } catch(IOException e){android.util.Log.w("XDesX","size launch client exited",e);}
                    });
                    continue;
                }
                if("widgets-catalog".equals(line) || (line!=null && line.matches("widgets-preview-[a-f0-9]{32}"))) {
                    widgets.query(line,android.os.ParcelFileDescriptor.dup(peer.getFileDescriptor()));
                    continue;
                }
                if("widgets-v1".equals(line)) {
                    widgets.connect(android.os.ParcelFileDescriptor.dup(peer.getFileDescriptor()));
                    continue;
                }
                if("notify-list".equals(line)) {
                    try {peer.getOutputStream().write(notifications.rows());} catch(IOException ignored) {}
                    continue;
                }
                if(line!=null && line.matches("action (caret -?[0-9]{1,6} -?[0-9]{1,6} [0-9]{1,4}|notify-(access|names|summary|rebind|(open|read|dismiss)-[a-f0-9]{8}-[a-f0-9]{4}-[a-f0-9]{4}-[a-f0-9]{4}-[a-f0-9]{12})|mac-save-[A-Za-z0-9+/=]{1,4096}|mac-remove-[0-9a-f]{8}|app-density|volume-[0-9]{1,3}|widgets-(scroll-[0-9]{1,10}-[0-9]{1,4}-[0-9]{1,4}-(up|down)-[0-9]{1,4}|add-[0-9a-f]{32}|remove-[0-9]{1,10}|size-[0-9]{1,10}-[1-6]-[1-6]|tap-[0-9]{1,10}-[0-9]{1,4}-[0-9]{1,4})|audio-(list|[0-9]{1,10}-[0-9]{1,4})|wifi-details|cursor-image|wallpaper-pick|font-(get|remove)|battery-exempt|linux-storage|linux-warm|linux-catalog|linux-restart|linux-install|linux-cancel|linux-reset|linux-clear-cache|linux-remove|linux-refresh|linux-status|linux-driver-(turnip|vendor|test)|linux-region-[A-Za-z0-9+/=]{1,512}|linux-ssh-(on|off|lan-on|lan-off|retry|(add|del)-[A-Za-z0-9+/=]{1,8192})|linux-((full|profile|new|at-[0-9]{1,10}(-new)?)-)?[0-9a-f]{32}|recover|(mouse|pad)-(75|100|150)|(reverse|remember)-(0|1)|limit-(0|2|3|4|6)|ime-picker|ime-set-[0-9a-f]{32}|exit-desktop|x-active-changed(-[0-9a-f]{32})?|x-fullscreen-(on|off)|x-hold-(on|off)|clock-format-[0-2]|lang-[0-3]|appearance-[0-2]|scale-(100|125|150|175|200|250|300)|(rotate|keepRotation)-[0-3]|render-(50|67|100)|fps-(0|30|60|120)|filter-[0-3]|confirm-(50|67|100)|full-[0-9a-f]{32})")) {
                    menu.selected("action",line.substring(7)); continue;
                }
                if(line==null || !line.matches("[0-9a-f]{32} ((hdmi:|win:)?mac-[0-9a-f]{8}|(hdmi:)?[0-9]{1,6})")) continue;
                String id=line.substring(33);
                String mode=id.substring(0,id.indexOf(':')+1);
                id=id.substring(mode.length());
                String target;
                if(id.startsWith("mac-")) {
                    String host=id.substring(4);
                    if(com.termux.x11.screenshare.ScreenShareStore.find(context,host)==null) continue;
                    target=new ComponentName(context,XdesxMacActivity.class).flattenToString()+"#"+host;
                } else {
                    int i=Integer.parseInt(id);
                    if(i>=apps.size()) continue;
                    target=apps.get(i);
                }
                menu.selected(line.substring(0,32),mode+target);
            } catch (IOException disconnected) {
                // A timed-out or disconnected client ends this request, not the desktop.
                // Keep accept() outside this catch so a broken listener still ends the session.
            }
        }
    }

    // The longest action is an SSH key (8192 base64 characters plus the command).
    private static String menuLine(InputStream input) throws IOException {
        BufferedReader reader=new BufferedReader(new InputStreamReader(input,"UTF-8"));
        StringBuilder line=new StringBuilder();
        while (line.length()<=9*1024) {
            int c=reader.read();
            if (c<0 && line.length()==0) return null;
            if (c<0 || c=='\n' || c=='\r') return line.toString();
            line.append((char)c);
        }
        return null;
    }

    /** The end of this start, and of the desktop it became; a close of a start that is already over does nothing. */
    private synchronized boolean close(int token) {
        if (!state.current(token)) return false;
        close();
        return true;
    }

    /**
     * The desktop ends - it was asked to, its session or its X server ended, or the app did. The state goes first, so a
     * start that is still on its way to spawning knows its start is over (spawn() asks under the same lock). Then the
     * pipe, whose EOF is the desktop's own signal to stop.
     */
    synchronized void close() {
        layerSession=-1;
        state.end();
        if (watcher!=null && watcher!=Thread.currentThread()) watcher.interrupt();
        watcher=null;
        surfaceProbe.cancel();
        LocalServerSocket open=socket; socket=null;
        if(open!=null) try { open.close(); } catch(IOException ignored) {}
        java.lang.Process shell=session; session=null;
        if(shell!=null) try { shell.getOutputStream().close(); } catch(IOException ignored) {}
        // The pipe's EOF ends the shell; the signal is what ends it when the pipe's write end is held open by another
        // process of the app (a desktop that outlived its controller, beta.48). session.sh's TERM trap ends its X, the
        // window manager and the panel with it - and a shell that ended by itself took its trap with it, so an X server
        // of :19 left behind is ended here: it is this app's, and nobody else would end it.
        if(shell!=null) shell.destroy();
        int x=SessionProcesses.program(ProcessTable.read(),X_SERVER);
        if(x>0) try { Os.kill(x,android.system.OsConstants.SIGTERM); }
        catch (android.system.ErrnoException gone) { }
    }
}
