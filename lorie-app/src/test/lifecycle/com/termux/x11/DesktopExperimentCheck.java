package com.termux.x11;

import java.nio.file.Files;
import java.nio.file.Path;

public final class DesktopExperimentCheck {
    private static void expect(boolean ok) {
        if (!ok) throw new AssertionError("Unexpected desktop trial");
    }

    public static void main(String[] args) throws Exception {
        Path dir=Files.createTempDirectory("xdesx-wm-trial");
        Path run=Files.createDirectory(dir.resolve("run"));
        Path trial=dir.resolve(DesktopExperiment.REQUEST);
        try {
            java.util.Map<String,String> env=new java.util.HashMap<>();
            DesktopExperiment.begin(dir.toFile(),env,true,true,true,true);
            for (String key : new String[]{"ASYNC","PIPE","ADAPT","ELASTIC"})
                expect("1".equals(env.get("XDESX_WM_"+key)));
            expect("sparse".equals(env.get("XDESX_GLAMOR_SYNC")));
            DesktopExperiment.begin(dir.toFile(),env,true,true,true,false);
            expect("idle".equals(env.get("XDESX_GLAMOR_SYNC")));
            DesktopExperiment.begin(dir.toFile(),env,true,true,false,true);
            expect("copy".equals(env.get("XDESX_GLAMOR_SYNC")));
            DesktopExperiment.begin(dir.toFile(),env,true,false,true,true);
            expect("off".equals(env.get("XDESX_GLAMOR_SYNC")));
            DesktopExperiment.begin(dir.toFile(),env,false,true,true,true);
            for (String key : new String[]{"ASYNC","PIPE","ADAPT","ELASTIC"})
                expect("0".equals(env.get("XDESX_WM_"+key)));
            expect("off".equals(env.get("XDESX_GLAMOR_SYNC")));
            DesktopExperiment.request(dir.toFile(),"layers,gpu");
            DesktopExperiment.begin(dir.toFile(),env,true,true,true,true);
            expect("0".equals(env.get("XDESX_WM_PIPE")) && "off".equals(env.get("XDESX_GLAMOR_SYNC")));
            expect(DesktopExperiment.acceptsProbe("wm-beta1","1.1.2-beta.1"));
            expect(!DesktopExperiment.acceptsProbe("wm-beta38","1.1.2-beta.1"));
            expect(!DesktopExperiment.acceptsProbe("wm-beta1","1.1.0-beta.4"));
            expect(!DesktopExperiment.acceptsProbe("wm-beta1","1.1.2"));
            expect(trial.equals(run.resolve("xdesx-wm-b1")));
            Path previous=run.resolve("xdesx-wm-b38");
            Files.writeString(previous,"layers,gpu,trace");
            expect(DesktopExperiment.begin(dir.toFile(),env).mode.isEmpty() && Files.exists(previous));
            Files.delete(previous);
            expect(DesktopExperiment.request(dir.toFile(),"layers,gpu"));
            expect(DesktopExperiment.begin(dir.toFile(),env).gpu && DesktopExperiment.gpu());
            expect(env.get("XDESX_WM_GPU").equals("1") && !Files.exists(trial));
            expect(!DesktopExperiment.trace() && env.get("XDESX_WM_ASYNC").equals("0"));
            expect(!DesktopExperiment.begin(dir.toFile(),env).gpu && env.get("XDESX_WM_GPU").equals("0"));
            for (boolean async:new boolean[]{false,true}) {
                expect(DesktopExperiment.request(dir.toFile(),async?"layers,gpu,async,trace":"layers,gpu,trace"));
                DesktopExperiment gpu=DesktopExperiment.begin(dir.toFile(),env);
                expect(gpu.mode.equals("layers") && DesktopExperiment.gpu() && DesktopExperiment.trace());
                expect(env.get("XDESX_WM_GPU").equals("1") && env.get("XDESX_WM_TRACE").equals("1"));
                expect(env.get("XDESX_WM_ASYNC").equals(async?"1":"0") && !Files.exists(trial));
                expect(DesktopExperiment.begin(dir.toFile(),env).mode.isEmpty());
                expect(!DesktopExperiment.gpu() && !DesktopExperiment.trace() && env.get("XDESX_WM_ASYNC").equals("0"));
            }
            expect(DesktopExperiment.request(dir.toFile(),"wm"));
            expect(DesktopExperiment.begin(dir.toFile(),env).mode.equals("wm"));
            expect(DesktopExperiment.request(dir.toFile(),"render"));
            expect(DesktopExperiment.begin(dir.toFile(),env).mode.equals("render"));
            for (String invalid:new String[]{"render,motion","wm,compact","compat","compat,motion","wm,direct","layers,other","render,gpu","layers,gpu,direct","layers,gpu,motion","layers,compact,gpu","layers,gpu,boost"}) {
                try { DesktopExperiment.request(dir.toFile(),invalid); throw new AssertionError(invalid); }
                catch (IllegalArgumentException expected) { expect(!Files.exists(trial)); }
            }
            expect(DesktopExperiment.request(dir.toFile(),"layers,damage,direct,trace,async,compact,motion"));
            try {
                DesktopExperiment.request(dir.toFile(),"wm");
                throw new AssertionError("Overwrote pending trial");
            } catch(java.nio.file.FileAlreadyExistsException expected) { }
            expect(DesktopExperiment.begin(dir.toFile(),env).damage);
            expect(DesktopExperiment.motion() && env.get("XDESX_WM_COMPACT").equals("1"));
            expect(DesktopExperiment.direct() && DesktopExperiment.trace() && env.get("XDESX_WM_ASYNC").equals("1"));
            expect(!Files.exists(trial));
            expect(DesktopExperiment.begin(dir.toFile(),env).mode.isEmpty() && !DesktopExperiment.direct());
            Files.writeString(trial,"compat,direct");
            expect(DesktopExperiment.begin(dir.toFile(),env).mode.isEmpty() && Files.exists(trial));
            Files.delete(trial);
            expect(DesktopExperiment.begin(dir.toFile(),env).mode.isEmpty());
            expect(!DesktopExperiment.direct() && !DesktopExperiment.trace());
            expect(!DesktopExperiment.motion() && env.get("XDESX_WM_COMPACT").equals("0"));
            expect(DesktopExperiment.request(dir.toFile(),"layers"));
            expect(DesktopExperiment.request(dir.toFile(),"cancel") && !Files.exists(trial));
        } finally {
            Files.deleteIfExists(trial);
            Files.delete(run);
            Files.delete(dir);
        }
    }
}
