package com.termux.x11;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.nio.file.StandardOpenOption;
import java.util.Map;

/** Private, one-start diagnostics. A trial never edits the saved startup choice. */
final class DesktopExperiment {
    // Keep the shell method, build guard and one-start file on the same beta.
    private static final int BETA=14;
    static final String REQUEST="run/xdesx-wm-b"+BETA;
    private static volatile DesktopExperiment current=new DesktopExperiment("");
    final String mode;
    final boolean damage, async, direct, trace, compact, motion, gpu, boost;

    private DesktopExperiment(String request) {
        String[] parts=request.split(",",-1);
        boolean d=false,a=false,r=false,t=false,c=false,p=false,g=false,b=false;
        String m=parts[0];
        if (!m.equals("layers") && !m.equals("compat") && !m.equals("wm") &&
            !m.equals("render") && !m.isEmpty())
            throw new IllegalArgumentException();
        for (int i=1;i<parts.length;i++) {
            switch(parts[i]) {
                case "compact": c=true; break;
                case "gpu": g=true; break;
                case "boost": b=true; break;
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
        // Scheduling hints for the GPU compositor only, to compare against plain gpu.
        if (b && !g) throw new IllegalArgumentException();
        gpu=g;
        boost=b;
        mode=m; damage=d; async=a; direct=r; trace=t; compact=c; motion=p;
    }

    static boolean acceptsProbe(String method,String version) {
        return ("wm-beta"+BETA).equals(method) && ("1.1.0-beta."+BETA).equals(version);
    }

    static boolean gpu() { return current.gpu; }
    static boolean boost() { return current.boost; }
    static boolean motion() { return current.motion; }
    static boolean direct() { return current.direct; }
    static boolean trace() { return current.trace; }

    static synchronized boolean request(File prefix,String value) throws IOException {
        if (value==null || value.length()>64 || !value.matches("[a-z]+(,[a-z]+)*"))
            throw new IllegalArgumentException("Invalid desktop trial");
        Path p=prefix.toPath().resolve(REQUEST);
        if ("cancel".equals(value)) return Files.deleteIfExists(p);
        new DesktopExperiment(value); // Validate before touching the one-shot setting.
        if (!Files.notExists(prefix.toPath().resolve("run/xdesx-wm-once"),LinkOption.NOFOLLOW_LINKS)) return false;
        Files.createDirectories(p.getParent());
        Files.write(p,value.getBytes(StandardCharsets.US_ASCII),StandardOpenOption.CREATE_NEW);
        return true;
    }

    static synchronized DesktopExperiment begin(File prefix,Map<String,String> env) {
        DesktopExperiment next=new DesktopExperiment("");
        Path p=prefix.toPath().resolve(REQUEST);
        try {
            if (Files.isRegularFile(p,LinkOption.NOFOLLOW_LINKS) && Files.size(p)<=64 &&
                    !Files.exists(prefix.toPath().resolve("run/xdesx-wm-once"),LinkOption.NOFOLLOW_LINKS)) {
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
        env.put("XDESX_WM_ASYNC",next.async?"1":"0");
        env.put("XDESX_WM_COMPACT",next.compact?"1":"0");
        env.put("XDESX_WM_GPU",next.gpu?"1":"0");
        env.put("XDESX_WM_BOOST",next.boost?"1":"0");
        env.put("XDESX_WM_MOTION",next.motion?"1":"0");
        env.put("XDESX_WM_DIRECT",next.direct?"1":"0");
        current=next;
        return next;
    }
}
