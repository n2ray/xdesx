package com.termux.x11;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.nio.file.StandardOpenOption;
import java.util.Map;

/** Private, one-start diagnostics. Not a user setting. */
final class DesktopExperiment {
    // Keep the shell method, build guard and one-start file on the same beta.
    private static final int BETA=1;
    static final String REQUEST="run/xdesx-wm-b"+BETA;
    private static volatile DesktopExperiment current=new DesktopExperiment("");
    final String mode;
    final boolean damage, async, direct, trace, compact, motion, gpu;

    private DesktopExperiment(String request) {
        String[] parts=request.split(",",-1);
        boolean d=false,a=false,r=false,t=false,c=false,p=false,g=false;
        String m=parts[0];
        if (!m.equals("layers") && !m.equals("wm") &&
            !m.equals("render") && !m.isEmpty())
            throw new IllegalArgumentException();
        for (int i=1;i<parts.length;i++) {
            switch(parts[i]) {
                case "compact": c=true; break;
                case "gpu": g=true; break;
                case "motion": p=true; break;
                case "trace": t=true; break;
                case "damage": d=true; break;
                case "async": a=true; break;
                case "direct": r=true; break;
                default: throw new IllegalArgumentException();
            }
        }
        if (!m.equals("layers") && (d || a || r || c || p || g)) throw new IllegalArgumentException();
        // Direct Android proxies and position-only transactions require independent layers.
        if (g && (r || p || c)) throw new IllegalArgumentException();
        gpu=g;
        mode=m; damage=d; async=a; direct=r; trace=t; compact=c; motion=p;
    }

    static boolean acceptsProbe(String method,String version) {
        return ("wm-beta"+BETA).equals(method) && ("1.1.2-beta."+BETA).equals(version);
    }

    static boolean gpu() { return current.gpu; }
    static boolean motion() { return current.motion; }
    static boolean direct() { return current.direct; }
    static boolean trace() { return current.trace; }

    static synchronized boolean request(File prefix,String value) throws IOException {
        if (value==null || value.length()>64 || !value.matches("[a-z]+(,[a-z]+)*"))
            throw new IllegalArgumentException("Invalid desktop trial");
        Path p=prefix.toPath().resolve(REQUEST);
        if ("cancel".equals(value)) return Files.deleteIfExists(p);
        new DesktopExperiment(value); // Validate before touching the one-shot setting.
        Files.createDirectories(p.getParent());
        Files.write(p,value.getBytes(StandardCharsets.US_ASCII),StandardOpenOption.CREATE_NEW);
        return true;
    }

    static final String GRAPHICS="desktop-graphics", FAST="high-refresh",
            COPY="copy", IDLE="idle", SPARSE="sparse",
            CACHE="probe-cache", RESPONSE="key-rate";

    // Keep the typing hint opt-in until it improves idle input tails on device.
    static boolean graphicsDefault(String key) {
        return !RESPONSE.equals(key);
    }

    static DesktopExperiment begin(File prefix,Map<String,String> env) {
        return begin(prefix,env,false,false,false,false);
    }

    static synchronized DesktopExperiment begin(File prefix,Map<String,String> env,
            boolean fast,boolean copy,boolean idle,boolean sparse) {
        DesktopExperiment next=new DesktopExperiment("");
        Path p=prefix.toPath().resolve(REQUEST);
        try {
            if (Files.isRegularFile(p,LinkOption.NOFOLLOW_LINKS) && Files.size(p)<=64) {
                String s=new String(Files.readAllBytes(p),StandardCharsets.US_ASCII).trim();
                DesktopExperiment request=new DesktopExperiment(s);
                Files.delete(p);
                next=request;
            }
        } catch (IOException | IllegalArgumentException ignored) {
            // Unknown settings or a request we cannot consume must not enable an experiment.
        }
        env.put("XDESX_WM_TRIAL",next.mode);
        env.put("XDESX_WM_TRACE",next.trace?"1":"0");
        env.put("XDESX_WM_DAMAGE",next.damage?"1":"0");
        // Keep explicit diagnostic modes on their own protocol and buffer policy.
        boolean pipeline=fast && next.mode.isEmpty() && !next.trace;
        env.put("XDESX_WM_ASYNC",pipeline || next.async ? "1":"0");
        env.put("XDESX_WM_PIPE",pipeline?"1":"0");
        env.put("XDESX_WM_ADAPT",pipeline?"1":"0");
        env.put("XDESX_WM_ELASTIC",pipeline?"1":"0");
        String sync="off";
        if (pipeline && copy) sync=idle ? (sparse ? "sparse":"idle") : "copy";
        env.put("XDESX_GLAMOR_SYNC",sync);
        env.put("XDESX_WM_COMPACT",next.compact?"1":"0");
        env.put("XDESX_WM_GPU",next.gpu?"1":"0");
        env.put("XDESX_WM_MOTION",next.motion?"1":"0");
        env.put("XDESX_WM_DIRECT",next.direct?"1":"0");
        current=next;
        return next;
    }
}
