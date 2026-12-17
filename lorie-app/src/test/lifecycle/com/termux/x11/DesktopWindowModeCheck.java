package com.termux.x11;

import java.nio.file.Files;
import java.nio.file.Path;

public final class DesktopWindowModeCheck {
    private static void expect(boolean ok) {
        if (!ok) throw new AssertionError("Unexpected desktop preference");
    }

    public static void main(String[] args) throws Exception {
        Path dir=Files.createTempDirectory("xdesx-wm-mode");
        Path run=Files.createDirectory(dir.resolve("run"));
        Path config=Files.createDirectory(dir.resolve("config"));
        Path once=run.resolve("xdesx-wm-once"), always=config.resolve("xdesx-wm");
        Path block=config.resolve("xdesx-wm-compat"),trial=dir.resolve(DesktopExperiment.REQUEST);
        String profile=DesktopWindowMode.profile("phone",36,"w:local:42",2560,1600,60.000004f);
        Path verified=config.resolve("verified-"+profile);
        try {
            expect(profile!=null && profile.length()==64);
            expect(DesktopWindowMode.profile("phone",36,"w:name:HDMI",2560,1600,60)==null);
            expect(!DesktopWindowMode.automatic(dir.toFile(),profile));
            Files.writeString(verified,"layers\n");
            expect(DesktopWindowMode.automatic(dir.toFile(),profile));
            expect(!DesktopWindowMode.automatic(dir.toFile(),null));
            expect(!DesktopWindowMode.automatic(dir.toFile(),DesktopWindowMode.profile("phone",36,"w:local:42",2560,1600,75)));
            java.util.Map<String,String> env=new java.util.HashMap<>();
            expect(DesktopExperiment.acceptsProbe("wm-beta14","1.1.0-beta.14"));
            expect(!DesktopExperiment.acceptsProbe("wm-beta13","1.1.0-beta.14"));
            expect(!DesktopExperiment.acceptsProbe("wm-beta14","1.1.0-beta.13"));
            expect(!DesktopExperiment.acceptsProbe("wm-beta14","1.1.0"));
            expect(trial.equals(run.resolve("xdesx-wm-b14")));
            Path previous=run.resolve("xdesx-wm-b13");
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
            expect(env.get("XDESX_WM_BOOST").equals("0") && !DesktopExperiment.boost());
            expect(DesktopExperiment.request(dir.toFile(),"layers,gpu,boost,trace"));
            expect(DesktopExperiment.begin(dir.toFile(),env).boost && DesktopExperiment.boost() && DesktopExperiment.gpu());
            expect(env.get("XDESX_WM_BOOST").equals("1"));
            expect(!DesktopExperiment.begin(dir.toFile(),env).boost && env.get("XDESX_WM_BOOST").equals("0"));
            expect(DesktopExperiment.request(dir.toFile(),"wm"));
            expect(DesktopExperiment.begin(dir.toFile(),env).mode.equals("wm"));
            expect(DesktopExperiment.request(dir.toFile(),"render"));
            expect(DesktopExperiment.begin(dir.toFile(),env).mode.equals("render"));
            for (String invalid:new String[]{"render,motion","wm,compact","compat,motion","wm,direct","layers,other","render,gpu","layers,gpu,direct","layers,gpu,motion","layers,compact,gpu","layers,boost","boost"}) {
                try { DesktopExperiment.request(dir.toFile(),invalid); throw new AssertionError(invalid); }
                catch (IllegalArgumentException expected) { expect(!Files.exists(trial)); }
            }
            expect(DesktopExperiment.request(dir.toFile(),"layers,damage,direct,trace,async,compact,motion"));
            try {
                DesktopExperiment.request(dir.toFile(),"compat");
                throw new AssertionError("Overwrote pending trial");
            } catch(java.nio.file.FileAlreadyExistsException expected) { }
            expect(DesktopExperiment.begin(dir.toFile(),env).damage);
            expect(DesktopExperiment.motion() && env.get("XDESX_WM_COMPACT").equals("1"));
            expect(DesktopExperiment.direct() && DesktopExperiment.trace() && env.get("XDESX_WM_ASYNC").equals("1"));
            expect(!Files.exists(trial));
            expect(DesktopExperiment.begin(dir.toFile(),env).mode.isEmpty() && !DesktopExperiment.direct());
            Files.writeString(trial,"compat,direct");
            expect(DesktopExperiment.begin(dir.toFile(),env).mode.isEmpty() && Files.exists(trial));
            Files.writeString(trial,"compat");
            expect(DesktopExperiment.begin(dir.toFile(),env).mode.equals("compat"));
            expect(!DesktopExperiment.direct() && !DesktopExperiment.trace());
            expect(!DesktopExperiment.motion() && env.get("XDESX_WM_COMPACT").equals("0"));
            expect(!DesktopWindowMode.wantsLayers(dir.toFile()));
            expect(DesktopExperiment.request(dir.toFile(),"layers"));
            expect(DesktopExperiment.request(dir.toFile(),"cancel") && !Files.exists(trial));
            Files.writeString(once,"layers");
            expect(!DesktopExperiment.request(dir.toFile(),"layers"));
            expect(!DesktopWindowMode.automatic(dir.toFile(),profile));
            expect(DesktopWindowMode.wantsLayers(dir.toFile()));
            expect(DesktopWindowMode.clearLayers(dir.toFile()));
            Files.writeString(always,"layers\n");
            expect(DesktopWindowMode.wantsLayers(dir.toFile()));
            Files.writeString(once,"");
            expect(!DesktopWindowMode.wantsLayers(dir.toFile()));
            expect(!DesktopWindowMode.clearLayers(dir.toFile()));
            expect(Files.size(once)==0 && !Files.exists(always));
            Files.delete(once);
            Files.writeString(always,"unknown");
            expect(!DesktopWindowMode.wantsLayers(dir.toFile()));
            expect(!DesktopWindowMode.clearLayers(dir.toFile()));
            expect(Files.readString(always).equals("unknown"));
            Files.writeString(always,"layers\n");
            expect(DesktopExperiment.request(dir.toFile(),"layers,gpu"));
            Files.createSymbolicLink(once,always);
            expect(!DesktopWindowMode.wantsLayers(dir.toFile()));
            Files.delete(once);
            expect(DesktopWindowMode.clearLayers(dir.toFile()));
            expect(!DesktopWindowMode.wantsLayers(dir.toFile()));
            expect(!DesktopWindowMode.automatic(dir.toFile(),profile) && Files.exists(block));
            expect(!Files.exists(trial));
        } finally {
            Files.deleteIfExists(verified);
            Files.deleteIfExists(trial);
            Files.deleteIfExists(block);
            Files.deleteIfExists(once);
            Files.deleteIfExists(always);
            Files.delete(run);
            Files.delete(config);
            Files.delete(dir);
        }
    }
}
