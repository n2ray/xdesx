// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import java.nio.file.Files;
import java.nio.file.Path;

public final class LinuxWindowCheck {
    public static void main(String[] args) throws Exception {
        Path home=Files.createTempDirectory("launcher-test");
        Path dir=Files.createDirectories(home.resolve("usr/share/applications"));
        Path file=dir.resolve("demo.desktop");
        try {
            BuiltinApps apps=new BuiltinApps(home.toFile(),home.toFile());
            String main="[Desktop Entry]\nType=Application\nName=Demo\nExec=demo %U\n";
            for(String action:new String[]{"new-window","NewWindow"}){
                String group="[Desktop Action "+action+"]\nExec=demo --new-window %U\n";
                Files.writeString(file,main+group);
                if(apps.entry("builtin/demo").canOpenWindow())throw new AssertionError("undeclared action");
                Files.writeString(file,main+"Actions="+action+";\n"+group);
                if(!apps.launchArguments("builtin/demo","",false,"").get(3).equals("demo") ||
                   !apps.launchArguments("builtin/demo","",false,"",true).get(3).equals("demo --new-window"))
                    throw new AssertionError("wrong launch action");
            }
            Files.writeString(file,main);
            try {
                apps.launchArguments("builtin/demo","",false,"",true);
                throw new AssertionError("stale action");
            } catch(java.io.IOException expected) { }
            System.out.println("PASS Linux launch, declared new window, missing and stale actions");
        } finally {
            Files.deleteIfExists(file);
            for(Path here=dir;here.startsWith(home);here=here.getParent())Files.delete(here);
        }
    }
}
